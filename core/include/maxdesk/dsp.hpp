// MaxDesk core — shared DSP building blocks.
#pragma once
#include <cstddef>
#include <functional>
#include <vector>

#include "maxdesk/audio_buffer.hpp"

namespace maxdesk::dsp {

/// Lanczos-4 resampling with optional time-varying pitch. `pitchAt(outFrame)` returns the playback-speed ratio
/// (2.0 = one octave up, 1.0 = unchanged). The kernel widens when the read step exceeds 1 (anti-alias).
AudioBuffer resampleVariable(const AudioBuffer& in, double outRate, const std::function<double(size_t)>& pitchAt,
                             size_t maxOutFrames = 0);
/// Constant-rate convenience (pitch preserved; only the rate changes).
AudioBuffer resample(const AudioBuffer& in, double outRate);

/// Topology-preserving-transform state-variable filter (Zavalishin/Simper), 12 dB/oct.
class Svf {
public:
    enum class Mode { LowPass, HighPass, BandPass };
    void set(Mode m, double cutoffHz, double resonance, double sampleRate);
    void reset() { ic1_ = ic2_ = 0; }
    float process(float x);

private:
    Mode mode_ = Mode::LowPass;
    double a1_ = 0, a2_ = 0, a3_ = 0, k_ = 2, ic1_ = 0, ic2_ = 0;
};

/// Peak envelope follower with separate attack / release time constants.
class EnvFollower {
public:
    void set(double attackMs, double releaseMs, double sampleRate);
    float process(float rectified) {
        const double c = rectified > env_ ? att_ : rel_;
        env_ = rectified + c * (env_ - rectified);
        return static_cast<float>(env_);
    }
    void reset(float v = 0.f) { env_ = v; }

private:
    double att_ = 0, rel_ = 0, env_ = 0;
};

/// Nearest zero crossing to `pos` within ±radius. Crossings are found on the channel sum, then ranked by Σ|ch|
/// so stereo files get the quietest common point. backwardOnly keeps starts from cutting into transients.
size_t snapToZeroCrossing(const AudioBuffer& buf, size_t pos, size_t radius, bool backwardOnly);
bool isZeroCrossing(const AudioBuffer& buf, size_t pos);

void fadeIn(AudioBuffer& buf, size_t frames);
void fadeOut(AudioBuffer& buf, size_t frames);
/// Scales so that peak == targetDb. Returns applied gain (dB). No-op for silent buffers.
float normalizePeak(AudioBuffer& buf, float targetDb);
float normalizeRms(AudioBuffer& buf, float targetDb, float peakCeilingDb = -0.1f);

/// RMS in dB for consecutive frames (window `win`, hop `hop`) of a mono signal.
std::vector<float> rmsFramesDb(const std::vector<float>& x, size_t win, size_t hop);

}  // namespace maxdesk::dsp
