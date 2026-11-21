// MaxDesk core — VOX: vocal stab generator. The speech itself comes from the platform's text-to-speech (the app's
// SpeechSynth, macOS system voices); this is the portable part: character presets (pitch / robot / arcade / radio …),
// silence trimming and the tags that travel into .maxbank / .slice manifests.
#pragma once
#include <string>
#include <vector>

#include "maxdesk/audio_buffer.hpp"

namespace maxdesk {

struct VoxPreset {
    std::string id, name;
    float semitones = 0.f;   // repitch (changes length too, like a sampler)
    enum class Fx { Clean, Robot, Arcade, SpeakSpell, Radio, Telephone, Megaphone, Dub, Stutter, Reverse, Choir, Whisper } fx = Fx::Clean;
};

/// The character presets offered next to every system voice (Clean, Deep Male, Pitched Female, Robotic, Arcade, …).
const std::vector<VoxPreset>& voxPresets();
const VoxPreset* findVoxPreset(const std::string& id);

/// Renders a character onto raw speech. Output: stereo-safe mono at `outRate`, trimmed, faded, peak -1 dBFS.
AudioBuffer applyVoxPreset(const AudioBuffer& speech, const VoxPreset& p, double outRate = 44100.0);

/// Cuts leading/trailing audio below `thresholdDb` (relative to peak) with short fades, so stabs start on the word.
AudioBuffer trimSpeech(const AudioBuffer& b, float thresholdDb = -45.f);

/// Tags for the library record / bank entry: "vox", "text: …", "voice: …", "character: …".
std::vector<std::string> voxTags(const std::string& text, const std::string& voice, const std::string& preset);

/// Filename-safe stem: "Rinse It - Daniel - Robotic".
std::string voxFileStem(const std::string& text, const std::string& voice, const std::string& preset);

}  // namespace maxdesk
