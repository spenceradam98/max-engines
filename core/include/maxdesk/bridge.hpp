// MaxDesk core — MAX Tracker bank bridge.
//
// Implements the contract in docs/MAXBANK_FORMAT.md (version 1) — the format MAX Tracker's IMPORT BANK reads and
// its EXPORT BANK writes. Field names and meanings follow that document. The only additions are the optional
// MaxDesk extensions listed there (audio.bakePasses, and `audio` / `tags` in a .slice), which the tracker ignores.
//
//   Package (.zip):  <bank-name>.maxbank   (manifest at the root; paths relative to it)
//                    audio/NN-name.wav     (16-bit PCM WAV, at the rate the audio was rendered)
//                    slices/NN-name.slice  (frame offsets counted at that WAV's sample rate)
#pragma once
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "maxdesk/audio_buffer.hpp"
#include "maxdesk/categorizer.hpp"
#include "maxdesk/features.hpp"
#include "nlohmann/json.hpp"

namespace maxdesk::bridge {

using json = nlohmann::ordered_json;
constexpr int kFormatVersion = 1;
constexpr size_t kMaxSlots = 48;
constexpr size_t kBankNameChars = 40, kSlotNameChars = 24;

/// `audio` block: what the organizer did to the audio (bank-level, or per-sample override).
struct AudioInfo {
    std::optional<int> bitDepth;          // reduced-to bit depth, e.g. 12
    std::optional<double> sampleRate;     // reduced-to rate, e.g. 26040
    std::optional<int> bakePasses;        // MaxDesk extension: 12-bit bake rounds (1..4); the tracker ignores it
    std::optional<double> gainOffsetDb;   // gain baked into the file (tracker trims by the negative)
    std::optional<bool> prerendered;      // lo-fi character already in the samples
    std::string emulation;                // free label, e.g. "SP-1200"
    bool empty() const { return !bitDepth && !sampleRate && !bakePasses && !gainOffsetDb && !prerendered && emulation.empty(); }
    bool operator==(const AudioInfo& o) const {
        return bitDepth == o.bitDepth && sampleRate == o.sampleRate && bakePasses == o.bakePasses && gainOffsetDb == o.gainOffsetDb &&
               prerendered == o.prerendered && emulation == o.emulation;
    }
    bool operator!=(const AudioInfo& o) const { return !(*this == o); }
};

struct LoopSpec {
    std::optional<double> bpm, beats, bars;
    std::string sync;  // "stretch" | "repitch" | "off" (empty → field omitted; tracker default is stretch)
};

struct SliceRegion { uint64_t start = 0, end = 0; std::string name; };

/// `.slice` document. Frames are counted at `sampleRate` — the rate of the source WAV as written.
struct SliceMap {
    std::string source;                   // audio path (relative to the .slice / manifest)
    std::optional<double> sampleRate;
    std::optional<uint64_t> length;       // frames
    std::optional<double> bpm, beats;
    std::vector<SliceRegion> slices;      // either slices …
    std::vector<uint64_t> onsets;         // … or onsets (also read from "transients")
    std::optional<AudioInfo> audio;       // MaxDesk extension: processing of the source (bitDepth, bakePasses, …)
    std::vector<std::string> tags;        // MaxDesk extension: the sample's tags (e.g. VOX text)
    /// Resolved regions: slices as given, or onset-to-onset ranges ending at length / fileFrames.
    std::vector<SliceRegion> regions(uint64_t fileFrames = 0) const;
};

struct BankSample {
    std::string id, name;
    std::string file, url, data;          // give one: data (data: URI) → file → url
    std::string category;
    std::vector<std::string> tags;
    std::optional<int> slot;              // 1..48
    std::optional<int> rootNote;          // MIDI; serialised as "C-4" style
    std::string mode;                     // "oneshot" | "loop" | "slices" (empty → tracker infers)
    std::optional<LoopSpec> loop;
    std::string slicesPath;               // path to a .slice …
    std::optional<SliceMap> slicesInline; // … or an inline slice object
    std::optional<uint64_t> start, end;   // trim, frames at the file's rate
    std::optional<AudioInfo> audio;       // per-sample override
    std::optional<double> gainDb;         // -48..+24
    std::optional<int> choke;

    // ---- export payload (not part of the manifest) ----
    std::shared_ptr<const AudioBuffer> buffer;  // audio to write; entries sharing a buffer share one WAV
    std::string sourcePath;                     // or: an existing file to copy (WAV) / encode
    bool requantized = false;                   // already on a coarse grid (bitcrushed): no dither on export
    std::optional<SliceMap> sliceMap;           // slice grid to write as slices/NN-name.slice (frames at buffer rate)
};

struct MaxBank {
    std::string id, name, category;
    std::string kind = "bank";            // "bank" | "drumkit" (hint only)
    std::string author = "MaxDesk Sample Organizer";
    std::string description, created;
    std::optional<double> bpm;
    std::optional<AudioInfo> audio;
    std::vector<BankSample> samples;      // pad order, ≤ 48
};

// ---- note names ----------------------------------------------------------------------------------------------
/// MIDI → tracker note name ("C-4" = 60, "C#3" = 49).
std::string noteName(int midi);
/// Accepts 60, "60", "C-4", "C4", "C#3", "Db3". Returns nullopt for garbage.
std::optional<int> parseNote(const json& v);

// ---- JSON ----------------------------------------------------------------------------------------------------
json toJson(const AudioInfo& a);
AudioInfo audioFromJson(const json& j);
json toJson(const SliceMap& s);
SliceMap sliceMapFromJson(const json& j);
json toJson(const MaxBank& b);         // manifest exactly as written into the package
MaxBank bankFromJson(const json& j);   // tolerant reader (unknown fields ignored, version ≥ 1 accepted)

// ---- validation ----------------------------------------------------------------------------------------------
struct Issue {
    enum class Level { Warning, Error } level = Level::Warning;
    std::string where, message;
};
/// Checks a bank before export (payload-aware): > 48 samples, slot range/duplicates, missing audio,
/// empty slice grids, offsets beyond the file, gain range, mode/loop/slices consistency.
std::vector<Issue> validateBank(const MaxBank& b);

// ---- packages ------------------------------------------------------------------------------------------------
struct PackageOptions {
    int bitDepth = 16;          // WAV container depth (a 12-bit render sits in 16-bit, as the format allows)
    bool dither = true;         // TPDF on requantisation, skipped for requantized (crushed) buffers
    bool directoryEntries = true;
    bool failOnErrors = true;   // refuse to write when validateBank reports an Error
};
struct PackageReport {
    std::string path, manifestName;
    std::vector<std::string> entries;
    std::vector<Issue> issues;
};
std::string slug(const std::string& s);
/// Writes <dir>/<bank-name>.zip (or `zipPath` if it ends in .zip). Manifest at the root, audio/, slices/.
PackageReport writePackage(const MaxBank& bank, const std::string& zipPath, const PackageOptions& opt = {});

/// A bank read back from a package / loose files, with decoded audio and slice maps.
struct ImportedSample {
    BankSample meta;                     // as in the manifest, with inherited category / audio / loop.bpm applied
    std::string resolvedMode;            // after the tracker's inference rules
    AudioBuffer audio;
    std::optional<SliceMap> slices;      // resolved .slice (from path or inline)
    double fileSampleRate = 0;
};
struct ImportedBank {
    MaxBank bank;
    std::vector<ImportedSample> samples;
    std::vector<Issue> issues;
};
/// Opens a .zip package, a .maxbank (loose files next to it, or data: URIs), or a lone .slice + its audio.
ImportedBank importBank(const std::string& path);
/// Re-reads a written package and checks it the way the tracker will load it.
std::vector<Issue> validatePackage(const std::string& zipPath);

/// Maps a MaxDesk category to the tracker's bank/sample category text ("Kicks", "Rave Stabs", "Jungle Breaks", …).
std::string trackerCategory(Category c);
/// Best-effort reverse mapping for imported banks (free text → MaxDesk category).
Category categoryFromTrackerText(const std::string& text);
/// The format's mode-inference rules (used when a manifest leaves `mode` out).
std::string inferMode(const BankSample& s, const std::string& bankCategory);

std::string nowIso8601();
/// Valid UTF-8 stays as it is; any byte that isn't part of a valid sequence is read as Latin-1 (old CUE sheets,
/// ID3v1 / RIFF INFO tags, mislabelled ID3v2). JSON needs valid UTF-8: one bad name used to make a whole save fail.
std::string toUtf8(const std::string& s);
/// JSON text that never throws: strings are made valid UTF-8 first (toUtf8). For indexes and settings.
std::string dumpJson(json j, int indent = 1);
/// Loading: numbers an older save wrote as null (NaN / infinity) become 0 inside arrays, recursively.
void denullArrays(json& j);
std::string relativeTo(const std::string& path, const std::string& baseDir);
std::string base64Encode(const uint8_t* data, size_t n);
std::vector<uint8_t> base64Decode(const std::string& s);
/// Loudness matching for default slot gain (dB): target RMS, limited by peak headroom.
float defaultGainOffset(float rmsDb, float peakDb, float targetRmsDb = -18.f);

}  // namespace maxdesk::bridge
