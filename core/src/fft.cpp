#include "maxdesk/fft.hpp"

#include <cmath>

#include "maxdesk/audio_buffer.hpp"

namespace maxdesk {

Fft::Fft(size_t n) : n_(n), bitrev_(n), twiddle_(n / 2), window_(n), scratch_(n) {
    if (n < 2 || (n & (n - 1))) throw Error("FFT size must be a power of two");
    size_t bits = 0;
    while ((size_t(1) << bits) < n) ++bits;
    for (size_t i = 0; i < n; ++i) {
        size_t r = 0;
        for (size_t b = 0; b < bits; ++b)
            if (i & (size_t(1) << b)) r |= size_t(1) << (bits - 1 - b);
        bitrev_[i] = r;
    }
    const double pi = 3.14159265358979323846;
    for (size_t k = 0; k < n / 2; ++k) twiddle_[k] = std::polar(1.0f, static_cast<float>(-2.0 * pi * double(k) / double(n)));
    for (size_t i = 0; i < n; ++i) window_[i] = static_cast<float>(0.5 - 0.5 * std::cos(2.0 * pi * double(i) / double(n)));
}

void Fft::forward(std::vector<std::complex<float>>& a) const {
    for (size_t i = 0; i < n_; ++i)
        if (i < bitrev_[i]) std::swap(a[i], a[bitrev_[i]]);
    for (size_t len = 2; len <= n_; len <<= 1) {
        const size_t half = len / 2, step = n_ / len;
        for (size_t i = 0; i < n_; i += len)
            for (size_t j = 0; j < half; ++j) {
                const std::complex<float> t = a[i + j + half] * twiddle_[j * step];
                a[i + j + half] = a[i + j] - t;
                a[i + j] += t;
            }
    }
}

void Fft::magnitudes(const float* frame, std::vector<float>& mags) const {
    for (size_t i = 0; i < n_; ++i) scratch_[i] = {frame[i] * window_[i], 0.f};
    forward(scratch_);
    mags.resize(n_ / 2 + 1);
    for (size_t k = 0; k <= n_ / 2; ++k) mags[k] = std::abs(scratch_[k]);
}

}  // namespace maxdesk
