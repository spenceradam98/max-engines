// MaxDesk core — DJ mode: two decks (CDJ-style cue, 8 hot cues, beat loops and rolls, beat jump, jog wheel scratch /
// bend / search, tempo fader with ranges, key lock, beat sync) and a two-channel mixer voiced after the Pioneer
// DJM-600 (trim, 3-band EQ +12 / −26 dB, a bipolar filter knob, channel and crossfader curves, pre-fader cue with
// CUE / MASTER blend, analogue output stage).
//
// Thread model: everything here runs on the audio thread. Commands from the controller and the UI reach a Deck through
// the app's FIFO (`apply`), mixer settings through a plain parameter array the app copies from atomics each block.
#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "maxdesk/audio_buffer.hpp"

namespace maxdesk::dj {

constexpr int kDecks = 2, kHotCues = 8, kPads = 8;

// ---- mixer parameters ----------------------------------------------------------------------------------------
// Per deck (index deck * kDeckParams + p), then the global ones.
enum DeckParam : int {
    PTrim,       // dB, -40 (= off) .. +9
    PHigh,       // dB, -26 .. +12
    PMid,
    PLow,
    PKnob,       // filter / FX knob, -1 .. 1 (0 = off)
    PFader,      // channel fader 0 .. 1
    PCue,        // headphone cue 0 / 1
    PXfAssign,   // crossfader assign: 0 A, 1 THRU, 2 B
    PTempo,      // tempo fader -1 .. 1 (up = faster)
    PTempoRange, // index into kTempoRanges
    PKeyLock,    // MASTER TEMPO 0 / 1
    PKnobMode,   // 0 = FILTER, else one of the FX (the app runs those through the deck's channel strip)
    PReso,       // filter resonance 0 .. 1
    kDeckParams
};
enum GlobalParam : int {
    GXfader = kDecks * kDeckParams,  // -1 (A) .. 1 (B)
    GMaster,      // 0 .. 1 (0.8 = 0 dB)
    GHeadMix,     // 0 = cue .. 1 = master
    GHeadLevel,   // 0 .. 1
    GXfCurve,     // 0 smooth, 1 medium, 2 sharp (scratch)
    GChCurve,     // 0 smooth, 1 linear, 2 sharp
    GCueOut,      // 0 off, 1 outputs 3-4, 2 split (left = cue, right = master, mono)
    GCharacter,   // analogue stage drive 0 .. 1
    kParamCount
};
constexpr double kTempoRanges[] = {0.06, 0.08, 0.16, 0.50};
constexpr int kTempoRangeCount = 4;

struct ParamInfo {
    const char* id;
    const char* label;
    float min, max, def;
};
/// Deck parameters are described once (deck 0's index works for both decks).
const ParamInfo& paramInfo(int param);
inline int deckParam(int deck, int p) { return deck * kDeckParams + p; }
std::array<float, kParamCount> defaultParams();

/// The filter knob's modes: FILTER is the mixer's own; the others are FX the app drives on the deck's strip.
constexpr int kKnobModes = 8;
const char* knobModeName(int mode);

// ---- deck ----------------------------------------------------------------------------------------------------
struct Command {
    enum Op : int {
        None, Play, Pause, TogglePlay, Cue, HotCue, BeatLoop, Roll, LoopIn, LoopOut, Reloop, LoopExit, LoopHalve,
        LoopDouble, BeatJump, Seek, JogTouch, Jog, Bend, Search, Sync, Quantize, Slip, Eject, ToStart
    } op = None;
    int deck = 0;
    int i = 0;        // hot cue index, jog ticks
    double a = 0;     // beats, seconds
    bool on = false;  // pressed / held / enabled
    bool shift = false;
};

struct DeckState {
    bool loaded = false, playing = false, loopOn = false, synced = false, keyLock = false, quantize = true;
    bool slip = false, rolling = false, cueHeld = false, scratching = false, ended = false;
    double pos = 0, duration = 0, bpm = 0, firstBeat = 0, rate = 1, loopA = 0, loopB = 0, slipPos = 0;
    double cue = -1;
    std::array<double, kHotCues> hotCues{};
    uint32_t cueVersion = 0;  // bumps when the cue / a hot cue is set or deleted (the app saves them)
    double effectiveBpm() const { return bpm * rate; }
};

class Deck {
public:
    Deck();
    void prepare(double sampleRate);
    /// Audio thread. The previous track goes to retired() for the message thread to free.
    void load(std::shared_ptr<const AudioBuffer> buf, double bpm, double firstBeat, const std::array<double, kHotCues>& hotCues,
              double cue);
    std::shared_ptr<const AudioBuffer> takeRetired();
    /// Tempo from the fader (ratio, 1 = original). Ignored while SYNC is on.
    void setTempo(double ratio) { tempo_ = ratio; }
    void setKeyLock(bool on) { st_.keyLock = on; }
    void apply(const Command& c, const Deck* other);
    /// Renders n frames (stereo, replaces the buffers).
    void process(float* L, float* R, int n, const Deck* other);
    const DeckState& state() const { return st_; }
    double beatSec() const { return st_.bpm > 0 ? 60.0 / st_.bpm : 0.5; }
    /// Position within the beat, 0 .. 1.
    double beatPhase() const;

private:
    double quantised(double sec) const;
    double snapToBeat(double sec) const;
    void setLoop(double a, double b);
    void jumpTo(double sec);
    float readInterp(int ch, double frame) const;

    std::shared_ptr<const AudioBuffer> buf_, retired_;
    DeckState st_;
    double sr_ = 48000, tempo_ = 1, bend_ = 0, bendTarget_ = 0;
    // jog: alpha-beta filter between jog ticks and the platter's speed
    bool touched_ = false, releasing_ = false;
    double jogTicks_ = 0, scratchX_ = 0, scratchP_ = 0, scratchV_ = 0;
    double rollReturn_ = -1;
    bool playAfterCue_ = false;
    double cuePreviewFrom_ = -1;
    // key lock: a two-tap granular pitch shifter over a short delay line
    std::vector<float> klL_, klR_;
    size_t klW_ = 0;
    double klPhase_ = 0;
    float gain_ = 1;  // de-click ramp on starts / stops / jumps
};

// ---- mixer ---------------------------------------------------------------------------------------------------
struct Meter {
    float peak = 0, rms = 0;
};

class Mixer {
public:
    Mixer();
    void prepare(double sampleRate);
    /// Channel stage for one deck: trim → EQ → filter (FILTER mode) → analogue channel stage. In place. Also taps the
    /// pre-fader cue bus and the channel meter. Returns the fader × crossfader gain to apply after (the app runs the
    /// FX strip between).
    float channel(int deck, float* L, float* R, int n, const std::array<float, kParamCount>& p);
    /// The summed decks: master level, the analogue output stage, master meter. In place.
    void master(float* L, float* R, int n, const std::array<float, kParamCount>& p);
    /// Headphone mix (cue bus vs `masterL/R`) into outL / outR.
    void headphones(const float* masterL, const float* masterR, float* outL, float* outR, int n, const std::array<float, kParamCount>& p);
    void clearCue(int n);
    Meter takeMeter(int which);  // 0 deck A, 1 deck B, 2 master L, 3 master R
    static float faderGain(float x, int curve);
    static float crossfaderGain(float x, int curve, int side);  // side 0 = A, 1 = B
    static float trimGain(float db) { return db <= -39.9f ? 0.f : std::pow(10.f, db / 20.f); }

private:
    struct Impl;
    std::shared_ptr<Impl> d_;
};

}  // namespace maxdesk::dj
