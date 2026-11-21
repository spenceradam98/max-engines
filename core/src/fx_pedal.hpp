// MaxDesk core — MAX Tracker's pedal and lab inserts: MF-105M MuRF, EVH WAH, MICROCOSM, STAGE-IR, STUTTER-GRID and
// SNAP-COMP.
//
// Line-for-line ports of the tracker's lib/fxPedalCore.js, lib/microcosmCore.js, lib/fxLabCore.js and the IR
// recipes of lib/fxLab.js: the same maths in doubles, the same float buffers, the same seeded generators.
// tools/fxparity renders both and compares them sample for sample, so keep the two in step.
//
// Each core takes set(v, on, throwing, bpm) with the block's values in the tracker's own units (selectors as
// indexes, in the order of the block's ParamSpec list) and process(L, R, n) in place.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "maxdesk/fft.hpp"

namespace maxdesk::fx::pedal {

constexpr double kPi = 3.141592653589793;
inline double clampP(double v, double a, double b) { return v < a ? a : v > b ? b : v; }
inline int ti(double v) { return std::isfinite(v) ? int(std::trunc(v)) : 0; }  // JS v | 0
inline double jround(double v) { return std::floor(v + 0.5); }                   // JS Math.round
inline double jmod(double a, double b) { return std::fmod(a, b); }              // JS a % b

struct LabRng {
    uint32_t s;
    explicit LabRng(uint32_t seed = 1) : s(seed) {}
    double next() { s = s * 1664525u + 1013904223u; return s / 4294967296.0; }
};

// RBJ biquad, transposed direct form II: 0 low-pass · 1 high-pass · 2 band-pass (0 dB peak).
struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    void set(int type, double f, double q, double sr) {
        const double w = 2 * kPi * clampP(f, 10, sr * 0.49) / sr, cs = std::cos(w), al = std::sin(w) / (2 * std::max(0.05, q));
        double c0, c1, c2;
        if (type == 0) { c0 = (1 - cs) / 2; c1 = 1 - cs; c2 = c0; }
        else if (type == 1) { c0 = (1 + cs) / 2; c1 = -(1 + cs); c2 = c0; }
        else { c0 = al; c1 = 0; c2 = -al; }
        const double a0 = 1 + al;
        b0 = c0 / a0; b1 = c1 / a0; b2 = c2 / a0; a1 = (-2 * cs) / a0; a2 = (1 - al) / a0;
    }
    void copyCoefs(const Biquad& o) { b0 = o.b0; b1 = o.b1; b2 = o.b2; a1 = o.a1; a2 = o.a2; }
    double run(double x) {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
    void clear() { z1 = z2 = 0; }
};

struct PedalMix {
    double k = 0, wet = 0, dry = 1, tw = 0, td = 1;
    void prepare(double sr) { k = 1 - std::exp(-1 / (0.01 * sr)); }
    void target(bool on, double mix, double dryLaw) { tw = on ? mix : 0; td = on ? dryLaw : 1; }
    void tick() { wet += (tw - wet) * k; dry += (td - dry) * k; }
    bool idle() const { return tw == 0 && wet < 1e-5 && std::abs(dry - 1) < 1e-5; }
};

// ================================================================================================================
// MF-105M MuRF — values: pattern, rate, envelope, reso, mod, drive, mix, level, b1..b8
// ================================================================================================================
constexpr double kPedalDiv[6] = {1, 0.5, 1.0 / 3, 0.25, 1.0 / 6, 0.125};
constexpr double kMurfF[8] = {200, 300, 450, 675, 1000, 1500, 2200, 3400};
constexpr int kMurfLen[24] = {8, 8, 14, 8, 2, 4, 4, 4, 4, 6, 6, 3, 16, 8, 2, 8, 2, 5, 16, 12, 6, 16, 8, 8};

inline double murfAt(int p, int s, int b) {
    static const int arp1[6] = {0, 2, 4, 6, 4, 2}, arp2[6] = {0, 4, 7, 4, 7, 0};
    static const int shim[8] = {0x55, 0xaa, 0x33, 0xcc, 0x0f, 0xf0, 0x99, 0x66};
    static const int vow[5] = {0x09, 0x12, 0x24, 0x48, 0x81};
    static const int ra[16] = {0x81, 0x24, 0x42, 0x18, 0x09, 0xa0, 0x06, 0x50, 0x11, 0x88, 0x22, 0x44, 0x03, 0xc0, 0x14, 0x28};
    static const int rb[12] = {0x13, 0x8c, 0x61, 0x16, 0xc8, 0x31, 0x86, 0x4a, 0x25, 0x92, 0x49, 0xa4};
    auto bit = [](int m, int k) { return (m >> k) & 1; };
    switch (p) {
        case 0: return b == s ? 1 : 0;
        case 1: return b == 7 - s ? 1 : 0;
        case 2: return b == (s < 8 ? s : 14 - s) ? 1 : 0;
        case 3: return b <= s ? 1 : 0.15;
        case 4: return b % 2 == s ? 1 : 0;
        case 5: return s % 2 == 0 ? (b < 4 ? 1 : 0) : (b >= 4 ? 1 : 0);
        case 6: return b / 2 == s ? 1 : 0;
        case 7: return b == s || b == 7 - s ? 1 : 0;
        case 8: return b == 3 - s || b == 4 + s ? 1 : 0;
        case 9: return b == arp1[s] ? 1 : 0;
        case 10: return b == arp2[s] ? 1 : 0;
        case 11: return s == 2 ? (b < 3 ? 1 : 0) : (b >= 4 ? 1 : 0.2);
        case 12: return s == 0 || s == 3 || s == 6 || s == 10 || s == 12 ? (b % 3 == 0 ? 1 : 0.4) : 0;
        case 13: return s == 0 || s == 3 || s == 6 ? 1 - std::abs(b - 3.5) / 5 : 0.05;
        case 14: return s == 0 ? 1 : 0;
        case 15: return bit(shim[s], b) ? 1 : 0.1;
        case 16: return s == 0 ? (b < 2 ? 1 : 0) : (b > 5 ? 1 : 0);
        case 17: return bit(vow[s], b) ? 1 : 0;
        case 18: return bit(ra[s], b) ? 1 : 0;
        case 19: return bit(rb[s], b) ? 1 : 0;
        case 20: return std::abs(b - s - 1) <= 1 ? 1 - std::abs(b - s - 1) * 0.4 : 0;
        case 21: return b == s / 2 ? 1 : 0;
        case 22: return b == s || b == (s + 4) % 8 ? 1 : 0;
        default: return std::max(0.0, std::sin(((s + 0.5) / 8) * kPi) - b * 0.06);
    }
}

class Murf {
public:
    void prepare(double sr) { sr_ = sr; mix_.prepare(sr); t_ = 0; lfo_ = 0; clear(); setDefaults(); }
    void clear() { for (auto& b : bp_) b.clear(); g_.fill(0); tg_.fill(0); step_ = -1; decayAt_ = -1; }
    bool on() const { return on_ || !mix_.idle(); }
    void set(const float* v, bool on, bool throwing, double bpm) {
        const double sr = sr_;
        on_ = on || throwing;
        pat_ = int(clampP(ti(v[0]), 0, 23)); len_ = kMurfLen[pat_];
        stepLen_ = (60 / std::max(20.0, bpm > 0 ? bpm : 120)) * kPedalDiv[int(clampP(ti(v[1]), 0, 5))] * sr;
        env_ = clampP(v[2], 0, 100) / 100;
        q_ = 2 + (clampP(v[3], 0, 100) / 100) * 28;
        modC_ = (clampP(v[4], 0, 100) / 100) * 900;
        dk_ = 1 + (clampP(v[5], 0, 100) / 100) * 8; dn_ = std::tanh(dk_);
        lvl_ = std::pow(10.0, double(v[7]) / 20) * (1.2 + q_ * 0.12);
        for (int b = 0; b < 8; ++b) lv_[size_t(b)] = clampP(v[8 + b], 0, 100) / 100;
        const double mix = throwing ? 1 : clampP(v[6], 0, 100) / 100;
        mix_.target(on_, mix, 1 - mix);
        cnt_ = 0; step_ = -1;
    }
    void process(float* L, float* R, int n) {
        const double sr = sr_;
        for (int i = 0; i < n; ++i) {
            const double xl = L[i], xr = R[i];
            const double t = t_ + i;
            mix_.tick();
            if (!on_ && mix_.idle()) continue;
            const double k = std::floor(t / stepLen_);
            if (k != step_) { step_ = k; hit(t); }
            if (decayAt_ >= 0 && t >= decayAt_) decay();
            if (--cnt_ <= 0) {
                cnt_ = 16;
                lfo_ += 0.15 * 16 / sr; lfo_ -= std::floor(lfo_);
                const double m = std::pow(2.0, std::sin(2 * kPi * lfo_) * modC_ / 1200);
                for (int b = 0; b < 8; ++b) { bp_[size_t(b)].set(2, kMurfF[b] * m, q_, sr); bp_[size_t(b + 8)].copyCoefs(bp_[size_t(b)]); }
            }
            const double dl = std::tanh(clampP(xl, -1, 1) * dk_) / dn_, dr = std::tanh(clampP(xr, -1, 1) * dk_) / dn_;
            double wl = 0, wr = 0;
            for (int b = 0; b < 8; ++b) {
                g_[size_t(b)] += (tg_[size_t(b)] - g_[size_t(b)]) * gk_[size_t(b)];
                wl += bp_[size_t(b)].run(dl) * g_[size_t(b)];
                wr += bp_[size_t(b + 8)].run(dr) * g_[size_t(b)];
            }
            const double w = mix_.wet * lvl_;
            L[i] = float(xl * mix_.dry + wl * w); R[i] = float(xr * mix_.dry + wr * w);
        }
        t_ += n;
        if (!on_ && mix_.idle()) clear();
    }
    double time() const { return t_; }

private:
    void setDefaults() {
        const float d[16] = {0, 3, 30, 60, 0, 20, 100, 0, 80, 80, 80, 80, 80, 80, 80, 80};
        set(d, false, false, 120);
    }
    void hit(double t) {
        const double sr = sr_, dur = stepLen_ / sr;
        const int s = int(jmod(step_, len_));
        const double atk = 0.002 + env_ * dur * 0.5;
        for (int b = 0; b < 8; ++b) { tg_[size_t(b)] = clampP(murfAt(pat_, s, b), 0, 1) * lv_[size_t(b)]; gk_[size_t(b)] = 1 - std::exp(-3 / (atk * sr)); }
        decayAt_ = t + jround(atk * sr);
    }
    void decay() {
        const double sr = sr_, dur = stepLen_ / sr, dec = (0.15 + env_ * 0.85) * dur;
        for (int b = 0; b < 8; ++b) { tg_[size_t(b)] *= env_ * 0.5; gk_[size_t(b)] = 1 - std::exp(-3 / (dec * sr)); }
        decayAt_ = -1;
    }
    double sr_ = 48000, t_ = 0, step_ = -1, decayAt_ = -1, lfo_ = 0, stepLen_ = 6000;
    double env_ = 0.3, q_ = 2, modC_ = 0, dk_ = 1, dn_ = 1, lvl_ = 1;
    int pat_ = 0, len_ = 8, cnt_ = 0;
    bool on_ = false;
    std::array<Biquad, 16> bp_;
    std::array<double, 8> g_{}, tg_{}, gk_{}, lv_{};
    PedalMix mix_;
};

// ================================================================================================================
// EVH WAH — values: pedal, voicing, mode, rate, depth, q, boost, mix
// ================================================================================================================
class Wah {
public:
    void prepare(double sr) {
        sr_ = sr; mix_.prepare(sr);
        for (auto& h : hp_) h.set(1, 70, std::sqrt(0.5), sr);
        rel_ = std::pow(0.85, 1 / (0.02 * sr));
        lfo_ = 0; cnt_ = 0;
        clear();
        const float d[8] = {50, 0, 0, 1.5f, 70, 50, 4, 100};
        set(d, false, false, 120);
    }
    void clear() { for (auto& b : hp_) b.clear(); for (auto& b : bp_) b.clear(); for (auto& b : lp_) b.clear(); env_ = 0; f_ = 0; }
    bool on() const { return on_ || !mix_.idle(); }
    void set(const float* v, bool on, bool throwing, double) {
        static const double V[3][3] = {{290, 1700, 7.5}, {420, 2200, 5}, {220, 3000, 6}};
        const double sr = sr_;
        on_ = on || throwing; throwing_ = throwing;
        const int vi = int(clampP(ti(v[1]), 0, 2));
        lo_ = V[vi][0]; hi_ = V[vi][1];
        mode_ = int(clampP(ti(v[2]), 0, 2));
        q_ = V[vi][2] * std::pow(2.0, (double(v[5]) - 50) / 50);
        pedal_ = clampP(v[0], 0, 100) / 100;
        depth_ = clampP(v[4], 0, 100) / 100;
        rate_ = clampP(v[3], 0.01, 40);
        boost_ = std::pow(10.0, double(v[6]) / 20) * 1.6;
        fk_ = 1 - std::exp(-1 / ((mode_ == 2 && !throwing_ ? 0.02 : 0.012) * sr));
        span_ = 1200 * std::log2(hi_ / lo_);
        const double mix = throwing_ ? 1 : clampP(v[7], 0, 100) / 100;
        mix_.target(on_, mix, 1 - mix);
    }
    void process(float* L, float* R, int n) {
        const double sr = sr_;
        for (int i = 0; i < n; ++i) {
            const double xl = L[i], xr = R[i];
            mix_.tick();
            if (!on_ && mix_.idle()) continue;
            const double a = std::max(std::abs(xl), std::abs(xr));
            env_ = a > env_ ? a : env_ * rel_;
            lfo_ += rate_ / sr; lfo_ -= std::floor(lfo_);
            const double tf = target();
            if (f_ <= 0) f_ = tf;
            f_ += (tf - f_) * fk_;
            if (--cnt_ <= 0) {
                cnt_ = 16;
                for (int ch = 0; ch < 2; ++ch) { bp_[size_t(ch)].set(2, f_, q_, sr); lp_[size_t(ch)].set(0, f_, q_ * 0.6, sr); }
            }
            const double hl = hp_[0].run(xl), hr = hp_[1].run(xr);
            const double wl = (bp_[0].run(hl) + lp_[0].run(hl) * 0.25) * boost_;
            const double wr = (bp_[1].run(hr) + lp_[1].run(hr) * 0.25) * boost_;
            L[i] = float(xl * mix_.dry + wl * mix_.wet); R[i] = float(xr * mix_.dry + wr * mix_.wet);
        }
        if (!on_ && mix_.idle()) clear();
    }

private:
    double freq(double pos) const { return lo_ * std::pow(hi_ / lo_, clampP(pos, 0, 1)); }
    double target() const {
        if (throwing_) return freq(0.92);
        if (mode_ == 1) {
            const double p = lfo_, tri = p < 0.5 ? 4 * p - 1 : 3 - 4 * p;
            return std::sqrt(freq(0) * freq(1)) * std::pow(2.0, tri * (span_ / 2) * depth_ / 1200);
        }
        if (mode_ == 2) return freq(pedal_ * (1 - depth_) + std::min(1.0, env_ * 2.5) * depth_);
        return freq(pedal_);
    }
    double sr_ = 48000, lo_ = 290, hi_ = 1700, q_ = 7.5, pedal_ = 0.5, depth_ = 0.7, rate_ = 1.5, boost_ = 1, fk_ = 0, span_ = 0;
    double f_ = 0, lfo_ = 0, env_ = 0, rel_ = 1;
    int mode_ = 0, cnt_ = 0;
    bool on_ = false, throwing_ = false;
    std::array<Biquad, 2> hp_, bp_, lp_;
    PedalMix mix_;
};

// ================================================================================================================
// MICROCOSM — the grain engine (lib/microcosmCore.js), filter, SPACE reverb, level and dry / wet
// values: algo, variation, activity, repeats, shape, time, filter, space, mix, level, hold, reverse
// ================================================================================================================
class MicrocosmCore {
public:
    struct P { int algo = 0, variation = 0; double activity = 0.5, repeats = 0.3, shape = 0.5, stepSec = 0.25; bool hold = false, reverse = false; };
    void prepare(double sr) {
        sr_ = sr; len_ = int(std::floor(sr * 6));
        buf_[0].assign(size_t(len_), 0.f); buf_[1].assign(size_t(len_), 0.f);
        w_ = 0; filled_ = 0; grains_.clear(); clock_ = 0; stepIdx_ = 0; env_ = 0; armed_ = true; seed_ = 12345; fbL_ = fbR_ = 0;
    }
    P p;
    void process(const float* inL, const float* inR, float* outL, float* outR, int n) {
        const double st = std::max(0.03, p.stepSec) * sr_;
        const double fb = std::min(0.92, std::max(0.0, p.repeats) * 0.92);
        const int v = std::max(0, std::min(3, p.variation));
        for (int s = 0; s < n; ++s) {
            const double xl = inL[s], xr = inR ? inR[s] : xl;
            const double a = std::abs(xl) + std::abs(xr);
            env_ = a > env_ ? a : env_ * 0.9995;
            if (p.algo == 5) {
                if (armed_ && env_ > 0.12) { armed_ = false; strum(st, set(5, v), 0.55); }
                if (!armed_ && env_ < 0.04) armed_ = true;
            }
            if (!p.hold) {
                const int wi = int(jmod(w_, len_));
                buf_[0][size_t(wi)] = float(xl + fbL_ * fb);
                buf_[1][size_t(wi)] = float(xr + fbR_ * fb);
                if (filled_ < len_) filled_++;
                w_++;
                if (w_ >= 1e9) w_ -= len_ * std::floor(1e9 / len_);
            }
            if (++clock_ >= st) { clock_ = 0; step(); }
            double yl = 0, yr = 0;
            for (int g = int(grains_.size()) - 1; g >= 0; --g) {
                Grain& gr = grains_[size_t(g)];
                if (gr.age < 0) { gr.age++; continue; }
                const double ph = gr.age / gr.len;
                if (ph >= 1) { grains_.erase(grains_.begin() + g); continue; }
                const double e = ph < gr.atk ? ph / gr.atk : std::pow(1 - (ph - gr.atk) / (1 - gr.atk), 1.5);
                const double r = gr.rate + (gr.rate2 - gr.rate) * ph;
                const double sl = read(0, gr.pos), sr2 = read(1, gr.pos);
                const double gl = gr.amp * e * (gr.pan > 0 ? 1 - gr.pan : 1);
                const double grr = gr.amp * e * (gr.pan < 0 ? 1 + gr.pan : 1);
                yl += sl * gl; yr += sr2 * grr;
                gr.pos += r; gr.age++;
            }
            const double sc = 1 / std::sqrt(1 + grains_.size() * 0.25);
            yl *= sc; yr *= sc;
            if (!(yl == yl) || std::abs(yl) > 8) yl = 0;
            if (!(yr == yr) || std::abs(yr) > 8) yr = 0;
            fbL_ = yl; fbR_ = yr;
            outL[s] = float(yl); outR[s] = float(yr);
        }
    }

private:
    struct Grain { double pos, rate, rate2, len, age, amp, pan, atk; };
    struct Spawn { double back, length, rate; double rate2 = NAN; double amp = 0.7, pan = 0, atk = 0.1, delay = 0; };
    static const std::vector<double>& set(int algo, int v) {
        static const std::vector<std::vector<std::vector<double>>> S = {
            {{0, 12}, {12, 24}, {-12, 0}, {0, 7, 12}},
            {{0, 7, 12, 7}, {0, 3, 7, 10}, {12, 0, 5, 7}, {0, -5, -12, 7}},
            {{0, 12}, {0, -12}, {12, 0}, {0, 24}},
            {{0}, {0, 12}, {-12, 0, 12}, {0, 7}},
            {{-12, 0}, {-24, -12}, {-12, 7}, {0, 12}},
            {{0, 4, 7, 12}, {0, 3, 7, 12}, {0, 5, 7, 14}, {0, 7, 12, 19}},
            {{0}, {0, 12}, {0, -12}, {0, 7}},
            {{0}, {12}, {0, 12}, {-12}},
            {{0, 4, 7, 12}, {0, 3, 7, 10}, {0, 7, 12, 19}, {12, 7, 4, 0}},
            {{1, 1.5, 2}, {1, 2, 3}, {0.75, 1, 1.5, 2}, {0.5, 1, 1.25, 2}},
            {{1, 2}, {1, 1.5, 3}, {0.5, 1, 2}, {1, 3}},
        };
        return S[size_t(std::clamp(algo, 0, 10))][size_t(v)];
    }
    static double semi(double s) { return std::pow(2.0, s / 12); }
    double rnd() { seed_ = std::fmod(seed_ * 16807, 2147483647.0); return seed_ / 2147483647; }
    void spawn(const Spawn& o) {
        if (int(grains_.size()) >= 32) grains_.erase(grains_.begin());
        const double back = std::max(1.0, std::min(double(filled_ - 2), std::floor(o.back)));
        if (!(back > 1)) return;
        const double length = std::max(64.0, std::floor(o.length));
        double rate = o.rate;
        if (rate == 0) rate = 1;
        if (p.reverse) rate = -std::abs(rate);
        const double start = w_ - back + (rate < 0 ? std::min(back - 1, std::floor(length * std::abs(rate))) : 0);
        Grain g;
        g.pos = start; g.rate = rate;
        g.rate2 = !std::isnan(o.rate2) ? (p.reverse ? -std::abs(o.rate2) : o.rate2) : rate;
        g.len = length; g.age = o.delay != 0 ? -std::floor(o.delay) : 0; g.amp = o.amp; g.pan = o.pan; g.atk = o.atk;
        grains_.push_back(g);
    }
    void step() {
        const double sr = sr_;
        const double st = std::max(0.03, p.stepSec) * sr;
        const double act = std::max(0.0, std::min(1.0, p.activity));
        const int v = std::max(0, std::min(3, p.variation));
        const auto& S = set(p.algo, v);
        const int sl = int(S.size());
        const double atk = 0.02 + p.shape * 0.45;
        auto pan = [this]() { return (rnd() * 2 - 1) * 0.7; };
        const int i = stepIdx_++;
        switch (p.algo) {
            case 0: {
                const int n = 1 + int(jround(act * 3));
                for (int k = 0; k < n; ++k) {
                    const double r = semi(S[size_t(k % sl)]);
                    Spawn o{st * (1 + (k % 2)), st / r, r}; o.amp = 0.55; o.pan = pan(); o.atk = atk; o.delay = (k * st) / n;
                    spawn(o);
                }
                break;
            }
            case 1: {
                const double r = semi(S[size_t(i % sl)]);
                { Spawn o{st * 4, st * (0.5 + act * 0.5), r}; o.amp = 0.75; o.pan = i % 2 ? 0.4 : -0.4; o.atk = atk; spawn(o); }
                if (act > 0.6) { Spawn o{st * 2, st * 0.5, r * 2}; o.amp = 0.35; o.pan = pan(); o.atk = atk; o.delay = st / 2; spawn(o); }
                break;
            }
            case 2: {
                const double a = semi(S[0]), b = semi(S[1]);
                if (i % 2 == 0) { Spawn o{st * 2, st * 2, a}; o.rate2 = b; o.amp = 0.65; o.pan = pan(); o.atk = atk; spawn(o); }
                if (act > 0.5) { Spawn o{st * 3, st * 1.5, b}; o.rate2 = a; o.amp = 0.4; o.pan = pan(); o.atk = atk; o.delay = st / 2; spawn(o); }
                break;
            }
            case 3: {
                const int n = 2 + int(jround(act * 10));
                for (int k = 0; k < n; ++k) {
                    const double r = semi(S[size_t(int(std::floor(rnd() * sl)))]);
                    const double back = sr * (0.05 + rnd() * 2);
                    Spawn o{back, sr * (0.04 + p.shape * 0.25), r}; o.amp = 0.3; o.pan = pan(); o.atk = 0.5; o.delay = rnd() * st;
                    spawn(o);
                }
                break;
            }
            case 4:
                if (i % 2 == 0) {
                    for (int k = 0; k < sl; ++k) {
                        const double back = sr * (0.3 + rnd() * 1.5);
                        Spawn o{back, sr * (0.8 + act * 1.6), semi(S[size_t(k)])}; o.amp = 0.42; o.pan = k % 2 ? 0.5 : -0.5; o.atk = 0.5;
                        spawn(o);
                    }
                }
                break;
            case 5:
                if (act > 0.7 && i % 4 == 0) strum(st, S, 0.3);
                break;
            case 6: {
                const double back = st * (1 + std::floor(rnd() * 4));
                const double r = semi(S[size_t(int(std::floor(rnd() * sl)))]);
                const int reps = 1 + int(jround(act * 3));
                for (int k = 0; k < reps; ++k) { Spawn o{back, st / reps, r}; o.amp = 0.7; o.pan = pan() * 0.5; o.atk = 0.02; o.delay = (k * st) / reps; spawn(o); }
                break;
            }
            case 7:
                if (rnd() < 0.25 + act * 0.6) {
                    const int reps = 1 + int(std::floor(rnd() * 3));
                    const double r = semi(S[size_t(i % sl)]);
                    for (int k = 0; k < reps; ++k) { Spawn o{st, st / reps, r}; o.amp = 0.85; o.pan = 0; o.atk = 0.01; o.delay = (k * st) / reps; spawn(o); }
                }
                break;
            case 8: {
                const int n = 1 + int(jround(act * 3));
                for (int k = 0; k < n; ++k) {
                    const double r = semi(S[size_t((i * n + k) % sl)]);
                    Spawn o{st * 2, (st / n) * 0.9, r}; o.amp = 0.6; o.pan = k % 2 ? 0.5 : -0.5; o.atk = atk; o.delay = (k * st) / n;
                    spawn(o);
                }
                break;
            }
            case 9: {
                const int m = 1 + int(jround(act * (sl - 1)));
                for (int k = 0; k < m && k < sl; ++k) { Spawn o{st * S[size_t(k)] * 2, st, 1}; o.amp = 0.6 - k * 0.08; o.pan = k % 2 ? 0.6 : -0.6; o.atk = 0.05; spawn(o); }
                break;
            }
            case 10:
                for (int k = 0; k < sl; ++k) {
                    const double d = 1 + (rnd() * 2 - 1) * (0.01 + act * 0.05);
                    const double d2 = d * (1 + (rnd() * 2 - 1) * 0.03);
                    Spawn o{st * S[size_t(k)] * 2, st, d}; o.rate2 = d2; o.amp = 0.55; o.pan = k % 2 ? 0.5 : -0.5; o.atk = 0.1;
                    spawn(o);
                }
                break;
            default: break;
        }
    }
    void strum(double, const std::vector<double>& S, double amp) {
        const int sl = int(S.size());
        for (int k = 0; k < sl; ++k) {
            Spawn o{sr_ * 0.25, sr_ * (0.3 + p.shape * 0.6), semi(S[size_t(k)])};
            o.amp = amp; o.pan = (double(k) / std::max(1, sl - 1)) * 1.2 - 0.6; o.atk = 0.02; o.delay = k * sr_ * (0.025 + p.activity * 0.06);
            spawn(o);
        }
    }
    double read(int ch, double pos) const {
        const int L = len_;
        double i = std::floor(pos);
        const double f = pos - i;
        i = std::fmod(std::fmod(i, double(L)) + L, double(L));
        const auto& b = buf_[ch];
        const size_t a = size_t(i), c = size_t(int(std::fmod(i + 1, double(L))));
        const double b0 = b[a], b1 = b[c];
        return b0 + (b1 - b0) * f;
    }
    double sr_ = 48000, w_ = 0, clock_ = 0, env_ = 0, seed_ = 12345, fbL_ = 0, fbR_ = 0;
    int len_ = 0, filled_ = 0, stepIdx_ = 0;
    bool armed_ = true;
    std::vector<float> buf_[2];
    std::vector<Grain> grains_;
};

class SpaceVerb {
public:
    void prepare(double sr) {
        static const int comb[8] = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617}, ap[4] = {556, 441, 341, 225};
        const double sc = sr / 44100;
        for (int ch = 0; ch < 2; ++ch) {
            for (int k = 0; k < 8; ++k) { c_[ch][k].b.assign(size_t(std::max(8.0, jround((comb[k] + ch * 23) * sc))), 0.f); c_[ch][k].i = 0; c_[ch][k].lp = 0; }
            for (int k = 0; k < 4; ++k) { a_[ch][k].b.assign(size_t(std::max(8.0, jround((ap[k] + ch * 23) * sc))), 0.f); a_[ch][k].i = 0; }
        }
    }
    void clear() {
        for (auto& s : c_) for (auto& c : s) { std::fill(c.b.begin(), c.b.end(), 0.f); c.lp = 0; }
        for (auto& s : a_) for (auto& a : s) std::fill(a.b.begin(), a.b.end(), 0.f);
    }
    double run(int ch, double x) {
        double sum = 0;
        for (auto& c : c_[ch]) {
            const double y = c.b[size_t(c.i)];
            c.lp = y * (1 - 0.25) + c.lp * 0.25;
            c.b[size_t(c.i)] = float(x + c.lp * 0.86);
            if (++c.i >= int(c.b.size())) c.i = 0;
            sum += y;
        }
        double y = sum * 0.125;
        for (auto& a : a_[ch]) {
            const double d = a.b[size_t(a.i)];
            const double o = d - y;
            a.b[size_t(a.i)] = float(y + d * 0.5);
            if (++a.i >= int(a.b.size())) a.i = 0;
            y = o;
        }
        return y;
    }

private:
    struct Comb { std::vector<float> b; int i = 0; double lp = 0; };
    struct Ap { std::vector<float> b; int i = 0; };
    Comb c_[2][8];
    Ap a_[2][4];
};

class Microcosm {
public:
    void prepare(double sr) {
        sr_ = sr; mc_.prepare(sr); verb_.prepare(sr); mix_.prepare(sr);
        sk_ = 1 - std::exp(-1 / (0.01 * sr)); send_ = 0; ts_ = 0; key_ = -1;
        const float d[12] = {0, 0, 50, 30, 40, 2, 50, 25, 50, 0, 0, 0};
        set(d, false, false, 120);
    }
    void clear() { /* the grain engine keeps its buffer, as in the tracker */ }
    bool on() const { return on_ || !mix_.idle() || send_ > 1e-6; }
    void set(const float* v, bool on, bool throwing, double bpm) {
        static const double div[7] = {0.25, 1.0 / 3, 0.5, 2.0 / 3, 1, 2, 4};
        const double sr = sr_;
        on_ = on || throwing;
        const double st = (60 / std::max(20.0, bpm > 0 ? bpm : 120)) * div[int(clampP(ti(v[5]), 0, 6))];
        mc_.p.algo = int(clampP(ti(v[0]), 0, 10)); mc_.p.variation = int(clampP(ti(v[1]), 0, 3));
        mc_.p.activity = clampP(v[2], 0, 100) / 100; mc_.p.repeats = clampP(v[3], 0, 100) / 100;
        mc_.p.shape = clampP(v[4], 0, 100) / 100; mc_.p.stepSec = st; mc_.p.hold = v[10] > 0.5f; mc_.p.reverse = v[11] > 0.5f;
        const double f = clampP(v[6], 0, 100);
        if (f != key_) {
            key_ = f;
            const double lpf = f < 50 ? 300 * std::pow(20000.0 / 300, f / 50) : 20000, hpf = f > 50 ? 20 * std::pow(3000.0 / 20, (f - 50) / 50) : 20;
            for (int ch = 0; ch < 2; ++ch) { lp_[size_t(ch)].set(0, lpf, std::sqrt(0.5), sr); hp_[size_t(ch)].set(1, hpf, std::sqrt(0.5), sr); }
        }
        space_ = (clampP(v[7], 0, 100) / 100) * 0.9;
        lvl_ = std::pow(10.0, double(v[9]) / 20);
        const double m0 = clampP(v[8], 0, 100) / 100, mix = throwing ? std::max(0.8, m0) : m0;
        mix_.target(on_, mix, std::min(1.0, 2 - 2 * mix));
        ts_ = on_ ? 1 : 0;
    }
    void process(float* L, float* R, int n) {
        for (int o = 0; o < n; o += 128) {
            const int m = std::min(128, n - o);
            for (int i = 0; i < m; ++i) { send_ += (ts_ - send_) * sk_; bL_[size_t(i)] = float(L[o + i] * send_); bR_[size_t(i)] = float(R[o + i] * send_); }
            mc_.process(bL_.data(), bR_.data(), gL_.data(), gR_.data(), m);
            for (int i = 0; i < m; ++i) {
                mix_.tick();
                const double xl = L[o + i], xr = R[o + i];
                const double fl = hp_[0].run(lp_[0].run(gL_[size_t(i)])), fr = hp_[1].run(lp_[1].run(gR_[size_t(i)]));
                const double yl = (fl + verb_.run(0, fl) * space_) * lvl_, yr = (fr + verb_.run(1, fr) * space_) * lvl_;
                L[o + i] = float(xl * mix_.dry + yl * mix_.wet); R[o + i] = float(xr * mix_.dry + yr * mix_.wet);
            }
        }
    }

private:
    double sr_ = 48000, sk_ = 0, send_ = 0, ts_ = 0, key_ = -1, space_ = 0, lvl_ = 1;
    bool on_ = false;
    MicrocosmCore mc_;
    SpaceVerb verb_;
    PedalMix mix_;
    std::array<Biquad, 2> lp_, hp_;
    std::array<float, 128> bL_{}, bR_{}, gL_{}, gR_{};
};

// ================================================================================================================
// PRINT (a sampler's A/D) and STAGE-IR — values: ir, pre, lowCut, highCut, print, mix, level
// ================================================================================================================
class Print {
public:
    void prepare(double sr) { sr_ = sr; z_.fill(0); h_[0] = h_[1] = 0; acc_ = 1; setSpec(false, 12, 26040); }
    void setSpec(bool on, int bits, double rate) {
        on_ = on; bits_ = bits ? bits : 12; rate_ = std::min(sr_, rate > 0 ? rate : 26040);
        q_ = std::pow(2.0, bits_ - 1); inc_ = rate_ / sr_;
        const double w = std::tan(kPi * std::min(0.45 * rate_, 0.45 * sr_) / sr_), k = std::sqrt(2.0), nn = 1 / (1 + k * w + w * w);
        b0_ = w * w * nn; b1_ = 2 * b0_; a1_ = 2 * (w * w - 1) * nn; a2_ = (1 - k * w + w * w) * nn;
    }
    void process1(double& l, double& r) {
        if (!on_) return;
        const double fl = lp(0, l), fr = lp(1, r);
        acc_ += inc_;
        if (acc_ >= 1) { acc_ -= 1; h_[0] = jround(clampP(fl, -1, 1) * q_) / q_; h_[1] = jround(clampP(fr, -1, 1) * q_) / q_; }
        l = h_[0]; r = h_[1];
    }

private:
    double lp(int ch, double x) {
        const int o = ch * 2;
        const double y = b0_ * x + z_[size_t(o)];
        z_[size_t(o)] = b1_ * x - a1_ * y + z_[size_t(o + 1)];
        z_[size_t(o + 1)] = b0_ * x - a2_ * y;
        return y;
    }
    double sr_ = 48000, rate_ = 26040, q_ = 2048, inc_ = 0.5, acc_ = 1, b0_ = 1, b1_ = 0, a1_ = 0, a2_ = 0;
    int bits_ = 12;
    bool on_ = false;
    std::array<double, 4> z_{};
    double h_[2]{};
};

/// The STAGE-IR impulse responses, from the tracker's IR_RECIPES (float buffers, as in its AudioBuffer).
const std::vector<std::string>& stageIrNames();
std::array<std::vector<float>, 2> stageIrData(int index, double sr);

/// A zero-latency stereo convolver: the first B taps direct, the rest uniformly partitioned (FFT, one block late).
class ZlConvolver {
public:
    void prepare(const std::array<std::vector<float>, 2>& ir) {
        const size_t len = ir[0].size();
        head_ = std::min<size_t>(B, len);
        for (int ch = 0; ch < 2; ++ch) {
            h_[ch].assign(ir[ch].begin(), ir[ch].begin() + long(head_));
            hist_[ch].assign(B * 2, 0.f);
        }
        hp_ = 0;
        P_ = len > B ? int((len - B + B - 1) / B) : 0;
        fft_ = std::make_unique<Fft>(size_t(2 * B));
        for (int ch = 0; ch < 2; ++ch) {
            H_[ch].assign(size_t(P_) * (B + 1), {});
            std::vector<std::complex<float>> buf(2 * B);
            for (int p = 0; p < P_; ++p) {
                for (int n = 0; n < 2 * int(B); ++n) {
                    const size_t i = B + size_t(p) * B + size_t(n);
                    buf[size_t(n)] = {n < int(B) && i < len ? ir[ch][i] : 0.f, 0.f};
                }
                fft_->forward(buf);
                std::copy(buf.begin(), buf.begin() + B + 1, H_[ch].begin() + long(size_t(p) * (B + 1)));
            }
            fdl_[ch].assign(size_t(std::max(1, P_)) * (B + 1), {});
            in_[ch].assign(2 * B, 0.f);
            out_[ch].assign(B, 0.f);
        }
        pos_ = 0; slot_ = 0;
        work_.assign(2 * B, {});
        y_[0].assign(B + 1, {}); y_[1].assign(B + 1, {});
    }
    void clear() {
        for (int ch = 0; ch < 2; ++ch) {
            std::fill(hist_[ch].begin(), hist_[ch].end(), 0.f);
            std::fill(fdl_[ch].begin(), fdl_[ch].end(), std::complex<float>{});
            std::fill(in_[ch].begin(), in_[ch].end(), 0.f);
            std::fill(out_[ch].begin(), out_[ch].end(), 0.f);
        }
    }
    void process(float l, float r, double& ol, double& orr) {
        // head: direct, over a doubled history so the taps read one contiguous run
        hist_[0][hp_] = l; hist_[0][hp_ + B] = l; hist_[1][hp_] = r; hist_[1][hp_ + B] = r;
        double yl = 0, yr = 0;
        const float* x0 = &hist_[0][hp_ + B];
        const float* x1 = &hist_[1][hp_ + B];
        for (size_t j = 0; j < head_; ++j) { yl += double(h_[0][j]) * x0[-long(j)]; yr += double(h_[1][j]) * x1[-long(j)]; }
        if (++hp_ == B) hp_ = 0;
        if (P_ > 0) {
            in_[0][B + pos_] = l; in_[1][B + pos_] = r;
            yl += out_[0][pos_]; yr += out_[1][pos_];
            if (++pos_ == B) { block(); pos_ = 0; }
        }
        ol = yl; orr = yr;
    }

private:
    static constexpr size_t B = 256;
    void block() {
        const size_t N = 2 * B;
        for (size_t n = 0; n < N; ++n) work_[n] = {in_[0][n], in_[1][n]};
        fft_->forward(work_);
        std::complex<float>* XL = &fdl_[0][size_t(slot_) * (B + 1)];
        std::complex<float>* XR = &fdl_[1][size_t(slot_) * (B + 1)];
        for (size_t k = 0; k <= B; ++k) {
            const std::complex<float> z = work_[k], zc = std::conj(work_[(N - k) % N]);
            XL[k] = 0.5f * (z + zc);
            const std::complex<float> d = z - zc;
            XR[k] = {0.5f * d.imag(), -0.5f * d.real()};
        }
        std::vector<std::complex<float>>& acc = work_;
        auto& Y = y_;
        for (auto& y : Y) std::fill(y.begin(), y.end(), std::complex<float>{});
        for (int ch = 0; ch < 2; ++ch)
            for (int p = 0; p < P_; ++p) {
                const int s = (slot_ - p + P_) % P_;
                const std::complex<float>* x = &fdl_[ch][size_t(s) * (B + 1)];
                const std::complex<float>* h = &H_[ch][size_t(p) * (B + 1)];
                for (size_t k = 0; k <= B; ++k) Y[ch][k] += x[k] * h[k];
            }
        // W = YL + i·YR over the full spectrum, inverse by conjugation: x = conj(FFT(conj(W))) / N.
        for (size_t k = 0; k <= B; ++k) {
            const std::complex<float> w = Y[0][k] + std::complex<float>(0, 1) * Y[1][k];
            acc[k] = std::conj(w);
            if (k > 0 && k < B) acc[N - k] = std::conj(std::conj(Y[0][k]) + std::complex<float>(0, 1) * std::conj(Y[1][k]));
        }
        fft_->forward(acc);
        const float inv = 1.f / float(N);
        for (size_t n = 0; n < B; ++n) {
            const std::complex<float> v = std::conj(acc[B + n]) * inv;
            out_[0][n] = v.real(); out_[1][n] = v.imag();
        }
        for (int ch = 0; ch < 2; ++ch) std::copy(in_[ch].begin() + long(B), in_[ch].end(), in_[ch].begin());
        slot_ = (slot_ + 1) % std::max(1, P_);
    }
    size_t head_ = 0, hp_ = 0, pos_ = 0;
    int P_ = 0, slot_ = 0;
    std::unique_ptr<Fft> fft_;
    std::vector<float> h_[2], hist_[2], in_[2], out_[2];
    std::vector<std::complex<float>> H_[2], fdl_[2], work_, y_[2];
};

class Stage {
public:
    void prepare(double sr) {
        sr_ = sr; print_.prepare(sr); k_ = 1 - std::exp(-1 / (0.02 * sr));
        wet_ = 0; dry_ = 1; tw_ = 0; td_ = 1; lvl_ = 1; tl_ = 1; key_ = -1; ir_ = -1; pk_ = -1;
        const float d[7] = {0, 0, 20, 20000, 1, 100, 0};
        set(d, false, false, 120);
    }
    void clear() { conv_.clear(); for (auto& b : hp_) b.clear(); for (auto& b : lp_) b.clear(); }
    bool on() const { return on_ || wet_ > 1e-5 || std::abs(dry_ - 1) > 1e-5; }
    void set(const float* v, bool on, bool throwing, double) {
        static const int bits[5] = {0, 12, 12, 8, 16};
        static const double rate[5] = {0, 26040, 40000, 22050, 32000};
        on_ = on || throwing;
        const int ir = int(clampP(ti(v[0]), 0, double(stageIrNames().size() - 1)));
        if (ir != ir_) { ir_ = ir; conv_.prepare(stageIrData(ir, sr_)); }
        pre_ = std::pow(10.0, double(v[1]) / 20);
        const double mix = throwing ? 1 : clampP(v[5], 0, 100) / 100;
        tw_ = on_ ? mix : 0; td_ = on_ ? 1 - mix : 1;
        tl_ = std::pow(10.0, double(v[6]) / 20);
        const double lo = std::max(20.0, double(v[2])), hi = std::min(20000.0, double(v[3]));
        const double key = lo * 100000 + hi;
        if (key != key_) { key_ = key; for (int ch = 0; ch < 2; ++ch) { hp_[size_t(ch)].set(1, lo, std::sqrt(0.5), sr_); lp_[size_t(ch)].set(0, hi, std::sqrt(0.5), sr_); } }
        const int pi = int(clampP(ti(v[4]), 0, 4));
        if (pi != pk_) { pk_ = pi; print_.setSpec(bits[pi] > 0, bits[pi], rate[pi]); }
    }
    void process(float* L, float* R, int n) {
        for (int i = 0; i < n; ++i) {
            wet_ += (tw_ - wet_) * k_; dry_ += (td_ - dry_) * k_; lvl_ += (tl_ - lvl_) * k_;
            const float dl = L[i], dr = R[i];
            double cl, cr;
            conv_.process(float(dl * pre_), float(dr * pre_), cl, cr);
            double l = lp_[0].run(hp_[0].run(float(cl))), r = lp_[1].run(hp_[1].run(float(cr)));
            print_.process1(l, r);
            const double g = wet_ * lvl_;
            L[i] = float(dl * dry_ + l * g); R[i] = float(dr * dry_ + r * g);
        }
    }

private:
    double sr_ = 48000, k_ = 0, wet_ = 0, dry_ = 1, tw_ = 0, td_ = 1, lvl_ = 1, tl_ = 1, key_ = -1, pre_ = 1;
    int ir_ = -1, pk_ = -1;
    bool on_ = false;
    ZlConvolver conv_;
    std::array<Biquad, 2> hp_, lp_;
    Print print_;
};

// ================================================================================================================
// STUTTER-GRID — values: div, taps, dir, pitch, decay, grain, capture, cloud, grainMs, mix, hold, freeze
// ================================================================================================================
class Stutter {
public:
    void prepare(double sr) {
        sr_ = sr; len_ = int(std::ceil(sr * 8));
        bL_.assign(size_t(len_), 0.f); bR_.assign(size_t(len_), 0.f);
        w_ = 0; t_ = 0; ev_.clear(); st_ = St(); fz_ = Fz(); grains_.clear(); act_ = 0; rng_ = LabRng(0x5717);
        held_ = frozen_ = false;
    }
    void clear() {}
    bool on() const { return on_ || st_.live || fz_.live || act_ > 0; }
    struct Cfg { double bpm = 120, beats = 0.25, taps = 1, dir = 0, semis = 0, decay = 0, grain = 0.15, mix = 1, capture = 4, cloud = 0.5, grainSec = 0.12; };
    Cfg c;
    /// The tracker builder's conversion (lib/fxLab.js buildStutter) and its HOLD / THROW / FREEZE logic.
    void set(const float* v, bool on, bool throwing, double bpm) {
        static const double beats[8] = {1, 0.5, 1.0 / 3, 0.25, 1.0 / 6, 0.125, 1.0 / 12, 0.0625};
        on_ = on;
        c.bpm = bpm > 0 ? bpm : 120; c.beats = beats[int(clampP(ti(v[0]), 0, 7))]; c.taps = jround(v[1]);
        c.dir = clampP(ti(v[2]), 0, 2); c.semis = v[3]; c.decay = double(v[4]) / 100; c.grain = double(v[5]) / 100;
        c.capture = ti(v[6]) == 0 ? 1 : 4; c.cloud = double(v[7]) / 100; c.grainSec = double(v[8]) / 1000; c.mix = double(v[9]) / 100;
        const bool want = (on && v[10] > 0.5f) || throwing;
        if (want && !held_) cmd({0, t_, NAN, NAN, NAN, false});
        else if (!want && held_) cmd({1, t_, NAN, NAN, NAN, false});
        held_ = want;
        const bool fz = on && v[11] > 0.5f;
        if (fz != frozen_) { cmd({2, t_, NAN, NAN, NAN, fz}); frozen_ = fz; }
    }
    struct Ev { int type; double at, beats, dir, semis; bool on; };  // 0 trig · 1 release · 2 freeze
    void cmd(const Ev& e) {
        auto it = std::upper_bound(ev_.begin(), ev_.end(), e.at, [](double t, const Ev& x) { return t < x.at; });
        ev_.insert(it, e);
    }
    void process(float* L, float* R, int n) {
        const double sr = sr_, xf = 1 / (0.003 * sr);
        for (int i = 0; i < n; ++i) {
            const double now = t_ + i / sr;
            while (!ev_.empty() && ev_.front().at <= now) {
                const Ev m = ev_.front();
                ev_.erase(ev_.begin());
                if (m.type == 0) engage(m);
                else if (m.type == 1) { if (st_.live) st_.release = true; }
                else {
                    if (m.on) {
                        fz_ = Fz(); fz_.live = true;
                        fz_.win = jround((60 / std::max(20.0, c.bpm)) * sr * c.capture); fz_.end = w_; fz_.next = 0;
                        fz_.rate = std::pow(2.0, (!std::isnan(m.semis) ? m.semis : c.semis) / 12);
                        grains_.clear();
                    } else if (fz_.live) fz_.off = true;
                }
            }
            const double l = L[i], r = R[i];
            if (!fz_.live || fz_.off) { bL_[size_t(int(jmod(w_, len_)))] = float(l); bR_[size_t(int(jmod(w_, len_)))] = float(r); w_++; }
            double wl = 0, wr = 0;
            if (fz_.live) {
                Fz& f = fz_;
                const double gl = std::max(256.0, jround(c.grainSec * sr));
                if (!f.off && --f.next <= 0) {
                    f.next = std::max(32.0, jround(gl / (1 + c.cloud * 7)));
                    const double back = rng_.next() * std::max(1.0, f.win - gl * f.rate);
                    const double rate = f.rate * (1 + (rng_.next() - 0.5) * 0.01);
                    const bool rev = c.dir == 1 || (c.dir == 2 && rng_.next() < 0.5);
                    grains_.push_back({f.end - f.win + back, 0, gl, rate, rev, rng_.next()});
                    if (grains_.size() > 24) grains_.erase(grains_.begin());
                }
                for (auto& gr : grains_) {
                    const double u = gr.age / gr.len, env = 0.5 - 0.5 * std::cos(2 * kPi * u);
                    const double p = gr.rev ? gr.pos + (gr.len - gr.age) * gr.rate : gr.pos + gr.age * gr.rate;
                    wl += rd(bL_, p) * env * (1 - gr.pan * 0.5); wr += rd(bR_, p) * env * (0.5 + gr.pan * 0.5);
                    gr.age++;
                }
                if ((i & 31) == 0) grains_.erase(std::remove_if(grains_.begin(), grains_.end(), [](const Grain& g) { return !(g.age < g.len); }), grains_.end());
                const double norm = 1 / std::sqrt(1 + c.cloud * 3);
                wl *= norm; wr *= norm;
            } else if (st_.live) {
                St& s = st_;
                const double ph = jmod(s.age, s.L);
                s.rep = std::floor(s.age / s.L);
                const int taps = std::max(1, std::min(4, ti(c.taps)));
                const double slice = taps > 1 ? (taps - 1 - jmod(s.rep, taps)) : 0;
                const double base = s.start - slice * s.L;
                const bool rev = s.dir == 1 || (s.dir == 2 && jmod(s.rep, 2) == 1);
                double off = jmod(ph * s.rate, s.L);
                if (rev) off = s.L - 1 - off;
                const double fadeN = std::max(16.0, jround(s.L * c.grain * 0.5));
                const double env = std::min({1.0, ph / fadeN, (s.L - ph) / fadeN});
                const double g = std::max(0.05, std::pow(1 - c.decay * 0.5, s.rep)) * env;
                wl = rd(bL_, base + off) * g; wr = rd(bR_, base + off) * g;
                s.age++;
            }
            const double want = (st_.live && !st_.release) || (fz_.live && !fz_.off) ? 1 : 0;
            if (act_ < want) act_ = std::min(1.0, act_ + xf);
            else if (act_ > want) act_ = std::max(0.0, act_ - xf);
            if (act_ == 0) {
                if (st_.live && st_.release) st_ = St();
                if (fz_.live && fz_.off) { fz_ = Fz(); grains_.clear(); }
            }
            const double m = c.mix * act_;
            L[i] = float(wl * m + l * (1 - m)); R[i] = float(wr * m + r * (1 - m));
        }
        t_ += n / sr;
    }

private:
    struct St { bool live = false, release = false; double L = 0, start = 0, age = 0, rep = 0, dir = 0, rate = 1; };
    struct Fz { bool live = false, off = false; double win = 0, end = 0, next = 0, rate = 1; };
    struct Grain { double pos, age, len, rate; bool rev; double pan; };
    void engage(const Ev& m) {
        const double spb = (60 / std::max(20.0, c.bpm)) * sr_;
        const double L = std::max(64.0, jround(spb * (!std::isnan(m.beats) && m.beats != 0 ? m.beats : c.beats)));
        const double dir = !std::isnan(m.dir) ? m.dir : c.dir;
        const double rate = std::pow(2.0, (!std::isnan(m.semis) ? m.semis : c.semis) / 12);
        if (st_.live && !st_.release && st_.L == L) { st_.dir = dir; st_.rate = rate; return; }
        st_ = St(); st_.live = true; st_.L = L; st_.start = w_ - L; st_.dir = dir; st_.rate = rate;
    }
    double rd(const std::vector<float>& buf, double p) const {
        const double len = len_;
        double x = jmod(p, len);
        if (x < 0) x += len;
        const int i = ti(x);
        const double f = x - i;
        const double a = buf[size_t(i)], b = buf[size_t(int(jmod(i + 1, len)))];
        return a + (b - a) * f;
    }
    double sr_ = 48000, w_ = 0, t_ = 0, act_ = 0;
    int len_ = 0;
    bool on_ = false, held_ = false, frozen_ = false;
    std::vector<float> bL_, bR_;
    std::vector<Ev> ev_;
    St st_;
    Fz fz_;
    std::vector<Grain> grains_;
    LabRng rng_{0x5717};
};

// ================================================================================================================
// SNAP-COMP — values: attack, sustain, speed, drive, thr, ratio, cAtt, cRel, bits, rate, compand, makeup, ceiling, mix
// ================================================================================================================
class Snap {
public:
    void prepare(double sr) {
        sr_ = sr; ef_ = es_ = ec_ = gr_ = 0; acc_ = 1; h_[0] = h_[1] = 0;
        const float d[14] = {40, 0, 40, 0, -14, 4, 6, 120, 0, 0, 1, 3, -0.5f, 100};
        set(d, false, false, 120);
    }
    void clear() {}
    bool on() const { return on_; }
    double reduction() const { return gr_; }
    /// The tracker builder's conversion (lib/fxLab.js buildSnap), then SnapCore.set.
    void set(const float* v, bool on, bool throwing, double) {
        static const int bitsT[7] = {0, 16, 12, 10, 8, 6, 4};
        static const double rateT[6] = {0, 40000, 32000, 26040, 22050, 11025};
        const int bitsSel = bitsT[int(clampP(ti(v[8]), 0, 6))];
        const double rateSel = rateT[int(clampP(ti(v[9]), 0, 5))];
        on_ = on || throwing;
        attack_ = (throwing ? 100 : double(v[0])) / 100; sustain_ = double(v[1]) / 100;
        const double sp = double(v[2]) / 100;
        fA_ = co(0.3 + sp * 2); fR_ = co(20 + sp * 60); sA_ = co(8 + sp * 40); sR_ = co(120 + sp * 400);
        thr_ = v[4]; ratio_ = std::max(1.0, double(v[5]) != 0 ? double(v[5]) : 4); knee_ = 6;
        cA_ = co(v[6] != 0 ? double(v[6]) : 5); cR_ = co(v[7] != 0 ? double(v[7]) : 120);
        bits_ = throwing && !bitsSel ? 8 : bitsSel; q_ = bits_ ? std::pow(2.0, bits_ - 1) : 0;
        compand_ = v[10] > 0.5f;
        rate_ = rateSel != 0 ? rateSel : (throwing ? 26040 : 0); inc_ = rate_ != 0 ? rate_ / sr_ : 1;
        makeup_ = std::pow(10.0, double(v[11]) / 20); ceil_ = std::pow(10.0, double(v[12]) / 20);
        mix_ = double(v[13]) / 100; drive_ = std::pow(10.0, (double(v[3]) + (throwing ? 6 : 0)) / 20);
    }
    void process(float* L, float* R, int n) {
        auto db = [](double x) { return 20 * std::log10(x + 1e-9); };
        for (int i = 0; i < n; ++i) {
            const double l0 = L[i], r0 = R[i];
            if (!on_) continue;
            double l = l0 * drive_, r = r0 * drive_;
            const double x = std::max(std::abs(l), std::abs(r));
            ef_ = x > ef_ ? x + (ef_ - x) * fA_ : x + (ef_ - x) * fR_;
            es_ = x > es_ ? x + (es_ - x) * sA_ : x + (es_ - x) * sR_;
            const double d = db(ef_) - db(es_);
            double gdb = d > 0 ? attack_ * d * 0.6 : sustain_ * -d * 0.6;
            gdb = clampP(gdb, -24, 18);
            const double tg = std::pow(10.0, gdb / 20);
            l *= tg; r *= tg;
            const double y = std::max(std::abs(l), std::abs(r));
            ec_ = y > ec_ ? y + (ec_ - y) * cA_ : y + (ec_ - y) * cR_;
            const double lv = db(ec_), over = lv - thr_;
            double red = 0;
            if (over > knee_ / 2) red = over * (1 - 1 / ratio_);
            else if (over > -knee_ / 2) { const double k = over + knee_ / 2; red = (k * k) / (2 * knee_) * (1 - 1 / ratio_); }
            gr_ = red;
            const double cg = std::pow(10.0, -red / 20) * makeup_;
            l *= cg; r *= cg;
            if (q_ != 0 || rate_ != 0) {
                acc_ += inc_;
                if (acc_ >= 1 || rate_ == 0) {
                    acc_ -= std::floor(acc_);
                    h_[0] = crush(l); h_[1] = crush(r);
                }
                l = h_[0]; r = h_[1];
            }
            const double c = ceil_;
            l = c * std::tanh(l / c); r = c * std::tanh(r / c);
            L[i] = float(l * mix_ + l0 * (1 - mix_)); R[i] = float(r * mix_ + r0 * (1 - mix_));
        }
    }

private:
    double co(double ms) const { return std::exp(-1 / (std::max(0.05, ms) * 0.001 * sr_)); }
    static double sgn(double v) { return v > 0 ? 1 : v < 0 ? -1 : 0; }
    double crush(double v) const {
        if (q_ == 0) return v;
        v = clampP(v, -1, 1);
        if (compand_) {
            const double c = sgn(v) * std::log1p(255 * std::abs(v)) / std::log1p(255.0);
            const double qq = jround(c * q_) / q_;
            return sgn(qq) * (std::pow(1.0 + 255, std::abs(qq)) - 1) / 255;
        }
        return jround(v * q_) / q_;
    }
    double sr_ = 48000, ef_ = 0, es_ = 0, ec_ = 0, gr_ = 0, acc_ = 1, h_[2]{};
    double attack_ = 0, sustain_ = 0, fA_ = 0, fR_ = 0, sA_ = 0, sR_ = 0, thr_ = -18, ratio_ = 4, knee_ = 6, cA_ = 0, cR_ = 0;
    double q_ = 0, rate_ = 0, inc_ = 1, makeup_ = 1, ceil_ = 1, mix_ = 1, drive_ = 1;
    int bits_ = 0;
    bool on_ = false, compand_ = true;
};

}  // namespace maxdesk::fx::pedal
