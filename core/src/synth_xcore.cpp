// MaxDesk core — RESON-X, SPEC-DRIVE and FIZMO-90: the panel → core patch compile (rxParams.js, sdParams.js,
// fzParams.js and xsynthCommon.js), SPEC-DRIVE's sample analysis (specAnalysis.js), and the Engine around the core
// (synth_xcore.hpp) with the FX rack on its output, as in MAX Tracker's xsynthEngine.js.
#include "synth_xcore.hpp"

#include <atomic>
#include <cstring>

#include "synth_engines.hpp"

namespace maxdesk::synth {
namespace xcore {

namespace {

double jsClamp(double v, double a, double b) { return std::max(a, std::min(b, std::isfinite(v) ? v : 0.0)); }
double unit(double v) { return jsClamp(v, 0, 127) / 127; }
double bip(double v) { return (jsClamp(v, 0, 127) - 64) / 64; }
double egSec(double v, double max) { return 0.001 + std::pow(jsClamp(v, 0, 127) / 127, 2.4) * max; }
double orNum(double v, double d) { return std::isfinite(v) && v != 0 ? v : d; }  // JS `Number(x) || d`
double syncBeats(const std::string& id) {
    static const std::pair<const char*, double> d[] = {{"4/1", 16}, {"2/1", 8}, {"1/1", 4}, {"1/2", 2}, {"1/4", 1}, {"1/4T", 2.0 / 3},
                                                       {"1/8D", 0.75}, {"1/8", 0.5}, {"1/8T", 1.0 / 3}, {"1/16", 0.25}, {"1/32", 0.125}};
    for (const auto& x : d) if (id == x.first) return x.second;
    return 1;
}
template <size_t N>
int indexOf(const std::string& s, const char* const (&l)[N]) {
    for (size_t i = 0; i < N; ++i) if (s == l[i]) return int(i);
    return -1;
}
const char* const kFilter[] = {"OFF", "LP", "BP", "HP"};
const char* const kLfoWaves[] = {"TRI", "SINE", "SAW", "SQR", "S&H"};
const char* const kRxExciters[] = {"IMPULSE", "MALLET", "NOISE", "SCRAPE", "SPRING"};
const char* const kFzVector[] = {"STATIC", "ENVELOPE", "LOOP", "ORBIT"};
const char* const kWaves[] = {"SAW>SQR>PULSE", "PWM", "HARMONIC STACK", "HARMONIC SWEEP", "VOWELS", "DRAWBARS", "BELL", "SYNC SWEEP",
                              "FM 2:1", "FM 3:1", "DIGITAL GROWL", "GLASS", "OCTAVES", "COMB", "PHASER", "BRASS",
                              "STRINGS", "PIANO", "BASS", "CHIP", "METAL", "SPLIT", "VOX HUMANA", "NOISE"};

struct Material { const char* id; double r[12]; };
const Material kMaterials[] = {
    {"STEEL BAR", {1, 2.756, 5.404, 8.933, 13.344, 18.638, 24.814, 31.87, 39.81, 48.63, 58.33, 68.9}},
    {"MARIMBA", {1, 3.984, 9.723, 16.69, 24.82, 34.0, 44.2, 55.3, 67.3, 80.2, 94, 108.6}},
    {"VIBES", {1, 4.0, 10.0, 15.9, 21.8, 27.6, 33.6, 39.5, 45.4, 51.3, 57.2, 63.1}},
    {"BELL", {0.5, 1, 1.183, 1.506, 2.0, 2.514, 2.662, 3.011, 4.166, 5.433, 6.796, 8.215}},
    {"GLASS", {1, 2.32, 4.25, 6.63, 9.38, 12.5, 16.0, 19.9, 24.2, 28.8, 33.8, 39.2}},
    {"OPEN PIPE", {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12}},
    {"CLOSED PIPE", {1, 3, 5, 7, 9, 11, 13, 15, 17, 19, 21, 23}},
    {"STRING", {1, 2.001, 3.004, 4.009, 5.016, 6.025, 7.036, 8.049, 9.064, 10.08, 11.1, 12.12}},
    {"MEMBRANE", {1, 1.594, 2.136, 2.296, 2.653, 2.918, 3.156, 3.501, 3.6, 3.652, 4.06, 4.154}},
    {"TOM SKIN", {1, 1.5, 1.98, 2.44, 2.9, 3.36, 3.82, 4.28, 4.74, 5.2, 5.66, 6.12}},
    {"PLATE", {1, 1.62, 2.27, 2.61, 3.27, 3.66, 4.18, 4.69, 5.23, 5.64, 6.14, 6.68}},
    {"GONG", {1, 1.47, 2.09, 2.56, 2.77, 3.38, 3.94, 4.62, 5.13, 5.74, 6.23, 6.95}},
    {"SPRING", {1, 2.83, 5.2, 8.0, 11.18, 14.7, 18.52, 22.6, 27.0, 31.6, 36.48, 41.57}},
    {"GAS TANK", {1, 1.31, 1.97, 2.42, 3.07, 3.83, 4.55, 5.71, 6.38, 7.7, 8.9, 10.2}},
    {"BRAKE DRUM", {1, 1.19, 1.71, 2.53, 2.88, 3.61, 4.27, 5.05, 5.9, 6.6, 7.4, 8.3}},
    {"ALIEN", {1, 1.07, 2.33, 2.51, 3.9, 4.41, 6.12, 6.8, 8.73, 9.99, 12.1, 13.3}},
};

EnvSpec timEnv(double a, double d, double s, double r) { return {egSec(a, 6), egSec(d, 8), unit(s), egSec(r, 10)}; }

void common(Patch& c, const NumFn& get, const StrFn& str, double bpm) {
    const std::string sync = str("lfoSync");
    c.lfo.rate = !sync.empty() && sync != "OFF" ? (bpm / 60) / std::max(0.0625, syncBeats(sync)) : 0.05 * std::pow(400, unit(get("lfoRate")));
    const std::string vm = str("voiceMode");
    c.vmode = vm == "mono" ? 1 : vm == "glide" ? 2 : 0;
    c.maxV = std::max(1, std::min(16, int(jround(orNum(get("poly"), 8)))));
    c.glideTau = (0.005 + std::pow(unit(get("glide")), 2) * 1.2) / 3;
    c.transpose = int(jround(orNum(get("transpose"), 0)));
    c.velSense = unit(get("velSense"));
    c.level = unit(get("level")) * 1.1;
    c.amp = {egSec(get("aA"), 6), egSec(get("aD"), 8), unit(get("aS")), egSec(get("aR"), 10)};
    const std::string ft = str("fType");
    c.filt.type = std::max(0, indexOf(ft.empty() ? std::string("LP") : ft, kFilter));
    c.filt.cut = 30 * std::pow(18000.0 / 30, unit(get("cutoff")));
    c.filt.res = unit(get("reso"));
    c.filt.env = bip(get("fEnv")) * 6000;
    c.filt.key = orNum(get("fKey"), 0) / 100;
    c.filt.vel = unit(get("fVel"));
    c.filt.e = {egSec(get("fA"), 6), egSec(get("fD"), 8), unit(get("fS")), egSec(get("fR"), 10)};
    const std::string lw = str("lfoWave");
    c.lfo.wave = std::max(0, indexOf(lw.empty() ? std::string("TRI") : lw, kLfoWaves));
    c.lfo.delay = std::pow(unit(get("lfoDelay")), 2) * 4;
    c.lfo.pitch = std::pow(unit(get("lfoPitch")), 2) * 200;
    c.lfo.cut = unit(get("lfoCut")) * 3600;
    c.lfo.tim = unit(get("lfoTim")) * 0.6;
    c.lfo.amp = unit(get("lfoAmp"));
    c.pitch.env = bip(get("pEnv")) * 2400;
    c.pitch.decay = egSec(get("pDecay"), 2);
    c.drive = get("drive"); c.chorus = get("chorus"); c.delayMix = get("delayMix"); c.delayFb = get("delayFb"); c.revMix = get("revMix");
    c.delayDiv = str("delayDiv");
    const std::string pm = str("print");
    c.print = true;
    if (pm == "12-BIT 26.04k") { c.printBits = 12; c.printRate = 26040; }
    else if (pm == "12-BIT 40k") { c.printBits = 12; c.printRate = 40000; }
    else if (pm == "8-BIT 22k") { c.printBits = 8; c.printRate = 22050; }
    else c.print = false;
}

// ---- FFT (specAnalysis.js: radix-2 in place on Float32Arrays) ---------------------------------------------------------
void fftF(std::vector<float>& re, std::vector<float>& im) {
    const int n = int(re.size());
    for (int i = 1, j = 0; i < n; ++i) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) { std::swap(re[size_t(i)], re[size_t(j)]); std::swap(im[size_t(i)], im[size_t(j)]); }
    }
    for (int len = 2; len <= n; len <<= 1) {
        const double ang = (-2 * kPi) / len;
        const double wr = std::cos(ang), wi = std::sin(ang);
        for (int i = 0; i < n; i += len) {
            double cr = 1, ci = 0;
            for (int k = 0; k < len / 2; ++k) {
                const size_t a = size_t(i + k), b = a + size_t(len / 2);
                const double xr = re[b] * cr - im[b] * ci; const double xi = re[b] * ci + im[b] * cr;
                re[b] = float(re[a] - xr); im[b] = float(im[a] - xi); re[a] = float(re[a] + xr); im[a] = float(im[a] + xi);
                const double t = cr * wr - ci * wi; ci = cr * wi + ci * wr; cr = t;
            }
        }
    }
}

void estimateF0(const std::vector<float>& x, double sr, double& f0, double& conf) {
    const int len = int(x.size());
    double best = 0; int bestAt = 0; const int W = std::min(len, 4096);
    const int hop = std::max(1, W / 2);
    for (int s = 0; s + W <= len; s += hop) {
        double e = 0;
        for (int i = s; i < s + W; ++i) e += double(x[size_t(i)]) * x[size_t(i)];
        if (e > best) { best = e; bestAt = s; }
    }
    const float* seg = x.data() + bestAt;
    const int segLen = std::min(W, len - bestAt);
    const int lo = int(std::floor(sr / 1000)); const int hi = std::min(W - 2, int(std::ceil(sr / 50)));
    double e0 = 0; for (int i = 0; i < segLen; ++i) e0 += double(seg[i]) * seg[i];
    if (e0 <= 1e-9) { f0 = 110; conf = 0; return; }
    int bl = 0; double bv = 0;
    for (int lag = lo; lag <= hi; ++lag) {
        double s = 0; for (int i = 0; i + lag < segLen; ++i) s += double(seg[i]) * seg[i + lag];
        const double v = s / e0;
        if (v > bv) { bv = v; bl = lag; }
    }
    if (!bl || bv < 0.45) { f0 = 110; conf = bv; return; }
    f0 = sr / bl; conf = bv;
}

}  // namespace

bool isXcoreKind(const std::string& kind) { return kind == "resonx" || kind == "specdrive" || kind == "fizmo"; }

Patch compile(const std::string& kind, const NumFn& get, const StrFn& str, double bpm) {
    Patch c;
    common(c, get, str, bpm);
    if (kind == "resonx") {
        c.algo = 0;
        c.tim = c.tim2 = EnvSpec{0.001, 0.3, 0, 0.3};
        const std::string mat = str("material");
        const double* base = kMaterials[0].r;
        for (const auto& m : kMaterials) if (mat == m.id) { base = m.r; break; }
        const int n = std::max(2, std::min(12, int(jround(orNum(get("modes"), 8)))));
        const double inh = bip(get("inharm")) * 0.12;
        const double tilt = bip(get("bright")) * 1.4;
        const double t60 = 0.05 * std::pow(240, unit(get("decay")));
        const double damp = unit(get("damp")) * 1.6;
        Rx& r = c.rx;
        r.ratios.clear(); r.gains.clear(); r.t60s.clear();
        for (int k = 0; k < n; ++k) {
            const double r0 = base[k];
            const double rr = r0 * std::pow(r0, inh);
            r.ratios.push_back(rr);
            r.gains.push_back(std::pow(rr / base[0], tilt - 0.7));
            r.t60s.push_back(t60 / std::pow(std::max(1.0, rr / base[0]), damp));
        }
        r.exc = std::max(0, indexOf(str("exciter"), kRxExciters));
        r.hard = unit(get("hardness"));
        r.exDecay = 0.002 + std::pow(unit(get("noiseDecay")), 2) * 0.2;
        r.pos = 0.02 + unit(get("position")) * 0.48;
        r.velHard = unit(get("velHard"));
        r.tension = unit(get("tension")) * 0.6;
        r.tensDecay = 0.01 + std::pow(unit(get("tensDecay")), 2) * 0.8;
        r.relMul = 1 / (1 + std::pow(unit(get("mute")), 2) * 60);
        r.wgMix = unit(get("tube"));
        r.wgFb = std::min(0.995, unit(get("tubeFb")) * 0.995);
        r.wgDamp = std::min(0.92, unit(get("tubeDamp")) * 0.92);
        std::string tt = str("tubeTune");
        if (tt.empty()) tt = "×1";
        const std::string times = "×";
        if (tt.compare(0, times.size(), times) == 0) tt = tt.substr(times.size());
        double tv = 0;
        try { tv = std::stod(tt); } catch (...) { tv = 0; }
        r.wgTune = orNum(tv, 1);
    } else if (kind == "specdrive") {
        c.algo = 1;
        c.tim = c.tim2 = timEnv(get("tA"), get("tD"), get("tS"), get("tR"));
        Sd& d = c.sd;
        d.P = kSdP;
        d.count = std::max(1, std::min(kSdP, int(jround(orNum(get("count"), 32)))));
        d.morph = unit(get("morph")); d.scan = unit(get("scan"));
        const double x = orNum(get("speed"), 0);
        d.speed = x <= 64 ? std::pow(x / 64, 2) : 1 + ((x - 64) / 63) * 3;
        d.freeze = get("freeze") > 0.5; d.loop = get("loop") > 0.5;
        d.dyn = unit(get("dyn")); d.scanRand = unit(get("scanRand")) * 0.5;
        d.harm = unit(get("harm")); d.stretch = std::pow(2, bip(get("stretch")) * 0.35); d.shift = bip(get("shift")) * 400;
        d.odd = std::min(1.0, 1 - bip(get("oddEven"))); d.even = std::min(1.0, 1 + bip(get("oddEven")));
        d.tilt = bip(get("tilt")) * 1.2;
        d.lowCut = jround(orNum(get("lowCut"), 1)); d.highCut = jround(orNum(get("highCut"), kSdP));
        d.blur = 0.002 + std::pow(unit(get("blur")), 2) * 1.5;
        d.scanEnv = bip(get("scanEnv")); d.morphEnv = bip(get("morphEnv")); d.velScan = unit(get("velScan")) * 0.5;
    } else {
        c.algo = 2;
        c.tim = c.tim2 = timEnv(get("tA"), get("tD"), get("tS"), get("tR"));
        const double det = unit(get("l2Det")) * 50;
        Tw& t = c.tw;
        const char* waves[4] = {"waveA", "waveB", "waveC", "waveD"};
        for (int i = 0; i < 4; ++i) t.tabs[i] = std::max(0, indexOf(str(waves[i]), kWaves));
        t.pos = unit(get("pos")); t.posEnv = bip(get("posEnv")); t.posLfo = unit(get("posLfo")) * 0.6;
        t.step = unit(get("step")); t.drift = unit(get("drift"));
        t.vmode = std::max(0, indexOf(str("vmode"), kFzVector));
        t.x = unit(get("x")); t.y = unit(get("y"));
        const char* px[4] = {"x", "x1", "x2", "x3"};
        const char* py[4] = {"y", "y1", "y2", "y3"};
        for (int i = 0; i < 4; ++i) { t.pts[i][0] = unit(get(px[i])); t.pts[i][1] = unit(get(py[i])); }
        t.vtime = egSec(get("vtime"), 8);
        t.orbit = 0.02 * std::pow(300, unit(get("orbit"))); t.orbitR = unit(get("orbitR")) * 0.5;
        t.vecLfo = unit(get("vecLfo")) * 0.5;
        t.layers = str("layers") == "2" ? 2 : 1;
        double oct = 0;
        try { oct = std::stod(str("l2Oct")); } catch (...) { oct = 0; }
        t.l2Mul = std::pow(2, orNum(oct, 0) + det / 1200);
        t.l2Lvl = unit(get("l2Lvl"));
        t.sub = unit(get("sub"));
    }
    return c;
}

Fingerprint analyzeSample(const float* in, size_t inLen, double sr, const std::string& name, double forceF0) {
    constexpr int N = 4096;
    const size_t len = std::min(inLen, size_t(jround(sr * 12)));
    std::vector<float> x(in, in + len);
    double f0 = 110, conf = 0;
    if (forceF0 > 0) { f0 = forceF0; conf = 1; } else estimateF0(x, sr, f0, conf);
    const int P = kSdP, F = kSdFrames;
    std::vector<float> win(N), re(N), im(N);
    for (int i = 0; i < N; ++i) win[size_t(i)] = float(0.5 - 0.5 * std::cos((2 * kPi * i) / (N - 1)));
    std::vector<double> frames(size_t(F * P * 2), 0.0);
    const double binHz = sr / N;
    double peak = 0;
    std::vector<std::vector<double>> levels;
    for (int f = 0; f < F; ++f) {
        const double c = F == 1 ? len / 2.0 : (double(f) / (F - 1)) * std::max(0.0, double(len) - N) + N / 2.0;
        const long s0 = std::max(0L, long(jround(c - N / 2.0)));
        for (int i = 0; i < N; ++i) { const size_t k = size_t(s0 + i); re[size_t(i)] = float((k < len ? double(x[k]) : 0.0) * win[size_t(i)]); im[size_t(i)] = 0; }
        fftF(re, im);
        auto mag = [&](int k) { return std::hypot(double(re[size_t(k)]), double(im[size_t(k)])); };
        std::vector<double> lv;
        for (int n = 1; n <= P; ++n) {
            const int lo = std::max(1, int(std::floor(((n - 0.5) * f0) / binHz))); const int hi = std::min(N / 2 - 2, int(std::ceil(((n + 0.5) * f0) / binHz)));
            int bk = -1; double bm = 0;
            for (int k = lo; k <= hi; ++k) { const double m = mag(k); if (m > bm) { bm = m; bk = k; } }
            double ratio = n, amp = 0;
            if (bk > 0) {
                const double a = mag(bk - 1), b = bm, g = mag(bk + 1);
                const double den = a - 2 * b + g;
                const double d = den != 0 ? (0.5 * (a - g)) / den : 0;
                ratio = ((bk + d) * binHz) / f0;
                amp = b;
            }
            frames[size_t((f * P + n - 1) * 2)] = ratio;
            lv.push_back(amp);
            peak = std::max(peak, amp);
        }
        levels.push_back(std::move(lv));
    }
    double eMax = 1e-12;
    for (const auto& lv : levels) { double e = 0; for (double v : lv) e += v * v; eMax = std::max(eMax, e); }
    const double g = peak > 0 ? 1 / std::sqrt(eMax) : 0;
    for (int f = 0; f < F; ++f) for (int n = 0; n < P; ++n) frames[size_t((f * P + n) * 2 + 1)] = jround(levels[size_t(f)][size_t(n)] * g * 10000) / 10000;
    for (size_t i = 0; i < frames.size(); i += 2) frames[i] = jround(frames[i] * 10000) / 10000;
    Fingerprint fp;
    fp.name = name;
    fp.f0 = jround(f0 * 100) / 100; fp.conf = jround(conf * 100) / 100; fp.dur = jround((double(len) / sr) * 1000) / 1000;
    fp.nFrames = F; fp.P = P;
    fp.frames.assign(frames.begin(), frames.end());
    return fp;
}

}  // namespace xcore

// ---- the Engine -------------------------------------------------------------------------------------------------------

nlohmann::ordered_json specDataJson(const xcore::Fingerprint& fp) {
    nlohmann::ordered_json j;
    j["f0"] = fp.f0; j["conf"] = fp.conf; j["dur"] = fp.dur; j["nFrames"] = fp.nFrames; j["P"] = fp.P;
    auto& a = j["frames"] = nlohmann::ordered_json::array();
    for (float v : fp.frames) a.push_back(double(v));
    j["name"] = fp.name;
    return j;
}

std::shared_ptr<const xcore::Fingerprint> specDataFrom(const nlohmann::ordered_json& j) {
    if (!j.is_object() || !j.contains("frames") || !j["frames"].is_array() || j["frames"].empty()) return nullptr;
    auto fp = std::make_shared<xcore::Fingerprint>();
    fp->name = j.value("name", std::string());
    fp->f0 = j.value("f0", 110.0); fp->conf = j.value("conf", 1.0); fp->dur = j.value("dur", 1.0);
    fp->nFrames = j.value("nFrames", 0); fp->P = j.value("P", xcore::kSdP);
    for (const auto& v : j["frames"]) fp->frames.push_back(v.is_number() ? float(v.get<double>()) : 0.f);
    if (fp->P != xcore::kSdP || fp->nFrames <= 0 || fp->frames.size() < size_t(fp->nFrames * fp->P * 2)) return nullptr;
    return fp;
}

namespace {

class XcoreEngine : public Engine {
public:
    explicit XcoreEngine(const EngineSpec& s) : Engine(s) {}
    void prepare(double sr) override {
        sr_ = sr;
        core_ = std::make_unique<xcore::Core>(sr);
        bl_.assign(8192, 0.f);
        br_.assign(8192, 0.f);
        fx_.prepare(sr, 8192);
        refresh(true);
    }
    void startNote(int note, float vel) override { if (core_) core_->on(note, vel, core_->clock); }
    void noteOff(int note) override { if (core_) core_->off(note, core_->clock); }
    void allNotesOff() override { if (core_) { core_->clearEvents(); core_->allOff(); } }
    void panic() override { if (core_) core_->panic(); fx_.clear(); }
    bool setSpecData(const nlohmann::ordered_json& j) override {
        auto fp = specDataFrom(j);
        std::atomic_store(&loaded_, fp);
        markDirty();
        return fp != nullptr || j.is_null();
    }
    nlohmann::ordered_json specData() const override {
        auto fp = std::atomic_load(&loaded_);
        return fp ? specDataJson(*fp) : nlohmann::ordered_json();
    }

protected:
    void update() override {
        if (!core_) return;
        auto get = [this](const char* id) { return n(id); };
        auto str = [this](const char* id) { return s(id); };
        const xcore::Patch p = xcore::compile(spec_.kind, get, str, bpm());
        if (p.algo == 1) {
            auto fpOf = [this](const std::string& name) -> std::shared_ptr<const xcore::Fingerprint> {
                if (name == "LOADED SAMPLE") {
                    auto l = std::atomic_load(&loaded_);
                    if (l) return l;
                    return std::shared_ptr<const xcore::Fingerprint>(&xcore::builtinFingerprint("VOX AH"), [](const xcore::Fingerprint*) {});
                }
                return std::shared_ptr<const xcore::Fingerprint>(&xcore::builtinFingerprint(name), [](const xcore::Fingerprint*) {});
            };
            core_->setBlob(fpOf(s("srcA")), fpOf(s("srcB")));
        }
        core_->setPatch(p);
        dsp::FxSettings fx;
        fx.drive = p.drive; fx.chorusDepth = p.chorus; fx.chorusRate = 0.5; fx.delayDiv = p.delayDiv;
        fx.delayFb = p.delayFb; fx.delayMix = p.delayMix; fx.revMix = p.revMix;
        fx_.set(fx, bpm());
    }
    void render(float* L, float* R, int n) override {
        if (!core_) return;
        n = std::min(n, int(bl_.size()));
        const bool live = core_->anyActive();
        if (!live && quiet_ > sr_ * 4) return;
        quiet_ = live ? 0 : quiet_ + n;
        core_->render(bl_.data(), br_.data(), n);
        fx_.process(bl_.data(), br_.data(), n);
        for (int i = 0; i < n; ++i) { L[i] += bl_[size_t(i)]; R[i] += br_[size_t(i)]; }
    }

private:
    std::unique_ptr<xcore::Core> core_;
    std::shared_ptr<const xcore::Fingerprint> loaded_;
    std::vector<float> bl_, br_;
    dsp::FxRack fx_;
    double quiet_ = 0;
};

}  // namespace

std::unique_ptr<Engine> makeXcore(const EngineSpec& s) { return std::make_unique<XcoreEngine>(s); }

nlohmann::ordered_json analyzeSpecSample(const float* mono, size_t n, double sr, const std::string& name) {
    return specDataJson(xcore::analyzeSample(mono, n, sr, name));
}

}  // namespace maxdesk::synth
