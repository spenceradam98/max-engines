// MaxDesk core — the MAX Tracker FX chain as per-sample DSP (see fx.hpp).
//
// Each WebAudio node of the tracker's graph has a counterpart here: BiquadFilterNode uses the Web Audio spec
// formulas (low / high-pass Q in dB, shelves with S = 1), WaveShaperNode is the same curve evaluated directly with
// the input clamped to ±1 (the table's ends), DelayNode is a linearly interpolated line, ConvolverNode is a
// uniformly partitioned FFT convolver with the spec's normalisation, StereoPannerNode is the spec's equal-power
// law, and AudioParam.setTargetAtTime is a one-pole smoother. Two deliberate differences: DRIVE at 0 and the strip
// filter fully open are exact bypasses (the tracker's curve still bends peaks at 0), and the master width matrix
// halves its mid / side sum (the tracker's adds 6 dB, which its 0.7 master gain hid).
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstring>
#include <initializer_list>
#include <map>
#include <mutex>
#include <random>

#include "maxdesk/fft.hpp"
#include "maxdesk/fx.hpp"
#include "fx_nova.hpp"
#include "fx_pedal.hpp"

namespace maxdesk::fx {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2 * kPi;

inline float clamp1(float x) { return x < -1.f ? -1.f : x > 1.f ? 1.f : x; }
inline float dbGain(float db) { return std::pow(10.f, db / 20.f); }

// AudioParam.setTargetAtTime: v → target with time constant tc.
struct Smooth {
    float v = 0, t = 0, c = 0;
    void setTc(double tc, double sr) { c = tc <= 0 ? 0.f : float(std::exp(-1.0 / (tc * sr))); }
    void snap(float x) { v = t = x; }
    inline float next() { v = t + c * (v - t); if (std::fabs(v - t) < 1e-7f) v = t; return v; }
    bool settled() const { return v == t; }
};

struct Biquad {
    enum Type { LP, HP, Peak, LowShelf, HighShelf, LPLin };
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    double z1[2]{}, z2[2]{};
    void reset() { z1[0] = z1[1] = z2[0] = z2[1] = 0; }
    void set(Type type, double f, double q, double gainDb, double sr) {
        const double nyq = sr / 2;
        f = std::max(1.0, std::min(f, nyq * 0.999));
        const double w0 = kTwoPi * f / sr, cw = std::cos(w0), sw = std::sin(w0);
        double B0, B1, B2, A0, A1, A2;
        if (type == LP || type == HP || type == LPLin) {
            const double qq = type == LPLin ? q : std::pow(10.0, q / 20.0);
            const double alpha = sw / (2 * std::max(1e-4, qq));
            if (type == HP) { B0 = (1 + cw) / 2; B1 = -(1 + cw); B2 = (1 + cw) / 2; }
            else { B0 = (1 - cw) / 2; B1 = 1 - cw; B2 = (1 - cw) / 2; }
            A0 = 1 + alpha; A1 = -2 * cw; A2 = 1 - alpha;
        } else if (type == Peak) {
            const double A = std::pow(10.0, gainDb / 40), alpha = sw / (2 * std::max(1e-4, q));
            B0 = 1 + alpha * A; B1 = -2 * cw; B2 = 1 - alpha * A;
            A0 = 1 + alpha / A; A1 = -2 * cw; A2 = 1 - alpha / A;
        } else {
            const double A = std::pow(10.0, gainDb / 40), alpha = sw / 2 * std::sqrt(2.0), k = 2 * alpha * std::sqrt(A);
            if (type == LowShelf) {
                B0 = A * ((A + 1) - (A - 1) * cw + k); B1 = 2 * A * ((A - 1) - (A + 1) * cw); B2 = A * ((A + 1) - (A - 1) * cw - k);
                A0 = (A + 1) + (A - 1) * cw + k; A1 = -2 * ((A - 1) + (A + 1) * cw); A2 = (A + 1) + (A - 1) * cw - k;
            } else {
                B0 = A * ((A + 1) + (A - 1) * cw + k); B1 = -2 * A * ((A - 1) + (A + 1) * cw); B2 = A * ((A + 1) + (A - 1) * cw - k);
                A0 = (A + 1) - (A - 1) * cw + k; A1 = 2 * ((A - 1) - (A + 1) * cw); A2 = (A + 1) - (A - 1) * cw - k;
            }
        }
        b0 = B0 / A0; b1 = B1 / A0; b2 = B2 / A0; a1 = A1 / A0; a2 = A2 / A0;
    }
    inline float tick(float x, int ch) {
        const double y = b0 * x + z1[ch];
        z1[ch] = b1 * x - a1 * y + z2[ch];
        z2[ch] = b2 * x - a2 * y;
        return float(y);
    }
};

// A biquad whose frequency / Q / gain glide (setTargetAtTime), recomputed every 16 samples while moving.
struct SmBiquad {
    Biquad bq;
    Biquad::Type type = Biquad::LP;
    Smooth f, q, g;
    double sr = 48000;
    float lf = -1, lq = -1, lg = -1;
    int cnt = 0;
    void init(Biquad::Type t, float freq, float qv, float gain, double tc, double rate) {
        type = t; sr = rate;
        f.setTc(tc, sr); q.setTc(tc, sr); g.setTc(tc, sr);
        f.snap(freq); q.snap(qv); g.snap(gain);
        refresh();
        bq.reset();
    }
    void target(float freq, float qv, float gain) { f.t = freq; q.t = qv; g.t = gain; }
    void refresh() { lf = f.v; lq = q.v; lg = g.v; bq.set(type, lf, lq, lg, sr); }
    inline void step() {
        f.next(); q.next(); g.next();
        if (--cnt <= 0) { cnt = 16; if (f.v != lf || q.v != lq || g.v != lg) refresh(); }
    }
    inline float tick(float x, int ch) { return bq.tick(x, ch); }
};

inline void snapTo(std::initializer_list<Smooth*> l) { for (auto* x : l) x->snap(x->t); }
inline void snapTo(std::initializer_list<SmBiquad*> l) { for (auto* b : l) { b->f.snap(b->f.t); b->q.snap(b->q.t); b->g.snap(b->g.t); b->refresh(); } }

// Zero-stuffing oversampler with 8th-order Butterworth image / anti-alias filters (WaveShaper oversample).
struct Oversampler {
    int factor = 1;
    Biquad up[4], down[4];
    void prepare(int os, double sr) {
        factor = os;
        static const double qs[4] = {0.5098, 0.6013, 0.9000, 2.5629};
        for (int i = 0; i < 4; ++i) {
            up[i].set(Biquad::LPLin, sr * 0.45, qs[i], 0, sr * os);
            down[i].set(Biquad::LPLin, sr * 0.45, qs[i], 0, sr * os);
            up[i].reset(); down[i].reset();
        }
    }
    template <typename F>
    inline float process(float x, int ch, F&& shape) {
        if (factor <= 1) return shape(x);
        float y = 0;
        for (int j = 0; j < factor; ++j) {
            float u = j == 0 ? x * factor : 0.f;
            for (auto& b : up) u = b.tick(u, ch);
            float s = shape(u);
            for (auto& b : down) s = b.tick(s, ch);
            y = s;
        }
        return y;
    }
};

struct DelayLine {
    std::vector<float> buf[2];
    int mask = 0, w = 0;
    void prepare(double maxSeconds, double sr) {
        const size_t n = nextPow2(size_t(maxSeconds * sr) + 8);
        buf[0].assign(n, 0.f); buf[1].assign(n, 0.f);
        mask = int(n) - 1; w = 0;
    }
    void clear() { std::fill(buf[0].begin(), buf[0].end(), 0.f); std::fill(buf[1].begin(), buf[1].end(), 0.f); }
    inline void write(float l, float r) { buf[0][w] = l; buf[1][w] = r; w = (w + 1) & mask; }
    inline void write1(float x) { buf[0][w] = x; w = (w + 1) & mask; }
    // `d` samples ago (≥ 1, the newest written sample is 1 ago).
    inline float read(int ch, double d) const {
        d = std::max(1.0, std::min(d, double(mask - 2)));
        const int i = int(d);
        const float fr = float(d - i);
        const float a = buf[ch][(w - i) & mask], b = buf[ch][(w - i - 1) & mask];
        return a + (b - a) * fr;
    }
};

struct Lfo {
    double ph = 0;
    inline void advance(double hz, double sr) { ph += hz / sr; if (ph >= 1) ph -= std::floor(ph); }
    float sine() const { return float(std::sin(kTwoPi * ph)); }
    float tri() const { return float(ph < 0.25 ? 4 * ph : ph < 0.75 ? 2 - 4 * ph : 4 * ph - 4); }
};

// ---- shared tables (noise, impulse responses), built once per sample rate --------------------------------------
std::mutex& tableMutex() { static std::mutex m; return m; }

// The tracker's noiseBuffer(): smoothed white noise, two seconds, looped.
std::shared_ptr<const std::vector<float>> noiseTable(double sr) {
    static std::map<int, std::shared_ptr<const std::vector<float>>> cache;
    std::lock_guard<std::mutex> lk(tableMutex());
    auto& slot = cache[int(sr)];
    if (!slot) {
        std::mt19937 rng(77);
        std::uniform_real_distribution<float> u(-1.f, 1.f);
        auto v = std::make_shared<std::vector<float>>(size_t(sr * 2));
        float last = 0;
        for (auto& x : *v) { last = last * 0.6f + u(rng) * 0.4f; x = last; }
        slot = v;
    }
    return slot;
}

struct NoiseReader {
    std::shared_ptr<const std::vector<float>> table;
    size_t pos = 0;
    void prepare(double sr, size_t offset) { table = noiseTable(sr); pos = offset % table->size(); }
    inline float next() { const float x = (*table)[pos]; if (++pos >= table->size()) pos = 0; return x; }
};

constexpr int kConvBlock = 512;

struct ConvIr {
    int B = kConvBlock, P = 0;
    std::vector<std::complex<float>> H[2];  // P partitions × (B + 1) bins
};

// ConvolverNode with normalize = true (Web Audio spec: GainCalibration 0.00125 at 44.1 kHz, MinPower 0.000125).
std::shared_ptr<const ConvIr> makeIr(const std::vector<float>& c0, const std::vector<float>& c1, double sr) {
    auto ir = std::make_shared<ConvIr>();
    const int B = ir->B, N = 2 * B;
    const size_t len = c0.size();
    double power = 0;
    for (size_t i = 0; i < len; ++i) power += double(c0[i]) * c0[i] + double(c1[i]) * c1[i];
    power = std::sqrt(power / (2.0 * len));
    power = std::max(power, 0.000125);
    const float scale = float(1.0 / power * 0.00125 * 44100.0 / sr);
    ir->P = int((len + B - 1) / B);
    Fft fft{size_t(N)};
    std::vector<std::complex<float>> buf(N);
    for (int ch = 0; ch < 2; ++ch) {
        const auto& src = ch == 0 ? c0 : c1;
        ir->H[ch].resize(size_t(ir->P) * (B + 1));
        for (int p = 0; p < ir->P; ++p) {
            for (int n = 0; n < N; ++n) {
                const size_t i = size_t(p) * B + n;
                buf[n] = {n < B && i < len ? src[i] * scale : 0.f, 0.f};
            }
            fft.forward(buf);
            std::copy(buf.begin(), buf.begin() + B + 1, ir->H[ch].begin() + size_t(p) * (B + 1));
        }
    }
    return ir;
}

// The tracker's makeReverbIR(1.6, 2.5): noise under a (1 - t)^2.5 decay, independent per channel.
std::shared_ptr<const ConvIr> reverbIr(double sr) {
    static std::map<int, std::shared_ptr<const ConvIr>> cache;
    {
        std::lock_guard<std::mutex> lk(tableMutex());
        if (auto it = cache.find(int(sr)); it != cache.end()) return it->second;
    }
    std::mt19937 rng(1601);
    std::uniform_real_distribution<float> u(-1.f, 1.f);
    const size_t len = size_t(sr * 1.6);
    std::vector<float> ch[2];
    for (auto& c : ch) {
        c.resize(len);
        for (size_t i = 0; i < len; ++i) c[i] = u(rng) * float(std::pow(1.0 - double(i) / len, 2.5));
    }
    auto ir = makeIr(ch[0], ch[1], sr);
    std::lock_guard<std::mutex> lk(tableMutex());
    return cache.emplace(int(sr), ir).first->second;
}

// SPACE ECHO's springIR(2.4): decaying noise through a short comb, a slightly different comb per side.
std::shared_ptr<const ConvIr> springIr(double sr) {
    static std::map<int, std::shared_ptr<const ConvIr>> cache;
    {
        std::lock_guard<std::mutex> lk(tableMutex());
        if (auto it = cache.find(int(sr)); it != cache.end()) return it->second;
    }
    std::mt19937 rng(2402);
    std::uniform_real_distribution<float> u(-1.f, 1.f);
    const size_t len = size_t(sr * 2.4);
    std::vector<float> ch[2];
    for (int c = 0; c < 2; ++c) {
        auto& d = ch[c];
        d.resize(len);
        const size_t comb = size_t(sr * (0.029 + c * 0.0037));
        for (size_t i = 0; i < len; ++i) {
            const double t = double(i) / sr;
            d[i] = float(u(rng) * std::exp(-t * 2.6) * 0.5 + (i >= comb ? d[i - comb] * 0.55 : 0.0));
        }
        for (auto& x : d) x *= 0.6f;
    }
    auto ir = makeIr(ch[0], ch[1], sr);
    std::lock_guard<std::mutex> lk(tableMutex());
    return cache.emplace(int(sr), ir).first->second;
}

// Uniformly partitioned overlap-save convolver, both channels packed into one complex FFT. Latency: one block.
// It stops computing once its input has been silent for longer than the impulse response.
class Convolver {
public:
    void prepare(std::shared_ptr<const ConvIr> ir) {
        ir_ = std::move(ir);
        B_ = ir_->B; P_ = ir_->P;
        const int N = 2 * B_;
        fft_ = std::make_unique<Fft>(size_t(N));
        in_[0].assign(N, 0.f); in_[1].assign(N, 0.f);
        out_[0].assign(B_, 0.f); out_[1].assign(B_, 0.f);
        fdl_[0].assign(size_t(P_) * (B_ + 1), {});
        fdl_[1].assign(size_t(P_) * (B_ + 1), {});
        work_.assign(N, {});
        acc_[0].assign(B_ + 1, {}); acc_[1].assign(B_ + 1, {});
        pos_ = 0; slot_ = 0; silentBlocks_ = P_ + 2; idle_ = true;
    }
    void reset() { if (ir_) prepare(ir_); }
    bool idle() const { return idle_ && silentBlocks_ > P_ + 1; }
    inline void process(float l, float r, float& ol, float& orr) {
        in_[0][B_ + pos_] = l; in_[1][B_ + pos_] = r;
        ol = out_[0][pos_]; orr = out_[1][pos_];
        if (++pos_ == B_) { block(); pos_ = 0; }
    }

private:
    void block() {
        const int N = 2 * B_;
        bool silent = true;
        for (int n = B_; n < N && silent; ++n) silent = std::fabs(in_[0][n]) < 1e-8f && std::fabs(in_[1][n]) < 1e-8f;
        if (silent) {
            if (++silentBlocks_ > P_ + 1) {
                if (!idle_) {
                    for (auto& f : fdl_) std::fill(f.begin(), f.end(), std::complex<float>{});
                    idle_ = true;
                }
                std::fill(out_[0].begin(), out_[0].end(), 0.f); std::fill(out_[1].begin(), out_[1].end(), 0.f);
                shift();
                return;
            }
        } else {
            silentBlocks_ = 0; idle_ = false;
        }
        for (int n = 0; n < N; ++n) work_[n] = {in_[0][n], in_[1][n]};
        fft_->forward(work_);
        std::complex<float>* XL = &fdl_[0][size_t(slot_) * (B_ + 1)];
        std::complex<float>* XR = &fdl_[1][size_t(slot_) * (B_ + 1)];
        for (int k = 0; k <= B_; ++k) {
            const std::complex<float> z = work_[k], zc = std::conj(work_[(N - k) % N]);
            XL[k] = 0.5f * (z + zc);
            const std::complex<float> d = z - zc;
            XR[k] = {0.5f * d.imag(), -0.5f * d.real()};  // d / 2i
        }
        for (int ch = 0; ch < 2; ++ch) {
            float* acc = reinterpret_cast<float*>(acc_[ch].data());
            std::fill(acc, acc + 2 * (B_ + 1), 0.f);
            for (int p = 0; p < P_; ++p) {
                const int s = (slot_ - p + P_) % P_;
                const float* x = reinterpret_cast<const float*>(&fdl_[ch][size_t(s) * (B_ + 1)]);
                const float* h = reinterpret_cast<const float*>(&ir_->H[ch][size_t(p) * (B_ + 1)]);
                for (int k = 0; k <= B_; ++k) {
                    const float xr = x[2 * k], xi = x[2 * k + 1], hr = h[2 * k], hi = h[2 * k + 1];
                    acc[2 * k] += xr * hr - xi * hi;
                    acc[2 * k + 1] += xr * hi + xi * hr;
                }
            }
        }
        // W = YL + i·YR over the full spectrum, inverse by conjugation: x = conj(FFT(conj(W))) / N.
        for (int k = 0; k <= B_; ++k) {
            const auto yl = acc_[0][k], yr = acc_[1][k];
            work_[k] = std::conj(std::complex<float>(yl.real() - yr.imag(), yl.imag() + yr.real()));
        }
        for (int k = B_ + 1; k < N; ++k) {
            const auto yl = std::conj(acc_[0][N - k]), yr = std::conj(acc_[1][N - k]);
            work_[k] = std::conj(std::complex<float>(yl.real() - yr.imag(), yl.imag() + yr.real()));
        }
        fft_->forward(work_);
        const float inv = 1.f / N;
        for (int n = 0; n < B_; ++n) {
            const auto y = std::conj(work_[B_ + n]);
            out_[0][n] = y.real() * inv;
            out_[1][n] = y.imag() * inv;
        }
        slot_ = (slot_ + 1) % P_;
        shift();
    }
    void shift() {
        for (int c = 0; c < 2; ++c) std::copy(in_[c].begin() + B_, in_[c].end(), in_[c].begin());
    }

    std::shared_ptr<const ConvIr> ir_;
    std::unique_ptr<Fft> fft_;
    int B_ = kConvBlock, P_ = 1, pos_ = 0, slot_ = 0, silentBlocks_ = 0;
    bool idle_ = true;
    std::vector<float> in_[2], out_[2];
    std::vector<std::complex<float>> fdl_[2], work_, acc_[2];
};

// Web Audio StereoPannerNode, stereo input.
inline void stereoPan(float pan, float& l, float& r) {
    if (pan <= 0) {
        const double x = (pan + 1) * kPi / 2;
        const float gl = float(std::cos(x)), gr = float(std::sin(x));
        l = l + r * gl;
        r = r * gr;
    } else {
        const double x = pan * kPi / 2;
        const float gl = float(std::cos(x)), gr = float(std::sin(x));
        r = r + l * gr;
        l = l * gl;
    }
}

// ---- curves (fxModules.js / masterFx.js / audioEngine.js) -------------------------------------------------------
inline float softCurve(float x, float k, float makeup) { return std::tanh(clamp1(x) * k) / k * makeup; }
inline float driveCurve(float x, float amount) { return std::tanh(clamp1(x) * (1 + amount * 30)); }

// ================================================================================================================
// Inserts
// ================================================================================================================
struct Module {
    virtual ~Module() = default;
    virtual void prepare(double sr) = 0;
    virtual void apply(const BlockValues& v, double bpm, bool throwing) = 0;
    virtual void process(float* L, float* R, int n) = 0;
    virtual bool idle() const = 0;
    virtual void reset() = 0;
    /// Jumps every glide to its target (a strip prepared with a config starts there).
    virtual void snap() {}
};

// ---- FILTER: exact port of filterModels.js DSP_SOURCE + its worklet loop ---------------------------------------
class VcfModule : public Module {
public:
    std::atomic<int>* pingCounter = nullptr;

    void prepare(double sr) override {
        sr_ = sr;
        cut_.setTc(0.01, sr);
        gate_.setTc(0.005, sr);
        mix_.setTc(0.01, sr);
        reset();
    }
    void snap() override { snapTo({&cut_, &gate_, &mix_}); fc_ = cut_.t; }
    void reset() override {
        for (auto& s : st_) s = State{};
        phase_ = 0; fc_ = cut_.t > 0 ? cut_.t : 2000;
        gate_.snap(on_ ? 1.f : 0.f);
    }
    void apply(const BlockValues& b, double, bool throwing) override {
        const bool on = b.on || throwing;
        if (on && !on_ && gate_.v == 0) {  // a filter switched in starts from its knob, not from a stale sweep
            for (auto& s : st_) s = State{};
            fc_ = b.v[1];
            cut_.snap(b.v[1]);
        }
        on_ = on;
        gate_.t = on ? 1.f : 0.f;
        m_ = std::max(0, std::min(5, int(b.v[0])));
        cut_.t = b.v[1];
        r_ = b.v[2]; drive_ = b.v[3]; morph_ = b.v[4]; env_ = b.v[5];
        lfoRate_ = b.v[6]; lfoDepth_ = b.v[7]; strike_ = b.v[8]; decay_ = b.v[9];
        mix_.t = b.v[10];
    }
    bool idle() const override { return !on_ && gate_.v == 0; }
    void process(float* L, float* R, int n) override {
        if (idle()) return;
        const double fs = sr_;
        static const int nModesTab[6] = {2, 2, 2, 2, 4, 3};
        const int nModes = nModesTab[m_];
        const int mode = std::min(nModes - 1, int(std::floor(morph_ * nModes * 0.9999)));
        const double lfoInc = kTwoPi * lfoRate_ / fs;
        const double fall = std::exp(-1 / (std::max(0.005, double(decay_)) * fs));
        const double rise = std::exp(-1 / (0.003 * fs));
        const double envFall = std::exp(-1 / (0.08 * fs));
        bool ping = false;
        if (pingCounter) {
            const int p = pingCounter->load(std::memory_order_relaxed);
            ping = p != lastPing_;
            lastPing_ = p;
        }
        for (int i = 0; i < n; ++i) {
            if (ping && i == 0)
                for (auto& s : st_) s.target = std::min(1.0, s.vac + strike_);
            phase_ += lfoInc;
            if (phase_ > 6.283185307) phase_ -= 6.283185307;
            const double base = cut_.next();
            fc_ += (base - fc_) * 0.002;
            const float g = gate_.next(), mix = mix_.next();
            float* io[2] = {L + i, R + i};
            for (int c = 0; c < 2; ++c) {
                const double x = *io[c];
                State& s = st_[c];
                const double a = std::fabs(x);
                s.env = a > s.env ? a : s.env * envFall + a * (1 - envFall);
                double fc = fc_ * std::pow(2.0, lfoDepth_ * 3 * std::sin(phase_) + env_ * 5 * std::min(1.0, s.env * 2));
                if (fc > fs * 0.45) fc = fs * 0.45;
                if (fc < 10) fc = 10;
                if (m_ == 5) {
                    const double floor = std::log(fc_ / 20) / std::log(1000.0) * 0.6;
                    s.target = std::max(floor, s.target * fall);
                    const double coef = s.target > s.vac ? rise : fall;
                    s.vac = s.target + (s.vac - s.target) * coef;
                    fc = 20000;
                }
                double y = tick(s, m_, x, fc, fs, r_, drive_, mode, morph_);
                if (!(y == y) || y > 8 || y < -8) { std::fill(std::begin(s.s), std::end(s.s), 0.0); y = 0; }
                const double wet = x * (1 - mix) + y * mix;
                *io[c] = float(x + (wet - x) * g);
            }
        }
    }

private:
    struct State { double s[8]{}; double vac = 0, env = 0, target = 0; };
    static inline double TANH(double x) {
        if (x > 4) return 1;
        if (x < -4) return -1;
        const double x2 = x * x;
        return x * (27 + x2) / (27 + 9 * x2);
    }
    static double tick(State& st, int m, double x, double fc, double fs, double r, double drive, int mode, double morph) {
        double* s = st.s;
        const double pre = 1 + drive * 6;
        if (m == 0 || m == 1 || m == 4) {
            const double g = 1 - std::exp(-2 * kPi * std::min(fc, fs * 0.45) / (2 * fs));
            double out = 0;
            for (int o = 0; o < 2; ++o) {
                if (m == 0) {
                    const double k = r * 4.7;
                    const double u = TANH(x * pre - k * s[3]);
                    s[0] += g * (u - TANH(s[0]));
                    s[1] += g * (TANH(s[0]) - TANH(s[1]));
                    s[2] += g * (TANH(s[1]) - TANH(s[2]));
                    s[3] += g * (TANH(s[2]) - TANH(s[3]));
                    out = (mode > 0 ? s[1] : s[3]) * (1 + r * 0.8);
                } else if (m == 1) {
                    const double k = r * 18;
                    const double u = TANH(x * pre - k * s[3]);
                    const double t1 = TANH(s[0]), t2 = TANH(s[1]), t3 = TANH(s[2]), t4 = TANH(s[3]);
                    s[0] += g * (u - t1 - 0.5 * (t1 - t2));
                    s[1] += g * 0.5 * ((t1 - t2) - (t2 - t3));
                    s[2] += g * 0.5 * ((t2 - t3) - (t3 - t4));
                    s[3] += g * 0.5 * (t3 - t4);
                    out = (mode > 0 ? s[3] : s[2]) * (1.6 + r * 1.2);
                } else {
                    const double k = r * 4.7;
                    const double u = x * pre - k * TANH(s[3]);
                    s[0] += g * (TANH(u) - s[0]);
                    s[1] += g * (TANH(s[0]) - s[1]);
                    s[2] += g * (TANH(s[1]) - s[2]);
                    s[3] += g * (TANH(s[2]) - s[3]);
                    const double lp4 = s[3], lp2 = s[1], bp = 2 * (s[1] - s[2]), hp = u - 4 * s[0] + 6 * s[1] - 4 * s[2] + s[3];
                    out = (mode == 0 ? lp4 : mode == 1 ? lp2 : mode == 2 ? bp : hp * 0.5) * (1 + r * 0.7);
                }
            }
            return out / pre * (1 + drive * 1.5);
        }
        if (m == 2) {
            const double g = std::tan(kPi * std::min(fc, fs * 0.45) / fs);
            const double R = 1 - r * 0.97;
            const double v = TANH(x * pre * 0.7) / 0.7;
            const double hp = (v - (2 * R + g) * s[0] - s[1]) / (1 + 2 * R * g + g * g);
            const double bp = g * hp + s[0];
            const double lp = g * bp + s[1];
            s[0] = TANH(g * hp + bp);
            s[1] = g * bp + lp;
            if (morph > 0.92) return bp * 2 * R * (1 + drive);
            const double t = morph / 0.92;
            const double y = t < 0.5 ? lp * (1 - t * 2) + (lp + hp) * t * 2 : (lp + hp) * (2 - t * 2) + hp * (t * 2 - 1);
            return y / pre * (1 + drive);
        }
        if (m == 3) {
            const double g = std::tan(kPi * std::min(fc, fs * 0.45) / fs);
            const double G = g / (1 + g);
            const double K = 0.01 + r * 2.04;
            const double v1 = (x * pre - s[0]) * G; const double y1 = v1 + s[0]; s[0] = y1 + v1;
            const double S35 = s[1] * ((K - K * G) / (1 + g)) + s[2] * (-1 / (1 + g));
            const double alpha0 = 1 / (1 - K * G + K * G * G);
            const double u = TANH(alpha0 * (y1 + S35));
            const double v2 = (u - s[1]) * G; const double y2 = v2 + s[1]; s[1] = y2 + v2;
            const double y = K * y2;
            const double v3 = (y - s[2]) * G; const double y3 = v3 + s[2]; s[2] = y3 + v3;
            const double lpOut = y / K;
            return (mode > 0 ? (x * pre - lpOut) : lpOut) / pre * (1 + drive * 2);
        }
        const double lvl = st.vac;
        const double cutoff = std::min(fs * 0.45, 20 * std::pow(fc / 20, 0.15 + 0.85 * lvl));
        const double g = std::tan(kPi * cutoff / fs);
        const double R = 1 - r * 0.8;
        const double hp = (x - (2 * R + g) * s[0] - s[1]) / (1 + 2 * R * g + g * g);
        const double bp = g * hp + s[0];
        const double lp = g * bp + s[1];
        s[0] = g * hp + bp; s[1] = g * bp + lp;
        const double amp = std::pow(lvl, 1.4);
        if (mode == 0) return lp;
        if (mode == 2) return x * amp;
        return lp * amp;
    }

    double sr_ = 48000;
    State st_[2];
    double phase_ = 0, fc_ = 2000;
    Smooth cut_, gate_, mix_;
    bool on_ = false;
    int m_ = 0, lastPing_ = 0;
    float r_ = 0.2f, drive_ = 0.1f, morph_ = 0, env_ = 0, lfoRate_ = 1, lfoDepth_ = 0, strike_ = 0.8f, decay_ = 0.4f;
};

// ---- ANALOG DRIVE ---------------------------------------------------------------------------------------------
class ADriveModule : public Module {
public:
    void prepare(double sr) override {
        sr_ = sr;
        os_.prepare(4, sr);
        wet_.setTc(0.01, sr); dry_.setTc(0.01, sr); lvl_.setTc(0.03, sr);
        hp_.init(Biquad::HP, 60, 1, 0, 0.03, sr);
        tone_.init(Biquad::LP, 5200, 0.6f, 0, 0.03, sr);
        wet_.snap(0); dry_.snap(1);
    }
    void snap() override { snapTo({&wet_, &dry_, &lvl_}); snapTo({&hp_, &tone_}); }
    void reset() override { hp_.bq.reset(); tone_.bq.reset(); os_.prepare(4, sr_); }
    void apply(const BlockValues& b, double, bool throwing) override {
        const bool on = b.on || throwing;
        const float mix = throwing ? 1.f : b.v[5] / 100;
        on_ = on;
        wet_.t = on ? mix : 0.f;
        dry_.t = on ? 1 - mix : 1.f;
        const float amt = throwing ? std::max(0.8f, b.v[1] / 100) : b.v[1] / 100;
        mode_ = int(b.v[0]);
        k_ = 1 + amt * (mode_ == 3 ? 60 : mode_ == 1 ? 24 : 12);
        bias_ = b.v[2] / 100 * 0.4f;
        off_ = f(0);
        norm_ = std::max({std::fabs(f(1) - off_), std::fabs(f(-1) - off_), 1e-3f});
        hp_.target(b.v[4], 1, 0);
        tone_.target(b.v[3], 0.6f, 0);
        lvl_.t = dbGain(b.v[6]);
    }
    bool idle() const override { return !on_ && wet_.v == 0 && dry_.v == 1; }
    void process(float* L, float* R, int n) override {
        if (idle()) return;
        auto shape = [this](float x) { return (f(clamp1(x)) - off_) / norm_; };
        for (int i = 0; i < n; ++i) {
            const float w = wet_.next(), d = dry_.next(), lv = lvl_.next();
            hp_.step(); tone_.step();
            float* io[2] = {L + i, R + i};
            for (int c = 0; c < 2; ++c) {
                const float x = *io[c];
                float y = 0;
                if (w > 0) y = tone_.tick(os_.process(hp_.tick(x, c), c, shape), c) * lv;
                *io[c] = x * d + y * w;
            }
        }
    }

private:
    float f(float x) const {
        const float y = x * k_ + bias_;
        switch (mode_) {
            case 2: return y >= 0 ? 1 - std::exp(-y) : -(1 - std::exp(y * 0.7f)) / 0.7f * 0.8f;
            case 1: return std::max(-1.f, std::min(1.f, (y / (1 + std::fabs(y))) * 1.4f));
            case 3: return std::tanh(y * 1.5f) * 0.9f + (y > 0 ? 0.1f : y < 0 ? -0.1f : 0.f);
            default: return std::tanh(y);
        }
    }
    double sr_ = 48000;
    Oversampler os_;
    SmBiquad hp_, tone_;
    Smooth wet_, dry_, lvl_;
    bool on_ = false;
    int mode_ = 0;
    float k_ = 1, bias_ = 0, off_ = 0, norm_ = 1;
};

// ---- TAPE SATURATION ------------------------------------------------------------------------------------------
class TapeModule : public Module {
public:
    void prepare(double sr) override {
        sr_ = sr;
        os_.prepare(4, sr);
        wet_.setTc(0.01, sr); dry_.setTc(0.01, sr); lvl_.setTc(0.03, sr); hiss_.setTc(0.01, sr);
        wowG_.setTc(0.03, sr); flG_.setTc(0.03, sr);
        bump_.init(Biquad::Peak, 50, 1.1f, 2, 0.03, sr);
        hf_.init(Biquad::LP, 15000, 0.5f, 0, 0.03, sr);
        biasEq_.init(Biquad::HighShelf, 6000, 1, 0, 0.03, sr);
        hissHp_.set(Biquad::HP, 2500, 1, 0, sr);
        line_.prepare(0.05, sr);
        noise_.prepare(sr, size_t(sr * 0.7));
        wet_.snap(0); dry_.snap(1); hiss_.snap(0);
    }
    void snap() override { snapTo({&wet_, &dry_, &lvl_, &hiss_, &wowG_, &flG_}); snapTo({&bump_, &hf_, &biasEq_}); }
    void reset() override { line_.clear(); bump_.bq.reset(); hf_.bq.reset(); biasEq_.bq.reset(); hissHp_.reset(); }
    void apply(const BlockValues& b, double, bool throwing) override {
        const bool on = b.on || throwing;
        on_ = on;
        const float mix = throwing ? 1.f : b.v[7] / 100;
        wet_.t = on ? mix : 0.f;
        dry_.t = on ? 1 - mix : 1.f;
        hiss_.t = on ? b.v[6] / 100 * 0.01f : 0.f;
        const float amt = throwing ? std::max(0.85f, b.v[1] / 100) : b.v[1] / 100;
        k_ = 1 + amt * 6;
        sq_ = 0.3f + b.v[2] / 100 * 1.7f;
        const float bias = b.v[3] / 100;
        asym_ = (0.5f - bias) * 0.25f;
        norm_ = std::tanh(k_ * sq_);
        static const float bumpHz[3] = {70, 50, 35}, bumpDb[3] = {3, 2, 1.2f}, hfHz[3] = {9000, 15000, 20000};
        const int sp = std::max(0, std::min(2, int(b.v[0])));
        bump_.target(bumpHz[sp], 1.1f, bumpDb[sp]);
        hf_.target(hfHz[sp], 0.5f, 0);
        biasEq_.target(6000, 1, (0.5f - bias) * 8);
        wowG_.t = b.v[4] / 100 * 0.002f;
        flG_.t = b.v[5] / 100 * 0.0003f;
        lvl_.t = dbGain(b.v[8]);
    }
    bool idle() const override { return !on_ && wet_.v == 0 && dry_.v == 1; }
    void process(float* L, float* R, int n) override {
        if (idle()) return;
        auto shape = [this](float x) { x = clamp1(x); const float y = x * k_ + asym_ * x * x; return std::tanh(y * sq_) / norm_; };
        for (int i = 0; i < n; ++i) {
            const float w = wet_.next(), d = dry_.next(), lv = lvl_.next(), hs = hiss_.next();
            bump_.step(); hf_.step(); biasEq_.step();
            wow_.advance(0.6, sr_); fl_.advance(7.2, sr_);
            const double t = 0.006 + wowG_.next() * wow_.sine() + flG_.next() * fl_.sine();
            float y[2];
            for (int c = 0; c < 2; ++c) {
                const float x = c ? R[i] : L[i];
                y[c] = hf_.tick(biasEq_.tick(bump_.tick(os_.process(x, c, shape), c), c), c);
            }
            line_.write(y[0], y[1]);
            const float h = hissHp_.tick(noise_.next(), 0) * hs;
            for (int c = 0; c < 2; ++c) {
                float& io = c ? R[i] : L[i];
                const float wetv = (line_.read(c, t * sr_) + h) * lv;
                io = io * d + wetv * w;
            }
        }
    }

private:
    double sr_ = 48000;
    Oversampler os_;
    SmBiquad bump_, hf_, biasEq_;
    Biquad hissHp_;
    DelayLine line_;
    Lfo wow_, fl_;
    NoiseReader noise_;
    Smooth wet_, dry_, lvl_, hiss_, wowG_, flG_;
    bool on_ = false;
    float k_ = 1, sq_ = 1, asym_ = 0, norm_ = 1;
};

// ---- JUNO CHORUS ----------------------------------------------------------------------------------------------
class JunoModule : public Module {
public:
    void prepare(double sr) override {
        sr_ = sr;
        send_.setTc(0.01, sr); wet_.setTc(0.03, sr); noiseG_.setTc(0.03, sr);
        dL_.setTc(0.05, sr); dR_.setTc(0.05, sr); depL_.setTc(0.03, sr); depR_.setTc(0.03, sr); rate_.setTc(0.03, sr);
        pre_.init(Biquad::LP, 9000, 1, 0, 0.03, sr);
        postL_.init(Biquad::LP, 9000, 1, 0, 0.03, sr);
        postR_.init(Biquad::LP, 9000, 1, 0, 0.03, sr);
        hissHp_.set(Biquad::HP, 4000, 1, 0, sr);
        line_.prepare(0.05, sr);
        noise_.prepare(sr, size_t(sr * 0.3));
        send_.snap(0); dL_.snap(0.0035f); dR_.snap(0.0035f);
    }
    void snap() override { snapTo({&send_, &wet_, &noiseG_, &dL_, &dR_, &depL_, &depR_, &rate_}); snapTo({&pre_, &postL_, &postR_}); }
    void reset() override { line_.clear(); pre_.bq.reset(); postL_.bq.reset(); postR_.bq.reset(); quiet_ = 1 << 30; }
    void apply(const BlockValues& b, double, bool throwing) override {
        on_ = b.on || throwing;
        const float mix = b.v[3] / 100;
        send_.t = on_ ? 1.f : 0.f;
        wet_.t = throwing ? std::max(mix, 0.7f) : mix;
        static const float rates[3] = {0.513f, 0.863f, 9.75f}, mins[3] = {1.66f, 1.66f, 3.3f}, maxs[3] = {5.35f, 5.35f, 3.7f};
        // The model (the tracker's JUNO_MODEL_VOICE): the 60 is darker, hissier and a touch deeper, and has no I+II.
        const bool j106 = b.v[7] > 0.5f;
        const float vTone = j106 ? 1.f : 0.82f, vHiss = j106 ? 1.f : 2.f, vDepth = j106 ? 1.f : 1.08f;
        int m = std::max(0, std::min(2, int(b.v[0])));
        if (!j106 && m == 2) m = 1;
        const float depth = b.v[1] / 100 * vDepth;
        const float centre = (mins[m] + maxs[m]) / 2 / 1000, swing = (maxs[m] - mins[m]) / 2 / 1000 * depth;
        const float width = b.v[4] / 100;
        dL_.t = centre; dR_.t = centre;
        rate_.t = rates[m] * (b.v[2] / 100);
        depL_.t = swing;
        depR_.t = -swing * width + swing * (1 - width);
        noiseG_.t = on_ ? b.v[6] / 100 * 0.003f * vHiss : 0.f;
        const float bw = b.v[5] * vTone;
        pre_.target(bw, 1, 0); postL_.target(bw, 1, 0); postR_.target(bw, 1, 0);
        if (on_) quiet_ = 0;
    }
    bool idle() const override { return !on_ && quiet_ > int(sr_ * 0.2); }
    void process(float* L, float* R, int n) override {
        if (idle()) return;
        for (int i = 0; i < n; ++i) {
            const float s = send_.next(), w = wet_.next(), ng = noiseG_.next();
            pre_.step(); postL_.step(); postR_.step();
            lfo_.advance(rate_.next(), sr_);
            const float tri = lfo_.tri();
            line_.write1(pre_.tick(0.5f * (L[i] + R[i]) * s, 0));
            const float yl = postL_.tick(line_.read(0, (dL_.next() + depL_.next() * tri) * sr_), 0);
            const float yr = postR_.tick(line_.read(0, (dR_.next() + depR_.next() * tri) * sr_), 0);
            const float h = hissHp_.tick(noise_.next(), 0) * ng;
            const float wl = (yl + h) * w, wr = (yr + h) * w;
            L[i] += wl; R[i] += wr;
            quiet_ = (std::fabs(wl) + std::fabs(wr) < 1e-6f && s < 1e-6f) ? quiet_ + 1 : 0;
        }
    }

private:
    double sr_ = 48000;
    SmBiquad pre_, postL_, postR_;
    Biquad hissHp_;
    DelayLine line_;
    Lfo lfo_;
    NoiseReader noise_;
    Smooth send_, wet_, noiseG_, dL_, dR_, depL_, depR_, rate_;
    bool on_ = false;
    int quiet_ = 1 << 30;
};

// ---- BBD ANALOG CHORUS / DELAY --------------------------------------------------------------------------------
class BbdModule : public Module {
public:
    void prepare(double sr) override {
        sr_ = sr;
        send_.setTc(0.01, sr); wet_.setTc(0.03, sr); dry_.setTc(0.03, sr); noiseG_.setTc(0.03, sr); fb_.setTc(0.03, sr);
        dL_.setTc(0.08, sr); dR_.setTc(0.08, sr); depL_.setTc(0.03, sr); depR_.setTc(0.03, sr); rate_.setTc(0.03, sr);
        pre_.init(Biquad::LP, 7600, 0.5f, 0, 0.03, sr);
        postL_.init(Biquad::LP, 7600, 1, 0, 0.03, sr);
        postR_.init(Biquad::LP, 7600, 1, 0, 0.03, sr);
        hissHp_.set(Biquad::HP, 3000, 1, 0, sr);
        line_.prepare(0.5, sr);
        noise_.prepare(sr, 0);
        send_.snap(0); dry_.snap(1); dL_.snap(0.006f); dR_.snap(0.006f);
    }
    void snap() override { snapTo({&send_, &wet_, &dry_, &noiseG_, &fb_, &dL_, &dR_, &depL_, &depR_, &rate_}); snapTo({&pre_, &postL_, &postR_}); }
    void reset() override { line_.clear(); pre_.bq.reset(); postL_.bq.reset(); postR_.bq.reset(); lastL_ = 0; quiet_ = 1 << 30; }
    void apply(const BlockValues& b, double, bool throwing) override {
        on_ = b.on || throwing;
        const float mix = b.v[6] / 100;
        send_.t = on_ ? 1.f : 0.f;
        wet_.t = throwing ? std::max(mix, 0.8f) : mix;
        dry_.t = int(b.v[0]) == 3 ? (on_ ? 0.f : 1.f) : 1.f;
        noiseG_.t = on_ ? b.v[8] / 100 * 0.004f : 0.f;
        const float delayMs = b.v[3];
        const float delayS = std::max(0.0005f, delayMs / 1000);
        const float depth = b.v[2] / 100 * std::min(delayS * 0.9f, 0.006f);
        const float width = b.v[7] / 100;
        dL_.t = delayS;
        dR_.t = delayS * (1 + 0.04f * width);
        rate_.t = std::max(0.01f, b.v[1]);
        depL_.t = depth;
        depR_.t = depth * (1 - 2 * width);
        const float tone = b.v[5] / 100;
        const float bw = std::min(16000.f, std::max(1800.f, (2200 + tone * 9000) * std::pow(6 / std::max(6.f, delayMs), 0.35f)));
        pre_.target(bw, 0.5f, 0); postL_.target(bw, 1, 0); postR_.target(bw, 1, 0);
        fb_.t = std::min(0.95f, b.v[4] / 100);
        compK_ = 1 + b.v[9] / 100 * 3;
        if (on_) quiet_ = 0;
    }
    bool idle() const override { return !on_ && quiet_ > int(sr_ * 0.5) && dry_.v == 1; }
    void process(float* L, float* R, int n) override {
        if (idle()) return;
        for (int i = 0; i < n; ++i) {
            const float s = send_.next(), w = wet_.next(), d = dry_.next(), ng = noiseG_.next(), fb = fb_.next();
            pre_.step(); postL_.step(); postR_.step();
            lfo_.advance(rate_.next(), sr_);
            const float tri = lfo_.tri();
            const float sum = 0.5f * (L[i] + R[i]) * s + fb * lastL_;
            line_.write1(softCurve(pre_.tick(sum, 0), compK_, 1));
            const float yl = postL_.tick(line_.read(0, std::min(0.49f, std::max(0.f, dL_.next() + depL_.next() * tri)) * sr_), 0);
            const float yr = postR_.tick(line_.read(0, std::min(0.49f, std::max(0.f, dR_.next() + depR_.next() * tri)) * sr_), 0);
            lastL_ = yl;
            const float h = hissHp_.tick(noise_.next(), 0) * ng;
            const float wl = (yl + h) * w, wr = (yr + h) * w;
            L[i] = L[i] * d + wl;
            R[i] = R[i] * d + wr;
            quiet_ = (std::fabs(wl) + std::fabs(wr) < 1e-6f && s < 1e-6f) ? quiet_ + 1 : 0;
        }
    }

private:
    double sr_ = 48000;
    SmBiquad pre_, postL_, postR_;
    Biquad hissHp_;
    DelayLine line_;
    Lfo lfo_;
    NoiseReader noise_;
    Smooth send_, wet_, dry_, noiseG_, fb_, dL_, dR_, depL_, depR_, rate_;
    float lastL_ = 0, compK_ = 1.75f;
    bool on_ = false;
    int quiet_ = 1 << 30;
};

// ---- SPACE ECHO -----------------------------------------------------------------------------------------------
class EchoModule : public Module {
public:
    void prepare(double sr) override {
        sr_ = sr;
        os_.prepare(2, sr);
        send_.setTc(0.01, sr); revSend_.setTc(0.01, sr); fb_.setTc(0.03, sr); echoVol_.setTc(0.03, sr);
        revVol_.setTc(0.03, sr); dry_.setTc(0.03, sr); wowG_.setTc(0.03, sr); flG_.setTc(0.03, sr);
        for (auto& h : headT_) h.setTc(0.18, sr);
        for (auto& g : headG_) g.setTc(0.03, sr);
        bass_.init(Biquad::LowShelf, 180, 1, 0, 0.03, sr);
        treble_.init(Biquad::HighShelf, 3000, 1, -2, 0.03, sr);
        tapeLp_.set(Biquad::LP, 5200, 0.6, 0, sr);
        tapeHp_.set(Biquad::HP, 90, 1, 0, sr);
        springHp_.set(Biquad::HP, 250, 1, 0, sr);
        line_.prepare(3.1, sr);
        spring_.prepare(springIr(sr));
        send_.snap(0); revSend_.snap(0); dry_.snap(1);
        for (int i = 0; i < 3; ++i) headT_[i].snap(0.14f * (i + 1));
    }
    void snap() override { snapTo({&send_, &revSend_, &fb_, &echoVol_, &revVol_, &dry_, &wowG_, &flG_, &headT_[0], &headT_[1], &headT_[2], &headG_[0], &headG_[1], &headG_[2]}); snapTo({&bass_, &treble_}); }
    void reset() override {
        line_.clear(); spring_.reset();
        bass_.bq.reset(); treble_.bq.reset(); tapeLp_.reset(); tapeHp_.reset(); springHp_.reset();
        quiet_ = 1 << 30;
    }
    void apply(const BlockValues& b, double bpm, bool throwing) override {
        static const int heads[12][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0, 1, 1}, {1, 0, 0}, {0, 1, 0},
                                         {0, 0, 1}, {0, 1, 1}, {1, 0, 1}, {1, 1, 0}, {1, 1, 1}, {0, 0, 0}};
        const int mode = std::max(0, std::min(11, int(std::lround(b.v[0])) - 1));
        const bool rev = mode >= 4;
        on_ = b.on || throwing;
        send_.t = on_ ? 1.f : 0.f;
        revSend_.t = on_ && rev ? 1.f : 0.f;
        const float inten = std::min(1.1f, b.v[3] / 100 + (throwing ? 0.2f : 0.f));
        const int nHeads = std::max(1, heads[mode][0] + heads[mode][1] + heads[mode][2]);
        fb_.t = inten * 0.92f / std::sqrt(float(nHeads));
        const float t = float(echoHeadSeconds(b, bpm));
        for (int i = 0; i < 3; ++i) { headT_[i].t = t * (i + 1); headG_[i].t = float(heads[mode][i]); }
        const float wf = b.v[9] / 100;
        wowG_.t = wf * 0.0025f;
        flG_.t = wf * 0.0004f;
        bass_.target(180, 1, b.v[6]);
        treble_.target(3000, 1, b.v[7]);
        const float inp = b.v[8] / 100;
        preK_ = 1 + inp * 3;
        preMakeup_ = 1 + inp;
        echoVol_.t = b.v[4] / 100 * 1.1f;
        revVol_.t = b.v[5] / 100 * 0.7f;
        dry_.t = b.v[10] / 100;
        if (on_) quiet_ = 0;
    }
    bool idle() const override { return !on_ && quiet_ > int(sr_) && dry_.settled() && spring_.idle(); }
    void process(float* L, float* R, int n) override {
        if (idle()) {
            if (dry_.v != 1) for (int i = 0; i < n; ++i) { L[i] *= dry_.v; R[i] *= dry_.v; }
            return;
        }
        auto pre = [this](float x) { return softCurve(x, preK_, preMakeup_); };
        for (int i = 0; i < n; ++i) {
            const float s = send_.next(), rs = revSend_.next(), fb = fb_.next(), ev = echoVol_.next(), rv = revVol_.next(), d = dry_.next();
            bass_.step(); treble_.step();
            wow_.advance(0.55, sr_); fl_.advance(6.8, sr_);
            const float wv = wow_.sine() * wowG_.next(), fv = fl_.sine() * flG_.next();
            float hs[2] = {0, 0};
            for (int h = 0; h < 3; ++h) {
                const float g = headG_[h].next();
                const float ht = headT_[h].next();
                if (g <= 0) continue;
                const double dS = (ht + (wv + fv) * (h + 1)) * sr_;
                hs[0] += g * line_.read(0, dS);
                hs[1] += g * line_.read(1, dS);
            }
            float e[2], in[2];
            for (int c = 0; c < 2; ++c) {
                e[c] = tapeHp_.tick(tapeLp_.tick(treble_.tick(bass_.tick(hs[c], c), c), c), c);
                const float x = c ? R[i] : L[i];
                in[c] = os_.process(x * s, c, pre) + softCurve(e[c], 2.5f, 1) * fb;
            }
            line_.write(in[0], in[1]);
            float rl = 0, rr = 0;
            const float sl = springHp_.tick(L[i] * s * rs, 0), sr = springHp_.tick(R[i] * s * rs, 1);
            spring_.process(sl, sr, rl, rr);
            const float wl = e[0] * ev + rl * rv, wr = e[1] * ev + rr * rv;
            L[i] = L[i] * d + wl;
            R[i] = R[i] * d + wr;
            quiet_ = (std::fabs(wl) + std::fabs(wr) < 1e-6f && s < 1e-6f) ? quiet_ + 1 : 0;
        }
    }

private:
    double sr_ = 48000;
    Oversampler os_;
    SmBiquad bass_, treble_;
    Biquad tapeLp_, tapeHp_, springHp_;
    DelayLine line_;
    Convolver spring_;
    Lfo wow_, fl_;
    Smooth send_, revSend_, fb_, echoVol_, revVol_, dry_, wowG_, flG_, headT_[3], headG_[3];
    float preK_ = 2.8f, preMakeup_ = 1.6f;
    bool on_ = false;
    int quiet_ = 1 << 30;
};

// ---- SPECTRAL ECHO, GRANULAR TIME, RESONANCE CHAOS, PHASE ENTANGLE: the tracker's fxNovaCore (fx_nova.hpp) ------
template <class Core>
class NovaModule : public Module {
public:
    void prepare(double sr) override { core_.prepare(sr); }
    void apply(const BlockValues& b, double bpm, bool throwing) override { core_.set(b.v.data(), b.on || throwing, throwing, bpm); }
    void process(float* L, float* R, int n) override { core_.process(L, R, n); }
    bool idle() const override { return !core_.on(); }
    void reset() override { core_.clear(); }

private:
    Core core_;
};

}  // namespace

// ================================================================================================================
// Channel strip
// ================================================================================================================
class ChannelStripImpl {
public:
    ChannelStripImpl() {
        vcf_.pingCounter = &ping_;
        mods_[Vcf] = &vcf_; mods_[ADrive] = &adrive_; mods_[Tape] = &tape_;
        mods_[Juno] = &juno_; mods_[Bbd] = &bbd_; mods_[Echo] = &echo_;
        mods_[Spectral] = &spectral_; mods_[Granular] = &granular_; mods_[Chaos] = &chaos_; mods_[Entangle] = &entangle_;
        mods_[Murf] = &murf_; mods_[Wah] = &wah_; mods_[Microcosm] = &microcosm_; mods_[StageIr] = &stageir_; mods_[Stutter] = &stutter_; mods_[Snap] = &snap_;
    }

    void prepare(double sr) {
        sr_ = sr;
        for (auto* m : mods_) m->prepare(sr);
        vol_.setTc(0.005, sr); pan_.setTc(0.005, sr); phase_.setTc(0.003, sr);
        cut_.setTc(0.01, sr); q_.setTc(0.01, sr); fb_.setTc(0.03, sr); dTime_.setTc(0.03, sr);
        delayMix_.setTc(0.01, sr); revMix_.setTc(0.01, sr); drip_.setTc(0.03, sr);
        vol_.snap(cur_.muted ? 0.f : cur_.volume); pan_.snap(cur_.pan); phase_.snap(cur_.phase ? -1.f : 1.f);
        delay_.prepare(1.1, sr);
        reverb_.prepare(reverbIr(sr));
        springHp_.init(Biquad::HP, 40, 0.4f, 0, 0.03, sr);
        prepared_ = true;
        takePending();
        applyConfig();
        snapAll();
        for (auto* m : mods_) m->snap();
    }

    void reset() {
        for (auto* m : mods_) m->reset();
        delay_.clear(); reverb_.reset(); filter_.reset(); springHp_.bq.reset();
        lastRev_[0] = lastRev_[1] = 0;
    }

    void setConfig(const StripConfig& c, double bpm) {
        while (lock_.test_and_set(std::memory_order_acquire)) {}
        pending_ = c;
        pendingBpm_ = bpm;
        lock_.clear(std::memory_order_release);
        dirty_.store(true, std::memory_order_release);
    }

    void setThrow(int type, bool held) {
        const uint32_t bit = 1u << std::max(0, std::min(31, type));
        if (held) throwMask_.fetch_or(bit); else throwMask_.fetch_and(~bit);
    }
    void dubThrow() { dubReq_.fetch_add(1); }
    void ping() { ping_.fetch_add(1, std::memory_order_relaxed); }

    float takePeak(int ch) { return peak_[ch & 1].exchange(0.f, std::memory_order_relaxed); }
    float takeRms(int ch) { return rms_[ch & 1].exchange(0.f, std::memory_order_relaxed); }
    bool idle() const { return idle_.load(std::memory_order_relaxed); }

    void process(float* L, float* R, int n) {
        if (!prepared_) return;
        if (takePending()) applyConfig();
        const uint32_t tm = throwMask_.load(std::memory_order_relaxed);
        if (tm != throws_) { throws_ = tm; applyConfig(); }
        const int dr = dubReq_.load(std::memory_order_relaxed);
        if (dr != lastDubReq_) { lastDubReq_ = dr; startDubThrow(); }
        updateSendTargets(n);

        // Ø, then the insert section in the strip's order.
        if (cur_.phase || phase_.v != 1) for (int i = 0; i < n; ++i) { const float p = phase_.next(); L[i] *= p; R[i] *= p; }
        bool modsIdle = true;
        for (int k = 0; k < kInsertCount; ++k) {
            Module* m = mods_[cur_.order[k]];
            m->process(L, R, n);
            modsIdle = modsIdle && m->idle();
        }

        const bool filterOn = filterActive_ || !cut_.settled();
        const bool delayOn = delayMix_.t > 0 || delayMix_.v > 0;
        const bool revOn = revMix_.t > 0 || revMix_.v > 0 || !reverb_.idle();
        if (!delayOn && delayLive_) { delay_.clear(); delayLive_ = false; }
        if (delayOn) delayLive_ = true;

        for (int i = 0; i < n; ++i) {
            float l = L[i], r = R[i];
            if (filterOn) {
                const float fc = cut_.next(), q = q_.next();
                sweep_.advance(sweepRate_, sr_);
                if (--filterCnt_ <= 0) {
                    filterCnt_ = 16;
                    filter_.set(filterHp_ ? Biquad::HP : Biquad::LP, fc * std::pow(2.f, sweepCents_ * sweep_.sine() / 1200.f), q, 0, sr_);
                }
                l = filter_.tick(l, 0); r = filter_.tick(r, 1);
            }
            if (driveAmt_ > 0) { l = driveCurve(l, driveAmt_); r = driveCurve(r, driveAmt_); }
            float outL = l, outR = r;
            if (delayOn || revOn) {
                const float sl = satAmt_ > 0 ? driveCurve(l, satAmt_) : l, sr = satAmt_ > 0 ? driveCurve(r, satAmt_) : r;
                if (delayOn) {
                    const float dm = delayMix_.next(), fb = fb_.next();
                    flutter_.advance(5.2, sr_);
                    pp_.advance(1.0 / std::max(0.02, double(dTime_.t) * 2), sr_);
                    const double d = (dTime_.next() + flutterAmt_ * flutter_.sine()) * sr_;
                    float dl = delay_.read(0, d), drr = delay_.read(1, d);
                    delay_.write(sl + fb * dl, sr + fb * drr);
                    if (pingPong_ > 0) stereoPan(pingPong_ * pp_.sine(), dl, drr);
                    outL += dl * dm; outR += drr * dm;
                }
                if (revOn) {
                    const float rm = revMix_.next(), dp = drip_.next();
                    springHp_.step();
                    float rl, rr;
                    reverb_.process(springHp_.tick(sl, 0) + dp * lastRev_[0], springHp_.tick(sr, 1) + dp * lastRev_[1], rl, rr);
                    lastRev_[0] = rl; lastRev_[1] = rr;
                    outL += rl * rm; outR += rr * rm;
                }
            }
            const float p = pan_.next();
            if (p != 0) stereoPan(p, outL, outR);
            const float g = vol_.next();
            L[i] = outL * g; R[i] = outR * g;
        }
        dubHoldTick(n);

        float pk[2] = {0, 0};
        double sq[2] = {0, 0};
        for (int i = 0; i < n; ++i) {
            pk[0] = std::max(pk[0], std::fabs(L[i])); pk[1] = std::max(pk[1], std::fabs(R[i]));
            sq[0] += double(L[i]) * L[i]; sq[1] += double(R[i]) * R[i];
        }
        for (int c = 0; c < 2; ++c) {
            if (pk[c] > peak_[c].load(std::memory_order_relaxed)) peak_[c].store(pk[c], std::memory_order_relaxed);
            const float rms = n > 0 ? float(std::sqrt(sq[c] / n)) : 0.f;
            if (rms > rms_[c].load(std::memory_order_relaxed)) rms_[c].store(rms, std::memory_order_relaxed);
        }
        idle_.store(modsIdle && !filterOn && driveAmt_ == 0 && !delayOn && !revOn, std::memory_order_relaxed);
    }

private:
    bool takePending() {
        if (!dirty_.load(std::memory_order_acquire) || lock_.test_and_set(std::memory_order_acquire)) return false;
        cur_ = pending_;
        bpm_ = pendingBpm_;
        dirty_.store(false, std::memory_order_relaxed);
        lock_.clear(std::memory_order_release);
        return true;
    }
    bool thrown(int type) const { return (throws_ >> type) & 1u; }

    void applyConfig() {
        if (!prepared_) return;
        const auto& c = cur_;
        for (int b = 0; b < kInsertCount; ++b) mods_[b]->apply(c.blocks[b], bpm_, thrown(b));
        const auto& t = c.blocks[Track];
        const bool dubOn = c.fixedOn(FDub);
        const BlockValues dub = dubOn ? c.blocks[Dub] : defaults(Dub);
        vol_.t = c.muted ? 0.f : c.volume;
        pan_.t = std::max(-1.f, std::min(1.f, c.pan));
        phase_.t = c.phase ? -1.f : 1.f;
        const float cutoff = std::max(20.f, std::min(22000.f, t.v[5]));
        cut_.t = cutoff;
        const int sweepType = int(dub.v[8]);
        sweepCents_ = sweepType ? dub.v[10] * 2400 : 0.f;
        sweepRate_ = dub.v[9];
        filterHp_ = sweepType == 2;
        float q = std::max(0.0001f, t.v[6]);
        if (sweepType) q = std::max(q, dub.v[11]);
        q_.t = q;
        filterActive_ = cutoff < 19999 || sweepType != 0;
        driveAmt_ = thrown(kInsertCount + FDrive) ? 0.9f : c.fixedOn(FDrive) ? std::max(0.f, std::min(1.f, t.v[0])) : 0.f;
        dTime_.t = std::max(0.001f, std::min(1.f, t.v[1]));
        fb_.t = std::max(0.f, std::min(0.95f, t.v[2]));
        baseDelayMix_ = c.fixedOn(FDelay) ? t.v[3] : 0.f;
        baseRevMix_ = c.fixedOn(FReverb) ? t.v[4] : 0.f;
        satAmt_ = dub.v[2];
        springHp_.target(dub.v[5], 0.4f + dub.v[6] * 14, 0);
        drip_.t = dub.v[7];
        pingPong_ = dub.v[1];
        flutterAmt_ = dub.v[3] * 0.004f;
        throwLevel_ = c.blocks[Dub].v[12];
        throwMs_ = c.blocks[Dub].v[13];
    }

    void snapAll() {
        vol_.snap(vol_.t); pan_.snap(pan_.t); phase_.snap(phase_.t);
        cut_.snap(cut_.t); q_.snap(q_.t); fb_.snap(fb_.t); dTime_.snap(dTime_.t);
        updateSendTargets(0);
        delayMix_.snap(delayMix_.t); revMix_.snap(revMix_.t); drip_.snap(drip_.t);
    }

    // The two send returns: their knob, a held THROW (ride up in ~20 ms, fall back with a 0.25 s constant) or the
    // DUB THROW macro (up in ~30 ms, hold, back with 0.35 s).
    void updateSendTargets(int) {
        float d = baseDelayMix_, r = baseRevMix_;
        double dTc = 0.01, rTc = 0.01;
        if (dubHold_ > 0) {
            d = std::max(dubFromD_, throwLevel_); r = std::max(dubFromR_, throwLevel_ * 0.8f);
        } else if (dubRelease_) {
            d = dubFromD_; r = dubFromR_; dTc = rTc = 0.35;
            if (std::fabs(delayMix_.v - d) < 1e-4f && std::fabs(revMix_.v - r) < 1e-4f) dubRelease_ = false;
            if (!dubRelease_) { d = baseDelayMix_; r = baseRevMix_; }
        }
        if (thrown(kInsertCount + FDelay)) { d = 0.85f; dTc = 0.007; delayReleasing_ = true; }
        else if (delayReleasing_) { dTc = 0.25; if (std::fabs(delayMix_.v - d) < 1e-4f) delayReleasing_ = false; }
        if (thrown(kInsertCount + FReverb)) { r = 0.8f; rTc = 0.007; revReleasing_ = true; }
        else if (revReleasing_) { rTc = 0.25; if (std::fabs(revMix_.v - r) < 1e-4f) revReleasing_ = false; }
        delayMix_.t = d; revMix_.t = r;
        delayMix_.setTc(dTc, sr_); revMix_.setTc(rTc, sr_);
    }

    void startDubThrow() {
        dubFromD_ = baseDelayMix_;
        dubFromR_ = baseRevMix_;
        dubHold_ = int(std::max(0.05f, throwMs_ / 1000) * sr_);
        dubRelease_ = false;
    }
    void dubHoldTick(int n) {
        if (dubHold_ <= 0) return;
        dubHold_ -= n;
        if (dubHold_ <= 0) { dubHold_ = 0; dubRelease_ = true; }
    }

    double sr_ = 48000, bpm_ = 120;
    bool prepared_ = false;
    StripConfig cur_, pending_;
    double pendingBpm_ = 120;
    std::atomic_flag lock_ = ATOMIC_FLAG_INIT;
    std::atomic<bool> dirty_{false}, idle_{true};
    std::atomic<uint32_t> throwMask_{0};
    std::atomic<int> dubReq_{0}, ping_{0};
    std::atomic<float> peak_[2]{{0.f}, {0.f}}, rms_[2]{{0.f}, {0.f}};
    uint32_t throws_ = 0;
    int lastDubReq_ = 0;

    VcfModule vcf_;
    ADriveModule adrive_;
    TapeModule tape_;
    JunoModule juno_;
    BbdModule bbd_;
    EchoModule echo_;
    NovaModule<nova::SpectralEcho> spectral_;
    NovaModule<nova::Granular> granular_;
    NovaModule<nova::Chaos> chaos_;
    NovaModule<nova::Entangle> entangle_;
    NovaModule<pedal::Murf> murf_;
    NovaModule<pedal::Wah> wah_;
    NovaModule<pedal::Microcosm> microcosm_;
    NovaModule<pedal::Stage> stageir_;
    NovaModule<pedal::Stutter> stutter_;
    NovaModule<pedal::Snap> snap_;
    Module* mods_[kInsertCount]{};

    Smooth vol_, pan_, phase_, cut_, q_, fb_, dTime_, delayMix_, revMix_, drip_;
    Biquad filter_;
    int filterCnt_ = 0;
    bool filterActive_ = false, filterHp_ = false, delayLive_ = false;
    float sweepCents_ = 0, sweepRate_ = 1.2f, driveAmt_ = 0, satAmt_ = 0, pingPong_ = 0, flutterAmt_ = 0;
    float baseDelayMix_ = 0, baseRevMix_ = 0, throwLevel_ = 0.85f, throwMs_ = 1400;
    Lfo sweep_, flutter_, pp_;
    DelayLine delay_;
    Convolver reverb_;
    SmBiquad springHp_;
    float lastRev_[2]{};
    int dubHold_ = 0;
    bool dubRelease_ = false, delayReleasing_ = false, revReleasing_ = false;
    float dubFromD_ = 0, dubFromR_ = 0;
};

ChannelStrip::ChannelStrip() : d_(std::make_unique<ChannelStripImpl>()) {}
ChannelStrip::~ChannelStrip() = default;
void ChannelStrip::prepare(double sr) { d_->prepare(sr); }
void ChannelStrip::setConfig(const StripConfig& c, double bpm) { d_->setConfig(c, bpm); }
void ChannelStrip::process(float* l, float* r, int n) { d_->process(l, r, n); }
void ChannelStrip::reset() { d_->reset(); }
void ChannelStrip::setThrow(int type, bool held) { d_->setThrow(type, held); }
void ChannelStrip::dubThrow() { d_->dubThrow(); }
void ChannelStrip::ping() { d_->ping(); }
float ChannelStrip::takePeak(int ch) { return d_->takePeak(ch); }
float ChannelStrip::takeRms(int ch) { return d_->takeRms(ch); }
bool ChannelStrip::idle() const { return d_->idle(); }

// ================================================================================================================
// Master bus
// ================================================================================================================
class MasterBusImpl {
public:
    void prepare(double sr) {
        sr_ = sr;
        vol_.setTc(0.01, sr); satMix_.setTc(0.02, sr); width_.setTc(0.02, sr); ceiling_.setTc(0.02, sr);
        low_.init(Biquad::LowShelf, 120, 1, 0, 0.02, sr);
        mid_.init(Biquad::Peak, 1000, 0.9f, 0, 0.02, sr);
        high_.init(Biquad::HighShelf, 6000, 1, 0, 0.02, sr);
        os_.prepare(2, sr);
        look_.prepare(0.01, sr);
        lookSamples_ = std::max(1.0, sr * 0.001);
        att_ = float(std::exp(-1.0 / (0.001 * sr)));
        rel_ = float(std::exp(-1.0 / (0.08 * sr)));
        env_ = 0;
        prepared_ = true;
        apply();
        vol_.snap(vol_.t); satMix_.snap(satMix_.t); width_.snap(width_.t); ceiling_.snap(ceiling_.t);
    }
    void reset() { low_.bq.reset(); mid_.bq.reset(); high_.bq.reset(); look_.clear(); env_ = 0; os_.prepare(2, sr_); }
    void setConfig(const MasterConfig& c) {
        while (lock_.test_and_set(std::memory_order_acquire)) {}
        pending_ = c;
        lock_.clear(std::memory_order_release);
        dirty_.store(true, std::memory_order_release);
    }
    float takePeak(int ch) { return peak_[ch & 1].exchange(0.f, std::memory_order_relaxed); }
    float takeRms(int ch) { return rms_[ch & 1].exchange(0.f, std::memory_order_relaxed); }
    float reduction() const { return gr_.load(std::memory_order_relaxed); }

    void process(float* L, float* R, int n) {
        if (!prepared_) return;
        if (dirty_.load(std::memory_order_acquire) && !lock_.test_and_set(std::memory_order_acquire)) {
            cur_ = pending_;
            dirty_.store(false, std::memory_order_relaxed);
            lock_.clear(std::memory_order_release);
            apply();
        }
        const bool fxOn = cur_.fx.on;
        for (int i = 0; i < n; ++i) {
            const float g = vol_.next();
            float l = L[i] * g, r = R[i] * g;
            if (fxOn) {
                low_.step(); mid_.step(); high_.step();
                l = high_.tick(mid_.tick(low_.tick(l, 0), 0), 0);
                r = high_.tick(mid_.tick(low_.tick(r, 1), 1), 1);
                const float sm = satMix_.next();
                if (sm > 0) {
                    l = l * (1 - sm) + std::tanh(clamp1(l) * satDrive_) / satNorm_ * sm;
                    r = r * (1 - sm) + std::tanh(clamp1(r) * satDrive_) / satNorm_ * sm;
                }
                const float w = width_.next();
                const float m = l + r, s = l - r;
                l = 0.5f * (m + w * s);
                r = 0.5f * (m - w * s);
                // Limiter (DynamicsCompressorNode: knee 0, 1 ms attack, 80 ms release, auto makeup).
                float gain = 1.f;
                if (ratio_ > 1) {
                    const float pk = std::max(std::fabs(l), std::fabs(r));
                    const float db = 20.f * std::log10(pk + 1e-12f);
                    const float over = db - threshold_;
                    const float target = over > 0 ? over * (1 - 1 / ratio_) : 0.f;
                    env_ = target + (env_ - target) * (target > env_ ? att_ : rel_);
                    gain = dbGain(makeupDb_ - env_);
                }
                look_.write(l, r);
                l = look_.read(0, lookSamples_) * gain;
                r = look_.read(1, lookSamples_) * gain;
                const float c = ceiling_.next();
                l *= c; r *= c;
                auto clip = [](float x) {
                    constexpr float knee = 0.7f, span = 0.999f - 0.7f;
                    x = clamp1(x);
                    const float a = std::fabs(x);
                    return a <= knee ? x : (x > 0 ? 1.f : -1.f) * (knee + span * std::tanh((a - knee) / span));
                };
                l = os_.process(l, 0, clip);
                r = os_.process(r, 1, clip);
            }
            L[i] = l; R[i] = r;
        }
        gr_.store(fxOn && ratio_ > 1 ? env_ : 0.f, std::memory_order_relaxed);
        float pk[2] = {0, 0};
        double sq[2] = {0, 0};
        for (int i = 0; i < n; ++i) {
            pk[0] = std::max(pk[0], std::fabs(L[i])); pk[1] = std::max(pk[1], std::fabs(R[i]));
            sq[0] += double(L[i]) * L[i]; sq[1] += double(R[i]) * R[i];
        }
        for (int c = 0; c < 2; ++c) {
            if (pk[c] > peak_[c].load(std::memory_order_relaxed)) peak_[c].store(pk[c], std::memory_order_relaxed);
            const float rms = n > 0 ? float(std::sqrt(sq[c] / n)) : 0.f;
            if (rms > rms_[c].load(std::memory_order_relaxed)) rms_[c].store(rms, std::memory_order_relaxed);
        }
    }

private:
    void apply() {
        const auto& v = cur_.fx.v;
        // limiter, threshold, ceiling, lowGain, lowFreq, midGain, midFreq, midQ, highGain, highFreq, drive, satMix, width
        vol_.t = cur_.volume;
        const bool lim = v[0] > 0.5f;
        threshold_ = lim ? v[1] : 0.f;
        ratio_ = lim ? 20.f : 1.f;
        makeupDb_ = lim ? -0.6f * threshold_ * (1 - 1 / ratio_) : 0.f;
        ceiling_.t = dbGain(v[2]);
        low_.target(v[4], 1, v[3]);
        mid_.target(v[6], v[7], v[5]);
        high_.target(v[9], 1, v[8]);
        satDrive_ = v[10];
        satNorm_ = std::tanh(std::max(1.f, satDrive_));
        satMix_.t = v[11];
        width_.t = v[12];
    }

    double sr_ = 48000;
    bool prepared_ = false;
    MasterConfig cur_, pending_;
    std::atomic_flag lock_ = ATOMIC_FLAG_INIT;
    std::atomic<bool> dirty_{false};
    std::atomic<float> peak_[2]{{0.f}, {0.f}}, rms_[2]{{0.f}, {0.f}};
    std::atomic<float> gr_{0.f};
    Smooth vol_, satMix_, width_, ceiling_;
    SmBiquad low_, mid_, high_;
    Oversampler os_;
    DelayLine look_;
    double lookSamples_ = 48;
    float att_ = 0, rel_ = 0, env_ = 0, threshold_ = -3, ratio_ = 20, makeupDb_ = 0, satDrive_ = 1.6f, satNorm_ = 1;
};

MasterBus::MasterBus() : d_(std::make_unique<MasterBusImpl>()) {}
MasterBus::~MasterBus() = default;
void MasterBus::prepare(double sr) { d_->prepare(sr); }
void MasterBus::setConfig(const MasterConfig& c) { d_->setConfig(c); }
void MasterBus::process(float* l, float* r, int n) { d_->process(l, r, n); }
void MasterBus::reset() { d_->reset(); }
float MasterBus::takePeak(int ch) { return d_->takePeak(ch); }
float MasterBus::takeRms(int ch) { return d_->takeRms(ch); }
float MasterBus::reductionDb() const { return d_->reduction(); }

void warmImpulseResponses(double sr) {
    reverbIr(sr);
    springIr(sr);
    noiseTable(sr);
}

// ---- InsertFx ------------------------------------------------------------------------------------------------
struct InsertFxImpl {
    std::unique_ptr<Module> m;
};
InsertFx::InsertFx(int block) : d_(std::make_unique<InsertFxImpl>()) {
    if (block == Juno) d_->m = std::make_unique<JunoModule>();
}
InsertFx::~InsertFx() = default;
void InsertFx::prepare(double sr) { if (d_->m) { d_->m->prepare(sr); d_->m->reset(); } }
void InsertFx::apply(const BlockValues& v, double bpm, bool throwing) { if (d_->m) d_->m->apply(v, bpm, throwing); }
void InsertFx::process(float* L, float* R, int n) { if (d_->m) d_->m->process(L, R, n); }
void InsertFx::reset() { if (d_->m) d_->m->reset(); }
bool InsertFx::idle() const { return !d_->m || d_->m->idle(); }

}  // namespace maxdesk::fx
