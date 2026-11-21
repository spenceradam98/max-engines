// MaxDesk core — planar float audio buffer shared by every module.
#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace maxdesk {

constexpr const char* kAppName = "Max Sample";
constexpr const char* kAppVersion = "0.6.0";

struct Error : std::runtime_error {
    using std::runtime_error::runtime_error;
};

/// Planar float audio. All DSP/analysis operates on this type; file I/O is a separate layer
/// so the same code runs natively and in WASM (where buffers arrive from JS).
struct AudioBuffer {
    double sampleRate = 44100.0;
    std::vector<std::vector<float>> data;  // data[channel][frame]

    AudioBuffer() = default;
    AudioBuffer(int channels, size_t frames, double sr)
        : sampleRate(sr), data(static_cast<size_t>(channels), std::vector<float>(frames, 0.f)) {}

    int channels() const { return static_cast<int>(data.size()); }
    size_t frames() const { return data.empty() ? 0 : data[0].size(); }
    double durationSec() const { return sampleRate > 0 ? static_cast<double>(frames()) / sampleRate : 0.0; }
    bool empty() const { return frames() == 0; }

    /// Equal-weight mixdown.
    std::vector<float> mono() const;
    /// Copy of frames [start, end).
    AudioBuffer region(size_t start, size_t end) const;
    float peak() const;
    float rms() const;
    void applyGain(float g);
    void resizeFrames(size_t n);
};

inline float dbToGain(float db) { return std::pow(10.f, db / 20.f); }
inline float gainToDb(float g) { return g > 1e-12f ? 20.f * std::log10(g) : -240.f; }

/// 64-bit FNV-1a; used for ids and hashes that must be stable across platforms.
uint64_t fnv1a64(const void* data, size_t len, uint64_t seed = 0xcbf29ce484222325ull);
std::string hex64(uint64_t v);

}  // namespace maxdesk
