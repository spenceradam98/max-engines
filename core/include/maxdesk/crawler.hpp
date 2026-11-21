// MaxDesk core — read-only recursive library crawler.
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace maxdesk {

struct CrawlOptions {
    std::vector<std::string> extensions{".wav", ".wave", ".aif", ".aiff", ".aifc", ".flac", ".mp3", ".ogg"};
    bool followSymlinks = false;   // when true, loops are broken via canonical-path tracking
    bool skipHidden = true;        // dot-files/dirs, __MACOSX, .AppleDouble, $RECYCLE.BIN
    size_t maxDepth = 64;
    uint64_t minBytes = 64;        // ignore stubs / resource forks
    std::vector<std::string> excludeDirs;  // e.g. the MaxDesk workspace, if it lives under a root
};

struct FileRecord {
    std::string path;       // absolute, UTF-8
    std::string root;       // which crawl root it came from
    std::string relPath;    // relative to root (preserves the user's folder structure for display/grouping)
    std::string ext;        // lowercase, with dot
    uint64_t size = 0;
    int64_t mtimeToken = 0; // opaque change token (filesystem clock ticks)
};

struct CrawlStats {
    size_t dirsVisited = 0, filesMatched = 0, filesSkipped = 0, errors = 0, loopsSkipped = 0;
    bool cancelled = false;
    /// Roots that weren't there (unplugged drive, unmounted volume, renamed folder) or couldn't be opened. Nothing
    /// under them was seen, so the library keeps their records (marked missing) instead of dropping them.
    std::vector<std::string> unreachableRoots;
    /// Folders that couldn't be listed completely (permissions, I/O errors, a drive that went away mid-scan).
    std::vector<std::string> unreadableDirs;
    bool incomplete(const std::string& path) const;  // path is under an unreachable root or an unreadable folder
    /// One line per root (what was found, how, what went wrong) for the scan log the app writes.
    std::vector<std::string> log;
};

/// Walks roots and invokes `onFile` per matching file. Never opens files for writing, never changes metadata.
/// Never throws: every filesystem call takes an error code, each folder is listed on its own (one unreadable folder
/// doesn't end the walk), symlink / alias loops are broken by canonical path, depth is capped.
class Crawler {
public:
    using FileCallback = std::function<void(const FileRecord&)>;
    explicit Crawler(CrawlOptions opt = {}) : opt_(std::move(opt)) {}
    CrawlStats crawl(const std::vector<std::string>& roots, const FileCallback& onFile,
                     const std::atomic<bool>* cancel = nullptr) const;

private:
    CrawlOptions opt_;
};

}  // namespace maxdesk
