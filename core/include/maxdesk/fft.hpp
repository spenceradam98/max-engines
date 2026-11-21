// MaxDesk core — small radix-2 FFT with cached plan (no external deps, WASM-friendly).
#pragma once
#include <complex>
#include <cstddef>
#include <vector>

namespace maxdesk {

class Fft {
public:
    explicit Fft(size_t n);  // n must be a power of two
    size_t size() const { return n_; }
    void forward(std::vector<std::complex<float>>& buf) const;  // in-place, size n
    /// Hann-windowed magnitude spectrum of frame[0..n) → mags[0..n/2].
    void magnitudes(const float* frame, std::vector<float>& mags) const;
    const std::vector<float>& window() const { return window_; }

private:
    size_t n_;
    std::vector<size_t> bitrev_;
    std::vector<std::complex<float>> twiddle_;
    std::vector<float> window_;
    mutable std::vector<std::complex<float>> scratch_;
};

inline size_t nextPow2(size_t x) {
    size_t p = 1;
    while (p < x) p <<= 1;
    return p;
}

}  // namespace maxdesk
