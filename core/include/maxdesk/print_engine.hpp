// MaxDesk core — destructive per-pad print engine (bakes micro-DSP into PCM before export).
//
// Fixed chain (per layer):  trim → reverse → pitch stage [semis + harmonic correction + bend, one Lanczos pass,
//                           also converts to the output rate] → transient shaper → bi-directional filter →
//                           decay (T60) + silent-tail cut → layer gain/pan
// Then (per pad):           layer policy (mix / loudest / each) → pad normalize (pre-crush gain staging) →
//                           12-bit bake (1..4 passes of [anti-alias LPF → rate reduction → quantise]) →
//                           final peak normalize (re-snapped to the bake grid)
#pragma once
#include <functional>
#include <string>
#include <vector>

#include "maxdesk/audio_buffer.hpp"
#include "maxdesk/kit.hpp"

namespace maxdesk {

struct PrintOptions {
    double outputRate = 44100.0;
    bool allowNativeRate = true;   // honour BitcrushParams::nativeRate (ES2 plays any rate correctly)
    bool finalNormalize = true;
    float finalPeakDb = -0.3f;
    float tailCutDb = -90.f;       // relative to peak; trailing audio below is removed (RAM saver)
    enum class LayerPolicy { Auto, Mix, Loudest, Each } layerPolicy = LayerPolicy::Auto;  // Auto: Stack→Mix else Loudest
};

struct PrintReport {
    float detectedF0 = 0.f;
    float harmonicCorrectionSemis = 0.f;
    float preCrushGainDb = 0.f, finalGainDb = 0.f;
    double outputRate = 0;
    size_t framesIn = 0, framesOut = 0;
    bool crushed = false;          // writer should skip dither: the signal is already requantised
    int bitDepth = 0;              // bake grid (0 = not baked)
    int bakePasses = 0;
    double bakeRate = 0;           // reduced-to rate (0 = no rate reduction)
    std::vector<std::string> notes;
};

/// Single-layer chain (everything up to the pad-level stages).
AudioBuffer printLayer(const AudioBuffer& src, const PadEdit& e, const PadLayer& layer, const PrintOptions& opt,
                       PrintReport* report = nullptr);

using SampleLoader = std::function<AudioBuffer(const PadLayer&)>;
/// Full pad print. Returns one buffer, or one per layer for LayerPolicy::Each. Empty pads return {}.
std::vector<AudioBuffer> printPad(const Pad& pad, const SampleLoader& load, const PrintOptions& opt,
                                  PrintReport* report = nullptr);

/// Individual stages, exposed for tests and the realtime preview path.
namespace stages {
void trim(AudioBuffer& b, uint64_t start, uint64_t end);
void reverse(AudioBuffer& b);
void transientShape(AudioBuffer& b, const TransientShaperParams& p);
void biFilter(AudioBuffer& b, const BiFilterParams& p);
void decay(AudioBuffer& b, float t60Ms);
void tailCut(AudioBuffer& b, float relDb);
void bitcrushBaked(AudioBuffer& b, int bits, double rateHz);
AudioBuffer bitcrushNative(const AudioBuffer& b, int bits, double rateHz);
/// Scales to the signed `bits` integer range (12 bits: -2048..2047), rounds, scales back to -1..1.
float quantizeSample(float x, int bits);
void quantize(AudioBuffer& b, int bits);
/// Butterworth low-pass used ahead of the rate reduction (Gentle: 2-pole, Steep: 8-pole). Off is a no-op.
void antiAlias(AudioBuffer& b, BitcrushParams::AntiAlias mode, double cutoffHz);
/// The multi-pass bake. Each pass: [pass ≥ 2: DAC reconstruction filter, i.e. playing the last pass back out]
/// → optional anti-alias LPF → optional rate reduction (S&H inside the source rate, or a real rate change when
/// nativeRate && allowNativeRate) → quantise. Repeating it compounds rounding error and quantisation noise the way
/// re-sampling a sample through an MPC60/S950 several times does. Output is always on the `bits` grid.
AudioBuffer bake(const AudioBuffer& b, const BitcrushParams& p, bool allowNativeRate = true);
double filterCutoffHz(float position);  // mapping used by biFilter (for UI readouts)
}  // namespace stages

}  // namespace maxdesk
