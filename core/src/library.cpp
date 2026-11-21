#include "maxdesk/library.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <set>
#include <sstream>
#ifndef MAXDESK_NO_THREADS
#include <thread>
#endif

#include "maxdesk/dsp.hpp"

namespace fs = std::filesystem;
using json = nlohmann::ordered_json;

namespace maxdesk {

// =============================================================================================================
// CUE sheets
// =============================================================================================================
namespace {

// Reads a quoted or bare token starting at `pos`.
std::string cueToken(const std::string& line, size_t& pos) {
    while (pos < line.size() && std::isspace(static_cast<unsigned char>(line[pos]))) ++pos;
    std::string out;
    if (pos < line.size() && line[pos] == '"') {
        ++pos;
        while (pos < line.size() && line[pos] != '"') out.push_back(line[pos++]);
        ++pos;
    } else {
        while (pos < line.size() && !std::isspace(static_cast<unsigned char>(line[pos]))) out.push_back(line[pos++]);
    }
    return out;
}

std::string upper(std::string s) {
    for (char& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

}  // namespace

std::vector<CueTrack> parseCueSheet(const std::string& cuePath) {
    std::ifstream f(fs::u8path(cuePath));
    if (!f) throw Error("cannot open cue sheet " + cuePath);
    const fs::path base = fs::u8path(cuePath).parent_path();
    std::vector<CueTrack> tracks;
    std::string currentFile, line, discPerformer;
    bool currentRaw = false, inTrack = false;
    while (std::getline(f, line)) {
        size_t pos = 0;
        const std::string cmd = upper(cueToken(line, pos));
        if (cmd == "FILE") {
            const std::string name = cueToken(line, pos);
            const std::string type = upper(cueToken(line, pos));
            fs::path p = fs::u8path(name);
            if (p.is_relative()) p = base / p;
            // Many rips rename "Disc.bin" → "Disc.wav" without fixing the sheet: fall back to same-stem siblings.
            std::error_code ec;
            if (!fs::exists(p, ec))
                for (const char* ext : {".wav", ".bin", ".aif", ".aiff"}) {
                    fs::path alt = p;
                    alt.replace_extension(ext);
                    if (fs::exists(alt, ec)) { p = alt; break; }
                }
            currentFile = p.u8string();
            const std::string ext = upper(p.extension().u8string());
            currentRaw = type == "BINARY" || type == "MOTOROLA" || ext == ".BIN" || ext == ".RAW";
        } else if (cmd == "PERFORMER" && !inTrack) {
            discPerformer = cueToken(line, pos);
        } else if (cmd == "TRACK") {
            CueTrack t;
            t.number = std::atoi(cueToken(line, pos).c_str());
            const std::string type = upper(cueToken(line, pos));
            if (type != "AUDIO") { inTrack = false; continue; }  // skip data tracks on mixed-mode CD-ROMs
            t.file = currentFile;
            t.rawCdda = currentRaw;
            t.performer = discPerformer;
            tracks.push_back(t);
            inTrack = true;
        } else if (inTrack && cmd == "TITLE") {
            tracks.back().title = cueToken(line, pos);
        } else if (inTrack && cmd == "PERFORMER") {
            tracks.back().performer = cueToken(line, pos);
        } else if (inTrack && cmd == "INDEX") {
            const int idx = std::atoi(cueToken(line, pos).c_str());
            const std::string msf = cueToken(line, pos);
            int m = 0, s = 0, fr = 0;
            if (idx == 1 && std::sscanf(msf.c_str(), "%d:%d:%d", &m, &s, &fr) == 3)
                tracks.back().startFrame = uint64_t((m * 60 + s) * 75 + fr) * 588;  // 75 CD frames/s, 588 samples each
        }
    }
    for (size_t i = 0; i + 1 < tracks.size(); ++i)
        if (tracks[i + 1].file == tracks[i].file) tracks[i].endFrame = tracks[i + 1].startFrame;
    // CUE sheets from the CD era are usually Latin-1 (or Windows-1252): names become valid UTF-8.
    for (auto& t : tracks) {
        t.title = bridge::toUtf8(t.title);
        t.performer = bridge::toUtf8(t.performer);
        std::error_code ec;
        if (!fs::exists(fs::u8path(t.file), ec)) {
            const std::string fixed = bridge::toUtf8(t.file);
            if (fs::exists(fs::u8path(fixed), ec)) t.file = fixed;
        }
    }
    return tracks;
}

// =============================================================================================================
// JSON persistence helpers
// =============================================================================================================
namespace {

json featuresToJson(const Features& f) {
    return json{{"durationSec", f.durationSec}, {"activeSec", f.activeSec}, {"peakDb", f.peakDb}, {"rmsDb", f.rmsDb},
                {"crestDb", f.crestDb}, {"zcr", f.zcr}, {"attackMs", f.attackMs}, {"transientSharpness", f.transientSharpness},
                {"decayMs", f.decayMs}, {"sustainRatio", f.sustainRatio}, {"reversedEnvelope", f.reversedEnvelope},
                {"attackBursts", f.attackBursts}, {"centroidHz", f.centroidHz}, {"attackCentroidHz", f.attackCentroidHz},
                {"bodyCentroidHz", f.bodyCentroidHz}, {"rolloffHz", f.rolloffHz}, {"flatness", f.flatness},
                {"bands", {f.bandLow, f.bandLowMid, f.bandMid, f.bandHigh}}, {"spectralEnvelope", f.spectralEnvelope},
                {"pitchHz", f.pitchHz}, {"pitchConfidence", f.pitchConfidence}, {"midiNote", f.midiNote},
                {"centsOffset", f.centsOffset}, {"chroma", f.chroma}, {"key", f.key}, {"keyConfidence", f.keyConfidence},
                {"chordness", f.chordness}, {"onsetCount", f.onsetCount}, {"onsetRate", f.onsetRate}, {"bpm", f.bpm},
                {"bpmConfidence", f.bpmConfidence}, {"beats", f.beats}};
}

template <class T>
void get(const json& j, const char* k, T& out) { if (j.contains(k) && !j[k].is_null()) out = j[k].get<T>(); }

Features featuresFromJson(const json& j) {
    Features f;
    get(j, "durationSec", f.durationSec); get(j, "activeSec", f.activeSec); get(j, "peakDb", f.peakDb);
    get(j, "rmsDb", f.rmsDb); get(j, "crestDb", f.crestDb); get(j, "zcr", f.zcr); get(j, "attackMs", f.attackMs);
    get(j, "transientSharpness", f.transientSharpness); get(j, "decayMs", f.decayMs); get(j, "sustainRatio", f.sustainRatio);
    get(j, "reversedEnvelope", f.reversedEnvelope); get(j, "attackBursts", f.attackBursts); get(j, "centroidHz", f.centroidHz);
    get(j, "attackCentroidHz", f.attackCentroidHz); get(j, "bodyCentroidHz", f.bodyCentroidHz); get(j, "rolloffHz", f.rolloffHz);
    get(j, "flatness", f.flatness);
    if (j.contains("bands")) { f.bandLow = j["bands"][0]; f.bandLowMid = j["bands"][1]; f.bandMid = j["bands"][2]; f.bandHigh = j["bands"][3]; }
    get(j, "spectralEnvelope", f.spectralEnvelope); get(j, "pitchHz", f.pitchHz); get(j, "pitchConfidence", f.pitchConfidence);
    get(j, "midiNote", f.midiNote); get(j, "centsOffset", f.centsOffset); get(j, "chroma", f.chroma); get(j, "key", f.key);
    get(j, "keyConfidence", f.keyConfidence); get(j, "chordness", f.chordness); get(j, "onsetCount", f.onsetCount);
    get(j, "onsetRate", f.onsetRate); get(j, "bpm", f.bpm); get(j, "bpmConfidence", f.bpmConfidence); get(j, "beats", f.beats);
    return f;
}

std::string fpToBase64(const Fingerprint& fp) {
    std::vector<uint8_t> b;
    for (uint32_t v : fp.bits) putU32(b, v);
    return bridge::base64Encode(b.data(), b.size());
}

Fingerprint fpFromBase64(const std::string& s, double dur) {
    static const std::string tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::vector<uint8_t> b;
    uint32_t acc = 0;
    int bits = 0;
    for (char c : s) {
        if (c == '=') break;
        const auto p = tbl.find(c);
        if (p == std::string::npos) continue;
        acc = (acc << 6) | uint32_t(p);
        bits += 6;
        if (bits >= 8) { bits -= 8; b.push_back(uint8_t(acc >> bits)); }
    }
    Fingerprint fp;
    fp.durationSec = dur;
    for (size_t i = 0; i + 4 <= b.size(); i += 4) fp.bits.push_back(getU32(&b[i]));
    return fp;
}

json recordToJson(const SampleRecord& r) {
    json j{{"id", r.id}, {"path", r.path}, {"root", r.root}, {"relPath", r.relPath}, {"ext", r.ext}, {"size", r.size},
           {"mtime", r.mtimeToken}, {"analysed", r.analysed}};
    j["info"] = {{"container", r.info.container}, {"channels", r.info.channels}, {"sampleRate", r.info.sampleRate},
                 {"bitDepth", r.info.bitDepth}, {"frames", r.info.frames}};
    if (!r.error.empty()) j["error"] = r.error;
    if (r.analysed) {
        j["features"] = featuresToJson(r.features);
        json ranked = json::array();
        for (size_t i = 0; i < std::min<size_t>(3, r.cls.ranked.size()); ++i)
            ranked.push_back({categoryId(r.cls.ranked[i].category), r.cls.ranked[i].score});
        j["class"] = {{"best", categoryId(r.cls.best)}, {"confidence", r.cls.confidence}, {"ranked", ranked},
                      {"reasons", r.cls.reasons}, {"nameHint", r.cls.nameHintUsed}};
        j["pcmHash"] = r.pcmHash;
        j["fingerprint"] = fpToBase64(r.fingerprint);
    }
    if (r.userCategory) j["userCategory"] = categoryId(*r.userCategory);
    if (!r.duplicateOf.empty()) { j["duplicateOf"] = r.duplicateOf; j["exactDuplicate"] = r.exactDuplicate; }
    if (r.sliceable) j["sliceable"] = true;
    if (r.isContainer) j["container"] = true;
    if (r.hidden) j["hidden"] = true;
    if (!r.parentId.empty()) j["parent"] = {{"id", r.parentId}, {"start", r.parentStart}, {"end", r.parentEnd}};
    if (r.cueTrack) j["cueTrack"] = r.cueTrack;
    if (!r.tags.empty()) j["tags"] = r.tags;
    if (r.manual) j["manual"] = true;
    if (r.lastUsed) j["lastUsed"] = r.lastUsed;
    if (!r.colour.empty()) j["colour"] = r.colour;
    if (r.userRootNote) j["userRootNote"] = *r.userRootNote;
    if (r.userKey) j["userKey"] = *r.userKey;
    if (r.userBpm) j["userBpm"] = *r.userBpm;
    if (!r.audio.empty()) j["audio"] = bridge::toJson(r.audio);
    if (!r.sliceManifests.empty()) j["sliceManifests"] = r.sliceManifests;
    if (r.missing) { j["missing"] = true; j["missingSince"] = r.missingSince; }
    return j;
}

SampleRecord recordFromJson(const json& j) {
    SampleRecord r;
    get(j, "id", r.id); get(j, "path", r.path); get(j, "root", r.root); get(j, "relPath", r.relPath); get(j, "ext", r.ext);
    get(j, "size", r.size); get(j, "mtime", r.mtimeToken); get(j, "analysed", r.analysed); get(j, "error", r.error);
    get(j, "missing", r.missing); get(j, "missingSince", r.missingSince);
    if (j.contains("info")) {
        const json& i = j["info"];
        get(i, "container", r.info.container); get(i, "channels", r.info.channels); get(i, "sampleRate", r.info.sampleRate);
        get(i, "bitDepth", r.info.bitDepth); get(i, "frames", r.info.frames);
    }
    if (r.analysed && j.contains("features")) {
        r.features = featuresFromJson(j["features"]);
        const json& c = j["class"];
        Category cat = Category::Other;
        categoryFromId(c.value("best", "other"), cat);
        r.cls.best = cat;
        get(c, "confidence", r.cls.confidence);
        get(c, "reasons", r.cls.reasons);
        get(c, "nameHint", r.cls.nameHintUsed);
        for (const json& rk : c.value("ranked", json::array())) {
            Category rc;
            if (categoryFromId(rk[0].get<std::string>(), rc)) r.cls.ranked.push_back({rc, rk[1].get<float>()});
        }
        get(j, "pcmHash", r.pcmHash);
        r.fingerprint = fpFromBase64(j.value("fingerprint", ""), r.features.durationSec);
    }
    if (j.contains("userCategory")) { Category c; if (categoryFromId(j["userCategory"], c)) r.userCategory = c; }
    get(j, "duplicateOf", r.duplicateOf); get(j, "exactDuplicate", r.exactDuplicate); get(j, "sliceable", r.sliceable);
    get(j, "container", r.isContainer); get(j, "hidden", r.hidden); get(j, "cueTrack", r.cueTrack); get(j, "sliceManifests", r.sliceManifests);
    get(j, "tags", r.tags);
    get(j, "manual", r.manual);
    get(j, "lastUsed", r.lastUsed);
    get(j, "colour", r.colour);
    if (j.contains("userRootNote")) r.userRootNote = j["userRootNote"].get<int>();
    if (j.contains("userKey")) r.userKey = j["userKey"].get<int>();
    if (j.contains("userBpm")) r.userBpm = j["userBpm"].get<double>();
    if (j.contains("audio") && j["audio"].is_object()) r.audio = bridge::audioFromJson(j["audio"]);
    if (j.contains("parent")) { get(j["parent"], "id", r.parentId); get(j["parent"], "start", r.parentStart); get(j["parent"], "end", r.parentEnd); }
    return r;
}

std::string safeStem(const std::string& s) {
    std::string o;
    for (char c : s) o.push_back(std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' ? c : '_');
    while (o.find("__") != std::string::npos) o.replace(o.find("__"), 2, "_");
    if (o.size() > 48) o.resize(48);
    return o.empty() ? "track" : o;
}

uint64_t parseHex64(const std::string& s) { return s.empty() ? 0 : std::stoull(s, nullptr, 16); }

}  // namespace

// =============================================================================================================
// Library
// =============================================================================================================
struct Library::SourceUnit {
    std::string id, key, audioPath, displayStem, title, hintPath;
    FileRecord file;
    bool rawCdda = false;
    uint64_t start = 0, end = 0;  // end 0 = EOF
    int cueTrack = 0;
    uint64_t size = 0;
    int64_t token = 0;
};

Library::Library(std::string ws) : workspace_(std::move(ws)) { fs::create_directories(fs::u8path(workspace_)); }

std::string Library::indexPath() const { return (fs::u8path(workspace_) / "library.json").u8string(); }

void Library::load() {
    std::error_code ec;
    records_.clear();
    // The index, or (if it's missing or unreadable) the copy kept by the previous save.
    for (const std::string& path : {indexPath(), indexPath() + ".bak"}) {
        if (!fs::exists(fs::u8path(path), ec)) continue;
        json j;
        try {
            const auto bytes = readFileBytes(path);
            j = json::parse(bytes.begin(), bytes.end());
        } catch (...) {
            // Unreadable: kept aside for inspection (never overwritten by the next save), then try the backup.
            fs::copy_file(fs::u8path(path), fs::u8path(path + ".broken"), fs::copy_options::overwrite_existing, ec);
            continue;
        }
        bridge::denullArrays(j);
        for (const json& r : j.value("records", json::array())) {
            try {
                SampleRecord rec = recordFromJson(r);
                if (!rec.id.empty()) records_[rec.id] = std::move(rec);
            } catch (...) {
                ++loadSkipped_;  // one odd record doesn't cost the whole library
            }
        }
        return;
    }
}

void Library::save() const {
    json j{{"format", "maxdesk-library"}, {"version", 1}, {"savedAt", bridge::nowIso8601()}};
    json arr = json::array();
    for (const auto& [id, r] : records_) arr.push_back(recordToJson(r));
    j["records"] = arr;
    const std::string text = bridge::dumpJson(std::move(j)) + "\n";
    // The previous good index stays as library.json.bak: a crash mid-write or a bad save never costs the analysis.
    std::error_code ec;
    if (fs::exists(fs::u8path(indexPath()), ec))
        fs::copy_file(fs::u8path(indexPath()), fs::u8path(indexPath() + ".bak"), fs::copy_options::overwrite_existing, ec);
    writeFileAtomic(indexPath(), text);
}

const SampleRecord* Library::find(const std::string& idOrPath) const {
    auto it = records_.find(idOrPath);
    if (it != records_.end()) return &it->second;
    for (const auto& [id, r] : records_) if (r.path == idOrPath) return &r;
    return nullptr;
}

std::vector<const SampleRecord*> Library::byCategory(Category c, bool includeDuplicates) const {
    std::vector<const SampleRecord*> out;
    for (const auto& [id, r] : records_)
        if (r.analysed && !r.isContainer && !r.hidden && r.category() == c && (includeDuplicates || r.duplicateOf.empty())) out.push_back(&r);
    std::sort(out.begin(), out.end(), [](const SampleRecord* a, const SampleRecord* b) {
        if (std::fabs(a->cls.confidence - b->cls.confidence) > 1e-6f) return a->cls.confidence > b->cls.confidence;
        return a->path < b->path;
    });
    return out;
}

void Library::setUserCategory(const std::string& id, Category c) {
    auto it = records_.find(id);
    if (it == records_.end()) throw Error("unknown sample id " + id);
    const Category from = it->second.category();
    it->second.userCategory = c;
    json line{{"at", bridge::nowIso8601()}, {"id", id}, {"path", it->second.path}, {"from", categoryId(from)}, {"to", categoryId(c)},
              {"features", featuresToJson(it->second.features)}};
    std::ofstream f(fs::u8path(workspace_) / "corrections.jsonl", std::ios::app);
    f << bridge::dumpJson(line, -1) << "\n";
}

void Library::restoreUserCategory(const std::string& id, std::optional<Category> c) {
    auto it = records_.find(id);
    if (it == records_.end()) throw Error("unknown sample id " + id);
    it->second.userCategory = c;
}

void Library::setTags(const std::string& id, std::vector<std::string> tags) {
    auto it = records_.find(id);
    if (it == records_.end()) throw Error("unknown sample id " + id);
    it->second.tags = std::move(tags);
}

void Library::setAudioInfo(const std::string& id, const bridge::AudioInfo& a) {
    auto it = records_.find(id);
    if (it == records_.end()) throw Error("unknown sample id " + id);
    it->second.audio = a;
}

void Library::setTempo(const std::string& id, double bpm) {
    auto it = records_.find(id);
    if (it == records_.end()) throw Error("unknown sample id " + id);
    it->second.features.bpm = bpm;
    it->second.features.bpmConfidence = 1.f;
    it->second.userBpm = bpm;
}

void Library::touch(const std::string& id) {
    auto it = records_.find(id);
    if (it != records_.end())
        it->second.lastUsed = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

void Library::setColour(const std::string& id, const std::string& colour) {
    auto it = records_.find(id);
    if (it == records_.end()) throw Error("unknown sample id " + id);
    it->second.colour = colour;
}

void Library::setRootNote(const std::string& id, std::optional<int> n) {
    auto it = records_.find(id);
    if (it == records_.end()) throw Error("unknown sample id " + id);
    it->second.userRootNote = n ? std::optional<int>(std::clamp(*n, 0, 127)) : std::nullopt;
}

void Library::setKey(const std::string& id, std::optional<int> k) {
    auto it = records_.find(id);
    if (it == records_.end()) throw Error("unknown sample id " + id);
    it->second.userKey = k ? std::optional<int>(std::clamp(*k, 0, 23)) : std::nullopt;
}

void Library::setBpm(const std::string& id, std::optional<double> bpm) {
    auto it = records_.find(id);
    if (it == records_.end()) throw Error("unknown sample id " + id);
    it->second.userBpm = bpm;
}

namespace {
// Re-keys a record after its file moved: the id is the hash of the path.
void rekey(std::map<std::string, SampleRecord>& records, const std::string& oldId, const fs::path& np) {
    auto node = records.extract(oldId);
    SampleRecord& r = node.mapped();
    r.path = np.u8string();
    r.id = hex64(fnv1a64(r.path.data(), r.path.size()));
    const std::string rootDir = r.root;
    std::error_code ec;
    const auto rel = fs::relative(np, fs::u8path(rootDir), ec);
    if (ec || rel.empty() || rel.u8string().rfind("..", 0) == 0) {
        r.root = np.parent_path().u8string();
        r.relPath = np.filename().u8string();
        r.manual = true;
    } else {
        r.relPath = rel.generic_u8string();
    }
    node.key() = r.id;
    for (auto& [id, other] : records) if (other.parentId == oldId) other.parentId = r.id;
    records.insert(std::move(node));
}
}  // namespace

std::string Library::renameFile(const std::string& id, const std::string& newStem) {
    auto it = records_.find(id);
    if (it == records_.end()) throw Error("unknown sample id " + id);
    if (!it->second.parentId.empty()) throw Error("slices cut from a sample-CD track can't be renamed");
    std::string stem = newStem;
    for (char& c : stem) if (c == '/' || c == '\\' || c == ':') c = '-';
    if (stem.empty()) throw Error("empty name");
    const fs::path op = fs::u8path(it->second.path);
    const fs::path np = op.parent_path() / fs::u8path(stem + op.extension().u8string());
    if (np == op) return op.u8string();
    std::error_code ec;
    if (fs::exists(np, ec)) throw Error("a file called " + np.filename().u8string() + " already exists");
    fs::rename(op, np, ec);
    if (ec) throw Error("couldn't rename " + op.filename().u8string() + ": " + ec.message());
    rekey(records_, id, np);
    return np.u8string();
}

std::string Library::moveFile(const std::string& id, const std::string& destDir) {
    auto it = records_.find(id);
    if (it == records_.end()) throw Error("unknown sample id " + id);
    if (!it->second.parentId.empty()) throw Error("slices cut from a sample-CD track can't be moved");
    const fs::path op = fs::u8path(it->second.path);
    std::error_code ec;
    fs::create_directories(fs::u8path(destDir), ec);
    fs::path np = fs::u8path(destDir) / op.filename();
    for (int n = 2; fs::exists(np, ec) && np != op; ++n)
        np = fs::u8path(destDir) / fs::u8path(op.stem().u8string() + " " + std::to_string(n) + op.extension().u8string());
    if (np == op) return op.u8string();
    fs::rename(op, np, ec);
    if (ec) {  // another volume: copy then delete
        ec.clear();
        fs::copy_file(op, np, ec);
        if (ec) throw Error("couldn't move " + op.filename().u8string() + ": " + ec.message());
        fs::remove(op, ec);
    }
    rekey(records_, id, np);
    return np.u8string();
}

size_t Library::forgetRoot(const std::string& root) {
    std::error_code ec;
    const std::string canon = fs::weakly_canonical(fs::u8path(root), ec).u8string();
    size_t n = 0;
    for (auto it = records_.begin(); it != records_.end();) {
        const auto& r = it->second;
        if (!r.manual && (r.root == canon || r.root == root)) { it = records_.erase(it); ++n; }
        else ++it;
    }
    return n;
}

namespace {
int64_t unixNow() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}
bool pathUnder(const std::string& path, const std::string& dir) {
    if (dir.empty() || path.size() <= dir.size() || path.compare(0, dir.size(), dir) != 0) return false;
    return path[dir.size()] == '/' || path[dir.size()] == '\\' || dir.back() == '/' || dir.back() == '\\';
}
}  // namespace

std::pair<size_t, size_t> Library::verifyAvailability() {
    size_t nowMissing = 0, restored = 0;
    const int64_t now = unixNow();
    std::map<std::string, bool> rootUp;  // one check per root, so an unplugged drive costs one stat
    for (auto& [id, r] : records_) {
        std::error_code ec;
        bool up = true;
        if (!r.root.empty()) {
            auto it = rootUp.find(r.root);
            if (it == rootUp.end()) it = rootUp.emplace(r.root, fs::is_directory(fs::u8path(r.root), ec)).first;
            up = it->second;
        }
        const bool there = up && fs::exists(fs::u8path(r.path), ec) && !ec;
        if (!there && !r.missing) { r.missing = true; r.missingSince = now; ++nowMissing; }
        else if (there && r.missing) { r.missing = false; r.missingSince = 0; ++restored; }
    }
    return {nowMissing, restored};
}

size_t Library::forgetMissing(const std::string& root) {
    size_t n = 0;
    for (auto it = records_.begin(); it != records_.end();) {
        const auto& r = it->second;
        if (r.missing && (root.empty() || r.root == root || pathUnder(r.path, root))) { it = records_.erase(it); ++n; }
        else ++it;
    }
    return n;
}

size_t Library::missingCount() const {
    size_t n = 0;
    for (const auto& [id, r] : records_) n += r.missing ? 1 : 0;
    return n;
}

void Library::sliceContainer(const SourceUnit& u, const AudioBuffer* preloaded, const ScanOptions& opt,
                             std::vector<SampleRecord>& derived, ScanReport& rep) const {
    const PcmLayout L = locatePcm(u.audioPath, u.rawCdda);
    const uint64_t fileFrames = L.frames();
    const uint64_t end = u.end ? std::min(u.end, fileFrames) : fileFrames;
    const uint64_t total = end > u.start ? end - u.start : 0;
    const double sr = L.sampleRate;
    const uint64_t chunk = uint64_t(opt.chunkSec * sr), guard = uint64_t(8.0 * sr);
    const Slicer slicer(opt.slicer);
    const Categorizer cat(opt.categorizer);
    SlicerOptions sopt = opt.slicer;
    uint64_t pos = 0;
    size_t hitBase = 0, loopBase = 0;
    while (pos < total) {
        const uint64_t len = std::min<uint64_t>(total - pos, chunk + guard);
        const AudioBuffer buf = preloaded ? preloaded->region(size_t(pos), size_t(pos + len))
                                          : readAudioRegion(u.audioPath, u.start + pos, len, u.rawCdda);
        SliceAnalysis sa = slicer.analyze(buf);
        const bool last = pos + len >= total;
        uint64_t advance = len;
        if (!last) {
            // Keep only regions that end before the guard zone; anything straddling it is re-found next chunk.
            const uint64_t cutoff = len - guard;
            uint64_t keptEnd = 0;
            auto keep = [&](const Region& r) { if (r.end <= cutoff) { keptEnd = std::max<uint64_t>(keptEnd, r.end); return true; } return false; };
            std::vector<Region> hits;
            for (const Region& r : sa.hits) if (keep(r)) hits.push_back(r);
            std::vector<LoopAnalysis> loops;
            for (const LoopAnalysis& l : sa.loops) if (keep(l.master)) loops.push_back(l);
            sa.hits = std::move(hits);
            sa.loops = std::move(loops);
            advance = keptEnd ? keptEnd : cutoff;  // continuous material longer than a chunk is split at the cutoff
        }
        SliceOutputContext ctx;
        ctx.frameOffset = u.start + pos;
        ctx.sourceFrames = fileFrames;
        ctx.hitBase = hitBase;
        ctx.loopBase = loopBase;
        ctx.sourceKey = u.key;
        ctx.displayStem = u.displayStem;
        ctx.hintPath = u.hintPath;
        const SliceOutput out = writeSliceOutput(buf, sa, u.audioPath, workspace_, sopt, cat, ctx);
        auto makeDerived = [&](const SlicedItem& it, bool loop) {
            SampleRecord d;
            const std::string idKey = u.id + ":" + std::to_string(it.region.start);
            d.id = hex64(fnv1a64(idKey.data(), idKey.size()));
            d.path = it.file;
            d.root = u.file.root;
            d.relPath = u.file.relPath + (u.cueTrack ? " #" + std::to_string(u.cueTrack) : "") + " › " + fs::u8path(it.file).filename().u8string();
            d.ext = ".wav";
            std::error_code ec;
            d.size = fs::file_size(fs::u8path(it.file), ec);
            d.info = {"wav", it.channels, it.sampleRate, 24, false, it.frames, false};
            d.analysed = true;
            d.features = it.features;
            d.cls = it.cls;
            d.pcmHash = hex64(it.pcmHash);
            d.fingerprint = it.fingerprint;
            d.parentId = u.id;
            d.parentStart = it.region.start;
            d.parentEnd = it.region.end;
            d.cueTrack = u.cueTrack;
            if (loop) { d.sliceable = true; d.sliceManifests = {it.manifest}; }
            derived.push_back(std::move(d));
        };
        for (const SlicedItem& it : out.hits) makeDerived(it, false);
        for (const SlicedItem& it : out.loops) makeDerived(it, true);
        hitBase += out.hits.size();
        loopBase += out.loops.size();
        pos += std::max<uint64_t>(advance, 1);
    }
    rep.derivedHits += hitBase;
    rep.derivedLoops += loopBase;
}

ScanReport Library::scan(const std::vector<std::string>& roots, const ScanOptions& optIn,
                         const std::function<void(const ScanProgress&)>& progress, const std::atomic<bool>* cancel) {
    const auto t0 = std::chrono::steady_clock::now();
    ScanReport rep;
    ScanOptions opt = optIn;
    if (opt.readCueSheets) opt.crawl.extensions.push_back(".cue");
    opt.crawl.excludeDirs.push_back(workspace_);  // never index our own output

    std::vector<FileRecord> files;
    rep.crawl = Crawler(opt.crawl).crawl(roots, [&](const FileRecord& r) { files.push_back(r); }, cancel);
    if (rep.crawl.cancelled) return rep;

    // ---- Build source units (whole files, or CUE tracks) --------------------------------------------------------
    std::vector<SourceUnit> units;
    std::set<std::string> referenced;
    for (const FileRecord& fr : files) {
        if (fr.ext != ".cue") continue;
        std::vector<CueTrack> tracks;
        try { tracks = parseCueSheet(fr.path); } catch (...) { ++rep.failed; continue; }
        for (const CueTrack& t : tracks) {
            std::error_code ec;
            if (!fs::exists(fs::u8path(t.file), ec)) continue;
            referenced.insert(fs::weakly_canonical(fs::u8path(t.file), ec).u8string());
            SourceUnit u;
            u.file = fr;
            u.key = fr.path + "#" + std::to_string(t.number);
            u.id = hex64(fnv1a64(u.key.data(), u.key.size()));
            u.audioPath = t.file;
            u.rawCdda = t.rawCdda;
            u.start = t.startFrame;
            u.end = t.endFrame;
            u.cueTrack = t.number;
            u.title = t.title;
            // Categorisation hint: the disc folder + the track title ("Drum Hits", "Rave Stabs") — not the disc image name.
            u.hintPath = (fs::u8path(fr.path).parent_path() / (t.title.empty() ? "Track " + std::to_string(t.number) : t.title)).u8string();
            char num[8];
            std::snprintf(num, sizeof num, "T%02d", t.number);
            u.displayStem = safeStem(fs::u8path(fr.path).stem().u8string() + "_" + num + (t.title.empty() ? "" : "_" + t.title));
            u.size = fs::file_size(fs::u8path(t.file), ec);
            const int64_t audioTok = int64_t(fs::last_write_time(fs::u8path(t.file), ec).time_since_epoch().count());
            u.token = int64_t(uint64_t(fr.mtimeToken) ^ (uint64_t(audioTok) * 31u));  // unsigned: no overflow UB
            units.push_back(u);
            ++rep.cueTracks;
        }
    }
    for (const FileRecord& fr : files) {
        if (fr.ext == ".cue" || fr.ext == ".bin") continue;
        std::error_code ec;
        if (referenced.count(fs::weakly_canonical(fs::u8path(fr.path), ec).u8string())) continue;  // handled via its CUE
        SourceUnit u;
        u.file = fr;
        u.key = fr.path;
        u.id = hex64(fnv1a64(fr.path.data(), fr.path.size()));
        u.audioPath = fr.path;
        u.displayStem = safeStem(fs::u8path(fr.path).stem().u8string());
        u.size = fr.size;
        u.token = fr.mtimeToken;
        u.hintPath = fr.path;
        units.push_back(u);
    }

    // ---- Incremental diff -----------------------------------------------------------------------------------
    std::map<std::string, SampleRecord> next;
    std::multimap<std::string, const SampleRecord*> childrenOf;
    for (const auto& [id, r] : records_) if (!r.parentId.empty()) childrenOf.emplace(r.parentId, &r);
    std::vector<const SourceUnit*> todo;
    std::set<std::string> seen;
    for (const SourceUnit& u : units) {
        seen.insert(u.id);
        const auto it = records_.find(u.id);
        if (it != records_.end() && !opt.reanalyseAll && it->second.size == u.size && it->second.mtimeToken == u.token) {
            next[u.id] = it->second;
            if (it->second.missing) ++rep.restored;
            next[u.id].missing = false;
            next[u.id].missingSince = 0;
            auto range = childrenOf.equal_range(u.id);
            for (auto c = range.first; c != range.second; ++c) {
                next[c->second->id] = *c->second;
                next[c->second->id].missing = false;
                next[c->second->id].missingSince = 0;
            }
            ++rep.unchanged;
            continue;
        }
        (it == records_.end() ? rep.added : rep.updated)++;
        if (it != records_.end() && it->second.missing) ++rep.restored;
        todo.push_back(&u);
    }
    // Records the walk didn't see. Nothing is dropped any more just because it wasn't found: an unplugged drive,
    // a folder macOS wouldn't let us read, or a file that was moved or deleted outside the app all keep their record,
    // marked missing, so analysis, tags, categories and playlists survive. FORGET MISSING drops them on request.
    const int64_t now = unixNow();
    std::vector<std::string> missingIds;
    auto inScannedRoot = [&](const SampleRecord& r) {
        std::error_code ec;
        const std::string f = fs::weakly_canonical(fs::u8path(r.path), ec).u8string();
        for (const auto& root : roots) {
            const std::string d = fs::weakly_canonical(fs::u8path(root), ec).u8string();
            if (pathUnder(f, d) || pathUnder(r.path, root)) return true;
        }
        return false;
    };
    for (const auto& [id, r] : records_) {
        if (seen.count(id)) continue;
        if (!r.parentId.empty()) {
            // Hits cut from a container stay with it: copied with an unchanged parent above, or kept missing below.
            if (!next.count(id) && !seen.count(r.parentId)) {
                SampleRecord k = r;
                if (!k.missing) { k.missing = true; k.missingSince = now; }
                next[id] = std::move(k);
            }
            continue;
        }
        std::error_code ec;
        const bool exists = fs::exists(fs::u8path(r.path), ec) && !ec;
        if (exists && (r.manual || !inScannedRoot(r) || pathUnder(r.path, workspace_))) {
            // Files added one by one (drag-drop, RESAMPLE, SPEECH, sequencer, MUSIC extracts), anything outside the
            // scanned roots, and the workspace (never crawled): kept while they exist.
            SampleRecord k = r;
            if (k.missing) { k.missing = false; k.missingSince = 0; ++rep.restored; }
            next[id] = std::move(k);
            continue;
        }
        SampleRecord k = r;
        if (!k.missing) { k.missing = true; k.missingSince = now; }
        if (rep.crawl.incomplete(r.path) || rep.crawl.incomplete(r.root) ||
            std::find(rep.crawl.unreachableRoots.begin(), rep.crawl.unreachableRoots.end(), r.root) != rep.crawl.unreachableRoots.end())
            ++rep.offline;
        else if (!exists && !r.manual)
            missingIds.push_back(id);  // reachable root, file gone: maybe moved or renamed — try to relink below
        ++rep.missing;
        next[id] = std::move(k);
    }

    // ---- Parallel analysis ----------------------------------------------------------------------------------
    std::mutex mtx;
    std::atomic<size_t> nextIdx{0}, done{0};
    std::set<std::string> analysedNow;  // records produced by this run (kept even if the scan is cancelled)
    const Categorizer categorizer(opt.categorizer);
    auto analyseUnit = [&](const SourceUnit& u, std::vector<SampleRecord>& outRecs, ScanReport& r) {
        SampleRecord rec;
        rec.id = u.id;
        rec.path = u.audioPath;
        rec.root = u.file.root;
        rec.relPath = u.file.relPath + (u.cueTrack ? " #" + std::to_string(u.cueTrack) + (u.title.empty() ? "" : " " + u.title) : "");
        rec.ext = u.cueTrack ? ".cue" : u.file.ext;
        rec.size = u.size;
        rec.mtimeToken = u.token;
        rec.cueTrack = u.cueTrack;
        try {
            const PcmLayout L = locatePcm(u.audioPath, u.rawCdda);
            const uint64_t endF = u.end ? std::min(u.end, L.frames()) : L.frames();
            const uint64_t frames = endF > u.start ? endF - u.start : 0;
            rec.info = {u.rawCdda ? "cdda" : (L.bigEndian ? "aiff" : "wav"), L.channels, L.sampleRate, L.bits, L.isFloat, frames, false};
            const double dur = L.sampleRate > 0 ? double(frames) / L.sampleRate : 0;
            const std::string& hintPath = u.hintPath;
            if (dur > opt.chunkSec) {
                // Too long to hold: it's a disc-length or track-length container — slice it in chunks.
                rec.isContainer = true;
                rec.features.durationSec = dur;
                rec.cls.best = Category::Other;
                if (opt.autoSliceSampleCds) { sliceContainer(u, nullptr, opt, outRecs, r); ++r.containersSliced; }
            } else {
                const AudioBuffer buf = readAudioRegion(u.audioPath, u.start, frames, u.rawCdda);
                rec.features = extractFeatures(buf, opt.features);
                rec.cls = categorizer.classify(rec.features, hintPath);
                rec.pcmHash = hex64(pcmHash(buf));
                rec.fingerprint = perceptualFingerprint(buf, 64);
                rec.analysed = true;
                const bool rhythmic = rec.cls.best == Category::Loop || rec.cls.best == Category::Break;
                rec.sliceable = dur >= 3.0 || rhythmic;
                bool container = false;
                if (opt.autoSliceSampleCds && dur >= opt.sampleCdMinSec) {
                    const SliceAnalysis sa = Slicer(opt.slicer).analyze(buf);
                    container = int(sa.hits.size() + sa.loops.size()) >= opt.sampleCdMinRegions;
                }
                if (container) {
                    rec.isContainer = true;
                    sliceContainer(u, &buf, opt, outRecs, r);
                    ++r.containersSliced;
                } else if (opt.autoSliceSampleCds && rhythmic) {
                    // Standalone break: dual path (master copy + slices + .slice manifest) without replacing the original.
                    SlicerOptions so = opt.slicer;
                    so.mode = SliceMode::SingleLoop;
                    const SliceAnalysis sa = Slicer(so).analyze(buf);
                    if (!sa.loops.empty()) {
                        SliceOutputContext ctx;
                        ctx.sourceKey = u.key;
                        ctx.displayStem = u.displayStem;
                        ctx.hintPath = u.hintPath;
                                        const SliceOutput so2 = writeSliceOutput(buf, sa, u.audioPath, workspace_, so, categorizer, ctx);
                        rec.sliceManifests = so2.manifests;
                        rec.features.bpm = sa.loops[0].bpm;  // beat-quantised tempo
                    }
                }
            }
        } catch (const std::exception& e) {
            rec.error = e.what();
            ++r.failed;
        } catch (...) {
            // Never let one odd file take a worker thread (and the app) down.
            rec.error = "unreadable file";
            ++r.failed;
        }
        outRecs.push_back(std::move(rec));
    };

    auto worker = [&]() {
        for (;;) {
            if (cancel && cancel->load()) return;
            const size_t i = nextIdx.fetch_add(1);
            if (i >= todo.size()) return;
            std::vector<SampleRecord> recs;
            ScanReport local;
            try { analyseUnit(*todo[i], recs, local); } catch (...) { ++local.failed; }
            std::lock_guard<std::mutex> lk(mtx);
            for (auto& rr : recs) { analysedNow.insert(rr.id); next[rr.id] = std::move(rr); }
            rep.failed += local.failed;
            rep.containersSliced += local.containersSliced;
            rep.derivedHits += local.derivedHits;
            rep.derivedLoops += local.derivedLoops;
            const size_t d = ++done;
            if (progress) try { progress({todo.size(), d, todo[i]->key}); } catch (...) {}
        }
    };
#ifndef MAXDESK_NO_THREADS
    // Leave a core for the audio thread and the UI (a plugin playing while the library scans).
    unsigned n = opt.threads ? opt.threads : std::max(2u, std::thread::hardware_concurrency()) - 1;
    n = unsigned(std::min<size_t>(n, std::max<size_t>(1, todo.size())));
    std::vector<std::thread> pool;
    for (unsigned t = 1; t < n; ++t) pool.emplace_back(worker);
    worker();
    for (auto& t : pool) t.join();
#else
    worker();
#endif
    // Cancelled while analysing (RESCAN clicked again, or the app is closing): what was analysed so far is kept, so
    // the next scan carries on instead of starting over. Nothing is marked missing and nothing is dropped.
    if (cancel && cancel->load()) {
        for (const auto& id : analysedNow) {
            SampleRecord& r = next[id];
            const auto old = records_.find(id);
            if (old != records_.end()) {
                const SampleRecord& o = old->second;
                if (o.userCategory) r.userCategory = o.userCategory;
                if (r.tags.empty()) r.tags = o.tags;
                if (r.colour.empty()) r.colour = o.colour;
                if (!r.userRootNote) r.userRootNote = o.userRootNote;
                if (!r.userKey) r.userKey = o.userKey;
                if (!r.userBpm) r.userBpm = o.userBpm;
                if (r.audio.empty()) r.audio = o.audio;
                r.hidden = r.hidden || o.hidden;
                r.lastUsed = std::max(r.lastUsed, o.lastUsed);
                r.duplicateOf = o.duplicateOf;
                r.exactDuplicate = o.exactDuplicate;
            }
            records_[id] = std::move(r);
        }
        rep.crawl.cancelled = true;
        rep.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        return rep;
    }

    // ---- Duplicates -----------------------------------------------------------------------------------------
    DuplicateDetector dd(opt.nearDuplicateThreshold);
    for (auto& [id, r] : next) {
        r.duplicateOf.clear();
        r.exactDuplicate = false;
        if (r.analysed && !r.isContainer && !r.pcmHash.empty()) dd.add(id, parseHex64(r.pcmHash), r.fingerprint, r.quality());
    }
    for (const DuplicateGroup& g : dd.groups()) {
        ++rep.duplicateGroups;
        for (size_t i = 0; i < g.members.size(); ++i) {
            next[g.members[i]].duplicateOf = g.keeper;
            next[g.members[i]].exactDuplicate = g.memberExact[i];
            ++rep.duplicates;
        }
    }
    // Relink: a missing file that turns up elsewhere under the roots (moved or renamed in Finder) with the same name,
    // size and audio hands its user data to the new record and the stale one goes.
    if (!missingIds.empty()) {
        std::multimap<std::pair<std::string, uint64_t>, std::string> fresh;  // (file name, size) → new id
        for (const auto& [id, r] : next)
            if (!r.missing && r.parentId.empty() && !records_.count(id))
                fresh.emplace(std::make_pair(fs::u8path(r.path).filename().u8string(), r.size), id);
        for (const auto& oldId : missingIds) {
            const auto oit = next.find(oldId);
            if (oit == next.end()) continue;
            const SampleRecord& o = oit->second;
            auto range = fresh.equal_range({fs::u8path(o.path).filename().u8string(), o.size});
            for (auto f = range.first; f != range.second; ++f) {
                SampleRecord& n2 = next[f->second];
                if (!o.pcmHash.empty() && !n2.pcmHash.empty() && o.pcmHash != n2.pcmHash) continue;
                if (o.userCategory) n2.userCategory = o.userCategory;
                if (n2.tags.empty()) n2.tags = o.tags;
                if (n2.colour.empty()) n2.colour = o.colour;
                if (!n2.userRootNote) n2.userRootNote = o.userRootNote;
                if (!n2.userKey) n2.userKey = o.userKey;
                if (!n2.userBpm) n2.userBpm = o.userBpm;
                n2.hidden = n2.hidden || o.hidden;
                n2.lastUsed = std::max(n2.lastUsed, o.lastUsed);
                if (n2.audio.empty()) n2.audio = o.audio;
                relinked_.emplace_back(o.path, n2.path);
                next.erase(oit);
                --rep.missing;
                ++rep.relinked;
                fresh.erase(f);
                break;
            }
        }
    }
    // Keep manual corrections across re-analysis.
    for (auto& [id, r] : next) {
        const auto old = records_.find(id);
        if (old != records_.end() && old->second.userCategory) r.userCategory = old->second.userCategory;
        if (old != records_.end() && r.tags.empty()) r.tags = old->second.tags;
        if (old != records_.end() && r.audio.empty()) r.audio = old->second.audio;
        if (old != records_.end() && old->second.hidden) r.hidden = true;
        if (old != records_.end()) {
            const SampleRecord& o = old->second;
            r.lastUsed = std::max(r.lastUsed, o.lastUsed);
            if (r.colour.empty()) r.colour = o.colour;
            if (!r.userRootNote) r.userRootNote = o.userRootNote;
            if (!r.userKey) r.userKey = o.userKey;
            if (!r.userBpm) r.userBpm = o.userBpm;
        }
    }
    records_ = std::move(next);
    rep.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return rep;
}

std::vector<std::string> Library::addFiles(const std::vector<std::string>& paths, const ScanOptions& opt,
                                           std::optional<Category> forced, const std::string& tag,
                                           const std::vector<std::string>& tags) {
    std::vector<std::string> ids;
    const Categorizer cat(opt.categorizer);
    for (const std::string& p : paths) {
        SampleRecord r;
        std::error_code aec;
        const auto abs = fs::absolute(fs::u8path(p), aec);
        r.path = (aec ? fs::u8path(p) : abs).u8string();
        r.id = hex64(fnv1a64(r.path.data(), r.path.size()));
        const fs::path fp = fs::u8path(r.path);
        r.root = fp.parent_path().u8string();
        r.relPath = (tag.empty() ? "" : tag + " › ") + fp.filename().u8string();
        r.ext = fp.extension().u8string();
        r.tags = tags;
        r.manual = true;
        std::error_code ec;
        r.size = fs::file_size(fp, ec);
        r.mtimeToken = int64_t(fs::last_write_time(fp, ec).time_since_epoch().count());
        try {
            const AudioBuffer buf = readAudioFile(r.path, &r.info);
            r.features = extractFeatures(buf, opt.features);
            r.cls = cat.classify(r.features, r.path);
            r.pcmHash = hex64(pcmHash(buf));
            r.fingerprint = perceptualFingerprint(buf, 64);
            r.analysed = true;
            if (forced) r.userCategory = forced;
        } catch (const std::exception& e) {
            r.error = e.what();
        } catch (...) {
            r.error = "unreadable file";
        }
        ids.push_back(r.id);
        records_[r.id] = std::move(r);
    }
    return ids;
}

SliceOutput Library::slice(const std::string& path, const SlicerOptions& opt) const {
    const AudioBuffer src = readAudioFile(path);
    const SliceAnalysis a = Slicer(opt).analyze(src);
    return writeSliceOutput(src, a, path, workspace_, opt);
}

// =============================================================================================================
// Kits & banks
// =============================================================================================================
namespace {

struct Role { Category cat; int rank; const char* name; int choke; };
// Pad 1 top-left, rows of 8 like the tracker's bank. The first 16 are the classic kit (two of each core drum, hats
// choke each other, melodic hits); pads 17-48 add more of each, bass, vocals and FX.
constexpr Role kAutoKitRoles[kNumPads] = {
    {Category::Kick, 0, "Kick", 0},          {Category::Snare, 0, "Snare", 0},        {Category::Clap, 0, "Clap", 0},
    {Category::HiHatClosed, 0, "Closed Hat", 1}, {Category::Kick, 1, "Kick 2", 0},   {Category::Snare, 1, "Snare 2", 0},
    {Category::HiHatOpen, 0, "Open Hat", 1}, {Category::Cymbal, 0, "Cymbal", 0},      {Category::Tom, 0, "Tom", 0},
    {Category::Percussion, 0, "Perc", 0},    {Category::Percussion, 1, "Perc 2", 0},  {Category::HiHatClosed, 1, "Hat 2", 1},
    {Category::RaveStab, 0, "Stab", 0},      {Category::RaveStab, 1, "Stab 2", 0},    {Category::PianoHit, 0, "Piano", 0},
    {Category::FX, 0, "FX", 0},
    {Category::Kick, 2, "Kick 3", 0},        {Category::Kick, 3, "Kick 4", 0},        {Category::Snare, 2, "Snare 3", 0},
    {Category::Snare, 3, "Snare 4", 0},      {Category::Clap, 1, "Clap 2", 0},        {Category::Clap, 2, "Clap 3", 0},
    {Category::Percussion, 2, "Perc 3", 0},  {Category::Percussion, 3, "Perc 4", 0},
    {Category::Tom, 1, "Tom 2", 0},          {Category::Tom, 2, "Tom 3", 0},          {Category::HiHatClosed, 2, "Hat 3", 1},
    {Category::HiHatOpen, 1, "Open Hat 2", 1}, {Category::Cymbal, 1, "Cymbal 2", 0},  {Category::FX, 1, "FX 2", 0},
    {Category::FX, 2, "FX 3", 0},            {Category::Vocal, 0, "Vocal", 0},
    {Category::Bass, 0, "Bass", 0},          {Category::Bass, 1, "Bass 2", 0},        {Category::Bass, 2, "Bass 3", 0},
    {Category::Bass, 3, "Bass 4", 0},        {Category::RaveStab, 2, "Stab 3", 0},    {Category::RaveStab, 3, "Stab 4", 0},
    {Category::PianoHit, 1, "Piano 2", 0},   {Category::PianoHit, 2, "Piano 3", 0},
    {Category::Vocal, 1, "Vocal 2", 0},      {Category::Vocal, 2, "Vocal 3", 0},      {Category::Percussion, 4, "Perc 5", 0},
    {Category::Percussion, 5, "Perc 6", 0},  {Category::Kick, 4, "Kick 5", 0},        {Category::Snare, 4, "Snare 5", 0},
    {Category::Clap, 3, "Clap 4", 0},        {Category::FX, 3, "FX 4", 0},
};

bool isTonal(Category c) {
    return c == Category::RaveStab || c == Category::PianoHit || c == Category::Bass || c == Category::Vocal || c == Category::Tom;
}
bool isLoopish(Category c) { return c == Category::Loop || c == Category::Break; }

std::string sampleSlug(const std::string& path, const std::string& id) {
    return bridge::slug(fs::u8path(path).stem().u8string()).substr(0, 32) + "-" + id.substr(0, 6);
}

// `audio` block for a baked print: bitDepth / sampleRate / bakePasses, from what the print engine actually did.
void fillBakeInfo(bridge::AudioInfo& a, const BitcrushParams& bc, const AudioBuffer& printed) {
    if (!bc.enabled) return;
    a.bitDepth = bc.bits;
    a.sampleRate = bc.downsample ? bc.rateHz : printed.sampleRate;
    a.bakePasses = std::clamp(bc.bakePasses, 1, 4);
    a.prerendered = true;
    if (bc.bits == 12 && bc.downsample && std::fabs(bc.rateHz - 26040.0) < 1.0) a.emulation = "SP-1200";
}

// Renders through the print engine (SP-1200 etc.) and fills the `audio` block from what was actually done.
void applyLofi(bridge::BankSample& s, const AudioBuffer& src, const PadEdit& edit, const PrintOptions& po) {
    Pad pad;
    pad.layers.push_back(PadLayer{});
    pad.edit = edit;
    PrintReport rep;
    auto printed = printPad(pad, [&](const PadLayer&) { return src; }, po, &rep);
    if (printed.empty()) return;
    s.buffer = std::make_shared<AudioBuffer>(std::move(printed[0]));
    s.sourcePath.clear();
    s.requantized = rep.crushed;
    bridge::AudioInfo a;
    fillBakeInfo(a, edit.bitcrush, *s.buffer);
    const double baked = double(rep.preCrushGainDb) + double(rep.finalGainDb);
    if (std::fabs(baked) > 0.05) a.gainOffsetDb = std::round(baked * 10.0) / 10.0;
    if (!a.empty()) s.audio = a;
}

// Moves identical per-sample `audio` blocks up to the bank (as the format prefers).
void hoistAudio(bridge::MaxBank& b) {
    if (b.samples.empty()) return;
    const auto& first = b.samples.front().audio;
    for (const auto& s : b.samples) if (s.audio != first) return;
    b.audio = first;
    for (auto& s : b.samples) s.audio.reset();
}

void hoistBpm(bridge::MaxBank& b) {
    std::optional<double> bpm;
    for (const auto& s : b.samples)
        if (s.loop && s.loop->bpm) {
            if (bpm && std::fabs(*bpm - *s.loop->bpm) > 0.01) return;
            bpm = s.loop->bpm;
        }
    b.bpm = bpm;
}

}  // namespace

PadEdit lofiPreset(LofiPreset p) {
    PadEdit e;
    e.normalize.mode = NormalizeParams::Mode::Peak;
    e.normalize.targetDb = -0.3f;
    e.bitcrush.enabled = p != LofiPreset::None;
    switch (p) {
        case LofiPreset::SP1200: e.bitcrush.bits = 12; e.bitcrush.rateHz = 26040.0; e.bitcrush.nativeRate = true; break;
        case LofiPreset::SP1200Baked: e.bitcrush.bits = 12; e.bitcrush.rateHz = 26040.0; e.bitcrush.nativeRate = false; break;
        case LofiPreset::S950: e.bitcrush.bits = 12; e.bitcrush.rateHz = 31250.0; e.bitcrush.nativeRate = true; break;
        case LofiPreset::MPC60: e.bitcrush.bits = 12; e.bitcrush.rateHz = 40000.0; e.bitcrush.nativeRate = true; break;
        default: break;
    }
    return e;
}

std::vector<bridge::BankSample> Library::bankSamplesFor(const SampleRecord& r, const BankExportOptions& opt) const {
    std::vector<bridge::BankSample> out;
    bridge::BankSample s;
    s.id = sampleSlug(r.path, r.id);
    s.name = fs::u8path(r.path).stem().u8string().substr(0, bridge::kSlotNameChars);
    s.sourcePath = r.path;
    const Category c = r.category();
    s.category = bridge::trackerCategory(c);
    const auto& f = r.features;
    if (f.key >= 0 && f.keyConfidence > 0.3f) s.tags.push_back(keyName(f.key));
    if (r.cueTrack) s.tags.push_back("cd track " + std::to_string(r.cueTrack));
    s.tags.insert(s.tags.end(), r.tags.begin(), r.tags.end());
    if (isTonal(c) && f.pitchConfidence > 0.7f && f.midiNote >= 0) s.rootNote = std::clamp(f.midiNote, 0, 127);
    if (opt.loudnessMatch) {
        const float g = std::clamp(bridge::defaultGainOffset(f.rmsDb, f.peakDb), -12.f, 6.f);
        if (std::fabs(g) >= 1.f) s.gainDb = g;
    }
    if (!isLoopish(c)) {
        s.mode = "oneshot";
        out.push_back(s);
    } else {
        // Loop/break: audio = the beat-quantised master; slice map frames are relative to it, at its rate.
        std::optional<bridge::SliceMap> sm;
        std::string master = r.path;
        if (!r.sliceManifests.empty()) {
            try {
                const auto b = readFileBytes(r.sliceManifests.front());
                sm = bridge::sliceMapFromJson(bridge::json::parse(b.begin(), b.end()));
                if (!sm->source.empty())
                    master = (fs::u8path(r.sliceManifests.front()).parent_path() / fs::u8path(sm->source)).lexically_normal().u8string();
            } catch (const std::exception&) { sm.reset(); }
        }
        s.sourcePath = master;
        bridge::LoopSpec loop;
        const double bpm = sm && sm->bpm ? *sm->bpm : f.bpm;
        const double beats = sm && sm->beats ? *sm->beats : f.beats;
        if (bpm > 0) loop.bpm = std::round(bpm * 1000.0) / 1000.0;
        if (beats > 0) loop.beats = std::round(beats * 1000.0) / 1000.0;
        if (sm && opt.breaksAsSlicesAndLoop) {
            bridge::BankSample sl = s;
            sl.mode = "slices";
            sl.sliceMap = sm;
            sl.loop = loop;  // as in the reference package: tempo/length for WRITE SLICES TO STEPS
            out.push_back(sl);
            bridge::BankSample lp = s;
            lp.id += "-loop";
            lp.name = (lp.name.substr(0, bridge::kSlotNameChars - 5) + " LOOP");
            lp.mode = "loop";
            loop.sync = opt.loopSync;
            lp.loop = loop;
            out.push_back(lp);
        } else {
            s.mode = "loop";
            loop.sync = opt.loopSync;
            s.loop = loop;
            out.push_back(s);
        }
    }
    if (!r.audio.empty() && !opt.lofi)
        for (auto& e : out) { e.audio = r.audio; e.requantized = r.audio.bitDepth && *r.audio.bitDepth < 16; }
    if (opt.lofi) {
        // Breaks: render once and share the buffer between the slices + loop entries; rescale slice frames.
        AudioBuffer src = readAudioFile(out.front().sourcePath);
        const double inRate = src.sampleRate;
        bridge::BankSample probe = out.front();
        applyLofi(probe, src, *opt.lofi, opt.print);
        for (auto& e : out) {
            e.buffer = probe.buffer;
            e.sourcePath.clear();
            e.requantized = probe.requantized;
            e.audio = probe.audio;
            if (e.sliceMap && probe.buffer) {
                const double k = probe.buffer->sampleRate / inRate;
                for (auto& reg : e.sliceMap->slices) {
                    reg.start = uint64_t(std::llround(double(reg.start) * k));
                    reg.end = std::min<uint64_t>(probe.buffer->frames(), uint64_t(std::llround(double(reg.end) * k)));
                }
                for (auto& o : e.sliceMap->onsets) o = uint64_t(std::llround(double(o) * k));
                e.sliceMap->sampleRate = probe.buffer->sampleRate;
                e.sliceMap->length = probe.buffer->frames();
            }
        }
    }
    return out;
}

std::vector<bridge::MaxBank> Library::categoryBanks(const std::string& prefix, const BankExportOptions& opt) const {
    std::vector<bridge::MaxBank> banks;
    for (size_t ci = 0; ci < size_t(Category::Count); ++ci) {
        const Category c = Category(ci);
        const auto pool = byCategory(c, !opt.skipDuplicates);
        if (pool.empty()) continue;
        std::vector<bridge::BankSample> all;
        for (const SampleRecord* r : pool) {
            auto v = bankSamplesFor(*r, opt);
            all.insert(all.end(), v.begin(), v.end());
        }
        const size_t per = std::clamp<size_t>(opt.maxSlots, 1, bridge::kMaxSlots);
        size_t parts = 0;
        for (size_t i = 0; i < all.size();) {
            bridge::MaxBank b;
            ++parts;
            const std::string label = bridge::trackerCategory(c);
            b.name = (prefix.empty() ? "" : prefix + " ") + label;
            b.category = label;
            b.kind = "bank";
            b.description = "Exported by MaxDesk Sample Organizer";
            size_t slot = 0;
            while (i < all.size() && slot < per) {
                // Never split a break's slices/loop pair across two banks.
                if (all[i].mode == "slices" && i + 1 < all.size() && all[i + 1].mode == "loop" && slot + 2 > per) break;
                all[i].slot = int(++slot);
                b.samples.push_back(all[i++]);
            }
            banks.push_back(std::move(b));
        }
        if (parts > 1) {
            size_t k = 0;
            for (auto it = banks.end() - long(parts); it != banks.end(); ++it) it->name += " " + std::to_string(++k);
        }
    }
    for (auto& b : banks) {
        b.id = bridge::slug(b.name);
        hoistAudio(b);
        hoistBpm(b);
    }
    return banks;
}

bridge::MaxBank Library::bankFromSelection(const std::string& name, const std::vector<std::string>& ids, const BankExportOptions& opt) const {
    bridge::MaxBank b;
    b.name = name;
    b.id = bridge::slug(name);
    b.description = "Exported by MaxDesk Sample Organizer";
    std::map<std::string, int> catVotes;
    for (const std::string& id : ids) {
        const SampleRecord* r = find(id);
        if (!r || !r->analysed || r->isContainer) continue;
        for (auto& s : bankSamplesFor(*r, opt)) {
            s.slot = int(b.samples.size() + 1);  // > 48 is reported by validation, not silently dropped
            catVotes[s.category]++;
            b.samples.push_back(std::move(s));
        }
    }
    int best = 0;
    for (const auto& [c, n] : catVotes) if (n > best) { best = n; b.category = c; }
    hoistAudio(b);
    hoistBpm(b);
    return b;
}

DrumKit Library::autoKit(const std::string& name) const {
    DrumKit kit;
    kit.name = name;
    kit.id = "kit-" + hex64(fnv1a64(name.data(), name.size())).substr(0, 12);
    kit.tags = {"auto"};
    std::map<Category, std::vector<const SampleRecord*>> pools;
    for (int i = 0; i < kNumPads; ++i) {
        const Role& role = kAutoKitRoles[i];
        if (!pools.count(role.cat)) pools[role.cat] = byCategory(role.cat);
        const auto& pool = pools[role.cat];
        Pad& p = kit.pads[size_t(i)];
        p.name = role.name;
        p.category = categoryId(role.cat);
        p.chokeGroup = role.choke;
        if (size_t(role.rank) < pool.size()) {
            const SampleRecord* r = pool[size_t(role.rank)];
            PadLayer l;
            l.sample = r->path;
            l.pcmHash = r->pcmHash;
            l.originalPath = r->path;
            kit.addLayer(i, l);
        }
    }
    return kit;
}

SortedViewReport Library::buildSortedView(SortedViewMode mode, bool skipDuplicates) const {
    SortedViewReport rep;
    const fs::path root = fs::u8path(workspace_) / "Sorted";
    rep.root = root.u8string();
    std::error_code ec;
    fs::remove_all(root, ec);  // only ever our own folder inside the workspace (links/copies; originals stay put)
    std::set<std::string> used;
    for (const auto& [id, r] : records_) {
        if (!r.analysed || r.isContainer || r.hidden || !r.error.empty() || (skipDuplicates && !r.duplicateOf.empty())) continue;
        const fs::path dir = root / categoryLabel(r.category());
        fs::create_directories(dir, ec);
        const fs::path srcP = fs::u8path(r.path);
        fs::path dst = dir / srcP.filename();
        if (used.count(dst.u8string())) dst = dir / (srcP.stem().u8string() + "_" + id.substr(0, 6) + srcP.extension().u8string());
        used.insert(dst.u8string());
        ++rep.files;
        bool ok = false;
        if (mode == SortedViewMode::Hardlink) { fs::create_hard_link(srcP, dst, ec); ok = !ec; ec.clear(); }
        if (!ok && mode != SortedViewMode::Copy) { fs::create_symlink(fs::absolute(srcP), dst, ec); ok = !ec; ec.clear(); }
        if (ok) { ++rep.linked; continue; }
        fs::copy_file(srcP, dst, fs::copy_options::overwrite_existing, ec);
        if (ec) { ++rep.failed; ec.clear(); } else ++rep.copied;
    }
    return rep;
}

// ---- manual multi-select removal ----------------------------------------------------------------------------
RemoveReport Library::remove(const std::vector<std::string>& idsIn, RemoveMode mode) {
    RemoveReport rep;
    // Selecting a sample-CD track also selects everything sliced from it.
    std::set<std::string> ids(idsIn.begin(), idsIn.end());
    for (const auto& [id, r] : records_) if (!r.parentId.empty() && ids.count(r.parentId)) ids.insert(id);
    const fs::path ws = fs::weakly_canonical(fs::u8path(workspace_));
    const std::string batch = bridge::nowIso8601();
    std::string batchDir;
    for (char c : batch) batchDir.push_back(c == ':' ? '-' : c);
    const fs::path trash = ws / "Trash" / batchDir;
    json manifest = json::array();
    for (const std::string& id : ids) {
        auto it = records_.find(id);
        if (it == records_.end()) { ++rep.failed; continue; }
        SampleRecord& r = it->second;
        if (mode == RemoveMode::HideFromLibrary) {
            r.hidden = true;  // file untouched; stays out of banks, kits and rescans until unhidden
            ++rep.hidden;
            continue;
        }
        std::error_code ec;
        const fs::path src = fs::u8path(r.path);
        const bool generated = fs::weakly_canonical(src, ec).u8string().rfind(ws.u8string(), 0) == 0;
        if (!r.cueTrack || !r.parentId.empty()) {  // CUE tracks share one disc image: never move the image itself
            if (fs::exists(src, ec)) {
                // Move to the workspace Trash (undoable), keeping the original folder layout inside the batch.
                const fs::path rel = generated ? fs::u8path("_generated") / fs::relative(src, ws, ec)
                                               : fs::u8path(r.root).filename() / fs::u8path(r.relPath);
                const fs::path dst = trash / rel;
                fs::create_directories(dst.parent_path(), ec);
                fs::rename(src, dst, ec);
                if (ec) {  // cross-device: copy then remove
                    ec.clear();
                    fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
                    if (!ec) fs::remove(src, ec);
                }
                if (ec) { ++rep.failed; continue; }
                manifest.push_back({{"from", src.u8string()}, {"to", dst.u8string()}, {"record", recordToJson(r)}});
                ++rep.trashed;
            }
        } else {
            manifest.push_back({{"from", ""}, {"to", ""}, {"record", recordToJson(r)}});
        }
        records_.erase(it);
        ++rep.removed;
    }
    if (!manifest.empty()) {
        rep.batch = (trash / "trash.json").u8string();
        writeFileAtomic(rep.batch, bridge::dumpJson(manifest) + "\n");
    }
    return rep;
}

RemoveReport Library::restore(const std::string& batchManifest) {
    RemoveReport rep;
    const auto bytes = readFileBytes(batchManifest);
    const json m = json::parse(bytes.begin(), bytes.end());
    for (const json& e : m) {
        std::error_code ec;
        const std::string from = e.value("from", ""), to = e.value("to", "");
        if (!from.empty()) {
            if (fs::exists(fs::u8path(from), ec)) { ++rep.failed; continue; }  // never overwrite a file that came back
            fs::create_directories(fs::u8path(from).parent_path(), ec);
            fs::rename(fs::u8path(to), fs::u8path(from), ec);
            if (ec) { ++rep.failed; continue; }
        }
        SampleRecord r = recordFromJson(e["record"]);
        records_[r.id] = std::move(r);
        ++rep.restored;
    }
    return rep;
}

void Library::unhide(const std::vector<std::string>& ids) {
    for (const std::string& id : ids) { auto it = records_.find(id); if (it != records_.end()) it->second.hidden = false; }
}

void Library::setSliceManifest(const std::string& id, const std::string& slicePath) {
    auto it = records_.find(id);
    if (it == records_.end()) return;
    it->second.sliceManifests = {slicePath};
    it->second.sliceable = true;
}

std::vector<std::string> Library::selectDuplicates() const {
    std::vector<std::string> ids;
    for (const auto& [id, r] : records_) if (!r.duplicateOf.empty() && !r.hidden) ids.push_back(id);
    return ids;
}

std::vector<std::string> Library::select(const SelectionQuery& q) const {
    std::vector<std::string> ids;
    for (const auto& [id, r] : records_) {
        if (r.isContainer || (r.hidden && !q.includeHidden)) continue;
        if (q.category && (!r.analysed || r.category() != *q.category)) continue;
        if (q.maxConfidence < 1.f && r.cls.confidence > q.maxConfidence) continue;
        if (q.duplicatesOnly && r.duplicateOf.empty()) continue;
        if (!q.pathContains.empty() && r.path.find(q.pathContains) == std::string::npos) continue;
        if (q.minDurationSec > 0 && r.features.durationSec < q.minDurationSec) continue;
        if (q.maxDurationSec > 0 && r.features.durationSec > q.maxDurationSec) continue;
        ids.push_back(id);
    }
    return ids;
}

// ---- kits → ES2 / tracker -------------------------------------------------------------------------------------
std::vector<es2::Sample> kitToEs2Samples(const DrumKit& kit, const SampleLoader& load, const PrintOptions& optIn, int firstNumber) {
    std::vector<es2::Sample> out;
    PrintOptions opt = optIn;
    if (opt.layerPolicy == PrintOptions::LayerPolicy::Each) opt.layerPolicy = PrintOptions::LayerPolicy::Auto;
    std::string prefix;
    for (char c : kit.name) if (std::isalnum(static_cast<unsigned char>(c)) && prefix.size() < 3) prefix.push_back(char(std::toupper(static_cast<unsigned char>(c))));
    for (const Pad& p : kit.pads) {
        if (p.layers.empty()) continue;
        PrintReport rep;
        // Printing reads the sources and renders in memory: nothing in the library is written, moved or renamed.
        auto printed = printPad(p, load, opt, &rep);
        if (printed.empty()) continue;
        es2::Sample s;
        if (firstNumber) s.number = firstNumber + p.index;
        char nm[40];
        std::snprintf(nm, sizeof nm, "%s%02d %s", prefix.c_str(), p.index + 1, p.name.c_str());
        s.name = std::string(nm).substr(0, 16);
        Category c = Category::Other;
        s.category = categoryFromId(p.category, c) ? es2CategoryFor(c) : uint16_t(es2::User);
        s.audio = std::move(printed[0]);
        s.oneShot = p.oneShot;
        s.plus12dB = true;
        s.nativeRate = p.edit.bitcrush.enabled && p.edit.bitcrush.nativeRate && opt.allowNativeRate;
        s.alreadyQuantized = rep.crushed;
        s.quantizedBits = rep.bitDepth;
        out.push_back(std::move(s));
    }
    return out;
}

es2::Sample loopToEs2Sample(const AudioBuffer& source, const LoopAnalysis& L, const std::string& name) {
    es2::Sample s;
    s.name = name.substr(0, 16);
    s.category = es2::Loop;
    s.audio = source.region(L.master.start, L.master.end);
    s.oneShot = false;
    s.loopStartFrame = 0;
    s.plus12dB = true;
    s.beat = 0;
    s.sliceSteps = L.slices.size() > 32 ? 64 : L.slices.size() > 16 ? 32 : 16;
    for (const BreakSlice& b : L.slices) {
        if (s.slices.size() >= es2::kMaxSlices) break;
        es2::Slice sl;
        sl.start = uint32_t(b.region.start - L.master.start);
        sl.length = uint32_t(b.region.end - b.region.start);
        size_t peakAt = b.region.start;
        float pk = 0;
        for (const auto& ch : source.data)
            for (size_t i = b.region.start; i < b.region.end; ++i)
                if (std::fabs(ch[i]) > pk) { pk = std::fabs(ch[i]); peakAt = i; }
        sl.attackLength = uint32_t(peakAt - b.region.start + 1);
        s.slices.push_back(sl);
    }
    return s;
}

es2::ExportReport exportEs2(const std::string& path, std::vector<es2::Sample> samples, const es2::ExportOptions& opt,
                            const Library* library, const std::string& printCopiesDir) {
    // Guard: the export target must never be one of the user's samples (no displacement / overwrite).
    if (library) {
        std::error_code ec;
        const fs::path target = fs::weakly_canonical(fs::u8path(path), ec);
        for (const auto& [id, r] : library->records())
            if (fs::weakly_canonical(fs::u8path(r.path), ec) == target) throw Error("refusing to overwrite library sample " + r.path);
    }
    if (!printCopiesDir.empty()) {
        // Reference copies of exactly what went to the hardware, alongside (never instead of) the originals.
        WavEncodeOptions wo;
        for (const es2::Sample& s : samples) {
            std::string nm = bridge::slug(s.name);
            writeWavFile((fs::u8path(printCopiesDir) / (nm + ".wav")).u8string(), s.audio, wo);
        }
    }
    return es2::writeSampleAll(path, std::move(samples), opt);
}

bridge::MaxBank kitToMaxBank(const DrumKit& kit, const SampleLoader& load, const PrintOptions& optIn) {
    PrintOptions opt = optIn;
    if (opt.layerPolicy == PrintOptions::LayerPolicy::Each) opt.layerPolicy = PrintOptions::LayerPolicy::Auto;
    bridge::MaxBank b;
    b.name = kit.name;
    b.id = bridge::slug(kit.id.empty() ? kit.name : kit.id);
    b.kind = "drumkit";
    b.category = "Drum Kits";
    b.description = "48-pad bank printed by Max Sample";
    for (const Pad& p : kit.pads) {
        if (p.layers.empty()) continue;
        PrintReport rep;
        auto printed = printPad(p, load, opt, &rep);  // velocity layers are printed down to one sample per pad
        if (printed.empty()) continue;
        bridge::BankSample s;
        s.id = bridge::slug(kit.name).substr(0, 24) + "-pad" + std::to_string(p.index + 1);
        s.name = p.name.substr(0, bridge::kSlotNameChars);
        s.slot = p.index + 1;
        Category c = Category::Percussion;
        categoryFromId(p.category, c);
        s.category = bridge::trackerCategory(c);
        s.mode = p.oneShot ? "oneshot" : "loop";
        if (p.chokeGroup) s.choke = p.chokeGroup;
        s.tags = {"pad " + std::to_string(p.index + 1)};
        if (p.layers.size() > 1) s.tags.push_back(std::to_string(p.layers.size()) + " layers printed");
        s.buffer = std::make_shared<AudioBuffer>(std::move(printed[0]));
        s.requantized = rep.crushed;
        bridge::AudioInfo a;
        fillBakeInfo(a, p.edit.bitcrush, *s.buffer);
        const double baked = double(rep.preCrushGainDb) + double(rep.finalGainDb);
        if (std::fabs(baked) > 0.05) a.gainOffsetDb = std::round(baked * 10.0) / 10.0;
        if (!a.empty()) s.audio = a;
        b.samples.push_back(std::move(s));
    }
    hoistAudio(b);
    return b;
}

}  // namespace maxdesk
