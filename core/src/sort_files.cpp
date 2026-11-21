#include <filesystem>
#include <fstream>
#include <system_error>

#include "maxdesk/library.hpp"

namespace fs = std::filesystem;

namespace maxdesk {

namespace {

// Two paths hold the same sample: the same file (a link made by an earlier sort) or byte-identical copies.
bool sameContent(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    if (fs::equivalent(a, b, ec)) return true;
    ec.clear();
    const auto sa = fs::file_size(a, ec);
    if (ec) return false;
    const auto sb = fs::file_size(b, ec);
    if (ec || sa != sb) return false;
    std::ifstream fa(a, std::ios::binary), fb(b, std::ios::binary);
    if (!fa || !fb) return false;
    char ba[1 << 15], bb[1 << 15];
    while (fa && fb) {
        fa.read(ba, sizeof ba);
        fb.read(bb, sizeof bb);
        const auto na = fa.gcount(), nb = fb.gcount();
        if (na != nb || std::char_traits<char>::compare(ba, bb, size_t(na)) != 0) return false;
        if (na == 0) break;
    }
    return true;
}

// "<stem> (2)<ext>", "<stem> (3)<ext>" ... : the first name that is free or already holds this sample.
fs::path placeFor(const fs::path& dir, const fs::path& src, bool& same, bool& renamed) {
    same = renamed = false;
    const auto name = src.filename();
    fs::path dst = dir / name;
    std::error_code ec;
    for (int n = 2; fs::exists(fs::symlink_status(dst, ec)); ++n) {
        if (sameContent(src, dst)) { same = true; return dst; }
        dst = dir / fs::u8path(name.stem().u8string() + " (" + std::to_string(n) + ")" + name.extension().u8string());
        renamed = true;
    }
    return dst;
}

}  // namespace

SortFilesReport sortFiles(const std::vector<SortFileJob>& jobs, const std::string& destination, SortFileMode mode,
                          const std::function<void(size_t, size_t)>& progress, const std::atomic<bool>* cancel) {
    SortFilesReport rep;
    rep.files = jobs.size();
    const fs::path root = fs::u8path(destination);
    auto fail = [&](const std::string& what, const std::error_code& ec) {
        ++rep.failed;
        if (rep.firstError.empty()) rep.firstError = what + (ec ? ": " + ec.message() : std::string());
    };
    for (size_t i = 0; i < jobs.size(); ++i) {
        if (cancel && cancel->load()) { rep.cancelled = true; break; }
        const auto& job = jobs[i];
        try {
            const fs::path src = fs::u8path(job.source);
            std::error_code ec;
            if (!fs::is_regular_file(src, ec)) { fail(job.source + " is missing", ec); }
            else {
                const fs::path dir = root / fs::u8path(job.folder);
                fs::create_directories(dir, ec);
                if (ec) fail("can't create " + dir.u8string(), ec);
                else {
                    bool same = false, renamed = false;
                    const fs::path dst = placeFor(dir, src, same, renamed);
                    if (same) { ++rep.alreadyThere; ++rep.done; }
                    else {
                        bool ok = false;
                        if (mode == SortFileMode::Hardlink) { ec.clear(); fs::create_hard_link(src, dst, ec); ok = !ec; if (ok) ++rep.linked; }
                        if (mode == SortFileMode::Symlink) { ec.clear(); fs::create_symlink(fs::absolute(src, ec), dst, ec); ok = !ec; if (ok) ++rep.linked; }
                        if (!ok) {
                            ec.clear();
                            ok = fs::copy_file(src, dst, fs::copy_options::none, ec) && !ec;
                            if (ok) ++rep.copied;
                        }
                        if (ok) { ++rep.done; if (renamed) ++rep.renamed; }
                        else fail("can't write " + dst.u8string(), ec);
                    }
                }
            }
        } catch (const std::exception& e) {  // e.g. a name the file system can't represent
            ++rep.failed;
            if (rep.firstError.empty()) rep.firstError = job.source + ": " + e.what();
        }
        if (progress) progress(i + 1, jobs.size());
    }
    return rep;
}

}  // namespace maxdesk
