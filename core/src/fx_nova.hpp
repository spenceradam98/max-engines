// MaxDesk core — SPECTRAL ECHO, GRANULAR TIME, RESONANCE CHAOS and PHASE ENTANGLE.
//
// A line-for-line port of the MAX Tracker's src/lib/fxNovaCore.js (NOVA_SOURCE): same state, same update
// cadence, same random sequence, double maths with float delay buffers as the tracker's Float32Arrays, so a
// strip renders what the tracker's worklet renders (tools/fxparity compares them sample for sample).
//
// Each core takes set(v, on, throwing, bpm) with the block's values in spec order (UI units, selectors as their
// option index) and process(L, R, n) in place. Switched off it passes the signal through and, when switched on
// again, starts from a clean state.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace maxdesk::fx::nova {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2 * kPi;

inline double clampN(double v, double a, double b) { return v < a ? a : v > b ? b : v; }
inline void bal(double p, double& l, double& r) { l = std::min(1.0, 1 - p); r = std::min(1.0, 1 + p); }

struct Rng {
    uint32_t s;
    explicit Rng(uint32_t seed = 1) : s(seed) {}
    double next() { s = s * 1664525u + 1013904223u; return s / 4294967296.0; }
};

// 90° phase splitter (Olli Niemitalo's allpass pairs); the first chain is a sample late.
struct Hilbert {
    double s[32]{};
    double d = 0, re = 0, im = 0;
    void clear() { std::fill(std::begin(s), std::end(s), 0.0); d = 0; }
    static const double* coefsA() {
        static const double a[4] = {0.6923878 * 0.6923878, 0.9360654322959 * 0.9360654322959, 0.988229522686 * 0.988229522686,
                                    0.9987488452737 * 0.9987488452737};
        return a;
    }
    static const double* coefsB() {
        static const double b[4] = {0.4021921162426 * 0.4021921162426, 0.856171088242 * 0.856171088242, 0.9722909545651 * 0.9722909545651,
                                    0.9952884791278 * 0.9952884791278};
        return b;
    }
    double chain(const double* c, int off, double x) {
        for (int k = 0; k < 4; ++k) {
            const int o = off + k * 4;
            const double y = c[k] * (x + s[o + 3]) - s[o + 1];
            s[o + 1] = s[o]; s[o] = x; s[o + 3] = s[o + 2]; s[o + 2] = y;
            x = y;
        }
        return x;
    }
    void step(double x) {
        const double a = chain(coefsA(), 0, x);
        re = d; d = a;
        im = chain(coefsB(), 16, x);
    }
};

// ---- SPECTRAL ECHO: time, sync, feedback, shift, tilt, spread, diffuse, mix --------------------------------------
class SpectralEcho {
public:
    void prepare(double sr) {
        sr_ = sr; len_ = int(std::ceil(sr * 4)) + 4;
        for (auto& b : buf_) b.assign(size_t(len_), 0.f);
        const double sc = sr / 48000;
        apLen_[0] = std::max(8, int(std::floor(142 * sc))); apLen_[1] = std::max(8, int(std::floor(107 * sc)));
        for (int c = 0; c < 2; ++c) ap_[c].assign(size_t(apLen_[c]), 0.f);
        k_ = 1 - std::exp(-1 / (0.05 * sr));
        aLp_ = std::exp(-kTwoPi * 1200 / sr);
        on_ = false;
        clear();
        static const float defs[8] = {375, 4, 55, 40, -20, 60, 20, 35};
        set(defs, false, false, 120);
    }
    void clear() {
        for (auto& b : buf_) std::fill(b.begin(), b.end(), 0.f);
        for (auto& a : ap_) std::fill(a.begin(), a.end(), 0.f);
        hil_[0].clear(); hil_[1].clear();
        w_ = 0; apW_[0] = apW_[1] = 0; ph_[0] = ph_[1] = 0; lp_[0] = lp_[1] = 0; fresh_ = true;
    }
    void set(const float* v, bool on, bool throwing, double bpm) {
        if (on && !on_) clear();
        on_ = on;
        static const double beats[8] = {0, 0.25, 1.0 / 3, 0.5, 0.75, 1, 1.5, 2};
        const int sync = int(v[1]);
        double sec = sync > 0 ? (60 / std::max(20.0, bpm > 0 ? bpm : 120)) * beats[int(clampN(sync, 0, 7))] : double(v[0]) / 1000;
        sec = clampN(sec, 0.01, 3.5);
        const double spread = clampN(double(v[5]) / 100, 0, 1);
        tgt_[0] = sec * sr_; tgt_[1] = sec * sr_ * (1 + 0.12 * spread);
        if (fresh_) { d_[0] = tgt_[0]; d_[1] = tgt_[1]; fresh_ = false; }
        fb_ = clampN(double(v[2]) / 100, 0, 1.1);
        if (throwing) fb_ = std::max(fb_, 0.92);
        const double shift = v[3];
        inc_[0] = kTwoPi * shift / sr_; inc_[1] = kTwoPi * shift * (1 - spread) / sr_;
        const double t = clampN(double(v[4]) / 100, -1, 1);
        gl_ = t < 0 ? 1 : 1 - 0.6 * t; gh_ = t > 0 ? 1 : 1 + 0.6 * t;
        g_ = clampN(double(v[6]) / 100, 0, 1) * 0.65;
        mix_ = clampN(double(v[7]) / 100, 0, 1);
        if (throwing) mix_ = std::max(mix_, 0.6);
    }
    bool on() const { return on_; }
    void process(float* L, float* R, int n) {
        if (!on_) return;
        const int len = len_;
        for (int i = 0; i < n; ++i) {
            const double xs[2] = {L[i], R[i]};
            for (int ch = 0; ch < 2; ++ch) {
                const double x = xs[ch];
                float* b = buf_[ch].data();
                d_[ch] += (tgt_[ch] - d_[ch]) * k_;
                double r = w_ - d_[ch];
                if (r < 0) r += len;
                int i0 = int(std::floor(r)); const double fr = r - i0;
                if (i0 >= len) i0 -= len;
                const int i1 = i0 + 1 >= len ? 0 : i0 + 1;
                double y = double(b[i0]) + (double(b[i1]) - double(b[i0])) * fr;
                const double lp = (1 - aLp_) * y + aLp_ * lp_[ch];
                lp_[ch] = lp;
                y = lp * gl_ + (y - lp) * gh_;
                Hilbert& h = hil_[ch];
                h.step(y);
                double ph = ph_[ch] + inc_[ch];
                if (ph >= kTwoPi) ph -= kTwoPi; else if (ph < 0) ph += kTwoPi;
                ph_[ch] = ph;
                y = h.re * std::cos(ph) - h.im * std::sin(ph);
                float* ap = ap_[ch].data(); const int p = apW_[ch];
                const double z = ap[p]; const double vv = y - g_ * z;
                ap[p] = float(vv); y = z + g_ * vv;
                apW_[ch] = p + 1 >= apLen_[ch] ? 0 : p + 1;
                b[w_] = float(x + std::tanh(fb_ * y));
                const double o = x * (1 - mix_) + y * mix_;
                if (ch == 0) L[i] = float(o); else R[i] = float(o);
            }
            w_ = w_ + 1 >= len ? 0 : w_ + 1;
        }
    }

private:
    double sr_ = 48000, k_ = 0, aLp_ = 0, fb_ = 0, gl_ = 1, gh_ = 1, g_ = 0, mix_ = 0;
    int len_ = 0, w_ = 0, apLen_[2]{8, 8}, apW_[2]{};
    std::vector<float> buf_[2], ap_[2];
    Hilbert hil_[2];
    double d_[2]{}, tgt_[2]{}, inc_[2]{}, ph_[2]{}, lp_[2]{};
    bool on_ = false, fresh_ = true;
};

// ---- GRANULAR TIME: time, size, density, pitch, spray, reverse, feedback, width, mix, freeze -----------------------
class Granular {
public:
    static constexpr int kMaxGrains = 16;
    void prepare(double sr) {
        sr_ = sr; len_ = int(std::ceil(sr * 4)) + 4;
        for (auto& b : buf_) b.assign(size_t(len_), 0.f);
        on_ = false;
        clear();
        static const float defs[10] = {250, 90, 4, 0, 20, 0, 30, 70, 50, 0};
        set(defs, false, false, 120);
    }
    void clear() {
        for (auto& b : buf_) std::fill(b.begin(), b.end(), 0.f);
        for (auto& g : g_) g.on = false;
        w_ = 0; next_ = 0; rng_ = Rng(0x5eed1234u); filled_ = 0;
    }
    void set(const float* v, bool on, bool throwing, double) {
        if (on && !on_) clear();
        on_ = on;
        off_ = clampN(v[0], 0, 2000) / 1000 * sr_;
        size_ = std::max(16.0, std::round(clampN(v[1], 20, 500) / 1000 * sr_));
        dens_ = clampN(v[2], 1, 8);
        rate_ = std::pow(2.0, clampN(v[3], -24, 24) / 12);
        spray_ = clampN(double(v[4]) / 100, 0, 1);
        revP_ = clampN(double(v[5]) / 100, 0, 1);
        fb_ = clampN(double(v[6]) / 100, 0, 0.95);
        width_ = clampN(double(v[7]) / 100, 0, 1);
        mix_ = clampN(double(v[8]) / 100, 0, 1);
        freeze_ = v[9] >= 0.5f || throwing;
        norm_ = 2 / dens_;
    }
    bool on() const { return on_; }
    void process(float* L, float* R, int n) {
        if (!on_) return;
        const int len = len_;
        float* bL = buf_[0].data(); float* bR = buf_[1].data();
        for (int i = 0; i < n; ++i) {
            const double xl = L[i], xr = R[i];
            if (--next_ <= 0) { spawn(); next_ = std::max(1.0, std::round(size_ / dens_)); }
            double wl = 0, wr = 0;
            for (auto& g : g_) {
                if (!g.on) continue;
                const double win = 0.5 - 0.5 * std::cos(kTwoPi * g.age / g.len);
                double p = g.pos;
                if (p < 0) p += len; else if (p >= len) p -= len;
                g.pos = p;
                int i0 = int(std::floor(p)); const double fr = p - i0;
                if (i0 >= len) i0 -= len;
                const int i1 = i0 + 1 >= len ? 0 : i0 + 1;
                wl += (double(bL[i0]) + (double(bL[i1]) - double(bL[i0])) * fr) * win * g.pl;
                wr += (double(bR[i0]) + (double(bR[i1]) - double(bR[i0])) * fr) * win * g.pr;
                g.pos += g.inc;
                if (++g.age >= g.len) g.on = false;
            }
            wl *= norm_; wr *= norm_;
            if (!freeze_) {
                bL[w_] = float(xl + std::tanh(fb_ * wl));
                bR[w_] = float(xr + std::tanh(fb_ * wr));
                w_ = w_ + 1 >= len ? 0 : w_ + 1;
                if (filled_ < len) ++filled_;
            }
            L[i] = float(xl * (1 - mix_) + wl * mix_);
            R[i] = float(xr * (1 - mix_) + wr * mix_);
        }
    }

private:
    struct Grain { bool on = false; double pos = 0, inc = 1, len = 1, age = 0, pl = 1, pr = 1; };
    void spawn() {
        Grain* g = nullptr;
        for (auto& x : g_) if (!x.on) { g = &x; break; }
        const double r1 = rng_.next(), r2 = rng_.next(), r3 = rng_.next();
        if (!g) return;
        const double len = size_; const bool rev = r2 < revP_;
        const double span = len * rate_;
        double off = off_ + spray_ * r1 * std::max(off_, len);
        const double lo = (rev ? 0 : std::max(0.0, span - len)) + 2;
        const double hi = std::min(double(filled_), double(len_)) - (rev ? span : 0) - 4;
        if (hi < lo) return;
        off = clampN(off, lo, hi);
        double pos = w_ - off;
        if (pos < 0) pos += len_;
        double pl, pr;
        bal((r3 * 2 - 1) * width_, pl, pr);
        g->on = true; g->pos = pos; g->inc = rev ? -rate_ : rate_; g->len = len; g->age = 0; g->pl = pl; g->pr = pr;
    }
    double sr_ = 48000, off_ = 0, size_ = 16, dens_ = 4, rate_ = 1, spray_ = 0, revP_ = 0, fb_ = 0, width_ = 0, mix_ = 0, norm_ = 0.5;
    double next_ = 0;
    int len_ = 0, w_ = 0, filled_ = 0;
    bool on_ = false, freeze_ = false;
    std::vector<float> buf_[2];
    std::array<Grain, kMaxGrains> g_{};
    Rng rng_{0x5eed1234u};
};

// ---- RESONANCE CHAOS: freq, chord, reso, chaos, speed, drive, spread, mix ----------------------------------------
class Chaos {
public:
    void prepare(double sr) {
        sr_ = sr; on_ = false;
        clear();
        static const float defs[8] = {220, 2, 70, 40, 30, 20, 60, 50};
        set(defs, false, false, 120);
    }
    void clear() { std::fill(std::begin(ic_), std::end(ic_), 0.0); x_ = 0.1; y_ = 0; z_ = 0; cnt_ = 0; }
    void set(const float* v, bool on, bool throwing, double) {
        static const double chords[7][4] = {{0, 0.1, -0.1, 0.05}, {0, 12, 24, -12}, {0, 7, 12, 19}, {0, 3, 7, 10},
                                            {0, 4, 7, 11},       {0, 5, 7, 12},   {0, 1, 2, 3}};
        if (on && !on_) clear();
        on_ = on;
        base_ = clampN(v[0], 20, 4000);
        semis_ = chords[int(clampN(int(v[1]), 0, 6))];
        kq_ = 1 / (2 * std::pow(100.0, clampN(double(v[2]) / 100, 0, 1)));
        kn_ = std::sqrt(kq_);
        double chaos = clampN(double(v[3]) / 100, 0, 1), speed = clampN(double(v[4]) / 100, 0, 1);
        if (throwing) { chaos = 1; speed = 1; }
        depth_ = chaos * 12;
        dt_ = (0.0002 + speed * speed * 0.012) * (48000 / sr_);
        drive_ = 1 + clampN(double(v[5]) / 100, 0, 1) * 9;
        const double sp = clampN(double(v[6]) / 100, 0, 1);
        static const double pans[4] = {-1, 1, -0.5, 0.5};
        for (int k = 0; k < 4; ++k) bal(pans[k] * sp, pan_[k][0], pan_[k][1]);
        mix_ = clampN(double(v[7]) / 100, 0, 1);
        cnt_ = 0;
    }
    bool on() const { return on_; }
    void process(float* L, float* R, int n) {
        if (!on_) return;
        for (int i = 0; i < n; ++i) {
            const double xl = L[i], xr = R[i];
            if (--cnt_ <= 0) { update(); cnt_ = 32; }
            const double x = std::tanh(drive_ * (xl + xr) * 0.5);
            double sl = 0, sr = 0;
            for (int k = 0; k < 4; ++k) {
                const double a1 = a_[k * 3], a2 = a_[k * 3 + 1], a3 = a_[k * 3 + 2];
                const double c1 = ic_[k * 2], c2 = ic_[k * 2 + 1];
                const double v3 = x - c2, v1 = a1 * c1 + a2 * v3, v2 = c2 + a2 * c1 + a3 * v3;
                ic_[k * 2] = 2 * v1 - c1; ic_[k * 2 + 1] = 2 * v2 - c2;
                const double y = v1 * kn_;
                sl += y * pan_[k][0]; sr += y * pan_[k][1];
            }
            const double wl = std::tanh(sl * 0.5), wr = std::tanh(sr * 0.5);
            L[i] = float(xl * (1 - mix_) + wl * mix_);
            R[i] = float(xr * (1 - mix_) + wr * mix_);
        }
    }

private:
    void update() {
        const double dt = dt_;
        const double dx = 10 * (y_ - x_), dy = x_ * (28 - z_) - y_, dz = x_ * y_ - (8.0 / 3) * z_;
        x_ += dx * dt; y_ += dy * dt; z_ += dz * dt;
        const double m[4] = {clampN(x_ / 20, -1, 1), clampN(y_ / 27, -1, 1), clampN((z_ - 25) / 25, -1, 1), clampN((x_ + y_) / 40, -1, 1)};
        for (int k = 0; k < 4; ++k) {
            const double f = clampN(base_ * std::pow(2.0, (semis_[k] + depth_ * m[k]) / 12), 20, 0.45 * sr_);
            const double g = std::tan(kPi * f / sr_);
            const double a1 = 1 / (1 + g * (g + kq_));
            a_[k * 3] = a1; a_[k * 3 + 1] = g * a1; a_[k * 3 + 2] = g * g * a1;
        }
    }
    double sr_ = 48000, base_ = 220, kq_ = 0.5, kn_ = 0.7, depth_ = 0, dt_ = 0, drive_ = 1, mix_ = 0;
    const double* semis_ = nullptr;
    double pan_[4][2]{};
    double ic_[8]{}, a_[12]{};
    double x_ = 0.1, y_ = 0, z_ = 0;
    int cnt_ = 0;
    bool on_ = false;
};

// ---- PHASE ENTANGLE: stages, rate, depth, center, feedback, entangle, spin, mix -----------------------------------
class Entangle {
public:
    void prepare(double sr) {
        sr_ = sr; on_ = false;
        eA_ = 1 - std::exp(-1 / (0.005 * sr)); eR_ = 1 - std::exp(-1 / (0.2 * sr));
        clear();
        static const float defs[8] = {1, 0.3f, 70, 800, 40, 50, 90, 50};
        set(defs, false, false, 120);
    }
    void clear() {
        for (auto& z : z_) std::fill(std::begin(z), std::end(z), 0.0);
        p_ = 0; last_[0] = last_[1] = 0; env_[0] = env_[1] = 0; co_[0] = co_[1] = 0; cnt_ = 0;
    }
    void set(const float* v, bool on, bool throwing, double) {
        static const int stages[4] = {4, 6, 8, 12};
        if (on && !on_) clear();
        on_ = on;
        nst_ = stages[int(clampN(int(v[0]), 0, 3))];
        double rate = clampN(v[1], 0.01, 20), depth = clampN(double(v[2]) / 100, 0, 1);
        if (throwing) { rate *= 4; depth = 1; }
        inc_ = rate / sr_; depth_ = depth;
        center_ = clampN(v[3], 50, 8000);
        fb_ = clampN(double(v[4]) / 100, -0.95, 0.95);
        wg_ = 1 - 0.5 * std::fabs(fb_);
        e_ = clampN(double(v[5]) / 100, 0, 1);
        spin_ = clampN(v[6], 0, 180) / 360;
        mix_ = clampN(double(v[7]) / 100, 0, 1);
        cnt_ = 0;
    }
    bool on() const { return on_; }
    void process(float* L, float* R, int n) {
        if (!on_) return;
        for (int i = 0; i < n; ++i) {
            const double xs[2] = {L[i], R[i]};
            p_ += inc_;
            if (p_ >= 1) p_ -= 1;
            if (--cnt_ <= 0) {
                cnt_ = 8;
                for (int ch = 0; ch < 2; ++ch) {
                    const double lfo = std::sin(kTwoPi * (p_ + ch * spin_));
                    const double f = clampN(center_ * std::pow(2.0, depth_ * 2.5 * lfo + e_ * 2 * (env_[1 - ch] - env_[ch])), 20, 0.45 * sr_);
                    const double t = std::tan(kPi * f / sr_);
                    co_[ch] = (t - 1) / (t + 1);
                }
            }
            const double l0 = last_[0], l1 = last_[1];
            for (int ch = 0; ch < 2; ++ch) {
                const double x = xs[ch];
                const double own = ch == 0 ? l0 : l1, other = ch == 0 ? l1 : l0;
                double y = x + fb_ * ((1 - e_) * own + e_ * other);
                double* z = z_[ch]; const double a = co_[ch];
                for (int s = 0; s < nst_; ++s) { const double o = a * y + z[s]; z[s] = y - a * o; y = o; }
                last_[ch] = y;
                y = std::tanh(y * wg_);
                const double ay = std::fabs(y), ev = env_[ch];
                env_[ch] = ev + (ay - ev) * (ay > ev ? eA_ : eR_);
                const double o = x * (1 - mix_) + y * mix_;
                if (ch == 0) L[i] = float(o); else R[i] = float(o);
            }
        }
    }

private:
    double sr_ = 48000, eA_ = 0, eR_ = 0, inc_ = 0, depth_ = 0, center_ = 800, fb_ = 0, wg_ = 1, e_ = 0, spin_ = 0, mix_ = 0;
    double z_[2][12]{}, p_ = 0, last_[2]{}, env_[2]{}, co_[2]{};
    int nst_ = 6, cnt_ = 0;
    bool on_ = false;
};

}  // namespace maxdesk::fx::nova
