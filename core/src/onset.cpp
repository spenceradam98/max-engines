#include "maxdesk/onset.hpp"

#include <algorithm>
#include <cmath>

#include "maxdesk/fft.hpp"

namespace maxdesk {

OnsetResult detectOnsets(const std::vector<float>& x, double sr, const OnsetOptions& opt) {
    OnsetResult r;
    r.hop = opt.hop;
    r.frameRate = sr / double(opt.hop);
    if (x.empty()) return r;
    const size_t N = opt.fftSize;
    const Fft fft(N);
    const size_t numFrames = x.size() / opt.hop + 1;
    std::vector<float> frame(N), mags, prev(N / 2 + 1, 0.f);
    r.novelty.resize(numFrames, 0.f);

    for (size_t t = 0; t < numFrames; ++t) {
        // Frame t is centred on sample t*hop.
        const long start = long(t * opt.hop) - long(N / 2);
        for (size_t i = 0; i < N; ++i) {
            const long j = start + long(i);
            frame[i] = (j >= 0 && j < long(x.size())) ? x[size_t(j)] : 0.f;
        }
        fft.magnitudes(frame.data(), mags);
        double flux = 0;
        for (size_t k = 1; k < mags.size(); ++k) {
            const float m = std::log1p(opt.logCompression * mags[k]);
            const float d = m - prev[k];
            if (d > 0) flux += d;
            prev[k] = m;
        }
        r.novelty[t] = float(flux);
    }
    const float mx = *std::max_element(r.novelty.begin(), r.novelty.end());
    if (mx <= 0) return r;
    for (float& v : r.novelty) v /= mx;

    const float delta = opt.delta / std::max(0.05f, opt.sensitivity);
    const size_t minGap = size_t(std::max(1.0, opt.minInterOnsetMs * 0.001 * r.frameRate));
    std::vector<size_t> peaks;
    for (size_t t = 0; t < numFrames; ++t) {
        const size_t lo = t > opt.meanRadius ? t - opt.meanRadius : 0;
        const size_t hi = std::min(numFrames - 1, t + opt.meanRadius);
        double mean = 0;
        for (size_t i = lo; i <= hi; ++i) mean += r.novelty[i];
        mean /= double(hi - lo + 1);
        if (r.novelty[t] < mean + delta) continue;
        bool isMax = true;
        for (size_t i = (t > 3 ? t - 3 : 0); i <= std::min(numFrames - 1, t + 3); ++i)
            if (r.novelty[i] > r.novelty[t] || (r.novelty[i] == r.novelty[t] && i < t)) { isMax = false; break; }
        if (!isMax) continue;
        if (!peaks.empty() && t - peaks.back() < minGap) {
            if (r.novelty[t] > r.novelty[peaks.back()]) peaks.back() = t;  // keep the stronger of two close peaks
            continue;
        }
        peaks.push_back(t);
    }
    size_t lastPos = 0;
    for (size_t t : peaks) {
        const size_t approx = t * opt.hop;
        size_t pos = refineOnset(x, approx, sr, N / 2, N / 4);
        if (!r.onsets.empty() && pos <= lastPos) continue;
        r.onsets.push_back(pos);
        r.strengths.push_back(r.novelty[t]);
        lastPos = pos;
    }
    return r;
}

size_t refineOnset(const std::vector<float>& x, size_t approx, double sr, size_t searchBack, size_t searchFwd) {
    if (x.empty()) return 0;
    const size_t L = std::max<size_t>(8, size_t(sr / 1000.0));  // ~1 ms
    const size_t lo = approx > searchBack ? approx - searchBack : 0;
    const size_t hi = std::min(x.size() - 1, approx + searchFwd);
    if (hi <= lo + L) return std::min(approx, x.size() - 1);
    // Running ~1 ms mean-abs envelope over [lo, hi].
    std::vector<float> env(hi - lo + 1, 0.f);
    double acc = 0;
    for (size_t i = lo; i <= hi; ++i) {
        acc += std::fabs(x[i]);
        if (i >= lo + L) acc -= std::fabs(x[i - L]);
        env[i - lo] = float(acc / double(L));
    }
    size_t riseAt = L;
    float bestRise = -1;
    for (size_t i = L; i < env.size(); ++i) {
        const float rise = env[i] - env[i - L];
        if (rise > bestRise) { bestRise = rise; riseAt = i; }
    }
    // Local peak after the rise, then walk back to the attack foot (≤ 10% of that peak or a local minimum).
    float pk = env[riseAt];
    for (size_t i = riseAt; i < std::min(env.size(), riseAt + L); ++i) pk = std::max(pk, env[i]);
    size_t i = riseAt;
    while (i > 0 && env[i - 1] <= env[i] && env[i] > 0.1f * pk) --i;
    // env is a trailing window: the actual first loud sample is ~L earlier than the envelope's rise point.
    const size_t pos = lo + (i > L ? i - L : 0);
    // First sample in [pos, lo+riseAt] that exceeds 5% of the peak amplitude marks the foot precisely.
    const size_t end = std::min(x.size() - 1, lo + riseAt);
    for (size_t s = pos; s <= end; ++s)
        if (std::fabs(x[s]) > 0.05f * pk * 1.5f) return s;
    return pos;
}

}  // namespace maxdesk
