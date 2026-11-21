// PHASE DISTORTION, WAVETABLE MORPH, KARPLUS-STRONG and FORMANT VOCAL: the shared xsynth core (voice management, amp /
// filter / timbre envelopes, SVF, pitch envelope, global LFO) with the four sound sources.
#include "synth_engines.hpp"

namespace maxdesk::synth {

using namespace dsp;

namespace {

constexpr int kTab = 4096, kH = 64, kFr = 16, kWlen = 256;
const float* sinT() {
    static const std::vector<float> t = [] { std::vector<float> v(kTab + 1); for (int i = 0; i <= kTab; ++i) v[size_t(i)] = float(std::sin(double(i) / kTab * kTau)); return v; }();
    return t.data();
}
inline double sinf1(double ph) { const float* S = sinT(); const double x = (ph - std::floor(ph)) * kTab; const int i = int(x); return S[i] + (S[i + 1] - S[i]) * (x - i); }

struct EnvC { double inc = 1, dCo = 0, rCo = 0, s = 1; };
EnvC envPrep(double a, double d, double s, double r, double sr) {
    a = std::max(0.0005, a); d = std::max(0.002, d); r = std::max(0.003, r);
    return {1 / (a * sr), std::exp(-4 / (d * sr)), std::exp(-4 / (r * sr)), clampd(s, 0, 1)};
}
struct XEnv {
    double v = 0;
    int stage = 0;
    double tick(const EnvC& c) {
        if (stage == 0) { v += c.inc; if (v >= 1) { v = 1; stage = 1; } }
        else if (stage == 1) v = c.s + (v - c.s) * c.dCo;
        else if (stage == 3) v *= c.rCo;
        return v;
    }
};
struct XSvf {
    double s1 = 0, s2 = 0, a1 = 0, a2 = 0, a3 = 0, k = 1;
    void set(double hz, double q, double sr) {
        const double g = std::tan(kPi * clampd(hz, 15, sr * 0.45) / sr);
        k = 1 / std::max(0.3, q); a1 = 1 / (1 + g * (g + k)); a2 = g * a1; a3 = g * a2;
    }
    double run(double x, int mode) {
        const double v3 = x - s2, v1 = a1 * s1 + a2 * v3, v2 = s2 + a2 * s1 + a3 * v3;
        s1 = 2 * v1 - s1; s2 = 2 * v2 - s2;
        return mode == 1 ? v2 : mode == 2 ? v1 : x - k * v1 - v2;
    }
};

// ---- phase distortion -----------------------------------------------------------------------------------------------
inline double sawWarp(double x, double d) { const double m = 0.5 - d * 0.495; return x < m ? x * 0.5 / m : 0.5 + (x - m) * 0.5 / (1 - m); }
double pdWave(int w, double x, double d) {
    switch (w) {
        case 1: { const double k = std::max(0.004, 1 - d), half = x < 0.5 ? x : x - 0.5; return sinf1((x < 0.5 ? 0 : 0.5) + 0.5 * std::min(1.0, half / (0.5 * k)) + 0.75); }
        case 2: return sinf1(std::min(1.0, x / std::max(0.006, 1 - d)) + 0.75);
        case 3: return sinf1((x < 0.5 ? 0.5 * sawWarp(2 * x, d) : 0.5 + 0.5 * sawWarp(2 * x - 1, d)) + 0.75);
        case 4: return sinf1((x < 0.5 ? 0.5 * sawWarp(2 * x, d) : 0.5 + 0.5 * std::min(1.0, (2 * x - 1) / std::max(0.006, 1 - d))) + 0.75);
        case 5: return (1 - x) * (1 - sinf1(x * (1 + d * 15) + 0.25)) - 0.5;
        case 6: return (1 - std::fabs(2 * x - 1)) * (1 - sinf1(x * (1 + d * 15) + 0.25)) - 0.5;
        case 7: return std::min(1.0, 2 * (1 - x)) * (1 - sinf1(x * (1 + d * 15) + 0.25)) - 0.5;
        default: return sinf1(sawWarp(x, d) + 0.75);
    }
}

// ---- wavetables: 24 tables × 16 frames of 64-harmonic spectra -------------------------------------------------------
double rnd1(uint32_t seed) { uint32_t s = seed ? seed : 1; s = s * 1664525u + 1013904223u; return s / 4294967296.0; }
double gauss(double x, double c, double w) { return std::exp(-(x - c) * (x - c) / (2 * w * w)); }
double fact(int k) { double r = 1; for (int i = 2; i <= k; ++i) r *= i; return r; }
double bessel(int m, double x, int terms) { double s = 0; for (int k = 0; k < terms; ++k) s += (k % 2 ? -1 : 1) * std::pow(x / 2, 2 * k + m) / (fact(k) * fact(k + m)); return s; }
constexpr double kVow[5][3] = {{730, 1090, 2440}, {530, 1840, 2480}, {270, 2290, 3010}, {570, 840, 2410}, {300, 870, 2240}};
double tableFn(int t, double f, int n) {
    switch (t) {
        case 0: if (f < 0.5) { const double x = f * 2; return 1.0 / n * (1 - x) + (n % 2 ? 1.0 / n : 0) * x; } return std::fabs(std::sin(kPi * n * (0.5 - (f - 0.5) * 0.9))) / n;
        case 1: return std::fabs(std::sin(kPi * n * (0.5 - f * 0.46))) / n;
        case 2: return n <= 1 + f * 30 ? 1 / std::sqrt(double(n)) : 0;
        case 3: return (n == 1 ? 0.6 : 0) + gauss(n, 2 + f * 40, 1.6);
        case 4: {
            const double v = std::min(3.999, f * 4); const int i = int(v); const double x = v - i, hz = n * 110.0;
            double a = 0;
            for (int k = 0; k < 3; ++k) a += gauss(hz, kVow[i][k] + (kVow[i + 1][k] - kVow[i][k]) * x, 80 + k * 40) * (1 - k * 0.3);
            return a + 0.02 / n;
        }
        case 5: {
            static const int bars[9] = {1, 2, 3, 4, 6, 8, 10, 12, 16};
            for (int k = 0; k < 9; ++k)
                if (bars[k] == n) return std::max(0.0, 1 - std::fabs(k / 8.0 - f) * 2.2) * 0.8 + (k == 0 ? 0.4 : 0);
            return 0;
        }
        case 6: {
            static const int odd[9] = {1, 3, 5, 7, 11, 13, 17, 19, 23};
            for (int k = 0; k < 9; ++k)
                if (odd[k] == n) return std::pow(0.82 - f * 0.25, k);
            return 0.02 * f / n;
        }
        case 7: { const double r = 1 + f * 6; return std::fabs(std::sin(kPi * r) * r / (kPi * (r * r - n * n) + 0.0001)) * 2 / std::sqrt(double(n)); }
        case 8: return std::fabs(n % 2 ? bessel((n - 1) / 2, f * 6, 12) : 0) + (n == 1 ? 0.2 : 0);
        case 9: return std::fabs((n - 1) % 3 == 0 ? bessel(int(std::lround((n - 1) / 3.0)), f * 5, 14) : 0) + (n == 1 ? 0.15 : 0);
        case 10: return (rnd1(uint32_t(n * 97 + 3)) * (1 - f) + rnd1(uint32_t(n * 131 + 7)) * f) / std::pow(n, 0.8);
        case 11: return (n == 1 ? 1 : 0) + (n > 6 ? gauss(n, 12 + f * 30, 3) * 0.7 : 0);
        case 12: return (n & (n - 1)) == 0 && n <= 32 ? std::pow(0.5 + f * 0.45, std::log2(double(n))) : 0;
        case 13: return 1.0 / n * std::fabs(std::cos(kPi * n * (0.05 + f * 0.2)));
        case 14: return 1 / std::sqrt(double(n)) * (0.2 + 0.8 * std::fabs(std::sin(n * (0.3 + f * 1.2))));
        case 15: return std::pow(n, -(2.6 - f * 1.9));
        case 16: return 1.0 / n * (n % 2 ? 1 : 0.3 + f * 0.7) * (1 + 0.3 * std::sin(n * 0.7));
        case 17: return 1 / std::pow(n, 1.2) * std::fabs(std::sin(kPi * n * (1.0 / 7 + f * 0.1))) * 1.4;
        case 18: return (n == 1 ? 1 : 0) + (n > 1 ? std::pow(n, -(3 - f * 2.2)) : 0);
        case 19: { static const double w[4] = {0.5, 0.25, 0.125, 0.0625}; return std::fabs(std::sin(kPi * n * w[std::min(3, int(f * 4))])) / n; }
        case 20: return rnd1(uint32_t(n * 17 + 1)) > 0.62 - f * 0.3 ? 1 / std::sqrt(double(n)) : 0;
        case 21: return gauss(n, 1 + (1 - f) * 4, 2) + gauss(n, 20 + f * 30, 4) * 0.6;
        case 22: { const double hz = n * 110.0; return gauss(hz, 600, 120) + gauss(hz, 900 + f * 1800, 160) * 0.8 + gauss(hz, 2600, 220) * 0.3 + 0.01 / n; }
        default: return rnd1(uint32_t(n * 7 + 1)) * (0.2 + f) / std::pow(n, 0.6 - f * 0.4);
    }
}
using Frame = std::array<float, kH + 1>;
const std::vector<std::array<Frame, kFr>>& wtTables() {
    static const auto t = [] {
        std::vector<std::array<Frame, kFr>> v(24);
        for (int ti = 0; ti < 24; ++ti)
            for (int fr = 0; fr < kFr; ++fr) {
                auto& a = v[size_t(ti)][size_t(fr)];
                a.fill(0);
                double peak = 0;
                for (int n = 1; n <= kH; ++n) { const double x = std::max(0.0, tableFn(ti, fr / double(kFr - 1), n)); a[size_t(n)] = float(std::isfinite(x) ? x : 0); peak = std::max(peak, double(a[size_t(n)])); }
                if (peak > 0) for (int n = 1; n <= kH; ++n) a[size_t(n)] = float(a[size_t(n)] / peak);
            }
        return v;
    }();
    return t;
}

// ---- formants (Csound table: Hz ×5, dB ×5, bandwidth ×5) ------------------------------------------------------------
using Fmt = std::array<double, 15>;
const Fmt kFmt[4][5] = {
    {{600, 1040, 2250, 2450, 2750, 0, -7, -9, -9, -20, 60, 70, 110, 120, 130}, {400, 1620, 2400, 2800, 3100, 0, -12, -9, -12, -18, 40, 80, 100, 120, 120}, {250, 1750, 2600, 3050, 3340, 0, -30, -16, -22, -28, 60, 90, 100, 120, 120}, {400, 750, 2400, 2600, 2900, 0, -11, -21, -20, -40, 40, 80, 100, 120, 120}, {350, 600, 2400, 2675, 2950, 0, -20, -32, -28, -36, 40, 80, 100, 120, 120}},
    {{650, 1080, 2650, 2900, 3250, 0, -6, -7, -8, -22, 80, 90, 120, 130, 140}, {400, 1700, 2600, 3200, 3580, 0, -14, -12, -14, -20, 70, 80, 100, 120, 120}, {290, 1870, 2800, 3250, 3540, 0, -15, -18, -20, -30, 40, 90, 100, 120, 120}, {400, 800, 2600, 2800, 3000, 0, -10, -12, -12, -26, 40, 80, 100, 120, 120}, {350, 600, 2700, 2900, 3300, 0, -20, -17, -14, -26, 40, 60, 100, 120, 120}},
    {{800, 1150, 2800, 3500, 4950, 0, -4, -20, -36, -60, 80, 90, 120, 130, 140}, {400, 1600, 2700, 3300, 4950, 0, -24, -30, -35, -60, 60, 80, 120, 150, 200}, {350, 1700, 2700, 3700, 4950, 0, -20, -30, -36, -60, 50, 100, 120, 150, 200}, {450, 800, 2830, 3500, 4950, 0, -9, -16, -28, -55, 70, 80, 100, 130, 135}, {325, 700, 2530, 3500, 4950, 0, -12, -30, -40, -64, 50, 60, 170, 180, 200}},
    {{800, 1150, 2900, 3900, 4950, 0, -6, -32, -20, -50, 80, 90, 120, 130, 140}, {350, 2000, 2800, 3600, 4950, 0, -20, -15, -40, -56, 60, 100, 120, 150, 200}, {270, 2140, 2950, 3900, 4950, 0, -12, -26, -26, -44, 60, 90, 100, 120, 120}, {450, 800, 2830, 3800, 4950, 0, -11, -22, -22, -50, 40, 80, 100, 120, 120}, {325, 700, 2700, 3800, 4950, 0, -16, -35, -40, -60, 50, 60, 170, 180, 200}}};
Fmt vowelAt(int set, double pos) {
    const auto& t = kFmt[std::clamp(set, 0, 3)];
    const double v = clampd(pos, 0, 3.999);
    const int i = int(v);
    const double f = v - i;
    Fmt o;
    for (int k = 0; k < 15; ++k) o[size_t(k)] = t[i][size_t(k)] + (t[i + 1][size_t(k)] - t[i][size_t(k)]) * f;
    return o;
}

const char* const kPdWaves[] = {"SAW", "SQUARE", "PULSE", "DBL SINE", "SAW-PULSE", "RESO 1", "RESO 2", "RESO 3"};
const char* const kPdLines[] = {"1", "2", "1+1'", "1+2'"};
const char* const kWtTables[] = {"SAW>SQR>PULSE", "PWM", "HARMONIC STACK", "HARMONIC SWEEP", "VOWELS", "DRAWBARS", "BELL", "SYNC SWEEP",
                                 "FM 2:1", "FM 3:1", "DIGITAL GROWL", "GLASS", "OCTAVES", "COMB", "PHASER", "BRASS",
                                 "STRINGS", "PIANO", "BASS", "CHIP", "METAL", "SPLIT", "VOX HUMANA", "NOISE"};
const char* const kExciters[] = {"PLUCK", "PICK", "MALLET", "BOW", "STRIKE", "BREATH"};
const char* const kVoices[] = {"BASS", "TENOR", "ALTO", "SOPRANO"};
const char* const kSources[] = {"GLOTTAL", "BUZZ", "PULSE", "WHISPER"};
const char* const kOnsets[] = {"NONE", "S", "SH", "T", "K", "P", "M", "N"};
const char* const kFilt[] = {"OFF", "LP", "BP", "HP"};
const char* const kLfoW[] = {"TRI", "SINE", "SAW", "SQR", "S&H"};
template <size_t N>
int idx(const std::string& s, const char* const (&l)[N], int def = 0) {
    for (size_t i = 0; i < N; ++i)
        if (s == l[i]) return int(i);
    return def;
}
struct Body { const char* id; double f[3]; };
const Body kBodies[] = {{"NONE", {0, 0, 0}}, {"GUITAR", {105, 210, 420}}, {"VIOLIN", {280, 460, 2600}}, {"CELLO", {110, 220, 1100}}, {"KOTO", {180, 520, 1500}},
                        {"BANJO", {250, 900, 2500}}, {"SITAR", {180, 700, 2200}}, {"HARP", {150, 400, 1000}}, {"MARIMBA", {300, 1100, 2700}},
                        {"DRUM SHELL", {90, 180, 1500}}, {"MUSIC BOX", {800, 2000, 4500}}, {"PIANO BOARD", {70, 320, 1800}}};
struct Seq { const char* id; std::vector<double> v; };
const std::vector<Seq>& vowelSeqs() {
    static const std::vector<Seq> s = {{"A E I O U", {0, 1, 2, 3, 4}}, {"A O", {0, 3}}, {"I A", {2, 0}}, {"O U A", {3, 4, 0}}, {"A I", {0, 2}},
                                       {"E O", {1, 3}}, {"U A I", {4, 0, 2}}, {"YA YO", {2, 0, 2, 3}}, {"WAH WAH", {4, 0}}, {"OOH AAH", {4, 4, 0, 0}},
                                       {"EE AH OH", {2, 0, 3}}, {"AH EH AH OH", {0, 1, 0, 3}}};
    return s;
}

enum class Algo { Pd, Wt, Ks, Fmt };

struct XVoice {
    int note = 60;
    double vel = 1, age = 0, hz = 440, gMul = 1, kill = 0, pf = 1, lfoAmt = 0, dc1 = 0, dc2 = 0;
    uint64_t order = 0;
    bool held = false, dead = true, killing = false, released = false;
    XEnv amp, flt, tim, tim2;
    XSvf f;
    // pd
    double ph1 = 0, ph2 = 0;
    int cyc1 = 0, cyc2 = 0;
    // wt
    double phs[4]{}, posOff = 0, subPh = 0, xf = 1;
    std::array<float, kWlen + 1> tabA{}, tabB{};
    int key = -1;
    // ks
    std::vector<float> buf, buf2, exHist;
    int w = 0, exW = 0;
    double lp = 0, lp2 = 0, apx = 0, apy = 0, apx2 = 0, apy2 = 0, exAge = 0, exLp = 0, malletPh = 0;
    XSvf b1, b2, b3;
    // fmt
    struct Src { double ph = 0, det = 0, jit = 1, shim = 1, last = 0; };
    std::array<Src, 4> srcs;
    int nSrc = 1;
    XSvf fs[5], nasal, cons;
    double vpos = 0, vTarget = 0, fg[5]{1, 0.4, 0.3, 0.2, 0.1};
    int onsetC = 0;
};

class XSynth : public Engine {
public:
    XSynth(const EngineSpec& s, Algo a) : Engine(s), algo_(a) {}
    void prepare(double sr) override {
        sr_ = sr;
        sinT();
        if (algo_ == Algo::Wt) wtTables();
        const size_t len = size_t(std::ceil(sr / 18)) + 8;
        for (auto& v : v_) {
            v.dead = true;
            if (algo_ == Algo::Ks) { v.buf.assign(len, 0.f); v.buf2.assign(len, 0.f); v.exHist.assign(len, 0.f); }
        }
        bus_[0].assign(8192, 0.f);
        bus_[1].assign(8192, 0.f);
        fx_.prepare(sr, 8192);
        refresh(true);
    }
    void startNote(int note, float vel) override {
        ++noteCount_;
        if (mode_ == VoiceMode::Glide) {
            XVoice* h = nullptr;
            for (auto& x : v_)
                if (!x.dead && !x.killing && x.held && (!h || x.order > h->order)) h = &x;
            if (h && h->note != note) {
                const double from = h->hz * h->gMul;
                h->note = note; h->order = ++clock_; h->hz = hzOf(note); h->gMul = from / h->hz;
                if (algo_ == Algo::Fmt && seq_.size()) h->vTarget = vowelStart(true);
                if (algo_ == Algo::Wt) h->key = -1;
                return;
            }
        }
        const int cap = mode_ == VoiceMode::Poly ? maxV_ : 1;
        int live = 0;
        for (auto& x : v_) {
            if (x.dead || x.killing) continue;
            if (mode_ == VoiceMode::Poly && x.note == note) steal(x);
            else ++live;
        }
        while (live >= cap) {
            XVoice* o = nullptr;
            for (auto& x : v_)
                if (!x.dead && !x.killing && (!o || x.order < o->order)) o = &x;
            if (!o) break;
            steal(*o);
            --live;
        }
        XVoice* v = nullptr;
        for (auto& x : v_)
            if (x.dead) { v = &x; break; }
        if (!v) {
            for (auto& x : v_)
                if (!v || x.order < v->order) v = &x;
        }
        v->note = note; v->vel = clampd(vel, 0, 1); v->age = 0; v->order = ++clock_; v->held = true; v->killing = false; v->kill = 0; v->dead = false;
        v->hz = hzOf(note); v->gMul = 1; v->amp = v->flt = v->tim = v->tim2 = XEnv(); v->f = XSvf(); v->dc1 = v->dc2 = 0; v->pf = 1; v->released = false;
        init(*v);
        needCtl_ = true;
    }
    void noteOff(int note) override {
        for (auto& v : v_)
            if (!v.dead && v.note == note && v.held && !v.killing) release(v);
    }
    void allNotesOff() override {
        for (auto& v : v_)
            if (!v.dead && v.held) release(v);
    }
    void panic() override { for (auto& v : v_) v.dead = true; fx_.clear(); }

protected:
    void release(XVoice& v) {
        v.held = false;
        v.amp.stage = v.flt.stage = v.tim.stage = v.tim2.stage = 3;
        if (algo_ == Algo::Ks) v.released = true;
    }
    void steal(XVoice& v) { if (!v.killing) { v.killing = true; v.kill = 1; v.held = false; } }
    double hzOf(int note) const { return mtof(note + transpose_); }
    double vowelStart(bool next) {
        if (!seq_.empty()) {
            vseq_ = next ? (vseq_ + 1) % int(seq_.size()) : (vseq_ + 1) % int(seq_.size());
            return seq_[size_t(vseq_)];
        }
        return fm_.vowel;
    }
    void init(XVoice& v) {
        switch (algo_) {
            case Algo::Pd: v.ph1 = v.ph2 = 0; v.cyc1 = v.cyc2 = 0; break;
            case Algo::Wt:
                v.phs[0] = 0; v.phs[1] = rng_.uni(); v.phs[2] = rng_.uni(); v.phs[3] = rng_.uni();
                drift_ = clampd(drift_ + rng_.next() * wt_.drift * 0.25, -1, 1);
                v.posOff = rng_.next() * wt_.stepRand + drift_ * wt_.drift * 0.5;
                v.subPh = 0;
                v.key = -1;
                wtBuild(v, true);
                break;
            case Algo::Ks:
                std::fill(v.buf.begin(), v.buf.end(), 0.f);
                std::fill(v.buf2.begin(), v.buf2.end(), 0.f);
                std::fill(v.exHist.begin(), v.exHist.end(), 0.f);
                v.w = v.exW = 0; v.lp = v.lp2 = v.apx = v.apy = v.apx2 = v.apy2 = 0; v.exAge = 0; v.exLp = 0; v.malletPh = 0;
                v.b1 = v.b2 = v.b3 = XSvf();
                if (ks_.body[0] > 0) { v.b1.set(ks_.body[0], 4, sr_); v.b2.set(ks_.body[1], 5, sr_); v.b3.set(ks_.body[2], 6, sr_); }
                break;
            case Algo::Fmt:
                v.nSrc = std::clamp(fm_.choir, 1, 4);
                for (int i = 0; i < v.nSrc; ++i) v.srcs[size_t(i)] = {i ? double(rng_.uni()) : 0.0, i ? (i % 2 ? 1 : -1) * std::ceil(i / 2.0) * fm_.choirDet : 0.0, 1, 1, 0};
                for (auto& f : v.fs) f = XSvf();
                v.vpos = v.vTarget = vowelStart(false);
                v.onsetC = fm_.onset;
                v.nasal = v.cons = XSvf();
                break;
        }
    }
    void update() override {
        const double sr = sr_;
        const auto& vm = s("voiceMode");
        mode_ = vm.empty() ? VoiceMode::Poly : voiceModeFrom(vm);
        maxV_ = std::clamp(int(std::lround(n("poly") > 0 ? n("poly") : 8)), 1, 16);
        glideTau_ = (0.005 + std::pow(unit(n("glide")), 2) * 1.2) / 3;
        transpose_ = int(std::lround(n("transpose")));
        velSense_ = unit(n("velSense"));
        level_ = unit(n("level")) * 1.1;
        ampC_ = envPrep(egSec(n("aA"), 6), egSec(n("aD"), 8), unit(n("aS")), egSec(n("aR"), 10), sr);
        fltC_ = envPrep(egSec(n("fA"), 6), egSec(n("fD"), 8), unit(n("fS")), egSec(n("fR"), 10), sr);
        fType_ = idx(s("fType"), kFilt, 1);
        fCut_ = 30 * std::pow(18000.0 / 30, unit(n("cutoff")));
        fRes_ = unit(n("reso"));
        fEnv_ = bip(n("fEnv")) * 6000;
        fKey_ = n("fKey") / 100;
        fVel_ = unit(n("fVel"));
        lfoWave_ = idx(s("lfoWave"), kLfoW);
        const auto& ls = s("lfoSync");
        lfoRate_ = !ls.empty() && ls != "OFF" ? bpm() / 60 / std::max(0.0625, syncBeats(ls)) : 0.05 * std::pow(400.0, unit(n("lfoRate")));
        lfoDelay_ = std::pow(unit(n("lfoDelay")), 2) * 4;
        lfoPitch_ = std::pow(unit(n("lfoPitch")), 2) * 200;
        lfoCut_ = unit(n("lfoCut")) * 3600;
        lfoTim_ = unit(n("lfoTim")) * 0.6;
        lfoAmp_ = unit(n("lfoAmp"));
        pEnv_ = bip(n("pEnv")) * 2400;
        pDecay_ = egSec(n("pDecay"), 2);
        FxSettings fx;
        fx.drive = n("drive"); fx.chorusDepth = n("chorus"); fx.chorusRate = 0.5; fx.delayDiv = s("delayDiv"); fx.delayFb = n("delayFb"); fx.delayMix = n("delayMix"); fx.revMix = n("revMix");
        fx_.set(fx, bpm());
        timC_ = tim2C_ = envPrep(0.001, 0.3, 0, 0.3, sr);
        switch (algo_) {
            case Algo::Pd: {
                timC_ = envPrep(egSec(n("d1A"), 6), egSec(n("d1D"), 8), unit(n("d1S")), egSec(n("d1R"), 10), sr);
                tim2C_ = envPrep(egSec(n("d2A"), 6), egSec(n("d2D"), 8), unit(n("d2S")), egSec(n("d2R"), 10), sr);
                pd_.w1a = idx(s("w1a"), kPdWaves); pd_.w2a = idx(s("w2a"), kPdWaves);
                const auto& b1 = s("w1b"); const auto& b2 = s("w2b");
                pd_.w1b = b1.empty() || b1 == "—" ? pd_.w1a : idx(b1, kPdWaves);
                pd_.w2b = b2.empty() || b2 == "—" ? pd_.w2a : idx(b2, kPdWaves);
                pd_.sel = idx(s("lineSel"), kPdLines);
                pd_.ratio2 = std::pow(2.0, (n("l2Detune") + n("l2Fine") / 100) / 12);
                pd_.l1 = unit(n("l1Level")) * 0.7; pd_.l2 = unit(n("l2Level")) * 0.7;
                pd_.ring = s("ring") == "ON"; pd_.noise = unit(n("noise"));
                pd_.dcw1 = unit(n("dcw1")); pd_.dcw2 = unit(n("dcw2"));
                pd_.keyFollow = n("keyFollow") / 100; pd_.velDcw = unit(n("velDcw")) * 0.4;
                break;
            }
            case Algo::Wt:
                timC_ = tim2C_ = envPrep(egSec(n("tA"), 6), egSec(n("tD"), 8), unit(n("tS")), egSec(n("tR"), 10), sr);
                wt_.tA = idx(s("tableA"), kWtTables); wt_.tB = idx(s("tableB"), kWtTables);
                wt_.pos = unit(n("pos")); wt_.morph = unit(n("morph"));
                wt_.posEnv = bip(n("posEnv")); wt_.morphEnv = bip(n("morphEnv")); wt_.morphLfo = unit(n("morphLfo")) * 0.6; wt_.velPos = unit(n("velPos")) * 0.5;
                wt_.tilt = bip(n("tilt")) * 1.2;
                wt_.stretch = std::pow(2.0, bip(n("stretch")) * 1.5);
                wt_.odd = std::min(1.0, 1 - bip(n("oddEven"))); wt_.even = std::min(1.0, 1 + bip(n("oddEven")));
                wt_.stepRand = unit(n("stepRand")) * 0.5; wt_.drift = unit(n("drift"));
                wt_.uni = std::clamp(int(n("unison")), 1, 4);
                wt_.uniDet = unit(n("uniDet")) * 40;
                wt_.sub = unit(n("sub")); wt_.noise = unit(n("noiseLvl"));
                for (auto& v : v_) v.key = -1;
                break;
            case Algo::Ks: {
                ks_.exc = idx(s("exciter"), kExciters);
                ks_.burst = 0.0005 + std::pow(unit(n("burst")), 2) * 0.05;
                ks_.hard = unit(n("hardness"));
                ks_.exBright = 0.04 + std::pow(ks_.hard, 2) * 0.96;
                ks_.pressure = unit(n("pressure"));
                ks_.pos = 0.02 + unit(n("position")) * 0.48;
                ks_.t60 = 0.08 * std::pow(250.0, unit(n("decay")));
                ks_.relT60 = 0.02 + std::pow(1 - unit(n("mute")), 2) * 3;
                ks_.damp = std::min(0.94, unit(n("damping")) * 0.94);
                ks_.stiff = unit(n("stiffness"));
                ks_.drum = unit(n("drum"));
                ks_.buzz = unit(n("buzz"));
                ks_.strings = s("strings") == "2" ? 2 : 1;
                ks_.detune = n("detune");
                const auto& body = s("body");
                ks_.body[0] = ks_.body[1] = ks_.body[2] = 0;
                for (const auto& bd : kBodies)
                    if (body == bd.id) for (int k = 0; k < 3; ++k) ks_.body[k] = bd.f[k];
                ks_.bodyMix = body == "NONE" ? 0 : unit(n("bodyMix"));
                break;
            }
            case Algo::Fmt: {
                fm_.voice = idx(s("voice"), kVoices, 1);
                fm_.vowel = unit(n("vowel")) * 4; fm_.vowel2 = unit(n("vowel2")) * 4;
                fm_.diph = s("diph") == "ON";
                fm_.diphTime = 0.03 + std::pow(unit(n("diphTime")), 2) * 2;
                fm_.slew = 0.004 + std::pow(unit(n("slew")), 2) * 0.4;
                seq_.clear();
                for (const auto& q : vowelSeqs())
                    if (s("vseq") == q.id) seq_ = q.v;
                fm_.shift = std::pow(2.0, (unit(n("shift")) - 0.5) * 2 * 0.6);
                fm_.width = 0.5 + unit(n("width")) * 2;
                fm_.src = idx(s("source"), kSources);
                fm_.tension = unit(n("tension")); fm_.breath = unit(n("breath")) * 0.6;
                fm_.jitter = unit(n("jitter")); fm_.shimmer = unit(n("shimmer"));
                fm_.robot = s("robot") == "ON";
                fm_.vibRate = 3 + unit(n("vibRate")) * 5; fm_.vibDepth = fm_.robot ? 0 : unit(n("vibDepth")) * 80; fm_.vibDelay = unit(n("vibDelay")) * 1.2;
                fm_.choir = std::clamp(int(n("choir")), 1, 4); fm_.choirDet = unit(n("choirDet")) * 30;
                fm_.onset = idx(s("onset"), kOnsets);
                break;
            }
        }
    }

    void wtBuild(XVoice& v, bool now) {
        const auto& T = wtTables();
        const double posMod = wt_.posEnv * v.tim.v + lfoVal_ * lfoTim_ + v.posOff + wt_.velPos * v.vel;
        const double pos = clampd(wt_.pos + posMod, 0, 1);
        const double morph = clampd(wt_.morph + wt_.morphEnv * v.tim2.v + lfoVal_ * wt_.morphLfo, 0, 1);
        const double hz = v.hz * v.gMul;
        const int maxN = std::max(1, std::min(kH, int(std::floor(sr_ * 0.45 / (hz * (1 + wt_.uniDet / 600) * std::max(1.0, wt_.stretch))))));
        const int key = (int(std::lround(pos * 400)) * 401 + int(std::lround(morph * 400))) * 65 + maxN;
        if (!now && key == v.key) return;
        v.key = key;
        const auto& tA = T[size_t(wt_.tA)];
        const auto& tB = T[size_t(wt_.tB)];
        const double fp = pos * (kFr - 1);
        const int f0 = int(fp), f1 = std::min(kFr - 1, f0 + 1);
        const double ft = fp - f0;
        double amps[kH + 1]{}, pw = 0;
        for (int nn = 1; nn <= kH; ++nn) {
            const double sn = nn / wt_.stretch;
            const int i0 = int(std::floor(sn));
            const double it = sn - i0;
            auto rd = [&](const std::array<Frame, kFr>& tab, int fr) {
                const double a = i0 >= 1 && i0 <= kH ? tab[size_t(fr)][size_t(i0)] : 0;
                const double b2 = i0 + 1 >= 1 && i0 + 1 <= kH ? tab[size_t(fr)][size_t(i0 + 1)] : 0;
                return a + (b2 - a) * it;
            };
            const double a = rd(tA, f0) * (1 - ft) + rd(tA, f1) * ft;
            const double b2 = rd(tB, f0) * (1 - ft) + rd(tB, f1) * ft;
            double m = (a + (b2 - a) * morph) * std::pow(nn, wt_.tilt) * (nn % 2 ? wt_.odd : wt_.even);
            if (nn > maxN) m = 0;
            amps[nn] = m;
            pw += m * m;
        }
        const double g = pw > 0 ? 0.42 / std::sqrt(pw * 0.5) : 0;
        std::swap(v.tabA, v.tabB);
        auto& tb = v.tabB;
        tb.fill(0);
        const float* S = sinT();
        for (int nn = 1; nn <= maxN; ++nn) {
            const float a = float(amps[nn] * g);
            if (a < 1e-5f) continue;
            const int step = nn * 16;
            for (int i = 0; i < kWlen; ++i) tb[size_t(i)] += a * S[(step * i) & 4095];
        }
        tb[kWlen] = tb[0];
        v.xf = now ? 1 : 0;
        if (now) v.tabA = tb;
    }
    double pdTick(XVoice& v, double hz, double dt) {
        const double kf = 1 - pd_.keyFollow * clampd((v.note - 36) / 60.0, 0, 1);
        const double lt = v.lfoAmt * lfoTim_;
        const double d1 = clampd(pd_.dcw1 * v.tim.v * kf + pd_.velDcw * v.vel + lt, 0, 0.995);
        const double d2 = clampd(pd_.dcw2 * v.tim2.v * kf + pd_.velDcw * v.vel + lt, 0, 0.995);
        v.ph1 += hz * dt; if (v.ph1 >= 1) { v.ph1 -= 1; v.cyc1 ^= 1; }
        v.ph2 += hz * pd_.ratio2 * dt; if (v.ph2 >= 1) { v.ph2 -= 1; v.cyc2 ^= 1; }
        const double l1 = pd_.sel != 1 ? pdWave(v.cyc1 ? pd_.w1b : pd_.w1a, v.ph1, d1) : 0;
        double l2 = 0;
        if (pd_.sel != 0) {
            const int w2 = pd_.sel == 2 ? (v.cyc2 ? pd_.w1b : pd_.w1a) : (v.cyc2 ? pd_.w2b : pd_.w2a);
            const double ph = pd_.noise > 0 ? frac(v.ph2 + rng_.next() * 0.5 * pd_.noise * 0.35 + 1) : v.ph2;
            l2 = pdWave(w2, ph, pd_.sel == 2 ? d1 : d2);
        }
        if (pd_.ring) return l1 * (pd_.sel == 1 ? 1 : l2) * 1.2 * pd_.l1 + l2 * pd_.l2 * 0.3;
        return l1 * pd_.l1 + l2 * pd_.l2;
    }
    double wtTick(XVoice& v, double hz, double dt) {
        double s = 0;
        if (v.xf < 1) v.xf = std::min(1.0, v.xf + 1.0 / 128);
        const int uni = wt_.uni;
        for (int u = 0; u < uni; ++u) {
            const double det = uni > 1 ? std::pow(2.0, (u - (uni - 1) / 2.0) * wt_.uniDet / 1200 / std::max(1.0, (uni - 1) / 2.0)) : 1;
            double ph = v.phs[u] + hz * det * dt;
            ph -= std::floor(ph);
            v.phs[u] = ph;
            const double x = ph * kWlen;
            const int k = int(x);
            const double t = x - k;
            const double a = v.tabA[size_t(k)] + (v.tabA[size_t(k + 1)] - v.tabA[size_t(k)]) * t;
            const double b2 = v.tabB[size_t(k)] + (v.tabB[size_t(k + 1)] - v.tabB[size_t(k)]) * t;
            s += a + (b2 - a) * v.xf;
        }
        s /= std::sqrt(double(uni));
        if (wt_.sub > 0) { v.subPh = frac(v.subPh + hz * 0.5 * dt); s += sinf1(v.subPh) * wt_.sub * 0.5; }
        if (wt_.noise > 0) s += rng_.next() * wt_.noise * 0.3;
        return s;
    }
    double ksLoop(XVoice& st, std::vector<float>& buf, double rdl, int which, double c, double g) {
        const int len = int(buf.size());
        double rp = st.w - rdl;
        while (rp < 0) rp += len;
        const int i0 = int(rp);
        const double fr = rp - i0;
        const double y = buf[size_t(i0)] + (buf[size_t((i0 + 1) % len)] - buf[size_t(i0)]) * fr;
        double& lpv = which ? st.lp2 : st.lp;
        lpv = y * (1 - ks_.damp) + lpv * ks_.damp;
        double z = lpv;
        if (ks_.stiff > 0) {
            double& ax = which ? st.apx2 : st.apx;
            double& ay = which ? st.apy2 : st.apy;
            const double o = c * z + ax - c * ay;
            ax = z; ay = o; z = o;
        }
        if (ks_.drum > 0 && rng_.uni() < ks_.drum * 0.5) z = -z;
        if (ks_.buzz > 0) { const double d = 1 + ks_.buzz * 8; z = z * (1 - ks_.buzz) + (std::tanh(z * d) / d + std::fabs(z) * 0.15) * ks_.buzz; }
        return z * g;
    }
    double ksTick(XVoice& v, double hz, double dt) {
        const int len = int(v.buf.size());
        double ex = 0;
        const double age = v.exAge;
        v.exAge += dt;
        const double burst = ks_.burst;
        switch (ks_.exc) {
            case 1: ex = age < 0.0015 ? (1 - age / 0.0015) * 1.6 + rng_.next() * 0.3 : age < burst * 0.4 ? rng_.next() * 0.2 * (1 - age / (burst * 0.4)) : 0; break;
            case 2: { const double T = 0.0008 + (1 - ks_.hard) * 0.004; ex = age < T ? std::sin(kPi * age / T) * 1.4 : 0; break; }
            case 3: ex = v.held ? rng_.next() * ks_.pressure * 0.22 : 0; break;
            case 4: v.malletPh += hz * 1.5 * dt; ex = age < burst ? (rng_.next() * 0.8 + std::sin(v.malletPh * kTau) * 0.6) * (1 - age / burst) : 0; break;
            case 5: ex = v.held ? rng_.next() * ks_.pressure * 0.12 : 0; break;
            default: ex = age < burst ? rng_.next() * (1 - age / burst) : 0;
        }
        v.exLp += (ex - v.exLp) * ks_.exBright;
        double e = v.exLp * (0.5 + 0.7 * v.vel);
        const double D = std::min(sr_ / hz, double(len - 4));
        const int P = std::max(1, int(std::lround(D * clampd(ks_.pos + v.lfoAmt * lfoTim_ * 0.45, 0.01, 0.5))));
        v.exHist[size_t(v.exW)] = float(e);
        const double pe = v.exHist[size_t((v.exW - P + len) % len)];
        v.exW = (v.exW + 1) % len;
        e -= pe * 0.9;
        const double t60 = v.released && ks_.exc != 3 && ks_.exc != 5 ? ks_.relT60 : ks_.t60;
        const double g = std::pow(10.0, -3 / (std::max(0.01, t60) * hz));
        const double lpD = ks_.damp / (1 - ks_.damp), c = -ks_.stiff * 0.85, apD = (1 - c) / (1 + c);
        const double fb = ksLoop(v, v.buf, std::max(2.0, D - lpD - (ks_.stiff > 0 ? apD : 0) - 0.5), 0, c, g);
        double y = e + fb;
        v.buf[size_t(v.w)] = float(y);
        if (ks_.strings > 1) {
            const double D2 = D / std::pow(2.0, ks_.detune / 1200);
            const double fb2 = ksLoop(v, v.buf2, std::max(2.0, D2 - lpD - (ks_.stiff > 0 ? apD : 0) - 0.5), 1, c, g);
            const double y2 = e * 0.8 + fb2;
            v.buf2[size_t(v.w)] = float(y2);
            y = (y + y2) * 0.62;
        }
        v.w = (v.w + 1) % len;
        if (ks_.bodyMix > 0 && ks_.body[0] > 0) {
            const double b = v.b1.run(y, 2) * 1.3 + v.b2.run(y, 2) + v.b3.run(y, 2) * 0.7;
            y = y * (1 - ks_.bodyMix * 0.6) + b * ks_.bodyMix * 1.4;
        }
        return y * 0.9;
    }
    void fmtCtl(XVoice& v, double age, double cdt) {
        double target = v.vTarget;
        if (fm_.diph) target = v.vTarget + (fm_.vowel2 - v.vTarget) * clampd(age / std::max(0.01, fm_.diphTime), 0, 1);
        target += v.lfoAmt * lfoTim_ * 2;
        v.vpos += (clampd(target, 0, 4) - v.vpos) * (1 - std::exp(-cdt / std::max(0.002, fm_.slew)));
        const auto f = vowelAt(fm_.voice, v.vpos);
        for (int k = 0; k < 5; ++k) {
            const double hz = f[size_t(k)] * fm_.shift, bw = f[size_t(10 + k)] * fm_.width;
            v.fs[k].set(hz, hz / std::max(20.0, bw), sr_);
            v.fg[k] = std::pow(10.0, f[size_t(5 + k)] / 20);
        }
    }
    double fmtTick(XVoice& v, double hz, double dt) {
        const double age = v.age;
        const double vibAmt = fm_.vibDepth * clampd((age - fm_.vibDelay) / 0.4, 0, 1);
        double f0 = hz * std::pow(2.0, std::sin(age * fm_.vibRate * kTau) * vibAmt / 1200);
        if (fm_.robot) f0 = 440 * std::pow(2.0, std::round(12 * std::log2(f0 / 440)) / 12);
        double src = 0, open = 0;
        for (int i = 0; i < v.nSrc; ++i) {
            auto& s = v.srcs[size_t(i)];
            const double fr = f0 * std::pow(2.0, s.det / 1200) * s.jit;
            s.ph += fr * dt;
            if (s.ph >= 1) {
                s.ph -= 1;
                s.jit = 1 + rng_.next() * fm_.jitter * 0.03;
                s.shim = 1 - rng_.uni() * fm_.shimmer * 0.4;
            }
            const double x = s.ph;
            double g;
            if (fm_.src == 1) g = 1 - 2 * x;
            else if (fm_.src == 2) g = x < 0.3 ? 1 : -0.43;
            else if (fm_.src == 3) g = 0;
            else {
                const double oq = 0.4 + (1 - fm_.tension) * 0.4, tp = oq * 0.66;
                const double u = x < tp ? 0.5 * (1 - std::cos(kPi * x / tp)) : x < oq ? std::cos(kPi / 2 * (x - tp) / (oq - tp)) : 0;
                g = clampd((u - s.last) * (fr > 1 ? 1 / (fr * dt * 6) : 1), -3, 3);
                s.last = u;
                if (x < oq) open += 1;
            }
            src += g * s.shim;
        }
        src /= std::sqrt(double(v.nSrc));
        const double nz = rng_.next();
        src += nz * (fm_.src == 3 ? 0.9 : fm_.breath * (0.25 + 0.75 * std::min(1.0, open)));
        double onsetGain = 1, cons = 0;
        if (const int c = v.onsetC) {
            if (c == 1 || c == 2) {
                if (age < 0.09) { v.cons.set(c == 1 ? 6500 : 3200, 2, sr_); cons = v.cons.run(nz, 2) * (1 - age / 0.09) * 1.4; onsetGain = clampd(age / 0.07, 0, 1); }
            } else if (c >= 3 && c <= 5) {
                static const double cf[6] = {0, 0, 0, 4200, 1800, 700};
                if (age < 0.018) { v.cons.set(cf[c], 3, sr_); cons = v.cons.run(nz, 2) * (1 - age / 0.018) * 2; onsetGain = clampd((age - 0.01) / 0.02, 0, 1); }
            } else if (age < 0.08) {
                v.nasal.set(c == 6 ? 250 : 300, 6, sr_);
                const double hum = v.nasal.run(src, 2) * 1.5, mix = clampd(age / 0.08, 0, 1);
                cons = hum * (1 - mix);
                onsetGain = mix;
            }
        }
        double y = 0;
        for (int k = 0; k < 5; ++k) y += v.fs[k].run(src, 2) * v.fg[k];
        return y * 0.55 * onsetGain + cons * 0.6;
    }

    void render(float* L, float* R, int nf) override {
        bool any = false;
        for (auto& v : v_) any |= !v.dead;
        if (!any && quiet_ > sr_ * 4) return;
        quiet_ = any ? 0 : quiet_ + nf;
        nf = std::min(nf, 8192);
        float* bl = bus_[0].data();
        float* br = bus_[1].data();
        const double dt = 1 / sr_;
        const double bendM = cents(bend() * 100);
        for (int i = 0; i < nf; ++i) {
            const bool ctl = (i & 15) == 0;
            if (ctl) {
                const double prev = lfoPh_;
                lfoPh_ = frac(lfoPh_ + lfoRate_ * 16 * dt);
                const double p = lfoPh_;
                switch (lfoWave_) {
                    case 1: lfoVal_ = std::sin(p * kTau); break;
                    case 2: lfoVal_ = 1 - 2 * p; break;
                    case 3: lfoVal_ = p < 0.5 ? 1 : -1; break;
                    case 4: if (p < prev) lfoSh_ = rng_.next(); lfoVal_ = lfoSh_; break;
                    default: lfoVal_ = p < 0.5 ? 4 * p - 1 : 3 - 4 * p;
                }
            }
            double mix = 0;
            for (auto& v : v_) {
                if (v.dead) continue;
                const double a = v.amp.tick(ampC_), fe = v.flt.tick(fltC_);
                v.tim.tick(timC_);
                v.tim2.tick(tim2C_);
                if (ctl || needCtl_) {
                    const double age = v.age;
                    v.lfoAmt = lfoVal_ * (lfoDelay_ > 0 ? clampd(age / lfoDelay_, 0, 1) : 1);
                    if (v.gMul != 1) { v.gMul = 1 + (v.gMul - 1) * std::exp(-16 * dt / std::max(0.003, glideTau_)); if (std::fabs(v.gMul - 1) < 1e-4) v.gMul = 1; }
                    v.pf = v.gMul * std::pow(2.0, pEnv_ * std::exp(-age / std::max(0.005, pDecay_)) / 1200) * std::pow(2.0, v.lfoAmt * lfoPitch_ / 1200) * bendM;
                    if (fType_) {
                        const double c = fEnv_ * fe + v.lfoAmt * lfoCut_ + fKey_ * (v.note - 60) * 100 + fVel_ * v.vel * 2400;
                        v.f.set(fCut_ * std::pow(2.0, c / 1200), 0.6 + std::pow(fRes_, 1.5) * 18, sr_);
                    }
                    if (algo_ == Algo::Wt && (i & 127) == 0) wtBuild(v, false);
                    if (algo_ == Algo::Fmt) fmtCtl(v, age, dt * 16);
                }
                const double hz = v.hz * v.pf;
                double s;
                switch (algo_) {
                    case Algo::Pd: s = pdTick(v, hz, dt); break;
                    case Algo::Wt: s = wtTick(v, hz, dt); break;
                    case Algo::Ks: s = ksTick(v, hz, dt); break;
                    default: s = fmtTick(v, hz, dt);
                }
                v.age += dt;
                const double y0 = s - v.dc1 + 0.995 * v.dc2;
                v.dc1 = s; v.dc2 = y0;
                double y = fType_ ? v.f.run(y0, fType_) : y0;
                y *= a * ((1 - velSense_) + velSense_ * v.vel) * (1 - lfoAmp_ * (0.5 - 0.5 * v.lfoAmt));
                if (v.killing) { v.kill = std::max(0.0, v.kill - dt / 0.005); y *= v.kill; if (v.kill <= 0) v.dead = true; }
                if (!v.held && v.amp.stage == 3 && v.amp.v < 1e-4) v.dead = true;
                mix += y;
            }
            needCtl_ = false;
            const float o = float(std::tanh(mix * level_));
            bl[i] = o;
            br[i] = o;
        }
        fx_.process(bl, br, nf);
        for (int i = 0; i < nf; ++i) { L[i] += bl[i]; R[i] += br[i]; }
    }

private:
    Algo algo_;
    std::array<XVoice, 20> v_;
    VoiceMode mode_ = VoiceMode::Poly;
    int maxV_ = 8, transpose_ = 0, fType_ = 1, lfoWave_ = 0, vseq_ = -1;
    double glideTau_ = 0.01, velSense_ = 0.5, level_ = 1, fCut_ = 8000, fRes_ = 0, fEnv_ = 0, fKey_ = 0, fVel_ = 0;
    double lfoRate_ = 1, lfoDelay_ = 0, lfoPitch_ = 0, lfoCut_ = 0, lfoTim_ = 0, lfoAmp_ = 0, pEnv_ = 0, pDecay_ = 0.1;
    double lfoPh_ = 0, lfoVal_ = 0, drift_ = 0, quiet_ = 0;
    float lfoSh_ = 0;
    EnvC ampC_, fltC_, timC_, tim2C_;
    struct { int w1a = 0, w1b = 0, w2a = 1, w2b = 1, sel = 0; double ratio2 = 1, l1 = 0.7, l2 = 0, noise = 0, dcw1 = 0, dcw2 = 0, keyFollow = 0, velDcw = 0; bool ring = false; } pd_;
    struct { int tA = 0, tB = 4, uni = 1; double pos = 0, morph = 0, posEnv = 0, morphEnv = 0, morphLfo = 0, velPos = 0, tilt = 0, stretch = 1, odd = 1, even = 1, stepRand = 0, drift = 0, uniDet = 0, sub = 0, noise = 0; } wt_;
    struct { int exc = 0, strings = 1; double burst = 0.01, hard = 0.5, exBright = 0.5, pressure = 0.5, pos = 0.2, t60 = 1, relT60 = 0.2, damp = 0.3, stiff = 0, drum = 0, buzz = 0, detune = 0, body[3]{0, 0, 0}, bodyMix = 0; } ks_;
    struct { int voice = 1, src = 0, choir = 1, onset = 0; double vowel = 0, vowel2 = 4, diphTime = 0.3, slew = 0.05, shift = 1, width = 1, tension = 0.5, breath = 0, jitter = 0, shimmer = 0, vibRate = 5, vibDepth = 0, vibDelay = 0, choirDet = 0; bool diph = false, robot = false; } fm_;
    std::vector<double> seq_;
    uint64_t clock_ = 0, noteCount_ = 0;
    bool needCtl_ = false;
    Rng rng_{4242};
    std::vector<float> bus_[2];
    FxRack fx_;
};

}  // namespace

std::unique_ptr<Engine> makeXSynth(const std::string& kind, const EngineSpec& s) {
    const Algo a = kind == "pd" ? Algo::Pd : kind == "wavetable" ? Algo::Wt : kind == "strings" ? Algo::Ks : Algo::Fmt;
    return std::make_unique<XSynth>(s, a);
}

}  // namespace maxdesk::synth
