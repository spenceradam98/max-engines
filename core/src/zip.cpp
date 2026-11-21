#include "maxdesk/zip.hpp"

#include <array>
#include <cstring>

#include "maxdesk/audio_buffer.hpp"
#include "maxdesk/wav_io.hpp"

namespace maxdesk {
namespace {
const std::array<uint32_t, 256>& crcTable() {
    static const std::array<uint32_t, 256> t = [] {
        std::array<uint32_t, 256> tb{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            tb[i] = c;
        }
        return tb;
    }();
    return t;
}
constexpr uint16_t kDosTime = 0, kDosDate = (46 << 9) | (1 << 5) | 1;  // 2026-01-01: deterministic archives
}  // namespace

// ---- Minimal raw-DEFLATE decoder (RFC 1951), after zlib's "puff" -------------------------------------------
namespace {
struct Inflater {
    const uint8_t* in; size_t inLen, pos = 0; uint32_t bitBuf = 0; int bitCnt = 0;
    std::vector<uint8_t>& out;
    Inflater(const uint8_t* d, size_t n, std::vector<uint8_t>& o) : in(d), inLen(n), out(o) {}
    int bits(int need) {
        uint32_t val = bitBuf;
        while (bitCnt < need) {
            if (pos >= inLen) throw Error("deflate: unexpected end of data");
            val |= uint32_t(in[pos++]) << bitCnt;
            bitCnt += 8;
        }
        bitBuf = val >> need;
        bitCnt -= need;
        return int(val & ((1u << need) - 1));
    }
    struct Huff { short count[16]; short symbol[288]; };
    int decode(const Huff& h) {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len < 16; ++len) {
            code |= bits(1);
            const int count = h.count[len];
            if (code - count < first) return h.symbol[index + (code - first)];
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        throw Error("deflate: bad code");
    }
    static void build(Huff& h, const short* length, int n) {
        std::memset(h.count, 0, sizeof h.count);
        for (int s = 0; s < n; ++s) h.count[length[s]]++;
        short offs[16];
        offs[1] = 0;
        for (int len = 1; len < 15; ++len) offs[len + 1] = short(offs[len] + h.count[len]);
        for (int s = 0; s < n; ++s) if (length[s]) h.symbol[offs[length[s]]++] = short(s);
        h.count[0] = 0;
    }
    void codes(const Huff& lencode, const Huff& distcode) {
        static const short lbase[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
        static const short lext[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
        static const short dbase[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
        static const short dext[30] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
        for (;;) {
            int sym = decode(lencode);
            if (sym < 256) { out.push_back(uint8_t(sym)); continue; }
            if (sym == 256) return;
            sym -= 257;
            if (sym >= 29) throw Error("deflate: bad length symbol");
            const int len = lbase[sym] + bits(lext[sym]);
            const int ds = decode(distcode);
            if (ds >= 30) throw Error("deflate: bad distance symbol");
            const size_t dist = size_t(dbase[ds] + bits(dext[ds]));
            if (dist > out.size()) throw Error("deflate: distance too far");
            for (int i = 0; i < len; ++i) out.push_back(out[out.size() - dist]);
        }
    }
    void run() {
        int last;
        do {
            last = bits(1);
            const int type = bits(2);
            if (type == 0) {
                bitBuf = 0; bitCnt = 0;
                if (pos + 4 > inLen) throw Error("deflate: truncated stored block");
                const unsigned len = in[pos] | (in[pos + 1] << 8);
                pos += 4;
                if (pos + len > inLen) throw Error("deflate: truncated stored block");
                out.insert(out.end(), in + pos, in + pos + len);
                pos += len;
            } else if (type == 1) {
                static Huff lc, dc;
                static bool init = false;
                if (!init) {
                    short l[288];
                    int s = 0;
                    for (; s < 144; ++s) l[s] = 8;
                    for (; s < 256; ++s) l[s] = 9;
                    for (; s < 280; ++s) l[s] = 7;
                    for (; s < 288; ++s) l[s] = 8;
                    build(lc, l, 288);
                    for (s = 0; s < 30; ++s) l[s] = 5;
                    build(dc, l, 30);
                    init = true;
                }
                codes(lc, dc);
            } else if (type == 2) {
                static const short order[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
                const int nlen = bits(5) + 257, ndist = bits(5) + 1, ncode = bits(4) + 4;
                short lengths[320] = {};
                for (int i = 0; i < ncode; ++i) lengths[order[i]] = short(bits(3));
                Huff lencode{}, distcode{};
                build(lencode, lengths, 19);
                int idx = 0;
                while (idx < nlen + ndist) {
                    int sym = decode(lencode);
                    if (sym < 16) { lengths[idx++] = short(sym); continue; }
                    short len = 0;
                    int rep;
                    if (sym == 16) { if (!idx) throw Error("deflate: repeat with no length"); len = lengths[idx - 1]; rep = 3 + bits(2); }
                    else if (sym == 17) rep = 3 + bits(3);
                    else rep = 11 + bits(7);
                    if (idx + rep > nlen + ndist) throw Error("deflate: too many lengths");
                    while (rep--) lengths[idx++] = len;
                }
                build(lencode, lengths, nlen);
                build(distcode, lengths + nlen, ndist);
                codes(lencode, distcode);
            } else {
                throw Error("deflate: invalid block type");
            }
        } while (!last);
    }
};
}  // namespace

std::vector<uint8_t> inflateRaw(const uint8_t* data, size_t n, size_t expected) {
    std::vector<uint8_t> out;
    out.reserve(expected);
    Inflater(data, n, out).run();
    return out;
}

uint32_t crc32(const uint8_t* d, size_t n, uint32_t crc) {
    crc = ~crc;
    for (size_t i = 0; i < n; ++i) crc = crcTable()[(crc ^ d[i]) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

void ZipWriter::add(const std::string& name, const std::vector<uint8_t>& bytes) {
    if (names_.count(name)) throw Error("duplicate zip entry " + name);
    if (out_.size() + bytes.size() > 0xFFFFFFF0ull) throw Error(".maxkit exceeds 4 GiB (zip64 not supported)");
    names_[name] = int(entries_.size());
    Entry e{name, crc32(bytes.data(), bytes.size()), uint32_t(bytes.size()), uint32_t(out_.size())};
    putU32(out_, 0x04034b50);
    putU16(out_, 20);       // version needed
    putU16(out_, 0x0800);   // UTF-8 names
    putU16(out_, 0);        // stored
    putU16(out_, kDosTime);
    putU16(out_, kDosDate);
    putU32(out_, e.crc);
    putU32(out_, e.size);
    putU32(out_, e.size);
    putU16(out_, uint16_t(name.size()));
    putU16(out_, 0);
    out_.insert(out_.end(), name.begin(), name.end());
    out_.insert(out_.end(), bytes.begin(), bytes.end());
    entries_.push_back(e);
}

void ZipWriter::addDirectory(const std::string& name) { add(name.back() == '/' ? name : name + "/", std::vector<uint8_t>{}); }

void ZipWriter::add(const std::string& name, const std::string& text) { add(name, std::vector<uint8_t>(text.begin(), text.end())); }

std::vector<uint8_t> ZipWriter::finish() {
    const uint32_t cdStart = uint32_t(out_.size());
    for (const Entry& e : entries_) {
        putU32(out_, 0x02014b50);
        putU16(out_, 20);  // version made by
        putU16(out_, 20);
        putU16(out_, 0x0800);
        putU16(out_, 0);
        putU16(out_, kDosTime);
        putU16(out_, kDosDate);
        putU32(out_, e.crc);
        putU32(out_, e.size);
        putU32(out_, e.size);
        putU16(out_, uint16_t(e.name.size()));
        putU16(out_, 0);  // extra
        putU16(out_, 0);  // comment
        putU16(out_, 0);  // disk
        putU16(out_, 0);  // internal attrs
        putU32(out_, 0);  // external attrs
        putU32(out_, e.offset);
        out_.insert(out_.end(), e.name.begin(), e.name.end());
    }
    const uint32_t cdSize = uint32_t(out_.size()) - cdStart;
    putU32(out_, 0x06054b50);
    putU16(out_, 0);
    putU16(out_, 0);
    putU16(out_, uint16_t(entries_.size()));
    putU16(out_, uint16_t(entries_.size()));
    putU32(out_, cdSize);
    putU32(out_, cdStart);
    putU16(out_, 0);
    return std::move(out_);
}

ZipReader::ZipReader(std::vector<uint8_t> archive) : data_(std::move(archive)) {
    if (data_.size() < 22) throw Error("not a zip archive");
    size_t eocd = std::string::npos;
    const size_t minPos = data_.size() > 22 + 65535 ? data_.size() - 22 - 65535 : 0;
    for (size_t p = data_.size() - 22 + 1; p-- > minPos;)
        if (getU32(&data_[p]) == 0x06054b50) { eocd = p; break; }
    if (eocd == std::string::npos) throw Error("zip end-of-central-directory not found");
    const uint16_t count = getU16(&data_[eocd + 10]);
    size_t p = getU32(&data_[eocd + 16]);
    for (uint16_t i = 0; i < count; ++i) {
        if (p + 46 > data_.size() || getU32(&data_[p]) != 0x02014b50) throw Error("corrupt zip central directory");
        Entry e;
        e.method = getU16(&data_[p + 10]);
        e.crc = getU32(&data_[p + 16]);
        e.csize = getU32(&data_[p + 20]);
        e.size = getU32(&data_[p + 24]);
        if (e.csize == 0xFFFFFFFFu || e.size == 0xFFFFFFFFu) throw Error("ZIP64 archives are not supported");
        if (getU16(&data_[p + 8]) & 1) throw Error("encrypted zip entries are not supported");
        const uint16_t nameLen = getU16(&data_[p + 28]), extraLen = getU16(&data_[p + 30]), commentLen = getU16(&data_[p + 32]);
        e.localOffset = getU32(&data_[p + 42]);
        const std::string name(reinterpret_cast<const char*>(&data_[p + 46]), nameLen);
        if (name.find("..") != std::string::npos || (!name.empty() && name[0] == '/')) throw Error("unsafe zip entry name " + name);
        index_[name] = e;
        p += 46 + nameLen + extraLen + commentLen;
    }
}

std::vector<std::string> ZipReader::names() const {
    std::vector<std::string> n;
    for (const auto& [k, v] : index_) n.push_back(k);
    return n;
}

std::vector<uint8_t> ZipReader::read(const std::string& name) const {
    const auto it = index_.find(name);
    if (it == index_.end()) throw Error("zip entry not found: " + name);
    const Entry& e = it->second;
    if (e.method != 0 && e.method != 8) throw Error("zip entry '" + name + "' uses unsupported method " + std::to_string(e.method));
    const size_t lh = e.localOffset;
    if (lh + 30 > data_.size() || getU32(&data_[lh]) != 0x04034b50) throw Error("corrupt local header for " + name);
    const size_t start = lh + 30 + getU16(&data_[lh + 26]) + getU16(&data_[lh + 28]);
    if (start + e.csize > data_.size()) throw Error("truncated zip entry " + name);
    std::vector<uint8_t> out = e.method == 8 ? inflateRaw(&data_[start], e.csize, e.size)
                                             : std::vector<uint8_t>(data_.begin() + long(start), data_.begin() + long(start + e.csize));
    if (out.size() != e.size) throw Error("size mismatch in " + name);
    if (crc32(out.data(), out.size()) != e.crc) throw Error("CRC mismatch in " + name);
    return out;
}

}  // namespace maxdesk
