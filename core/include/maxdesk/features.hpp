// MaxDesk core — DSP feature extraction for categorisation, tuning and tempo.
#pragma once
#include <array>
#include <string>
#include <vector>

#include "maxdesk/audio_buffer.hpp"
#include "maxdesk/onset.hpp"

namespace maxdesk {

struct PitchEstimate {
    float hz = 0.f;
    float confidence = 0.f;  // 1 - YIN aperiodicity at the chosen lag
};

struct TempoEstimate {
    double bpm = 0;
    float confidence = 0.f;  // normalised autocorrelation at the beat lag
    double beats = 0;        // duration expressed in beats
};

struct FeatureOptions {
    bool pitch = true;
    bool key = true;
    bool tempo = true;
    double bpmMin = 70, bpmMax = 180;  // genre window; jungle sets often use 150-180
    OnsetOptions onset;
};

struct Features {
    // Time domain
    double durationSec = 0;
    double activeSec = 0;          // above -60 dB re peak
    float peakDb = -240, rmsDb = -240, crestDb = 0;
    float zcr = 0;                 // crossings per sample (0..1)
    float attackMs = 0;            // 10% → 90% of the (10 ms smoothed) envelope peak
    float firstPeakMs = 0;         // start → first envelope peak ≥ 50% (hits: a few ms; swells: long)
    float transientSharpness = 0;  // 0..1, 1 = instantaneous attack
    float decayMs = 0;             // peak → final fall below -20 dB re peak
    float sustainRatio = 0;        // mean env (peak+50ms .. end) / peak env
    bool reversedEnvelope = false; // peak in last third + slow attack → reversed / swell
    int attackBursts = 0;          // envelope peaks in the first 60 ms (claps ≈ 3-4, snares ≈ 1)
    // Spectral (energy-weighted over active frames)
    float centroidHz = 0, attackCentroidHz = 0, bodyCentroidHz = 0;
    float rolloffHz = 0;           // 85% energy rolloff
    float flatness = 0;            // 0 tonal … 1 white noise
    float bandLow = 0, bandLowMid = 0, bandMid = 0, bandHigh = 0;  // energy fractions <150, <800, <5k, ≥5k Hz
    std::array<float, 24> spectralEnvelope{};  // dB re loudest band, log-spaced 40 Hz – 16 kHz
    // Tonal
    float pitchHz = 0, pitchConfidence = 0;
    int midiNote = -1;
    float centsOffset = 0;
    std::array<float, 12> chroma{};  // normalised, C = 0
    int key = -1;                    // 0..11 major (C..B), 12..23 minor
    float keyConfidence = 0;
    int chordness = 0;               // strong pitch classes (≥ 3 → chord stab)
    // Rhythm
    int onsetCount = 0;
    float onsetRate = 0;             // onsets / second
    double bpm = 0;
    float bpmConfidence = 0;
    double beats = 0;
};

Features extractFeatures(const AudioBuffer& buf, const FeatureOptions& opt = {});

PitchEstimate estimatePitchYin(const std::vector<float>& x, double sr, size_t start, size_t window,
                               float fminHz = 30.f, float fmaxHz = 2000.f);
/// Median YIN over several frames after the attack. Used by harmonic tuning.
PitchEstimate estimateFundamental(const AudioBuffer& buf, float fminHz = 30.f, float fmaxHz = 2000.f);
/// Lifts a YIN estimate by octaves until the partial actually carries energy (chords, filtered fundamentals).
float correctMissingFundamental(const std::vector<float>& mono, double sr, float f0);
TempoEstimate estimateTempo(const std::vector<float>& novelty, double frameRate, double durationSec,
                            double bpmMin, double bpmMax);

std::string keyName(int key);         // "C maj", "F# min"
std::string midiNoteName(int note);   // "C4" (MIDI 60)
inline float hzToMidi(float hz) { return 69.f + 12.f * std::log2(hz / 440.f); }
inline float midiToHz(float m) { return 440.f * std::pow(2.f, (m - 69.f) / 12.f); }

}  // namespace maxdesk
