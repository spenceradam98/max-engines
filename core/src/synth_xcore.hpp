// MaxDesk core — the DSP core of RESON-X, SPEC-DRIVE and FIZMO-90.
//
// A line-for-line port of the RESON-X ('rx'), SPEC-DRIVE ('sd') and FIZMO-90 ('tw') parts of MAX Tracker's
// src/lib/xsynthCore.js, with the voice management, envelopes, SVF, pitch envelope, global LFO and PRINT stage they
// share: the same maths in doubles, the same float tables and Float32Array-sized state, the same seeded generator and
// the same expression order, so a render matches the tracker's sample for sample. tools/synthparity/xcore_check.mjs
// renders both and compares them; keep the two in step.
//
// Patch compiles the panel values into the core's patch the way rxParams.js / sdParams.js / fzParams.js do, and
// fingerprint() builds SPEC-DRIVE's built-in sources and analyses a loaded sample the way specAnalysis.js does.
// Self-contained (no Engine dependency) so the parity tool can build it alone.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace maxdesk::synth::xcore {

constexpr int kTab = 4096, kH = 64, kFr = 16, kWlen = 256;
constexpr double kPi = 3.141592653589793;
constexpr double kKill = 0.005;
constexpr int kSdP = 48, kSdFrames = 24;

inline const float* sinTab() {
    static const std::vector<float> t = [] {
        std::vector<float> v(kTab + 1);
        for (int i = 0; i <= kTab; ++i) v[size_t(i)] = float(std::sin((double(i) / kTab) * kPi * 2));
        return v;
    }();
    return t.data();
}
inline double xsin(double ph) {
    const float* S = sinTab();
    const double x = (ph - std::floor(ph)) * kTab;
    const int i = int(x);
    return S[i] + (S[i + 1] - S[i]) * (x - i);
}
inline double cl(double v, double a, double b) { return v < a ? a : v > b ? b : v; }
inline double jround(double v) { return std::floor(v + 0.5); }

// ---- the wavetable library (24 tables × 16 frames × 64 harmonics), as xsynthCore.js builds it -------------------
inline uint32_t lcg(uint32_t s) { return s * 1664525u + 1013904223u; }
inline double rnd1(double seed) {  // JS rnd(seed)() — the first draw of a seeded generator
    uint32_t s = uint32_t(int64_t(seed)) ? uint32_t(int64_t(seed)) : 1u;
    s = lcg(s);
    return s / 4294967296.0;
}
inline double gauss(double x, double c, double w) { return std::exp(-((x - c) * (x - c)) / (2 * w * w)); }
inline double fact(int k) { double r = 1; for (int i = 2; i <= k; ++i) r *= i; return r; }
inline double besselJ(int m, double x) {
    double s = 0;
    for (int k = 0; k < 14; ++k) s += ((k % 2 ? -1 : 1) * std::pow(x / 2, 2 * k + m)) / (fact(k) * fact(k + m));
    return s;
}
inline double tableFn(int t, double f, int n) {
    static const double VOW[5][3] = {{730, 1090, 2440}, {530, 1840, 2480}, {270, 2290, 3010}, {570, 840, 2410}, {300, 870, 2240}};
    switch (t) {
        case 0: { if (f < 0.5) { const double tt = f * 2; return (1.0 / n) * (1 - tt) + (n % 2 ? 1.0 / n : 0) * tt; } const double duty = 0.5 - (f - 0.5) * 0.9; return std::fabs(std::sin(kPi * n * duty)) / n; }
        case 1: return std::fabs(std::sin(kPi * n * (0.5 - f * 0.46))) / n;
        case 2: return n <= 1 + f * 30 ? 1 / std::sqrt(double(n)) : 0;
        case 3: return (n == 1 ? 0.6 : 0) + gauss(n, 2 + f * 40, 1.6);
        case 4: {
            const double v = std::min(3.999, f * 4); const int i = int(v); const double tt = v - i; const double hz = n * 110.0;
            double a = 0;
            for (int k = 0; k < 3; ++k) { const double c = VOW[i][k] + (VOW[i + 1][k] - VOW[i][k]) * tt; a += gauss(hz, c, 80 + k * 40) * (1 - k * 0.3); }
            return a + 0.02 / n;
        }
        case 5: {
            static const int bars[9] = {1, 2, 3, 4, 6, 8, 10, 12, 16};
            int k = -1;
            for (int j = 0; j < 9; ++j) if (bars[j] == n) { k = j; break; }
            if (k < 0) return 0;
            return std::max(0.0, 1 - std::fabs(k / 8.0 - f) * 2.2) * 0.8 + (k == 0 ? 0.4 : 0);
        }
        case 6: {
            static const int odd[9] = {1, 3, 5, 7, 11, 13, 17, 19, 23};
            for (int k = 0; k < 9; ++k) if (odd[k] == n) return std::pow(0.82 - f * 0.25, k);
            return 0.02 * f / n;
        }
        case 7: { const double r = 1 + f * 6; return std::fabs(std::sin(kPi * r) * r / (kPi * (r * r - n * n) + 0.0001)) * 2 / std::sqrt(double(n)); }
        case 8: {
            const double I = f * 6;
            auto j = [](int m, double x) { double s = 0, t = 1; for (int k = 0; k < 12; ++k) { s += t * std::pow(x / 2, 2 * k + m) / (fact(k) * fact(k + m)); t = -t; } return s; };
            return std::fabs((n % 2 ? j((n - 1) / 2, I) : 0)) + (n == 1 ? 0.2 : 0);
        }
        case 9: { const double I = f * 5; const int m = int(jround((n - 1) / 3.0)); return std::fabs((n - 1) % 3 == 0 ? besselJ(m, I) : 0) + (n == 1 ? 0.15 : 0); }
        case 10: { const double a = rnd1(n * 97 + 3), b = rnd1(n * 131 + 7); return (a * (1 - f) + b * f) / std::pow(n, 0.8); }
        case 11: return (n == 1 ? 1 : 0) + (n > 6 ? gauss(n, 12 + f * 30, 3) * 0.7 : 0);
        case 12: return (n == 1 || n == 2 || n == 4 || n == 8 || n == 16 || n == 32) ? std::pow(0.5 + f * 0.45, std::log2(double(n))) : 0;
        case 13: return (1.0 / n) * std::fabs(std::cos(kPi * n * (0.05 + f * 0.2)));
        case 14: return (1 / std::sqrt(double(n))) * (0.2 + 0.8 * std::fabs(std::sin(n * (0.3 + f * 1.2))));
        case 15: return std::pow(n, -(2.6 - f * 1.9));
        case 16: return (1.0 / n) * (n % 2 ? 1 : 0.3 + f * 0.7) * (1 + 0.3 * std::sin(n * 0.7));
        case 17: return (1 / std::pow(n, 1.2)) * std::fabs(std::sin(kPi * n * (1.0 / 7 + f * 0.1))) * 1.4;
        case 18: return (n == 1 ? 1 : 0) + (n > 1 ? std::pow(n, -(3 - f * 2.2)) : 0);
        case 19: { static const double w[4] = {0.5, 0.25, 0.125, 0.0625}; return std::fabs(std::sin(kPi * n * (w[std::min(3, int(f * 4))]))) / n; }
        case 20: return rnd1(n * 17 + 1) > 0.62 - f * 0.3 ? 1 / std::pow(n, 0.5) : 0;
        case 21: return gauss(n, 1 + (1 - f) * 4, 2) + gauss(n, 20 + f * 30, 4) * 0.6;
        case 22: { const double hz = n * 110.0; return gauss(hz, 600, 120) + gauss(hz, 900 + f * 1800, 160) * 0.8 + gauss(hz, 2600, 220) * 0.3 + 0.01 / n; }
        default: return rnd1(n * 7 + 1) * (0.2 + f) / std::pow(n, 0.6 - f * 0.4);
    }
}
using Frame = std::array<float, kH + 1>;
using Table = std::array<Frame, kFr>;
inline const std::vector<Table>& tables() {
    static const std::vector<Table> T = [] {
        std::vector<Table> v(24);
        for (int ti = 0; ti < 24; ++ti)
            for (int fr = 0; fr < kFr; ++fr) {
                Frame& a = v[size_t(ti)][size_t(fr)];
                a.fill(0.f);
                double peak = 0;
                for (int n = 1; n <= kH; ++n) {
                    double x = tableFn(ti, fr / double(kFr - 1), n);
                    if (!(x == x) || x == 0) x = 0;  // JS `fn(...) || 0`
                    const double val = std::max(0.0, x);
                    a[size_t(n)] = float(val);
                    peak = std::max(peak, val);
                }
                if (peak > 0) for (int n = 1; n <= kH; ++n) a[size_t(n)] = float(a[size_t(n)] / peak);
            }
        return v;
    }();
    return T;
}

// ---- the core patch (the `v` object compile*() hands the worklet) ---------------------------------------------------
struct EnvSpec { double a = 0.001, d = 0.3, s = 0, r = 0.3; };
struct EnvC { double inc = 1, dCo = 0, rCo = 0, s = 1; };
inline EnvC envPrep(const EnvSpec& e, double sr) {
    const double a = std::max(0.0005, e.a), d = std::max(0.002, e.d), r = std::max(0.003, e.r);
    return {1 / (a * sr), std::exp(-4 / (d * sr)), std::exp(-4 / (r * sr)), cl(e.s, 0, 1)};
}
struct Rx {
    std::vector<double> ratios, gains, t60s;
    int exc = 1;
    double hard = 0.6, exDecay = 0.02, pos = 0.1, velHard = 0.5, tension = 0, tensDecay = 0.1, relMul = 1;
    double wgMix = 0, wgFb = 0.7, wgDamp = 0.3, wgTune = 1;
};
struct Sd {
    int P = kSdP, count = 32;
    double morph = 0, scan = 0, speed = 1;
    bool freeze = false, loop = true;
    double dyn = 0.5, scanRand = 0, harm = 0, stretch = 1, shift = 0, odd = 1, even = 1, tilt = 0;
    double lowCut = 1, highCut = kSdP, blur = 0.02, scanEnv = 0, morphEnv = 0, velScan = 0;
};
struct Tw {
    int tabs[4] = {3, 4, 11, 16};
    double pos = 0, posEnv = 0, posLfo = 0, step = 0, drift = 0;
    int vmode = 0;
    double x = 0, y = 0;
    double pts[4][2]{};
    double vtime = 1, orbit = 1, orbitR = 0, vecLfo = 0;
    int layers = 1;
    double l2Mul = 1, l2Lvl = 0, sub = 0;
};
struct Patch {
    int algo = 0;    // 0 rx (RESON-X), 1 sd (SPEC-DRIVE), 2 tw (FIZMO-90)
    int vmode = 0;   // 0 poly, 1 mono, 2 glide
    int maxV = 8, transpose = 0;
    double glideTau = 0.03, velSense = 0.5, level = 0.8;
    EnvSpec amp;
    struct { int type = 0; double cut = 18000, res = 0, env = 0, key = 0, vel = 0; EnvSpec e; } filt;
    struct { int wave = 0; double rate = 1, delay = 0, pitch = 0, cut = 0, tim = 0, amp = 0; } lfo;
    struct { double env = 0, decay = 0.1; } pitch;
    bool print = false;
    double printBits = 12, printRate = 26040;
    EnvSpec tim, tim2;
    Rx rx;
    Sd sd;
    Tw tw;
    // engine FX (the shared rack after the core)
    double drive = 0, chorus = 0, delayMix = 0, delayFb = 35, revMix = 0;
    std::string delayDiv = "1/8";
};

// ---- SPEC-DRIVE fingerprints ----------------------------------------------------------------------------------------
struct Fingerprint {
    std::string name;
    double f0 = 110, conf = 1, dur = 1;
    int nFrames = 0, P = kSdP;
    std::vector<float> frames;  // [ratio, level] × P × nFrames
};
inline const std::vector<std::string>& sdBuiltins() {
    static const std::vector<std::string> b = {"VOX AH", "VOX OO", "VOX EE→AH", "CHOIR", "BREAK", "PIANO", "BELL", "BRASS", "ORGAN", "GLASS"};
    return b;
}
inline double formant(const double* fs, int n, double hz) {
    double a = 0;
    for (int k = 0; k < 3; ++k) a = a + gauss(n * hz, fs[k], 90 + k * 50) * (1 - k * 0.25);
    return a + 0.015 / n;
}
inline void sdRecipe(int which, double f, int n, double& r, double& a, double& dur) {
    static const double AH[3] = {730, 1090, 2440}, OO[3] = {300, 870, 2240}, EE[3] = {270, 2290, 3010}, OH[3] = {570, 840, 2410};
    switch (which) {
        default: dur = 1.2; r = n; a = formant(AH, n, 130 * (1 + 0.01 * std::sin(f * 9))); break;
        case 1: dur = 1.2; r = n; a = formant(OO, n, 130); break;
        case 2: { dur = 1.5; double v[3]; for (int k = 0; k < 3; ++k) v[k] = EE[k] + (AH[k] - EE[k]) * f; r = n; a = formant(v, n, 140); break; }
        case 3: { dur = 2; const double q = rnd1(n * 31); r = n * (1 + (q - 0.5) * 0.006); a = formant(OH, n, 120) * (0.7 + 0.3 * std::sin(f * 6 + n)); break; }
        case 4: { dur = 2; const double hit = std::exp(-std::fmod(f * 8, 1.0) * 5); const double q = rnd1(n * 7 + std::floor(f * 8) * 13); r = n * (1 + (q - 0.5) * 0.3); a = (0.2 + q) * hit * std::pow(n, -0.5); break; }
        case 5: dur = 3; r = n * std::sqrt(1 + 0.0004 * n * n); a = std::pow(n, -1.1) * std::fabs(std::sin((kPi * n) / 7.3)) * std::exp(-f * n * 0.5); break;
        case 6: {
            dur = 4;
            static const double R[12] = {0.5, 1, 1.183, 1.506, 2, 2.514, 2.662, 3.011, 4.166, 5.433, 6.796, 8.215};
            if (n <= 12) { r = R[n - 1] * 2; a = std::exp(-f * (1 + n * 0.6)); } else { r = n * 2; a = 0; }
            break;
        }
        case 7: dur = 1.5; r = n; a = std::pow(n, -(2.6 - 1.8 * std::sin(kPi * std::min(1.0, f * 1.4)))); break;
        case 8: dur = 1; r = n; a = (n == 1 || n == 2 || n == 3 || n == 4 || n == 6 || n == 8) ? 0.8 / std::sqrt(double(n)) : 0; break;
        case 9: dur = 3; r = n * (1 + 0.002 * n); a = (n == 1 ? 1 : 0) + gauss(n, 14 + f * 18, 3) * 0.6; break;
    }
}
inline const Fingerprint& builtinFingerprint(const std::string& name) {
    static const std::vector<Fingerprint> all = [] {
        std::vector<Fingerprint> v;
        for (int w = 0; w < int(sdBuiltins().size()); ++w) {
            Fingerprint fp;
            fp.name = sdBuiltins()[size_t(w)];
            std::vector<double> fr;
            double eMax = 1e-12, dur = 1;
            for (int f = 0; f < kSdFrames; ++f) {
                double e = 0;
                for (int n = 1; n <= kSdP; ++n) {
                    double r = 0, a = 0;
                    sdRecipe(w, f / double(kSdFrames - 1), n, r, a, dur);
                    const double val = std::max(0.0, a);
                    fr.push_back(r); fr.push_back(val);
                    e += val * val;
                }
                eMax = std::max(eMax, e);
            }
            const double g = 1 / std::sqrt(eMax);
            for (size_t i = 1; i < fr.size(); i += 2) fr[i] *= g;
            fp.f0 = 110; fp.conf = 1; fp.dur = dur; fp.nFrames = kSdFrames; fp.P = kSdP;
            fp.frames.assign(fr.begin(), fr.end());
            v.push_back(std::move(fp));
        }
        return v;
    }();
    for (const auto& f : all) if (f.name == name) return f;
    return all[0];
}

// specAnalysis.js analyzeBuffer: a mono sample → its fingerprint (24 frames × 48 partials on the f0 comb).
Fingerprint analyzeSample(const float* x, size_t len, double sr, const std::string& name = "", double forceF0 = 0);

// ---- the core -------------------------------------------------------------------------------------------------------
struct XEnv { double v = 0; int stage = 0; };
inline double envTick(XEnv& st, const EnvC& c) {
    if (st.stage == 0) { st.v += c.inc; if (st.v >= 1) { st.v = 1; st.stage = 1; } }
    else if (st.stage == 1) st.v = c.s + (st.v - c.s) * c.dCo;
    else if (st.stage == 3) st.v *= c.rCo;
    return st.v;
}
struct Svf {
    double s1 = 0, s2 = 0, a1 = 0, a2 = 0, a3 = 0, k = 1;
    void set(double hz, double q, double sr) {
        const double g = std::tan(kPi * cl(hz, 15, sr * 0.45) / sr);
        k = 1 / std::max(0.3, q); a1 = 1 / (1 + g * (g + k)); a2 = g * a1; a3 = g * a2;
    }
    double run(double x, int mode) {
        const double v3 = x - s2;
        const double v1 = a1 * s1 + a2 * v3;
        const double v2 = s2 + a2 * s1 + a3 * v3;
        s1 = 2 * v1 - s1; s2 = 2 * v2 - s2;
        if (mode == 1) return v2;
        if (mode == 2) return v1;
        return x - k * v1 - v2;
    }
};

struct Step { double at = 0; bool hasTim = false, hasMorph = false, hasVx = false, hasVy = false; double tim = 0, morph = 0, vx = 0, vy = 0; };
struct Event { int type = 0; int note = 60; double vel = 1, at = 0; Step step; };  // 0 on, 1 off, 2 step

struct Voice {
    int note = 60;
    double vel = 1, age = 0, born = 0, hz = 440, gMul = 1, kill = 0, dc1 = 0, dc2 = 0, pEnv = 1, pf = 1, lfoAmt = 0;
    bool held = true, dead = false, needCtl = true, released = false;
    int n = 0;
    XEnv amp, flt, tim, tim2;
    Svf f;
    double sTim = 0; bool hasMorph = false, hasVx = false, hasVy = false; double sMorph = 0, sVx = 0, sVy = 0;
    // rx
    std::vector<float> my1, my2, ma1, ma2, mb, mw, wg;
    double hard = 0, exAge = 0, exLp = 0, chPh = 0, rms = 1, wgLp = 0;
    int wgW = 0;
    // sd
    std::vector<float> sph, sa, st;
    double scan = 0, sg = 0;
    bool first = true;
    // tw
    double phs[2]{}, xf = 1, drift = 0, subPh = 0;
    std::array<float, kWlen + 1> tabA{}, tabB{};
    bool keyValid = false;
    long key[4]{};
};

class Core {
public:
    explicit Core(double sr) : sr_(sr) { sinTab(); tables(); voices_.reserve(32); events_.reserve(256); }
    double clock = 0;

    void setPatch(const Patch& p) { v_ = p; has_ = true; prep(); }
    void setBlob(std::shared_ptr<const Fingerprint> a, std::shared_ptr<const Fingerprint> b) { blobA_ = std::move(a); blobB_ = std::move(b); }
    void panic() { voices_.clear(); events_.clear(); }
    void clearEvents() { events_.clear(); }
    void on(int note, double vel, double at) { Event e; e.type = 0; e.note = note; e.vel = vel; e.at = at; push(e); }
    void off(int note, double at) { Event e; e.type = 1; e.note = note; e.at = at; push(e); }
    void step(const Step& s) { Event e; e.type = 2; e.at = s.at; e.step = s; push(e); }
    void allOff() { for (auto& vc : voices_) noteOffVoice(vc); }
    bool anyActive() const { for (const auto& vc : voices_) if (!vc.dead) return true; return !events_.empty(); }

    void render(float* L, float* R, int n) {
        const double sr = sr_; const double dt = 1 / sr;
        std::fill(L, L + n, 0.f); if (R != L) std::fill(R, R + n, 0.f);
        if (!has_) return;
        const Patch& v = v_;
        const double now0 = clock;
        const auto& lfo = v.lfo;
        for (int i = 0; i < n; ++i) {
            const double now = now0 + i * dt;
            while (!events_.empty() && events_.front().at <= now) {
                const Event e = events_.front();
                events_.erase(events_.begin());
                if (e.type == 0) noteOn(e.note, e.vel, hasStep_ && std::fabs(step_.at - e.at) < 1e-6 ? &step_ : nullptr);
                else if (e.type == 1) noteOff(e.note);
                else { step_ = e.step; hasStep_ = true; }
            }
            const bool ctl = (i & 15) == 0;
            if (ctl) {
                const double prev = lfoPh_;
                lfoPh_ = std::fmod(lfoPh_ + lfo.rate * 16 * dt, 1.0);
                const double p = lfoPh_; double w;
                switch (lfo.wave) {
                    case 1: w = std::sin(p * kPi * 2); break;
                    case 2: w = 1 - 2 * p; break;
                    case 3: w = p < 0.5 ? 1 : -1; break;
                    case 4: if (p < prev) lfoSH_ = rand() * 2 - 1; w = lfoSH_; break;
                    default: w = p < 0.5 ? 4 * p - 1 : 3 - 4 * p;
                }
                lfoVal_ = w;
            }
            double mix = 0;
            for (size_t vi = 0; vi < voices_.size(); ++vi) {
                Voice& vc = voices_[vi];
                if (vc.dead) continue;
                const double a = envTick(vc.amp, ampC_);
                const double fe = envTick(vc.flt, fltC_);
                envTick(vc.tim, timC_); envTick(vc.tim2, tim2C_);
                if (ctl || vc.needCtl) {
                    vc.needCtl = false;
                    const double age = now - vc.born;
                    const double lfoFade = lfo.delay > 0 ? cl(age / lfo.delay, 0, 1) : 1;
                    vc.lfoAmt = lfoVal_ * lfoFade;
                    if (vc.gMul != 1) {
                        vc.gMul = 1 + (vc.gMul - 1) * std::exp(-16 * dt / std::max(0.003, v.glideTau != 0 ? v.glideTau : 0.03));
                        if (std::fabs(vc.gMul - 1) < 1e-4) vc.gMul = 1;
                    }
                    vc.pEnv = std::pow(2, (v.pitch.env * std::exp(-age / std::max(0.005, v.pitch.decay != 0 ? v.pitch.decay : 0.1))) / 1200);
                    vc.pf = vc.gMul * vc.pEnv * std::pow(2, (vc.lfoAmt * lfo.pitch) / 1200);
                    if (v.filt.type) {
                        const double cents = v.filt.env * fe + vc.lfoAmt * lfo.cut + v.filt.key * (vc.note - 60) * 100 + v.filt.vel * vc.vel * 2400;
                        vc.f.set(v.filt.cut * std::pow(2, cents / 1200), 0.6 + std::pow(v.filt.res, 1.5) * 18, sr);
                    }
                    if (v.algo == 2 && (i & 127) == 0) twBuild(vc, false, age);
                    if (v.algo == 0) rxCtl(vc, age);
                    if (v.algo == 1) sdCtl(vc, dt * 16);
                }
                const double hz = vc.hz * (vc.pf != 0 ? vc.pf : 1);
                double s;
                if (v.algo == 0) s = rxTick(vc, hz, dt);
                else if (v.algo == 1) s = sdTick(vc, dt);
                else s = twTick(vc, hz, dt);
                const double y0 = s - vc.dc1 + 0.995 * vc.dc2; vc.dc1 = s; vc.dc2 = y0;
                double y = v.filt.type ? vc.f.run(y0, v.filt.type) : y0;
                const double velG = (1 - v.velSense) + v.velSense * vc.vel;
                y *= a * velG * (1 - lfo.amp * (0.5 - 0.5 * vc.lfoAmt));
                if (vc.kill != 0) { vc.kill = std::max(0.0, vc.kill - dt / kKill); y *= vc.kill; if (vc.kill <= 0) vc.dead = true; }
                if (!vc.held && vc.amp.stage == 3 && vc.amp.v < 1e-4) vc.dead = true;
                mix += y;
            }
            if ((i & 63) == 0) {
                bool any = false;
                for (const auto& x : voices_) if (x.dead) { any = true; break; }
                if (any) voices_.erase(std::remove_if(voices_.begin(), voices_.end(), [](const Voice& x) { return x.dead; }), voices_.end());
            }
            double out = std::tanh(mix * v.level);
            if (v.print && pr_) {
                Print& pr = *pr_;
                const double f = pr.f2.run(pr.f.run(out, 1), 1);
                pr.acc += pr.inc;
                if (pr.acc >= 1) { pr.acc -= 1; pr.held = jround(cl(f, -1, 1) * pr.q) / pr.q; }
                out = pr.held;
            }
            L[i] = float(out); R[i] = float(out);
        }
        clock = now0 + n * dt;
    }

private:
    struct Print { double acc = 1, held = 0, inc = 0, q = 2048; Svf f, f2; };
    double rand() { rs_ = lcg(rs_); return rs_ / 4294967296.0; }
    void push(const Event& e) {
        // JS: push, then a stable sort by time
        auto it = std::upper_bound(events_.begin(), events_.end(), e.at, [](double t, const Event& x) { return t < x.at; });
        events_.insert(it, e);
    }
    void prep() {
        const Patch& v = v_; const double sr = sr_;
        if (v.print) {
            if (!pr_) pr_ = std::make_unique<Print>();
            pr_->f.set(v.printRate * 0.42, 0.707, sr); pr_->f2.set(v.printRate * 0.42, 0.707, sr);
            pr_->inc = v.printRate / sr; pr_->q = std::pow(2, v.printBits - 1);
        }
        ampC_ = envPrep(v.amp, sr);
        fltC_ = envPrep(v.filt.e, sr);
        timC_ = envPrep(v.tim, sr);
        tim2C_ = envPrep(v.tim2, sr);
    }
    void steal(Voice& vc) { if (vc.kill == 0) { vc.kill = 1; vc.held = false; } }
    double hzOf(int note) const { return 440 * std::pow(2, (note + v_.transpose - 69) / 12.0); }

    void noteOn(int note, double vel, const Step* st) {
        const Patch& v = v_;
        std::vector<Voice*> live;
        for (auto& x : voices_) if (x.kill == 0 && !x.dead) live.push_back(&x);
        ++noteCount_;
        if (v.vmode == 2) {
            Voice* held = nullptr;
            for (Voice* x : live) if (x->held && (!held || x->age > held->age)) held = x;
            if (held && held->note != note) {
                const double from = held->hz * held->gMul;
                held->note = note; held->age = clock; held->hz = hzOf(note);
                held->gMul = from / held->hz;
                stepInto(*held, st);
                if (v.algo == 2) held->keyValid = false;  // legato()
                return;
            }
        }
        const int cap = v.vmode == 0 ? std::max(1, std::min(16, v.maxV != 0 ? v.maxV : 8)) : 1;
        Voice* same = nullptr;
        if (v.vmode == 0) for (Voice* x : live) if (x->note == note) { same = x; break; }
        if (same) steal(*same);
        std::vector<Voice*> others;
        for (Voice* x : live) if (x != same) others.push_back(x);
        if (int(others.size()) >= cap) {
            std::stable_sort(others.begin(), others.end(), [](const Voice* a, const Voice* b) { return a->age < b->age; });
            const size_t k = others.size() - size_t(cap) + 1;
            for (size_t j = 0; j < k; ++j) steal(*others[j]);
        }
        Voice vc;
        vc.note = note; vc.vel = cl(vel, 0, 1); vc.age = clock; vc.born = clock; vc.held = true; vc.kill = 0; vc.dead = false;
        vc.hz = hzOf(note); vc.gMul = 1; vc.pEnv = 1; vc.n = noteCount_; vc.needCtl = true; vc.pf = 0; vc.lfoAmt = 0;
        stepInto(vc, st);
        init(vc);
        voices_.push_back(std::move(vc));
    }
    void noteOffVoice(Voice& vc) {
        if (!vc.held || vc.kill != 0) return;
        vc.held = false; vc.amp.stage = 3; vc.flt.stage = 3; vc.tim.stage = 3; vc.tim2.stage = 3;
        if (v_.algo == 0) vc.released = true;
    }
    void noteOff(int note) { for (auto& vc : voices_) if (vc.note == note) noteOffVoice(vc); }
    void stepInto(Voice& vc, const Step* st) {
        vc.sTim = st && st->hasTim ? st->tim : 0;
        vc.hasMorph = st && st->hasMorph; vc.sMorph = vc.hasMorph ? st->morph : 0;
        vc.hasVx = st && st->hasVx; vc.sVx = vc.hasVx ? st->vx : 0;
        vc.hasVy = st && st->hasVy; vc.sVy = vc.hasVy ? st->vy : 0;
    }
    void init(Voice& vc) {
        if (v_.algo == 0) rxInit(vc);
        else if (v_.algo == 1) sdInit(vc);
        else twInit(vc);
    }

    // ---- RESON-X ----------------------------------------------------------------------------------------------------
    void rxInit(Voice& vc) {
        const Rx& r = v_.rx; const size_t n = r.ratios.size();
        vc.my1.assign(n, 0.f); vc.my2.assign(n, 0.f); vc.ma1.assign(n, 0.f); vc.ma2.assign(n, 0.f); vc.mb.assign(n, 0.f);
        const double pos = cl(r.pos + vc.sTim * 0.2, 0.02, 0.5);
        vc.mw.assign(n, 0.f);
        double sum = 0;
        for (size_t k = 0; k < n; ++k) { const double w = r.gains[k] * (0.2 + 0.8 * std::fabs(std::sin(kPi * double(k + 1) * pos))); vc.mw[k] = float(w); sum += w; }
        if (sum > 0) for (size_t k = 0; k < n; ++k) vc.mw[k] = float(vc.mw[k] / sum);
        vc.hard = cl(r.hard + r.velHard * (vc.vel - 0.5) + vc.sTim * 0.3, 0, 1);
        vc.exAge = 0; vc.exLp = 0; vc.chPh = 0; vc.rms = 1;
        const size_t len = size_t(std::ceil(sr_ / 18)) + 8;
        if (r.wgMix > 0) vc.wg.assign(len, 0.f); else vc.wg.clear();
        vc.wgW = 0; vc.wgLp = 0;
        vc.released = false;
    }
    void rxCtl(Voice& vc, double age) {
        const Rx& r = v_.rx; const double sr = sr_;
        const double hz = vc.hz * (vc.pf != 0 ? vc.pf : 1);
        const double bend = 1 + r.tension * std::exp(-age / std::max(0.005, r.tensDecay));
        const double relMul = vc.released ? r.relMul : 1;
        for (size_t k = 0; k < r.ratios.size(); ++k) {
            const double f = hz * r.ratios[k] * bend;
            if (f >= sr * 0.45) { vc.mb[k] = 0; vc.ma1[k] = 0; vc.ma2[k] = 0; continue; }
            const double w = (2 * kPi * f) / sr;
            const double rr = std::pow(10, -3 / (std::max(0.005, r.t60s[k] * relMul) * sr));
            vc.ma1[k] = float(2 * rr * std::cos(w)); vc.ma2[k] = float(rr * rr); vc.mb[k] = float(std::sin(w) * vc.mw[k]);
        }
    }
    double rxTick(Voice& vc, double hz, double dt) {
        const Rx& r = v_.rx; const double sr = sr_;
        const double age = vc.exAge; vc.exAge += dt;
        const double h = vc.hard;
        double ex = 0;
        switch (r.exc) {
            case 1: { const double T = 0.0004 + (1 - h) * 0.006; ex = age < T ? std::sin(kPi * age / T) * (1.5708 / (T * sr)) : 0; break; }
            case 2: { const double d = std::max(0.002, r.exDecay); ex = age < d * 4 ? (rand() * 2 - 1) * std::exp(-age / d) * 0.35 : 0; break; }
            case 3: ex = vc.held ? (rand() * 2 - 1) * 0.06 * (0.4 + vc.vel) : 0; break;
            case 4: {
                const double T = 0.03 + (1 - h) * 0.05;
                if (age < T) { const double f = 4500 * std::pow(220.0 / 4500, age / T); vc.chPh += f * dt; ex = std::sin(vc.chPh * kPi * 2) * (1 - age / T) * 0.05; }
                break;
            }
            default: ex = age < dt * 1.5 ? 1 : 0;
        }
        const double lpc = 0.04 + h * h * 0.96;
        vc.exLp += (ex - vc.exLp) * lpc;
        const double e = vc.exLp * (0.35 + 0.65 * vc.vel);
        double s = 0;
        const size_t n = r.ratios.size();
        for (size_t k = 0; k < n; ++k) {
            const double y = vc.mb[k] * e + vc.ma1[k] * double(vc.my1[k]) - vc.ma2[k] * double(vc.my2[k]);
            vc.my2[k] = vc.my1[k]; vc.my1[k] = float(y); s += y;
        }
        if (!vc.wg.empty()) {
            const int len = int(vc.wg.size());
            const double D = cl(sr / (hz * r.wgTune), 2, len - 2);
            double rp = vc.wgW - D; while (rp < 0) rp += len;
            const int i0 = int(rp); const double fr = rp - i0;
            const double y = vc.wg[size_t(i0)] + (double(vc.wg[size_t((i0 + 1) % len)]) - vc.wg[size_t(i0)]) * fr;
            vc.wgLp = y * (1 - r.wgDamp) + vc.wgLp * r.wgDamp;
            vc.wg[size_t(vc.wgW)] = float(std::tanh(s * 0.5 + e * 0.3 + vc.wgLp * r.wgFb * (vc.released ? r.relMul : 1)));
            vc.wgW = (vc.wgW + 1) % len;
            s = s * (1 - r.wgMix * 0.7) + y * r.wgMix;
        }
        vc.rms = vc.rms * 0.9995 + std::fabs(s) * 0.0005;
        if (age > 0.08 && vc.rms < 2e-6 && !(r.exc == 3 && vc.held)) vc.dead = true;
        return s * 1.6;
    }

    // ---- SPEC-DRIVE -------------------------------------------------------------------------------------------------
    void sdInit(Voice& vc) {
        const Sd& d = v_.sd; const int P = d.P;
        vc.sph.assign(size_t(P), 0.f); vc.sa.assign(size_t(P), 0.f); vc.st.assign(size_t(P), 0.f);
        for (int k = 0; k < P; ++k) vc.sph[size_t(k)] = float(rand());
        vc.scan = cl(d.scan + vc.sTim * 0.5 + (rand() * 2 - 1) * d.scanRand, 0, 1);
        vc.first = true;
    }
    static bool sdFrame(const Fingerprint* src, int P, double pos, int k, double& r, double& a) {
        if (!src || !src->nFrames) return false;
        const int frames = src->nFrames;
        const double fp = cl(pos, 0, 1) * (frames - 1); const int f0 = int(fp); const int f1 = std::min(frames - 1, f0 + 1); const double t = fp - f0;
        const size_t ia = size_t((f0 * P + k) * 2), ib = size_t((f1 * P + k) * 2);
        const auto& S = src->frames;
        if (ib + 1 >= S.size() || ia + 1 >= S.size()) return false;
        r = S[ia] + (double(S[ib]) - S[ia]) * t;
        a = S[ia + 1] + (double(S[ib + 1]) - S[ia + 1]) * t;
        return true;
    }
    void sdCtl(Voice& vc, double cdt) {
        const Sd& d = v_.sd;
        if (!blobA_ && !blobB_) return;
        const double durA = std::max(0.05, blobA_ && blobA_->dur != 0 ? blobA_->dur : 1);
        if (!d.freeze) {
            vc.scan += (d.speed * cdt) / durA;
            if (vc.scan > 1) vc.scan = d.loop ? vc.scan - std::floor(vc.scan) : 1;
            if (vc.scan < 0) vc.scan = d.loop ? vc.scan + 1 : 0;
        }
        const double pos = cl(vc.scan + d.scanEnv * vc.tim.v + vc.lfoAmt * v_.lfo.tim + d.velScan * vc.vel, 0, 1);
        const double morph = cl((vc.hasMorph ? vc.sMorph : d.morph) + d.morphEnv * vc.tim2.v, 0, 1);
        const double hz = vc.hz * (vc.pf != 0 ? vc.pf : 1);
        const double ny = sr_ * 0.45;
        const double slew = vc.first ? 1 : 1 - std::exp(-cdt / std::max(0.0015, d.blur));
        vc.first = false;
        double pw = 0;
        for (int k = 0; k < d.P; ++k) {
            double amp = 0, ratio = k + 1;
            if (k < d.count) {
                double ra0 = 0, aa0 = 0, rb0 = 0, ab0 = 0;
                const bool A = sdFrame(blobA_.get(), d.P, pos, k, ra0, aa0);
                const bool B = sdFrame(blobB_.get(), d.P, pos, k, rb0, ab0);
                const double ra = A ? ra0 : k + 1; const double aa = A ? aa0 : 0;
                const double rb = B ? rb0 : ra; const double ab = B ? ab0 : aa;
                ratio = ra + (rb - ra) * morph;
                amp = aa + (ab - aa) * morph;
                ratio = ratio + ((k + 1) - ratio) * d.harm;
                ratio = std::pow(std::max(0.01, ratio), d.stretch);
                const int nn = k + 1;
                amp *= std::pow(nn, d.tilt) * (nn % 2 ? d.odd : d.even);
                if (nn < d.lowCut || nn > d.highCut) amp = 0;
            }
            const double f = hz * ratio + d.shift;
            if (f <= 0 || f >= ny) amp = 0;
            vc.st[size_t(k)] = float(f);
            vc.sa[size_t(k)] = float(vc.sa[size_t(k)] + (amp - vc.sa[size_t(k)]) * slew);
            pw += double(vc.sa[size_t(k)]) * vc.sa[size_t(k)];
        }
        vc.sg = pw > 0 ? 0.7 * d.dyn + (1 - d.dyn) * (0.5 / std::sqrt(pw * 0.5 + 1e-4)) : 0;
    }
    double sdTick(Voice& vc, double dt) {
        if (vc.st.empty()) return 0;
        double s = 0;
        const int P = v_.sd.P;
        for (int k = 0; k < P; ++k) {
            const double a = vc.sa[size_t(k)]; if (a < 1e-5) continue;
            double ph = vc.sph[size_t(k)] + vc.st[size_t(k)] * dt; ph -= std::floor(ph); vc.sph[size_t(k)] = float(ph);
            s += a * xsin(ph);
        }
        return s * vc.sg;
    }

    // ---- FIZMO-90 ---------------------------------------------------------------------------------------------------
    void twInit(Voice& vc) {
        vc.phs[0] = 0; vc.phs[1] = rand();
        vc.tabA.fill(0.f); vc.tabB.fill(0.f); vc.xf = 1; vc.keyValid = false;
        vc.drift = (rand() * 2 - 1);
        vc.subPh = 0;
        twBuild(vc, true, 0);
    }
    void vecAt(const Voice& vc, double age, double& ox, double& oy) const {
        const Tw& t = v_.tw;
        double x = t.x, y = t.y;
        if (t.vmode == 1 || t.vmode == 2) {
            const double seg = std::max(0.01, t.vtime);
            double u = age / seg;
            if (t.vmode == 2 && u > 1) u = 1 + std::fmod(u - 1, 2.0);
            const int i = int(std::min(2.0, std::floor(u))); const double f = cl(u - i, 0, 1);
            const double* a = t.pts[std::min(3, i)]; const double* b = t.pts[std::min(3, i + 1)];
            if (t.vmode == 2 && u >= 3) { const double* q = t.pts[3]; const double* r = t.pts[1]; x = q[0] + (r[0] - q[0]) * f; y = q[1] + (r[1] - q[1]) * f; }
            else { x = a[0] + (b[0] - a[0]) * f; y = a[1] + (b[1] - a[1]) * f; }
        } else if (t.vmode == 3) {
            const double ph = age * t.orbit * kPi * 2;
            x = t.x + std::cos(ph) * t.orbitR; y = t.y + std::sin(ph) * t.orbitR;
        }
        x += lfoVal_ * t.vecLfo;
        if (vc.hasVx) x = vc.sVx;
        if (vc.hasVy) y = vc.sVy;
        ox = cl(x, 0, 1); oy = cl(y, 0, 1);
    }
    void twBuild(Voice& vc, bool now, double age) {
        const Tw& t = v_.tw;
        double pos = cl(t.pos + t.posEnv * vc.tim.v + lfoVal_ * t.posLfo + vc.sTim * 0.5 + vc.drift * t.drift * 0.25, 0, 1);
        if (t.step > 0) { const double q = jround(pos * (kFr - 1)) / (kFr - 1); pos = pos + (q - pos) * t.step; }
        double x = 0, y = 0;
        vecAt(vc, age, x, y);
        const double hz = vc.hz * vc.gMul;
        const int maxN = std::max(1, std::min(kH, int(std::floor((sr_ * 0.45) / (hz * (t.layers > 1 ? std::max(1.0, t.l2Mul) : 1) * 1.01)))));
        const long key[4] = {long(jround(pos * 300)), long(jround(x * 200)), long(jround(y * 200)), long(maxN)};
        if (!now && vc.keyValid && key[0] == vc.key[0] && key[1] == vc.key[1] && key[2] == vc.key[2] && key[3] == vc.key[3]) return;
        std::copy(key, key + 4, vc.key); vc.keyValid = true;
        const double w[4] = {(1 - x) * (1 - y), x * (1 - y), (1 - x) * y, x * y};
        const double fp = pos * (kFr - 1); const int f0 = int(fp); const int f1 = std::min(kFr - 1, f0 + 1); const double ft = fp - f0;
        const auto& T = tables();
        double pw = 0;
        for (int n = 1; n <= kH; ++n) {
            double m = 0;
            for (int c = 0; c < 4; ++c) {
                if (w[c] < 1e-4) continue;
                const int ti = t.tabs[c] >= 0 && t.tabs[c] < 24 ? t.tabs[c] : 0;
                const Table& tab = T[size_t(ti)];
                m += (tab[size_t(f0)][size_t(n)] * (1 - ft) + tab[size_t(f1)][size_t(n)] * ft) * w[c];
            }
            if (n > maxN) m = 0;
            amps_[size_t(n)] = float(m); pw += m * m;
        }
        const double g = pw > 0 ? 0.42 / std::sqrt(pw * 0.5) : 0;
        std::swap(vc.tabA, vc.tabB);
        auto& tb = vc.tabB;
        tb.fill(0.f);
        const float* S = sinTab();
        for (int n = 1; n <= maxN; ++n) {
            const double a = amps_[size_t(n)] * g; if (a < 1e-5) continue;
            const int st = n * 16;
            for (int i = 0; i < kWlen; ++i) tb[size_t(i)] = float(tb[size_t(i)] + a * S[(st * i) & 4095]);
        }
        tb[kWlen] = tb[0];
        vc.xf = now ? 1 : 0;
        if (now) vc.tabA = tb;
    }
    double twTick(Voice& vc, double hz, double dt) {
        const Tw& t = v_.tw;
        if (vc.xf < 1) vc.xf = std::min(1.0, vc.xf + 1.0 / 128);
        const auto& A = vc.tabA; const auto& B = vc.tabB; const double xf = vc.xf;
        auto rd = [&](double ph) {
            const double x = ph * kWlen; const int k = int(x); const double f = x - k;
            const double a = A[size_t(k)] + (double(A[size_t(k + 1)]) - A[size_t(k)]) * f;
            const double b = B[size_t(k)] + (double(B[size_t(k + 1)]) - B[size_t(k)]) * f;
            return a + (b - a) * xf;
        };
        double ph = vc.phs[0] + hz * dt; ph -= std::floor(ph); vc.phs[0] = ph;
        double s = rd(ph);
        if (t.layers > 1) {
            double p2 = vc.phs[1] + hz * t.l2Mul * dt; p2 -= std::floor(p2); vc.phs[1] = p2;
            s = (s + rd(p2) * t.l2Lvl) / (1 + t.l2Lvl * 0.6);
        }
        if (t.sub != 0) { vc.subPh += hz * 0.5 * dt; vc.subPh -= std::floor(vc.subPh); s += xsin(vc.subPh) * t.sub * 0.5; }
        return s;
    }

    double sr_;
    Patch v_;
    bool has_ = false;
    EnvC ampC_, fltC_, timC_, tim2C_;
    std::vector<Voice> voices_;
    std::vector<Event> events_;
    Step step_;
    bool hasStep_ = false;
    double lfoPh_ = 0, lfoSH_ = 0, lfoVal_ = 0;
    int noteCount_ = 0;
    uint32_t rs_ = 0x2545f491u;
    std::unique_ptr<Print> pr_;
    std::array<float, kH + 1> amps_{};
    std::shared_ptr<const Fingerprint> blobA_, blobB_;
};

// ---- panel values → core patch (rxParams.js / sdParams.js / fzParams.js compile*) -----------------------------------
// get(id) returns a knob's number, a switch's 0 / 1; str(id) returns a selector's option text ("" if none).
using NumFn = std::function<double(const char*)>;
using StrFn = std::function<std::string(const char*)>;
Patch compile(const std::string& kind, const NumFn& get, const StrFn& str, double bpm);
bool isXcoreKind(const std::string& kind);

}  // namespace maxdesk::synth::xcore
