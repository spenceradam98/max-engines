#include "maxdesk/dsp.hpp"

#include <algorithm>
#include <cmath>

namespace maxdesk::dsp {
namespace {
constexpr double kPi = 3.14159265358979323846;
inline double sinc(double x) { return std::fabs(x) < 1e-9 ? 1.0 : std::sin(kPi * x) / (kPi * x); }
}  // namespace

AudioBuffer resampleVariable(const AudioBuffer& in, double outRate, const std::function<double(size_t)>& pitchAt,
                             size_t maxOutFrames) {
    constexpr int kLobes = 4;
    AudioBuffer out;
    out.sampleRate = outRate;
    out.data.resize(size_t(in.channels()));
    const size_t inFrames = in.frames();
    if (!inFrames) return out;
    const double rateStep = in.sampleRate / outRate;
    const size_t reserve = maxOutFrames ? maxOutFrames : size_t(double(inFrames) / rateStep) + 16;
    for (auto& ch : out.data) ch.reserve(reserve);

    double p = 0.0;
    size_t n = 0;
    while (p < double(inFrames) && (!maxOutFrames || n < maxOutFrames)) {
        const double step = std::max(1e-6, pitchAt(n) * rateStep);
        const double scale = std::max(1.0, step);  // widen kernel when decimating
        const int half = int(std::ceil(kLobes * scale));
        const long base = long(std::floor(p));
        double wsum = 0.0;
        // Weights are shared across channels.
        double w[512];
        const int taps = std::min(2 * half, 512);
        for (int t = 0; t < taps; ++t) {
            const long j = base - half + 1 + t;
            const double x = (p - double(j)) / scale;
            w[t] = (std::fabs(x) < kLobes) ? sinc(x) * sinc(x / kLobes) : 0.0;
            wsum += w[t];
        }
        const double norm = wsum != 0.0 ? 1.0 / wsum : 0.0;
        for (int c = 0; c < in.channels(); ++c) {
            const auto& src = in.data[size_t(c)];
            double acc = 0.0;
            for (int t = 0; t < taps; ++t) {
                const long j = base - half + 1 + t;
                if (j >= 0 && j < long(inFrames)) acc += w[t] * src[size_t(j)];
            }
            out.data[size_t(c)].push_back(float(acc * norm));
        }
        p += step;
        ++n;
    }
    return out;
}

AudioBuffer resample(const AudioBuffer& in, double outRate) {
    if (std::fabs(in.sampleRate - outRate) < 1e-6) return in;
    return resampleVariable(in, outRate, [](size_t) { return 1.0; });
}

void Svf::set(Mode m, double cutoffHz, double resonance, double sr) {
    mode_ = m;
    cutoffHz = std::clamp(cutoffHz, 10.0, 0.45 * sr);
    const double g = std::tan(kPi * cutoffHz / sr);
    k_ = 2.0 - 2.0 * std::clamp(resonance, 0.0, 0.98);  // k = 1/Q; res 0 → Q 0.5, res→1 → self-osc
    a1_ = 1.0 / (1.0 + g * (g + k_));
    a2_ = g * a1_;
    a3_ = g * a2_;
}

float Svf::process(float x) {
    const double v0 = x;
    const double v3 = v0 - ic2_;
    const double v1 = a1_ * ic1_ + a2_ * v3;
    const double v2 = ic2_ + a2_ * ic1_ + a3_ * v3;
    ic1_ = 2.0 * v1 - ic1_;
    ic2_ = 2.0 * v2 - ic2_;
    switch (mode_) {
        case Mode::LowPass: return float(v2);
        case Mode::BandPass: return float(v1);
        case Mode::HighPass: default: return float(v0 - k_ * v1 - v2);
    }
}

void EnvFollower::set(double attackMs, double releaseMs, double sr) {
    att_ = std::exp(-1.0 / (std::max(attackMs, 0.01) * 0.001 * sr));
    rel_ = std::exp(-1.0 / (std::max(releaseMs, 0.01) * 0.001 * sr));
}

bool isZeroCrossing(const AudioBuffer& buf, size_t pos) {
    if (pos == 0 || pos >= buf.frames()) return true;  // buffer edges count as silent boundaries
    float a = 0, b = 0;
    for (const auto& ch : buf.data) { a += ch[pos - 1]; b += ch[pos]; }
    return (a <= 0 && b >= 0) || (a >= 0 && b <= 0);
}

size_t snapToZeroCrossing(const AudioBuffer& buf, size_t pos, size_t radius, bool backwardOnly) {
    const size_t n = buf.frames();
    if (n == 0) return 0;
    pos = std::min(pos, n - 1);
    const size_t lo = pos > radius ? pos - radius : 0;
    const size_t hi = backwardOnly ? pos : std::min(n - 1, pos + radius);
    size_t best = pos;
    float bestCost = 1e30f;
    for (size_t i = std::max<size_t>(lo, 1); i <= hi; ++i) {
        if (!isZeroCrossing(buf, i)) continue;
        float mag = 0;
        for (const auto& ch : buf.data) mag += std::fabs(ch[i]);
        // Tiny distance penalty so equal-magnitude crossings prefer the one closest to the requested point.
        const float dist = float(i > pos ? i - pos : pos - i) / float(radius + 1);
        const float cost = mag + 1e-4f * dist;
        if (cost < bestCost) { bestCost = cost; best = i; }
    }
    return best;
}

void fadeIn(AudioBuffer& buf, size_t frames) {
    frames = std::min(frames, buf.frames());
    for (auto& ch : buf.data)
        for (size_t i = 0; i < frames; ++i) ch[i] *= float(i) / float(frames);
}

void fadeOut(AudioBuffer& buf, size_t frames) {
    const size_t n = buf.frames();
    frames = std::min(frames, n);
    for (auto& ch : buf.data)
        for (size_t i = 0; i < frames; ++i) ch[n - 1 - i] *= float(i) / float(frames);
}

float normalizePeak(AudioBuffer& buf, float targetDb) {
    const float pk = buf.peak();
    if (pk < 1e-9f) return 0.f;
    const float g = dbToGain(targetDb) / pk;
    buf.applyGain(g);
    return gainToDb(g);
}

float normalizeRms(AudioBuffer& buf, float targetDb, float peakCeilingDb) {
    const float r = buf.rms();
    const float pk = buf.peak();
    if (r < 1e-9f) return 0.f;
    float g = dbToGain(targetDb) / r;
    g = std::min(g, dbToGain(peakCeilingDb) / pk);  // never clip
    buf.applyGain(g);
    return gainToDb(g);
}

std::vector<float> rmsFramesDb(const std::vector<float>& x, size_t win, size_t hop) {
    std::vector<float> out;
    if (x.empty() || !win || !hop) return out;
    out.reserve(x.size() / hop + 1);
    for (size_t s = 0; s < x.size(); s += hop) {
        const size_t e = std::min(x.size(), s + win);
        double acc = 0;
        for (size_t i = s; i < e; ++i) acc += double(x[i]) * x[i];
        const double ms = acc / double(std::max<size_t>(1, e - s));
        out.push_back(ms > 1e-24 ? float(10.0 * std::log10(ms)) : -240.f);
    }
    return out;
}

}  // namespace maxdesk::dsp
