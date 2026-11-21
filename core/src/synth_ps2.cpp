// PS2: the SPU2 core. 48 voices streaming SPU-ADPCM block by block, a 14-bit pitch register, 4-point Gaussian
// interpolation, the 15-bit hardware ADSR, PMON, the LFSR noise generator, the reverb unit at 24 kHz, the post filter
// and the driver helpers (layer, vibrato, tremolo, sweep, glide). The sample bank is the embedded ADPCM image;
// ENC / CRUNCH variants are re-encoded off the audio thread.
#include "synth_engines.hpp"

#include <map>
#include <mutex>
#include <thread>

#include <nlohmann/json.hpp>

namespace maxdesk::synth {

namespace data {
extern const unsigned char kPs2Index[];
extern const unsigned long kPs2IndexSize;
extern const unsigned char kPs2Adpcm[];
extern const unsigned long kPs2AdpcmSize;
}  // namespace data

using namespace dsp;

namespace {

constexpr int kNV = 48;
constexpr int kF0[8] = {0, 60, 115, 98, 122, 0, 0, 0};
constexpr int kF1[8] = {0, 0, -52, -55, -60, 0, 0, 0};

// ---- ADPCM ------------------------------------------------------------------------------------------------------------
std::vector<float> decodeAdpcm(const uint8_t* bytes, size_t len) {
    const size_t blocks = len >> 4;
    std::vector<float> out(blocks * 28);
    int s1 = 0, s2 = 0;
    for (size_t b = 0; b < blocks; ++b) {
        const uint8_t* o = bytes + b * 16;
        int shift = o[0] & 15;
        if (shift > 12) shift = 9;
        const int f = (o[0] >> 4) & 7;
        for (int i = 0; i < 28; ++i) {
            const int nb = (i & 1) ? (o[2 + (i >> 1)] >> 4) : (o[2 + (i >> 1)] & 15);
            int s = int16_t(uint16_t(nb << 12)) >> shift;
            s += (s1 * kF0[f] + s2 * kF1[f] + 32) >> 6;
            s = std::clamp(s, -32768, 32767);
            out[b * 28 + size_t(i)] = s / 32768.f;
            s2 = s1; s1 = s;
        }
    }
    return out;
}

std::vector<uint8_t> encodeAdpcm(const std::vector<float>& pcm, bool loop, const std::string& enc, int crunch) {
    const size_t n = std::max<size_t>(1, pcm.size()), blocks = (n + 27) / 28;
    std::vector<uint8_t> out(blocks * 16, 0);
    const int crunchN = std::clamp(crunch, 0, 8);
    std::vector<int> filters;
    if (enc == "none") filters = {0};
    else if (enc.size() == 2 && enc[0] == 'f' && enc[1] >= '1' && enc[1] <= '4') filters = {enc[1] - '0'};
    else filters = {0, 1, 2, 3, 4};
    int x[28], nib[28], bestNib[28]{};
    int s1 = 0, s2 = 0;
    for (size_t b = 0; b < blocks; ++b) {
        for (int i = 0; i < 28; ++i) {
            const size_t k = b * 28 + size_t(i);
            x[i] = std::clamp(int(std::lround((k < pcm.size() ? pcm[k] : 0.f) * 32767)), -32768, 32767);
        }
        double bestErr = 1e300;
        int bestF = 0, bestShift = 0, bestS1 = 0, bestS2 = 0;
        const std::vector<int> only0{0};
        const auto& allowed = loop && b == 0 ? only0 : filters;
        for (int f : allowed) {
            int mx = 0;
            for (int i = 0; i < 28; ++i) {
                const int p1 = i > 0 ? x[i - 1] : s1, p2 = i > 1 ? x[i - 2] : (i == 1 ? s1 : s2);
                mx = std::max(mx, std::abs(x[i] - ((p1 * kF0[f] + p2 * kF1[f] + 32) >> 6)));
            }
            int est = 0;
            for (int sh = 12; sh >= 0; --sh)
                if (mx <= (4096 >> sh) * 7) { est = sh; break; }
            for (int cand = std::min(12, est + 1); cand >= std::max(0, est - 1); --cand) {
                const int shift = std::max(0, cand - crunchN), unit = 4096 >> shift;
                int a1 = s1, a2 = s2;
                double err = 0;
                for (int i = 0; i < 28; ++i) {
                    const int pred = (a1 * kF0[f] + a2 * kF1[f] + 32) >> 6;
                    const int q = std::clamp(int(std::lround(double(x[i] - pred) / unit)), -8, 7);
                    const int dec = std::clamp(q * unit + pred, -32768, 32767);
                    err += double(x[i] - dec) * (x[i] - dec);
                    nib[i] = q;
                    a2 = a1; a1 = dec;
                }
                if (err < bestErr) { bestErr = err; bestF = f; bestShift = shift; bestS1 = a1; bestS2 = a2; std::copy(nib, nib + 28, bestNib); }
            }
        }
        s1 = bestS1; s2 = bestS2;
        uint8_t* o = out.data() + b * 16;
        o[0] = uint8_t((bestF << 4) | bestShift);
        int flags = 0;
        if (b == 0) flags |= 4;
        if (b == blocks - 1) flags |= loop ? 3 : 1;
        o[1] = uint8_t(flags);
        for (int i = 0; i < 28; i += 2) o[2 + (i >> 1)] = uint8_t((bestNib[i] & 15) | ((bestNib[i + 1] & 15) << 4));
    }
    return out;
}

// ---- the bank -----------------------------------------------------------------------------------------------------------
struct Rec { const uint8_t* bytes = nullptr; int blocks = 0; double rate = 48000, root = 60; bool cyc = false; };
struct Entry { std::string id, kind; Rec one; std::vector<Rec> zones; std::vector<double> zoneHz; };

class Bank {
public:
    static Bank& get() { static Bank b; return b; }
    const Entry& entry(const std::string& id) const {
        for (const auto& e : e_)
            if (e.id == id) return e;
        return e_.size() > 2 ? e_[2] : fallback_;
    }
    int zoneIndex(const Entry& e, double note) const {
        const double f = mtof(note);
        int best = 0;
        double bd = 1e9;
        for (size_t i = 0; i < e.zoneHz.size(); ++i) {
            const double d = std::fabs(std::log2(f / e.zoneHz[i]));
            if (d < bd) { bd = d; best = int(i); }
        }
        return best;
    }
    /// The record for a note (audio thread: never blocks; an ENC / CRUNCH variant not built yet plays the default image).
    Rec rec(const std::string& id, double note, const std::string& enc, int crunch) {
        const Entry& e = entry(id);
        const bool cyc = e.kind == "cycle";
        const int zi = cyc ? zoneIndex(e, note) : 0;
        Rec r = cyc ? e.zones[size_t(zi)] : e.one;
        if ((enc.empty() || enc == "best") && crunch <= 0) return r;
        const std::string key = e.id + "|" + std::to_string(zi) + "|" + enc + "|" + std::to_string(crunch);
        std::unique_lock<std::mutex> l(m_, std::try_to_lock);
        if (!l.owns_lock()) return r;
        if (auto it = cache_.find(key); it != cache_.end()) {
            if (it->second) { r.bytes = it->second->data(); r.blocks = int(it->second->size() >> 4); }
            return r;
        }
        cache_[key] = nullptr;
        const bool loop = cyc || e.kind == "loop";
        auto build = [r, loop, enc, crunch] { return std::make_shared<std::vector<uint8_t>>(encodeAdpcm(decodeAdpcm(r.bytes, size_t(r.blocks) * 16), loop, enc, crunch)); };
#if MAXDESK_NO_THREADS
        cache_[key] = build();
        r.bytes = cache_[key]->data();
        r.blocks = int(cache_[key]->size() >> 4);
#else
        std::thread([this, key, build] {
            auto v = build();
            const std::lock_guard<std::mutex> g(m_);
            cache_[key] = std::move(v);
        }).detach();
#endif
        return r;
    }

private:
    Bank() {
        try {
            const auto j = nlohmann::json::parse(reinterpret_cast<const char*>(data::kPs2Index), reinterpret_cast<const char*>(data::kPs2Index) + data::kPs2IndexSize);
            auto mk = [](const nlohmann::json& z, bool cyc) {
                Rec r;
                r.bytes = data::kPs2Adpcm + z.value("off", 0);
                r.blocks = z.value("len", 0) >> 4;
                r.rate = z.value("rate", 48000.0);
                r.root = z.value("root", 60.0);
                r.cyc = cyc;
                return r;
            };
            for (const auto& s : j) {
                Entry e;
                e.id = s.value("id", "");
                e.kind = s.value("kind", "shot");
                if (e.kind == "cycle")
                    for (const auto& z : s["zones"]) { e.zones.push_back(mk(z, true)); e.zoneHz.push_back(mtof(e.zones.back().root)); }
                else e.one = mk(s, false);
                e_.push_back(std::move(e));
            }
        } catch (...) {}
    }
    std::vector<Entry> e_;
    Entry fallback_;
    std::mutex m_;
    std::map<std::string, std::shared_ptr<std::vector<uint8_t>>> cache_;
};

// ---- gaussian kernel, reverb ---------------------------------------------------------------------------------------------
const float* gaussTable() {
    static const std::vector<float> T = [] {
        std::vector<float> t(256 * 4);
        for (int i = 0; i < 256; ++i) {
            const double f = i / 256.0;
            double w[4], sum = 0;
            for (int k = 0; k < 4; ++k) { const double x = (k - 1) - f; w[k] = std::exp(-(x * x) / (0.92 * 0.92)); sum += w[k]; }
            for (int k = 0; k < 4; ++k) t[size_t(i * 4 + k)] = float(w[k] / sum);
        }
        return t;
    }();
    return T.data();
}

struct RevProg { const char* id; double apf[2], iir, wall, comb[4], g1, g2, same[3], diff[3], rs; };
const RevProg kRev[] = {
    {"room", {60, 41}, 0.84, 0.78, {0.68, 0.52, 0.30, 0.22}, 0.62, 0.58, {150, 118, 76}, {170, 128, 88}, 0.78},
    {"studio-s", {26, 19}, 0.86, 0.74, {0.66, 0.50, 0.34, 0.26}, 0.64, 0.60, {120, 96, 60}, {140, 110, 70}, 0.8},
    {"studio-m", {86, 62}, 0.86, 0.80, {0.66, 0.52, 0.36, 0.28}, 0.64, 0.60, {260, 210, 140}, {300, 236, 160}, 0.78},
    {"studio-l", {130, 90}, 0.84, 0.84, {0.66, 0.52, 0.38, 0.30}, 0.66, 0.62, {420, 330, 220}, {470, 372, 250}, 0.76},
    {"hall", {190, 140}, 0.76, 0.88, {0.62, 0.52, 0.42, 0.34}, 0.70, 0.66, {700, 540, 380}, {780, 600, 420}, 0.74},
    {"space-echo", {330, 240}, 0.82, 0.90, {0.60, 0.50, 0.44, 0.36}, 0.74, 0.70, {980, 760, 540}, {1080, 840, 600}, 0.72},
    {"echo", {1, 1}, 1.0, 0.62, {0.80, 0, 0, 0}, 0, 0, {700, 700, 0}, {350, 350, 0}, 0.5},
    {"delay", {1, 1}, 1.0, 0.3, {0.80, 0, 0, 0}, 0, 0, {650, 650, 0}, {325, 325, 0}, 0.5},
    {"half-echo", {23, 19}, 0.86, 0.62, {0.66, 0.5, 0, 0}, 0.5, 0, {440, 340, 0}, {220, 220, 0}, 0.5}};

constexpr int kRing = 1 << 16, kRMask = kRing - 1;
struct SpuReverb {
    std::array<std::vector<float>, 8> tape;
    int w = 0;
    bool on = false;
    int dAPF1 = 1, dAPF2 = 1, dLS = 1, dRS = 1, dLD = 1, dRD = 1, c1L = 1, c1R = 1, c2L = 1, c2R = 1, c3L = 1, c3R = 1, c4L = 1, c4R = 1;
    double iir = 1, wall = 0, comb[4]{}, g1 = 0, g2 = 0, oL = 0, oR = 0;
    SpuReverb() { for (auto& t : tape) t.assign(kRing, 0.f); }
    void clear() { for (auto& t : tape) std::fill(t.begin(), t.end(), 0.f); w = 0; }
    void set(const std::string& name, double scale, double damp, double decay) {
        const RevProg* p = nullptr;
        for (const auto& r : kRev)
            if (name == r.id) p = &r;
        on = p != nullptr;
        if (!p) return;
        const double s = clampd(scale, 0.25, 2);
        auto u = [s](double v) { return std::clamp(int(std::lround(v * 4 * s)), 1, kRing - 8); };
        const double rs = p->rs;
        dAPF1 = u(p->apf[0]); dAPF2 = u(p->apf[1]);
        dLS = u(p->same[0]); dRS = u(p->same[0] * rs + 3);
        dLD = u(p->diff[0]); dRD = u(p->diff[0] * rs + 3);
        c1L = u(p->same[1]); c1R = u(p->same[1] * rs + 3);
        c2L = u(p->same[2] > 0 ? p->same[2] : 1); c2R = u(p->same[2] * rs + 3);
        c3L = u(p->diff[1]); c3R = u(p->diff[1] * rs + 3);
        c4L = u(p->diff[2] > 0 ? p->diff[2] : 1); c4R = u(p->diff[2] * rs + 3);
        iir = clampd(p->iir * (1 - damp * 0.9), 0.05, 1);
        wall = clampd(p->wall * decay, -0.97, 0.97);
        for (int i = 0; i < 4; ++i) comb[i] = p->comb[i];
        g1 = p->g1; g2 = p->g2;
    }
    void tick(double inL, double inR) {
        if (!on) { oL = oR = 0; return; }
        auto& LS = tape[0]; auto& RS = tape[1]; auto& LD = tape[2]; auto& RD = tape[3];
        auto& LA1 = tape[4]; auto& RA1 = tape[5]; auto& LA2 = tape[6]; auto& RA2 = tape[7];
        auto at = [this](int d) { return size_t((w - d) & kRMask); };
        const double pLS = LS[at(1)], pRS = RS[at(1)], pLD = LD[at(1)], pRD = RD[at(1)];
        const double nLS = (inL + LS[at(dLS)] * wall - pLS) * iir + pLS;
        const double nRS = (inR + RS[at(dRS)] * wall - pRS) * iir + pRS;
        const double nLD = (inL + RD[at(dRD)] * wall - pLD) * iir + pLD;
        const double nRD = (inR + LD[at(dLD)] * wall - pRD) * iir + pRD;
        LS[size_t(w)] = float(nLS); RS[size_t(w)] = float(nRS); LD[size_t(w)] = float(nLD); RD[size_t(w)] = float(nRD);
        double l = comb[0] * LS[at(c1L)] + comb[1] * LS[at(c2L)] + comb[2] * LD[at(c3L)] + comb[3] * LD[at(c4L)];
        double r = comb[0] * RS[at(c1R)] + comb[1] * RS[at(c2R)] + comb[2] * RD[at(c3R)] + comb[3] * RD[at(c4R)];
        if (g1 != 0) {
            const double xl = LA1[at(dAPF1)]; l -= g1 * xl; LA1[size_t(w)] = float(l); l = l * g1 + xl;
            const double xr = RA1[at(dAPF1)]; r -= g1 * xr; RA1[size_t(w)] = float(r); r = r * g1 + xr;
        }
        if (g2 != 0) {
            const double yl = LA2[at(dAPF2)]; l -= g2 * yl; LA2[size_t(w)] = float(l); l = l * g2 + yl;
            const double yr = RA2[at(dAPF2)]; r -= g2 * yr; RA2[size_t(w)] = float(r); r = r * g2 + yr;
        }
        oL = l; oR = r;
        w = (w + 1) & kRMask;
    }
};

struct SVoice {
    bool on = false, pm = false, held = false, ended = false, fOn = false, carCyc = false, forceLoop = false;
    int role = 0, addr = 0, loopAddr = 0, flags = 0, pos = 28, s1 = 0, s2 = 0;
    int cur[28]{};
    Rec rec;
    double h0 = 0, h1 = 0, h2 = 0, h3 = 0, ph = 0, step = 1;
    int ep = 4, level = 0, ecnt = 0, eticks = 1, estep = 0, relShift = 12;
    bool relExp = true;
    double out = 0, vel = 1, detune = 0, panOff = 0, modSemis = 0, gOff = 0, unitGain = 1, carRoot = 60, gl = 0.7, gr = 0.7;
    double z1 = 0, z2 = 0, b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    int note = 60, gid = 0, cc = 0;
    long age = 0;
    uint64_t born = 0;
};

class Ps2 : public Engine {
public:
    explicit Ps2(const EngineSpec& s) : Engine(s) {}
    void prepare(double sr) override {
        sr_ = sr;
        ratio_ = 48000 / sr;
        gaussTable();
        Bank::get();
        panic();
        refresh(true);
    }
    void startNote(int note, float vel) override {
        const double pitch = note + d_.tune + d_.fine / 100;
        const Rec car = Bank::get().rec(s("sample"), pitch, s("enc"), d_.crunch);
        if (!car.bytes || car.blocks <= 0) return;
        Rec mod;
        if (d_.pmon) mod = Bank::get().rec(s("pmWave"), pitch + 12 * std::log2(d_.pmRatio), s("enc"), d_.crunch);
        const bool hasMod = mod.bytes && mod.blocks > 0;
        const int unit = hasMod ? 2 : 1, layers = d_.layer ? 2 : 1;
        const int cap = d_.mono ? 1 : std::clamp(std::min(d_.poly, kNV / (unit * layers)), 1, 24);
        const double velo = clampd(vel, 0.02, 1);
        if (d_.legato && lastNote_ >= 0 && lastNote_ != note) {
            bool slid = false;
            for (auto& w : v_) {
                if (!w.on || !w.held || w.ep == 3 || w.gid != gid_) continue;
                w.gOff += w.note - note;
                w.note = note;
                slid = true;
            }
            if (slid) { lastNote_ = note; return; }
        }
        if (groupCount() >= cap) stealOldest();
        for (auto& ov : v_)
            if (ov.on && ov.held && ov.note == note) keyOff(ov, true);
        const int gid = ++gid_;
        double glide = 0;
        if (d_.glideMode > 0 && lastNote_ >= 0 && (d_.glideMode == 1 || anyHeld_)) glide = lastNote_ - note;
        lastNote_ = note;
        anyHeld_ = true;
        const bool forceLoop = Bank::get().entry(s("sample")).kind == "shot" && d_.loop;
        for (int l = 0; l < layers; ++l) {
            int i0 = allocRun(unit);
            if (i0 < 0) {
                stealOldest();
                i0 = allocRun(unit);
                if (i0 < 0) {
                    SVoice* old = nullptr;
                    for (auto& sv : v_)
                        if (sv.on && (!old || sv.born < old->born)) old = &sv;
                    if (old) old->on = false;
                    i0 = allocRun(unit);
                    if (i0 < 0) return;
                }
            }
            const double side = layers == 1 ? 0 : (l == 0 ? -1 : 1), uGain = layers == 1 ? 1 : 0.72;
            if (hasMod) {
                auto& mv = v_[size_t(i0)];
                startVoice(mv, mod, note, velo, gid, 1, side, uGain, glide, false);
                mv.modSemis = 12 * std::log2(d_.pmRatio);
                mv.carRoot = car.root;
                mv.carCyc = car.cyc;
            }
            auto& cv = v_[size_t(i0 + unit - 1)];
            startVoice(cv, car, note, velo, gid, 0, side, uGain, glide, forceLoop);
            cv.pm = hasMod;
        }
    }
    void noteOff(int note) override {
        for (auto& v : v_)
            if (v.on && v.held && v.note == note && v.ep != 3) keyOff(v, false);
    }
    void allNotesOff() override {
        for (auto& v : v_)
            if (v.on && v.held && v.ep != 3) keyOff(v, false);
    }
    void panic() override {
        for (auto& v : v_) { v.on = false; v.ep = 4; v.level = 0; v.out = 0; v.held = false; }
        lastNote_ = -1;
    }

protected:
    void update() override {
        auto idx = [this](const char* id, std::initializer_list<const char*> l, int def) {
            const auto& v = s(id);
            int i = 0;
            for (const char* x : l) { if (v == x) return i; ++i; }
            return def;
        };
        d_.tune = n("tune"); d_.fine = n("fine"); d_.keyTrack = clampd(n("keyTrack"), 0, 100) / 100;
        d_.start = clampd(n("start"), 0, 95) / 100;
        d_.interp = idx("interp", {"gauss", "linear", "nearest"}, 0);
        d_.noiseMix = clampd(n("noiseMix"), 0, 100) / 100; d_.noiseClk = std::clamp(int(std::lround(n("noiseClk"))), 0, 63);
        d_.pmon = b("pmon");
        d_.pmRatio = clampd(n("pmRatio"), 0.25, 8); d_.pmGain = clampd(n("pmDepth"), 0, 100) / 100;
        d_.pmDecay = std::clamp(int(std::lround(n("pmDecay"))), 0, 15); d_.pmSus = std::clamp(int(std::lround(n("pmSus"))), 0, 15);
        d_.atkExp = idx("atkMode", {"lin", "exp"}, 0) == 1;
        d_.atkShift = std::clamp(int(std::lround(n("atkShift"))), 0, 31); d_.atkStep = std::clamp(int(std::lround(n("atkStep"))), 0, 3);
        d_.decShift = std::clamp(int(std::lround(n("decShift"))), 0, 15); d_.susLevel = std::clamp(int(std::lround(n("susLevel"))), 0, 15);
        d_.susMode = idx("susMode", {"inc-lin", "inc-exp", "dec-lin", "dec-exp"}, 3);
        d_.susShift = std::clamp(int(std::lround(n("susShift"))), 0, 31); d_.susStep = std::clamp(int(std::lround(n("susStep"))), 0, 3);
        d_.relExp = idx("relMode", {"lin", "exp"}, 1) == 1; d_.relShift = std::clamp(int(std::lround(n("relShift"))), 0, 31);
        d_.vibRate = clampd(n("vibRate"), 0.1, 12); d_.vibDepth = clampd(n("vibDepth"), 0, 100);
        d_.tremDepth = clampd(n("tremDepth"), 0, 100) / 100;
        d_.sweep = clampd(n("sweep"), -24, 24); d_.sweepTime = clampd(n("sweepTime"), 0, 127);
        d_.glideMode = idx("glideMode", {"off", "on", "auto"}, 0); d_.glide = clampd(n("glide"), 0, 100);
        d_.cutoff = clampd(n("cutoff"), 40, 20000); d_.reso = clampd(n("reso"), 0, 100);
        d_.fmode = idx("mode", {"lp", "hp", "bp"}, 0);
        d_.level = clampd(n("level"), 0, 100) / 100; d_.pan = clampd(n("pan"), -100, 100) / 100;
        d_.velSense = clampd(n("velSense"), 0, 100) / 100;
        d_.layer = b("layer"); d_.detune = clampd(n("detune"), 0, 50); d_.spread = clampd(n("spread"), 0, 100) / 100;
        d_.poly = std::clamp(int(std::lround(n("poly"))), 1, 24);
        d_.dry = clampd(n("dry"), 0, 100) / 100; d_.revSend = clampd(n("revSend"), 0, 100) / 100;
        d_.revDepth = clampd(n("revDepth"), 0, 100) / 100;
        d_.master = clampd(n("master"), 0, 100) / 100; d_.outBits = std::clamp(int(std::lround(n("outBits"))), 4, 16);
        d_.oneShot = b("oneShot"); d_.loop = b("loop");
        d_.crunch = std::clamp(int(std::lround(n("crunch"))), 0, 8);
        const auto& vm = s("voiceMode");
        d_.mono = vm == "mono" || vm == "glide";
        d_.legato = vm == "glide";
        d_.sweepTau = 0.004 * std::pow(400.0, d_.sweepTime / 127);
        d_.glideTau = std::max(d_.legato ? 0.015 : 0.004, d_.glide / 100 * 0.45) / 3;
        d_.outLevels = std::pow(2.0, d_.outBits - 1);
        const std::string type = s("revType");
        const double size = clampd(n("revSize"), 25, 200) / 100, damp = clampd(n("revDamp"), 0, 100) / 100, decay = clampd(n("revDecay"), 20, 120) / 100;
        if (type != revType_ || size != revSize_ || damp != revDamp_ || decay != revDecay_) {
            const bool changed = type != revType_ || size != revSize_;
            revType_ = type; revSize_ = size; revDamp_ = damp; revDecay_ = decay;
            rev_.set(type, size, damp, decay);
            if (changed) rev_.clear();
        }
    }

    int groupCount() const {
        int ids[kNV], c = 0;
        for (const auto& v : v_) {
            if (!v.on || !v.held) continue;
            bool seen = false;
            for (int i = 0; i < c; ++i) seen |= ids[i] == v.gid;
            if (!seen) ids[c++] = v.gid;
        }
        return c;
    }
    bool stealOldest() {
        SVoice* o = nullptr;
        for (auto& v : v_)
            if (v.on && v.ep != 3 && (!o || v.born < o->born)) o = &v;
        if (!o) return false;
        const int gid = o->gid;
        for (auto& w : v_)
            if (w.on && w.gid == gid && w.ep != 3) keyOff(w, true);
        return true;
    }
    int allocRun(int len) const {
        for (int core = 0; core < 2; ++core)
            for (int i = core * 24; i + len <= core * 24 + 24; ++i) {
                bool ok = true;
                for (int j = 0; j < len; ++j) ok &= !v_[size_t(i + j)].on;
                if (ok) return i;
            }
        return -1;
    }
    void keyOff(SVoice& v, bool fast) {
        if (!fast && d_.oneShot) return;
        v.held = false;
        v.ep = 3; v.ecnt = 0;
        if (fast) { v.relShift = 7; v.relExp = false; }
        else { v.relShift = d_.relShift; v.relExp = d_.relExp; }
        if (v.role == 1 && !fast) { v.relShift = std::min(v.relShift, 14); v.relExp = true; }
        envRate(v);
    }
    void startVoice(SVoice& v, const Rec& rec, int note, double vel, int gid, int role, double side, double uGain, double glide, bool forceLoop) {
        v.on = true; v.role = role; v.pm = false; v.rec = rec; v.gid = gid; v.born = ++born_;
        v.note = note; v.vel = vel; v.held = true; v.age = 0; v.ended = false; v.forceLoop = forceLoop;
        v.detune = side * d_.detune * 0.5; v.panOff = side * d_.spread; v.unitGain = uGain;
        v.gOff = glide; v.cc = 0; v.out = 0; v.ph = 0; v.step = 1; v.modSemis = 0;
        const int startBlock = role == 1 ? 0 : std::min(rec.blocks - 1, int(std::floor(rec.blocks * d_.start)));
        v.loopAddr = 0;
        v.addr = (startBlock - 1) * 16;
        v.pos = 28; v.flags = 0; v.s1 = v.s2 = 0;
        v.h0 = v.h1 = v.h2 = v.h3 = 0;
        v.z1 = v.z2 = 0;
        for (int pr = 0; pr < 4; ++pr) { v.h0 = v.h1; v.h1 = v.h2; v.h2 = v.h3; v.h3 = pull(v); }
        v.ep = 0; v.level = 0; v.ecnt = 0;
        envRate(v);
        control(v);
    }
    int pull(SVoice& v) {
        if (v.pos >= 28) {
            if (v.flags & 1) {
                if ((v.flags & 2) || v.forceLoop) v.addr = v.loopAddr;
                else { v.ended = true; return 0; }
            } else v.addr += 16;
            if (v.addr < 0 || v.addr + 16 > v.rec.blocks * 16) { v.ended = true; return 0; }
            const uint8_t* a = v.rec.bytes + v.addr;
            int shift = a[0] & 15;
            if (shift > 12) shift = 9;
            const int f = (a[0] >> 4) & 7;
            v.flags = a[1];
            if (v.flags & 4) v.loopAddr = v.addr;
            int s1 = v.s1, s2 = v.s2;
            for (int i = 0; i < 28; ++i) {
                const int nb = (i & 1) ? (a[2 + (i >> 1)] >> 4) : (a[2 + (i >> 1)] & 15);
                int s = int16_t(uint16_t(nb << 12)) >> shift;
                s += (s1 * kF0[f] + s2 * kF1[f] + 32) >> 6;
                s = std::clamp(s, -32768, 32767);
                v.cur[i] = s; s2 = s1; s1 = s;
            }
            v.s1 = s1; v.s2 = s2;
            v.pos = 0;
        }
        return v.cur[v.pos++];
    }
    void envRate(SVoice& v) const {
        int shift, stepIdx;
        bool dec, ex;
        const bool mod = v.role == 1;
        switch (v.ep) {
            case 0: shift = mod ? 0 : d_.atkShift; stepIdx = mod ? 0 : d_.atkStep; dec = false; ex = mod ? false : d_.atkExp; break;
            case 1: shift = mod ? d_.pmDecay : d_.decShift; stepIdx = 0; dec = true; ex = true; break;
            case 2:
                if (mod) { shift = 31; stepIdx = 0; dec = true; ex = true; break; }
                shift = d_.susShift; stepIdx = d_.susStep; dec = d_.susMode >= 2; ex = (d_.susMode & 1) == 1;
                break;
            default: shift = v.relShift; stepIdx = 0; dec = true; ex = v.relExp; break;
        }
        int ticks = 1 << (shift > 11 ? shift - 11 : 0);
        int st = (dec ? (-8 + stepIdx) : (7 - stepIdx)) * (1 << (shift < 11 ? 11 - shift : 0));
        if (ex && dec) st = (st * v.level) >> 15;
        else if (ex && !dec && v.level > 0x6000) ticks *= 4;
        const_cast<SVoice&>(v).eticks = ticks;
        const_cast<SVoice&>(v).estep = st;
    }
    void envTick(SVoice& v) {
        if (v.ep == 4 || ++v.ecnt < v.eticks) return;
        v.ecnt = 0;
        const int lv = v.level + v.estep;
        switch (v.ep) {
            case 0:
                if (lv >= 32767) { v.level = 32767; v.ep = 1; }
                else v.level = std::max(0, lv);
                break;
            case 1: {
                const int sl = std::min(32767, ((v.role == 1 ? d_.pmSus : d_.susLevel) + 1) * 2048);
                v.level = std::max(0, lv);
                if (v.level <= sl) v.ep = 2;
                break;
            }
            case 2: v.level = std::clamp(lv, 0, 32767); break;
            default:
                if (lv <= 0) { v.level = 0; v.ep = 4; }
                else v.level = lv;
                break;
        }
        if (v.ep != 4) envRate(v);
    }
    void control(SVoice& v) {
        const Rec& rec = v.rec;
        const double t = v.age / 48000.0;
        double base;
        if (v.role == 1) {
            const double cr = v.carRoot;
            base = cr + (v.note - cr) * (v.carCyc ? 1 : d_.keyTrack) + d_.tune + d_.fine / 100 + v.detune + v.modSemis;
        } else {
            const double nf = v.note + v.gOff;
            base = rec.root + (nf - rec.root) * (rec.cyc ? 1 : d_.keyTrack) + d_.tune + d_.fine / 100 + v.detune;
            if (d_.sweep != 0) base += d_.sweep * std::exp(-t / d_.sweepTau);
            if (d_.vibDepth > 0) base += d_.vibDepth / 100 * std::sin(kTau * d_.vibRate * t) * (t < 0.2 ? t / 0.2 : 1);
        }
        base += bend();
        const int reg = std::clamp(int(std::lround(std::pow(2.0, (base - rec.root) / 12) * rec.rate / 48000 * 4096)), 1, 0x3fff);
        v.step = reg / 4096.0;
        if (v.gOff != 0) { v.gOff *= std::exp(-16 / 48000.0 / d_.glideTau); if (std::fabs(v.gOff) < 0.002) v.gOff = 0; }
        const double pan = clampd(d_.pan + v.panOff, -1, 1), ang = (pan + 1) * kPi / 4;
        const double g = ((1 - d_.velSense) + d_.velSense * v.vel) * d_.level * v.unitGain * 1.414;
        v.gl = std::cos(ang) * g;
        v.gr = std::sin(ang) * g;
        if (v.role == 0) {
            if (d_.cutoff >= 19000 && d_.reso <= 0 && d_.fmode == 0) v.fOn = false;
            else {
                v.fOn = true;
                const double w0 = kTau * std::min(d_.cutoff, 0.45 * 48000) / 48000, cs = std::cos(w0), sn = std::sin(w0);
                const double al = sn / (2 * (0.707 + d_.reso / 100 * 14));
                double b0, b1, b2;
                const double a0 = 1 + al, a1 = -2 * cs, a2 = 1 - al;
                if (d_.fmode == 0) { b0 = (1 - cs) / 2; b1 = 1 - cs; b2 = b0; }
                else if (d_.fmode == 1) { b0 = (1 + cs) / 2; b1 = -(1 + cs); b2 = b0; }
                else { b0 = al; b1 = 0; b2 = -al; }
                v.b0 = b0 / a0; v.b1 = b1 / a0; v.b2 = b2 / a0; v.a1 = a1 / a0; v.a2 = a2 / a0;
            }
        }
    }
    void tick() {
        const int nsh = d_.noiseClk >> 2, nst = d_.noiseClk & 3;
        noiseCnt_ += 4 + nst;
        const int thr = 0x20000 >> nsh;
        if (noiseCnt_ >= thr) {
            noiseCnt_ -= thr;
            const int l = noiseLvl_;
            const int bit = ((l >> 15) ^ (l >> 12) ^ (l >> 11) ^ (l >> 10) ^ 1) & 1;
            noiseLvl_ = ((l << 1) + bit) & 0xffff;
            noiseOut_ = int16_t(uint16_t(noiseLvl_)) / 32768.0;
        }
        double dl = 0, dr = 0, rl = 0, rr = 0;
        bool anyHeld = false;
        const float* G = gaussTable();
        for (int k = 0; k < kNV; ++k) {
            auto& v = v_[size_t(k)];
            if (!v.on) { v.out = 0; continue; }
            anyHeld |= v.held;
            if ((v.cc++ & 15) == 0) control(v);
            ++v.age;
            envTick(v);
            if (v.ep == 4) {
                v.on = false; v.out = 0;
                if (v.pm) {
                    auto& mo = v_[size_t(k - 1)];
                    if (mo.on && mo.role == 1 && mo.gid == v.gid) { mo.on = false; mo.out = 0; mo.ep = 4; }
                }
                continue;
            }
            double st = v.step;
            if (v.pm) st = clampd(st * (1 + v_[size_t(k - 1)].out * d_.pmGain / 32768), 0, 4);
            v.ph += st;
            while (v.ph >= 1) { v.ph -= 1; v.h0 = v.h1; v.h1 = v.h2; v.h2 = v.h3; v.h3 = pull(v); }
            double s;
            if (d_.interp == 0) {
                const int gi = int(v.ph * 256) << 2;
                s = v.h0 * G[gi] + v.h1 * G[gi + 1] + v.h2 * G[gi + 2] + v.h3 * G[gi + 3];
            } else if (d_.interp == 1) s = v.h1 + (v.h2 - v.h1) * v.ph;
            else s = v.h1;
            if (d_.noiseMix > 0) s = s * (1 - d_.noiseMix) + noiseOut_ * 32768 * d_.noiseMix;
            s *= v.level / 32768.0;
            v.out = s;
            if (v.ended && v.ep != 3) { v.ep = 4; v.level = 0; }
            if (v.role == 1) continue;
            double x = s / 32768;
            if (v.fOn) {
                const double y = v.b0 * x + v.z1;
                v.z1 = v.b1 * x - v.a1 * y + v.z2;
                v.z2 = v.b2 * x - v.a2 * y;
                x = y;
            }
            if (d_.tremDepth > 0) x *= 1 - d_.tremDepth * (0.5 + 0.5 * std::sin(kTau * d_.vibRate * v.age / 48000));
            dl += x * v.gl; dr += x * v.gr;
            rl += x * v.gl * d_.revSend; rr += x * v.gr * d_.revSend;
        }
        if (!anyHeld) anyHeld_ = false;
        rInL_ += rl; rInR_ += rr;
        if ((rPhase_ ^= 1) == 0) {
            rev_.tick(rInL_ * 0.5, rInR_ * 0.5);
            rInL_ = rInR_ = 0;
            rPrevL_ = rNextL_; rPrevR_ = rNextR_;
            rNextL_ = rev_.oL; rNextR_ = rev_.oR;
        }
        const double wl = rPhase_ == 0 ? 0.5 : 1;
        const double revL = rPrevL_ + (rNextL_ - rPrevL_) * wl, revR = rPrevR_ + (rNextR_ - rPrevR_) * wl;
        const double ev = d_.revDepth * 1.4;
        double oL = clampd((dl * d_.dry + revL * ev) * d_.master, -1, 1), oR = clampd((dr * d_.dry + revR * ev) * d_.master, -1, 1);
        if (d_.outBits < 16) { oL = std::round(oL * d_.outLevels) / d_.outLevels; oR = std::round(oR * d_.outLevels) / d_.outLevels; }
        oL_ = oL; oR_ = oR;
    }
    void render(float* L, float* R, int nf) override {
        bool any = false;
        for (const auto& v : v_) any |= v.on;
        if (!any && quiet_ > sr_ * 6) return;
        quiet_ = any ? 0 : quiet_ + nf;
        const bool direct = std::fabs(ratio_ - 1) < 1e-9;
        for (int i = 0; i < nf; ++i) {
            if (direct) { tick(); L[i] += float(oL_); R[i] += float(oR_); continue; }
            pPhase_ += ratio_;
            while (pPhase_ >= 1) { pPhase_ -= 1; pL0_ = pL1_; pR0_ = pR1_; tick(); pL1_ = oL_; pR1_ = oR_; }
            L[i] += float(pL0_ + (pL1_ - pL0_) * pPhase_);
            R[i] += float(pR0_ + (pR1_ - pR0_) * pPhase_);
        }
    }

private:
    struct D {
        double tune = 0, fine = 0, keyTrack = 1, start = 0, noiseMix = 0, pmRatio = 1, pmGain = 0.3, vibRate = 5, vibDepth = 0, tremDepth = 0;
        double sweep = 0, sweepTime = 40, glide = 0, cutoff = 20000, reso = 0, level = 0.8, pan = 0, velSense = 0.6, detune = 12, spread = 0.6;
        double dry = 1, revSend = 0.25, revDepth = 0.4, master = 0.8, sweepTau = 0.1, glideTau = 0.01, outLevels = 32768;
        int interp = 0, noiseClk = 40, pmDecay = 12, pmSus = 8, atkShift = 9, atkStep = 0, decShift = 12, susLevel = 15, susMode = 3, susShift = 29;
        int susStep = 0, relShift = 12, glideMode = 0, fmode = 0, poly = 8, outBits = 16, crunch = 0;
        bool pmon = false, atkExp = false, relExp = true, layer = false, oneShot = false, loop = false, mono = false, legato = false;
    } d_;
    std::array<SVoice, kNV> v_;
    SpuReverb rev_;
    std::string revType_;
    double revSize_ = -1, revDamp_ = -1, revDecay_ = -1;
    int gid_ = 0, lastNote_ = -1, noiseLvl_ = 1, noiseCnt_ = 0, rPhase_ = 0;
    uint64_t born_ = 0;
    bool anyHeld_ = false;
    double noiseOut_ = 0, rInL_ = 0, rInR_ = 0, rPrevL_ = 0, rPrevR_ = 0, rNextL_ = 0, rNextR_ = 0, oL_ = 0, oR_ = 0;
    double ratio_ = 1, pPhase_ = 0, pL0_ = 0, pR0_ = 0, pL1_ = 0, pR1_ = 0, quiet_ = 0;
};

}  // namespace

std::unique_ptr<Engine> makePs2(const EngineSpec& s) { return std::make_unique<Ps2>(s); }

}  // namespace maxdesk::synth
