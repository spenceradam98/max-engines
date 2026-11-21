#include "maxdesk/wav_io.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace maxdesk {
namespace {

constexpr uint16_t kFmtPcm = 1, kFmtFloat = 3, kFmtExtensible = 0xFFFE;

inline uint16_t be16(const uint8_t* p) { return uint16_t((p[0] << 8) | p[1]); }
inline uint32_t be32(const uint8_t* p) { return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]; }

double ext80ToDouble(const uint8_t* p) {
    const int expon = ((p[0] & 0x7F) << 8) | p[1];
    uint64_t mant = 0;
    for (int i = 0; i < 8; ++i) mant = (mant << 8) | p[2 + i];
    if (expon == 0 && mant == 0) return 0.0;
    const double f = std::ldexp(static_cast<double>(mant), expon - 16383 - 63);
    return (p[0] & 0x80) ? -f : f;
}

// Decode one sample of `bytes` width at p. bigEndian for AIFF.
inline float decodeSample(const uint8_t* p, int bits, bool isFloat, bool bigEndian) {
    if (isFloat) {
        if (bits == 32) {
            uint32_t u = bigEndian ? be32(p) : getU32(p);
            float f;
            std::memcpy(&f, &u, 4);
            return f;
        }
        uint64_t u = 0;
        for (int i = 0; i < 8; ++i) u |= uint64_t(p[bigEndian ? 7 - i : i]) << (8 * i);
        double d;
        std::memcpy(&d, &u, 8);
        return static_cast<float>(d);
    }
    switch (bits) {
        case 8:  // WAV 8-bit is unsigned; AIFF 8-bit is signed
            return bigEndian ? static_cast<int8_t>(p[0]) / 128.f : (static_cast<int>(p[0]) - 128) / 128.f;
        case 16: {
            int16_t v = static_cast<int16_t>(bigEndian ? be16(p) : getU16(p));
            return v / 32768.f;
        }
        case 24: {
            int32_t v = bigEndian ? (p[0] << 16) | (p[1] << 8) | p[2] : (p[2] << 16) | (p[1] << 8) | p[0];
            if (v & 0x800000) v |= ~0xFFFFFF;
            return v / 8388608.f;
        }
        case 32: {
            int32_t v = static_cast<int32_t>(bigEndian ? be32(p) : getU32(p));
            return static_cast<float>(v / 2147483648.0);
        }
        default:
            throw Error("unsupported bit depth " + std::to_string(bits));
    }
}

AudioBuffer deinterleave(const uint8_t* pcm, size_t bytes, int channels, int bits, bool isFloat, bool bigEndian, double sr) {
    if (channels <= 0 || bits <= 0) throw Error("invalid audio format");
    const size_t bps = static_cast<size_t>((bits + 7) / 8);
    const size_t frameBytes = bps * static_cast<size_t>(channels);
    const size_t frames = bytes / frameBytes;
    AudioBuffer out(channels, frames, sr);
    for (size_t f = 0; f < frames; ++f) {
        const uint8_t* fp = pcm + f * frameBytes;
        for (int c = 0; c < channels; ++c) out.data[size_t(c)][f] = decodeSample(fp + size_t(c) * bps, int(bps * 8), isFloat, bigEndian);
    }
    return out;
}

struct WavFmt {
    uint16_t tag = 0, channels = 0, bits = 0;
    uint32_t rate = 0;
    bool found = false;
};

}  // namespace

std::vector<uint8_t> readFileBytes(const std::string& path) {
    std::ifstream f(fs::u8path(path), std::ios::binary | std::ios::ate);
    if (!f) throw Error("cannot open " + path);
    const auto size = static_cast<size_t>(f.tellg());
    std::vector<uint8_t> bytes(size);
    f.seekg(0);
    if (size && !f.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size))) throw Error("read failed " + path);
    return bytes;
}

void writeFileAtomic(const std::string& path, const std::vector<uint8_t>& bytes) {
    const fs::path p = fs::u8path(path);
    if (p.has_parent_path()) fs::create_directories(p.parent_path());
    fs::path tmp = p;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) throw Error("cannot write " + tmp.u8string());
        f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!f) throw Error("write failed " + tmp.u8string());
    }
    fs::rename(tmp, p);
}

void writeFileAtomic(const std::string& path, const std::string& text) {
    writeFileAtomic(path, std::vector<uint8_t>(text.begin(), text.end()));
}

AudioBuffer decodeWav(const uint8_t* d, size_t size, AudioFileInfo* info) {
    if (size < 12 || std::memcmp(d, "RIFF", 4) != 0 || std::memcmp(d + 8, "WAVE", 4) != 0) throw Error("not a RIFF/WAVE file");
    WavFmt fmt;
    const uint8_t* pcm = nullptr;
    size_t pcmBytes = 0;
    size_t pos = 12;
    while (pos + 8 <= size) {
        const uint8_t* ck = d + pos;
        uint32_t ckSize = getU32(ck + 4);
        const size_t avail = size - pos - 8;
        const size_t body = std::min<size_t>(ckSize, avail);  // tolerate truncated files (common on old CDs rips)
        if (std::memcmp(ck, "fmt ", 4) == 0 && body >= 16) {
            fmt.tag = getU16(ck + 8);
            fmt.channels = getU16(ck + 10);
            fmt.rate = getU32(ck + 12);
            fmt.bits = getU16(ck + 22);
            if (fmt.tag == kFmtExtensible && body >= 40) fmt.tag = getU16(ck + 8 + 24);  // SubFormat GUID first 2 bytes
            fmt.found = true;
        } else if (std::memcmp(ck, "data", 4) == 0) {
            pcm = ck + 8;
            pcmBytes = body;
        }
        pos += 8 + size_t(ckSize) + (ckSize & 1);
    }
    if (!fmt.found || !pcm) throw Error("WAV missing fmt or data chunk");
    if (fmt.tag != kFmtPcm && fmt.tag != kFmtFloat) throw Error("compressed WAV (format tag " + std::to_string(fmt.tag) + ") needs app decoder");
    const bool isFloat = fmt.tag == kFmtFloat;
    if (info) {
        info->container = "wav";
        info->channels = fmt.channels;
        info->sampleRate = fmt.rate;
        info->bitDepth = fmt.bits;
        info->isFloat = isFloat;
    }
    AudioBuffer out = deinterleave(pcm, pcmBytes, fmt.channels, fmt.bits, isFloat, false, fmt.rate);
    if (info) info->frames = out.frames();
    return out;
}

AudioBuffer decodeAiff(const uint8_t* d, size_t size, AudioFileInfo* info) {
    if (size < 12 || std::memcmp(d, "FORM", 4) != 0) throw Error("not an IFF file");
    const bool aifc = std::memcmp(d + 8, "AIFC", 4) == 0;
    if (!aifc && std::memcmp(d + 8, "AIFF", 4) != 0) throw Error("not AIFF/AIFC");
    int channels = 0, bits = 0;
    double rate = 0;
    bool bigEndian = true, isFloat = false;
    const uint8_t* pcm = nullptr;
    size_t pcmBytes = 0;
    size_t pos = 12;
    while (pos + 8 <= size) {
        const uint8_t* ck = d + pos;
        const uint32_t ckSize = be32(ck + 4);
        const size_t body = std::min<size_t>(ckSize, size - pos - 8);
        if (std::memcmp(ck, "COMM", 4) == 0 && body >= 18) {
            channels = be16(ck + 8);
            bits = be16(ck + 14);
            rate = ext80ToDouble(ck + 16);
            if (aifc && body >= 22) {
                const uint8_t* comp = ck + 26;
                if (std::memcmp(comp, "sowt", 4) == 0) bigEndian = false;
                else if (std::memcmp(comp, "fl32", 4) == 0 || std::memcmp(comp, "FL32", 4) == 0) { isFloat = true; bits = 32; }
                else if (std::memcmp(comp, "fl64", 4) == 0 || std::memcmp(comp, "FL64", 4) == 0) { isFloat = true; bits = 64; }
                else if (std::memcmp(comp, "NONE", 4) != 0) throw Error("compressed AIFC needs app decoder");
            }
        } else if (std::memcmp(ck, "SSND", 4) == 0 && body >= 8) {
            const uint32_t offset = be32(ck + 8);
            pcm = ck + 16 + offset;
            pcmBytes = body >= 8 + offset ? body - 8 - offset : 0;
        }
        pos += 8 + size_t(ckSize) + (ckSize & 1);
    }
    if (!channels || !pcm) throw Error("AIFF missing COMM or SSND");
    if (info) {
        info->container = aifc ? "aifc" : "aiff";
        info->channels = channels;
        info->sampleRate = rate;
        info->bitDepth = bits;
        info->isFloat = isFloat;
    }
    AudioBuffer out = deinterleave(pcm, pcmBytes, channels, bits, isFloat, bigEndian, rate);
    if (info) info->frames = out.frames();
    return out;
}

AudioBuffer decodePcmBlock(const uint8_t* pcm, size_t bytes, int channels, int bits, bool isFloat, bool bigEndian, double sr) {
    return deinterleave(pcm, bytes, channels, bits, isFloat, bigEndian, sr);
}

PcmLayout locatePcm(const std::string& path, bool rawCdda) {
    PcmLayout L;
    std::ifstream f(fs::u8path(path), std::ios::binary);
    if (!f) throw Error("cannot open " + path);
    f.seekg(0, std::ios::end);
    const uint64_t fileSize = uint64_t(f.tellg());
    f.seekg(0);
    if (rawCdda) {
        L.dataOffset = 0; L.dataBytes = fileSize; L.channels = 2; L.bits = 16; L.sampleRate = 44100;
        return L;
    }
    uint8_t h[12];
    if (!f.read(reinterpret_cast<char*>(h), 12)) throw Error("file too short " + path);
    const bool wav = std::memcmp(h, "RIFF", 4) == 0 && std::memcmp(h + 8, "WAVE", 4) == 0;
    const bool aiff = std::memcmp(h, "FORM", 4) == 0;
    const bool aifc = aiff && std::memcmp(h + 8, "AIFC", 4) == 0;
    if (!wav && !aiff) throw Error("unsupported container for region read: " + path);
    L.bigEndian = aiff;
    uint64_t pos = 12;
    bool haveFmt = false, haveData = false;
    while (pos + 8 <= fileSize && !(haveFmt && haveData)) {
        uint8_t ck[8];
        f.seekg(std::streamoff(pos));
        if (!f.read(reinterpret_cast<char*>(ck), 8)) break;
        const uint32_t sz = aiff ? be32(ck + 4) : getU32(ck + 4);
        const uint64_t body = std::min<uint64_t>(sz, fileSize - pos - 8);
        if (wav && std::memcmp(ck, "fmt ", 4) == 0) {
            uint8_t b[40] = {};
            f.read(reinterpret_cast<char*>(b), std::streamsize(std::min<uint64_t>(body, 40)));
            uint16_t tag = getU16(b);
            if (tag == kFmtExtensible && body >= 40) tag = getU16(b + 24);
            L.channels = getU16(b + 2); L.sampleRate = getU32(b + 4); L.bits = getU16(b + 14);
            L.isFloat = tag == kFmtFloat;
            if (tag != kFmtPcm && tag != kFmtFloat) throw Error("compressed WAV needs app decoder: " + path);
            haveFmt = true;
        } else if (wav && std::memcmp(ck, "data", 4) == 0) {
            L.dataOffset = pos + 8; L.dataBytes = body; haveData = true;
        } else if (aiff && std::memcmp(ck, "COMM", 4) == 0) {
            uint8_t b[26] = {};
            f.read(reinterpret_cast<char*>(b), std::streamsize(std::min<uint64_t>(body, 26)));
            L.channels = be16(b); L.bits = be16(b + 6); L.sampleRate = ext80ToDouble(b + 8);
            if (aifc && body >= 22) {
                if (std::memcmp(b + 18, "sowt", 4) == 0) L.bigEndian = false;
                else if (std::memcmp(b + 18, "fl32", 4) == 0 || std::memcmp(b + 18, "FL32", 4) == 0) { L.isFloat = true; L.bits = 32; }
                else if (std::memcmp(b + 18, "NONE", 4) != 0) throw Error("compressed AIFC needs app decoder: " + path);
            }
            haveFmt = true;
        } else if (aiff && std::memcmp(ck, "SSND", 4) == 0) {
            uint8_t b[8];
            f.read(reinterpret_cast<char*>(b), 8);
            const uint32_t offset = be32(b);
            L.dataOffset = pos + 16 + offset; L.dataBytes = body >= 8 + offset ? body - 8 - offset : 0; haveData = true;
        }
        pos += 8 + uint64_t(sz) + (sz & 1);
    }
    if (!haveFmt || !haveData) throw Error("no PCM found in " + path);
    return L;
}

AudioBuffer readAudioRegion(const std::string& path, uint64_t start, uint64_t count, bool rawCdda, AudioFileInfo* info) {
    const PcmLayout L = locatePcm(path, rawCdda);
    const uint64_t total = L.frames();
    start = std::min(start, total);
    count = std::min(count, total - start);
    const uint64_t frameBytes = uint64_t(L.channels) * uint64_t((L.bits + 7) / 8);
    std::vector<uint8_t> buf(size_t(count * frameBytes));
    std::ifstream f(fs::u8path(path), std::ios::binary);
    f.seekg(std::streamoff(L.dataOffset + start * frameBytes));
    f.read(reinterpret_cast<char*>(buf.data()), std::streamsize(buf.size()));
    buf.resize(size_t(f.gcount()));
    if (info) {
        info->container = rawCdda ? "cdda" : (L.bigEndian ? "aiff" : "wav");
        info->channels = L.channels; info->sampleRate = L.sampleRate; info->bitDepth = L.bits;
        info->isFloat = L.isFloat; info->frames = total;
    }
    return deinterleave(buf.data(), buf.size(), L.channels, L.bits, L.isFloat, L.bigEndian, L.sampleRate);
}

namespace {
ExternalDecoder& externalDecoder() { static ExternalDecoder d; return d; }
}  // namespace
void setExternalDecoder(ExternalDecoder d) { externalDecoder() = std::move(d); }
bool hasExternalDecoder() { return bool(externalDecoder()); }

AudioBuffer readAudioFile(const std::string& path, AudioFileInfo* info) {
    const auto bytes = readFileBytes(path);
    if (bytes.size() >= 12 && std::memcmp(bytes.data(), "RIFF", 4) == 0) {
        try { return decodeWav(bytes.data(), bytes.size(), info); }
        catch (...) { if (!externalDecoder()) throw; }  // e.g. ADPCM / MP3-in-WAV: let the app try
    }
    if (bytes.size() >= 12 && std::memcmp(bytes.data(), "FORM", 4) == 0) return decodeAiff(bytes.data(), bytes.size(), info);
    if (externalDecoder()) {
        AudioBuffer b = externalDecoder()(path, info);
        if (!b.empty()) return b;
        throw Error("couldn't decode " + path);
    }
    throw Error("unsupported container (needs app decoder): " + path);
}

AudioFileInfo probeAudioFile(const std::string& path) {
    AudioFileInfo info;
    std::ifstream f(fs::u8path(path), std::ios::binary);
    if (!f) return info;
    std::vector<uint8_t> head(64 * 1024);  // fmt/COMM are virtually always in the first 64 KiB
    f.read(reinterpret_cast<char*>(head.data()), static_cast<std::streamsize>(head.size()));
    head.resize(static_cast<size_t>(f.gcount()));
    f.seekg(0, std::ios::end);
    const uint64_t fileSize = static_cast<uint64_t>(f.tellg());
    if (head.size() < 12) return info;
    const uint8_t* d = head.data();
    if (std::memcmp(d, "RIFF", 4) == 0 && std::memcmp(d + 8, "WAVE", 4) == 0) {
        info.container = "wav";
        size_t pos = 12;
        uint32_t blockAlign = 0;
        while (pos + 8 <= head.size()) {
            const uint32_t ckSize = getU32(d + pos + 4);
            if (std::memcmp(d + pos, "fmt ", 4) == 0 && pos + 24 <= head.size()) {
                uint16_t tag = getU16(d + pos + 8);
                info.channels = getU16(d + pos + 10);
                info.sampleRate = getU32(d + pos + 12);
                blockAlign = getU16(d + pos + 20);
                info.bitDepth = getU16(d + pos + 22);
                if (tag == kFmtExtensible && pos + 34 <= head.size()) tag = getU16(d + pos + 32);
                info.isFloat = tag == kFmtFloat;
                info.needsAppDecoder = tag != kFmtPcm && tag != kFmtFloat;
            } else if (std::memcmp(d + pos, "data", 4) == 0) {
                const uint64_t avail = fileSize - pos - 8;
                if (blockAlign) info.frames = std::min<uint64_t>(ckSize, avail) / blockAlign;
                break;
            }
            pos += 8 + size_t(ckSize) + (ckSize & 1);
        }
    } else if (std::memcmp(d, "FORM", 4) == 0) {
        info.container = std::memcmp(d + 8, "AIFC", 4) == 0 ? "aifc" : "aiff";
        size_t pos = 12;
        while (pos + 8 <= head.size()) {
            const uint32_t ckSize = be32(d + pos + 4);
            if (std::memcmp(d + pos, "COMM", 4) == 0 && pos + 26 <= head.size()) {
                info.channels = be16(d + pos + 8);
                info.frames = be32(d + pos + 10);
                info.bitDepth = be16(d + pos + 14);
                info.sampleRate = ext80ToDouble(d + pos + 16);
                break;
            }
            pos += 8 + size_t(ckSize) + (ckSize & 1);
        }
    } else {
        info.needsAppDecoder = true;  // FLAC ("fLaC"), MP3, OGG, ...
    }
    return info;
}

std::vector<int16_t> toPcm16(const AudioBuffer& buf, bool dither, uint32_t seed) {
    const size_t n = buf.frames();
    const int ch = buf.channels();
    std::vector<int16_t> out(n * size_t(ch));
    uint32_t rng = seed ? seed : 1u;
    auto uni = [&rng]() {  // xorshift32 → [0,1)
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        return (rng >> 8) * (1.0f / 16777216.f);
    };
    for (size_t f = 0; f < n; ++f)
        for (int c = 0; c < ch; ++c) {
            float s = buf.data[size_t(c)][f] * 32768.f;  // symmetric with decode (v / 32768): lossless round trip
            if (dither) s += uni() - uni();  // TPDF, ±1 LSB
            s = std::clamp(std::round(s), -32768.f, 32767.f);
            out[f * size_t(ch) + size_t(c)] = static_cast<int16_t>(s);
        }
    return out;
}

std::vector<uint8_t> encodeWav(const AudioBuffer& buf, const WavEncodeOptions& opt, const std::vector<RiffChunk>& extra) {
    if (opt.bitDepth != 16 && opt.bitDepth != 24) throw Error("encodeWav: bitDepth must be 16 or 24");
    const int ch = std::max(1, buf.channels());
    const uint32_t sr = static_cast<uint32_t>(std::lround(buf.sampleRate));
    const uint16_t bps = static_cast<uint16_t>(opt.bitDepth / 8);
    const uint32_t dataBytes = static_cast<uint32_t>(buf.frames() * size_t(ch) * bps);

    std::vector<uint8_t> v;
    size_t extraBytes = 0;
    for (const auto& c : extra) extraBytes += 8 + c.bytes.size() + (c.bytes.size() & 1);
    v.reserve(44 + dataBytes + extraBytes);
    putTag(v, "RIFF");
    putU32(v, 0);  // patched below
    putTag(v, "WAVE");
    putTag(v, "fmt ");
    putU32(v, 16);
    putU16(v, kFmtPcm);
    putU16(v, uint16_t(ch));
    putU32(v, sr);
    putU32(v, sr * uint32_t(ch) * bps);
    putU16(v, uint16_t(ch * bps));
    putU16(v, uint16_t(opt.bitDepth));
    putTag(v, "data");
    putU32(v, dataBytes);
    if (opt.bitDepth == 16) {
        const auto pcm = toPcm16(buf, opt.dither, opt.ditherSeed);
        for (int16_t s : pcm) putU16(v, static_cast<uint16_t>(s));
    } else {
        for (size_t f = 0; f < buf.frames(); ++f)
            for (int c = 0; c < ch; ++c) {
                const float s = c < buf.channels() ? buf.data[size_t(c)][f] : 0.f;
                const int32_t q = static_cast<int32_t>(std::lround(std::clamp(std::round(s * 8388608.f), -8388608.f, 8388607.f)));
                v.push_back(uint8_t(q)); v.push_back(uint8_t(q >> 8)); v.push_back(uint8_t(q >> 16));
            }
    }
    if (dataBytes & 1) v.push_back(0);
    for (const auto& c : extra) {
        if (c.id.size() != 4) throw Error("RIFF chunk id must be 4 chars");
        putTag(v, c.id.c_str());
        putU32(v, static_cast<uint32_t>(c.bytes.size()));
        v.insert(v.end(), c.bytes.begin(), c.bytes.end());
        if (c.bytes.size() & 1) v.push_back(0);
    }
    setU32(v.data() + 4, static_cast<uint32_t>(v.size() - 8));
    return v;
}

void writeWavFile(const std::string& path, const AudioBuffer& buf, const WavEncodeOptions& opt, const std::vector<RiffChunk>& extra) {
    writeFileAtomic(path, encodeWav(buf, opt, extra));
}

}  // namespace maxdesk
