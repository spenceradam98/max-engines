// PROTEUS: the two-layer ROM-player voice (harmonic tables, attack transients, brightness, AHDSR, Z-plane filter).
#include "synth_engines.hpp"

namespace maxdesk::synth {

using namespace dsp;

namespace {

struct Rom { const char* id; std::vector<float> h; const char* tr; double perc, bright; bool ens; };
const std::vector<Rom>& rom() {
    static const std::vector<Rom> r = {
    {"GRAND PIANO", {1, 0.55, 0.32, 0.22, 0.12, 0.09, 0.05, 0.04, 0.025, 0.02, 0.012}, "hammer", 1.8, 0.85, false},
    {"BRIGHT PIANO", {1, 0.7, 0.5, 0.38, 0.28, 0.2, 0.14, 0.1, 0.07, 0.05, 0.04, 0.03}, "hammer", 1.4, 1, false},
    {"E.PIANO", {1, 0.12, 0.05, 0.22, 0.02, 0.01, 0.08}, "tine", 1.6, 0.7, false},
    {"VIBES", {1, 0, 0, 0.32, 0, 0, 0, 0, 0, 0.12}, "mallet", 2.2, 0.8, false},
    {"MARIMBA", {1, 0, 0, 0.42, 0, 0, 0, 0, 0, 0.06}, "mallet", 0.55, 0.65, false},
    {"BELL", {1, 0, 0.6, 0, 0.4, 0.15, 0.3, 0, 0.2, 0, 0.15, 0.1}, "mallet", 3.5, 1, false},
    {"ORGAN", {1, 0.8, 0.6, 0.5, 0, 0.35, 0, 0.3}, "click", 0, 0.9, false},
    {"PIPE ORGAN", {1, 0.6, 0.45, 0.3, 0.25, 0.2, 0.12, 0.1, 0.08, 0.05}, "chiff", 0, 0.8, false},
    {"STRINGS", {1, 0.5, 0.33, 0.25, 0.2, 0.17, 0.14, 0.12, 0.1, 0.09, 0.08, 0.07}, "bow", 0, 0.6, true},
    {"SOLO VIOLIN", {1, 0.6, 0.45, 0.35, 0.3, 0.22, 0.18, 0.15, 0.12, 0.1}, "bow", 0, 0.75, false},
    {"CELLO", {1, 0.75, 0.5, 0.4, 0.28, 0.2, 0.15, 0.1}, "bow", 0, 0.5, false},
    {"CHOIR", {1, 0.35, 0.6, 0.15, 0.4, 0.05, 0.1, 0.02, 0.08}, "breath", 0, 0.45, true},
    {"VOX", {1, 0.2, 0.75, 0.1, 0.5, 0.05, 0.05, 0.12}, "breath", 0, 0.55, false},
    {"BRASS", {1, 0.8, 0.7, 0.6, 0.5, 0.42, 0.35, 0.3, 0.24, 0.2, 0.16, 0.12}, "blat", 0, 0.8, true},
    {"TRUMPET", {1, 0.9, 0.8, 0.65, 0.55, 0.45, 0.35, 0.28, 0.2, 0.15}, "blat", 0, 0.95, false},
    {"FRENCH HORN", {1, 0.5, 0.25, 0.12, 0.06, 0.03}, "blat", 0, 0.4, false},
    {"SAX", {1, 0.85, 0.6, 0.55, 0.42, 0.35, 0.25, 0.2, 0.15}, "breath", 0, 0.75, false},
    {"FLUTE", {1, 0.25, 0.1, 0.04, 0.02}, "breath", 0, 0.6, false},
    {"PAN FLUTE", {1, 0.08, 0.15, 0.02}, "chiff", 0, 0.5, false},
    {"CLARINET", {1, 0.02, 0.6, 0.02, 0.35, 0.02, 0.2, 0.01, 0.1}, "breath", 0, 0.6, false},
    {"OBOE", {0.6, 1, 0.8, 0.5, 0.35, 0.25, 0.15}, "breath", 0, 0.75, false},
    {"ACOU BASS", {1, 0.55, 0.25, 0.1, 0.05}, "pluck", 1.4, 0.45, false},
    {"FRETLESS", {1, 0.6, 0.2, 0.12, 0.05}, "pluck", 2.5, 0.5, false},
    {"SLAP BASS", {1, 0.8, 0.6, 0.45, 0.35, 0.25, 0.2, 0.15}, "slap", 1, 0.9, false},
    {"SYNTH BASS", {1, 0.5, 0.33, 0.25, 0.2, 0.16, 0.14, 0.12}, "none", 0, 0.6, false},
    {"NYLON GTR", {1, 0.5, 0.25, 0.18, 0.1, 0.06, 0.04}, "pluck", 1.8, 0.6, false},
    {"STEEL GTR", {1, 0.7, 0.5, 0.4, 0.3, 0.22, 0.15, 0.1, 0.08}, "pluck", 2, 0.85, false},
    {"HARP", {1, 0.3, 0.1, 0.05}, "pluck", 2.6, 0.6, false},
    {"KALIMBA", {1, 0, 0, 0, 0.15, 0, 0.05}, "mallet", 1.2, 0.7, false},
    {"DIGI PAD", {1, 0.3, 0.5, 0.2, 0.4, 0.1, 0.3, 0.05, 0.2}, "none", 0, 0.7, true},
    {"ANALOG PAD", {1, 0.5, 0.33, 0.25, 0.2, 0.16, 0.14, 0.12, 0.11, 0.1}, "none", 0, 0.5, true},
    {"SAW", {1, 0.5, 0.33333, 0.25, 0.2, 0.16667, 0.14286, 0.125, 0.11111, 0.1, 0.09091, 0.08333, 0.07692, 0.07143, 0.06667, 0.0625, 0.05882, 0.05556, 0.05263, 0.05, 0.04762, 0.04545, 0.04348, 0.04167, 0.04, 0.03846, 0.03704, 0.03571, 0.03448, 0.03333, 0.03226, 0.03125}, "none", 0, 1, false},
    {"SQUARE", {1, 0, 0.33333, 0, 0.2, 0, 0.14286, 0, 0.11111, 0, 0.09091, 0, 0.07692, 0, 0.06667, 0, 0.05882, 0, 0.05263, 0, 0.04762, 0, 0.04348, 0, 0.04, 0, 0.03704, 0, 0.03448, 0, 0.03226, 0}, "none", 0, 1, false},
    {"SINE", {1}, "none", 0, 1, false},
    {"NOISE", {}, "noise", 0, 1, false},
    };
    return r;
}
const Rom& romFor(const std::string& id) {
    for (const auto& r : rom())
        if (id == r.id) return r;
    for (const auto& r : rom())
        if (std::string(r.id) == "SAW") return r;
    return rom().front();
}
struct Transient { double f, mul, q, len, lvl; };
bool transientFor(const std::string& t, Transient& o) {
    static const std::pair<const char*, Transient> T[] = {
        {"hammer", {3500, 0, 0.8, 0.025, 0.35}}, {"tine", {6000, 0, 2, 0.012, 0.25}}, {"mallet", {2500, 0, 1.5, 0.015, 0.3}},
        {"click", {4000, 0, 1, 0.006, 0.25}},    {"chiff", {0, 3, 3, 0.07, 0.3}},     {"bow", {0, 4, 1.2, 0.12, 0.18}},
        {"breath", {0, 2, 1.5, 0.1, 0.2}},       {"blat", {0, 2, 2, 0.04, 0.25}},     {"pluck", {5000, 0, 0.9, 0.01, 0.4}},
        {"slap", {2200, 0, 1.2, 0.02, 0.6}}};
    for (const auto& [k, v] : T)
        if (t == k) { o = v; return true; }
    return false;
}
double envSec(double x, double max = 16) { return 0.002 + std::pow(clampd(x, 0, 99) / 99, 2.2) * max; }
constexpr double kVowels[3][2] = {{730, 1090}, {270, 2290}, {300, 870}};

/// Delay → attack (linear, or exponential when reversed) → hold → decay toward sustain → exponential release.
struct Ahdsr {
    enum St { Off, Wait, Att, Hold, Dec, Rel } st = Off;
    double v = 0, lvl = 1, sus = 0, aInc = 0, dK = 0, rK = 0, expK = 1;
    long wait = 0, hold = 0;
    bool expo = false;
    void start(double sr, double delay, double a, bool ex, double h, double d, double lv, double s) {
        lvl = lv; sus = std::max(1e-4, lv * s); expo = ex;
        wait = long(delay * sr); hold = long(h * sr);
        const double n = std::max(1.0, (a + kDeClick) * sr);
        v = ex ? 1e-4 : std::min(v, 1e-4);
        aInc = (lv - v) / n;
        expK = std::pow(std::max(2e-4, lv) / 1e-4, 1 / n);
        dK = 1 - std::exp(-4 / std::max(1.0, d * sr));
        st = wait > 0 ? Wait : Att;
    }
    void release(double sr, double r) {
        if (st == Off) return;
        rK = 1 - std::exp(-std::log(std::max(2e-4, v) / 1e-4) / std::max(1.0, std::max(kDeClick, r) * sr));
        st = Rel;
    }
    float next() {
        switch (st) {
            case Wait: if (--wait <= 0) st = Att; break;
            case Att:
                v = expo ? v * expK : v + aInc;
                if (v >= lvl) { v = lvl; st = hold > 0 ? Hold : Dec; }
                break;
            case Hold: if (--hold <= 0) st = Dec; break;
            case Dec: v += (sus - v) * dK; break;
            case Rel: v -= v * rK; if (v < 1.2e-4) { v = 0; st = Off; } break;
            default: break;
        }
        return float(v);
    }
};

struct Layer {
    bool on = false, noise = false;
    const Rom* r = nullptr;
    TablePtr tab;
    double f = 440, ph[2]{0, 0}, det[2]{1, 1}, gain[2]{1, 0};
    int copies = 1;
    Svf bright, tbp;
    double bf = 1000, bTarget = 1000, bK = 0;
    long bDelay = 0, waitN = 0;
    bool hasTr = false;
    double trLvl = 0, trPeak = 0, trUp = 0, trK = 0;
    long trN = 0;
    float panL = 1, panR = 1;
    Ahdsr amp;
    double R = 0.1;
};

struct PVoice : VoiceBase {
    Layer l[2];
    Rng rng{3};
    Svf z[2][2];
    double tAge = 0, feDet = 0, feK = 0;
    double ratio = 1, ratioTarget = 1, ratioK = 1;
    bool layersActive() const { return (l[0].on && l[0].amp.st != Ahdsr::Off) || (l[1].on && l[1].amp.st != Ahdsr::Off); }
};

class Proteus : public PolyEngine<PVoice> {
public:
    explicit Proteus(const EngineSpec& s) : PolyEngine(s, 32) {}

protected:
    void update() override {
        voiceSetup(0.08, 2);
        const double pn = clampd(n("pan"), -64, 63) / 64;
        panL_ = float(std::cos((pn + 1) * kPi / 4) * 1.41421356);
        panR_ = float(std::sin((pn + 1) * kPi / 4) * 1.41421356);
        outGain_ = clampd(n("level"), 0, 100) / 100;
        FxSettings f;
        f.chorusDepth = n("chorusDepth");
        f.chorusRate = 0.5;
        f.revMix = n("revMix");
        fx_.set(f, bpm());
        const auto& zt = s("zType");
        zType_ = zt == "OFF" ? 0 : zt == "HIGHPASS" ? 2 : zt == "BANDPASS" ? 3 : zt == "VOWEL" ? 4 : zt == "PHASER" ? 5 : 1;
    }
    void setupLayer(Layer& L, char k, int note, float velo, double gain) {
        auto id = [k](const char* x) { static thread_local std::string t; t = std::string(1, k) + x; return t.c_str(); };
        L.on = true;
        L.r = &romFor(s(id("Wave")));
        L.noise = L.r->h.empty();
        if (!L.noise) {
            const std::string key = std::string("prot") + L.r->id;
            const Rom* r = L.r;
            L.tab = cachedTable(key, [r] { std::vector<float> a(r->h.size() + 1, 0.f); for (size_t i = 0; i < r->h.size(); ++i) a[i + 1] = r->h[i]; return tableFromHarmonics(a); });
        }
        L.f = mtof(note) * std::pow(2.0, (clampd(n(id("Coarse")), -36, 36) + clampd(n(id("Fine")), -64, 64) / 100) / 12);
        const double chorus = clampd(n(id("Chorus")), 0, 100) / 100;
        L.copies = chorus > 0 || L.r->ens ? 2 : 1;
        const double spread = (chorus > 0 ? chorus : 0.25) * 14;
        L.det[0] = L.copies > 1 ? cents(-spread) : 1;
        L.det[1] = cents(spread);
        L.gain[0] = L.gain[1] = L.copies > 1 ? 0.6 : 1;
        L.ph[0] = 0; L.ph[1] = 0.37;
        const double open = std::min(18000.0, L.f * (2 + L.r->bright * 26 * (0.5 + velo * 0.5)));
        L.bf = open;
        L.bTarget = L.r->perc > 0 ? std::max(L.f * 1.5, open * 0.25) : open;
        L.bK = L.r->perc > 0 ? 1 - std::exp(-1 / (L.r->perc * 0.35 * sr_)) : 0;
        L.waitN = long(clampd(n(id("Delay")), 0, 1000) / 1000 * sr_);
        L.bDelay = L.waitN + long(0.02 * sr_);
        L.bright.reset();
        const bool rev = b(id("Rev"));
        Transient tr{};
        L.hasTr = !rev && transientFor(L.r->tr, tr);
        if (L.hasTr) {
            L.tbp.reset();
            L.tbp.set(std::min(16000.0, tr.f > 0 ? tr.f : L.f * tr.mul), tr.q, sr_);
            L.trPeak = tr.lvl * velo;
            L.trLvl = 0;
            L.trUp = L.trPeak / std::max(1.0, 0.002 * sr_);
            L.trN = long(0.004 * sr_);
            L.trK = 1 - std::exp(-3 / std::max(1.0, tr.len * sr_));
        }
        const double pan = clampd(n(id("Pan")), -7, 7) / 7;
        L.panL = float(std::cos((pan + 1) * kPi / 4) * 1.41421356);
        L.panR = float(std::sin((pan + 1) * kPi / 4) * 1.41421356);
        const double A = rev ? std::max(envSec(n(id("A")), 8), 0.6) : envSec(n(id("A")), 8);
        const double H = clampd(n(id("H")), 0, 99) / 99 * 2, D = envSec(n(id("D")), 16), S = clampd(n(id("S")), 0, 99) / 99;
        const double lvl = gain * clampd(n(id("Level")), 0, 127) / 127;
        const double sus = L.r->perc > 0 ? std::min(S, 0.0001 + S * 0.2) : S;
        const double dec = L.r->perc > 0 ? std::min(D, L.r->perc) : D;
        L.amp.start(sr_, clampd(n(id("Delay")), 0, 1000) / 1000, A, rev, H, dec, lvl, sus);
        L.R = envSec(n(id("R")), 16);
    }
    void start(PVoice& v, int note, float vel, bool fresh, bool slide, double glide) override {
        if (slide && !fresh) {
            v.ratioTarget = mtof(note) / mtof(v.note);
            v.ratioK = 1 - std::exp(-1 / std::max(1.0, glide / 3 * sr_));
            v.note = note;
            return;
        }
        (void)fresh;
        v.ratio = v.ratioTarget = v.ratioK = 1;
        v.rng = Rng(uint32_t(note * 977 + pool_.clock));
        const double sense = clampd(n("velSense"), 0, 100) / 100;
        const double gain = clampd(1 - sense + sense * vel, 0.05, 1);
        const bool sec = b("sOn");
        double pg = 1, sg = sec ? 1 : 0;
        const auto& xm = s("xMode");
        if (sec && xm == "XFADE") { pg = 1 - vel * 0.85; sg = 0.15 + vel * 0.85; }
        if (sec && xm == "XSWITCH") { const bool hi = vel * 127 >= clampd(n("xPoint"), 0, 127); pg = hi ? 0 : 1; sg = hi ? 1 : 0; }
        v.l[0].on = v.l[1].on = false;
        if (pg > 0) setupLayer(v.l[0], 'p', note, vel, gain * pg);
        if (sg > 0) setupLayer(v.l[1], 's', note, vel, gain * sg * 0.85);
        for (auto& c : v.z) c[0].reset(), c[1].reset();
        v.tAge = 0;
        v.feDet = clampd(n("fEnv"), -100, 100) / 100 * 3600;
        v.feK = 1 - std::exp(-3 / std::max(1.0, envSec(n("fDecay"), 8) * sr_));
        v.amp.gate(sr_, 1, 0.001, 1, 1);  // the voice gate; the layers carry the level
    }
    void release(PVoice& v) override {
        for (auto& L : v.l)
            if (L.on) L.amp.release(sr_, L.R);
    }
    void renderVoice(PVoice& v, float* outL, float* outR, int nf) override {
        const double fc = clampd(n("cutoff"), 40, 18000), q = 0.5 + clampd(n("reso"), 0, 100) / 100 * 14, m = clampd(n("zMorph"), 0, 100) / 100;
        const double l1Rate = clampd(n("lfo1Rate"), 0.05, 15), l1Pitch = clampd(n("lfo1Pitch"), 0, 100) / 100 * 120;
        const double l1Delay = clampd(n("lfo1Delay"), 0, 100) / 100 * 2 + 0.01;
        const double l2Rate = clampd(n("lfo2Rate"), 0.05, 15), l2Cut = clampd(n("lfo2Cut"), 0, 100) / 100 * 2400, l2Amp = clampd(n("lfo2Amp"), 0, 100) / 100 * 0.5;
        const double bendC = bend() * 100;
        if (v.amp.stage == Env::Release)  // stolen
            for (auto& L : v.l)
                if (L.on && L.amp.st != Ahdsr::Rel) L.amp.release(sr_, kDeClick * 2);
        double vf[2] = {kVowels[0][0], kVowels[0][1]};
        if (zType_ == 4) {
            const double seg = std::min(1.999, m * 2);
            const int i = int(seg);
            const double f = seg - i;
            for (int k = 0; k < 2; ++k) vf[k] = kVowels[i][k] + (kVowels[i + 1][k] - kVowels[i][k]) * f;
        }
        for (int i = 0; i < nf; ++i) {
            const double t = lfoT_ + double(i) / sr_;
            const double lfo1 = std::sin(kTau * frac(t * l1Rate)), ph2 = frac(t * l2Rate);
            const double lfo2 = ph2 < 0.25 ? ph2 * 4 : ph2 < 0.75 ? 2 - ph2 * 4 : ph2 * 4 - 4;
            const double vib = lfo1 * l1Pitch * std::min(1.0, v.tAge / l1Delay);
            v.tAge += 1 / sr_;
            v.ratio += (v.ratioTarget - v.ratio) * v.ratioK;
            const double pm = cents(vib + bendC) * v.ratio;
            float sL = 0, sR = 0;
            for (auto& L : v.l) {
                if (!L.on || L.amp.st == Ahdsr::Off) continue;
                const float a = L.amp.next();
                if (L.waitN > 0) { --L.waitN; continue; }
                float x = 0;
                if (L.noise) x = v.rng.next() * 0.5f;
                else
                    for (int c = 0; c < L.copies; ++c) {
                        const double f = L.f * L.det[c] * pm;
                        x += L.tab->read(L.ph[c], f, sr_) * float(L.gain[c]);
                        L.ph[c] = frac(L.ph[c] + f / sr_);
                    }
                if (L.bDelay > 0) --L.bDelay;
                else L.bf += (L.bTarget - L.bf) * L.bK;
                if ((i & 15) == 0) L.bright.set(L.bf, 1.06, sr_);
                x = L.bright.run(x, FMode::LP);
                if (L.hasTr) {
                    if (L.trUp > 0 && L.trLvl < L.trPeak) L.trLvl = std::min(L.trPeak, L.trLvl + L.trUp);
                    else if (L.trN > 0) --L.trN;
                    else L.trLvl -= L.trLvl * L.trK;
                    x += L.tbp.run(v.rng.next(), FMode::BP) * float(L.trLvl);
                    if (L.trLvl < 1e-5 && L.trN <= 0) L.hasTr = false;
                }
                x *= a;
                sL += x * L.panL;
                sR += x * L.panR;
            }
            if ((i & 15) == 0) {
                v.feDet -= v.feDet * v.feK * 16;
                const double det = cents(v.feDet + lfo2 * l2Cut);
                for (auto& c : v.z) switch (zType_) {
                    case 4:
                        c[0].set(vf[0] * det, qFromDb(4 + q), sr_);
                        c[1].set(vf[1] * det, qFromDb(4 + q), sr_);
                        break;
                    case 5:
                        c[0].set(fc * 0.5 * det, 0.3 + q * 0.3, sr_);
                        c[1].set(fc * (0.6 + m * 3) * det, 0.3 + q * 0.3, sr_);
                        break;
                    case 0: break;
                    default: c[0].set(fc * det, zType_ == 1 || zType_ == 2 ? qFromDb(q) : q, sr_);
                }
            }
            auto zf = [&](float x, Svf* z) -> float {
                switch (zType_) {
                    case 0: return x;
                    case 2: return z[0].run(x, FMode::HP);
                    case 3: return z[0].run(x, FMode::BP);
                    case 4: return z[0].run(x, FMode::BP) + z[1].run(x, FMode::BP) + x * 0.1f;
                    case 5: return x * 0.6f + z[1].run(z[0].run(x, FMode::AP), FMode::AP) * 0.6f;
                    default: return z[0].run(x, FMode::LP);
                }
            };
            const float trem = float(1 + lfo2 * l2Amp);
            outL[i] += zf(sL, v.z[0]) * trem * panL_;
            outR[i] += zf(sR, v.z[1]) * trem * panR_;
        }
        if (!v.layersActive()) { v.amp.stage = Env::Idle; v.amp.v = 0; }
    }
    void render(float* L, float* R, int nf) override {
        PolyEngine::render(L, R, nf);
        lfoT_ += double(nf) / sr_;
        if (lfoT_ > 3600) lfoT_ -= 3600;
    }

    int zType_ = 1;
    double lfoT_ = 0;
    float panL_ = 1, panR_ = 1;
};

}  // namespace

std::unique_ptr<Engine> makeProteus(const EngineSpec& s) { return std::make_unique<Proteus>(s); }

}  // namespace maxdesk::synth
