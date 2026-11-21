// MaxDesk core — MIDI controller routing for auditioning (pads, knobs, MIDI learn, velocity curves) and the
// realtime-safe kit player used by the KIT deck (and by the Library/Slicer decks for one-shot audition).
#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "maxdesk/audio_buffer.hpp"
#include "maxdesk/kit.hpp"
#include "nlohmann/json.hpp"

namespace maxdesk {

struct MidiEvent {
    int offset = 0;       // frame within the audio block
    uint8_t status = 0, data1 = 0, data2 = 0;
    int channel() const { return status & 0x0F; }
    int type() const { return status & 0xF0; }
    bool isNoteOn() const { return type() == 0x90 && data2 > 0; }
    bool isNoteOff() const { return type() == 0x80 || (type() == 0x90 && data2 == 0); }
    bool isCC() const { return type() == 0xB0; }
    bool isProgramChange() const { return type() == 0xC0; }
};

enum class VelocityCurve { Linear, Soft, Hard, Fixed };

/// Pad-control targets a knob/fader can drive (applies to the *selected* pad in the KIT deck).
enum class PadParam { Pitch, Decay, Filter, Punch, Sustain, CrushBits, Gain, Pan, Count };
const char* padParamId(PadParam p);

struct CcBinding {
    int channel = -1;     // -1 = omni
    int cc = 0;
    PadParam param = PadParam::Pitch;
};

struct ControllerMap {
    // 0.8: a new map is blank. No pad has a controller note until you learn one or pick a preset (MPC, GM, ...).
    std::string name = "No pad map (learn)";
    int channel = -1;                         // -1 = omni for notes
    std::array<int, kNumPads> padNotes{};     // MIDI note per pad (-1 = unmapped)
    std::vector<CcBinding> knobs;             // learnable
    VelocityCurve curve = VelocityCurve::Linear;
    int fixedVelocity = 127;
    int bankSwitchCc = -1;                    // toggles pads 1-8 / 9-16 for 8-pad controllers
    bool programChangeSwitchesKit = true;
    /// Pad mode. One-shot: controller pads fire pads (padNotes) and every sample plays to its end. Key map: each pad
    /// is also played by its own key (PadRoute::key) from any keyboard, and loop / sequence pads play only while the
    /// key (or pad) is held.
    bool keyMapMode = false;

    ControllerMap() { padNotes.fill(-1); }
    static ControllerMap none();               // blank: every pad unmapped (the 0.8 default)
    static ControllerMap mpc();               // 36..51, chromatic 4×4
    static ControllerMap gmDrums();           // GM drum map (kick 36, snare 38, clap 39, hats 42/46, …)
    static ControllerMap grid(int baseNote);  // chromatic 4×4 from baseNote (C1 = 36, C2 = 48)
    static ControllerMap eightPad(int baseNote = 36);  // 8 pads + bank switch on CC 102
    nlohmann::ordered_json toJson() const;
    static ControllerMap fromJson(const nlohmann::ordered_json& j);
};

// ---- Chromatic keyboard options (samples and VST pass-through) ---------------------------------------------
enum class Scale { Chromatic, Major, NaturalMinor, Dorian, Phrygian, HarmonicMinor, MinorPentatonic, MajorPentatonic, Count };
const char* scaleName(Scale s);

struct KeyboardSettings {
    int transpose = 0;        // semitones
    int octave = 0;           // ±octaves
    bool scaleLock = false;   // snap out-of-scale keys down to the nearest scale degree
    int scaleRoot = 0;        // 0 = C … 11 = B
    Scale scale = Scale::Chromatic;
    /// Applies octave, transpose and scale lock. Always returns 0..127.
    int map(int note) const;
    nlohmann::ordered_json toJson() const;
    static KeyboardSettings fromJson(const nlohmann::ordered_json& j);
};

/// What the router decided an incoming event means.
struct RoutedEvent {
    enum class Kind { None, PadOn, PadOff, Param, KitSelect, PassThrough } kind = Kind::None;
    int pad = -1;
    float velocity = 0;   // 0..1 after curve
    PadParam param = PadParam::Pitch;
    float value = 0;      // 0..1 for Param
    int program = 0;
    int note = -1;        // PadOn / PadOff of a chromatic pad: the key played (pitched from the pad's root)
    bool hold = false;    // PadOn: play while held, looping (KEY MAP mode, loop / sequence pads)
    MidiEvent raw;
};

/// How the router reaches each pad besides its controller pad (from the kit: see Pad::chromatic, midiNote, hold).
struct PadRoute {
    bool chromatic = false;
    int channel = 1;      // 1..16 (chromatic)
    int key = -1;         // KEY MAP mode key
    bool hold = false;    // KEY MAP mode: play while held, looping
    bool active = true;   // the pad has a sound (samples, a synth part or the VST). KEY MAP keys of empty pads pass through.
};

/// Translates controller MIDI into pad/param/kit actions; supports MIDI learn for pads and knobs.
/// Lives on the MIDI/message thread; not used on the audio thread.
class MidiRouter {
public:
    explicit MidiRouter(ControllerMap map = ControllerMap::mpc()) : map_(std::move(map)) {}
    const ControllerMap& map() const { return map_; }
    void setMap(ControllerMap m) { map_ = std::move(m); }

    /// Pad learn: the next N note-ons are assigned to pads first..first+N-1 in order.
    void learnPads(int firstPad = 0, int count = kNumPads);
    /// Knob learn: the next CC moved is bound to `param`.
    void learnKnob(PadParam param);
    /// Key learn (KEY MAP mode): the next note played becomes `pad`'s key (and leaves any other pad).
    void learnKey(int pad) { learnKey_ = pad; }
    int learningKey() const { return learnKey_; }
    bool learning() const { return learnPadsLeft_ > 0 || learnKnob_.has_value() || learnKey_ >= 0; }
    void cancelLearn() { learnPadsLeft_ = 0; learnKnob_.reset(); learnKey_ = -1; }
    void setPadRoutes(const std::array<PadRoute, kNumPads>& r) { routes_ = r; }
    const std::array<PadRoute, kNumPads>& padRoutes() const { return routes_; }
    int learnPadCursor() const { return learnPadNext_; }

    RoutedEvent route(const MidiEvent& e);
    /// Keyboard options applied to pass-through notes (VSTs in the RESAMPLE deck, keymapped samples).
    void setKeyboard(const KeyboardSettings& k) { keyboard_ = k; }
    const KeyboardSettings& keyboard() const { return keyboard_; }
    float applyCurve(int velocity) const;

private:
    RoutedEvent routeNote(const MidiEvent& e);
    ControllerMap map_;
    int learnPadNext_ = 0, learnPadsLeft_ = 0;
    std::optional<PadParam> learnKnob_;
    int learnKey_ = -1;
    std::array<PadRoute, kNumPads> routes_{};
    bool upperBank_ = false;
    KeyboardSettings keyboard_;
    std::array<int16_t, 16 * 128> held_{};  // note-on → mapped note, so note-offs match even if settings change
    std::array<int8_t, 16 * 128> heldPad_{};  // note-on → pad + 1: its note-off reaches the same pad (mode switched meanwhile)
};

/// Realtime kit player: velocity layers, round robin, stacks, choke groups, voice stealing, live per-pad
/// pitch/gain/pan/decay. No allocation or locking in render(); kits are swapped atomically.
class KitPlayer {
public:
    struct Layer { std::shared_ptr<const AudioBuffer> audio; int velLo = 1, velHi = 127; float gain = 1.f, pan = 0.f; };
    struct PadSound {
        std::vector<Layer> layers;
        LayerMode mode = LayerMode::Velocity;
        int chokeGroup = 0;
        bool oneShot = true;
        int rootNote = 60;  // chromatic notes are pitched from here
        PadSource source = PadSource::Sample;  // Synth / Plugin pads are played by the engine, not by this player
        int sourcePart = 0, sourceNote = 60;
        float pitchSemis = 0.f, gainDb = 0.f, pan = 0.f, decayMs = 0.f;  // live (non-destructive) audition controls
    };
    struct Program { std::array<PadSound, kNumPads> pads; double sampleRate = 44100; };

    explicit KitPlayer(int maxVoices = 32);
    /// Message thread: install a new program (e.g. printed pads or raw layers). Safe while rendering.
    void setProgram(std::shared_ptr<const Program> p);
    /// Builds a Program from a kit and a loader (raw layers; set `printed` to audition destructive renders instead).
    static std::shared_ptr<Program> programFromKit(const DrumKit& kit, const std::function<AudioBuffer(const PadLayer&)>& load);

    void prepare(double sampleRate) { sampleRate_ = sampleRate; }
    /// Audio thread. `events` must be sorted by offset. Output is stereo.
    void render(float* outL, float* outR, int frames, const RoutedEvent* events, int numEvents);
    void allNotesOff();
    /// Live audition offsets applied on top of the program (driven by learned knobs; audio-thread state).
    void setLive(int pad, PadParam p, float value01);
    int activeVoices() const;

private:
    struct Voice {
        bool active = false;
        const AudioBuffer* buf = nullptr;  // owned by a Program kept alive in retired_
        int pad = -1, choke = 0, note = -1;
        bool loop = false;  // held loop: wraps until released
        double pos = 0, step = 1;
        float gainL = 1, gainR = 1, env = 1, envMul = 1, fade = 1, fadeStep = 0;
        bool releasing = false;
        uint64_t age = 0;
    };
    void trigger(int pad, float vel, int offsetFrame, int note = -1, bool hold = false);
    std::shared_ptr<const Program> program_;   // audio thread
    std::shared_ptr<const Program> pending_;   // handed over via atomic_store/atomic_load
    std::vector<std::shared_ptr<const Program>> retired_;  // message thread: frees happen here, never in render()
    std::array<float, kNumPads> livePitch_{}, liveGainDb_{}, livePan_{}, liveDecayMs_{};
    std::atomic<bool> hasPending_{false};
    std::vector<Voice> voices_;
    std::array<int, kNumPads> rr_{};
    double sampleRate_ = 44100;
    uint64_t clock_ = 0;
};

/// A key/velocity zone: plays `audio` pitched chromatically from `rootNote`.
struct KeyZone {
    int keyLow = 0, keyHigh = 127, velLow = 1, velHigh = 127;
    int rootNote = 60;
    float fineTuneCents = 0;   // measured deviation of the sample from rootNote (compensated on playback)
    float gainDb = 0;
    std::shared_ptr<const AudioBuffer> audio;
};

struct Keymap {
    std::vector<KeyZone> zones;
    bool oneShot = false;      // false: note-off releases
    float releaseMs = 120.f;
    /// One sample across the whole keyboard (any library sample or pad).
    static Keymap chromatic(std::shared_ptr<const AudioBuffer> audio, int rootNote = 60, float fineTuneCents = 0);
    /// Several samples mapped to their root notes; ranges split halfway between neighbours (multisample).
    static Keymap fromRoots(std::vector<KeyZone> zones);
    const KeyZone* find(int note, int velocity) const;
};

/// Realtime chromatic sampler for keymaps (library audition, pad "play chromatically", RESAMPLE multisamples).
class KeymapPlayer {
public:
    enum class VoiceMode { Poly, MonoRetrigger };
    explicit KeymapPlayer(int maxVoices = 16) : voices_(size_t(std::max(1, maxVoices))) {}
    void prepare(double sampleRate) { sampleRate_ = sampleRate; }
    /// Any non-audio thread (calls are serialised). Keymaps stay alive until no voice plays from them any more, so
    /// swapping keymaps quickly (scrolling through a library with preview on) never frees audio that's still sounding.
    void setKeymap(std::shared_ptr<const Keymap> k);
    void setKeyboard(const KeyboardSettings& k) { keyboard_ = k; }
    void setVoiceMode(VoiceMode m) { mode_ = m; }
    /// Audio thread; stereo out; raw MIDI (note on/off, CC 64 sustain, CC 123 all notes off).
    void render(float* outL, float* outR, int frames, const MidiEvent* events, int numEvents);
    int activeVoices() const;

private:
    struct Voice { bool active = false, releasing = false; const AudioBuffer* buf = nullptr; int key = -1; double pos = 0, step = 1;
                   float gain = 1, fade = 1, fadeStep = 0; uint64_t age = 0, gen = 0; };
    std::shared_ptr<const Keymap> keymap_, pending_;
    uint64_t keymapGen_ = 0;
    std::atomic<uint64_t> pendingGen_{0}, minLiveGen_{0};  // oldest keymap generation the audio thread still uses
    std::vector<std::pair<uint64_t, std::shared_ptr<const Keymap>>> retired_;
    uint64_t nextGen_ = 0;
    std::mutex setLock_;
    std::atomic<bool> hasPending_{false};
    std::vector<Voice> voices_;
    KeyboardSettings keyboard_;
    VoiceMode mode_ = VoiceMode::Poly;
    double sampleRate_ = 44100;
    uint64_t clock_ = 0;
    bool sustain_ = false;
    std::array<int16_t, 128> mapped_{};
};

}  // namespace maxdesk
