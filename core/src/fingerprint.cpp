#include "maxdesk/fingerprint.hpp"

#include <algorithm>
#include <array>
#include <bitset>
#include <cmath>
#include <functional>
#include <map>
#include <set>

#include "maxdesk/dsp.hpp"
#include "maxdesk/fft.hpp"
#include "maxdesk/wav_io.hpp"

namespace maxdesk {

uint64_t pcmHash(const AudioBuffer& buf) {
    const auto pcm = toPcm16(buf, false);
    const size_t ch = size_t(std::max(1, buf.channels()));
    size_t first = 0, last = pcm.size() / ch;
    auto frameSilent = [&](size_t f) {
        for (size_t c = 0; c < ch; ++c) if (pcm[f * ch + c] != 0) return false;
        return true;
    };
    while (first < last && frameSilent(first)) ++first;
    while (last > first && frameSilent(last - 1)) --last;
    uint64_t h = fnv1a64(&ch, sizeof ch);
    if (last > first) h = fnv1a64(pcm.data() + first * ch, (last - first) * ch * sizeof(int16_t), h);
    return h;
}

Fingerprint perceptualFingerprint(const AudioBuffer& buf, size_t maxFrames) {
    Fingerprint fp;
    fp.durationSec = buf.durationSec();
    if (buf.empty()) return fp;
    AudioBuffer mono(1, 0, buf.sampleRate);
    mono.data[0] = buf.mono();
    // Skip leading silence so offset copies align.
    const auto& m = mono.data[0];
    float pk = 0;
    for (float v : m) pk = std::max(pk, std::fabs(v));
    size_t s0 = 0;
    while (s0 < m.size() && std::fabs(m[s0]) < pk * 0.01f) ++s0;
    mono = mono.region(s0, m.size());
    const AudioBuffer lo = dsp::resample(mono, 11025.0);
    const auto& x = lo.data[0];
    constexpr size_t N = 512, hop = 128;
    constexpr int kBands = 33;
    const Fft fft(N);
    std::vector<float> frame(N), mags;
    double edges[kBands + 1];
    // 60 Hz – 5 kHz: unlike music ID, drum one-shots live in the low bands (a kick has nothing above 300 Hz).
    for (int b = 0; b <= kBands; ++b) edges[b] = 60.0 * std::pow(5000.0 / 60.0, double(b) / kBands);
    std::vector<std::array<double, kBands>> E;
    for (size_t s = 0; s + N <= std::max(x.size(), N) && E.size() < maxFrames + 1; s += hop) {
        for (size_t i = 0; i < N; ++i) frame[i] = s + i < x.size() ? x[s + i] : 0.f;
        fft.magnitudes(frame.data(), mags);
        std::array<double, kBands> e{};
        for (size_t k = 1; k < mags.size(); ++k) {
            const double hz = double(k) * 11025.0 / double(N);
            for (int b = 0; b < kBands; ++b)
                if (hz >= edges[b] && hz < edges[b + 1]) { e[size_t(b)] += double(mags[k]) * mags[k]; break; }
        }
        E.push_back(e);
        if (s + N >= x.size()) break;
    }
    // Drop trailing near-silent frames: their band signs are quantisation noise and differ between copies.
    double maxE = 0;
    std::vector<double> frameE(E.size(), 0);
    for (size_t t = 0; t < E.size(); ++t) { for (double v : E[t]) frameE[t] += v; maxE = std::max(maxE, frameE[t]); }
    while (E.size() > 4 && frameE[E.size() - 1] < maxE * 1e-5) { E.pop_back(); }
    for (size_t t = 1; t < E.size(); ++t) {
        uint32_t bits = 0;
        for (int b = 0; b < 32; ++b) {
            const double d = (E[t][size_t(b)] - E[t][size_t(b) + 1]) - (E[t - 1][size_t(b)] - E[t - 1][size_t(b) + 1]);
            // Dead zone: differences at the quantisation-noise level would flip between copies; treat them as 0.
            if (d > 1e-7 * (frameE[t] + frameE[t - 1])) bits |= 1u << b;
        }
        fp.bits.push_back(bits);
    }
    return fp;
}

float fingerprintSimilarity(const Fingerprint& a, const Fingerprint& b, int maxShift) {
    if (a.bits.empty() || b.bits.empty()) return 0.f;
    // Durations differing by >10% are not duplicates regardless of the prefix match.
    const double da = a.durationSec, db = b.durationSec;
    if (std::max(da, db) > 0 && std::fabs(da - db) / std::max(da, db) > 0.10) return 0.f;
    float best = 0.f;
    for (int sh = -maxShift; sh <= maxShift; ++sh) {
        size_t errors = 0, count = 0;
        for (size_t i = 0; i < a.bits.size(); ++i) {
            const long j = long(i) + sh;
            if (j < 0 || j >= long(b.bits.size())) continue;
            errors += std::bitset<32>(a.bits[i] ^ b.bits[size_t(j)]).count();
            ++count;
        }
        if (count < std::min<size_t>(4, std::min(a.bits.size(), b.bits.size()))) continue;
        best = std::max(best, 1.f - float(errors) / float(count * 32));
    }
    return best;
}

void DuplicateDetector::add(const std::string& id, uint64_t hash, const Fingerprint& fp, double quality) {
    const size_t idx = entries_.size();
    entries_.push_back({id, hash, fp, quality});
    byHash_[hash].push_back(idx);
    // LSH: bucket by the 2nd sub-fingerprint (first is attack-transition-sensitive) masked to its upper 16 bits.
    if (fp.bits.size() > 2) byLsh_[fp.bits[1] >> 16].push_back(idx);
}

std::vector<DuplicateGroup> DuplicateDetector::groups() const {
    // Union-find over exact-hash matches and perceptual near matches, so a near copy joins an exact group.
    const size_t n = entries_.size();
    std::vector<size_t> parent(n);
    for (size_t i = 0; i < n; ++i) parent[i] = i;
    std::function<size_t(size_t)> root = [&](size_t i) { return parent[i] == i ? i : parent[i] = root(parent[i]); };
    auto unite = [&](size_t a, size_t b) { parent[root(a)] = root(b); };
    for (const auto& [h, ids] : byHash_) for (size_t i = 1; i < ids.size(); ++i) unite(ids[0], ids[i]);
    std::vector<float> minSim(n, 1.f);
    auto tryPair = [&](size_t a, size_t b) {
        if (entries_[a].hash == entries_[b].hash || root(a) == root(b)) return;
        const float sim = fingerprintSimilarity(entries_[a].fp, entries_[b].fp);
        if (sim >= nearThreshold_) { unite(a, b); minSim[a] = std::min(minSim[a], sim); minSim[b] = std::min(minSim[b], sim); }
    };
    // One representative per exact-hash class keeps brute force cheap.
    std::vector<size_t> reps;
    for (const auto& [h, ids] : byHash_) reps.push_back(ids[0]);
    if (reps.size() <= 3000) {
        for (size_t a = 0; a < reps.size(); ++a)
            for (size_t b = a + 1; b < reps.size(); ++b) tryPair(reps[a], reps[b]);
    } else {
        for (const auto& [k, ids] : byLsh_)
            for (size_t a = 0; a < ids.size(); ++a)
                for (size_t b = a + 1; b < ids.size(); ++b) tryPair(ids[a], ids[b]);
    }
    std::map<size_t, std::vector<size_t>> comps;
    for (size_t i = 0; i < n; ++i) comps[root(i)].push_back(i);
    std::vector<DuplicateGroup> out;
    for (auto& [r, ids] : comps) {
        if (ids.size() < 2) continue;
        std::stable_sort(ids.begin(), ids.end(), [&](size_t a, size_t b) { return entries_[a].quality > entries_[b].quality; });
        DuplicateGroup g;
        const size_t keeper = ids[0];
        g.keeper = entries_[keeper].id;
        g.exact = true;
        for (size_t i = 1; i < ids.size(); ++i) {
            g.members.push_back(entries_[ids[i]].id);
            const bool ex = entries_[ids[i]].hash == entries_[keeper].hash;
            g.memberExact.push_back(ex);
            if (!ex) { g.exact = false; g.similarity = std::min(g.similarity, minSim[ids[i]]); }
        }
        out.push_back(std::move(g));
    }
    return out;
}

}  // namespace maxdesk
