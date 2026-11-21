// MaxDesk core — DSP building blocks shared by the synth engines (internal header): band-limited oscillators and
// mip-mapped single-cycle tables, Web-Audio-style envelopes and biquads, state-variable / ladder / diode filters,
// drive, the engines' FX rack (drive → chorus → tempo delay → reverb) and the voice allocator (POLY / MONO / GLIDE).
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace maxdesk::synth::dsp {

constexpr double kPi = 3.14159265358979323846, kTau = 2 * kPi;
constexpr double kDeClick = 0.005;  // the tracker's DE_CLICK ramp

inline double clampd(double v, double a, double b) { return v < a ? a : v > b ? b : v; }
inline double mtof(double n) { return 440.0 * std::pow(2.0, (n - 69.0) / 12.0); }
inline double cents(double c) { return std::pow(2.0, c / 1200.0); }
inline float softClip(float x) {
    if (x > 3.f) return 1.f;
    if (x < -3.f) return -1.f;
    const float x2 = x * x;
    return x * (27.f + x2) / (27.f + 9.f * x2);
}
inline double frac(double x) { return x - std::floor(x); }
// 0..127 panel knobs (the tracker's vaCore helpers)
inline double unit(double v) { return clampd(v, 0, 127) / 127.0; }
inline double bip(double v) { return (clampd(v, 0, 127) - 64.0) / 64.0; }
inline double egSec(double v, double max) { return 0.001 + std::pow(clampd(v, 0, 127) / 127.0, 2.4) * max; }
inline double cutHz(double v, double lo = 30, double hi = 18000) { return lo * std::pow(hi / lo, unit(v)); }
inline double msEnvTime(double v, double max) { return std::max(0.001, std::pow(clampd(v, 0, 127) / 127.0, 2.0) * max); }
double syncBeats(const std::string& div);  // "1/8D" → 0.75 beats

struct Rng {
    uint32_t s = 0x9e3779b9u;
    explicit Rng(uint32_t seed = 0x9e3779b9u) : s(seed ? seed : 1u) {}
    float next() {  // -1 .. 1
        s ^= s << 13; s ^= s >> 17; s ^= s << 5;
        return float(int32_t(s)) * (1.0f / 2147483648.0f);
    }
    float uni() { return next() * 0.5f + 0.5f; }
};

// ---- oscillators ------------------------------------------------------------------------------------------------
inline double polyBlep(double t, double dt) {
    if (t < dt) { t /= dt; return t + t - t * t - 1.0; }
    if (t > 1.0 - dt) { t = (t - 1.0) / dt; return t * t + t + t + 1.0; }
    return 0.0;
}

struct Osc {
    double phase = 0, tri = 0;
    // advance and return the wrapped flag (for hard sync)
    bool step(double dt) {
        phase += dt;
        if (phase >= 1.0) { phase -= std::floor(phase); return true; }
        return false;
    }
    float saw(double dt) const { return float(2.0 * phase - 1.0 - polyBlep(phase, dt)); }
    float pulse(double dt, double pw) const {
        double v = phase < pw ? 1.0 : -1.0;
        v += polyBlep(phase, dt);
        v -= polyBlep(frac(phase - pw + 1.0), dt);
        return float(v);
    }
    float triangle(double dt) {  // leaky-integrated band-limited square
        const double sq = pulse(dt, 0.5);
        tri = dt * 4.0 * sq + (1.0 - dt * 0.5) * tri;
        return float(clampd(tri, -1.2, 1.2));
    }
    float sine() const { return float(std::sin(kTau * phase)); }
};

// Single-cycle tables, one mip level per octave so a high note only carries the harmonics under Nyquist.
struct Table {
    static constexpr int N = 2048, kHarm = 64, kMips = 7;  // mip m holds harmonics 1 .. 64 >> m
    std::array<std::vector<float>, kMips> mip;
    float read(double phase, double freq, double sr) const {
        const double maxH = sr * 0.5 / std::max(1.0, freq);
        int m = 0;
        while (m < kMips - 1 && double(kHarm >> m) > maxH) ++m;
        const auto& t = mip[size_t(m)];
        const double x = frac(phase) * N;
        const int i = int(x);
        const float f = float(x - i);
        return t[size_t(i)] + (t[size_t((i + 1) & (N - 1))] - t[size_t(i)]) * f;
    }
};
using TablePtr = std::shared_ptr<const Table>;
/// amps[n] for harmonic n (index 0 unused); phases optional (radians, sine series by default).
TablePtr tableFromHarmonics(const std::vector<float>& amps, const std::vector<float>* phases = nullptr, bool normalise = true);
/// One cycle drawn in the time domain, reduced to its harmonic magnitudes (the tracker's waveFromFn).
TablePtr tableFromFn(const std::function<double(double)>& fn);
/// Process-wide cache (built off the audio thread where possible).
TablePtr cachedTable(const std::string& key, const std::function<TablePtr()>& build);

// ---- envelopes ---------------------------------------------------------------------------------------------------
// Web Audio's setTargetAtTime / linear ramps as one per-sample segment machine: attack ramps (linear) to the peak, decay
// approaches the sustain with time constant d / dDiv, release approaches 0 with r / rDiv.
struct Env {
    enum Stage { Idle, Attack, Decay, Release } stage = Idle;
    double v = 0, peak = 1, sus = 1, dK = 0, rK = 0, start = 0;
    bool linearAttack = false;  // default: the tracker's rampUp (de-click dip, then an exponential rise)
    void gate(double sr, double pk, double a, double d, double s, double dDiv = 3.0) {
        peak = std::max(2e-4, pk);
        sus = s * pk;
        start = v;
        dcLen_ = linearAttack ? 0 : (v > 2e-4 ? kDeClick * sr : 0);
        aLen_ = std::max(1.0, a * sr);
        dK = 1.0 - std::exp(-dDiv / std::max(1.0, d * sr));
        stage = Attack;
        pos_ = 0;
    }
    void release(double sr, double r, double rDiv = 4.0) {
        if (stage == Idle) return;
        rK = 1.0 - std::exp(-rDiv / std::max(1.0, r * sr));
        stage = Release;
    }
    void kill(double sr) { release(sr, kDeClick, 1.5); }
    float next() {
        switch (stage) {
            case Attack:
                pos_ += 1;
                if (pos_ <= dcLen_) v = start + (1e-4 - start) * (pos_ / dcLen_);
                else {
                    const double t = (pos_ - dcLen_) / aLen_;
                    if (t >= 1.0) { v = peak; stage = Decay; }
                    else if (linearAttack || aLen_ < 48) v = (dcLen_ > 0 ? 1e-4 : start) + (peak - (dcLen_ > 0 ? 1e-4 : start)) * t;
                    else v = 1e-4 * std::pow(peak / 1e-4, t);
                }
                break;
            case Decay: v += (sus - v) * dK; break;
            case Release:
                v -= v * rK;
                if (v < 1e-5) { v = 0; stage = Idle; }
                break;
            default: break;
        }
        return float(v);
    }
    bool active() const { return stage != Idle; }

private:
    double pos_ = 0, dcLen_ = 0, aLen_ = 1;
};

// A target follower (setTargetAtTime): value glides toward target with time constant tau.
struct Glide {
    double v = 0, target = 0, k = 1;
    void set(double t, double tauSec, double sr) { target = t; k = tauSec <= 0 ? 1.0 : 1.0 - std::exp(-1.0 / std::max(1.0, tauSec * sr)); }
    void jump(double t) { v = target = t; }
    double next() { v += (target - v) * k; return v; }
};

// ---- filters -----------------------------------------------------------------------------------------------------
enum class FMode { LP, HP, BP, Notch, AP, Peak };
/// Zavalishin's TPT state-variable filter (12 dB). q is the linear Q.
struct Svf {
    double ic1 = 0, ic2 = 0, g = 0, k = 1, a1 = 0, a2 = 0, a3 = 0;
    void set(double fc, double q, double sr) {
        fc = clampd(fc, 10.0, sr * 0.49);
        g = std::tan(kPi * fc / sr);
        k = 1.0 / std::max(0.05, q);
        a1 = 1.0 / (1.0 + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }
    float run(float x, FMode m) {
        const double v3 = x - ic2;
        const double v1 = a1 * ic1 + a2 * v3;
        const double v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2 * v1 - ic1;
        ic2 = 2 * v2 - ic2;
        switch (m) {
            case FMode::LP: return float(v2);
            case FMode::HP: return float(x - k * v1 - v2);
            case FMode::BP: return float(v1);
            case FMode::Notch: return float(x - k * v1);
            case FMode::AP: return float(x - 2 * k * v1);
            default: return float(x + k * v1);
        }
    }
    void reset() { ic1 = ic2 = 0; }
};
/// Web Audio's lowpass / highpass Q is a resonance in dB.
inline double qFromDb(double db) { return std::pow(10.0, db / 20.0); }

/// 4-pole transistor-ladder style low-pass with feedback resonance (0..1, ~1 self-oscillates).
struct Ladder {
    double s[4]{}, g = 0, res = 0;
    void set(double fc, double r, double sr) {
        g = 1.0 - std::exp(-kTau * clampd(fc, 10.0, sr * 0.45) / sr);
        res = clampd(r, 0.0, 1.05) * 4.0;
    }
    float run(float x, int poles = 4) {
        const double in = std::tanh(x - res * s[3]);
        s[0] += g * (in - s[0]);
        s[1] += g * (s[0] - s[1]);
        s[2] += g * (s[1] - s[2]);
        s[3] += g * (s[2] - s[3]);
        return float(s[std::clamp(poles, 1, 4) - 1]);
    }
    void reset() { s[0] = s[1] = s[2] = s[3] = 0; }
};

struct OnePole {
    double z = 0, a = 0;
    void setLp(double fc, double sr) { a = 1.0 - std::exp(-kTau * clampd(fc, 1.0, sr * 0.49) / sr); }
    float lp(float x) { z += a * (x - z); return float(z); }
    float hp(float x) { z += a * (x - z); return float(x - z); }
};

struct DcBlock {
    double x1 = 0, y1 = 0;
    float run(float x) { const double y = x - x1 + 0.995 * y1; x1 = x; y1 = y; return float(y); }
};

// ---- delay line ----------------------------------------------------------------------------------------------------
struct Delay {
    std::vector<float> buf;
    size_t w = 0;
    void init(size_t len) { buf.assign(std::max<size_t>(len, 4), 0.f); w = 0; }
    void push(float x) { buf[w] = x; w = (w + 1) % buf.size(); }
    float tap(double samples) const {  // fractional, samples behind the last push
        samples = clampd(samples, 1.0, double(buf.size() - 2));
        const double r = double(w) - samples + double(buf.size());
        const size_t i = size_t(r) % buf.size();
        const float f = float(r - std::floor(r));
        return buf[i] + (buf[(i + 1) % buf.size()] - buf[i]) * f;
    }
    void clear() { std::fill(buf.begin(), buf.end(), 0.f); }
};

/// Freeverb-style room (8 combs + 4 allpasses a side): the engines' reverb.
class Reverb {
public:
    void prepare(double sr);
    void set(double size, double damp);  // 0..1
    void process(const float* inL, const float* inR, float* outL, float* outR, int n, float wet);
    void clear();

private:
    struct Comb { std::vector<float> b; size_t i = 0; float store = 0; };
    struct All { std::vector<float> b; size_t i = 0; };
    std::array<Comb, 16> comb_;
    std::array<All, 8> all_;
    float fb_ = 0.84f, damp_ = 0.2f;
    bool ready_ = false;
};

/// The tracker's engineFx rack: drive (dry / shaped crossfade) → chorus (a modulated delay a side) → tempo delay
/// (low-passed feedback) → reverb; every stage a parallel send, so zero is a true bypass.
struct FxSettings {
    double drive = 0, chorusDepth = 0, chorusRate = 0.6, delayFb = 0, delayMix = 0, revMix = 0, revSize = 0.6, revDamp = 0.3;
    std::string delayDiv = "1/8";
};
class FxRack {
public:
    void prepare(double sr, int maxBlock = 4096);
    void set(const FxSettings& s, double bpm);
    /// In place on L / R (stereo).
    void process(float* L, float* R, int n);
    void clear();

private:
    FxSettings s_;
    double sr_ = 48000, delaySec_ = 0.25, lfoPh_ = 0;
    Delay chL_, chR_, dlL_, dlR_;
    OnePole toneL_, toneR_;
    Reverb rev_;
    std::vector<float> busL_, busR_, wL_, wR_;
    bool active_ = false;
};

// ---- voice allocation --------------------------------------------------------------------------------------------
enum class VoiceMode { Poly, Mono, Glide };
VoiceMode voiceModeFrom(const std::string& s);

}  // namespace maxdesk::synth::dsp
