// MaxDesk core — the on-board synth engines ported from MAX Tracker: MAX SYNTH, JP-8000, VOCODER, SUB BASS, RETRO,
// PS2 ENGINE, DX7, PROPHECY, RD-9, PROTEUS, MONOLOGUE, TD-3, MICROKORG, PHASE DIST, WAVETABLE, STRINGS and VOCAL.
//
// Every engine is described by the tracker's own spec (groups, parameters with ranges, units, reserved CCs, hints and
// the factory banks), embedded from the tracker source, so the panels, MIDI learn, automation and project files all
// read one table. A patch is a plain vector of values (a selector stores its option index, a switch 0 / 1).
//
// Thread model: setPatch / setParam may be called from any thread (lock-free); notes and process() run on the audio
// thread, which picks up parameter changes at the start of the next block.
#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "nlohmann/json.hpp"

namespace maxdesk::synth {

struct Param {
    std::string id, label, unit, hint;
    char kind = 'k';  // 'k' knob, 's' selector, 'w' switch
    double min = 0, max = 1, init = 0, step = 1;
    bool log = false;
    int cc = -1;      // the tracker's reserved automation CC (-1 = learn only)
    std::vector<std::string> options;
    bool numericOptions = false;
    std::vector<double> optionValues;
    int count() const { return kind == 's' ? int(options.size()) : kind == 'w' ? 2 : 0; }
};

struct Group {
    std::string id, label;
    uint32_t accent = 0xff4ad9d9;
    std::vector<int> params;
};

struct Preset {
    std::string name, group;
    std::vector<std::pair<int, double>> values;  // over the defaults
};

using Patch = std::vector<double>;

struct EngineSpec {
    std::string kind, label;
    std::vector<Param> params;
    std::vector<Group> groups;
    std::vector<Preset> presets;
    Patch defaults;
    std::string defaultVoiceMode;
    int index(const std::string& id) const {
        auto it = byId.find(id);
        return it == byId.end() ? -1 : it->second;
    }
    std::unordered_map<std::string, int> byId;
};

const std::vector<EngineSpec>& engines();
const EngineSpec* engine(const std::string& kind);
const EngineSpec& engineOrDefault(const std::string& kind);

Patch defaults(const EngineSpec& e);
Patch presetPatch(const EngineSpec& e, int preset);
nlohmann::ordered_json patchToJson(const EngineSpec& e, const Patch& p);
Patch patchFromJson(const EngineSpec& e, const nlohmann::ordered_json& j);
/// 0..1 ↔ value (log knobs sweep exponentially, selectors split the range evenly) — MIDI CC / automation / XY pad.
double toNorm(const Param& p, double v);
double fromNorm(const Param& p, double x);
std::string display(const Param& p, double v);

// ---- engines ---------------------------------------------------------------------------------------------------
class Engine {
public:
    explicit Engine(const EngineSpec& spec);
    virtual ~Engine() = default;
    const EngineSpec& spec() const { return spec_; }

    // any thread
    void setPatch(const Patch& p);
    void setParam(int index, double v);
    double param(int index) const;
    Patch patch() const;
    void setBpm(double bpm) { bpm_.store(bpm > 1 ? bpm : 120.0); dirty_.store(true); }
    void setPitchBend(double semis) { bend_.store(semis); }
    void setModWheel(double x) { modWheel_.store(x); }

    // audio thread
    virtual void prepare(double sampleRate) = 0;
    /// velocity 0..1; a patch change made just before plays on this note
    void noteOn(int note, float velocity) { refresh(); startNote(note, velocity); }
    virtual void noteOff(int note) = 0;
    virtual void allNotesOff() = 0;
    virtual void panic() { allNotesOff(); }
    /// Adds n frames of output to L / R.
    void process(float* L, float* R, int n);
    /// An external audio input (the vocoder's modulator, e.g. the speech synth); nullptr = none.
    virtual void setInput(const float*, int) {}
    virtual bool silent() const { return false; }
    /// SPEC-DRIVE: the fingerprint behind its LOADED SAMPLE source, in the tracker's `specData` shape (null = none).
    /// Other engines ignore it.
    virtual bool setSpecData(const nlohmann::ordered_json&) { return false; }
    virtual nlohmann::ordered_json specData() const { return nullptr; }

protected:
    virtual void startNote(int note, float velocity) = 0;
    /// Applies pending patch / tempo changes (audio thread).
    void refresh(bool force = false);
    virtual void update() = 0;  // the patch changed (audio thread, before render)
    virtual void render(float* L, float* R, int n) = 0;
    // patch access by id for the panel → engine mappings
    double n(const char* id) const;
    const std::string& s(const char* id) const;
    bool b(const char* id) const;
    double bpm() const { return bpmNow_; }
    void markDirty() { dirty_.store(true); }
    double bend() const { return bend_.load(std::memory_order_relaxed); }
    double modWheel() const { return modWheel_.load(std::memory_order_relaxed); }

    const EngineSpec& spec_;
    Patch p_;
    double sr_ = 48000, bpmNow_ = 120;

private:
    std::unique_ptr<std::atomic<double>[]> live_;
    std::vector<float> scratch_[2]{std::vector<float>(8192), std::vector<float>(8192)};
    std::atomic<bool> dirty_{true};
    std::atomic<double> bpm_{120}, bend_{0}, modWheel_{0};
};

std::unique_ptr<Engine> make(const std::string& kind);
/// SPEC-DRIVE's analysis of a mono sample → the tracker's `specData` fingerprint (24 frames × 48 partials).
nlohmann::ordered_json analyzeSpecSample(const float* mono, size_t n, double sampleRate, const std::string& name);
/// Builds the shared oscillator tables (call once early, off the audio thread).
void warmTables();

/// PS2 sample bank (the SPU-ADPCM sources the PS2 engine plays).
struct Ps2SampleInfo { std::string id, label, group, kind; };
const std::vector<Ps2SampleInfo>& ps2Samples();

}  // namespace maxdesk::synth
