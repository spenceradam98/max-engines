#include "maxdesk/crawler.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <functional>
#include <set>
#include <system_error>

namespace fs = std::filesystem;

namespace maxdesk {
namespace {

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool hiddenName(const std::string& n) {
    return (!n.empty() && n[0] == '.') || n == "__MACOSX" || n == "$RECYCLE.BIN" || n == "System Volume Information";
}

std::string errText(const std::error_code& ec) { return ec ? " (" + ec.message() + ")" : std::string(); }

}  // namespace

bool CrawlStats::incomplete(const std::string& path) const {
    auto under = [&](const std::string& dir) {
        if (dir.empty() || path.size() < dir.size() || path.compare(0, dir.size(), dir) != 0) return false;
        return path.size() == dir.size() || path[dir.size()] == '/' || path[dir.size()] == '\\' || dir.back() == '/';
    };
    for (const auto& r : unreachableRoots) if (under(r)) return true;
    for (const auto& d : unreadableDirs) if (under(d)) return true;
    return false;
}

CrawlStats Crawler::crawl(const std::vector<std::string>& roots, const FileCallback& onFile, const std::atomic<bool>* cancel) const {
    CrawlStats st;
    std::set<std::string> exts;
    for (const auto& e : opt_.extensions) exts.insert(lower(e));
    std::set<fs::path> excluded;
    for (const auto& e : opt_.excludeDirs) {
        std::error_code ec;
        const auto c = fs::weakly_canonical(fs::u8path(e), ec);
        if (!ec) excluded.insert(c);
    }
    auto cancelled = [&] { return cancel && cancel->load(std::memory_order_relaxed); };

    for (const auto& rootStr : roots) {
        std::error_code ec;
        const fs::path given = fs::u8path(rootStr);
        // An unplugged drive: /Volumes/Name is gone (or, on some systems, an empty mount point that can't be read).
        if (!fs::is_directory(given, ec) || ec) {
            st.unreachableRoots.push_back(rootStr);
            ++st.errors;
            st.log.push_back(rootStr + ": not reachable" + errText(ec));
            continue;
        }
        fs::path root = fs::weakly_canonical(given, ec);
        if (ec || root.empty()) { root = given; ec.clear(); }  // can't resolve links: walk it as given
        {
            fs::directory_iterator probe(root, fs::directory_options::skip_permission_denied, ec);
            if (ec) {
                st.unreachableRoots.push_back(rootStr);
                ++st.errors;
                st.log.push_back(rootStr + ": can't be opened" + errText(ec));
                continue;
            }
        }
        const size_t matchedBefore = st.filesMatched, dirsBefore = st.dirsVisited, errorsBefore = st.errors,
                     unreadableBefore = st.unreadableDirs.size();
        std::set<fs::path> visited{root};  // loop guard: every folder entered, by canonical path
        struct Dir { fs::path path; size_t depth; };
        std::vector<Dir> stack{{root, 0}};
        while (!stack.empty()) {
            if (cancelled()) { st.cancelled = true; return st; }
            const Dir dir = stack.back();
            stack.pop_back();
            ++st.dirsVisited;
            std::vector<fs::path> subdirs;
            bool listedAll = true;
            try {
                fs::directory_iterator it(dir.path, fs::directory_options::skip_permission_denied, ec), end;
                if (ec) { listedAll = false; ec.clear(); }
                for (; !ec && it != end; it.increment(ec)) {
                    if (cancelled()) { st.cancelled = true; return st; }
                    const fs::directory_entry& de = *it;
                    const std::string name = de.path().filename().u8string();
                    if (opt_.skipHidden && hiddenName(name)) { ++st.filesSkipped; continue; }
                    std::error_code e2;
                    const bool link = de.is_symlink(e2);
                    if (de.is_directory(e2)) {
                        if (link && !opt_.followSymlinks) continue;
                        subdirs.push_back(de.path());
                        continue;
                    }
                    if (e2) { ++st.errors; continue; }
                    if (!de.is_regular_file(e2) || e2) continue;   // sockets, devices, broken links
                    const std::string ext = lower(de.path().extension().u8string());
                    if (!exts.count(ext)) { ++st.filesSkipped; continue; }
                    const uint64_t size = de.file_size(e2);
                    if (e2) { ++st.errors; continue; }             // locked / vanished between listing and stat
                    if (size < opt_.minBytes) { ++st.filesSkipped; continue; }
                    FileRecord r;
                    r.path = de.path().u8string();
                    r.root = root.u8string();
                    r.relPath = de.path().lexically_relative(root).u8string();
                    if (r.relPath.empty()) r.relPath = name;
                    r.ext = ext;
                    r.size = size;
                    const auto t = de.last_write_time(e2);
                    r.mtimeToken = e2 ? 0 : static_cast<int64_t>(t.time_since_epoch().count());
                    ++st.filesMatched;
                    try { onFile(r); } catch (...) { ++st.errors; }
                }
                if (ec) { listedAll = false; ++st.errors; }
            } catch (...) {
                listedAll = false;  // anything the library throws (bad UTF-8 names, I/O) costs this folder only
                ++st.errors;
            }
            if (!listedAll) st.unreadableDirs.push_back(dir.path.u8string());
            // Deepest-first keeps memory small; sorted so scans are reproducible.
            std::sort(subdirs.begin(), subdirs.end(), std::greater<>());
            for (const auto& sd : subdirs) {
                if (dir.depth + 1 >= opt_.maxDepth) { ++st.filesSkipped; continue; }
                std::error_code e3;
                const fs::path canon = fs::weakly_canonical(sd, e3);
                const fs::path key = e3 ? sd : canon;
                if (excluded.count(key)) continue;
                if (!visited.insert(key).second) { ++st.loopsSkipped; continue; }
                stack.push_back({sd, dir.depth + 1});
            }
        }
        // Safety net: if the folder-by-folder walk found nothing in a folder that opened fine, walk it again the
        // way 0.4.0 did (one recursive iterator). Files it finds count normally.
        if (st.filesMatched == matchedBefore) {
            const size_t again = st.filesMatched;
            std::error_code rec;
            fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, rec), end;
            while (!rec && it != end) {
                if (cancelled()) { st.cancelled = true; return st; }
                try {
                    const fs::directory_entry& de = *it;
                    const std::string name = de.path().filename().u8string();
                    std::error_code e2;
                    if (de.is_directory(e2)) {
                        bool skip = (opt_.skipHidden && hiddenName(name)) || size_t(it.depth()) + 1 >= opt_.maxDepth ||
                                    (de.is_symlink(e2) && !opt_.followSymlinks);
                        if (!skip && excluded.count(fs::weakly_canonical(de.path(), e2))) skip = true;
                        if (skip) it.disable_recursion_pending();
                    } else if (de.is_regular_file(e2) && !(opt_.skipHidden && hiddenName(name))) {
                        const std::string ext = lower(de.path().extension().u8string());
                        const uint64_t size = de.file_size(e2);
                        if (!e2 && exts.count(ext) && size >= opt_.minBytes) {
                            FileRecord r;
                            r.path = de.path().u8string();
                            r.root = root.u8string();
                            r.relPath = de.path().lexically_relative(root).u8string();
                            if (r.relPath.empty()) r.relPath = name;
                            r.ext = ext;
                            r.size = size;
                            const auto t = de.last_write_time(e2);
                            r.mtimeToken = e2 ? 0 : static_cast<int64_t>(t.time_since_epoch().count());
                            ++st.filesMatched;
                            try { onFile(r); } catch (...) { ++st.errors; }
                        }
                    }
                } catch (...) { ++st.errors; }
                it.increment(rec);
                if (rec) { ++st.errors; break; }
            }
            if (st.filesMatched > again)
                st.log.push_back(rootStr + ": fallback walk found " + std::to_string(st.filesMatched - again) + " files");
        }
        st.log.push_back(rootStr + " -> " + root.u8string() + ": " + std::to_string(st.filesMatched - matchedBefore) + " audio files in " +
                         std::to_string(st.dirsVisited - dirsBefore) + " folders, " + std::to_string(st.errors - errorsBefore) + " errors, " +
                         std::to_string(st.unreadableDirs.size() - unreadableBefore) + " unreadable folders" +
                         (st.unreadableDirs.size() > unreadableBefore ? " (first: " + st.unreadableDirs[unreadableBefore] + ")" : std::string()));
    }
    return st;
}

}  // namespace maxdesk
