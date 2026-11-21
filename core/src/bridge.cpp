#include "maxdesk/bridge.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <set>

#include "maxdesk/wav_io.hpp"
#include "maxdesk/zip.hpp"

namespace fs = std::filesystem;

namespace maxdesk::bridge {
namespace {

const char* kNotes[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

double round3(double v) { return std::round(v * 1000.0) / 1000.0; }

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

template <class T>
void opt(const json& j, const char* k, std::optional<T>& out) {
    if (j.contains(k) && !j[k].is_null()) out = j[k].get<T>();
}
void str(const json& j, const char* k, std::string& out) {
    if (j.contains(k) && j[k].is_string()) out = j[k].get<std::string>();
}

std::string issueWhere(const BankSample& s, size_t i) {
    return "sample " + std::to_string(i + 1) + (s.name.empty() ? "" : " '" + s.name + "'");
}

}  // namespace

// ---- misc -----------------------------------------------------------------------------------------------------
std::string toUtf8(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    const auto* p = reinterpret_cast<const unsigned char*>(s.data());
    const size_t n = s.size();
    for (size_t i = 0; i < n;) {
        const unsigned char c = p[i];
        size_t len = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 0;
        bool ok = len > 0 && i + len <= n;
        for (size_t k = 1; ok && k < len; ++k) ok = (p[i + k] & 0xC0) == 0x80;
        if (ok && len == 2) ok = c >= 0xC2;                                        // overlong
        if (ok && len == 3) ok = !(c == 0xE0 && p[i + 1] < 0xA0) && !(c == 0xED && p[i + 1] >= 0xA0);  // overlong / surrogates
        if (ok && len == 4) ok = c <= 0xF4 && !(c == 0xF0 && p[i + 1] < 0x90) && !(c == 0xF4 && p[i + 1] >= 0x90);
        if (ok) { out.append(s, i, len); i += len; continue; }
        out.push_back(char(0xC0 | (c >> 6)));  // Latin-1 byte → U+0080..U+00FF
        out.push_back(char(0x80 | (c & 0x3F)));
        ++i;
    }
    return out;
}

namespace {
void fixStrings(json& j) {
    if (j.is_string()) { auto& s = j.get_ref<std::string&>(); s = toUtf8(s); return; }
    if (j.is_array()) { for (auto& e : j) fixStrings(e); return; }
    if (j.is_object()) {
        json fixed = json::object();
        for (auto it = j.begin(); it != j.end(); ++it) { json v = it.value(); fixStrings(v); fixed[toUtf8(it.key())] = std::move(v); }
        j = std::move(fixed);
    }
}
}  // namespace

std::string dumpJson(json j, int indent) {
    try {
        return j.dump(indent);
    } catch (const json::type_error&) {
        fixStrings(j);
        return j.dump(indent, ' ', false, json::error_handler_t::replace);
    }
}

void denullArrays(json& j) {
    if (j.is_array()) { for (auto& e : j) { if (e.is_null()) e = 0; else denullArrays(e); } return; }
    if (j.is_object()) for (auto& el : j.items()) denullArrays(el.value());
}

std::string nowIso8601() {
    const std::time_t t = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm tm{};
#if defined(_WIN32)
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buf;
}

std::string relativeTo(const std::string& path, const std::string& baseDir) {
    if (path.empty() || baseDir.empty()) return path;
    std::error_code ec;
    const fs::path rel = fs::relative(fs::u8path(path), fs::u8path(baseDir), ec);
    return (ec || rel.empty()) ? path : rel.generic_u8string();
}

std::string base64Encode(const uint8_t* d, size_t n) {
    static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((n + 2) / 3 * 4);
    for (size_t i = 0; i < n; i += 3) {
        const uint32_t v = (uint32_t(d[i]) << 16) | (i + 1 < n ? uint32_t(d[i + 1]) << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
        out.push_back(tbl[(v >> 18) & 63]);
        out.push_back(tbl[(v >> 12) & 63]);
        out.push_back(i + 1 < n ? tbl[(v >> 6) & 63] : '=');
        out.push_back(i + 2 < n ? tbl[v & 63] : '=');
    }
    return out;
}

std::vector<uint8_t> base64Decode(const std::string& s) {
    static const std::string tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::vector<uint8_t> out;
    uint32_t acc = 0;
    int bits = 0;
    for (char c : s) {
        if (c == '=') break;
        const auto p = tbl.find(c);
        if (p == std::string::npos) continue;
        acc = (acc << 6) | uint32_t(p);
        bits += 6;
        if (bits >= 8) { bits -= 8; out.push_back(uint8_t(acc >> bits)); }
    }
    return out;
}

float defaultGainOffset(float rmsDb, float peakDb, float targetRmsDb) {
    if (rmsDb < -120.f) return 0.f;
    const float g = std::min(targetRmsDb - rmsDb, -0.3f - peakDb);
    return std::round(std::clamp(g, -48.f, 24.f) * 10.f) / 10.f;
}

std::string slug(const std::string& s) {
    std::string o;
    bool dash = false;
    for (char c : s) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (std::isalnum(u)) { o.push_back(char(std::tolower(u))); dash = false; }
        else if (!o.empty() && !dash) { o.push_back('-'); dash = true; }
    }
    while (!o.empty() && o.back() == '-') o.pop_back();
    if (o.size() > 48) o.resize(48);
    return o.empty() ? "bank" : o;
}

// ---- notes ----------------------------------------------------------------------------------------------------
std::string noteName(int m) {
    m = std::clamp(m, 0, 127);
    const std::string n = kNotes[m % 12];
    const int oct = m / 12 - 1;  // 60 → 4
    return n.size() == 1 ? n + "-" + std::to_string(oct) : n + std::to_string(oct);
}

std::optional<int> parseNote(const json& v) {
    if (v.is_number_integer()) { const int n = v.get<int>(); if (n >= 0 && n <= 127) return n; return std::nullopt; }
    if (v.is_number()) { const int n = int(std::lround(v.get<double>())); if (n >= 0 && n <= 127) return n; return std::nullopt; }
    if (!v.is_string()) return std::nullopt;
    std::string s = v.get<std::string>();
    s.erase(std::remove_if(s.begin(), s.end(), [](char c) { return std::isspace(static_cast<unsigned char>(c)); }), s.end());
    if (s.empty()) return std::nullopt;
    if (std::all_of(s.begin(), s.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); })) {
        const int n = std::stoi(s);
        return (n >= 0 && n <= 127) ? std::optional<int>(n) : std::nullopt;
    }
    static const int base[7] = {9, 11, 0, 2, 4, 5, 7};  // A B C D E F G
    const char L = char(std::toupper(static_cast<unsigned char>(s[0])));
    if (L < 'A' || L > 'G') return std::nullopt;
    int pc = base[L - 'A'];
    size_t i = 1;
    if (i < s.size() && (s[i] == '#' || s[i] == 's')) { ++pc; ++i; }
    else if (i < s.size() && s[i] == 'b') { --pc; ++i; }
    if (i < s.size() && s[i] == '-' && i + 1 < s.size() && std::isdigit(static_cast<unsigned char>(s[i + 1]))) ++i;  // "C-4" separator
    if (i >= s.size()) return std::nullopt;
    bool neg = false;
    if (s[i] == '-') { neg = true; ++i; }  // "C-1" handled above as separator; "C--1" = octave -1
    if (i >= s.size() || !std::isdigit(static_cast<unsigned char>(s[i]))) return std::nullopt;
    int oct = std::stoi(s.substr(i));
    if (neg) oct = -oct;
    const int n = (oct + 1) * 12 + pc;
    return (n >= 0 && n <= 127) ? std::optional<int>(n) : std::nullopt;
}

// ---- JSON -----------------------------------------------------------------------------------------------------
json toJson(const AudioInfo& a) {
    json j = json::object();
    if (a.bitDepth) j["bitDepth"] = *a.bitDepth;
    if (a.sampleRate) j["sampleRate"] = *a.sampleRate;
    if (a.bakePasses) j["bakePasses"] = *a.bakePasses;
    if (a.gainOffsetDb) j["gainOffsetDb"] = round3(*a.gainOffsetDb);
    if (a.prerendered) j["prerendered"] = *a.prerendered;
    if (!a.emulation.empty()) j["emulation"] = a.emulation;
    return j;
}

AudioInfo audioFromJson(const json& j) {
    AudioInfo a;
    if (!j.is_object()) return a;
    opt(j, "bitDepth", a.bitDepth);
    opt(j, "sampleRate", a.sampleRate);
    opt(j, "bakePasses", a.bakePasses);
    opt(j, "gainOffsetDb", a.gainOffsetDb);
    opt(j, "prerendered", a.prerendered);
    str(j, "emulation", a.emulation);
    return a;
}

std::vector<SliceRegion> SliceMap::regions(uint64_t fileFrames) const {
    if (!slices.empty()) return slices;
    std::vector<SliceRegion> r;
    std::vector<uint64_t> on = onsets;
    std::sort(on.begin(), on.end());
    on.erase(std::unique(on.begin(), on.end()), on.end());
    const uint64_t endAll = length ? *length : fileFrames;
    for (size_t i = 0; i < on.size(); ++i) {
        SliceRegion s;
        s.start = on[i];
        s.end = i + 1 < on.size() ? on[i + 1] : endAll;
        s.name = std::to_string(i + 1);
        if (s.end > s.start) r.push_back(s);
    }
    return r;
}

json toJson(const SliceMap& s) {
    json j;
    j["format"] = "slice";
    j["version"] = kFormatVersion;
    j["source"] = s.source;
    if (s.sampleRate) j["sampleRate"] = *s.sampleRate;
    if (s.length) j["length"] = *s.length;
    if (s.bpm) j["bpm"] = round3(*s.bpm);
    if (s.beats) j["beats"] = round3(*s.beats);
    if (!s.slices.empty()) {
        json arr = json::array();
        for (const auto& r : s.slices) {
            json e{{"start", r.start}, {"end", r.end}};
            if (!r.name.empty()) e["name"] = r.name;
            arr.push_back(e);
        }
        j["slices"] = arr;
    } else {
        j["onsets"] = s.onsets;
    }
    if (s.audio && !s.audio->empty()) j["audio"] = toJson(*s.audio);
    if (!s.tags.empty()) j["tags"] = s.tags;
    return j;
}

SliceMap sliceMapFromJson(const json& j) {
    SliceMap s;
    str(j, "source", s.source);
    opt(j, "sampleRate", s.sampleRate);
    opt(j, "length", s.length);
    opt(j, "bpm", s.bpm);
    opt(j, "beats", s.beats);
    if (j.contains("slices") && j["slices"].is_array())
        for (const json& e : j["slices"]) {
            SliceRegion r;
            r.start = e.value("start", uint64_t(0));
            r.end = e.value("end", uint64_t(0));
            str(e, "name", r.name);
            s.slices.push_back(r);
        }
    const char* onsetKey = j.contains("onsets") ? "onsets" : j.contains("transients") ? "transients" : nullptr;
    if (onsetKey && j[onsetKey].is_array())
        for (const json& v : j[onsetKey]) if (v.is_number()) s.onsets.push_back(uint64_t(std::llround(v.get<double>())));
    if (j.contains("audio") && j["audio"].is_object()) s.audio = audioFromJson(j["audio"]);
    if (j.contains("tags") && j["tags"].is_array()) for (const json& t : j["tags"]) if (t.is_string()) s.tags.push_back(t);
    return s;
}

json toJson(const MaxBank& b) {
    json j;
    j["format"] = "maxbank";
    j["version"] = kFormatVersion;
    j["id"] = b.id;
    j["name"] = b.name;
    if (!b.category.empty()) j["category"] = b.category;
    if (!b.kind.empty()) j["kind"] = b.kind;
    if (!b.author.empty()) j["author"] = b.author;
    if (!b.description.empty()) j["description"] = b.description;
    j["created"] = b.created.empty() ? nowIso8601() : b.created;
    if (b.bpm) j["bpm"] = round3(*b.bpm);
    if (b.audio && !b.audio->empty()) j["audio"] = toJson(*b.audio);
    json arr = json::array();
    for (const BankSample& s : b.samples) {
        json e;
        e["id"] = s.id;
        e["name"] = s.name;
        if (!s.data.empty()) e["data"] = s.data;
        else if (!s.file.empty()) e["file"] = s.file;
        else if (!s.url.empty()) e["url"] = s.url;
        if (!s.category.empty()) e["category"] = s.category;
        if (!s.tags.empty()) e["tags"] = s.tags;
        if (s.slot) e["slot"] = *s.slot;
        if (s.rootNote) e["rootNote"] = noteName(*s.rootNote);
        if (!s.mode.empty()) e["mode"] = s.mode;
        if (!s.slicesPath.empty()) e["slices"] = s.slicesPath;
        else if (s.slicesInline) e["slices"] = toJson(*s.slicesInline);
        if (s.loop) {
            json l = json::object();
            if (s.loop->bpm) l["bpm"] = round3(*s.loop->bpm);
            if (s.loop->beats) l["beats"] = round3(*s.loop->beats);
            else if (s.loop->bars) l["bars"] = round3(*s.loop->bars);
            if (!s.loop->sync.empty()) l["sync"] = s.loop->sync;
            e["loop"] = l;
        }
        if (s.start) e["start"] = *s.start;
        if (s.end) e["end"] = *s.end;
        if (s.audio && !s.audio->empty()) e["audio"] = toJson(*s.audio);
        if (s.gainDb) e["gainDb"] = round3(*s.gainDb);
        if (s.choke) e["choke"] = *s.choke;
        arr.push_back(e);
    }
    j["samples"] = arr;
    return j;
}

MaxBank bankFromJson(const json& j) {
    if (!j.is_object() || j.value("format", "") != "maxbank") throw Error("not a .maxbank manifest (format != \"maxbank\")");
    MaxBank b;
    str(j, "id", b.id);
    str(j, "name", b.name);
    str(j, "category", b.category);
    b.kind.clear();
    str(j, "kind", b.kind);
    b.author.clear();
    str(j, "author", b.author);
    str(j, "description", b.description);
    str(j, "created", b.created);
    opt(j, "bpm", b.bpm);
    if (j.contains("audio")) b.audio = audioFromJson(j["audio"]);
    for (const json& e : j.value("samples", json::array())) {
        BankSample s;
        str(e, "id", s.id);
        str(e, "name", s.name);
        str(e, "file", s.file);
        str(e, "url", s.url);
        str(e, "data", s.data);
        str(e, "category", s.category);
        if (e.contains("tags") && e["tags"].is_array()) for (const json& t : e["tags"]) if (t.is_string()) s.tags.push_back(t);
        opt(e, "slot", s.slot);
        if (e.contains("rootNote")) s.rootNote = parseNote(e["rootNote"]);
        str(e, "mode", s.mode);
        if (e.contains("loop") && e["loop"].is_object()) {
            LoopSpec l;
            opt(e["loop"], "bpm", l.bpm);
            opt(e["loop"], "beats", l.beats);
            opt(e["loop"], "bars", l.bars);
            str(e["loop"], "sync", l.sync);
            s.loop = l;
        }
        if (e.contains("slices")) {
            if (e["slices"].is_string()) s.slicesPath = e["slices"];
            else if (e["slices"].is_object()) s.slicesInline = sliceMapFromJson(e["slices"]);
        }
        opt(e, "start", s.start);
        opt(e, "end", s.end);
        if (e.contains("audio")) s.audio = audioFromJson(e["audio"]);
        opt(e, "gainDb", s.gainDb);
        opt(e, "choke", s.choke);
        b.samples.push_back(std::move(s));
    }
    return b;
}

// ---- categories / modes ---------------------------------------------------------------------------------------
std::string trackerCategory(Category c) {
    switch (c) {
        case Category::Kick: return "Kicks";
        case Category::Snare: return "Snares";
        case Category::Clap: return "Claps";
        case Category::HiHatClosed: return "Closed Hats";
        case Category::HiHatOpen: return "Open Hats";
        case Category::Cymbal: return "Cymbals";
        case Category::Tom: return "Toms";
        case Category::Percussion: return "Percussion";
        case Category::RaveStab: return "Rave Stabs";
        case Category::PianoHit: return "Piano Hits";
        case Category::Bass: return "Bass";
        case Category::Vocal: return "Vocals";
        case Category::Loop: return "Loops";
        case Category::Break: return "Jungle Breaks";
        case Category::FX: return "FX";
        default: return "Other";
    }
}

Category categoryFromTrackerText(const std::string& t) {
    const std::string s = lower(t);
    auto has = [&](const char* k) { return s.find(k) != std::string::npos; };
    if (has("break")) return Category::Break;
    if (has("loop") || has("groove") || has("beat")) return Category::Loop;
    if (has("kick") || has("bd")) return Category::Kick;
    if (has("snare")) return Category::Snare;
    if (has("clap")) return Category::Clap;
    if (has("open")) return Category::HiHatOpen;
    if (has("hat")) return Category::HiHatClosed;
    if (has("cymbal") || has("crash") || has("ride")) return Category::Cymbal;
    if (has("tom")) return Category::Tom;
    if (has("perc")) return Category::Percussion;
    if (has("stab") || (has("hit") && !has("piano"))) return Category::RaveStab;
    if (has("piano") || has("keys")) return Category::PianoHit;
    if (has("bass")) return Category::Bass;
    if (has("vox") || has("vocal")) return Category::Vocal;
    if (has("fx")) return Category::FX;
    return Category::Other;
}

std::string inferMode(const BankSample& s, const std::string& bankCategory) {
    if (!s.mode.empty()) return s.mode;
    if (!s.slicesPath.empty() || s.slicesInline) return "slices";
    const std::string c = lower(s.category.empty() ? bankCategory : s.category);
    if (s.loop || c.find("break") != std::string::npos || c.find("loop") != std::string::npos ||
        c.find("groove") != std::string::npos || c.find("beat") != std::string::npos)
        return "loop";
    return "oneshot";
}

// ---- validation -----------------------------------------------------------------------------------------------
std::vector<Issue> validateBank(const MaxBank& b) {
    std::vector<Issue> is;
    auto warn = [&](std::string w, std::string m) { is.push_back({Issue::Level::Warning, std::move(w), std::move(m)}); };
    auto err = [&](std::string w, std::string m) { is.push_back({Issue::Level::Error, std::move(w), std::move(m)}); };
    if (b.name.empty()) warn("bank", "bank has no name");
    if (b.name.size() > kBankNameChars) warn("bank", "name longer than 40 characters; the tracker keeps the first 40");
    if (b.samples.size() > kMaxSlots)
        err("bank", "bank has " + std::to_string(b.samples.size()) + " samples; a bank holds at most 48 (split it into several banks)");
    std::set<int> slots;
    std::set<std::string> ids;
    for (size_t i = 0; i < b.samples.size(); ++i) {
        const BankSample& s = b.samples[i];
        const std::string w = issueWhere(s, i);
        if (s.id.empty()) warn(w, "no id");
        else if (!ids.insert(s.id).second) warn(w, "duplicate id '" + s.id + "'");
        if (s.name.size() > kSlotNameChars) warn(w, "name longer than 24 characters; the tracker keeps the first 24 (upper case)");
        if (s.slot) {
            if (*s.slot < 1 || *s.slot > int(kMaxSlots)) err(w, "slot " + std::to_string(*s.slot) + " outside 1-48");
            else if (!slots.insert(*s.slot).second) err(w, "slot " + std::to_string(*s.slot) + " used twice");
        }
        const bool hasPayload = s.buffer || !s.sourcePath.empty();
        if (!hasPayload && s.data.empty() && s.url.empty()) {
            if (s.file.empty()) err(w, "no audio (file/url/data)");
            else {
                std::error_code ec;
                if (!fs::exists(fs::u8path(s.file), ec)) err(w, "audio file missing: " + s.file);
            }
        }
        if (!s.sourcePath.empty()) {
            std::error_code ec;
            if (!fs::exists(fs::u8path(s.sourcePath), ec)) err(w, "audio file missing: " + s.sourcePath);
        }
        if (s.buffer && s.buffer->empty()) err(w, "audio is empty");
        if (s.gainDb && (*s.gainDb < -48 || *s.gainDb > 24)) warn(w, "gainDb outside -48..+24");
        if (!s.mode.empty() && s.mode != "oneshot" && s.mode != "loop" && s.mode != "slices") err(w, "unknown mode '" + s.mode + "'");
        if (s.loop && !s.loop->sync.empty() && s.loop->sync != "stretch" && s.loop->sync != "repitch" && s.loop->sync != "off")
            err(w, "loop.sync must be stretch, repitch or off");
        const SliceMap* sm = s.sliceMap ? &*s.sliceMap : s.slicesInline ? &*s.slicesInline : nullptr;
        if (s.mode == "slices" && !sm && s.slicesPath.empty()) err(w, "mode \"slices\" without a slice map");
        if (sm) {
            const uint64_t frames = s.buffer ? s.buffer->frames() : 0;
            const auto regs = sm->regions(frames);
            if (regs.empty()) err(w, ".slice has no slices");
            const uint64_t limit = sm->length ? *sm->length : frames;
            if (frames && sm->length && *sm->length > frames) err(w, ".slice length " + std::to_string(*sm->length) + " beyond file length " + std::to_string(frames));
            for (const auto& r : regs) {
                if (limit && (r.start >= limit || r.end > limit)) {
                    err(w, "slice '" + r.name + "' frame offset beyond file length (" + std::to_string(r.end) + " > " + std::to_string(limit) + ")");
                    break;
                }
                if (r.end <= r.start) { err(w, "slice '" + r.name + "' has end <= start"); break; }
            }
            if (s.buffer && sm->sampleRate && std::fabs(*sm->sampleRate - s.buffer->sampleRate) > 0.5)
                err(w, ".slice sampleRate does not match the audio as written");
        }
    }
    return is;
}

// ---- package writer -------------------------------------------------------------------------------------------
PackageReport writePackage(const MaxBank& bankIn, const std::string& zipPathIn, const PackageOptions& opt) {
    PackageReport rep;
    MaxBank bank = bankIn;
    if (bank.id.empty()) bank.id = slug(bank.name);
    if (bank.created.empty()) bank.created = nowIso8601();
    rep.issues = validateBank(bank);
    const bool hasErr = std::any_of(rep.issues.begin(), rep.issues.end(), [](const Issue& i) { return i.level == Issue::Level::Error; });
    if (hasErr && opt.failOnErrors) {
        std::string msg = "bank '" + bank.name + "' failed validation:";
        for (const auto& i : rep.issues) if (i.level == Issue::Level::Error) msg += "\n  " + i.where + ": " + i.message;
        throw Error(msg);
    }
    fs::path zipPath = fs::u8path(zipPathIn);
    if (zipPath.extension() != ".zip") zipPath /= slug(bank.name) + ".zip";
    rep.path = zipPath.u8string();
    rep.manifestName = slug(bank.name) + ".maxbank";

    ZipWriter zip;
    std::vector<std::pair<std::string, std::vector<uint8_t>>> audioEntries, sliceEntries;
    std::map<const AudioBuffer*, std::string> written;      // shared buffers → one file
    std::map<std::string, std::string> writtenSources;
    std::map<std::string, std::string> writtenSlices;
    int n = 0;
    for (BankSample& s : bank.samples) {
        ++n;
        char prefix[8];
        std::snprintf(prefix, sizeof prefix, "%02d-", s.slot ? *s.slot : n);
        const std::string base = std::string(prefix) + slug(s.name.empty() ? s.id : s.name);
        if (s.buffer || !s.sourcePath.empty()) {
            std::string* existing = nullptr;
            if (s.buffer && written.count(s.buffer.get())) existing = &written[s.buffer.get()];
            if (!s.buffer && writtenSources.count(s.sourcePath)) existing = &writtenSources[s.sourcePath];
            if (existing) {
                s.file = *existing;
            } else {
                std::shared_ptr<const AudioBuffer> buf = s.buffer;
                if (!buf) buf = std::make_shared<AudioBuffer>(readAudioFile(s.sourcePath));
                WavEncodeOptions wo;
                wo.bitDepth = opt.bitDepth == 24 ? 24 : 16;
                wo.dither = opt.dither && !s.requantized && wo.bitDepth == 16;
                wo.ditherSeed = 0x9e3779b9u ^ uint32_t(n);
                s.file = "audio/" + base + ".wav";
                audioEntries.push_back({s.file, encodeWav(*buf, wo)});
                if (s.buffer) written[s.buffer.get()] = s.file; else writtenSources[s.sourcePath] = s.file;
                if (!s.buffer) s.buffer = buf;  // for slice checks below
            }
            s.data.clear();
        }
        if (s.sliceMap) {
            SliceMap m = *s.sliceMap;
            m.source = s.file;  // relative to the manifest (root), as in the reference package
            if (!m.sampleRate && s.buffer) m.sampleRate = s.buffer->sampleRate;
            if (!m.length && s.buffer) m.length = s.buffer->frames();
            // Processing log + tags travel with the slice map (the slot's own audio block, else the bank's).
            if (!m.audio) { if (s.audio && s.audio->bitDepth) m.audio = s.audio; else if (bank.audio && bank.audio->bitDepth) m.audio = bank.audio; }
            if (m.tags.empty()) m.tags = s.tags;
            const std::string key = s.file + "|" + toJson(m).dump();
            if (writtenSlices.count(key)) {
                s.slicesPath = writtenSlices[key];
            } else {
                s.slicesPath = "slices/" + base + ".slice";
                const std::string text = toJson(m).dump(1) + "\n";
                sliceEntries.push_back({s.slicesPath, std::vector<uint8_t>(text.begin(), text.end())});
                writtenSlices[key] = s.slicesPath;
            }
            s.slicesInline.reset();
        }
    }
    // Same entry order as the reference package: slices/, audio/, then the manifest.
    if (opt.directoryEntries && !sliceEntries.empty()) zip.addDirectory("slices/");
    for (auto& [name, bytes] : sliceEntries) { zip.add(name, bytes); rep.entries.push_back(name); }
    if (opt.directoryEntries && !audioEntries.empty()) zip.addDirectory("audio/");
    for (auto& [name, bytes] : audioEntries) { zip.add(name, bytes); rep.entries.push_back(name); }
    zip.add(rep.manifestName, toJson(bank).dump(1) + "\n");
    rep.entries.push_back(rep.manifestName);
    writeFileAtomic(rep.path, zip.finish());
    return rep;
}

// ---- import ---------------------------------------------------------------------------------------------------
namespace {

struct FileSource {
    // Package (zip) or folder on disk; resolves manifest-relative paths, then bare file names.
    std::unique_ptr<ZipReader> zip;
    std::string baseInZip;   // folder of the manifest inside the zip
    fs::path dir;            // loose files
    std::vector<uint8_t> read(const std::string& rel) const {
        if (zip) {
            const std::string p = baseInZip.empty() ? rel : baseInZip + "/" + rel;
            if (zip->has(p)) return zip->read(p);
            const std::string leaf = fs::u8path(rel).filename().u8string();
            for (const std::string& n : zip->names())
                if (fs::u8path(n).filename().u8string() == leaf) return zip->read(n);
            throw Error("file not in package: " + rel);
        }
        fs::path p = fs::u8path(rel);
        if (p.is_relative()) p = dir / p;
        std::error_code ec;
        if (!fs::exists(p, ec)) {
            const fs::path alt = dir / fs::u8path(rel).filename();
            if (fs::exists(alt, ec)) p = alt;
        }
        return readFileBytes(p.u8string());
    }
};

AudioBuffer decodeAny(const std::vector<uint8_t>& b, const std::string& what) {
    if (b.size() >= 12 && std::equal(b.begin(), b.begin() + 4, "RIFF")) return decodeWav(b.data(), b.size());
    if (b.size() >= 12 && std::equal(b.begin(), b.begin() + 4, "FORM")) return decodeAiff(b.data(), b.size());
    throw Error(what + ": only WAV/AIFF audio can be decoded by the core (use the app layer for other formats)");
}

}  // namespace

ImportedBank importBank(const std::string& path) {
    ImportedBank ib;
    FileSource src;
    json manifest;
    const fs::path p = fs::u8path(path);
    const std::string ext = lower(p.extension().u8string());
    std::string loneSlice;
    if (ext == ".zip") {
        src.zip = std::make_unique<ZipReader>(readFileBytes(path));
        std::string mname;
        for (const std::string& n : src.zip->names())
            if (lower(fs::u8path(n).extension().u8string()) == ".maxbank" && (mname.empty() || n.size() < mname.size())) mname = n;
        if (mname.empty()) {
            for (const std::string& n : src.zip->names())
                if (lower(fs::u8path(n).extension().u8string()) == ".slice") { loneSlice = n; break; }
            if (loneSlice.empty()) throw Error("package has no .maxbank manifest");
        } else {
            const auto mb = src.zip->read(mname);
            manifest = json::parse(mb.begin(), mb.end());
            src.baseInZip = fs::u8path(mname).parent_path().generic_u8string();
        }
    } else if (ext == ".maxbank") {
        src.dir = p.parent_path();
        const auto mb = readFileBytes(path);
        manifest = json::parse(mb.begin(), mb.end());
    } else if (ext == ".slice") {
        src.dir = p.parent_path();
        loneSlice = p.filename().u8string();
    } else {
        throw Error("open a .zip package, a .maxbank or a .slice");
    }

    if (!loneSlice.empty()) {
        // A .slice with its audio and no manifest: one slot, slice grid.
        const auto sb = src.read(loneSlice);
        const SliceMap sm = sliceMapFromJson(json::parse(sb.begin(), sb.end()));
        ib.bank.name = fs::u8path(loneSlice).stem().u8string();
        ib.bank.id = slug(ib.bank.name);
        BankSample s;
        s.id = ib.bank.id;
        s.name = ib.bank.name;
        s.file = sm.source;
        s.slot = 1;
        s.mode = "slices";
        s.slicesPath = loneSlice;
        if (sm.bpm || sm.beats) s.loop = LoopSpec{sm.bpm, sm.beats, std::nullopt, ""};
        ib.bank.samples.push_back(s);
    } else {
        ib.bank = bankFromJson(manifest);
        if (manifest.value("version", 1) > kFormatVersion)
            ib.issues.push_back({Issue::Level::Warning, "bank", "manifest version is newer than 1; unknown fields ignored"});
    }

    for (size_t i = 0; i < ib.bank.samples.size(); ++i) {
        ImportedSample is;
        is.meta = ib.bank.samples[i];
        BankSample& m = is.meta;
        const std::string w = issueWhere(m, i);
        if (m.category.empty()) m.category = ib.bank.category;          // inherit bank category
        if (!m.audio && ib.bank.audio) m.audio = ib.bank.audio;         // inherit bank audio block
        if (m.loop && !m.loop->bpm && ib.bank.bpm) m.loop->bpm = ib.bank.bpm;
        is.resolvedMode = inferMode(m, ib.bank.category);
        try {
            std::vector<uint8_t> bytes;
            if (!m.data.empty()) {
                const auto comma = m.data.find(',');
                if (m.data.rfind("data:", 0) != 0 || comma == std::string::npos) throw Error("malformed data: URI");
                bytes = base64Decode(m.data.substr(comma + 1));
            } else if (!m.file.empty()) {
                bytes = src.read(m.file);
            } else if (!m.url.empty()) {
                throw Error("url sources need the network; fetch them in the app layer");
            } else {
                throw Error("no audio (file/url/data)");
            }
            is.audio = decodeAny(bytes, m.file.empty() ? "data" : m.file);
            is.fileSampleRate = is.audio.sampleRate;
        } catch (const std::exception& e) {
            ib.issues.push_back({Issue::Level::Error, w, e.what()});
        }
        try {
            if (!m.slicesPath.empty()) {
                const auto sb = src.read(m.slicesPath);
                is.slices = sliceMapFromJson(json::parse(sb.begin(), sb.end()));
            } else if (m.slicesInline) {
                is.slices = *m.slicesInline;
            }
        } catch (const std::exception& e) {
            ib.issues.push_back({Issue::Level::Error, w, std::string("slice map: ") + e.what()});
        }
        if (is.slices) {
            const uint64_t frames = is.audio.frames();
            const auto regs = is.slices->regions(frames);
            if (regs.empty()) ib.issues.push_back({Issue::Level::Error, w, ".slice has no slices"});
            for (const auto& r : regs)
                if (frames && r.end > frames) {
                    ib.issues.push_back({Issue::Level::Error, w, "slice frame offset beyond file length (" + std::to_string(r.end) + " > " + std::to_string(frames) + ")"});
                    break;
                }
            if (is.slices->sampleRate && is.fileSampleRate > 0 && std::fabs(*is.slices->sampleRate - is.fileSampleRate) > 0.5)
                ib.issues.push_back({Issue::Level::Warning, w, ".slice sampleRate differs from the WAV header rate"});
        }
        ib.samples.push_back(std::move(is));
    }
    if (ib.bank.samples.size() > kMaxSlots)
        ib.issues.push_back({Issue::Level::Warning, "bank", "more than 48 samples; the tracker fills 48 slots"});
    return ib;
}

std::vector<Issue> validatePackage(const std::string& zipPath) {
    std::vector<Issue> is;
    try {
        const ZipReader z(readFileBytes(zipPath));
        int manifests = 0;
        for (const std::string& n : z.names()) {
            const std::string e = lower(fs::u8path(n).extension().u8string());
            if (e == ".maxbank") {
                ++manifests;
                if (n.find('/') != std::string::npos) is.push_back({Issue::Level::Warning, n, "manifest is not at the package root"});
            }
            if (e == ".wav" && n.rfind("audio/", 0) != 0) is.push_back({Issue::Level::Warning, n, "audio outside audio/"});
            if (e == ".slice" && n.rfind("slices/", 0) != 0) is.push_back({Issue::Level::Warning, n, "slice map outside slices/"});
        }
        if (manifests != 1) is.push_back({Issue::Level::Error, "package", "expected exactly one .maxbank, found " + std::to_string(manifests)});
        const ImportedBank ib = importBank(zipPath);
        is.insert(is.end(), ib.issues.begin(), ib.issues.end());
        for (const ImportedSample& s : ib.samples)
            if (s.slices && s.slices->source != s.meta.file && !s.slices->source.empty())
                is.push_back({Issue::Level::Warning, s.meta.name, ".slice source '" + s.slices->source + "' differs from sample file '" + s.meta.file + "'"});
    } catch (const std::exception& e) {
        is.push_back({Issue::Level::Error, "package", e.what()});
    }
    return is;
}

}  // namespace maxdesk::bridge
