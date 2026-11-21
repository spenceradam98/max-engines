// MaxDesk core — Korg Electribe Sampler (electribe2 sampler / ES2) e2sSample.all exporter.
//
// File layout (little-endian):
//   0x0000  "e2s sample all" 0x1A 0x00                       16 bytes
//   0x0010  uint32 offset[1020], indexed by zero-based sample number (0 = empty)   → header ends at 0x1000
//   0x1000  RIFF/WAVE files back to back: 'fmt ' (PCM16, mono|stereo) · 'data' · 'korg' { 'esli' [1172] }
// The esli layout follows the community reverse-engineering in Oe2sSLE / e2sEdit (see ARCHITECTURE.md §6).
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "maxdesk/audio_buffer.hpp"

namespace maxdesk::es2 {

enum Category : uint16_t {
    Analog = 0, AudioIn, Kick, Snare, Clap, HiHat, Cymbal, Hits, Shots, Voice, SE, FX, Tom, Perc, Phrase, Loop, PCM, User
};
const char* categoryName(uint16_t c);

constexpr size_t kHeaderSize = 0x1000;
constexpr size_t kSlotCount = 1020;
constexpr size_t kEsliSize = 1172;
constexpr size_t kMaxSlices = 64;
constexpr uint32_t kMemoryBudget = 26214396;  // total PCM bytes the device accepts
constexpr int kFirstUserSample = 501, kLastSample = 999;

struct Slice {
    uint32_t start = 0, length = 0;   // frames, relative to sample start
    uint32_t attackLength = 1;        // frames from start to the slice's peak (+1)
    uint32_t amplitude = 65535;
};

struct Sample {
    int number = 0;                   // 1-based as displayed (501..999 for user samples); 0 = auto-assign
    std::string name;                 // ASCII, truncated to 16
    uint16_t category = User;
    AudioBuffer audio;                // already printed; converted to 16-bit here
    bool oneShot = true;
    uint32_t loopStartFrame = 0;      // used when !oneShot
    bool plus12dB = true;
    int8_t tune = 0;                  // -63..63
    uint16_t playVolume = 65535;
    std::vector<Slice> slices;        // ≤ 64
    uint8_t sliceSteps = 16;          // 16 | 32 | 64 (only meaningful with slices)
    uint8_t beat = 0;                 // 0 = 16, 1 = 32, 2 = 8 Tri, 3 = 16 Tri
    bool nativeRate = false;          // keep audio.sampleRate (RAM saver); otherwise resample to targetRate
    bool alreadyQuantized = false;    // bitcrushed prints: skip dither so the crush grid survives
    int quantizedBits = 0;            // bake grid (e.g. 12): re-snapped after mono / rate change / normalise
};

struct ExportOptions {
    double targetRate = 44100.0;
    bool forceMono = false;
    bool normalize = true;            // final peak normalisation pass before packing
    float normalizeDb = -0.3f;
    bool dither = true;               // TPDF when requantising to 16-bit
    bool strictMemory = true;         // throw instead of warn when over kMemoryBudget
    std::string mergeWith;            // existing e2sSample.all to keep (factory + user samples)
};

struct ExportReport {
    size_t fileBytes = 0;
    uint64_t memoryUsed = 0;          // PCM bytes across all samples (incl. merged)
    std::vector<int> slotsWritten;    // 1-based numbers of new samples
    std::vector<std::string> warnings;
};

/// Builds a complete RIFF/WAVE (with korg/esli) for one sample. `zeroIndex` = number - 1.
std::vector<uint8_t> buildSampleWav(const Sample& s, uint16_t zeroIndex, uint16_t importNum, const ExportOptions& opt,
                                    std::vector<std::string>* warnings = nullptr);
std::vector<uint8_t> buildEsli(const Sample& s, uint16_t zeroIndex, uint16_t importNum, uint32_t dataBytes, int channels,
                               uint32_t sampleRate);
/// Device-expected import number for a zero-based index (factory table < 500, 550 + n − 500 above).
uint16_t importNumberFor(uint16_t zeroIndex);
uint16_t playLogPeriod(uint32_t sampleRate);

ExportReport writeSampleAll(const std::string& path, std::vector<Sample> samples, const ExportOptions& opt = {});

struct ParsedEntry {
    std::vector<uint8_t> riff;        // raw RIFF bytes
    std::string name;
    uint16_t category = 0;
    uint32_t sampleRate = 0, dataBytes = 0;
    bool stereo = false, oneShot = true, plus12dB = false;
    int numSlices = 0;
};
/// Zero-based index → entry.
std::map<uint16_t, ParsedEntry> readSampleAll(const std::string& path);

}  // namespace maxdesk::es2
