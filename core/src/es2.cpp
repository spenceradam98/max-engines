#include "maxdesk/es2.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "maxdesk/dsp.hpp"
#include "maxdesk/wav_io.hpp"

namespace maxdesk::es2 {
namespace {

constexpr char kMagic[16] = {'e', '2', 's', ' ', 's', 'a', 'm', 'p', 'l', 'e', ' ', 'a', 'l', 'l', 0x1A, 0x00};
constexpr uint8_t kFix16_22[12] = {0x00, 0x00, 0x00, 0x7F, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
constexpr uint8_t kFix43_48[5] = {0x01, 0xB0, 0x04, 0x00, 0x00};

// esli field offsets
constexpr size_t oIndex = 0, oName = 2, oCategory = 18, oImportNum = 20, oFix22 = 22, oPlayPeriod = 34, oPlayVolume = 36,
                 oStartAddr = 40, oLoopStart = 44, oEnd = 48, oOneShot = 52, oDataSize = 60, oUseChan0 = 64, oStereo = 65,
                 oPlus12 = 66, oFix67 = 67, oRate = 72, oTune = 77, oIndex1 = 78, oSlices = 80, oSteps = 1104,
                 oNumSteps = 1168, oBeat = 1169, oNumActive = 1170;

// Factory import-number table (zero-based index − 18), as used by the device / Oe2sSLE.
const std::vector<uint16_t>& factoryImportNums() {
    static const std::vector<uint16_t> t = [] {
        std::vector<uint16_t> v;
        auto range = [&](int a, int b) { for (int i = a; i < b; ++i) v.push_back(uint16_t(i)); };
        range(50, 86); range(87, 113); range(114, 126); range(127, 136); range(137, 182);
        range(183, 184); range(185, 186); range(187, 189); range(190, 461);
        return v;
    }();
    return t;
}

size_t findEsli(const std::vector<uint8_t>& riff) {
    if (riff.size() < 12 || std::memcmp(riff.data(), "RIFF", 4) != 0) return std::string::npos;
    size_t p = 12;
    while (p + 8 <= riff.size()) {
        const uint32_t sz = getU32(&riff[p + 4]);
        if (std::memcmp(&riff[p], "korg", 4) == 0) {
            size_t q = p + 8;
            const size_t end = std::min(riff.size(), p + 8 + sz);
            while (q + 8 <= end) {
                const uint32_t s2 = getU32(&riff[q + 4]);
                if (std::memcmp(&riff[q], "esli", 4) == 0 && s2 >= kEsliSize && q + 8 + kEsliSize <= riff.size()) return q + 8;
                q += 8 + s2 + (s2 & 1);
            }
        }
        p += 8 + sz + (sz & 1);
    }
    return std::string::npos;
}

}  // namespace

const char* categoryName(uint16_t c) {
    static const char* n[] = {"Analog", "Audio In", "Kick", "Snare", "Clap", "HiHat", "Cymbal", "Hits", "Shots",
                              "Voice", "SE", "FX", "Tom", "Perc.", "Phrase", "Loop", "PCM", "User"};
    return c < 18 ? n[c] : "?";
}

uint16_t importNumberFor(uint16_t idx) {
    const auto& t = factoryImportNums();
    if (idx >= 500) return uint16_t(550 + idx - 500);
    if (idx >= 18 && size_t(idx - 18) < t.size()) return t[size_t(idx - 18)];
    if (idx >= 18) return uint16_t(461 + (idx - 18 - t.size()));  // beyond the factory range: continue the sequence
    return uint16_t(idx);
}

uint16_t playLogPeriod(uint32_t sr) {
    if (sr == 0) return 65535;
    return uint16_t(std::max(0L, std::lround(63132.0 - std::log2(double(sr)) * 3072.0)));
}

std::vector<uint8_t> buildEsli(const Sample& s, uint16_t idx, uint16_t importNum, uint32_t dataBytes, int channels, uint32_t sr) {
    std::vector<uint8_t> e(kEsliSize, 0);
    const uint32_t blockAlign = uint32_t(2 * channels);
    setU16(&e[oIndex], idx);
    for (size_t i = 0; i < 16 && i < s.name.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(s.name[i]);
        e[oName + i] = (c >= 32 && c < 127) ? c : '_';
    }
    setU16(&e[oCategory], s.category);
    setU16(&e[oImportNum], importNum);
    std::memcpy(&e[oFix22], kFix16_22, sizeof kFix16_22);
    setU16(&e[oPlayPeriod], playLogPeriod(sr));
    setU16(&e[oPlayVolume], s.playVolume);
    setU32(&e[oStartAddr], 0);
    const uint32_t endOff = dataBytes - blockAlign;  // device convention: end = last frame's byte offset
    const uint32_t loopOff = s.oneShot ? endOff : std::min(endOff, s.loopStartFrame * blockAlign);
    setU32(&e[oLoopStart], loopOff);
    setU32(&e[oEnd], endOff);
    e[oOneShot] = s.oneShot ? 1 : 0;
    setU32(&e[oDataSize], dataBytes);
    e[oUseChan0] = 1;
    e[oStereo] = channels == 2 ? 1 : 0;
    e[oPlus12] = s.plus12dB ? 1 : 0;
    std::memcpy(&e[oFix67], kFix43_48, sizeof kFix43_48);
    setU32(&e[oRate], sr);
    e[oTune] = uint8_t(std::clamp<int>(s.tune, -63, 63));
    setU16(&e[oIndex1], idx);

    const size_t n = std::min(s.slices.size(), kMaxSlices);
    for (size_t i = 0; i < n; ++i) {
        uint8_t* p = &e[oSlices + i * 16];
        setU32(p, s.slices[i].start);
        setU32(p + 4, s.slices[i].length);
        setU32(p + 8, std::max<uint32_t>(1, s.slices[i].attackLength));
        setU32(p + 12, s.slices[i].amplitude);
    }
    if (n > 0) {
        uint8_t steps = s.sliceSteps;
        if (steps != 16 && steps != 32 && steps != 64) steps = 16;
        while (steps < n && steps < 64) steps = uint8_t(steps * 2);
        int active = 0;
        for (size_t i = 0; i < 64; ++i) {
            const bool on = i < steps && i < n;
            e[oSteps + i] = on ? uint8_t(i) : 0xFF;  // -1 = Off
            active += on ? 1 : 0;
        }
        e[oNumSteps] = steps;
        e[oBeat] = s.beat;
        e[oNumActive] = uint8_t(active);
    }
    return e;
}

std::vector<uint8_t> buildSampleWav(const Sample& in, uint16_t idx, uint16_t importNum, const ExportOptions& opt,
                                    std::vector<std::string>* warnings) {
    if (in.audio.empty()) throw Error("ES2: sample '" + in.name + "' is empty (the device rejects empty samples)");
    AudioBuffer a = in.audio;
    if (a.channels() > 2) a.data.resize(2);
    if (opt.forceMono && a.channels() == 2) {
        AudioBuffer m(1, 0, a.sampleRate);
        m.data[0] = a.mono();
        a = std::move(m);
    }
    const double srcRate = a.sampleRate;
    const bool keepRate = in.nativeRate;
    if (!keepRate && std::fabs(srcRate - opt.targetRate) > 0.5) a = dsp::resample(a, opt.targetRate);
    const double ratio = a.sampleRate / srcRate;
    if (opt.normalize) dsp::normalizePeak(a, opt.normalizeDb);
    // A 12-bit bake must reach the device as 12-bit values in the 16-bit container: any gain/mono/rate change
    // above moved it off its grid, so snap it back (the +12 dB flag is a playback gain, the PCM is untouched).
    if (in.quantizedBits > 0 && in.quantizedBits < 16) {
        const float q = float(1 << (in.quantizedBits - 1));
        for (auto& c : a.data) for (float& x : c) x = std::clamp(std::round(x * q) / q, -1.f, (q - 1.f) / q);
    }

    const int ch = a.channels();
    const uint32_t sr = uint32_t(std::lround(a.sampleRate));
    const auto pcm = toPcm16(a, opt.dither && !in.alreadyQuantized, 0x2545F491u ^ idx);
    const uint32_t dataBytes = uint32_t(pcm.size() * 2);

    Sample s = in;
    if (std::fabs(ratio - 1.0) > 1e-9) {
        s.loopStartFrame = uint32_t(std::lround(s.loopStartFrame * ratio));
        for (Slice& sl : s.slices) {
            sl.start = uint32_t(std::lround(sl.start * ratio));
            sl.length = uint32_t(std::lround(sl.length * ratio));
            sl.attackLength = uint32_t(std::max(1L, std::lround(sl.attackLength * ratio)));
        }
    }
    const uint32_t frames = uint32_t(a.frames());
    if (s.slices.size() > kMaxSlices) {
        if (warnings) warnings->push_back(s.name + ": " + std::to_string(s.slices.size()) + " slices, ES2 keeps the first 64");
        s.slices.resize(kMaxSlices);
    }
    for (Slice& sl : s.slices) {
        sl.start = std::min(sl.start, frames ? frames - 1 : 0);
        sl.length = std::min(sl.length, frames - sl.start);
        sl.attackLength = std::min(sl.attackLength, std::max<uint32_t>(1, sl.length));
    }
    const auto esli = buildEsli(s, idx, importNum, dataBytes, ch, sr);

    std::vector<uint8_t> v;
    v.reserve(44 + dataBytes + 8 + 8 + kEsliSize);
    putTag(v, "RIFF");
    putU32(v, 0);
    putTag(v, "WAVE");
    putTag(v, "fmt ");
    putU32(v, 16);
    putU16(v, 1);
    putU16(v, uint16_t(ch));
    putU32(v, sr);
    putU32(v, sr * uint32_t(ch) * 2);
    putU16(v, uint16_t(ch * 2));
    putU16(v, 16);
    putTag(v, "data");
    putU32(v, dataBytes);
    for (int16_t x : pcm) putU16(v, uint16_t(x));
    putTag(v, "korg");
    putU32(v, uint32_t(8 + kEsliSize));
    putTag(v, "esli");
    putU32(v, uint32_t(kEsliSize));
    v.insert(v.end(), esli.begin(), esli.end());
    setU32(&v[4], uint32_t(v.size() - 8));
    return v;
}

ExportReport writeSampleAll(const std::string& path, std::vector<Sample> samples, const ExportOptions& opt) {
    ExportReport rep;
    std::map<uint16_t, std::vector<uint8_t>> slots;
    if (!opt.mergeWith.empty())
        for (auto& [idx, entry] : readSampleAll(opt.mergeWith)) slots[idx] = std::move(entry.riff);

    // Assign numbers: explicit first (validated), then auto from #501 upward into free slots.
    for (const Sample& s : samples)
        if (s.number != 0 && (s.number < 19 || s.number > kLastSample))
            throw Error("ES2 sample number " + std::to_string(s.number) + " out of range 19..999");
    std::vector<bool> taken(kSlotCount, false);
    for (const auto& [idx, r] : slots) taken[idx] = true;
    for (const Sample& s : samples) if (s.number) taken[size_t(s.number - 1)] = true;
    int next = kFirstUserSample;
    for (Sample& s : samples) {
        if (s.number) continue;
        while (next <= kLastSample && taken[size_t(next - 1)]) ++next;
        if (next > kLastSample) throw Error("ES2: no free user slots left (501..999)");
        s.number = next;
        taken[size_t(next - 1)] = true;
    }
    for (const Sample& s : samples) {
        const uint16_t idx = uint16_t(s.number - 1);
        if (slots.count(idx) && !opt.mergeWith.empty()) rep.warnings.push_back("slot " + std::to_string(s.number) + " replaced");
        slots[idx] = buildSampleWav(s, idx, importNumberFor(idx), opt, &rep.warnings);
        rep.slotsWritten.push_back(s.number);
    }
    // Normalise import numbers for every slot (merged ones too) and total the memory.
    for (auto& [idx, riff] : slots) {
        const size_t e = findEsli(riff);
        if (e == std::string::npos) { rep.warnings.push_back("slot " + std::to_string(idx + 1) + " has no esli chunk"); continue; }
        setU16(&riff[e + oImportNum], importNumberFor(idx));
        rep.memoryUsed += getU32(&riff[e + oDataSize]);
        if (riff.size() & 1) riff.push_back(0);
    }
    if (rep.memoryUsed > kMemoryBudget) {
        const std::string msg = "ES2 memory overflow: " + std::to_string(rep.memoryUsed) + " / " + std::to_string(kMemoryBudget) +
                                " bytes (try mono, nativeRate 26 kHz crush, or tail cuts)";
        if (opt.strictMemory) throw Error(msg);
        rep.warnings.push_back(msg);
    }

    std::vector<uint8_t> out(kHeaderSize, 0);
    std::memcpy(out.data(), kMagic, sizeof kMagic);
    for (const auto& [idx, riff] : slots) {  // std::map → ascending index order, like the device
        setU32(&out[16 + size_t(idx) * 4], uint32_t(out.size()));
        out.insert(out.end(), riff.begin(), riff.end());
    }
    rep.fileBytes = out.size();
    writeFileAtomic(path, out);
    return rep;
}

std::map<uint16_t, ParsedEntry> readSampleAll(const std::string& path) {
    const auto d = readFileBytes(path);
    if (d.size() < kHeaderSize || std::memcmp(d.data(), kMagic, 14) != 0) throw Error("not an e2sSample.all file: " + path);
    std::map<uint16_t, ParsedEntry> out;
    for (size_t i = 0; i < kSlotCount; ++i) {
        const uint32_t off = getU32(&d[16 + i * 4]);
        if (!off) continue;
        if (off + 8 > d.size() || std::memcmp(&d[off], "RIFF", 4) != 0) throw Error("bad RIFF at slot " + std::to_string(i + 1));
        const uint32_t sz = getU32(&d[off + 4]);
        if (off + 8 + size_t(sz) > d.size()) throw Error("truncated sample at slot " + std::to_string(i + 1));
        ParsedEntry e;
        e.riff.assign(d.begin() + off, d.begin() + off + 8 + sz);
        const size_t es = findEsli(e.riff);
        if (es != std::string::npos) {
            const uint8_t* p = &e.riff[es];
            e.name.assign(reinterpret_cast<const char*>(p + oName), strnlen(reinterpret_cast<const char*>(p + oName), 16));
            e.category = getU16(p + oCategory);
            e.sampleRate = getU32(p + oRate);
            e.dataBytes = getU32(p + oDataSize);
            e.stereo = p[oStereo] != 0;
            e.oneShot = p[oOneShot] != 0;
            e.plus12dB = p[oPlus12] != 0;
            e.numSlices = p[oNumActive];
        }
        out[uint16_t(i)] = std::move(e);
    }
    return out;
}

}  // namespace maxdesk::es2
