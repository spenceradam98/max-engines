// Max Sample core — 48-pad × 4-layer bank model (MAX Tracker's 48-slot instrument bank) and per-pad micro-edit parameters.
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "nlohmann/json.hpp"

namespace maxdesk {

constexpr int kNumPads = 48;      // pads in a bank: the tracker's 48 instrument slots (8 × 6)
constexpr int kCorePads = 16;     // the first 16: what 4×4 pad controllers and the ES2 kit layout cover
constexpr int kMaxLayers = 4;

struct TransientShaperParams { float punch = 0.f, sustain = 0.f; };  // -1..1 each

struct BiFilterParams {
    float position = 0.f;   // -1 (LPF @20 Hz) … 0 (bypass) … +1 (HPF @20 kHz)
    float resonance = 0.1f; // 0..0.95
    int slope = 12;         // 12 or 24 dB/oct
};

struct HarmonicTuneParams {
    bool enabled = false;
    enum class Mode { NearestSemitone, TargetNote } mode = Mode::NearestSemitone;
    int targetNote = 60;    // MIDI; used by TargetNote (folds to the octave nearest the detected pitch)
};

struct BitcrushParams {
    bool enabled = false;
    int bits = 12;
    double rateHz = 26040.0;  // SP-1200 style
    bool nativeRate = false;  // store at rateHz (RAM saver) instead of baking into 44.1 kHz
    int bakePasses = 1;       // 1..4 re-sample + re-quantise rounds (compounds rounding error, MPC60/S950 re-sampling)
    bool downsample = true;   // false: quantise only, at the source rate
    /// Low-pass before the rate reduction. Off keeps the aliasing (SP-1200); Gentle 12 dB/oct; Steep 48 dB/oct.
    enum class AntiAlias { Off, Gentle, Steep } antiAlias = AntiAlias::Off;
};
const char* antiAliasId(BitcrushParams::AntiAlias a);           // "off" | "gentle" | "steep"
BitcrushParams::AntiAlias antiAliasFromId(const std::string& s);

struct NormalizeParams {
    enum class Mode { Off, Peak, Rms } mode = Mode::Peak;
    float targetDb = -0.3f;  // Peak: dBFS peak; Rms: dBFS RMS (peak-limited)
};

struct PadEdit {
    float pitchSemitones = 0.f;
    float bendSemitones = 0.f;   // starts here, glides to 0 (808 / jungle kick drops)
    float bendTimeMs = 0.f;
    uint64_t trimStart = 0, trimEnd = 0;  // source frames; trimEnd 0 = to end
    bool reverse = false;
    float decayMs = 0.f;         // T60 of applied decay; 0 = off
    TransientShaperParams transient;
    BiFilterParams filter;
    HarmonicTuneParams harmonic;
    BitcrushParams bitcrush;
    NormalizeParams normalize;
};

struct PadLayer {
    std::string sample;          // library path or archive path ("samples/…")
    std::string pcmHash, originalPath;
    int velLo = 1, velHi = 127;
    float gainDb = 0.f, pan = 0.f, tuneCents = 0.f;
};

enum class LayerMode { Velocity, RoundRobin, Stack };

/// What a pad plays (0.8). Sample: its layers. Synth: a part of the SYNTH rack. Plugin: the VST / AU instrument
/// loaded in RESAMPLE. A routed pad is played and sequenced like any other pad; RESAMPLE TO PAD bakes it to audio.
enum class PadSource { Sample, Synth, Plugin };
const char* padSourceId(PadSource s);             // "sample" | "synth" | "plugin"
PadSource padSourceFromId(const std::string& s);

struct Pad {
    int index = 0;
    std::string name;
    int midiNote = 36;
    std::string category;        // schema category id
    LayerMode layerMode = LayerMode::Velocity;
    int chokeGroup = 0;
    bool oneShot = true;
    // How the pad is played (0.4.2). One-shot: its controller pad (or, in KEY MAP mode, its key `midiNote`) fires it.
    // Chromatic: every note on `midiChannel` plays it pitched from `rootNote`, like a keyboard sampler.
    bool chromatic = false;
    int midiChannel = 1;         // 1..16 (chromatic)
    int rootNote = 60;           // chromatic: the note that plays the sample unpitched
    // Loops and sequences in KEY MAP mode: Auto = loops / breaks / SEQUENCER renders play while the key is held
    // (looping) and stop on release; Loop = always; Through = always play to the end.
    enum class Hold { Auto, Loop, Through } hold = Hold::Auto;
    std::vector<PadLayer> layers;  // ≤ kMaxLayers
    PadSource source = PadSource::Sample;
    int sourcePart = 0;          // Synth: rack part 0..15
    int sourceNote = 60;         // Synth / Plugin: the note a hit plays (chromatic pads play the key instead)
    /// Has something to play (samples, or a synth part / the VST).
    bool hasSound() const { return source != PadSource::Sample || !layers.empty(); }
    PadEdit edit;
    std::string printed;         // archive path of the destructive render, if any
};

struct DrumKit {
    std::string id, name, author;
    std::vector<std::string> tags;
    std::array<Pad, kNumPads> pads;
    DrumKit();
    /// Adds a layer with automatic velocity splitting across existing layers (Velocity mode). Throws if full.
    void addLayer(int pad, const PadLayer& layer);
    void validate() const;
};

/// Default General-MIDI-ish pad map used by auto-kit and new kits (pad 0 = bottom-left).
int defaultPadNote(int pad);

nlohmann::ordered_json kitToJson(const DrumKit& kit);
DrumKit kitFromJson(const nlohmann::ordered_json& j);

}  // namespace maxdesk
