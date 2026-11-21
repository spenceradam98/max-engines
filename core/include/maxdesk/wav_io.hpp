// MaxDesk core — WAV/AIFF decode, WAV encode, raw RIFF helpers.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "maxdesk/audio_buffer.hpp"

namespace maxdesk {

struct AudioFileInfo {
    std::string container;  // "wav" | "aiff" | "aifc" | "" (unsupported by core)
    int channels = 0;
    double sampleRate = 0;
    int bitDepth = 0;
    bool isFloat = false;
    uint64_t frames = 0;
    bool needsAppDecoder = false;  // FLAC/MP3/OGG etc. — decoded by the JUCE layer
};

/// A raw RIFF chunk to append when encoding (e.g. 'korg', 'smpl', 'cue ').
struct RiffChunk {
    std::string id;  // exactly 4 chars
    std::vector<uint8_t> bytes;
};

std::vector<uint8_t> readFileBytes(const std::string& path);
/// Writes to `path.tmp` then renames — readers (Max Tracker watchers) never see partial files.
void writeFileAtomic(const std::string& path, const std::vector<uint8_t>& bytes);
void writeFileAtomic(const std::string& path, const std::string& text);

/// Header-only probe (fast; used by the crawler). Never throws for unknown formats.
AudioFileInfo probeAudioFile(const std::string& path);

AudioBuffer decodeWav(const uint8_t* data, size_t size, AudioFileInfo* info = nullptr);
AudioBuffer decodeAiff(const uint8_t* data, size_t size, AudioFileInfo* info = nullptr);
/// Where the PCM lives inside a WAV/AIFF/raw-CDDA file (found by walking chunk headers with seeks only).
struct PcmLayout {
    uint64_t dataOffset = 0, dataBytes = 0;
    int channels = 0, bits = 0;
    bool isFloat = false, bigEndian = false;
    double sampleRate = 0;
    uint64_t frames() const { return channels && bits ? dataBytes / (uint64_t(channels) * uint64_t((bits + 7) / 8)) : 0; }
};
/// rawCdda: headerless 44.1 kHz / 16-bit / stereo little-endian (.bin tracks referenced by CUE sheets).
PcmLayout locatePcm(const std::string& path, bool rawCdda = false);
/// Bounded-memory read of frames [start, start+count) — never loads the whole file (long sample-CD rips).
AudioBuffer readAudioRegion(const std::string& path, uint64_t startFrame, uint64_t frameCount, bool rawCdda = false,
                            AudioFileInfo* info = nullptr);
AudioBuffer decodePcmBlock(const uint8_t* pcm, size_t bytes, int channels, int bits, bool isFloat, bool bigEndian, double sr);

/// Dispatches on magic bytes. Formats core can't read (MP3, FLAC, OGG, M4A …) go to the decoder installed with
/// setExternalDecoder (the app's JUCE layer). Throws maxdesk::Error for unsupported/corrupt files.
AudioBuffer readAudioFile(const std::string& path, AudioFileInfo* info = nullptr);
/// Installed once at start-up by the app; must be thread-safe (scans decode on worker threads).
using ExternalDecoder = std::function<AudioBuffer(const std::string& path, AudioFileInfo* info)>;
void setExternalDecoder(ExternalDecoder d);
bool hasExternalDecoder();

struct WavEncodeOptions {
    int bitDepth = 16;   // 16 or 24
    bool dither = false; // TPDF dither on requantisation
    uint32_t ditherSeed = 0x9e3779b9u;
};

/// Encodes interleaved PCM WAV with a canonical 16-byte fmt chunk, then the extra chunks in order.
std::vector<uint8_t> encodeWav(const AudioBuffer& buf, const WavEncodeOptions& opt = {},
                               const std::vector<RiffChunk>& extra = {});
void writeWavFile(const std::string& path, const AudioBuffer& buf, const WavEncodeOptions& opt = {},
                  const std::vector<RiffChunk>& extra = {});

/// Interleaved int16 (used by hashing, ES2 packing, base64 buffers).
std::vector<int16_t> toPcm16(const AudioBuffer& buf, bool dither = false, uint32_t seed = 0x9e3779b9u);

// Little-endian helpers shared by writers.
inline void putU16(std::vector<uint8_t>& v, uint16_t x) { v.push_back(uint8_t(x)); v.push_back(uint8_t(x >> 8)); }
inline void putU32(std::vector<uint8_t>& v, uint32_t x) { for (int i = 0; i < 4; ++i) v.push_back(uint8_t(x >> (8 * i))); }
inline void putTag(std::vector<uint8_t>& v, const char* t) { v.insert(v.end(), t, t + 4); }
inline uint16_t getU16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }
inline uint32_t getU32(const uint8_t* p) { return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24); }
inline void setU16(uint8_t* p, uint16_t x) { p[0] = uint8_t(x); p[1] = uint8_t(x >> 8); }
inline void setU32(uint8_t* p, uint32_t x) { for (int i = 0; i < 4; ++i) p[i] = uint8_t(x >> (8 * i)); }

}  // namespace maxdesk
