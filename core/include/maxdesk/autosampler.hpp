// MaxDesk core — RESAMPLE deck engine: offline auto-sampling of instruments (VST3/AU via the app layer).
// The core knows nothing about plugin formats: the JUCE layer implements IInstrumentHost around an
// AudioPluginInstance; tests and the CLI use the built-in reference synth.
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "maxdesk/audio_buffer.hpp"
#include "maxdesk/bridge.hpp"
#include "maxdesk/categorizer.hpp"

namespace maxdesk {

struct MidiMsg {
    int offset = 0;  // frame offset inside the block
    uint8_t status = 0x90, data1 = 60, data2 = 100;
};

class IInstrumentHost {
public:
    virtual ~IInstrumentHost() = default;
    virtual std::string name() const = 0;
    virtual void prepare(double sampleRate, int maxBlock) = 0;
    virtual int outputChannels() const = 0;
    virtual int latencySamples() const { return 0; }
    /// All notes off + clear internal state (reverbs, delays). Called between captures.
    virtual void reset() = 0;
    /// Renders `frames` frames into out[ch][0..frames) applying `events` (sorted by offset).
    virtual void process(float* const* out, int frames, const std::vector<MidiMsg>& events) = 0;
};

struct AutoSamplePlan {
    enum class Mode { Chromatic, Hit } mode = Mode::Chromatic;
    int lowNote = 36, highNote = 84, noteStep = 3;     // Chromatic: every Nth note from low..high
    int hitNote = 60;                                  // Hit: single note (drums, stabs, FX)
    std::vector<int> velocities{127};                  // ≤ 4 layers, ascending
    int midiChannel = 0;
    double sampleRate = 44100;
    int blockSize = 512;
    double holdSec = 1.5;                              // note-on duration
    double maxTailSec = 6.0;                           // release capture limit after note-off
    float tailSilenceDb = -72.f;                       // capture ends after 60 ms below this (re run peak)
    double flushSec = 0.2;                             // silence rendered after reset() before each capture
    enum class Normalize { Global, PerNote, Off } normalize = Normalize::Global;  // Global keeps velocity dynamics
    float normalizeDb = -0.3f;
    std::string namePrefix = "Resample";
    std::optional<Category> categoryHint;              // e.g. RaveStab for a stab patch
    int bitDepth = 24;
};

struct CapturedSample {
    int note = 60, velocity = 127;
    std::string name, path;
    AudioBuffer audio;
    bool tailTruncated = false;                        // hit maxTailSec before going silent
    int keyLow = 0, keyHigh = 127, velLow = 1, velHigh = 127;  // multisample zone
};

struct AutoSampleResult {
    std::string outputDir, bankPath;   // bankPath: the MAX Tracker package (.zip)
    std::optional<bridge::MaxBank> bank;
    std::vector<CapturedSample> samples;
    std::vector<std::string> warnings;
    double renderSeconds = 0;                          // audio rendered (incl. flush/tails)
};

/// Renders the plan offline, trims each capture (zero-crossing start, silent-tail end), normalises, writes WAVs and a
/// MAX Tracker package (one oneshot slot per capture with its exact rootNote). Key/velocity zones are kept on each
/// CapturedSample for MaxDesk's own keymap player (the bank format has no zone fields).
AutoSampleResult runAutoSampler(IInstrumentHost& host, const AutoSamplePlan& plan, const std::string& outputDir,
                                const std::function<void(size_t done, size_t total)>& progress = {},
                                const std::atomic<bool>* cancel = nullptr);

/// Reference instrument: velocity-sensitive detuned-saw "rave stab" with an ADSR — used by tests, the CLI demo and
/// as a template for IInstrumentHost implementations.
class ReferenceSynth : public IInstrumentHost {
public:
    std::string name() const override { return "MaxDesk Reference Synth"; }
    void prepare(double sr, int) override { sr_ = sr; }
    int outputChannels() const override { return 2; }
    int latencySamples() const override { return latency_; }
    void setLatency(int s) { latency_ = s; }
    void reset() override;
    void process(float* const* out, int frames, const std::vector<MidiMsg>& events) override;

private:
    struct Voice { int note = -1; float vel = 0; double phase[3]{}; double env = 0; bool attackDone = false, releasing = false; };
    double sr_ = 44100;
    int latency_ = 0;
    std::vector<Voice> voices_;
    std::vector<float> delayL_, delayR_;
};

}  // namespace maxdesk
