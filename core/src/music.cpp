#include "maxdesk/music.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <numeric>
#include <set>
#include <sstream>
#ifndef MAXDESK_NO_THREADS
#include <thread>
#endif

#include "maxdesk/bridge.hpp"
#include "maxdesk/crawler.hpp"
#include "maxdesk/features.hpp"
#include "maxdesk/fft.hpp"
#include "maxdesk/onset.hpp"
#include "maxdesk/wav_io.hpp"

namespace fs = std::filesystem;
using json = nlohmann::ordered_json;

namespace maxdesk {

// =============================================================================================================
// Tags
// =============================================================================================================
namespace {

std::string trim(std::string s) {
    while (!s.empty() && (unsigned char)s.back() <= ' ') s.pop_back();
    size_t i = 0;
    while (i < s.size() && (unsigned char)s[i] <= ' ') ++i;
    return s.substr(i);
}

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower((unsigned char)c));
    return s;
}

void appendUtf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) out.push_back(char(cp));
    else if (cp < 0x800) { out.push_back(char(0xC0 | (cp >> 6))); out.push_back(char(0x80 | (cp & 0x3F))); }
    else if (cp < 0x10000) { out.push_back(char(0xE0 | (cp >> 12))); out.push_back(char(0x80 | ((cp >> 6) & 0x3F))); out.push_back(char(0x80 | (cp & 0x3F))); }
    else { out.push_back(char(0xF0 | (cp >> 18))); out.push_back(char(0x80 | ((cp >> 12) & 0x3F))); out.push_back(char(0x80 | ((cp >> 6) & 0x3F))); out.push_back(char(0x80 | (cp & 0x3F))); }
}

std::string latin1ToUtf8(const uint8_t* p, size_t n) {
    std::string out;
    for (size_t i = 0; i < n && p[i]; ++i) appendUtf8(out, p[i]);
    return out;
}

std::string utf16ToUtf8(const uint8_t* p, size_t n, bool bigEndian) {
    std::string out;
    if (n >= 2 && ((p[0] == 0xFF && p[1] == 0xFE) || (p[0] == 0xFE && p[1] == 0xFF))) { bigEndian = p[0] == 0xFE; p += 2; n -= 2; }
    for (size_t i = 0; i + 1 < n; i += 2) {
        uint32_t u = bigEndian ? (uint32_t(p[i]) << 8 | p[i + 1]) : (uint32_t(p[i + 1]) << 8 | p[i]);
        if (u == 0) break;
        if (u >= 0xD800 && u < 0xDC00 && i + 3 < n) {
            const uint32_t lo = bigEndian ? (uint32_t(p[i + 2]) << 8 | p[i + 3]) : (uint32_t(p[i + 3]) << 8 | p[i + 2]);
            u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
            i += 2;
        }
        appendUtf8(out, u);
    }
    return out;
}

/// ID3v2 text with its encoding byte.
std::string id3Text(const uint8_t* p, size_t n) {
    if (n == 0) return {};
    const uint8_t enc = p[0];
    ++p; --n;
    std::string s;
    if (enc == 1) s = utf16ToUtf8(p, n, false);
    else if (enc == 2) s = utf16ToUtf8(p, n, true);
    else if (enc == 3) { size_t k = 0; while (k < n && p[k]) ++k; s.assign((const char*)p, k); }
    else s = latin1ToUtf8(p, n);
    return trim(s);
}

/// Skips an encoded, NUL-terminated string (COMM description) and returns the offset after it.
size_t skipEncodedString(const uint8_t* p, size_t n, uint8_t enc) {
    size_t i = 0;
    if (enc == 1 || enc == 2) { while (i + 1 < n && (p[i] || p[i + 1])) i += 2; return std::min(n, i + 2); }
    while (i < n && p[i]) ++i;
    return std::min(n, i + 1);
}

const char* const kId3Genres[] = {
    "Blues", "Classic Rock", "Country", "Dance", "Disco", "Funk", "Grunge", "Hip-Hop", "Jazz", "Metal", "New Age", "Oldies",
    "Other", "Pop", "R&B", "Rap", "Reggae", "Rock", "Techno", "Industrial", "Alternative", "Ska", "Death Metal", "Pranks",
    "Soundtrack", "Euro-Techno", "Ambient", "Trip-Hop", "Vocal", "Jazz+Funk", "Fusion", "Trance", "Classical", "Instrumental",
    "Acid", "House", "Game", "Sound Clip", "Gospel", "Noise", "AlternRock", "Bass", "Soul", "Punk", "Space", "Meditative",
    "Instrumental Pop", "Instrumental Rock", "Ethnic", "Gothic", "Darkwave", "Techno-Industrial", "Electronic", "Pop-Folk",
    "Eurodance", "Dream", "Southern Rock", "Comedy", "Cult", "Gangsta", "Top 40", "Christian Rap", "Pop/Funk", "Jungle",
    "Native American", "Cabaret", "New Wave", "Psychadelic", "Rave", "Showtunes", "Trailer", "Lo-Fi", "Tribal", "Acid Punk",
    "Acid Jazz", "Polka", "Retro", "Musical", "Rock & Roll", "Hard Rock"};

std::string genreName(std::string g) {
    g = trim(g);
    // "(17)", "(17)Rock", "17"
    if (!g.empty() && (g[0] == '(' || std::isdigit((unsigned char)g[0]))) {
        size_t i = g[0] == '(' ? 1 : 0, j = i;
        while (j < g.size() && std::isdigit((unsigned char)g[j])) ++j;
        if (j > i && (g[0] != '(' || (j < g.size() && g[j] == ')'))) {
            const std::string rest = trim(g.substr(g[0] == '(' ? j + 1 : j));
            if (!rest.empty()) return rest;
            const int n = std::atoi(g.substr(i, j - i).c_str());
            if (n >= 0 && n < int(sizeof(kId3Genres) / sizeof(kId3Genres[0]))) return kId3Genres[n];
        }
    }
    return g;
}

int popmToStars(int v) { return v <= 0 ? 0 : v < 64 ? 1 : v < 128 ? 2 : v < 196 ? 3 : v < 255 ? 4 : 5; }

void applyField(TrackTags& t, const std::string& key, const std::string& value) {
    const std::string k = lower(key), v = trim(value);
    if (v.empty()) return;
    if (k == "title" || k == "tit2" || k == "tt2" || k == "inam" || k == "\xa9nam") t.title = v;
    else if (k == "artist" || k == "tpe1" || k == "tp1" || k == "iart" || k == "\xa9" "art") t.artist = v;
    else if (k == "album" || k == "talb" || k == "tal" || k == "iprd" || k == "\xa9" "alb") t.album = v;
    else if (k == "genre" || k == "tcon" || k == "tco" || k == "ignr" || k == "\xa9gen") t.genre = genreName(v);
    else if (k == "date" || k == "year" || k == "tyer" || k == "tye" || k == "tdrc" || k == "icrd" || k == "\xa9" "day") t.year = v.substr(0, 4);
    else if (k == "bpm" || k == "tempo" || k == "tbpm" || k == "tbp" || k == "tmpo") { const double b = std::atof(v.c_str()); if (b > 20 && b < 400) t.bpm = b; }
    else if (k == "initialkey" || k == "key" || k == "tkey" || k == "tke") t.key = v;
    else if (k == "comment" || k == "description" || k == "comm" || k == "icmt" || k == "\xa9" "cmt") t.comment = v;
    else if (k == "label" || k == "organization" || k == "publisher" || k == "tpub") t.label = v;
    else if (k == "remixer" || k == "mixartist" || k == "tpe4") t.remixer = v;
    else if (k == "composer" || k == "tcom" || k == "\xa9wrt") t.composer = v;
    else if (k == "tracknumber" || k == "trck" || k == "trk") t.trackNumber = std::atoi(v.c_str());
    else if (k == "rating") { const int r = std::atoi(v.c_str()); t.rating = r > 5 ? popmToStars(r * 255 / 100) : std::clamp(r, 0, 5); }
}

uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
uint32_t le32(const uint8_t* p) { return uint32_t(p[3]) << 24 | uint32_t(p[2]) << 16 | uint32_t(p[1]) << 8 | p[0]; }
uint32_t syncsafe(const uint8_t* p) { return uint32_t(p[0] & 0x7F) << 21 | uint32_t(p[1] & 0x7F) << 14 | uint32_t(p[2] & 0x7F) << 7 | (p[3] & 0x7F); }

/// Parses a whole ID3v2 tag (header included) from memory.
void parseId3v2(const uint8_t* d, size_t n, TrackTags& t) {
    if (n < 10 || std::memcmp(d, "ID3", 3) != 0) return;
    const int ver = d[3];
    const uint8_t flags = d[5];
    const size_t size = std::min<size_t>(syncsafe(d + 6), n - 10);
    std::vector<uint8_t> body(d + 10, d + 10 + size);
    if (flags & 0x80) {  // whole-tag unsynchronisation (v2.2 / v2.3): FF 00 → FF
        std::vector<uint8_t> u;
        u.reserve(body.size());
        for (size_t i = 0; i < body.size(); ++i) { u.push_back(body[i]); if (body[i] == 0xFF && i + 1 < body.size() && body[i + 1] == 0) ++i; }
        body.swap(u);
    }
    size_t pos = 0;
    if ((flags & 0x40) && ver >= 3 && body.size() >= 4) pos += (ver == 4 ? syncsafe(body.data()) : be32(body.data()) + 4);  // extended header
    const size_t idLen = ver == 2 ? 3 : 4, hdrLen = ver == 2 ? 6 : 10;
    while (pos + hdrLen <= body.size()) {
        const uint8_t* f = body.data() + pos;
        if (f[0] == 0) break;  // padding
        const std::string id((const char*)f, idLen);
        size_t fsz = ver == 2 ? (size_t(f[3]) << 16 | size_t(f[4]) << 8 | f[5]) : ver == 4 ? syncsafe(f + 4) : be32(f + 4);
        pos += hdrLen;
        if (fsz > body.size() - pos) break;
        const uint8_t* p = body.data() + pos;
        if (ver >= 3 && (f[9] & (ver == 4 ? 0x0C : 0xC0))) { pos += fsz; continue; }  // compressed / encrypted: skip
        if (id[0] == 'T' && id != "TXXX" && id != "TXX") applyField(t, id, id3Text(p, fsz));
        else if ((id == "TXXX" || id == "TXX") && fsz > 1) {
            const size_t off = skipEncodedString(p + 1, fsz - 1, p[0]);
            std::vector<uint8_t> desc(p, p + 1 + off);
            const std::string key = id3Text(desc.data(), desc.size());
            std::vector<uint8_t> val;
            val.push_back(p[0]);
            val.insert(val.end(), p + 1 + off, p + fsz);
            applyField(t, key, id3Text(val.data(), val.size()));
        } else if ((id == "COMM" || id == "COM") && fsz > 4) {
            const uint8_t enc = p[0];
            const size_t off = 4 + skipEncodedString(p + 4, fsz - 4, enc);
            std::vector<uint8_t> val;
            val.push_back(enc);
            val.insert(val.end(), p + std::min(off, fsz), p + fsz);
            if (t.comment.empty()) t.comment = id3Text(val.data(), val.size());
        } else if ((id == "POPM" || id == "POP") && fsz > 1) {
            size_t i = 0;
            while (i < fsz && p[i]) ++i;
            if (i + 1 < fsz && t.rating == 0) t.rating = popmToStars(p[i + 1]);
        }
        pos += fsz;
    }
}

void parseVorbisComments(const uint8_t* p, size_t n, TrackTags& t) {
    if (n < 8) return;
    size_t pos = 4 + le32(p);
    if (pos + 4 > n) return;
    const uint32_t count = le32(p + pos);
    pos += 4;
    for (uint32_t i = 0; i < count && pos + 4 <= n; ++i) {
        const uint32_t len = le32(p + pos);
        pos += 4;
        if (len > n - pos) break;
        const std::string kv((const char*)p + pos, len);
        pos += len;
        const auto eq = kv.find('=');
        if (eq != std::string::npos) applyField(t, kv.substr(0, eq), kv.substr(eq + 1));
    }
}

/// MP4 / M4A: walks moov > udta > meta > ilst.
void parseMp4(std::ifstream& f, uint64_t fileSize, TrackTags& t) {
    std::function<void(uint64_t, uint64_t, int)> walk = [&](uint64_t start, uint64_t end, int depth) {
        uint64_t pos = start;
        while (pos + 8 <= end && depth < 8) {
            uint8_t h[16];
            f.clear();
            f.seekg(std::streamoff(pos));
            f.read((char*)h, 8);
            if (f.gcount() < 8) return;
            uint64_t sz = be32(h);
            const std::string type((const char*)h + 4, 4);
            uint64_t hdr = 8;
            if (sz == 1) { f.read((char*)h + 8, 8); sz = (uint64_t(be32(h + 8)) << 32) | be32(h + 12); hdr = 16; }
            else if (sz == 0) sz = end - pos;
            if (sz < hdr || pos + sz > end) return;
            if (type == "moov" || type == "udta" || type == "ilst") walk(pos + hdr, pos + sz, depth + 1);
            else if (type == "meta") walk(pos + hdr + 4, pos + sz, depth + 1);
            else if (depth >= 3 && sz < (1u << 20)) {  // an ilst item: its 'data' (and '----' name / mean) children
                std::vector<uint8_t> item(size_t(sz - hdr));
                f.read((char*)item.data(), std::streamsize(item.size()));
                std::string name = type, value;
                size_t p = 0;
                while (p + 8 <= item.size()) {
                    const uint32_t csz = be32(item.data() + p);
                    if (csz < 8 || p + csz > item.size()) break;
                    const std::string ct((const char*)item.data() + p + 4, 4);
                    if (ct == "name" && csz > 12) name = std::string((const char*)item.data() + p + 12, csz - 12);
                    if (ct == "data" && csz > 16) {
                        const uint32_t dtype = be32(item.data() + p + 8) & 0xFFFFFF;
                        const uint8_t* dp = item.data() + p + 16;
                        const size_t dn = csz - 16;
                        if (dtype == 1) value.assign((const char*)dp, dn);
                        else if (dtype == 21 || dtype == 0) {
                            uint32_t v = 0;
                            for (size_t k = 0; k < std::min<size_t>(dn, 4); ++k) v = v << 8 | dp[k];
                            if (type == "gnre" && dn >= 2) { const int g = int((dp[0] << 8) | dp[1]) - 1; if (g >= 0 && g < 80) value = kId3Genres[g]; }
                            else if (type == "trkn" && dn >= 4) value = std::to_string((dp[2] << 8) | dp[3]);
                            else value = std::to_string(v);
                        }
                    }
                    p += csz;
                }
                if (type == "gnre") name = "genre";
                if (type == "trkn") name = "tracknumber";
                if (lower(name) == "initialkey" || lower(name) == "key") name = "initialkey";
                applyField(t, name, value);
            }
            pos += sz;
        }
    };
    walk(0, fileSize, 0);
}

}  // namespace

TrackTags readTrackTags(const std::string& path) {
    TrackTags t;
    try {
        std::ifstream f(fs::u8path(path), std::ios::binary);
        if (!f) return t;
        f.seekg(0, std::ios::end);
        const uint64_t fileSize = uint64_t(f.tellg());
        f.seekg(0);
        std::vector<uint8_t> head(size_t(std::min<uint64_t>(fileSize, 256 * 1024)));
        f.read((char*)head.data(), std::streamsize(head.size()));
        head.resize(size_t(f.gcount()));
        if (head.size() < 12) return t;
        const uint8_t* d = head.data();
        if (std::memcmp(d, "ID3", 3) == 0) {
            const size_t total = 10 + syncsafe(d + 6);
            if (total > head.size() && total < (64u << 20)) {  // big embedded artwork: read the whole tag
                head.resize(total);
                f.clear();
                f.seekg(0);
                f.read((char*)head.data(), std::streamsize(total));
                d = head.data();
            }
            parseId3v2(d, head.size(), t);
        } else if (std::memcmp(d, "fLaC", 4) == 0) {
            uint64_t pos = 4;
            for (int guard = 0; guard < 128; ++guard) {
                uint8_t bh[4];
                f.clear();
                f.seekg(std::streamoff(pos));
                f.read((char*)bh, 4);
                if (f.gcount() < 4) break;
                const bool last = bh[0] & 0x80;
                const int type = bh[0] & 0x7F;
                const uint32_t len = uint32_t(bh[1]) << 16 | uint32_t(bh[2]) << 8 | bh[3];
                if (type == 4 && len < (16u << 20)) {
                    std::vector<uint8_t> blk(len);
                    f.read((char*)blk.data(), len);
                    parseVorbisComments(blk.data(), blk.size(), t);
                }
                pos += 4 + len;
                if (last) break;
            }
        } else if (std::memcmp(d, "OggS", 4) == 0) {
            for (size_t i = 0; i + 7 < head.size(); ++i)
                if (head[i] == 3 && std::memcmp(d + i + 1, "vorbis", 6) == 0) { parseVorbisComments(d + i + 7, head.size() - i - 7, t); break; }
                else if (std::memcmp(d + i, "OpusTags", 8) == 0) { parseVorbisComments(d + i + 8, head.size() - i - 8, t); break; }
        } else if (std::memcmp(d + 4, "ftyp", 4) == 0) {
            parseMp4(f, fileSize, t);
        } else if ((std::memcmp(d, "RIFF", 4) == 0 && std::memcmp(d + 8, "WAVE", 4) == 0) || (std::memcmp(d, "FORM", 4) == 0)) {
            const bool riff = d[0] == 'R';
            uint64_t pos = 12;
            for (int guard = 0; guard < 256 && pos + 8 <= fileSize; ++guard) {
                uint8_t ch[8];
                f.clear();
                f.seekg(std::streamoff(pos));
                f.read((char*)ch, 8);
                if (f.gcount() < 8) break;
                const uint32_t len = riff ? le32(ch + 4) : be32(ch + 4);
                const std::string id((const char*)ch, 4);
                if ((id == "id3 " || id == "ID3 ") && len < (64u << 20)) {
                    std::vector<uint8_t> blk(len);
                    f.read((char*)blk.data(), len);
                    parseId3v2(blk.data(), blk.size(), t);
                } else if (riff && id == "LIST" && len > 4 && len < (1u << 20)) {
                    std::vector<uint8_t> blk(len);
                    f.read((char*)blk.data(), len);
                    if (std::memcmp(blk.data(), "INFO", 4) == 0) {
                        size_t p = 4;
                        while (p + 8 <= blk.size()) {
                            const std::string sid((const char*)blk.data() + p, 4);
                            const uint32_t sl = le32(blk.data() + p + 4);
                            if (p + 8 + sl > blk.size()) break;
                            std::string v((const char*)blk.data() + p + 8, sl);
                            v = v.c_str();
                            if (sid == "INAM" && t.title.empty()) t.title = trim(v);
                            else if (sid == "IART" && t.artist.empty()) t.artist = trim(v);
                            else if (sid == "IPRD" && t.album.empty()) t.album = trim(v);
                            else if (sid == "IGNR" && t.genre.empty()) t.genre = trim(v);
                            else if (sid == "ICRD" && t.year.empty()) t.year = trim(v).substr(0, 4);
                            else if (sid == "ICMT" && t.comment.empty()) t.comment = trim(v);
                            p += 8 + sl + (sl & 1);
                        }
                    }
                }
                pos += 8 + len + (len & 1);
            }
        }
        // ID3v1 at the very end (MP3s without v2, or as a fallback for missing fields).
        if (fileSize > 128 && (t.title.empty() || t.artist.empty())) {
            uint8_t v1[128];
            f.clear();
            f.seekg(std::streamoff(fileSize - 128));
            f.read((char*)v1, 128);
            if (f.gcount() == 128 && std::memcmp(v1, "TAG", 3) == 0) {
                auto field = [&](int off, int len) { return trim(latin1ToUtf8(v1 + off, size_t(len))); };
                if (t.title.empty()) t.title = field(3, 30);
                if (t.artist.empty()) t.artist = field(33, 30);
                if (t.album.empty()) t.album = field(63, 30);
                if (t.year.empty()) t.year = field(93, 4);
                if (t.genre.empty() && v1[127] < 80) t.genre = kId3Genres[v1[127]];
            }
        }
    } catch (...) {}
    // Vorbis / MP4 / RIFF INFO / "UTF-8" ID3 frames are copied as stored, and plenty of files lie about it.
    for (std::string* s : {&t.title, &t.artist, &t.album, &t.genre, &t.comment, &t.label, &t.remixer, &t.composer, &t.year, &t.key})
        *s = bridge::toUtf8(*s);
    return t;
}

// =============================================================================================================
// Keys
// =============================================================================================================
namespace {
const char* const kSharp[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
// Camelot numbers for major keys C..B (8B = C) and minor keys C..B (5A = Cm).
const int kCamelotMajor[] = {8, 3, 10, 5, 12, 7, 2, 9, 4, 11, 6, 1};
const int kCamelotMinor[] = {5, 12, 7, 2, 9, 4, 11, 6, 1, 8, 3, 10};
}  // namespace

std::string camelotKey(int key) {
    if (key < 0 || key > 23) return {};
    return key < 12 ? std::to_string(kCamelotMajor[key]) + "B" : std::to_string(kCamelotMinor[key - 12]) + "A";
}

std::string openKeyName(int key) { return key < 0 ? std::string() : keyName(key); }

int parseKey(const std::string& raw) {
    std::string s = trim(raw);
    if (s.empty()) return -1;
    // Camelot "8A" / "12B" / Open Key "1m" "1d"
    if (std::isdigit((unsigned char)s[0])) {
        size_t i = 0;
        while (i < s.size() && std::isdigit((unsigned char)s[i])) ++i;
        const int n = std::atoi(s.substr(0, i).c_str());
        if (n < 1 || n > 12 || i >= s.size()) return -1;
        const char c = char(std::toupper((unsigned char)s[i]));
        if (c == 'A' || c == 'B') {
            for (int k = 0; k < 12; ++k) if ((c == 'B' ? kCamelotMajor : kCamelotMinor)[k] == n) return c == 'B' ? k : 12 + k;
        }
        if (c == 'M' || c == 'D') {  // Open Key: 1d = C major (8B), offset 7 from Camelot
            const int cam = (n + 6) % 12 + 1;
            for (int k = 0; k < 12; ++k) if ((c == 'D' ? kCamelotMajor : kCamelotMinor)[k] == cam) return c == 'D' ? k : 12 + k;
        }
        return -1;
    }
    const char root = char(std::toupper((unsigned char)s[0]));
    const char* names = "C D EF G A B";
    const char* at = std::strchr(names, root);
    if (!at || root == ' ') return -1;
    int pc = int(at - names);
    size_t i = 1;
    if (i < s.size() && (s[i] == '#' || s[i] == 's')) { ++pc; ++i; }
    else if (i < s.size() && s[i] == 'b') { --pc; ++i; }
    else if (s.compare(i, 3, "\xe2\x99\xaf") == 0) { ++pc; i += 3; }
    else if (s.compare(i, 3, "\xe2\x99\xad") == 0) { --pc; i += 3; }
    pc = (pc + 12) % 12;
    const std::string rest = lower(trim(s.substr(i)));
    const bool minor = rest.rfind("m", 0) == 0 && rest.rfind("maj", 0) != 0;
    return minor ? 12 + pc : pc;
}

std::vector<int> compatibleKeys(int key) {
    if (key < 0) return {};
    std::vector<int> out{key};
    const std::string c = camelotKey(key);
    const int n = std::atoi(c.c_str());
    const bool minor = key >= 12;
    for (int d : {-1, 1}) {
        const int m = (n - 1 + d + 12) % 12 + 1;
        out.push_back(parseKey(std::to_string(m) + (minor ? "A" : "B")));
    }
    out.push_back(parseKey(std::to_string(n) + (minor ? "B" : "A")));  // relative major / minor
    return out;
}

// =============================================================================================================
// Analysis
// =============================================================================================================
namespace {
constexpr float kMajorProfile[12] = {6.35f, 2.23f, 3.48f, 2.33f, 4.38f, 4.09f, 2.52f, 5.19f, 2.39f, 3.66f, 2.29f, 2.88f};
constexpr float kMinorProfile[12] = {6.33f, 2.68f, 3.52f, 5.38f, 2.60f, 3.53f, 2.54f, 4.75f, 3.98f, 2.69f, 3.34f, 3.17f};

float correlation(const double* a, const float* b, int n) {
    double ma = 0, mb = 0;
    for (int i = 0; i < n; ++i) { ma += a[i]; mb += b[i]; }
    ma /= n; mb /= n;
    double num = 0, da = 0, db = 0;
    for (int i = 0; i < n; ++i) { num += (a[i] - ma) * (b[i] - mb); da += (a[i] - ma) * (a[i] - ma); db += (b[i] - mb) * (b[i] - mb); }
    return da > 0 && db > 0 ? float(num / std::sqrt(da * db)) : 0.f;
}

/// Mono, box-filtered and decimated to about `target` Hz.
std::vector<float> monoDecimated(const AudioBuffer& b, double target, double& outRate) {
    const int k = std::max(1, int(std::lround(b.sampleRate / target)));
    outRate = b.sampleRate / k;
    const size_t n = b.frames() / size_t(k);
    std::vector<float> out(n);
    const int ch = b.channels();
    for (size_t i = 0; i < n; ++i) {
        double acc = 0;
        for (int c = 0; c < ch; ++c) {
            const float* p = b.data[size_t(c)].data() + i * size_t(k);
            for (int j = 0; j < k; ++j) acc += p[j];
        }
        out[i] = float(acc / double(k * ch));
    }
    return out;
}

/// |Σ novelty · e^{iθ}| for a beat period (frames): how strongly the novelty pulses at this tempo, and its phase.
std::complex<double> beatSpectrum(const std::vector<float>& nov, double period) {
    std::complex<double> acc = 0;
    const double w = 2.0 * M_PI / period;
    for (size_t i = 0; i < nov.size(); ++i) acc += double(nov[i]) * std::polar(1.0, w * double(i));
    return acc;
}
}  // namespace

void computePeaks(const AudioBuffer& b, size_t start, size_t end, int points, std::vector<float>& mins, std::vector<float>& maxs) {
    mins.assign(size_t(std::max(0, points)), 0.f);
    maxs.assign(size_t(std::max(0, points)), 0.f);
    end = std::min(end, b.frames());
    if (points <= 0 || end <= start || b.channels() == 0) return;
    const double per = double(end - start) / points;
    const int ch = b.channels();
    for (int p = 0; p < points; ++p) {
        const size_t a = start + size_t(p * per), z = std::max(a + 1, std::min(end, start + size_t((p + 1) * per)));
        float lo = 0, hi = 0;
        const size_t stride = std::max<size_t>(1, (z - a) / 512);  // long spans are sampled, not scanned
        for (size_t i = a; i < z; i += stride) {
            float v = 0;
            for (int c = 0; c < ch; ++c) v += b.data[size_t(c)][i];
            v /= float(ch);
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
        mins[size_t(p)] = lo;
        maxs[size_t(p)] = hi;
    }
}

TrackAnalysis analyseTrack(const AudioBuffer& b, double bpmMin, double bpmMax) {
    TrackAnalysis a;
    a.durationSec = b.durationSec();
    if (b.frames() < 2048 || b.sampleRate <= 0) return a;
    double sr = 0;
    const std::vector<float> x = monoDecimated(b, 11025.0, sr);

    // ---- overview: low / mid / high peaks per point (one-pole splits at ~200 Hz and ~2.5 kHz) ----
    {
        a.overview.assign(size_t(kOverviewPoints) * 3, 0);
        const double c1 = 1.0 - std::exp(-2.0 * M_PI * 200.0 / sr), c2 = 1.0 - std::exp(-2.0 * M_PI * 2500.0 / sr);
        double l1 = 0, l2 = 0;
        std::vector<float> lo(kOverviewPoints), mid(kOverviewPoints), hi(kOverviewPoints);
        const double per = double(x.size()) / kOverviewPoints;
        float gmax = 1e-9f;
        for (size_t i = 0; i < x.size(); ++i) {
            l1 += c1 * (x[i] - l1);
            l2 += c2 * (x[i] - l2);
            const int p = std::min(kOverviewPoints - 1, int(double(i) / per));
            lo[size_t(p)] = std::max(lo[size_t(p)], float(std::fabs(l1)));
            mid[size_t(p)] = std::max(mid[size_t(p)], float(std::fabs(l2 - l1)));
            hi[size_t(p)] = std::max(hi[size_t(p)], float(std::fabs(x[i] - l2)));
            gmax = std::max(gmax, std::fabs(x[i]));
        }
        for (int p = 0; p < kOverviewPoints; ++p) {
            a.overview[size_t(p) * 3 + 0] = uint8_t(std::clamp(lo[size_t(p)] / gmax * 255.f, 0.f, 255.f));
            a.overview[size_t(p) * 3 + 1] = uint8_t(std::clamp(mid[size_t(p)] / gmax * 255.f, 0.f, 255.f));
            a.overview[size_t(p) * 3 + 2] = uint8_t(std::clamp(hi[size_t(p)] / gmax * 255.f, 0.f, 255.f));
        }
    }

    // ---- loudness (RMS of the louder half of 0.4 s blocks) ----
    {
        const size_t blk = size_t(sr * 0.4);
        std::vector<double> e;
        for (size_t s = 0; s + blk <= x.size(); s += blk) {
            double acc = 0;
            for (size_t i = s; i < s + blk; ++i) acc += double(x[i]) * x[i];
            e.push_back(acc / double(blk));
        }
        if (!e.empty()) {
            std::sort(e.begin(), e.end());
            const double m = std::accumulate(e.begin() + long(e.size() / 2), e.end(), 0.0) / double(e.size() - e.size() / 2);
            a.loudnessDb = m > 1e-12 ? float(10.0 * std::log10(m)) : -240.f;
        }
    }

    // ---- tempo + beat grid ----
    OnsetOptions oo;
    oo.fftSize = 1024;
    oo.hop = 128;
    const OnsetResult on = detectOnsets(x, sr, oo);
    const auto& nov = on.novelty;
    const double fr = on.frameRate;
    if (nov.size() > 64 && fr > 0) {
        // Coarse: autocorrelation over (at most) the middle 3 minutes, where the groove is steady.
        const size_t span = std::min(nov.size(), size_t(fr * 180.0));
        const size_t off = (nov.size() - span) / 2;
        const std::vector<float> mid(nov.begin() + long(off), nov.begin() + long(off + span));
        TempoEstimate te = estimateTempo(mid, fr, double(span) / fr, bpmMin, bpmMax);
        double bpm = te.bpm;
        if (bpm > 0) {
            // Fine: the beat spectrum over the whole track sharpens to ±0.01 BPM on long material.
            double best = bpm, bestMag = -1;
            // The autocorrelation works in whole novelty frames (~1 BPM steps at 170), so search ±3 %: coarse to 0.1,
            // then 0.01 around the best.
            auto magAt = [&](double c) { return std::abs(beatSpectrum(nov, 60.0 * fr / c)); };
            for (double c = bpm * 0.97; c <= bpm * 1.03; c += 0.1) {
                const double mag = magAt(c);
                if (mag > bestMag) { bestMag = mag; best = c; }
            }
            for (double c = best - 0.12, top = best + 0.12; c <= top; c += 0.01) {
                const double mag = magAt(c);
                if (mag > bestMag) { bestMag = mag; best = c; }
            }
            bpm = best;
            // Octave check: kicks / snares on every beat of a fast track (drum & bass, jungle) cancel out in the beat
            // spectrum at half tempo, so a strong double-tempo line means the autocorrelation locked onto half.
            if (bpm * 2 <= bpmMax + 0.5) {
                double best2 = bpm * 2, mag2 = -1;
                for (double c = bpm * 2 - 0.3; c <= bpm * 2 + 0.3; c += 0.01) {
                    const double m = std::abs(beatSpectrum(nov, 60.0 * fr / c));
                    if (m > mag2) { mag2 = m; best2 = c; }
                }
                if (mag2 > 0.8 * bestMag) bpm = best2;
            }
            if (std::fabs(bpm - std::round(bpm)) < 0.035) bpm = std::round(bpm);  // most club tracks sit on a whole BPM
            while (bpm < bpmMin) bpm *= 2;
            while (bpm > bpmMax) bpm /= 2;
            a.bpm = bpm;
            a.bpmConfidence = te.confidence;
            // Beat phase from the beat spectrum; then the downbeat = the beat of the bar with the most low end (kick).
            const double period = 60.0 * fr / bpm;
            const double phase = std::arg(beatSpectrum(nov, period));
            double first = std::fmod((phase < 0 ? phase + 2 * M_PI : phase) / (2 * M_PI) * period, period);
            // The flux rises a little before each attack, so fit the grid to a sharp attack function instead:
            // positive log-energy steps in ~3 ms blocks. DJ grids sit on the kick, not on the hats: the low band
            // (< 200 Hz) leads the score, the full band breaks ties (and carries tracks without a kick). The search
            // covers a whole beat, so an off-beat coarse phase (loud hats) can't trap it.
            {
                const size_t B = 32;
                const size_t nb = x.size() / B;
                std::vector<float> dFull(nb, 0.f), dLow(nb, 0.f);
                double prevF = -30, prevL = -30, lp = 0;
                const double c = 1.0 - std::exp(-2.0 * M_PI * 200.0 / sr);
                double lowTotal = 0, fullTotal = 0;
                for (size_t j = 0; j < nb; ++j) {
                    double e = 0, el = 0;
                    for (size_t i = j * B; i < (j + 1) * B; ++i) {
                        lp += c * (x[i] - lp);
                        e += double(x[i]) * x[i];
                        el += lp * lp;
                    }
                    const double le = std::log10(e / B + 1e-10), ll = std::log10(el / B + 1e-10);
                    dFull[j] = float(std::max(0.0, le - prevF));
                    dLow[j] = float(std::max(0.0, ll - prevL) * std::min(1.0, el / (e + 1e-12) * 4.0));
                    prevF = le;
                    prevL = ll;
                    lowTotal += el;
                    fullTotal += e;
                }
                const double lowW = lowTotal > 0.02 * fullTotal ? 1.0 : 0.0;
                const double bps = sr / double(B);                // blocks per second
                const double perB = 60.0 / bpm * bps, firstB = first / fr * bps;
                double bestOff = 0, bestScore = -1;
                for (double o = -0.5 * perB; o < 0.5 * perB; o += 0.5) {
                    double score = 0;
                    for (double p = firstB + o; p < double(nb); p += perB) {
                        if (p < 1) continue;
                        const size_t j = size_t(p + 0.5);
                        if (j >= nb) break;  // the last beat can round past the end (read past the buffer before 0.5)
                        const size_t j1 = j + 1 < nb ? j + 1 : j;
                        score += lowW * (dLow[j] + 0.5 * dLow[j1]) + 0.25 * (dFull[j] + 0.5 * dFull[j1]);
                    }
                    if (score > bestScore) { bestScore = score; bestOff = o; }
                }
                first = (firstB + bestOff) / bps * fr;
                while (first < 0) first += period;
            }
            // Low-band energy per novelty frame.
            std::vector<float> low(nov.size(), 0.f);
            {
                const double c = 1.0 - std::exp(-2.0 * M_PI * 150.0 / sr);
                double l = 0;
                for (size_t i = 0; i < x.size(); ++i) {
                    l += c * (x[i] - l);
                    const size_t fi = i / on.hop;
                    if (fi < low.size()) low[fi] += float(l * l);
                }
            }
            // Downbeat: the beat of the bar whose first 90 ms carry the most low end (the accented kick).
            const int win = std::max(1, int(0.09 * fr));
            double bestSum = -1;
            int bestK = 0;
            for (int k = 0; k < 4; ++k) {
                double sum = 0;
                for (double p = first + k * period; p < double(low.size()); p += 4 * period)
                    for (int w = 0; w < win && size_t(p) + size_t(w) < low.size(); ++w) sum += low[size_t(p) + size_t(w)];
                if (sum > bestSum) { bestSum = sum; bestK = k; }
            }
            double downbeat = first + bestK * period;
            while (downbeat - 4 * period >= 0) downbeat -= 4 * period;
            a.firstBeatSec = downbeat / fr;
        }
    }

    // ---- key: chroma over the whole track ----
    {
        const size_t N = 8192;
        if (x.size() > N) {
            const Fft fft(N);
            std::vector<float> mags;
            double chroma[12] = {0};
            const double binHz = sr / double(N);
            // Per-bin median over time keeps what sustains (chords, bass lines) and drops drums, which come and go.
            const size_t k0 = size_t(65.0 / binHz), k1 = std::min(N / 2, size_t(2000.0 / binHz));
            const size_t hop = std::max(N / 2, size_t(sr * 0.25));
            std::vector<std::vector<float>> frames;
            for (size_t s = 0; s + N <= x.size() && frames.size() < 2400; s += hop) {
                fft.magnitudes(x.data() + s, mags);
                frames.emplace_back(mags.begin() + long(k0), mags.begin() + long(k1));
            }
            std::vector<float> med(k1 - k0, 0.f), col(frames.size());
            for (size_t k = 0; k < med.size(); ++k) {
                for (size_t f = 0; f < frames.size(); ++f) col[f] = frames[f][k];
                std::nth_element(col.begin(), col.begin() + long(col.size() / 2), col.end());
                med[k] = col.empty() ? 0.f : col[col.size() / 2];
            }
            for (size_t k = 1; k + 1 < med.size(); ++k) {
                if (med[k] <= med[k - 1] || med[k] < med[k + 1]) continue;  // spectral peaks only
                const double hz = double(k + k0) * binHz;
                const int pc = ((int(std::lround(12.0 * std::log2(hz / 440.0))) + 69) % 12 + 12) % 12;
                chroma[pc] += med[k];
            }
            float best = -2, second = -2;
            for (int k = 0; k < 24; ++k) {
                float prof[12];
                for (int i = 0; i < 12; ++i) prof[i] = (k < 12 ? kMajorProfile : kMinorProfile)[(i - (k % 12) + 12) % 12];
                const float r = correlation(chroma, prof, 12);
                if (r > best) { second = best; best = r; a.key = k; } else if (r > second) second = r;
            }
            a.keyConfidence = std::clamp(best, 0.f, 1.f) * std::clamp((best - second) * 5.f, 0.f, 1.f);
        }
    }
    return a;
}

// =============================================================================================================
// Records
// =============================================================================================================
std::string TrackRecord::title() const {
    if (!tags.title.empty()) return tags.title;
    return fs::u8path(path).stem().u8string();
}

int TrackRecord::key() const {
    if (userKey) return *userKey;
    if (analysis.key >= 0) return analysis.key;
    return parseKey(tags.key);
}

bool SmartRules::empty() const {
    return genreContains.empty() && artistContains.empty() && textContains.empty() && myTag.empty() && bpmMin <= 0 && bpmMax <= 0 &&
           key < 0 && yearMin <= 0 && yearMax <= 0 && minRating <= 0 && colour.empty() && addedWithinDays <= 0;
}

namespace {
int64_t nowSec() { return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }

json tagsToJson(const TrackTags& t) {
    json j = json::object();
    auto put = [&](const char* k, const std::string& v) { if (!v.empty()) j[k] = v; };
    put("title", t.title); put("artist", t.artist); put("album", t.album); put("genre", t.genre); put("comment", t.comment);
    put("label", t.label); put("remixer", t.remixer); put("composer", t.composer); put("year", t.year); put("key", t.key);
    if (t.bpm > 0) j["bpm"] = t.bpm;
    if (t.rating) j["rating"] = t.rating;
    if (t.trackNumber) j["track"] = t.trackNumber;
    return j;
}
TrackTags tagsFromJson(const json& j) {
    TrackTags t;
    t.title = j.value("title", ""); t.artist = j.value("artist", ""); t.album = j.value("album", ""); t.genre = j.value("genre", "");
    t.comment = j.value("comment", ""); t.label = j.value("label", ""); t.remixer = j.value("remixer", ""); t.composer = j.value("composer", "");
    t.year = j.value("year", ""); t.key = j.value("key", ""); t.bpm = j.value("bpm", 0.0); t.rating = j.value("rating", 0);
    t.trackNumber = j.value("track", 0);
    return t;
}

std::string toHex(const std::vector<uint8_t>& v) {
    static const char* h = "0123456789abcdef";
    std::string s;
    s.reserve(v.size() * 2);
    for (uint8_t b : v) { s.push_back(h[b >> 4]); s.push_back(h[b & 15]); }
    return s;
}
std::vector<uint8_t> fromHex(const std::string& s) {
    std::vector<uint8_t> v(s.size() / 2);
    auto nib = [](char c) { return c >= 'a' ? c - 'a' + 10 : c >= 'A' ? c - 'A' + 10 : c - '0'; };
    for (size_t i = 0; i < v.size(); ++i) v[i] = uint8_t(nib(s[i * 2]) << 4 | nib(s[i * 2 + 1]));
    return v;
}

json recordToJson(const TrackRecord& r) {
    json j{{"id", r.id}, {"path", r.path}, {"root", r.root}, {"relPath", r.relPath}, {"ext", r.ext}, {"size", r.size}, {"mtime", r.mtimeToken}};
    j["tags"] = tagsToJson(r.tags);
    j["analysed"] = r.analysed;
    if (!r.error.empty()) j["error"] = r.error;
    const auto& a = r.analysis;
    j["analysis"] = json{{"bpm", a.bpm}, {"bpmConf", a.bpmConfidence}, {"firstBeat", a.firstBeatSec}, {"key", a.key}, {"keyConf", a.keyConfidence},
                         {"loudness", a.loudnessDb}, {"duration", a.durationSec}, {"overview", toHex(a.overview)}};
    j["sampleRate"] = r.sampleRate;
    j["channels"] = r.channels;
    if (r.userBpm) j["userBpm"] = *r.userBpm;
    if (r.userKey) j["userKey"] = *r.userKey;
    if (r.userFirstBeat) j["userFirstBeat"] = *r.userFirstBeat;
    if (!r.userGenre.empty()) j["userGenre"] = r.userGenre;
    if (r.rating >= 0) j["rating"] = r.rating;
    if (!r.colour.empty()) j["colour"] = r.colour;
    if (!r.myTags.empty()) j["myTags"] = r.myTags;
    j["addedAt"] = r.addedAt;
    if (r.lastPlayed) j["lastPlayed"] = r.lastPlayed;
    if (r.playCount) j["playCount"] = r.playCount;
    if (r.hidden) j["hidden"] = true;
    if (r.manual) j["manual"] = true;
    if (std::any_of(r.hotCues.begin(), r.hotCues.end(), [](double c) { return c >= 0; })) j["hotCues"] = r.hotCues;
    if (r.cuePoint >= 0) j["cuePoint"] = r.cuePoint;
    return j;
}

TrackRecord recordFromJson(const json& j) {
    TrackRecord r;
    r.id = j.value("id", ""); r.path = j.value("path", ""); r.root = j.value("root", ""); r.relPath = j.value("relPath", "");
    r.ext = j.value("ext", ""); r.size = j.value("size", uint64_t(0)); r.mtimeToken = j.value("mtime", int64_t(0));
    if (j.contains("tags")) r.tags = tagsFromJson(j["tags"]);
    r.analysed = j.value("analysed", false);
    r.error = j.value("error", "");
    if (j.contains("analysis")) {
        const auto& a = j["analysis"];
        r.analysis.bpm = a.value("bpm", 0.0); r.analysis.bpmConfidence = a.value("bpmConf", 0.f);
        r.analysis.firstBeatSec = a.value("firstBeat", 0.0); r.analysis.key = a.value("key", -1); r.analysis.keyConfidence = a.value("keyConf", 0.f);
        r.analysis.loudnessDb = a.value("loudness", -240.f); r.analysis.durationSec = a.value("duration", 0.0);
        r.analysis.overview = fromHex(a.value("overview", ""));
    }
    r.sampleRate = j.value("sampleRate", 0.0);
    r.channels = j.value("channels", 0);
    if (j.contains("userBpm")) r.userBpm = j["userBpm"].get<double>();
    if (j.contains("userKey")) r.userKey = j["userKey"].get<int>();
    if (j.contains("userFirstBeat")) r.userFirstBeat = j["userFirstBeat"].get<double>();
    r.userGenre = j.value("userGenre", "");
    r.rating = j.value("rating", -1);
    r.colour = j.value("colour", "");
    r.myTags = j.value("myTags", std::vector<std::string>{});
    r.addedAt = j.value("addedAt", int64_t(0));
    r.lastPlayed = j.value("lastPlayed", int64_t(0));
    r.playCount = j.value("playCount", 0);
    r.hidden = j.value("hidden", false);
    r.manual = j.value("manual", false);
    if (auto it = j.find("hotCues"); it != j.end() && it->is_array())
        for (size_t i = 0; i < r.hotCues.size() && i < it->size(); ++i) r.hotCues[i] = (*it)[i].is_number() ? (*it)[i].get<double>() : -1.0;
    r.cuePoint = j.value("cuePoint", -1.0);
    return r;
}

json rulesToJson(const SmartRules& s) {
    return json{{"any", s.matchAny}, {"genre", s.genreContains}, {"artist", s.artistContains}, {"text", s.textContains}, {"myTag", s.myTag},
                {"bpmMin", s.bpmMin}, {"bpmMax", s.bpmMax}, {"key", s.key}, {"harmonic", s.harmonic}, {"yearMin", s.yearMin},
                {"yearMax", s.yearMax}, {"minRating", s.minRating}, {"colour", s.colour}, {"addedWithinDays", s.addedWithinDays}, {"limit", s.limit}};
}
SmartRules rulesFromJson(const json& j) {
    SmartRules s;
    s.matchAny = j.value("any", false); s.genreContains = j.value("genre", ""); s.artistContains = j.value("artist", "");
    s.textContains = j.value("text", ""); s.myTag = j.value("myTag", ""); s.bpmMin = j.value("bpmMin", 0.0); s.bpmMax = j.value("bpmMax", 0.0);
    s.key = j.value("key", -1); s.harmonic = j.value("harmonic", false); s.yearMin = j.value("yearMin", 0); s.yearMax = j.value("yearMax", 0);
    s.minRating = j.value("minRating", 0); s.colour = j.value("colour", ""); s.addedWithinDays = j.value("addedWithinDays", 0); s.limit = j.value("limit", 0);
    return s;
}

std::string extLower(const fs::path& p) { return lower(p.extension().u8string()); }
}  // namespace

MusicLibrary::MusicLibrary(std::string workspaceDir) : workspace_(std::move(workspaceDir)) {}

std::string MusicLibrary::indexPath() const { return (fs::u8path(workspace_) / "music.json").u8string(); }

void MusicLibrary::load() {
    std::error_code ec;
    records_.clear();
    playlists_.clear();
    json j;
    bool found = false;
    // The index, or (if it's missing or unreadable) the copy kept by the previous save.
    for (const std::string& path : {indexPath(), indexPath() + ".bak"}) {
        if (!fs::exists(fs::u8path(path), ec)) continue;
        try {
            const auto bytes = readFileBytes(path);
            j = json::parse(bytes.begin(), bytes.end());
            found = true;
            break;
        } catch (...) {
            fs::copy_file(fs::u8path(path), fs::u8path(path + ".broken"), fs::copy_options::overwrite_existing, ec);
        }
    }
    if (!found) return;
    bridge::denullArrays(j);
    try { roots = j.value("roots", std::vector<std::string>{}); } catch (...) {}
    try { nextId_ = j.value("nextId", uint64_t(1)); } catch (...) {}
    for (const json& r : j.value("tracks", json::array())) {
        try {
            TrackRecord rec = recordFromJson(r);
            if (!rec.id.empty()) records_[rec.id] = std::move(rec);
        } catch (...) {}  // one odd track doesn't cost the whole pool
    }
    for (const json& p : j.value("playlists", json::array())) {
        Playlist pl;
        pl.id = p.value("id", "");
        pl.name = p.value("name", "");
        pl.parent = p.value("parent", "");
        const std::string k = p.value("kind", "playlist");
        pl.kind = k == "folder" ? Playlist::Kind::Folder : k == "smart" ? Playlist::Kind::Smart : Playlist::Kind::Playlist;
        pl.items = p.value("items", std::vector<std::string>{});
        if (p.contains("rules")) pl.rules = rulesFromJson(p["rules"]);
        if (!pl.id.empty()) playlists_.push_back(std::move(pl));
    }
}

void MusicLibrary::save() const {
    json j{{"format", "maxsample-music"}, {"version", 1}, {"savedAt", bridge::nowIso8601()}, {"roots", roots}, {"nextId", nextId_}};
    json arr = json::array();
    for (const auto& [id, r] : records_) arr.push_back(recordToJson(r));
    j["tracks"] = arr;
    json pls = json::array();
    for (const auto& p : playlists_) {
        json o{{"id", p.id}, {"name", p.name}, {"parent", p.parent},
               {"kind", p.kind == Playlist::Kind::Folder ? "folder" : p.kind == Playlist::Kind::Smart ? "smart" : "playlist"}};
        if (p.kind == Playlist::Kind::Playlist) o["items"] = p.items;
        if (p.kind == Playlist::Kind::Smart) o["rules"] = rulesToJson(p.rules);
        pls.push_back(o);
    }
    j["playlists"] = pls;
    fs::create_directories(fs::u8path(workspace_));
    const std::string text = bridge::dumpJson(std::move(j)) + "\n";
    std::error_code ec;
    if (fs::exists(fs::u8path(indexPath()), ec))
        fs::copy_file(fs::u8path(indexPath()), fs::u8path(indexPath() + ".bak"), fs::copy_options::overwrite_existing, ec);
    writeFileAtomic(indexPath(), text);
}

const TrackRecord* MusicLibrary::find(const std::string& idOrPath) const {
    auto it = records_.find(idOrPath);
    if (it != records_.end()) return &it->second;
    for (const auto& [id, r] : records_) if (r.path == idOrPath) return &r;
    return nullptr;
}

TrackRecord* MusicLibrary::edit(const std::string& id) {
    auto it = records_.find(id);
    return it == records_.end() ? nullptr : &it->second;
}

void MusicLibrary::touchPlayed(const std::string& id) {
    if (auto* r = edit(id)) { r->lastPlayed = nowSec(); ++r->playCount; }
}

void MusicLibrary::scaleBpm(const std::vector<std::string>& ids, double factor) {
    for (const auto& id : ids)
        if (auto* r = edit(id); r && r->bpm() > 0) r->userBpm = std::round(r->bpm() * factor * 100.0) / 100.0;
}

void MusicLibrary::analyseRecord(TrackRecord& r, const MusicScanOptions& opt) {
    r.tags = readTrackTags(r.path);
    if (!opt.analyse) return;
    try {
        AudioFileInfo info;
        const AudioBuffer b = readAudioFile(r.path, &info);
        r.sampleRate = b.sampleRate;
        r.channels = b.channels();
        r.analysis = analyseTrack(b, opt.bpmMin, opt.bpmMax);
        r.analysed = true;
        r.error.clear();
    } catch (const std::exception& e) {
        r.analysed = false;
        r.error = e.what();
    }
}

namespace {
template <typename F>
void parallelFor(size_t n, unsigned threads, F&& f) {
#ifndef MAXDESK_NO_THREADS
    if (threads <= 1 || n < 2) { for (size_t i = 0; i < n; ++i) f(i); return; }
    std::atomic<size_t> next{0};
    std::vector<std::thread> pool;
    for (unsigned t = 0; t < threads; ++t)
        pool.emplace_back([&] { for (size_t i; (i = next.fetch_add(1)) < n;) f(i); });
    for (auto& t : pool) t.join();
#else
    (void)threads;
    for (size_t i = 0; i < n; ++i) f(i);
#endif
}
unsigned threadCount(unsigned want) {
#ifndef MAXDESK_NO_THREADS
    if (want) return want;
    return std::max(1u, std::min(4u, std::thread::hardware_concurrency()));
#else
    (void)want;
    return 1;
#endif
}
}  // namespace

MusicScanReport MusicLibrary::scan(const MusicScanOptions& opt, const std::function<void(const MusicScanProgress&)>& progress,
                                   const std::atomic<bool>* cancel) {
    const auto t0 = std::chrono::steady_clock::now();
    MusicScanReport rep;
    CrawlOptions co;
    co.extensions = opt.extensions;
    co.skipHidden = opt.skipHidden;
    co.followSymlinks = opt.followSymlinks;
    co.excludeDirs.push_back(workspace_);
    std::vector<FileRecord> files;
    const CrawlStats cs = Crawler(co).crawl(roots, [&](const FileRecord& f) { files.push_back(f); }, cancel);
    rep.log = cs.log;
    if (cs.cancelled) return rep;  // nothing changes

    std::map<std::string, TrackRecord> next;
    std::vector<std::string> todo;
    for (const auto& f : files) {
        const std::string id = hex64(fnv1a64(f.path.data(), f.path.size()));
        auto it = records_.find(id);
        TrackRecord r;
        if (it != records_.end()) {
            r = it->second;
            if (r.size == f.size && r.mtimeToken == f.mtimeToken && r.analysed && !opt.reanalyseAll) { ++rep.unchanged; next[id] = std::move(r); continue; }
            ++rep.updated;
        } else {
            r.id = id;
            r.addedAt = nowSec();
            ++rep.added;
        }
        r.path = f.path; r.root = f.root; r.relPath = f.relPath; r.ext = f.ext; r.size = f.size; r.mtimeToken = f.mtimeToken;
        next[id] = std::move(r);
        todo.push_back(id);
    }
    // Manually added tracks outside the folders stay while their file exists.
    std::error_code ec;
    for (const auto& [id, r] : records_)
        if (!next.count(id) && r.manual && fs::exists(fs::u8path(r.path), ec)) next[id] = r;
    // Tracks on a drive that is unplugged (or a folder that couldn't be read) are kept, with their cues, grids and
    // playlist places: only a file that is really gone from a readable folder is dropped.
    for (const auto& [id, r] : records_)
        if (!next.count(id) && cs.incomplete(r.path)) { next[id] = r; ++rep.offline; }
    for (const auto& [id, r] : records_) if (!next.count(id)) ++rep.removed;

    std::mutex lock;
    std::atomic<size_t> done{0};
    std::set<std::string> analysedNow;  // kept even if the scan is cancelled (closing the app mid-scan)
    parallelFor(todo.size(), threadCount(opt.threads), [&](size_t i) {
        if (cancel && cancel->load()) return;
        TrackRecord r;
        { std::lock_guard<std::mutex> l(lock); r = next[todo[i]]; }
        analyseRecord(r, opt);
        {
            std::lock_guard<std::mutex> l(lock);
            if (!r.analysed && opt.analyse) ++rep.failed;
            const std::string name = fs::u8path(r.path).filename().u8string();
            next[todo[i]] = std::move(r);
            analysedNow.insert(todo[i]);
            const size_t d = ++done;
            if (progress) progress({todo.size(), d, name});
        }
    });
    if (cancel && cancel->load()) {
        // Cancelled while analysing: the tracks analysed so far are kept (the next scan carries on from there);
        // nothing is dropped.
        MusicScanReport partial;
        partial.log = rep.log;
        for (const auto& id : analysedNow) { records_[id] = next[id]; ++partial.updated; }
        partial.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        return partial;
    }
    records_.swap(next);
    // Playlists drop tracks that are gone.
    for (auto& p : playlists_)
        p.items.erase(std::remove_if(p.items.begin(), p.items.end(), [&](const std::string& id) { return !records_.count(id); }), p.items.end());
    rep.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return rep;
}

std::vector<std::string> MusicLibrary::addFiles(const std::vector<std::string>& paths, const MusicScanOptions& opt) {
    std::vector<std::string> ids, todo;
    std::error_code ec;
    for (const auto& p : paths) {
        const fs::path fp = fs::u8path(p);
        if (fs::is_directory(fp, ec)) {
            CrawlOptions co;
            co.extensions = opt.extensions;
            Crawler(co).crawl({p}, [&](const FileRecord& f) { todo.push_back(f.path); });
            continue;
        }
        const std::string e = extLower(fp);
        if (std::find(opt.extensions.begin(), opt.extensions.end(), e) != opt.extensions.end()) todo.push_back(fs::absolute(fp, ec).u8string());
    }
    std::vector<TrackRecord> recs(todo.size());
    for (size_t i = 0; i < todo.size(); ++i) {
        auto& r = recs[i];
        r.path = todo[i];
        r.id = hex64(fnv1a64(r.path.data(), r.path.size()));
        r.ext = extLower(fs::u8path(r.path));
        r.size = uint64_t(fs::file_size(fs::u8path(r.path), ec));
        r.relPath = fs::u8path(r.path).filename().u8string();
        r.root = fs::u8path(r.path).parent_path().u8string();
        r.manual = true;
        r.addedAt = nowSec();
        if (auto it = records_.find(r.id); it != records_.end()) { r = it->second; r.manual = true; }
    }
    parallelFor(recs.size(), threadCount(opt.threads), [&](size_t i) { if (!recs[i].analysed) analyseRecord(recs[i], opt); });
    for (auto& r : recs) { ids.push_back(r.id); records_[r.id] = std::move(r); }
    return ids;
}

void MusicLibrary::reanalyse(const std::vector<std::string>& ids, const MusicScanOptions& opt,
                             const std::function<void(const MusicScanProgress&)>& progress) {
    std::vector<TrackRecord*> recs;
    for (const auto& id : ids) if (auto* r = edit(id)) recs.push_back(r);
    std::atomic<size_t> done{0};
    std::mutex lock;
    parallelFor(recs.size(), threadCount(opt.threads), [&](size_t i) {
        analyseRecord(*recs[i], opt);
        const size_t d = ++done;
        std::lock_guard<std::mutex> l(lock);
        if (progress) progress({recs.size(), d, fs::u8path(recs[i]->path).filename().u8string()});
    });
}

size_t MusicLibrary::forgetRoot(const std::string& root) {
    size_t n = 0;
    for (auto it = records_.begin(); it != records_.end();) {
        if (!it->second.manual && it->second.root == root) { it = records_.erase(it); ++n; } else ++it;
    }
    roots.erase(std::remove(roots.begin(), roots.end(), root), roots.end());
    return n;
}

// ---- playlists ----------------------------------------------------------------------------------------------
Playlist* MusicLibrary::playlist(const std::string& id) {
    for (auto& p : playlists_) if (p.id == id) return &p;
    return nullptr;
}

std::string MusicLibrary::addPlaylist(const std::string& name, Playlist::Kind kind, const std::string& parent) {
    Playlist p;
    p.id = "pl" + std::to_string(nextId_++);
    p.name = name;
    p.kind = kind;
    p.parent = parent;
    playlists_.push_back(p);
    return p.id;
}

void MusicLibrary::removePlaylist(const std::string& id) {
    std::set<std::string> gone{id};
    for (bool grew = true; grew;) {
        grew = false;
        for (const auto& p : playlists_) if (gone.count(p.parent) && !gone.count(p.id)) { gone.insert(p.id); grew = true; }
    }
    playlists_.erase(std::remove_if(playlists_.begin(), playlists_.end(), [&](const Playlist& p) { return gone.count(p.id) > 0; }), playlists_.end());
}

void MusicLibrary::addToPlaylist(const std::string& playlistId, const std::vector<std::string>& trackIds, int at) {
    auto* p = playlist(playlistId);
    if (!p || p->kind != Playlist::Kind::Playlist) return;
    std::vector<std::string> add;
    for (const auto& id : trackIds) if (records_.count(id)) add.push_back(id);
    if (at < 0 || at > int(p->items.size())) at = int(p->items.size());
    p->items.insert(p->items.begin() + at, add.begin(), add.end());
}

void MusicLibrary::removeFromPlaylist(const std::string& playlistId, const std::vector<int>& positions) {
    auto* p = playlist(playlistId);
    if (!p) return;
    std::vector<int> pos = positions;
    std::sort(pos.rbegin(), pos.rend());
    for (int i : pos) if (i >= 0 && i < int(p->items.size())) p->items.erase(p->items.begin() + i);
}

void MusicLibrary::movePlaylistItem(const std::string& playlistId, int from, int to) {
    auto* p = playlist(playlistId);
    if (!p || from < 0 || from >= int(p->items.size())) return;
    const std::string id = p->items[size_t(from)];
    p->items.erase(p->items.begin() + from);
    to = std::clamp(to, 0, int(p->items.size()));
    p->items.insert(p->items.begin() + to, id);
}

bool MusicLibrary::matches(const TrackRecord& r, const SmartRules& s) const {
    if (r.hidden) return false;
    std::vector<bool> tests;
    auto has = [](const std::string& hay, const std::string& needle) { return lower(hay).find(lower(needle)) != std::string::npos; };
    if (!s.genreContains.empty()) tests.push_back(has(r.genre(), s.genreContains));
    if (!s.artistContains.empty()) tests.push_back(has(r.artist(), s.artistContains));
    if (!s.textContains.empty()) tests.push_back(has(r.title() + " " + r.artist() + " " + r.tags.album + " " + r.tags.comment + " " + r.tags.label, s.textContains));
    if (!s.myTag.empty()) tests.push_back(std::any_of(r.myTags.begin(), r.myTags.end(), [&](const std::string& t) { return lower(t) == lower(s.myTag); }));
    if (s.bpmMin > 0 || s.bpmMax > 0) {
        const double b = r.bpm();
        tests.push_back(b > 0 && (s.bpmMin <= 0 || b >= s.bpmMin - 0.005) && (s.bpmMax <= 0 || b <= s.bpmMax + 0.005));
    }
    if (s.key >= 0) {
        const auto keys = s.harmonic ? compatibleKeys(s.key) : std::vector<int>{s.key};
        tests.push_back(std::find(keys.begin(), keys.end(), r.key()) != keys.end());
    }
    if (s.yearMin > 0 || s.yearMax > 0) {
        const int y = std::atoi(r.tags.year.c_str());
        tests.push_back(y > 0 && (s.yearMin <= 0 || y >= s.yearMin) && (s.yearMax <= 0 || y <= s.yearMax));
    }
    if (s.minRating > 0) tests.push_back(r.stars() >= s.minRating);
    if (!s.colour.empty()) tests.push_back(r.colour == s.colour);
    if (s.addedWithinDays > 0) tests.push_back(r.addedAt >= nowSec() - int64_t(s.addedWithinDays) * 86400);
    if (tests.empty()) return true;
    return s.matchAny ? std::any_of(tests.begin(), tests.end(), [](bool b) { return b; })
                      : std::all_of(tests.begin(), tests.end(), [](bool b) { return b; });
}

std::vector<const TrackRecord*> MusicLibrary::playlistTracks(const std::string& id) const {
    std::vector<const TrackRecord*> out;
    const Playlist* p = nullptr;
    for (const auto& q : playlists_) if (q.id == id) p = &q;
    if (!p) return out;
    if (p->kind == Playlist::Kind::Playlist) {
        for (const auto& t : p->items) if (auto it = records_.find(t); it != records_.end()) out.push_back(&it->second);
    } else if (p->kind == Playlist::Kind::Smart) {
        for (const auto& [tid, r] : records_) if (matches(r, p->rules)) out.push_back(&r);
        std::sort(out.begin(), out.end(), [](const TrackRecord* a, const TrackRecord* b) { return a->addedAt > b->addedAt; });
        if (p->rules.limit > 0 && int(out.size()) > p->rules.limit) out.resize(size_t(p->rules.limit));
    }
    return out;
}

// ---- auto-sort ----------------------------------------------------------------------------------------------
namespace {
std::string safeName(std::string s, const std::string& fallback) {
    for (char& c : s) if (std::strchr("/\\:*?\"<>|", c) || (unsigned char)c < 32) c = '_';
    s = trim(s);
    while (!s.empty() && s.back() == '.') s.pop_back();
    return s.empty() ? fallback : s.substr(0, 80);
}
}  // namespace

std::string sortedRelativePath(const TrackRecord& r, const MusicSortOptions& opt) {
    const double bpm = r.bpm();
    const int bucket = std::max(1, opt.bpmBucket);
    std::string bpmRange = "Unknown BPM";
    if (bpm > 0) {
        const int lo = int(std::floor(std::round(bpm) / bucket)) * bucket;
        bpmRange = bucket == 1 ? std::to_string(lo) + " BPM" : std::to_string(lo) + "-" + std::to_string(lo + bucket - 1) + " BPM";
    }
    const int key = r.key();
    std::string artist = r.artist();
    std::string out, tok;
    const std::string& pat = opt.pattern;
    for (size_t i = 0; i < pat.size(); ++i) {
        if (pat[i] == '{') {
            const size_t e = pat.find('}', i);
            if (e == std::string::npos) { out += pat.substr(i); break; }
            tok = pat.substr(i + 1, e - i - 1);
            std::string v;
            if (tok == "genre") v = safeName(r.genre(), "Unknown Genre");
            else if (tok == "bpm") v = bpm > 0 ? std::to_string(int(std::round(bpm))) + " BPM" : "Unknown BPM";
            else if (tok == "bpmrange") v = bpmRange;
            else if (tok == "key") v = key >= 0 ? safeName(keyName(key), "Unknown Key") : "Unknown Key";
            else if (tok == "camelot") v = key >= 0 ? camelotKey(key) : "Unknown Key";
            else if (tok == "artist") v = safeName(artist, "Unknown Artist");
            else if (tok == "year") v = safeName(r.tags.year, "Unknown Year");
            else if (tok == "letter") v = artist.empty() ? "#" : std::string(1, char(std::isalpha((unsigned char)artist[0]) ? std::toupper((unsigned char)artist[0]) : '#'));
            else if (tok == "label") v = safeName(r.tags.label, "Unknown Label");
            out += v;
            i = e;
        } else out.push_back(pat[i]);
    }
    std::string name = fs::u8path(r.path).filename().u8string();
    if (opt.renameFiles) {
        std::string stem = (artist.empty() ? "" : artist + " - ") + r.title();
        if (bpm > 0 || key >= 0) {
            stem += " (";
            if (bpm > 0) stem += std::to_string(int(std::round(bpm)));
            if (key >= 0) stem += std::string(bpm > 0 ? " " : "") + camelotKey(key);
            stem += ")";
        }
        name = safeName(stem, fs::u8path(r.path).stem().u8string()) + fs::u8path(r.path).extension().u8string();
    }
    return out.empty() ? name : out + "/" + name;
}

std::vector<MusicSortItem> MusicLibrary::planSort(const std::vector<std::string>& ids, const MusicSortOptions& opt) const {
    std::vector<MusicSortItem> plan;
    std::set<std::string> taken;
    auto add = [&](const TrackRecord& r) {
        if (r.hidden) return;
        fs::path to = fs::u8path(opt.destination) / fs::u8path(sortedRelativePath(r, opt));
        std::string s = to.u8string();
        for (int n = 2; taken.count(s); ++n) s = (to.parent_path() / fs::u8path(to.stem().u8string() + " " + std::to_string(n) + to.extension().u8string())).u8string();
        taken.insert(s);
        plan.push_back({r.id, r.path, s});
    };
    if (ids.empty()) for (const auto& [id, r] : records_) add(r);
    else for (const auto& id : ids) if (auto it = records_.find(id); it != records_.end()) add(it->second);
    return plan;
}

MusicSortReport MusicLibrary::applySort(const std::vector<MusicSortItem>& plan, const MusicSortOptions& opt,
                                        const std::function<void(size_t, size_t)>& progress) {
    MusicSortReport rep;
    rep.files = plan.size();
    std::error_code ec;
    for (size_t i = 0; i < plan.size(); ++i) {
        const auto& it = plan[i];
        const fs::path from = fs::u8path(it.from), to = fs::u8path(it.to);
        ec.clear();
        fs::create_directories(to.parent_path(), ec);
        bool ok = false;
        if (fs::exists(to, ec) && !fs::equivalent(from, to, ec)) { ++rep.failed; rep.error = "exists: " + it.to; continue; }
        if (opt.mode == MusicSortOptions::Mode::Move) {
            ec.clear();
            fs::rename(from, to, ec);
            if (ec) { ec.clear(); fs::copy_file(from, to, ec); if (!ec) fs::remove(from, ec); }
            ok = !ec;
            if (ok)
                if (auto* r = edit(it.id)) {  // the record follows the file (playlists keep the same id key)
                    TrackRecord moved = *r;
                    moved.path = to.u8string();
                    moved.manual = true;
                    moved.root = to.parent_path().u8string();
                    moved.relPath = to.filename().u8string();
                    const std::string newId = hex64(fnv1a64(moved.path.data(), moved.path.size()));
                    moved.id = newId;
                    records_.erase(it.id);
                    records_[newId] = moved;
                    for (auto& p : playlists_) for (auto& t : p.items) if (t == it.id) t = newId;
                }
        } else if (opt.mode == MusicSortOptions::Mode::Link) {
            ec.clear();
            fs::create_hard_link(from, to, ec);
            if (ec) { ec.clear(); fs::create_symlink(from, to, ec); }
            if (ec) { ec.clear(); fs::copy_file(from, to, ec); }
            ok = !ec;
        } else {
            ec.clear();
            fs::copy_file(from, to, ec);
            ok = !ec;
        }
        if (ok) ++rep.done; else { ++rep.failed; rep.error = ec.message(); }
        if (progress) progress(i + 1, plan.size());
    }
    return rep;
}

// ---- rekordbox XML ------------------------------------------------------------------------------------------
namespace {
std::string xmlEscape(const std::string& s) {
    std::string o;
    for (char c : s) {
        switch (c) {
            case '&': o += "&amp;"; break;
            case '<': o += "&lt;"; break;
            case '>': o += "&gt;"; break;
            case '"': o += "&quot;"; break;
            case '\'': o += "&apos;"; break;
            default: if ((unsigned char)c >= 32 || c == '\t') o.push_back(c);
        }
    }
    return o;
}

/// rekordbox Location: file://localhost/ + the path, percent-encoded (UTF-8 bytes), '/' kept.
std::string rekordboxLocation(const std::string& path) {
    std::string p = path;
    for (char& c : p) if (c == '\\') c = '/';
    std::string o = "file://localhost";
    if (p.empty() || p[0] != '/') o += "/";
    static const char* hex = "0123456789ABCDEF";
    for (unsigned char c : p) {
        if (std::isalnum(c) || std::strchr("/-_.~:", c)) o.push_back(char(c));
        else { o.push_back('%'); o.push_back(hex[c >> 4]); o.push_back(hex[c & 15]); }
    }
    return o;
}

std::string rekordboxKind(const std::string& ext) {
    const std::string e = lower(ext);
    if (e == ".mp3") return "MP3 File";
    if (e == ".m4a" || e == ".mp4" || e == ".aac" || e == ".alac") return "M4A File";
    if (e == ".wav" || e == ".wave") return "WAV File";
    if (e == ".aif" || e == ".aiff") return "AIFF File";
    if (e == ".flac") return "FLAC File";
    return "Audio File";
}

std::string rekordboxTonality(int key) {
    if (key < 0) return {};
    return key < 12 ? std::string(kSharp[key]) : std::string(kSharp[key - 12]) + "m";
}

std::string rekordboxColour(const std::string& c) {
    if (c == "pink") return "0xFF007F";
    if (c == "red") return "0xFF0000";
    if (c == "orange") return "0xFFA500";
    if (c == "yellow") return "0xFFFF00";
    if (c == "green") return "0x00FF00";
    if (c == "aqua") return "0x25FDE9";
    if (c == "blue") return "0x0000FF";
    if (c == "purple") return "0x660099";
    return {};
}

std::string fmt2(double v) {
    char b[32];
    std::snprintf(b, sizeof b, "%.2f", v);
    return b;
}
std::string fmt3(double v) {
    char b[32];
    std::snprintf(b, sizeof b, "%.3f", v);
    return b;
}
std::string dateOf(int64_t t) {
    if (t <= 0) t = nowSec();
    const std::time_t tt = std::time_t(t);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &tt);
#else
    localtime_r(&tt, &tm);
#endif
    char b[16];
    std::strftime(b, sizeof b, "%Y-%m-%d", &tm);
    return b;
}
}  // namespace

std::string MusicLibrary::rekordboxXml(const std::vector<std::string>& ids, const std::vector<std::string>& playlistIds) const {
    std::vector<const TrackRecord*> tracks;
    std::set<std::string> want(ids.begin(), ids.end());
    // Every track a chosen playlist holds is in the collection too.
    std::set<std::string> plWanted(playlistIds.begin(), playlistIds.end());
    auto playlistWanted = [&](const Playlist& p) {
        if (playlistIds.empty()) return true;
        for (const Playlist* q = &p; q;) {
            if (plWanted.count(q->id)) return true;
            const Playlist* parent = nullptr;
            for (const auto& x : playlists_) if (x.id == q->parent) parent = &x;
            q = parent;
        }
        return false;
    };
    if (!ids.empty() || !playlistIds.empty()) {
        for (const auto& p : playlists_)
            if (p.kind != Playlist::Kind::Folder && playlistWanted(p) && !playlistIds.empty())
                for (const auto* r : playlistTracks(p.id)) want.insert(r->id);
    }
    for (const auto& [id, r] : records_)
        if (!r.hidden && (want.empty() ? ids.empty() && playlistIds.empty() : want.count(id) > 0)) tracks.push_back(&r);
    std::map<std::string, int> trackNo;
    for (size_t i = 0; i < tracks.size(); ++i) trackNo[tracks[i]->id] = int(i) + 1;

    std::ostringstream x;
    x << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<DJ_PLAYLISTS Version=\"1.0.0\">\n";
    x << "  <PRODUCT Name=\"" << xmlEscape(kAppName) << "\" Version=\"" << kAppVersion << "\" Company=\"MAX\"/>\n";
    x << "  <COLLECTION Entries=\"" << tracks.size() << "\">\n";
    for (const auto* r : tracks) {
        const double bpm = r->bpm();
        x << "    <TRACK TrackID=\"" << trackNo[r->id] << "\" Name=\"" << xmlEscape(r->title()) << "\" Artist=\"" << xmlEscape(r->artist())
          << "\" Composer=\"" << xmlEscape(r->tags.composer) << "\" Album=\"" << xmlEscape(r->tags.album) << "\" Grouping=\"\" Genre=\""
          << xmlEscape(r->genre()) << "\" Kind=\"" << rekordboxKind(r->ext) << "\" Size=\"" << r->size << "\" TotalTime=\""
          << int(std::lround(r->durationSec())) << "\" DiscNumber=\"0\" TrackNumber=\"" << r->tags.trackNumber << "\" Year=\""
          << xmlEscape(r->tags.year) << "\" AverageBpm=\"" << fmt2(bpm) << "\" DateAdded=\"" << dateOf(r->addedAt) << "\" BitRate=\""
          << (r->durationSec() > 0 ? int(double(r->size) * 8.0 / 1000.0 / r->durationSec()) : 0) << "\" SampleRate=\"" << int(r->sampleRate)
          << "\" Comments=\"" << xmlEscape(r->tags.comment) << "\" PlayCount=\"" << r->playCount << "\" Rating=\"" << std::clamp(r->stars(), 0, 5) * 51
          << "\" Location=\"" << xmlEscape(rekordboxLocation(r->path)) << "\" Remixer=\"" << xmlEscape(r->tags.remixer) << "\" Tonality=\""
          << rekordboxTonality(r->key()) << "\" Label=\"" << xmlEscape(r->tags.label) << "\" Mix=\"\"";
        if (const auto c = rekordboxColour(r->colour); !c.empty()) x << " Colour=\"" << c << "\"";
        const bool cues = r->cuePoint >= 0 || std::any_of(r->hotCues.begin(), r->hotCues.end(), [](double c) { return c >= 0; });
        if (bpm > 0 || cues) {
            x << ">\n";
            if (bpm > 0) x << "      <TEMPO Inizio=\"" << fmt3(std::max(0.0, r->firstBeat())) << "\" Bpm=\"" << fmt2(bpm) << "\" Metro=\"4/4\" Battito=\"1\"/>\n";
            if (r->cuePoint >= 0) x << "      <POSITION_MARK Name=\"\" Type=\"0\" Start=\"" << fmt3(r->cuePoint) << "\" Num=\"-1\"/>\n";
            for (size_t i = 0; i < r->hotCues.size(); ++i)
                if (r->hotCues[i] >= 0) x << "      <POSITION_MARK Name=\"\" Type=\"0\" Start=\"" << fmt3(r->hotCues[i]) << "\" Num=\"" << i << "\"/>\n";
            x << "    </TRACK>\n";
        } else x << "/>\n";
    }
    x << "  </COLLECTION>\n  <PLAYLISTS>\n";
    std::function<void(const std::string&, int)> writeChildren = [&](const std::string& parent, int depth) {
        const std::string ind(size_t(depth * 2 + 4), ' ');
        for (const auto& p : playlists_) {
            if (p.parent != parent || !playlistWanted(p)) {
                if (p.parent == parent && p.kind == Playlist::Kind::Folder) {  // a folder that holds wanted playlists deeper down
                    bool any = false;
                    for (const auto& q : playlists_) if (q.kind != Playlist::Kind::Folder && playlistWanted(q)) {
                        for (const Playlist* a = &q; a && !any;) {
                            if (a->parent == p.id) any = true;
                            const Playlist* up = nullptr;
                            for (const auto& z : playlists_) if (z.id == a->parent) up = &z;
                            a = up;
                        }
                    }
                    if (!any) continue;
                } else continue;
            }
            if (p.kind == Playlist::Kind::Folder) {
                int count = 0;
                for (const auto& q : playlists_) if (q.parent == p.id) ++count;
                x << ind << "<NODE Name=\"" << xmlEscape(p.name) << "\" Type=\"0\" Count=\"" << count << "\">\n";
                writeChildren(p.id, depth + 1);
                x << ind << "</NODE>\n";
            } else {
                const auto items = playlistTracks(p.id);
                std::vector<int> keys;
                for (const auto* r : items) if (trackNo.count(r->id)) keys.push_back(trackNo[r->id]);
                x << ind << "<NODE Name=\"" << xmlEscape(p.name) << "\" Type=\"1\" KeyType=\"0\" Entries=\"" << keys.size() << "\">\n";
                for (int k : keys) x << ind << "  <TRACK Key=\"" << k << "\"/>\n";
                x << ind << "</NODE>\n";
            }
        }
    };
    int rootCount = 0;
    for (const auto& p : playlists_) if (p.parent.empty()) ++rootCount;
    x << "    <NODE Type=\"0\" Name=\"ROOT\" Count=\"" << rootCount << "\">\n";
    writeChildren("", 1);
    x << "    </NODE>\n  </PLAYLISTS>\n</DJ_PLAYLISTS>\n";
    return x.str();
}

void MusicLibrary::exportRekordboxXml(const std::string& path, const std::vector<std::string>& ids, const std::vector<std::string>& playlistIds) const {
    writeFileAtomic(path, rekordboxXml(ids, playlistIds));
}

}  // namespace maxdesk
