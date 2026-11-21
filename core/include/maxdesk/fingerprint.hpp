// MaxDesk core — exact and perceptual audio fingerprints + duplicate grouping.
#pragma once
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "maxdesk/audio_buffer.hpp"

namespace maxdesk {

/// Exact content hash: 16-bit-quantised interleaved PCM with leading/trailing digital silence removed, plus
/// channel count. Identical audio in different containers / with different metadata hashes the same.
uint64_t pcmHash(const AudioBuffer& buf);

/// Haitsma-Kalker style: 33 log bands (60 Hz – 5 kHz) at 11025 Hz, 32-bit sub-fingerprint per 11.6 ms hop.
/// Invariant to gain, sample rate, bit depth and mild EQ.
struct Fingerprint {
    std::vector<uint32_t> bits;
    double durationSec = 0;
};
Fingerprint perceptualFingerprint(const AudioBuffer& buf, size_t maxFrames = 512);
/// 1 − bit error rate at the best alignment within ±maxShift frames (0..1).
float fingerprintSimilarity(const Fingerprint& a, const Fingerprint& b, int maxShift = 3);

struct DuplicateGroup {
    std::string keeper;               // id of the representative (first seen / highest quality)
    std::vector<std::string> members; // other ids
    std::vector<bool> memberExact;    // per member: identical audio to the keeper (vs perceptual match)
    bool exact = true;                // false = group contains perceptual near-duplicates
    float similarity = 1.f;
};

class DuplicateDetector {
public:
    explicit DuplicateDetector(float nearThreshold = 0.88f) : nearThreshold_(nearThreshold) {}
    /// quality ranks keepers (e.g. bit depth × rate); higher wins.
    void add(const std::string& id, uint64_t exactHash, const Fingerprint& fp, double quality = 0);
    std::vector<DuplicateGroup> groups() const;

private:
    struct Entry { std::string id; uint64_t hash; Fingerprint fp; double quality; };
    float nearThreshold_;
    std::vector<Entry> entries_;
    std::unordered_map<uint64_t, std::vector<size_t>> byHash_;
    std::unordered_map<uint32_t, std::vector<size_t>> byLsh_;  // bucket on a stable sub-fingerprint
};

}  // namespace maxdesk
