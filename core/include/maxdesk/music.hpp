// MaxDesk core — MUSIC pool: a DJ music library kept completely apart from the sample library (its own index,
// folders, playlists). Reads track tags (ID3v1/v2, FLAC/Ogg Vorbis comments, MP4 atoms, WAV/AIFF ID3 + INFO),
// analyses BPM + beat grid + key over the whole track, auto-sorts the pool into Genre / BPM / Key folders (copy, link
// or move), keeps rekordbox-style playlists (folders, playlists, intelligent playlists) and exports the collection
// and playlists as rekordbox XML.
#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "maxdesk/audio_buffer.hpp"

namespace maxdesk {

struct TrackTags {
    std::string title, artist, album, genre, comment, label, remixer, composer, year, key;
    double bpm = 0;
    int rating = 0;        // 0..5
    int trackNumber = 0;
};
/// Never throws: unreadable files return empty tags.
TrackTags readTrackTags(const std::string& path);

struct TrackAnalysis {
    double bpm = 0;
    float bpmConfidence = 0;
    double firstBeatSec = 0;   // the first downbeat of the grid
    int key = -1;              // 0..11 major (C..B), 12..23 minor
    float keyConfidence = 0;
    float loudnessDb = -240;   // RMS of the loud half (for gain matching)
    double durationSec = 0;
    std::vector<uint8_t> overview;  // 3 bytes per point (low, mid, high peak, 0..255), kOverviewPoints points
};
constexpr int kOverviewPoints = 1200;
/// Whole-track analysis. bpmMin/bpmMax: the DJ tempo window (results are folded into it).
TrackAnalysis analyseTrack(const AudioBuffer& b, double bpmMin = 88, double bpmMax = 180);
/// Peaks for a waveform view (min/max per point, mono) — used by the full-track waveform.
void computePeaks(const AudioBuffer& b, size_t start, size_t end, int points, std::vector<float>& mins, std::vector<float>& maxs);

/// Camelot wheel code ("8A" = A minor, "8B" = C major) and parsing of the usual key spellings
/// ("Am", "A min", "Amin", "8A", "A#m", "Bbm", "F# major" …). -1 if not a key.
std::string camelotKey(int key);
std::string openKeyName(int key);  // "C maj" style via keyName
int parseKey(const std::string& s);
/// Keys that mix harmonically with `key` (same, ±1 on the wheel, relative major/minor).
std::vector<int> compatibleKeys(int key);

struct TrackRecord {
    std::string id;              // hash of the absolute path
    std::string path, root, relPath, ext;
    uint64_t size = 0;
    int64_t mtimeToken = 0;
    TrackTags tags;
    bool analysed = false;
    std::string error;
    TrackAnalysis analysis;
    double sampleRate = 0;
    int channels = 0;
    // User corrections win over tags and analysis.
    std::optional<double> userBpm;
    std::optional<int> userKey;
    std::optional<double> userFirstBeat;
    std::string userGenre;
    int rating = -1;             // -1 = use the tag's rating
    std::string colour;
    std::vector<std::string> myTags;  // free tags (rekordbox "My Tag")
    int64_t addedAt = 0, lastPlayed = 0;
    int playCount = 0;
    bool hidden = false;
    bool manual = false;         // added outside the music folders (drag-drop): kept across rescans
    std::array<double, 8> hotCues{-1, -1, -1, -1, -1, -1, -1, -1};  // DJ mode, seconds (-1 = empty)
    double cuePoint = -1;        // DJ mode memory cue

    std::string title() const;   // tag title, else the file name
    std::string artist() const { return tags.artist; }
    std::string genre() const { return userGenre.empty() ? tags.genre : userGenre; }
    double bpm() const { return userBpm ? *userBpm : analysis.bpm > 0 ? analysis.bpm : tags.bpm; }
    double firstBeat() const { return userFirstBeat ? *userFirstBeat : analysis.firstBeatSec; }
    int key() const;             // user, analysis, else the tag's key
    int stars() const { return rating >= 0 ? rating : tags.rating; }
    double durationSec() const { return analysis.durationSec; }
};

/// rekordbox-style intelligent playlist rules (all must match, or any with matchAny).
struct SmartRules {
    bool matchAny = false;
    std::string genreContains, artistContains, textContains, myTag;
    double bpmMin = 0, bpmMax = 0;
    int key = -1;                // with harmonic = true: every key that mixes with it
    bool harmonic = false;
    int yearMin = 0, yearMax = 0;
    int minRating = 0;
    std::string colour;
    int addedWithinDays = 0;
    int limit = 0;               // 0 = no limit
    bool empty() const;
};

struct Playlist {
    std::string id, name;
    std::string parent;          // folder id ("" = root)
    enum class Kind { Folder, Playlist, Smart } kind = Kind::Playlist;
    std::vector<std::string> items;  // track ids, in order (Playlist)
    SmartRules rules;                // Smart
};

struct MusicScanOptions {
    std::vector<std::string> extensions{".mp3", ".m4a", ".aac", ".mp4", ".flac", ".wav", ".wave", ".aif", ".aiff", ".ogg", ".alac"};
    bool skipHidden = true, followSymlinks = false;
    bool analyse = true;
    bool reanalyseAll = false;
    double bpmMin = 88, bpmMax = 180;  // drum & bass reads 172, not 86; hip-hop at 90 stays 90
    unsigned threads = 0;        // 0 = min(4, cores): whole tracks are decoded, so memory bounds the parallelism
};
struct MusicScanProgress { size_t total = 0, done = 0; std::string current; };
struct MusicScanReport {
    size_t added = 0, updated = 0, removed = 0, unchanged = 0, failed = 0;
    size_t offline = 0;  // kept: on a drive / folder that couldn't be reached this time
    double seconds = 0;
    std::vector<std::string> log;  // the crawler's per-folder lines
};

/// Auto-sorter: where each track goes. Pattern tokens: {genre} {bpm} {bpmrange} {key} {camelot} {artist} {year}
/// {letter} (first letter of the artist), separated by '/'. Originals are never touched unless mode = Move.
struct MusicSortOptions {
    std::string destination;     // folder the sorted tree is built in
    std::string pattern = "{genre}/{bpmrange}";
    int bpmBucket = 5;           // {bpmrange}: 120-124, 125-129 …
    enum class Mode { Copy, Link, Move } mode = Mode::Copy;
    bool renameFiles = false;    // "Artist - Title (BPM Key).ext"
};
struct MusicSortItem { std::string id, from, to; };
struct MusicSortReport { size_t files = 0, done = 0, failed = 0; std::string error; };

class MusicLibrary {
public:
    explicit MusicLibrary(std::string workspaceDir);
    std::string indexPath() const;
    void load();
    void save() const;

    std::vector<std::string> roots;   // the MUSIC folders (separate from the sample library's folders)

    MusicScanReport scan(const MusicScanOptions& opt = {}, const std::function<void(const MusicScanProgress&)>& progress = {},
                         const std::atomic<bool>* cancel = nullptr);
    /// Adds individual files (drag-drop). Returns the ids.
    std::vector<std::string> addFiles(const std::vector<std::string>& paths, const MusicScanOptions& opt = {});
    /// Re-analyses tracks (BPM / key / grid), e.g. after changing the tempo window.
    void reanalyse(const std::vector<std::string>& ids, const MusicScanOptions& opt = {},
                   const std::function<void(const MusicScanProgress&)>& progress = {});
    size_t forgetRoot(const std::string& root);

    const std::map<std::string, TrackRecord>& records() const { return records_; }
    const TrackRecord* find(const std::string& idOrPath) const;
    TrackRecord* edit(const std::string& id);   // for corrections; call save() after
    void touchPlayed(const std::string& id);
    /// Doubles / halves the BPM (and the grid) of tracks — the usual fix for 87 ↔ 174.
    void scaleBpm(const std::vector<std::string>& ids, double factor);

    // ---- playlists (music pool only) ----
    const std::vector<Playlist>& playlists() const { return playlists_; }
    Playlist* playlist(const std::string& id);
    std::string addPlaylist(const std::string& name, Playlist::Kind kind, const std::string& parent = {});
    void removePlaylist(const std::string& id);  // a folder takes its children with it
    void addToPlaylist(const std::string& playlistId, const std::vector<std::string>& trackIds, int at = -1);
    void removeFromPlaylist(const std::string& playlistId, const std::vector<int>& positions);
    void movePlaylistItem(const std::string& playlistId, int from, int to);
    /// Tracks of a playlist in order (smart playlists are evaluated now).
    std::vector<const TrackRecord*> playlistTracks(const std::string& id) const;
    bool matches(const TrackRecord& r, const SmartRules& rules) const;

    // ---- auto-sort ----
    std::vector<MusicSortItem> planSort(const std::vector<std::string>& ids, const MusicSortOptions& opt) const;
    MusicSortReport applySort(const std::vector<MusicSortItem>& plan, const MusicSortOptions& opt,
                              const std::function<void(size_t done, size_t total)>& progress = {});

    // ---- rekordbox ----
    /// rekordbox XML (DJ_PLAYLISTS v1.0.0): COLLECTION with every (or just `ids`) track — name, artist, album, genre,
    /// BPM, key (Tonality), rating, colour, comments, beat grid (TEMPO) — and the playlist tree (folders, playlists,
    /// intelligent playlists as their current tracks). Import it in rekordbox: Preferences > Advanced > rekordbox xml.
    std::string rekordboxXml(const std::vector<std::string>& ids = {}, const std::vector<std::string>& playlistIds = {}) const;
    void exportRekordboxXml(const std::string& path, const std::vector<std::string>& ids = {},
                            const std::vector<std::string>& playlistIds = {}) const;

private:
    void analyseRecord(TrackRecord& r, const MusicScanOptions& opt);
    std::string workspace_;
    std::map<std::string, TrackRecord> records_;
    std::vector<Playlist> playlists_;
    uint64_t nextId_ = 1;
};

/// The pattern filled in for one track (used by planSort and the sorter's preview).
std::string sortedRelativePath(const TrackRecord& r, const MusicSortOptions& opt);
/// Bars → seconds at a tempo (4/4).
inline double barsToSec(double bars, double bpm) { return bpm > 0 ? bars * 4.0 * 60.0 / bpm : 0.0; }

}  // namespace maxdesk
