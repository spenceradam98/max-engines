#include "maxdesk/audio_buffer.hpp"

#include <algorithm>
#include <cstdio>

namespace maxdesk {

std::vector<float> AudioBuffer::mono() const {
    const size_t n = frames();
    std::vector<float> out(n, 0.f);
    if (data.empty()) return out;
    const float w = 1.f / static_cast<float>(data.size());
    for (const auto& ch : data)
        for (size_t i = 0; i < n; ++i) out[i] += ch[i] * w;
    return out;
}

AudioBuffer AudioBuffer::region(size_t start, size_t end) const {
    end = std::min(end, frames());
    start = std::min(start, end);
    AudioBuffer out;
    out.sampleRate = sampleRate;
    out.data.reserve(data.size());
    for (const auto& ch : data) out.data.emplace_back(ch.begin() + static_cast<long>(start), ch.begin() + static_cast<long>(end));
    return out;
}

float AudioBuffer::peak() const {
    float p = 0.f;
    for (const auto& ch : data)
        for (float s : ch) p = std::max(p, std::fabs(s));
    return p;
}

float AudioBuffer::rms() const {
    double acc = 0;
    size_t n = 0;
    for (const auto& ch : data) {
        for (float s : ch) acc += static_cast<double>(s) * s;
        n += ch.size();
    }
    return n ? static_cast<float>(std::sqrt(acc / static_cast<double>(n))) : 0.f;
}

void AudioBuffer::applyGain(float g) {
    for (auto& ch : data)
        for (float& s : ch) s *= g;
}

void AudioBuffer::resizeFrames(size_t n) {
    for (auto& ch : data) ch.resize(n, 0.f);
}

uint64_t fnv1a64(const void* data, size_t len, uint64_t h) {
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < len; ++i) {
        h ^= p[i];
        h *= 0x100000001b3ull;
    }
    return h;
}

std::string hex64(uint64_t v) {
    char buf[17];
    std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(v));
    return buf;
}

}  // namespace maxdesk
