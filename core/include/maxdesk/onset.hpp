// MaxDesk core — log-compressed spectral-flux onset detection with adaptive threshold.
#pragma once
#include <cstddef>
#include <vector>

namespace maxdesk {

struct OnsetOptions {
    size_t fftSize = 1024;
    size_t hop = 256;
    float logCompression = 100.f;   // γ in log(1 + γ|X|)
    float delta = 0.07f;            // threshold above local mean, relative to max novelty
    float sensitivity = 1.0f;       // >1 detects more (divides delta)
    size_t meanRadius = 8;          // frames each side for the local mean
    float minInterOnsetMs = 45.f;   // jungle ghost notes survive at ~45 ms
};

struct OnsetResult {
    std::vector<float> novelty;      // normalised 0..1, one value per hop
    double frameRate = 0;            // novelty frames per second
    size_t hop = 0;
    std::vector<size_t> onsets;      // refined sample positions (attack start, pre zero-cross snap)
    std::vector<float> strengths;    // novelty peak value per onset
};

OnsetResult detectOnsets(const std::vector<float>& mono, double sampleRate, const OnsetOptions& opt = {});

/// Time-domain refinement: finds the steepest energy rise near `approx`, then backtracks to the foot of the attack.
size_t refineOnset(const std::vector<float>& mono, size_t approx, double sampleRate, size_t searchBack, size_t searchFwd);

}  // namespace maxdesk
