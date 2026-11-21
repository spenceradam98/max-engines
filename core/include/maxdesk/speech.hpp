// MaxDesk core — SPEECH: a multi-voice analog-style formant speech synth (the VOX replacement). English text goes
// through a pronouncing dictionary + letter-to-sound rules to phonemes, the phonemes become a track of formant frames
// (Klatt-style: F1..F5, voicing, frication, aspiration), and the frames drive a cascade/parallel formant synth.
// The excitation is the synth's own glottal / saw / square / buzz / noise source, or any audio (a sample or a
// VST/AU instrument) as a talkbox (the carrier is filtered by the vocal tract) or a channel vocoder.
// Portable and deterministic: no platform TTS involved.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "maxdesk/audio_buffer.hpp"
#include "maxdesk/autosampler.hpp"

namespace maxdesk {

/// One 5 ms frame of vocal tract + source parameters (formants in Hz for an adult male tract; voices scale them).
struct SpeechFrame {
    float f[5]{500, 1500, 2500, 3300, 3750};
    float bw[5]{60, 90, 150, 250, 200};
    float av = 0;          // voicing amplitude 0..1
    float af = 0;          // frication amplitude 0..1 (parallel branch)
    float ah = 0;          // aspiration amplitude 0..1 (noise into the cascade)
    float fricF = 5000, fricBW = 2000, fricBypass = 0;  // frication colour: resonance and flat (bypass) share
    float nasal = 0;       // 0..1: nasal murmur (pole/zero pair)
    float f0 = 1;          // pitch relative to the voice's base pitch (intonation)
};

struct SpeechTrack {
    static constexpr double kFrameSec = 0.005;
    std::vector<SpeechFrame> frames;
    std::string phonemes;  // what was spoken, ARPAbet ("R IH1 N S , IH1 T")
    double durationSec() const { return double(frames.size()) * kFrameSec; }
};

/// A voice type: base pitch, tract size, source and character.
struct SpeechVoice {
    std::string id, name;
    float f0 = 110;              // Hz
    float formantScale = 1;      // tract length: 1 male, ~1.17 female, ~1.3 child
    enum class Source { Glottal, Saw, Square, Buzz, Noise } source = Source::Glottal;
    float breath = 0.04f;        // aspiration mixed into voicing
    float tilt = 0.35f;          // spectral tilt (0 bright .. 1 dark)
    float vibratoDepth = 0;      // semitones
    float vibratoRate = 5.5f;    // Hz
    float jitter = 0.008f;       // per-period pitch randomness
    float intonation = 1;        // scales the speech melody (0 = monotone)
    float pitchQuantize = 0;     // >0: pitch snaps to semitones (chip / robot voices)
};
const std::vector<SpeechVoice>& speechVoices();
int findSpeechVoice(const std::string& id);  // -1 if unknown

/// One singer of an ensemble.
struct SpeechPart {
    int voice = 0;               // index into speechVoices()
    float semitones = 0;         // interval from the ensemble's pitch
    float detuneCents = 0;
    float pan = 0;               // -1 .. 1
    float level = 1;
    float delayMs = 0;           // late entry (doubling, flams)
    float formantShift = 1;      // extra tract scaling on top of the voice's
};
struct SpeechEnsemble { std::string id, name; std::vector<SpeechPart> parts; };
/// Ready-made ensembles (Solo, Unison, Octaves, Power, Major, Minor, Choir, Robot Army …). Voice index -1 in a part
/// means "the voice chosen in the deck".
const std::vector<SpeechEnsemble>& speechEnsembles();

struct SpeechOptions {
    double sampleRate = 44100;
    float rate = 1;              // speaking rate (1 = normal)
    float pitchSemis = 0;        // transposes every part
    int note = -1;               // MIDI note >= 0: sing the text on this note (monotone, for sampler stabs)
    float intonation = 1;        // speech melody amount (multiplies each voice's own)
    float formantShift = 1;      // global tract scaling (gender / size)
    std::vector<SpeechPart> parts{SpeechPart{}};
    enum class Excitation { Internal, Talkbox, Vocoder } excitation = Excitation::Internal;
    const AudioBuffer* carrier = nullptr;  // Talkbox / Vocoder: any audio, looped if shorter than the speech
    float consonants = 0.8f;     // noise consonants mixed in with an external carrier (keeps words intelligible)
    bool trim = true;            // cut silence, -1 dBFS peak
    uint32_t seed = 1;
};

/// Dictionary + letter-to-sound. Words in [brackets] are taken as ARPAbet ("[R IH1 N S] it"). Punctuation becomes
/// pauses (", " short, ". ! ?" long). Numbers are read out.
std::string textToPhonemes(const std::string& text);
/// Phoneme string → frames (durations, coarticulation, stress and the sentence melody).
SpeechTrack phonemesToTrack(const std::string& phonemes, float rate = 1, float intonation = 1);
inline SpeechTrack buildSpeechTrack(const std::string& text, float rate = 1, float intonation = 1) {
    return phonemesToTrack(textToPhonemes(text), rate, intonation);
}
/// Renders every part of `o.parts` and mixes them to stereo.
AudioBuffer renderSpeech(const SpeechTrack& t, const SpeechOptions& o);
inline AudioBuffer speak(const std::string& text, const SpeechOptions& o) {
    return renderSpeech(buildSpeechTrack(text, o.rate, 1), o);
}
/// Holds `notes` on an instrument for `seconds` (offline) — the carrier for a talkbox / vocoder take.
AudioBuffer renderHostCarrier(IInstrumentHost& host, const std::vector<int>& notes, double seconds, double sampleRate,
                              int velocity = 110);
/// Channel vocoder: `modulator`'s spectral envelope imposed on `carrier` (bands log-spaced 80 Hz .. 11 kHz).
AudioBuffer vocode(const AudioBuffer& modulator, const AudioBuffer& carrier, int bands = 24, float sibilance = 0.5f);

/// Realtime talkbox for the audio engine: filters live audio (a playing plugin) through a speech track. Each
/// trigger() starts the words again (e.g. on every note-on). No allocation in process().
class LiveTalkbox {
public:
    LiveTalkbox();
    ~LiveTalkbox();
    void prepare(double sampleRate);
    void setTrack(std::shared_ptr<const SpeechTrack> t);  // audio thread (the engine swaps pointers)
    void setFormantShift(float s) { formantShift_ = s; }
    void setLoop(bool l) { loop_ = l; }
    void setMix(float m) { mix_ = m; }
    void trigger();
    /// In-place, mono. Outside the words (finished, not looping) the carrier passes through closed (silence) or dry
    /// depending on `holdLastFrame`.
    void process(float* mono, int n);
    bool holdLastFrame = true;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::shared_ptr<const SpeechTrack> track_;
    double pos_ = 0;  // samples
    float formantShift_ = 1, mix_ = 1;
    bool loop_ = false, playing_ = false;
};

/// Tags for the library record: "speech", "text: …", "voice: …", "ensemble: …".
std::vector<std::string> speechTags(const std::string& text, const std::string& voice, const std::string& ensemble,
                                    const std::string& excitation);

}  // namespace maxdesk
