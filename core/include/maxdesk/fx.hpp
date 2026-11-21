// MaxDesk core — the MAX Tracker mixer and FX chain, ported from its WebAudio graph to plain per-sample DSP.
//
// A channel strip is the tracker's buildTrackChain():
//   Ø → INSERTS (FILTER, ANALOG DRIVE, TAPE, JUNO, BBD, SPACE ECHO, SPECTRAL ECHO, GRANULAR TIME, RESONANCE CHAOS,
//     PHASE ENTANGLE, in the strip's own order) → strip filter
//     (dub sweep) → DRIVE → pan → fader, with two sends taken after DRIVE through the dub saturation:
//     DELAY (feedback, ping-pong, flutter) and REVERB (spring high-pass, drip loop), both returning into the pan.
// The master bus is masterFx.js: 3-band EQ → saturation → width → limiter → ceiling → safety soft clip.
//
// Every knob is described by a ParamSpec (the tracker's synthSpec knob / sel), so the UI, MIDI learn and the
// project JSON all read one table. Values are plain floats; a selector stores its option index.
//
// Thread model: setConfig() and the throw / ping calls are made on the message thread, process() on the audio
// thread. A config crosses over through a try-lock, so the audio thread never waits.
#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "nlohmann/json.hpp"

namespace maxdesk::fx {

struct ParamSpec {
    std::string id, label;
    float min = 0, max = 1, def = 0;
    std::string unit;
    bool log = false;
    float step = 0;                        // 0 = continuous
    std::vector<std::string> options;      // a selector's labels (value = index)
    std::vector<std::string> optionIds;    // the JSON value of each option when it differs from the label
    std::string hint;
    bool pct = false;                      // 0..1 shown as a percentage
    bool sw = false;                       // an OFF / ON selector stored as a JSON boolean (the tracker's sw)

    bool isSelect() const { return !options.empty(); }
    float clamp(float v) const;
    float fromCc(int cc) const;            // tracker specFromCc
    int toCc(float v) const;               // tracker specCcValue
    std::string format(float v) const;     // "45%", "1.2k", "140 ms", "CHORUS I"
    std::string jsonOption(int i) const;
    int optionFromJson(const std::string& s) const;  // -1 when unknown
};

enum Block : int { Vcf, ADrive, Tape, Juno, Bbd, Echo, Spectral, Granular, Chaos, Entangle, Murf, Wah, Microcosm, StageIr, Stutter, Snap, kInsertCount, Track = kInsertCount, Dub, Master, kBlockCount };
/// The fixed channel-strip blocks a strip can switch off (the tracker's fx.off).
enum Fixed : int { FDrive, FDelay, FReverb, FDub, kFixedCount };
constexpr int kMaxParams = 16;

struct BlockSpec {
    std::string id, label, shortName;
    uint32_t accent = 0xffffffff;          // ARGB
    std::vector<ParamSpec> params;
    int index(const std::string& paramId) const;  // -1 when unknown
};
const BlockSpec& spec(int block);
const char* fixedId(int fixed);            // "drive", "delay", "reverb", "dub"

struct BlockValues {
    bool on = false;
    std::array<float, kMaxParams> v{};
    float get(int block, const char* id) const;
    void set(int block, const char* id, float x);
};
BlockValues defaults(int block);

struct StripConfig {
    float volume = 1, pan = 0;
    bool mute = false, solo = false, phase = false;
    bool muted = false;                    // effective (mute, or another strip soloed): set by the mixer
    std::array<BlockValues, kBlockCount> blocks;  // [Master] unused
    std::array<bool, kFixedCount> off{};
    std::array<int, kInsertCount> order{};         // insert blocks in signal order
    StripConfig();
    bool fixedOn(int f) const { return !off[size_t(f)]; }
};

struct MasterConfig {
    float volume = 1;
    BlockValues fx;                        // on = !bypass
    MasterConfig();
};

/// Named presets for every FX tab (the tracker's FILTER_PRESETS, DUB_PRESETS and mode presets, plus many more).
/// `group` sorts them into the tab's PRESETS menu. A preset loads over the block's defaults.
struct Preset { std::string label; std::vector<std::pair<std::string, float>> values; std::string group; };
const std::vector<Preset>& presets(int block);
/// Loads a strip block's preset and switches an insert on. Master presets go through the MasterConfig overload.
void applyPreset(StripConfig& c, int block, int presetIndex);
void applyPreset(MasterConfig& c, int presetIndex);
/// A module's MODE selector loads its mode's knob settings (BBD); call after changing the mode.
void applyModeDefaults(StripConfig& c, int block);

/// DUB FX keeps the delay in step with the tempo: delayTime / delayFeedback follow the dub division.
void syncDubDelay(StripConfig& c, double bpm);
double echoHeadSeconds(const BlockValues& echo, double bpm);

// Tracker JSON: a strip is a track's { volume, pan, mute, solo, phase, fx: { … } }, the master is masterFx.
nlohmann::ordered_json stripToJson(const StripConfig& c);
StripConfig stripFromJson(const nlohmann::ordered_json& j);
nlohmann::ordered_json masterToJson(const MasterConfig& c);
MasterConfig masterFromJson(const nlohmann::ordered_json& j);

// ---- MIDI learn targets (the tracker's fx:<track>:<type>:<param>, fxon:, fxthrow:) ---------------------------
struct Target {
    enum Kind { None, Param, On, Throw, Volume, Pan, Mute, Solo } kind = None;
    int strip = -1;                        // -1 = master
    int block = -1;
    int param = -1;
};
std::string targetString(const Target& t);
Target parseTarget(const std::string& s);
/// Applies a CC 0..127 to a config. Returns false when the target does not apply.
bool applyCc(const Target& t, int cc, StripConfig* strip, MasterConfig* master);

// ---- DSP -----------------------------------------------------------------------------------------------------
class ChannelStripImpl;
class MasterBusImpl;

class ChannelStrip {
public:
    ChannelStrip();
    ~ChannelStrip();
    ChannelStrip(const ChannelStrip&) = delete;
    ChannelStrip& operator=(const ChannelStrip&) = delete;

    /// Allocates the delay lines and convolvers. Not real-time safe.
    void prepare(double sampleRate);
    void setConfig(const StripConfig& c, double bpm);
    /// In place, stereo.
    void process(float* left, float* right, int frames);
    void reset();

    /// THROW held on a block (`Block` insert index, or kInsertCount + `Fixed`).
    void setThrow(int type, bool held);
    void dubThrow();
    /// A note on this strip pings the FILTER's low-pass gate.
    void ping();

    /// Post-fader peak since the last call (and the pre-fader one for the input LED).
    float takePeak(int channel);
    /// Post-fader RMS of the loudest block since the last call (VU / RMS meters).
    float takeRms(int channel);
    /// True when every insert and send is idle (the strip is costing pan + gain only).
    bool idle() const;

private:
    std::unique_ptr<ChannelStripImpl> d_;
};

class MasterBus {
public:
    MasterBus();
    ~MasterBus();
    void prepare(double sampleRate);
    void setConfig(const MasterConfig& c);
    void process(float* left, float* right, int frames);
    void reset();
    float takePeak(int channel);
    float takeRms(int channel);
    float reductionDb() const;             // limiter gain reduction, positive dB

private:
    std::unique_ptr<MasterBusImpl> d_;
};

/// One insert on its own, outside a strip (a synth engine's built-in chorus: the JUNO-106's after its voices).
/// In place, stereo, the same DSP as the strip's block. Supports Juno.
struct InsertFxImpl;
class InsertFx {
public:
    explicit InsertFx(int block);
    ~InsertFx();
    InsertFx(const InsertFx&) = delete;
    InsertFx& operator=(const InsertFx&) = delete;
    void prepare(double sampleRate);
    void apply(const BlockValues& v, double bpm, bool throwing = false);
    void process(float* left, float* right, int frames);
    void reset();
    bool idle() const;

private:
    std::unique_ptr<InsertFxImpl> d_;
};

/// Builds the shared impulse responses for a sample rate ahead of time (prepare() does it too).
void warmImpulseResponses(double sampleRate);

}  // namespace maxdesk::fx
