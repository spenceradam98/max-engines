// MaxDesk core — the DSP core of the twelve NOVA engines (HARMONIC WEAVER, FEEDBACK ECHO, RESONANT MODAL,
// STOCHASTIC MORPH, RING SHIFT, PARTICLE SWARM, QUANTUM OSC, VOWEL MORPH, MARBLE PHYSICS, FRACTAL CASCADE,
// ETHERIC DRIFT, NEURAL DECAY).
//
// A line-for-line port of MAX Tracker's src/lib/novaSynthCore.js: the same maths in doubles, the same float tables
// and delay buffers, the same seeded generator. tools/synthparity renders both and compares them sample for sample,
// so keep the two in step. Self-contained (no Engine dependency) so the parity tool can build it alone.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace maxdesk::synth::nova {

constexpr int kTab = 4096;
constexpr int kMaxV = 8;
constexpr double kKill = 0.005;
constexpr double kPi = 3.141592653589793;

inline const float* sinTab() {
    static const std::vector<float> t = [] {
        std::vector<float> v(kTab + 2, 0.f);
        for (int i = 0; i <= kTab; ++i) v[size_t(i)] = float(std::sin((double(i) / kTab) * kPi * 2));
        return v;
    }();
    return t.data();
}
inline double nsin(double ph) {
    const float* T = sinTab();
    const double x = (ph - std::floor(ph)) * kTab;
    const int i = int(x);
    const double a = T[i], b = T[i + 1];
    return a + (b - a) * (x - i);
}
inline double nclamp(double v, double a, double b) { return v < a ? a : v > b ? b : v; }
inline double nunit(double v) { return nclamp(v, 0, 127) / 127; }
inline double nbip(double v) { return (nclamp(v, 0, 127) - 64) / 64; }
inline double negSec(double v, double max) { return 0.001 + std::pow(nclamp(v, 0, 127) / 127, 2.4) * max; }
inline int ti(double v) { return std::isfinite(v) ? int(std::trunc(v)) : 0; }   // JS v | 0
inline double jround(double v) { return std::floor(v + 0.5); }                    // JS Math.round

inline const std::array<double, 11>& divBeats() { static const std::array<double, 11> d{16, 8, 4, 2, 1, 2.0 / 3, 0.75, 0.5, 1.0 / 3, 0.25, 0.125}; return d; }
inline const char* const* kinds() {
    static const char* const k[12] = {"weaver", "fbecho", "modal", "stoch", "ringshift", "swarm", "quantum", "vowel", "marble", "fractal", "etheric", "neural"};
    return k;
}
inline int algoOf(const std::string& kind) {
    for (int i = 0; i < 12; ++i)
        if (kind == kinds()[i]) return i;
    return 0;
}
inline const std::array<double, 16>& hashT() {
    static const std::array<double, 16> h = [] { std::array<double, 16> a{}; for (int k = 0; k < 16; ++k) a[size_t(k)] = std::fmod(k * 0.6180339887, 1.0) * 2 - 1; return a; }();
    return h;
}
constexpr double kFbRatio[5] = {0.5, 1, 1.5, 2, 3};
constexpr double kModal[6][8] = {
    {1, 2.756, 5.404, 8.933, 13.344, 18.638, 24.814, 31.87},
    {0.5, 1, 1.183, 1.506, 2, 2.514, 2.662, 3.011},
    {1, 2.32, 4.25, 6.63, 9.38, 12.5, 16, 19.9},
    {1, 1.62, 2.27, 2.61, 3.27, 3.66, 4.18, 4.69},
    {1, 2.001, 3.004, 4.009, 5.016, 6.025, 7.036, 8.049},
    {1, 3, 5, 7, 9, 11, 13, 15},
};
constexpr double kSwarm[4][8] = {{1, 1, 1, 1, 1, 1, 1, 1}, {1, 2, 0.5, 1, 2, 4, 0.5, 1}, {1, 2, 3, 4, 5, 6, 7, 8}, {1, 1.5, 2, 3, 0.75, 1, 1.5, 2}};
constexpr double kQSemis[6][6] = {{0, 12, -12, 24, -24, 36}, {0, 7, 12, 19, -5, 24}, {0, 3, 7, 10, 12, 15}, {0, 4, 7, 11, 12, 16}, {0, 2, 4, 6, 8, 10}, {0, 1, 2, 3, 4, 5}};
constexpr double kVow[5][3] = {{730, 1090, 2440}, {530, 1840, 2480}, {270, 2290, 3010}, {570, 840, 2410}, {300, 870, 2240}};
constexpr double kFrRatio[5] = {2, 3, 1.5, 1.6180339887, 1.4142135624};
inline const std::array<double, 4>& hilA() { static const std::array<double, 4> a = [] { std::array<double, 4> r{0.6923878, 0.9360654322959, 0.988229522686, 0.9987488452737}; for (auto& x : r) x = x * x; return r; }(); return a; }
inline const std::array<double, 4>& hilB() { static const std::array<double, 4> a = [] { std::array<double, 4> r{0.4021921162426, 0.856171088242, 0.9722909545651, 0.9952884791278}; for (auto& x : r) x = x * x; return r; }(); return a; }

struct NRng {
    uint32_t s;
    explicit NRng(uint32_t seed = 1) : s(seed) {}
    double next() { s = s * 1664525u + 1013904223u; return s / 4294967296.0; }
};
struct EnvC { double inc = 1, dCo = 0, rCo = 0, s = 1; };
inline EnvC envPrep(double a, double d, double s, double r, double sr) {
    a = std::max(0.0005, a); d = std::max(0.002, d); r = std::max(0.003, r);
    return {1 / (a * sr), std::exp(-4 / (d * sr)), std::exp(-4 / (r * sr)), nclamp(s, 0, 1)};
}
struct Env { double v = 0; int stage = 0; };
inline double envTick(Env& e, const EnvC& c) {
    if (e.stage == 0) { e.v += c.inc; if (e.v >= 1) { e.v = 1; e.stage = 1; } }
    else if (e.stage == 1) e.v = c.s + (e.v - c.s) * c.dCo;
    else if (e.stage == 3) e.v *= c.rCo;
    return e.v;
}
struct Svf { double s1 = 0, s2 = 0, a1 = 0, a2 = 0, a3 = 0, k = 1; };
inline void svfSet(Svf& f, double hz, double q, double sr) {
    const double g = std::tan(kPi * nclamp(hz, 15, sr * 0.45) / sr);
    const double k = 1 / std::max(0.3, q);
    f.k = k; f.a1 = 1 / (1 + g * (g + k)); f.a2 = g * f.a1; f.a3 = g * f.a2;
}
inline double svfRun(Svf& f, double x, int mode) {
    const double v3 = x - f.s2, v1 = f.a1 * f.s1 + f.a2 * v3, v2 = f.s2 + f.a2 * f.s1 + f.a3 * v3;
    f.s1 = 2 * v1 - f.s1; f.s2 = 2 * v2 - f.s2;
    if (mode == 1) return v2;
    if (mode == 2) return v1;
    return x - f.k * v1 - v2;
}
inline double blep(double t, double dt) {
    if (t < dt) { const double x = t / dt; return x + x - x * x - 1; }
    if (t > 1 - dt) { const double x = (t - 1) / dt; return x * x + x + x + 1; }
    return 0;
}
// 0 SINE · 1 TRI · 2 SAW · 3 SQR · 4 PULSE 25%
inline double wave(int w, double ph, double inc) {
    if (w == 0) return nsin(ph);
    if (w == 1) return 4 * std::abs(ph - 0.5) - 1;
    if (w == 2) return 2 * ph - 1 - blep(ph, inc);
    if (w == 3) { double p2 = ph + 0.5; if (p2 >= 1) p2 -= 1; return (ph < 0.5 ? 1 : -1) + blep(ph, inc) - blep(p2, inc); }
    double p2 = ph + 0.75; if (p2 >= 1) p2 -= 1;
    return (ph < 0.25 ? 1 : -1) + blep(ph, inc) - blep(p2, inc);
}

struct Voice {
    std::vector<float> buf;
    double ph[16]{}, ratio[16]{}, amp[16]{}, y1[16]{}, y2[16]{}, c1[16]{}, c2[16]{}, b[16]{};
    double x[16]{}, vv[16]{}, gl[16]{}, gr[16]{}, t[16]{}, h[4]{}, hil[32]{};
    Svf f, fR, f1, f2, f3, fn;
    Env ampE, flt, mot;
    NRng rng{1};
    bool active = false, held = false, needCtl = false;
    int note = 0, w = 0, seg = 0;
    double vel = 0, kill = 0, hz = 0, gMul = 1, pf = 1, lfoAmt = 0, mod = 0, t0 = 0, born = 0;
    double dc1 = 0, dc2 = 0, dc3 = 0, dc4 = 0, lp = 0, apX = 0, apY = 0, p0 = 0, p1 = 0, p2 = 0, last = 0, hd = 0, segPos = 0;
    double timer = 0, cur = 1, tg = 1, age2 = 0, rCur = 0, rTg = 0, pph = 0, sumDur = 0, g = 0, pr = 0, wS = 0, gE = 0;
    uint64_t age = 0;
};

struct Cfg {
    int algo = 0, vmode = 0, maxV = 8, transpose = 0, fType = 0, lfoWave = 0, n = 0;
    double glideTau = 0, velSense = 0, level = 0, cut = 0, res = 0, fEnv = 0, fKey = 0, fVel = 0;
    double lfoRate = 0, lfoDelay = 0, lfoPitch = 0, lfoCut = 0, lfoTim = 0, lfoAmp = 0, pEnv = 0, pDecay = 0, mAmt = 0;
    EnvC ampC, fltC, motC;
    // per algo
    double stretch = 0, oe = 0, weave = 0, wScale = 1, wRate = 0, tiltE = 0, shimmer = 0;
    int exc = 0; double excLvl = 0, burst = 0, ratio = 1, fb = 0, damp = 0, drive = 1, disp = 0;
    const double* mat = kModal[0]; int src = 0; double pressure = 0, fric = 0, q = 2, ngain = 0, tilt = 0, pos = 0, inh = 0;
    double aStep = 0, dStep = 0, barrier = 0, smooth = 0; int lock = 0;
    int waveA = 0; double ratioB = 1, ring = 0, shift = 0, fold = 0, sub = 0;
    const double* targets = kSwarm[0]; double attract = 0, turb = 0, damping = 0, width = 0; int wav = 0;
    const double* semis = kQSemis[0]; double rate = 0, bias = 0, gK = 0, unc = 0;
    int vA = 0, vB = 0, path = 0; double morph = 0, speed = 0, breath = 0;
    double drop = 0, rest = 0, tone = 0, t60 = 0, scatter = 0; int loop = 0;
    double rough = 0, fRatio = 2, twist = 0;
    double detune = 0, drift = 0, kD = 0, air = 0;
    double gain = 0, decK = 0, fbk = 0, dry = 0; int harm = 1;
    double win[12]{}, wrec[16]{}, wout[4]{};
};

/// The patch as numbers by id (a selector is its option index, a switch 0 / 1, voiceMode 0 POLY / 1 MONO / 2 GLIDE).
using PatchFn = std::function<double(const char*)>;

class Core {
public:
    explicit Core(double sr) : sr_(sr) {
        pool_.resize(kMaxV + 3);
        for (auto& v : pool_) v.buf.assign(size_t(std::ceil(sr / 8)) + 4, 0.f);
    }
    double clock = 0;
    bool hasPatch() const { return has_; }

    void on(int note, double vel, double at) { push({0, note, vel, at}); }
    void off(int note, double at) { push({1, note, 0, at}); }
    void clearEvents() { events_.clear(); }

    void setPatch(const std::string& kind, const PatchFn& p, double bpm) {
        const double sr = sr_;
        auto u = [&](const char* id) { return nunit(p(id)); };
        auto b = [&](const char* id) { return nbip(p(id)); };
        Cfg c;
        c.algo = algoOf(kind);
        c.vmode = ti(p("voiceMode"));
        { const double pv = p("poly"); c.maxV = int(nclamp(jround(pv != 0 && std::isfinite(pv) ? pv : 8), 1, kMaxV)); }
        c.glideTau = (0.005 + std::pow(u("glide"), 2) * 1.2) / 3;
        c.transpose = int(jround(p("transpose")));
        c.velSense = u("velSense"); c.level = u("level") * 1.1;
        c.ampC = envPrep(negSec(p("aA"), 6), negSec(p("aD"), 8), u("aS"), negSec(p("aR"), 10), sr);
        c.fType = ti(p("fType")); c.cut = 30 * std::pow(18000.0 / 30, u("cutoff")); c.res = u("reso");
        c.fEnv = b("fEnv") * 6000; c.fKey = p("fKey") / 100; c.fVel = u("fVel");
        c.fltC = envPrep(negSec(p("fA"), 6), negSec(p("fD"), 8), u("fS"), negSec(p("fR"), 10), sr);
        c.lfoWave = ti(p("lfoWave"));
        const int sync = ti(p("lfoSync"));
        c.lfoRate = sync > 0 ? ((bpm > 0 ? bpm : 120) / 60) / std::max(0.0625, divBeats()[size_t(std::min(sync - 1, 10))]) : 0.05 * std::pow(400.0, u("lfoRate"));
        c.lfoDelay = std::pow(u("lfoDelay"), 2) * 4; c.lfoPitch = std::pow(u("lfoPitch"), 2) * 200; c.lfoCut = u("lfoCut") * 3600;
        c.lfoTim = u("lfoTim") * 0.6; c.lfoAmp = u("lfoAmp");
        c.pEnv = b("pEnv") * 2400; c.pDecay = negSec(p("pDecay"), 2);
        c.motC = envPrep(negSec(p("mA"), 6), negSec(p("mD"), 8), u("mS"), negSec(p("mR"), 10), sr);
        c.mAmt = b("mAmt");
        switch (c.algo) {
            case 0:
                c.n = int(nclamp(jround(p("partials")), 2, 16)); c.stretch = b("stretch") * 0.06; c.oe = b("oddEven"); c.weave = u("weave");
                c.wScale = nclamp(p("weaveScale"), 1, 8); c.wRate = 0.02 * std::pow(400.0, u("weaveRate")); c.tiltE = -1.2 + b("tilt") * 1.2; c.shimmer = u("shimmer");
                break;
            case 1:
                c.exc = ti(p("exciter")); c.excLvl = u("excLevel") * 0.5; c.burst = (0.002 + std::pow(u("burst"), 2) * 0.3) * sr;
                c.ratio = kFbRatio[int(nclamp(ti(p("ratio")), 0, 4))]; c.fb = u("feedback") * 0.998; c.damp = u("damp") * 0.9;
                c.drive = 1 + u("drive") * 8; c.disp = u("disperse") * 0.7;
                break;
            case 2:
                c.mat = kModal[int(nclamp(ti(p("material")), 0, 5))]; c.src = ti(p("source")); c.pressure = u("pressure"); c.fric = u("friction") * 0.8;
                c.q = 2 + std::pow(u("decay"), 2) * 300; c.ngain = 0.6 * std::sqrt(c.q / 8);
                c.tilt = b("bright") * 1.5; c.pos = 0.02 + u("position") * 0.48; c.inh = b("inharm") * 0.1;
                break;
            case 3:
                c.n = int(nclamp(jround(p("points")), 3, 16)); c.aStep = u("ampStep") * 0.3; c.dStep = u("durStep") * 0.3;
                c.barrier = 0.1 + u("barrier") * 0.9; c.smooth = u("smooth"); c.lock = p("lock") != 0 ? 1 : 0;
                break;
            case 4:
                c.waveA = ti(p("waveA")); c.ratioB = std::pow(2.0, (p("ratio") + b("fine") * 0.5) / 12); c.ring = u("ring");
                c.shift = b("shift") * 1000; c.fold = u("fold"); c.sub = u("sub");
                break;
            case 5:
                c.n = int(nclamp(jround(p("count")), 2, 8)); c.targets = kSwarm[int(nclamp(ti(p("spread")), 0, 3))];
                c.attract = 2 + std::pow(u("attract"), 2) * 200; c.turb = u("turbulence"); c.damping = 0.5 + u("damping") * 20;
                c.wav = ti(p("wave")); c.width = u("width");
                break;
            case 6:
                c.n = int(nclamp(jround(p("states")), 2, 6)); c.semis = kQSemis[int(nclamp(ti(p("interval")), 0, 5))];
                c.rate = 0.5 * std::pow(80.0, u("rate")); c.bias = b("bias"); c.gK = 1 - std::exp(-16 / (sr * (0.0005 + std::pow(u("qglide"), 2) * 0.2)));
                c.unc = u("uncertainty") * 50; c.wav = ti(p("wave"));
                break;
            case 7:
                c.vA = int(nclamp(ti(p("vowelA")), 0, 4)); c.vB = int(nclamp(ti(p("vowelB")), 0, 4)); c.morph = u("morph"); c.path = ti(p("path"));
                c.speed = 0.05 * std::pow(160.0, u("speed")); c.shift = std::pow(2.0, b("shift")); c.q = 2 + u("q") * 18; c.breath = u("breath");
                break;
            case 8:
                c.n = int(nclamp(jround(p("marbles")), 1, 4)); c.drop = 0.02 + std::pow(u("drop"), 2); c.rest = 0.5 + u("bounce") * 0.45;
                c.tone = u("tone"); c.t60 = 0.02 + std::pow(u("ring"), 2) * 2; c.scatter = u("scatter"); c.loop = p("loop") != 0 ? 1 : 0;
                break;
            case 9:
                c.n = int(nclamp(jround(p("depth")), 1, 8)); c.rough = 0.2 + u("rough") * 0.7; c.fRatio = kFrRatio[int(nclamp(ti(p("ratio")), 0, 4))];
                c.fold = u("fold"); c.twist = u("twist"); c.wav = ti(p("wave"));
                break;
            case 10:
                c.n = int(nclamp(jround(p("voices")), 2, 8)); c.detune = u("detune") * 50; c.drift = u("drift") * 40;
                c.speed = 0.02 * std::pow(100.0, u("speed")); c.kD = 1 - std::exp(-16 / sr * c.speed * 3);
                c.air = u("air"); c.shimmer = u("shimmer"); c.wav = ti(p("wave")); c.width = u("width");
                break;
            default: {
                c.gain = 0.5 + u("gain") * 3.5;
                c.decK = u("decay") >= 0.999 ? 0 : 1 / (0.1 * std::pow(200.0, u("decay")));
                c.fbk = u("feedback") * 1.5; c.harm = ti(p("harmonic")) + 1; c.dry = u("dry");
                NRng r(uint32_t(int64_t(ti(p("seed"))) * 7777 + 13));
                for (int k = 0; k < 12; ++k) c.win[k] = (r.next() * 2 - 1) * 1.5;
                for (int k = 0; k < 16; ++k) c.wrec[k] = (r.next() * 2 - 1) * 1.2;
                for (int k = 0; k < 4; ++k) c.wout[k] = r.next() * 2 - 1;
            }
        }
        c_ = c;
        has_ = true;
    }

    void allOff() {
        for (auto& v : pool_)
            if (v.active && v.held) { v.held = false; v.ampE.stage = 3; v.flt.stage = 3; v.mot.stage = 3; }
    }
    void panic() { for (auto& v : pool_) v.active = false; events_.clear(); }

    /// Overwrites L / R with n frames.
    void render(float* L, float* R, int n) {
        std::fill(L, L + n, 0.f);
        if (R != L) std::fill(R, R + n, 0.f);
        if (!has_) return;
        const Cfg& c = c_;
        const double sr = sr_, dt = 1 / sr, now0 = clock;
        for (int i = 0; i < n; ++i) {
            const double now = now0 + i * dt;
            while (!events_.empty() && events_.front().at <= now) {
                const Ev e = events_.front();
                events_.erase(events_.begin());
                if (e.type == 0) noteOn(e.note, e.vel); else noteOff(e.note);
            }
            const bool ctlNow = (i & 15) == 0;
            if (ctlNow) {
                const double prev = lfoPh_;
                lfoPh_ += c.lfoRate * 16 * dt; lfoPh_ -= std::floor(lfoPh_);
                const double p = lfoPh_;
                double w;
                switch (c.lfoWave) {
                    case 1: w = nsin(p); break;
                    case 2: w = 1 - 2 * p; break;
                    case 3: w = p < 0.5 ? 1 : -1; break;
                    case 4: if (p < prev) lfoSH_ = rng_.next() * 2 - 1; w = lfoSH_; break;
                    default: w = p < 0.5 ? 4 * p - 1 : 3 - 4 * p;
                }
                lfoVal_ = w;
            }
            double mixL = 0, mixR = 0;
            for (auto& vc : pool_) {
                if (!vc.active) continue;
                const double a = envTick(vc.ampE, c.ampC);
                const double fe = envTick(vc.flt, c.fltC);
                const double me = envTick(vc.mot, c.motC);
                if (ctlNow || vc.needCtl) {
                    vc.needCtl = false;
                    const double age = now - vc.born;
                    vc.lfoAmt = lfoVal_ * (c.lfoDelay > 0 ? nclamp(age / c.lfoDelay, 0, 1) : 1);
                    vc.mod = nclamp(vc.lfoAmt * c.lfoTim + me * c.mAmt, -1, 1);
                    if (vc.gMul != 1) { vc.gMul = 1 + (vc.gMul - 1) * std::exp(-16 * dt / std::max(0.003, c.glideTau)); if (std::abs(vc.gMul - 1) < 1e-4) vc.gMul = 1; }
                    const double pe = std::pow(2.0, (c.pEnv * std::exp(-age / std::max(0.005, c.pDecay))) / 1200);
                    vc.pf = vc.gMul * pe * std::pow(2.0, (vc.lfoAmt * c.lfoPitch) / 1200);
                    if (c.fType) {
                        const double cents = c.fEnv * fe + vc.lfoAmt * c.lfoCut + c.fKey * (vc.note - 60) * 100 + c.fVel * vc.vel * 2400;
                        svfSet(vc.f, c.cut * std::pow(2.0, cents / 1200), 0.6 + std::pow(c.res, 1.5) * 18, sr);
                        vc.fR.a1 = vc.f.a1; vc.fR.a2 = vc.f.a2; vc.fR.a3 = vc.f.a3; vc.fR.k = vc.f.k;
                    }
                    ctl(vc, vc.hz * vc.pf);
                }
                const double hz = vc.hz * vc.pf;
                tick(vc, hz, dt);
                double yl = oL_;
                double y0 = yl - vc.dc1 + 0.995 * vc.dc2; vc.dc1 = yl; vc.dc2 = y0;
                yl = c.fType ? svfRun(vc.f, y0, c.fType) : y0;
                double yr = yl;
                if (stereo_) {
                    yr = oR_;
                    y0 = yr - vc.dc3 + 0.995 * vc.dc4; vc.dc3 = yr; vc.dc4 = y0;
                    yr = c.fType ? svfRun(vc.fR, y0, c.fType) : y0;
                }
                double g = a * ((1 - c.velSense) + c.velSense * vc.vel) * (1 - c.lfoAmp * (0.5 - 0.5 * vc.lfoAmt));
                if (vc.kill != 0) { vc.kill = std::max(0.0, vc.kill - dt / kKill); g *= vc.kill; if (vc.kill <= 0) vc.active = false; }
                if (!vc.held && vc.ampE.stage == 3 && vc.ampE.v < 1e-4) vc.active = false;
                mixL += yl * g; mixR += yr * g;
            }
            L[i] = float(std::tanh(mixL * c.level));
            R[i] = float(std::tanh(mixR * c.level));
        }
        clock = now0 + n * dt;
    }

    bool anyActive() const { for (const auto& v : pool_) if (v.active) return true; return !events_.empty(); }

private:
    struct Ev { int type, note; double vel, at; };
    void push(const Ev& e) {
        auto it = std::upper_bound(events_.begin(), events_.end(), e.at, [](double t, const Ev& x) { return t < x.at; });
        events_.insert(it, e);
    }
    double hzOf(int note) const { return 440 * std::pow(2.0, (note + c_.transpose - 69) / 12.0); }
    static void steal(Voice& v) { if (v.kill == 0) { v.kill = 1; v.held = false; } }

    void noteOn(int note, double vel) {
        const Cfg& c = c_;
        ++noteCount_;
        if (c.vmode == 2) {
            Voice* held = nullptr;
            for (auto& v : pool_)
                if (v.active && v.kill == 0 && v.held && (!held || v.age > held->age)) held = &v;
            if (held && held->note != note) {
                const double from = held->hz * held->gMul;
                held->note = note; held->age = ++ageClock_; held->hz = hzOf(note); held->gMul = from / held->hz;
                return;
            }
        }
        const int cap = c.vmode == 0 ? c.maxV : 1;
        int live = 0;
        for (auto& v : pool_) {
            if (!v.active || v.kill != 0) continue;
            if (c.vmode == 0 && v.note == note) steal(v); else ++live;
        }
        while (live >= cap) {
            Voice* old = nullptr;
            for (auto& v : pool_)
                if (v.active && v.kill == 0 && (!old || v.age < old->age)) old = &v;
            if (!old) break;
            steal(*old); --live;
        }
        Voice* vc = nullptr;
        for (auto& v : pool_) if (!v.active) { vc = &v; break; }
        if (!vc) { for (auto& v : pool_) if (!vc || v.age < vc->age) vc = &v; }
        startVoice(*vc, note, vel);
    }

    void startVoice(Voice& vc, int note, double vel) {
        const Cfg& c = c_;
        const double sr = sr_;
        vc.active = true; vc.note = note; vc.vel = nclamp(vel, 0, 1); vc.age = ++ageClock_; vc.born = clock; vc.held = true; vc.kill = 0;
        vc.hz = hzOf(note); vc.gMul = 1; vc.pf = 1; vc.lfoAmt = 0; vc.mod = 0; vc.needCtl = true; vc.t0 = 0;
        vc.ampE = Env(); vc.flt = Env(); vc.mot = Env();
        vc.f.s1 = vc.f.s2 = 0; vc.fR.s1 = vc.fR.s2 = 0; vc.dc1 = vc.dc2 = vc.dc3 = vc.dc4 = 0;
        vc.rng = NRng(uint32_t(noteCount_) * 0x9E3779B1u + uint32_t(note * 101) + 1u);
        NRng& r = vc.rng;
        std::fill(std::begin(vc.ph), std::end(vc.ph), 0.0); std::fill(std::begin(vc.amp), std::end(vc.amp), 0.0);
        std::fill(std::begin(vc.y1), std::end(vc.y1), 0.0); std::fill(std::begin(vc.y2), std::end(vc.y2), 0.0);
        std::fill(std::begin(vc.x), std::end(vc.x), 0.0); std::fill(std::begin(vc.vv), std::end(vc.vv), 0.0);
        std::fill(std::begin(vc.h), std::end(vc.h), 0.0); std::fill(std::begin(vc.hil), std::end(vc.hil), 0.0);
        vc.w = 0; vc.lp = 0; vc.apX = 0; vc.apY = 0; vc.p0 = 0; vc.p1 = 0; vc.p2 = 0; vc.last = 0; vc.hd = 0; vc.seg = 0; vc.segPos = 0;
        vc.timer = 0; vc.cur = 1; vc.tg = 1; vc.age2 = 0; vc.rCur = 0; vc.rTg = 0; vc.pph = 0;
        for (Svf* f : {&vc.f1, &vc.f2, &vc.f3, &vc.fn}) { f->s1 = 0; f->s2 = 0; }
        switch (c.algo) {
            case 1: std::fill(vc.buf.begin(), vc.buf.end(), 0.f); break;
            case 3:
                for (int k = 0; k < 16; ++k) { vc.amp[k] = (r.next() * 2 - 1) * c.barrier * 0.5; vc.x[k] = 1; }
                vc.sumDur = c.n;
                break;
            case 5:
                for (int k = 0; k < 8; ++k) {
                    vc.x[k] = c.targets[k] * (1 + (r.next() * 2 - 1) * 0.15); vc.ph[k] = r.next();
                    const double pan = ((double(k) / std::max(1, c.n - 1)) * 2 - 1) * c.width;
                    vc.gl[k] = std::min(1.0, 1 - pan); vc.gr[k] = std::min(1.0, 1 + pan);
                }
                break;
            case 8:
                for (int m = 0; m < 4; ++m) {
                    vc.t[m] = c.drop * (1 + c.scatter * (r.next() - 0.5) * 0.8);
                    vc.x[m] = m == 0 ? 0 : r.next() * vc.t[m] * c.scatter * sr;
                    vc.vv[m] = 1;
                    vc.ratio[m] = std::pow(2.0, (r.next() * 2 - 1) * c.scatter * 0.5);
                    vc.amp[m] = 1;
                    const double pan = c.n > 1 ? ((double(m) / (c.n - 1)) * 2 - 1) * 0.7 : 0;
                    vc.gl[m] = std::min(1.0, 1 - pan); vc.gr[m] = std::min(1.0, 1 + pan);
                }
                break;
            case 10:
                for (int k = 0; k < 8; ++k) {
                    vc.ph[k] = r.next(); vc.x[k] = 0; vc.vv[k] = 0;
                    vc.t[k] = ((double(k) / std::max(1, c.n - 1)) * 2 - 1) * c.detune;
                    const double pan = ((double(k) / std::max(1, c.n - 1)) * 2 - 1) * c.width * (k % 2 ? -1 : 1);
                    vc.gl[k] = std::min(1.0, 1 - pan); vc.gr[k] = std::min(1.0, 1 + pan);
                }
                break;
            default:;
        }
    }

    void noteOff(int note) {
        for (auto& v : pool_) {
            if (!v.active || v.note != note || !v.held || v.kill != 0) continue;
            v.held = false; v.ampE.stage = 3; v.flt.stage = 3; v.mot.stage = 3;
        }
    }

    void ctl(Voice& vc, double hz) {
        const Cfg& c = c_;
        const double sr = sr_, dtc = 16 / sr;
        NRng& r = vc.rng;
        switch (c.algo) {
            case 0: {
                vc.p0 += c.wRate * dtc; vc.p0 -= std::floor(vc.p0);
                const double off = vc.p0 + vc.mod * 0.5;
                double sum = 0;
                for (int k = 0; k < 16; ++k) {
                    const double pn = k + 1;
                    double a = 0;
                    const double rr = std::pow(pn, 1 + c.stretch) * (1 + c.shimmer * 0.006 * hashT()[size_t(k)]);
                    if (k < c.n && hz * rr < 0.45 * sr) {
                        a = std::pow(pn, c.tiltE);
                        if (pn > 1) a *= (k + 1) % 2 ? 1 - std::max(0.0, -c.oe) : 1 - std::max(0.0, c.oe);
                        a *= 1 - c.weave * (0.5 + 0.5 * std::cos(2 * kPi * (pn * c.wScale / 16 - off)));
                    }
                    vc.ratio[k] = rr; vc.amp[k] = a; sum += a * a;
                }
                vc.g = 0.5 / std::sqrt(sum + 1e-9);
                break;
            }
            case 2: {
                const double kq = 1 / c.q;
                for (int k = 0; k < 8; ++k) {
                    const double rk = c.mat[k];
                    const double f = hz * rk * std::pow(rk, c.inh);
                    if (f >= 0.45 * sr) { vc.amp[k] = 0; continue; }
                    const double g = std::tan(kPi * f / sr);
                    const double a1 = 1 / (1 + g * (g + kq));
                    vc.c1[k] = a1; vc.c2[k] = g * a1; vc.b[k] = g * g * a1;
                    vc.amp[k] = kq * std::pow(rk, c.tilt - 0.5) * (std::abs(std::sin(kPi * (k + 1) * c.pos)) + 0.05);
                }
                vc.pr = nclamp(c.pressure + vc.mod * 0.5, 0, 1);
                break;
            }
            case 5: {
                const double T = c.turb * (1 + vc.mod) * 3;
                for (int k = 0; k < c.n; ++k) {
                    const double a = c.attract * (c.targets[k] - vc.x[k]) - c.damping * vc.vv[k] + T * (r.next() * 2 - 1) * 40;
                    vc.vv[k] += a * dtc;
                    vc.x[k] = nclamp(vc.x[k] + vc.vv[k] * dtc, 0.05, 16);
                }
                break;
            }
            case 6: {
                vc.cur += (vc.tg - vc.cur) * c.gK;
                vc.timer -= 16;
                if (vc.timer <= 0) {
                    double sum = 0;
                    for (int i = 0; i < c.n; ++i) { vc.amp[i] = std::exp(c.bias * 2 * ((double(i) / (c.n - 1)) * 2 - 1)); sum += vc.amp[i]; }
                    double pick = r.next() * sum;
                    int s = 0;
                    for (; s < c.n - 1; ++s) { pick -= vc.amp[s]; if (pick < 0) break; }
                    const double jit = (r.next() * 2 - 1) * c.unc;
                    vc.tg = std::pow(2.0, (c.semis[s] + jit) / 12);
                    vc.timer += sr / (c.rate * std::max(0.1, 1 + vc.mod * 0.8));
                    if (vc.p0 == 0) { vc.cur = vc.tg; vc.p0 = 1; }
                }
                break;
            }
            case 7: {
                const double prev = vc.pph;
                vc.pph += c.speed * dtc; vc.pph -= std::floor(vc.pph);
                const double *F0, *F1;
                double t;
                if (c.path == 2) {
                    double q = vc.pph * 5 + c.morph * 5 + vc.mod; q -= std::floor(q / 5) * 5;
                    const int i0 = int(std::floor(q)); F0 = kVow[i0 % 5]; F1 = kVow[(i0 + 1) % 5]; t = q - i0;
                } else if (c.path == 3) {
                    if (vc.pph < prev || vc.p0 == 0) { vc.rTg = r.next() * 4; if (vc.p0 == 0) vc.rCur = vc.rTg; vc.p0 = 1; }
                    vc.rCur += (vc.rTg - vc.rCur) * 0.05;
                    const double q = nclamp(vc.rCur + vc.mod, 0, 3.999); const int i0 = int(std::floor(q));
                    F0 = kVow[i0]; F1 = kVow[i0 + 1]; t = q - i0;
                } else {
                    const double m = c.path == 1 ? c.morph + 0.5 * nsin(vc.pph) : c.morph;
                    F0 = kVow[c.vA]; F1 = kVow[c.vB]; t = nclamp(m + vc.mod * 0.5, 0, 1);
                }
                svfSet(vc.f1, (F0[0] + (F1[0] - F0[0]) * t) * c.shift, c.q, sr);
                svfSet(vc.f2, (F0[1] + (F1[1] - F0[1]) * t) * c.shift, c.q, sr);
                svfSet(vc.f3, (F0[2] + (F1[2] - F0[2]) * t) * c.shift, c.q, sr);
                break;
            }
            case 8: {
                const double R0 = std::exp(-6.9078 / (c.t60 * sr)), R1 = std::exp(-6.9078 / (c.t60 * 0.5 * sr));
                for (int m = 0; m < c.n; ++m) {
                    const double f0 = std::min(0.45 * sr, hz * vc.ratio[m]), f1 = std::min(0.45 * sr, hz * vc.ratio[m] * 2.76);
                    const double w0 = 2 * kPi * f0 / sr, w1 = 2 * kPi * f1 / sr;
                    vc.c1[m * 2] = 2 * R0 * std::cos(w0); vc.c2[m * 2] = -R0 * R0; vc.b[m * 2] = std::sin(w0) * 0.5;
                    vc.c1[m * 2 + 1] = 2 * R1 * std::cos(w1); vc.c2[m * 2 + 1] = -R1 * R1; vc.b[m * 2 + 1] = std::sin(w1) * 0.5 * c.tone;
                }
                break;
            }
            case 10: {
                vc.timer -= dtc * c.speed;
                if (vc.timer <= 0) { vc.timer += 1; for (int k = 0; k < c.n; ++k) vc.vv[k] = (r.next() * 2 - 1) * c.drift * (1 + vc.mod); }
                for (int k = 0; k < c.n; ++k) { vc.x[k] += (vc.vv[k] - vc.x[k]) * c.kD; vc.ratio[k] = std::pow(2.0, (vc.t[k] + vc.x[k]) / 1200); }
                svfSet(vc.fn, hz * 4, 2, sr);
                break;
            }
            case 11:
                vc.age2 += dtc;
                vc.wS = std::exp(-vc.age2 * c.decK);
                vc.gE = c.gain * (1 + vc.mod * 0.5);
                break;
            default:;
        }
    }

    void tick(Voice& vc, double hz, double dt) {
        const Cfg& c = c_;
        const double sr = sr_;
        NRng& r = vc.rng;
        double L = 0, R = 0, s = 0;
        bool mono = true;
        switch (c.algo) {
            case 0: {
                for (int k = 0; k < c.n; ++k) {
                    double p = vc.ph[k] + hz * vc.ratio[k] * dt; if (p >= 1) p -= std::floor(p);
                    vc.ph[k] = p; s += vc.amp[k] * nsin(p);
                }
                s *= vc.g;
                break;
            }
            case 1: {
                const double inc = hz * dt;
                vc.p0 += inc; if (vc.p0 >= 1) vc.p0 -= 1;
                double e;
                if (c.exc == 0) e = 2 * vc.p0 - 1 - blep(vc.p0, inc);
                else if (c.exc == 1) e = wave(3, vc.p0, inc);
                else if (c.exc == 2) e = r.next() * 2 - 1;
                else e = nsin(vc.p0);
                e *= c.excLvl;
                if (vc.hd < c.burst) { e += (r.next() * 2 - 1) * 0.8 * (1 - vc.hd / c.burst); vc.hd++; }
                const int len = int(vc.buf.size());
                const double D = nclamp(sr / (hz * c.ratio), 2, len - 2);
                double rp = vc.w - D; if (rp < 0) rp += len;
                int i0 = int(std::floor(rp)); const double fr = rp - i0; if (i0 >= len) i0 -= len;
                const int i1 = i0 + 1 >= len ? 0 : i0 + 1;
                const double b0 = vc.buf[size_t(i0)], b1 = vc.buf[size_t(i1)];
                double y = b0 + (b1 - b0) * fr;
                const double d = nclamp(c.damp - vc.mod * 0.5, 0, 0.95);
                y = (1 - d) * y + d * vc.lp; vc.lp = y;
                const double o = -c.disp * y + vc.apX + c.disp * vc.apY; vc.apX = y; vc.apY = o; y = o;
                y = std::tanh(y * c.drive) / c.drive;
                vc.buf[size_t(vc.w)] = float(e + c.fb * y);
                vc.w = vc.w + 1 >= len ? 0 : vc.w + 1;
                s = y * 1.5;
                break;
            }
            case 2: {
                const double inc = hz * dt;
                vc.p0 += inc; if (vc.p0 >= 1) vc.p0 -= 1;
                const double saw = 2 * vc.p0 - 1 - blep(vc.p0, inc);
                double ex;
                if (c.src == 0) ex = saw * vc.pr * (1 + (r.next() * 2 - 1) * c.fric);
                else if (c.src == 1) ex = saw * vc.pr * 0.35 + (r.next() * 2 - 1) * vc.pr * c.ngain;
                else ex = wave(4, vc.p0, inc) * vc.pr * 0.7;
                double sum = 0;
                for (int k = 0; k < 8; ++k) {
                    if (vc.amp[k] == 0) continue;
                    const double s1 = vc.y1[k], s2 = vc.y2[k];
                    const double v3 = ex - s2, v1 = vc.c1[k] * s1 + vc.c2[k] * v3, v2 = s2 + vc.c2[k] * s1 + vc.b[k] * v3;
                    vc.y1[k] = 2 * v1 - s1; vc.y2[k] = 2 * v2 - s2;
                    sum += v1 * vc.amp[k];
                }
                s = sum * 1.2;
                break;
            }
            case 3: {
                const double period = sr / hz;
                const double segLen = std::max(1.0, (c.lock ? vc.x[vc.seg] / vc.sumDur : vc.x[vc.seg] / c.n) * period);
                vc.segPos += 1 / segLen;
                while (vc.segPos >= 1) {
                    vc.segPos -= 1; vc.seg++;
                    if (vc.seg >= c.n) { vc.seg = 0; mutate(vc); }
                }
                const double a = vc.amp[vc.seg], bb = vc.amp[(vc.seg + 1) % c.n], x = vc.segPos;
                const double lin = a + (bb - a) * x, cs = a + (bb - a) * (0.5 - 0.5 * nsin(x * 0.5 + 0.25));
                s = lin + (cs - lin) * c.smooth;
                break;
            }
            case 4: {
                const double inc = hz * dt;
                vc.p0 += inc; if (vc.p0 >= 1) vc.p0 -= 1;
                const double A = wave(c.waveA, vc.p0, inc);
                vc.p1 += hz * c.ratioB * dt; if (vc.p1 >= 1) vc.p1 -= std::floor(vc.p1);
                double m = A * (1 - c.ring) + A * nsin(vc.p1) * c.ring;
                if (c.fold > 0) m = nsin(m * (1 + c.fold * 5) * 0.25);
                double* hs = vc.hil;
                double xa = m;
                for (int k = 0; k < 4; ++k) { const int o = k * 4; const double y = hilA()[size_t(k)] * (xa + hs[o + 3]) - hs[o + 1]; hs[o + 1] = hs[o]; hs[o] = xa; hs[o + 3] = hs[o + 2]; hs[o + 2] = y; xa = y; }
                double xb = m;
                for (int k = 0; k < 4; ++k) { const int o = 16 + k * 4; const double y = hilB()[size_t(k)] * (xb + hs[o + 3]) - hs[o + 1]; hs[o + 1] = hs[o]; hs[o] = xb; hs[o + 3] = hs[o + 2]; hs[o + 2] = y; xb = y; }
                const double re = vc.lp; vc.lp = xa;
                vc.p2 += (c.shift + vc.mod * 600) * dt; vc.p2 -= std::floor(vc.p2);
                m = re * nsin(vc.p2 + 0.25) - xb * nsin(vc.p2);
                vc.hd += hz * 0.5 * dt; if (vc.hd >= 1) vc.hd -= 1;
                s = (m + nsin(vc.hd) * c.sub * 0.6) * 0.7;
                break;
            }
            case 5: {
                mono = false;
                for (int k = 0; k < c.n; ++k) {
                    const double inc = hz * vc.x[k] * dt;
                    double p = vc.ph[k] + inc; if (p >= 1) p -= std::floor(p); vc.ph[k] = p;
                    const double w = wave(c.wav, p, inc);
                    L += w * vc.gl[k]; R += w * vc.gr[k];
                }
                const double g = 0.6 / std::sqrt(double(c.n)); L *= g; R *= g;
                break;
            }
            case 6: {
                const double inc = hz * vc.cur * dt;
                vc.hd += inc; if (vc.hd >= 1) vc.hd -= std::floor(vc.hd);
                s = wave(c.wav, vc.hd, inc) * 0.6;
                break;
            }
            case 7: {
                const double inc = hz * dt;
                vc.p1 += inc; if (vc.p1 >= 1) vc.p1 -= 1;
                const double src = (2 * vc.p1 - 1 - blep(vc.p1, inc)) * (1 - c.breath) + (r.next() * 2 - 1) * c.breath * 0.7;
                const double a = svfRun(vc.f1, src, 2) * vc.f1.k;
                const double b2 = svfRun(vc.f2, src, 2) * vc.f2.k * 0.7;
                const double c3 = svfRun(vc.f3, src, 2) * vc.f3.k * 0.35;
                s = (a + b2 + c3) * 1.5;
                break;
            }
            case 8: {
                mono = false;
                for (int m = 0; m < c.n; ++m) {
                    double ex = 0;
                    if (vc.amp[m] != 0) {
                        vc.x[m] -= 1;
                        if (vc.x[m] <= 0) {
                            ex = std::sqrt(vc.vv[m]);
                            vc.t[m] *= c.rest; vc.vv[m] *= c.rest * c.rest; vc.x[m] += vc.t[m] * sr;
                            if (vc.t[m] < 0.004) {
                                if (c.loop && vc.held) { vc.t[m] = c.drop; vc.vv[m] = 1; } else vc.amp[m] = 0;
                            }
                        }
                    }
                    double out = 0;
                    for (int j = 0; j < 2; ++j) {
                        const int q = m * 2 + j;
                        const double y = vc.c1[q] * vc.y1[q] + vc.c2[q] * vc.y2[q] + ex * vc.b[q];
                        vc.y2[q] = vc.y1[q]; vc.y1[q] = y; out += y;
                    }
                    L += out * vc.gl[m]; R += out * vc.gr[m];
                }
                break;
            }
            case 9: {
                double sum = 0, norm = 0, a = 1, rk = 1;
                const double tw = c.twist + vc.mod * 0.5;
                for (int k = 0; k < c.n; ++k) {
                    if (hz * rk >= 0.45 * sr) break;
                    double p = vc.ph[k] + hz * rk * dt; if (p >= 1) p -= std::floor(p); vc.ph[k] = p;
                    const double x = p + k * tw;
                    const double w = c.wav == 0 ? nsin(x) : 4 * std::abs(x - std::floor(x) - 0.5) - 1;
                    sum += a * w; norm += a; a *= c.rough; rk *= c.fRatio;
                }
                double y = norm > 0 ? sum / norm : 0;
                if (c.fold > 0) y = nsin(y * (1 + c.fold * 6) * 0.25);
                s = y * 0.8;
                break;
            }
            case 10: {
                mono = false;
                for (int k = 0; k < c.n; ++k) {
                    const double inc = hz * vc.ratio[k] * dt;
                    double p = vc.ph[k] + inc; if (p >= 1) p -= std::floor(p); vc.ph[k] = p;
                    const double w = wave(c.wav == 0 ? 2 : c.wav == 1 ? 1 : c.wav == 2 ? 0 : 4, p, inc);
                    L += w * vc.gl[k]; R += w * vc.gr[k];
                }
                vc.hd += hz * 2 * dt; if (vc.hd >= 1) vc.hd -= std::floor(vc.hd);
                const double sh = nsin(vc.hd) * c.shimmer * 0.5;
                const double air = svfRun(vc.fn, r.next() * 2 - 1, 2) * c.air * 1.5;
                const double g = 0.6 / std::sqrt(double(c.n));
                L = L * g + sh + air; R = R * g + sh + air;
                break;
            }
            default: {
                vc.p0 += hz * dt; if (vc.p0 >= 1) vc.p0 -= 1;
                const double u1 = nsin(vc.p0), u2 = nsin(vc.p0 * c.harm);
                double* h = vc.h;
                const double* W = c.win;
                const double* Wr = c.wrec;
                const double fbk = c.fbk * vc.wS;
                const double n0 = std::tanh(vc.gE * (W[0] * u1 + W[1] * u2 + W[2] * 0.2 + fbk * (Wr[0] * h[0] + Wr[1] * h[1] + Wr[2] * h[2] + Wr[3] * h[3])));
                const double n1 = std::tanh(vc.gE * (W[3] * u1 + W[4] * u2 + W[5] * 0.2 + fbk * (Wr[4] * h[0] + Wr[5] * h[1] + Wr[6] * h[2] + Wr[7] * h[3])));
                const double n2 = std::tanh(vc.gE * (W[6] * u1 + W[7] * u2 + W[8] * 0.2 + fbk * (Wr[8] * h[0] + Wr[9] * h[1] + Wr[10] * h[2] + Wr[11] * h[3])));
                const double n3 = std::tanh(vc.gE * (W[9] * u1 + W[10] * u2 + W[11] * 0.2 + fbk * (Wr[12] * h[0] + Wr[13] * h[1] + Wr[14] * h[2] + Wr[15] * h[3])));
                h[0] = n0; h[1] = n1; h[2] = n2; h[3] = n3;
                const double y = c.wout[0] * n0 + c.wout[1] * n1 + c.wout[2] * n2 + c.wout[3] * n3;
                s = (y * (1 - c.dry) + u1 * c.dry) * 0.7;
            }
        }
        if (mono) { L = s; R = s; }
        oL_ = L; oR_ = R; stereo_ = !mono;
    }

    void mutate(Voice& vc) {
        const Cfg& c = c_;
        NRng& r = vc.rng;
        const double ast = std::max(0.0, c.aStep * (1 + vc.mod));
        double sum = 0;
        for (int i = 0; i < c.n; ++i) {
            double a = vc.amp[i] + (r.next() * 2 - 1) * ast;
            if (a > c.barrier) a = 2 * c.barrier - a;
            if (a < -c.barrier) a = -2 * c.barrier - a;
            vc.amp[i] = nclamp(a, -c.barrier, c.barrier);
            vc.x[i] = nclamp(vc.x[i] + (r.next() * 2 - 1) * c.dStep, 0.25, 4);
            sum += vc.x[i];
        }
        vc.sumDur = sum;
    }

    double sr_;
    Cfg c_;
    bool has_ = false;
    std::vector<Voice> pool_;
    std::vector<Ev> events_;
    double lfoPh_ = 0, lfoSH_ = 0, lfoVal_ = 0, oL_ = 0, oR_ = 0;
    bool stereo_ = false;
    NRng rng_{0x1234567};
    uint64_t noteCount_ = 0, ageClock_ = 0;
};

}  // namespace maxdesk::synth::nova
