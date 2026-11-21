// MaxDesk core — "Sample CD Slicer": RMS-gated region finding, onset slicing, zero-crossing trimming,
// and the dual-path breakbeat pipeline (unbroken master + contiguous slices + .slice manifest).
#pragma once
#include <string>
#include <vector>

#include "maxdesk/audio_buffer.hpp"
#include "maxdesk/bridge.hpp"
#include "maxdesk/categorizer.hpp"
#include "maxdesk/features.hpp"
#include "maxdesk/fingerprint.hpp"
#include "maxdesk/onset.hpp"

namespace maxdesk {

enum class SliceMode {
    Auto,          // gate regions; each region becomes a hit or (if rhythmic) a loop
    OneShotsOnly,  // gate regions; never treat as loops
    SingleLoop     // the whole file (trimmed) is one loop — e.g. a break the user dragged in
};

struct SlicerOptions {
    SliceMode mode = SliceMode::Auto;
    // Gate
    float silenceThresholdDb = -48.f;  // relative to file peak
    float noiseFloorMarginDb = 6.f;    // gate never sits below noiseFloor + margin
    float minSilenceMs = 150.f;        // shorter gaps are bridged (flams, drags, stutters)
    float minHitMs = 25.f;
    float tailThresholdDb = -62.f;     // relative to file peak; tails extend down to here
    // Edges
    float preRollMs = 0.5f;
    float zeroCrossRadiusMs = 3.f;
    float fadeInMs = 0.f;              // 0 keeps transients pristine (start is zero-crossing snapped)
    float fadeOutMs = 1.5f;            // guards stereo files whose channels don't cross zero together
    // Loop detection
    float loopMinSec = 0.9f;
    int loopMinOnsets = 4;
    float loopMinBpmConf = 0.25f;
    double bpmMin = 70, bpmMax = 180;
    bool quantizeLoopLength = true;
    float quantizeTolerance = 0.04f;   // fraction of a beat-count
    size_t maxSlicesPerLoop = 64;      // Korg ES2 limit
    OnsetOptions onset;
};

struct Region {
    size_t start = 0, end = 0;  // source frames, [start, end)
    float peakDb = -240;
    bool startOnZeroCrossing = false, endOnZeroCrossing = false;
};

struct BreakSlice {
    Region region;
    float strength = 0;
    std::string cls = "perc";  // kick | snare | hat | perc
    float confidence = 0;
    double beatPosition = 0;
};

struct LoopAnalysis {
    Region master;
    bool lengthQuantized = false;
    double bpm = 0;
    float bpmConfidence = 0;
    double beats = 0;
    std::vector<BreakSlice> slices;
};

struct SliceAnalysis {
    double sampleRate = 0;
    int channels = 0;
    size_t frames = 0;
    float gateDb = 0, noiseFloorDb = 0;  // absolute dBFS actually used
    std::vector<Region> hits;
    std::vector<LoopAnalysis> loops;
};

class Slicer {
public:
    explicit Slicer(SlicerOptions opt = {}) : opt_(std::move(opt)) {}
    SliceAnalysis analyze(const AudioBuffer& src) const;
    /// Onset-slice a known loop region (also used by the UI when the user drags loop bounds).
    LoopAnalysis analyzeLoop(const AudioBuffer& src, Region r) const;
    const SlicerOptions& options() const { return opt_; }

private:
    SlicerOptions opt_;
};

/// Extracts a region as its own buffer, applying the configured fades.
AudioBuffer renderRegion(const AudioBuffer& src, const Region& r, const SlicerOptions& opt);

struct SlicedItem {
    std::string file;
    Region region;            // absolute frames in the source
    Features features;
    Classification cls;
    uint64_t pcmHash = 0;
    Fingerprint fingerprint;
    std::string manifest;    // loops: the .slice manifest
    double bpm = 0;
    double sampleRate = 0;
    int channels = 0;
    size_t frames = 0;
};

struct SliceOutput {
    std::string dir;
    std::vector<std::string> hitFiles, masterFiles, sliceFiles, manifests;
    std::vector<SlicedItem> hits, loops;  // analysed items, so the library can index without re-reading
};

/// Lets very long sources be written chunk by chunk with continuous numbering and absolute frame offsets.
struct SliceOutputContext {
    uint64_t frameOffset = 0;      // where `src` starts within the original source
    uint64_t sourceFrames = 0;     // total source length (0 = src.frames())
    size_t hitBase = 0, loopBase = 0;
    std::string sourceKey;         // identity for the output folder (defaults to sourcePath; CUE tracks add "#NN")
    std::string displayStem;       // file-name stem (defaults to the source stem)
    std::string hintPath;          // path whose folder/file/track-title tokens guide categorisation (defaults to sourceKey)
};

/// .slice map for a loop (MAXBANK_FORMAT v1): frames relative to the master, names K1/S1/H1/P1 by class.
bridge::SliceMap makeSliceMap(const LoopAnalysis& loop, double sampleRate);

/// Writes the dual-path layout under workspace/slices/<stem>-<hash8>/ (see ARCHITECTURE.md §4).
/// The source file is never modified.
SliceOutput writeSliceOutput(const AudioBuffer& src, const SliceAnalysis& a, const std::string& sourcePath,
                             const std::string& workspaceDir, const SlicerOptions& opt,
                             const Categorizer& categorizer = Categorizer(), const SliceOutputContext& ctx = {});

}  // namespace maxdesk
