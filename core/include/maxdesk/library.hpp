// MaxDesk core — Library orchestrator: index, parallel scan/analysis, duplicates, slicing jobs, auto-kit,
// and the hand-offs to the ES2 exporter and the Max Tracker bridge. The GUI and CLI both drive this.
#pragma once
#include <atomic>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "maxdesk/bridge.hpp"
#include "maxdesk/categorizer.hpp"
#include "maxdesk/crawler.hpp"
#include "maxdesk/es2.hpp"
#include "maxdesk/features.hpp"
#include "maxdesk/fingerprint.hpp"
#include "maxdesk/kit.hpp"
#include "maxdesk/print_engine.hpp"
#include "maxdesk/slicer.hpp"
#include "maxdesk/wav_io.hpp"

namespace maxdesk {

struct SampleRecord {
    std::string id;                    // stable: hash of absolute path
    std::string path, root, relPath, ext;
    uint64_t size = 0;
    int64_t mtimeToken = 0;
    AudioFileInfo info;
    bool analysed = false;
    std::string error;                 // decode/analysis failure (e.g. needs app decoder)
    Features features;
    Classification cls;
    std::optional<Category> userCategory;  // manual override wins
    std::string pcmHash;
    Fingerprint fingerprint;           // prefix (64 sub-fingerprints) — enough for duplicate detection
    std::string duplicateOf;           // id of the keeper, if this is a duplicate
    bool exactDuplicate = false;
    bool sliceable = false;            // long multi-region file or loop → offer in the Slicer deck

    // Sample-CD provenance. A track that was auto-sliced is a "container" (kept, not offered as a sample);
    // each hit cut from it is a derived record pointing back at it.
    bool isContainer = false;          // auto-sliced sample-CD track / CUE track
    bool hidden = false;               // removed from the library view by the user (file untouched)
    std::string parentId;              // derived records: the container they came from
    uint64_t parentStart = 0, parentEnd = 0;  // frames within the parent
    int cueTrack = 0;                  // >0 when the parent is a CUE-sheet track
    std::vector<std::string> sliceManifests;  // .slice files produced for loops found on this track
    std::vector<std::string> tags;     // user / generator tags (e.g. VOX: "vox", "text: rinse it"); exported to banks
    bridge::AudioInfo audio;           // lo-fi render already in the file (RESAMPLE bit reducer): goes into bank `audio`
    bool manual = false;               // added by addFiles (drag-drop, RESAMPLE, VOX, sequencer): kept across rescans
    int64_t lastUsed = 0;              // unix seconds of the last preview / use (RECENTLY USED collection)
    std::string colour;                // colour label: "red" "orange" "yellow" "green" "blue" "purple" or empty
    std::optional<int> userRootNote;   // corrections (bulk correction in LIBRARY) win over analysis
    std::optional<int> userKey;        // 0..11 major, 12..23 minor
    std::optional<double> userBpm;
    // Offline / missing files: the drive is unplugged, the folder couldn't be read, or the file is gone. The record
    // (analysis, tags, category, colour, playlists) is kept and comes back when the file is reachable again.
    bool missing = false;
    int64_t missingSince = 0;          // unix seconds

    int rootNote() const { return userRootNote ? *userRootNote : features.midiNote >= 0 ? features.midiNote : 60; }
    int key() const { return userKey ? *userKey : features.key; }
    double bpm() const { return userBpm ? *userBpm : features.bpm; }

    Category category() const { return userCategory ? *userCategory : cls.best; }
    double quality() const { return double(info.bitDepth) * 1000.0 + info.sampleRate / 100.0 + (parentId.empty() ? 100000.0 : 0.0); }  // originals keep
};

struct ScanOptions {
    CrawlOptions crawl;
    FeatureOptions features;
    Categorizer::Options categorizer;
    unsigned threads = 0;              // 0 = hardware_concurrency
    bool reanalyseAll = false;
    float nearDuplicateThreshold = 0.90f;
    // Sample-CD auto-slicing during scan
    bool autoSliceSampleCds = true;
    double sampleCdMinSec = 6.0;       // a track must be at least this long …
    int sampleCdMinRegions = 3;        // … and contain at least this many silence-separated regions
    bool readCueSheets = true;         // split CUE/BIN and CUE/WAV whole-disc rips into tracks first
    double chunkSec = 300.0;           // files longer than this are sliced in chunks (bounded memory)
    SlicerOptions slicer;
};

struct ScanProgress { size_t total = 0, done = 0; std::string current; };

struct ScanReport {
    CrawlStats crawl;
    size_t added = 0, updated = 0, removed = 0, unchanged = 0, failed = 0;
    size_t missing = 0;     // kept but not reachable (offline drive, unreadable folder, file gone)
    size_t offline = 0;     // … of which on an unreachable root / unreadable folder
    size_t restored = 0;    // were missing, found again
    size_t relinked = 0;    // missing file found under a new path (same name + size + audio): user data carried over
    size_t containersSliced = 0, derivedHits = 0, derivedLoops = 0, cueTracks = 0;
    size_t duplicateGroups = 0, duplicates = 0;
    double seconds = 0;
};

/// Destructive lo-fi renders for bank export (recorded in the bank's `audio` block).
enum class LofiPreset { None, SP1200, SP1200Baked, S950, MPC60 };
PadEdit lofiPreset(LofiPreset p);

struct BankExportOptions {
    size_t maxSlots = 48;
    bool skipDuplicates = true;
    bool breaksAsSlicesAndLoop = true;  // every break twice: "slices" + "loop" (the format's default pairing)
    std::string loopSync = "stretch";
    bool loudnessMatch = true;          // gainDb trims so slots sit at similar loudness
    std::optional<PadEdit> lofi;        // e.g. lofiPreset(LofiPreset::SP1200)
    PrintOptions print;
};

enum class RemoveMode {
    HideFromLibrary,  // keep the file exactly where it is; just drop it from the library view/banks/kits
    MoveToTrash       // move the file into <workspace>/Trash/<batch>/ (undo with restore())
};
struct RemoveReport { size_t removed = 0, hidden = 0, trashed = 0, restored = 0, failed = 0; std::string batch; };

/// Multi-select helpers for the LIBRARY deck (shift/ctrl-click, "select all duplicates", "select low confidence").
struct SelectionQuery {
    std::optional<Category> category;
    float maxConfidence = 1.f;
    bool duplicatesOnly = false, includeHidden = false;
    std::string pathContains;
    double minDurationSec = 0, maxDurationSec = 0;
};

enum class SortedViewMode { Hardlink, Symlink, Copy };  // Hardlink falls back to Symlink, then Copy

struct SortedViewReport { size_t files = 0, linked = 0, copied = 0, failed = 0; std::string root; };

/// AUTO-SORT: copy or link samples into <destination>/<folder>/<file name>. Originals are never moved or renamed.
enum class SortFileMode { Copy, Hardlink, Symlink };  // a link that can't be made (other drive, no permission) is copied
struct SortFileJob { std::string source; std::string folder; };  // folder: relative to the destination, '/' separated
struct SortFilesReport {
    size_t files = 0, done = 0, linked = 0, copied = 0;
    size_t alreadyThere = 0;  // the same sample was already at its place (an earlier sort): left as it is
    size_t renamed = 0;       // a different file had the name: this one became "<name> (2).wav" and so on
    size_t failed = 0;
    bool cancelled = false;
    std::string firstError;
};
/// Any thread. Never throws: every file system error is counted in `failed` and the first one kept in `firstError`.
/// `progress(done, total)` is called after each file; `cancel` stops between files.
SortFilesReport sortFiles(const std::vector<SortFileJob>& jobs, const std::string& destination, SortFileMode mode,
                          const std::function<void(size_t, size_t)>& progress = {}, const std::atomic<bool>* cancel = nullptr);

/// One track of a CUE sheet, resolved to an audio file and a frame range.
struct CueTrack {
    int number = 0;
    std::string title, performer;
    std::string file;                  // absolute path of the referenced WAV/AIFF/BIN
    bool rawCdda = false;              // .bin: headerless 44.1 kHz / 16-bit / stereo little-endian
    uint64_t startFrame = 0, endFrame = 0;  // endFrame 0 = to end of file
};
std::vector<CueTrack> parseCueSheet(const std::string& cuePath);



class Library {
public:
    explicit Library(std::string workspaceDir);
    const std::string& workspace() const { return workspace_; }
    std::string indexPath() const;

    void load();        // no-op if the index doesn't exist yet
    void save() const;  // atomic

    ScanReport scan(const std::vector<std::string>& roots, const ScanOptions& opt = {},
                    const std::function<void(const ScanProgress&)>& progress = {},
                    const std::atomic<bool>* cancel = nullptr);

    const std::map<std::string, SampleRecord>& records() const { return records_; }
    const SampleRecord* find(const std::string& idOrPath) const;
    std::vector<const SampleRecord*> byCategory(Category c, bool includeDuplicates = false) const;

    /// Manual correction; also appended to corrections.jsonl (training data for a future ICategoryModel).
    void setUserCategory(const std::string& id, Category c);
    /// Puts back a category override as it was (undo / redo): not logged as a correction, nullopt clears it.
    void restoreUserCategory(const std::string& id, std::optional<Category> c);
    /// Replaces a record's tags (favourites are the tag "fav").
    void setTags(const std::string& id, std::vector<std::string> tags);
    /// Known tempo (sequencer exports, user edits): overrides the analysed BPM.
    void setTempo(const std::string& id, double bpm);
    /// Records that the file already carries a lo-fi render (bit depth, bake passes, rate) for bank manifests.
    void setAudioInfo(const std::string& id, const bridge::AudioInfo& a);
    /// Marks a record as just used (preview, send to a deck). Not saved until the next save().
    void touch(const std::string& id);
    void setColour(const std::string& id, const std::string& colour);
    /// Bulk corrections (nullopt clears the correction and goes back to the analysed value).
    void setRootNote(const std::string& id, std::optional<int> midiNote);
    void setKey(const std::string& id, std::optional<int> key);
    void setBpm(const std::string& id, std::optional<double> bpm);
    /// Renames a file on disk (same folder, extension kept) and updates the record. Returns the new path.
    std::string renameFile(const std::string& id, const std::string& newStem);
    /// Moves a file into another folder and updates the record (and keeps it as a manual record when the new folder
    /// is outside the library roots). Returns the new path.
    std::string moveFile(const std::string& id, const std::string& destDir);
    /// Drops every scanned record that came from `root` (the folder was removed from the library). Files untouched.
    size_t forgetRoot(const std::string& root);
    /// Checks every record's file without scanning (fast: one stat per file): reachable ones lose the missing mark,
    /// unreachable ones get it. Run when a drive is plugged in or unplugged. Returns {now missing, restored}.
    std::pair<size_t, size_t> verifyAvailability();
    /// Drops records marked missing (optionally only those under `root`). Files untouched.
    size_t forgetMissing(const std::string& root = {});
    size_t missingCount() const;

    SliceOutput slice(const std::string& path, const SlicerOptions& opt = {}) const;

    /// Indexes specific files immediately (RESAMPLE captures, drag-and-drop, "sample into library").
    /// `forced` pins the category (user choice in the deck). Returns record ids. Duplicate flags refresh on next scan.
    std::vector<std::string> addFiles(const std::vector<std::string>& paths, const ScanOptions& opt = {},
                                      std::optional<Category> forced = std::nullopt, const std::string& tag = "",
                                      const std::vector<std::string>& tags = {});

    /// Picks the most confident non-duplicate sample per role into a standard 16-pad layout.
    DrumKit autoKit(const std::string& name) const;

    /// One MAX Tracker bank per non-empty category (Kicks, Rave Stabs, Jungle Breaks, …), split at 48 slots.
    std::vector<bridge::MaxBank> categoryBanks(const std::string& prefix = "", const BankExportOptions& opt = {}) const;
    /// A bank from a user selection, in selection order (slots 1..N).
    bridge::MaxBank bankFromSelection(const std::string& name, const std::vector<std::string>& ids,
                                      const BankExportOptions& opt = {}) const;
    /// Bank entries for one record (breaks → slices + loop entries sharing one WAV).
    std::vector<bridge::BankSample> bankSamplesFor(const SampleRecord& r, const BankExportOptions& opt = {}) const;

    // Multi-select + delete
    std::vector<std::string> select(const SelectionQuery& q) const;
    std::vector<std::string> selectDuplicates() const;
    RemoveReport remove(const std::vector<std::string>& ids, RemoveMode mode = RemoveMode::HideFromLibrary);
    RemoveReport restore(const std::string& trashBatchManifest);
    void unhide(const std::vector<std::string>& ids);
    /// Links a loop record to its .slice map (Slicer deck writes) so bank export emits slices + loop entries.
    void setSliceManifest(const std::string& id, const std::string& slicePath);

    /// Materialises workspace/Sorted/<Category>/<file> without touching the originals.
    SortedViewReport buildSortedView(SortedViewMode mode = SortedViewMode::Hardlink, bool skipDuplicates = true) const;

    /// (old path, new path) of files the last scan relinked; the app moves playlist entries along. Cleared by take.
    size_t loadSkipped() const { return loadSkipped_; }  // records the last load() couldn't read
    std::vector<std::pair<std::string, std::string>> takeRelinked() { auto v = std::move(relinked_); relinked_.clear(); return v; }

private:
    std::vector<std::pair<std::string, std::string>> relinked_;
    size_t loadSkipped_ = 0;
    struct SourceUnit;  // one file, or one CUE track
    void sliceContainer(const SourceUnit& u, const AudioBuffer* preloaded, const ScanOptions& opt,
                        std::vector<SampleRecord>& derived, ScanReport& rep) const;
    std::string workspace_;
    std::map<std::string, SampleRecord> records_;
};

/// Prints every pad and packs it for the ES2. Pad names become "<prefix><pad name>" (16 chars max).
std::vector<es2::Sample> kitToEs2Samples(const DrumKit& kit, const SampleLoader& load, const PrintOptions& opt,
                                         int firstNumber = 0);
/// A sliced loop as one ES2 sample with native slice points (category Loop, looping, slices ≤ 64).
es2::Sample loopToEs2Sample(const AudioBuffer& source, const LoopAnalysis& loop, const std::string& name);
/// Prints every pad and returns a MAX Tracker bank (kind "drumkit", slots = pads, choke groups, `audio` blocks).
bridge::MaxBank kitToMaxBank(const DrumKit& kit, const SampleLoader& load, const PrintOptions& opt = {});
/// ES2 export with safety rails: refuses to write over any library file; optional reference copies of the prints.
/// Sources are only read — the organised library is never modified, moved or renamed.
es2::ExportReport exportEs2(const std::string& path, std::vector<es2::Sample> samples, const es2::ExportOptions& opt = {},
                            const Library* library = nullptr, const std::string& printCopiesDir = "");

}  // namespace maxdesk
