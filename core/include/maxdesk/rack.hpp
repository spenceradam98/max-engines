// MaxDesk core — the 16-part synth rack: one MAX Tracker engine per part (MIDI channel 1..16), a part strip (volume,
// pan, mute, one IFX block with dry/wet, master-FX send), the ES-2 style macro set, and the XY touchpad dispatcher
// (TRACK / MFX morph, clock-synced gate arp).
//
// Thread model: setters run on the message thread, noteOn / noteOff / touchpad() on any thread (queued), process() on
// the audio thread. pump() runs on the message thread at ~60 Hz (FX parameter morphing, retired engines).
#pragma once
#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "maxdesk/fx.hpp"
#include "maxdesk/synth.hpp"

namespace maxdesk::synth {

constexpr int kParts = 16;

/// The ES-2 part controls, mapped onto whatever parameters the part's engine has.
enum class Macro : int { Cutoff, Reso, Attack, Decay, Release, Glide, ModSpeed, ModAmount, Pitch, kCount };
const char* macroName(Macro m);
enum class ModTarget : int { Pitch, Cutoff, Amp, kCount };
/// Engine parameter index a macro lands on (-1 = this engine has none).
int macroParam(const EngineSpec& e, Macro m, ModTarget t = ModTarget::Pitch);

/// The IFX selector: which on-board FX engine a part runs, and the block parameter its morph / ES-2 knob moves.
struct IfxInfo { const char* label; int block; const char* param; };
constexpr int kIfxCount = 6;
const IfxInfo& ifxInfo(int i);   // 0..5: FILTER, DRIVE, TAPE, CHORUS, BBD, SPACE ECHO

enum class TouchMode : int { TrackPart, Mfx, GateArp };
enum class CornerTarget : int { None, Cutoff, Reso, Pitch, ModAmount, ModSpeed, IfxAmount, IfxParam, LoFi, MfxSend, Pan, kCount };
const char* cornerTargetName(CornerTarget t);
enum class MfxFx : int { None, ResoFilter, TapeStop, LoFi, ReverbDelay, kCount };
const char* mfxFxName(MfxFx f);
struct CornerMap {
    struct Slot { CornerTarget target = CornerTarget::None; float amount = 0; };  // amount: -1..1 of the control's range
    std::array<std::array<Slot, 2>, 4> slots;   // corners A B C D, two targets each
    std::array<MfxFx, 4> mfx{MfxFx::ResoFilter, MfxFx::TapeStop, MfxFx::LoFi, MfxFx::ReverbDelay};
    CornerMap();
};

struct TouchState {
    TouchMode mode = TouchMode::TrackPart;
    bool touching = false;
    float x = 0.5f, y = 0.5f;
    std::array<float, 4> w{};     // A B C D bilinear weights
    int arpDiv = 2;               // GATE_ARP: index of 1/4 1/8 1/16 1/32 1/64
    float arpGate = 0.5f;
    float level = 0;              // soft-takeover gain 0..1
};

/// Bilinear corner weights: A=(1-X)Y  B=XY  C=(1-X)(1-Y)  D=X(1-Y).
std::array<float, 4> cornerWeights(float x, float y);
constexpr int kArpDivs = 5;
const char* arpDivName(int i);

class Rack {
public:
    Rack();
    ~Rack();
    Rack(const Rack&) = delete;
    Rack& operator=(const Rack&) = delete;

    void prepare(double sampleRate);

    // ---- message thread ----
    void setEngine(int part, const std::string& kind);          // new engine at its default patch
    const std::string& kind(int part) const;
    void setPatch(int part, const Patch& p);
    Patch patch(int part) const;
    void setParam(int part, int index, double v);
    double param(int part, int index) const;
    void setVolume(int part, float v);                          // 0..1
    void setPan(int part, float v);                             // -1..1
    void setMute(int part, bool m);
    void setIfx(int part, int ifx);                             // -1 off
    void setIfxAmount(int part, float v);                       // dry/wet 0..1
    void setIfxParam(int part, float norm);
    void setMfxSend(int part, float v);
    void setModTarget(int part, ModTarget t);
    void setLoFi(int part, float v);
    float volume(int part) const;
    float pan(int part) const;
    bool mute(int part) const;
    int ifx(int part) const;
    float ifxAmount(int part) const;
    float ifxParam(int part) const;
    float mfxSend(int part) const;
    ModTarget modTarget(int part) const;
    float lofi(int part) const;
    /// ES-2 macro knob 0..1 → the engine parameter.
    void setMacro(int part, Macro m, float norm);
    float macro(int part, Macro m) const;
    /// True when the part's engine has a parameter for this macro.
    bool hasMacro(int part, Macro m) const;
    /// Parts 1..16 get the on-board synths in ES-2 order (part 10 is the RD-9).
    void assignDefaults();
    void setSelected(int part) { selected_.store(part < 0 ? 0 : part >= kParts ? kParts - 1 : part); }
    int selected() const { return selected_.load(); }
    void setBpm(double bpm);
    void setCornerMap(const CornerMap& m);
    CornerMap cornerMap() const;
    void setTouchTarget(int part) { touchPart_.store(part < 0 ? -1 : part >= kParts ? kParts - 1 : part); }   // -1 = the selected part
    /// Message thread, ~60 Hz: FX parameter morphing, frees retired engines.
    void pump();
    nlohmann::ordered_json toJson() const;
    void fromJson(const nlohmann::ordered_json& j);

    // ---- any thread ----
    void noteOn(int part, int note, float vel);
    void noteOff(int part, int note);
    void allNotesOff(int part = -1);
    /// Counts note-ons (the talkbox retrigger).
    uint32_t noteCount() const { return noteSerial_.load(std::memory_order_relaxed); }
    void panic();
    /// The XY pad: x / y 0..1 (CC16 / CC17), touch gate. Updates go only to the active mode.
    void touchpad(float x, float y, bool touching);
    void setTouchMode(TouchMode m);
    /// Locks the arp grid to the sequencer: the song position in beats at the start of the next block.
    void syncBeat(double beats);
    TouchState touchState() const;
    /// An external audio input for the vocoders (the speech synth), valid for the next process() call.
    void setInput(const float* in, int n) { in_ = in; inN_ = n; }

    // ---- audio thread ----
    void process(float* left, float* right, int n);
    /// Peak of a part since the last call (meters).
    float takePeak(int part);
    bool partActive(int part) const;

public:
    struct Impl;
private:
    std::unique_ptr<Impl> d_;
    std::atomic<int> selected_{0}, touchPart_{-1};
    std::atomic<uint32_t> noteSerial_{0};
    const float* in_ = nullptr;
    int inN_ = 0;
};

}  // namespace maxdesk::synth
