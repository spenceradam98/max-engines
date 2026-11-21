#include "maxdesk/slicer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>

#include "maxdesk/bridge.hpp"
#include "maxdesk/dsp.hpp"
#include "maxdesk/fft.hpp"
#include "maxdesk/fingerprint.hpp"
#include "maxdesk/wav_io.hpp"

namespace fs = std::filesystem;

namespace maxdesk {
namespace {

float percentile(std::vector<float> v, float p) {
    if (v.empty()) return -240.f;
    const size_t k = std::min(v.size() - 1, size_t(p * float(v.size())));
    std::nth_element(v.begin(), v.begin() + long(k), v.end());
    return v[k];
}

float regionPeakDb(const AudioBuffer& b, size_t s, size_t e) {
    float pk = 0;
    for (const auto& ch : b.data)
        for (size_t i = s; i < e && i < ch.size(); ++i) pk = std::max(pk, std::fabs(ch[i]));
    return gainToDb(pk);
}

// Classifies a break slice by what its onset ADDS to the spectrum (after-window minus before-window), so ringing
// tails from the previous hit (a kick under a hat) don't decide the class.
std::pair<std::string, float> classifyByRise(const std::vector<float>& x, double sr, size_t start) {
    constexpr size_t N = 1024;
    static thread_local Fft fft(N);
    std::vector<float> fa(N, 0.f), fb(N, 0.f), ma, mb;
    for (size_t i = 0; i < N; ++i) {
        if (start + i < x.size()) fa[i] = x[start + i];
        if (start >= N - i && start - N + i < x.size()) fb[i] = x[start - N + i];
    }
    fft.magnitudes(fa.data(), ma);
    fft.magnitudes(fb.data(), mb);
    double low = 0, mid = 0, high = 0, midPeak = 0, midSum = 0;
    size_t midBins = 0;
    for (size_t k = 1; k < ma.size(); ++k) {
        const double hz = double(k) * sr / double(N);
        const double r = std::max(0.0, double(ma[k]) * ma[k] - double(mb[k]) * mb[k]);
        if (hz < 150) low += r;
        else if (hz < 5000) { mid += r; midPeak = std::max(midPeak, r); midSum += r; ++midBins; }
        else high += r;
    }
    const double tot = low + mid + high;
    if (tot <= 0) return {"perc", 0.f};
    const double lf = low / tot, mf = mid / tot, hf = high / tot;
    const double peaky = midBins && midSum > 0 ? midPeak / (midSum / double(midBins)) : 0;  // tonal mid → perc, noisy → snare
    if (lf >= 0.5) return {"kick", float(std::min(1.0, lf))};
    if (hf >= 0.45) return {"hat", float(std::min(1.0, hf + 0.2))};
    if (mf >= 0.4) return peaky > 60 ? std::make_pair(std::string("perc"), float(mf)) : std::make_pair(std::string("snare"), float(mf));
    return {"perc", float(std::max({lf, mf, hf}))};
}

}  // namespace

SliceAnalysis Slicer::analyze(const AudioBuffer& src) const {
    SliceAnalysis out;
    out.sampleRate = src.sampleRate;
    out.channels = src.channels();
    out.frames = src.frames();
    const auto x = src.mono();
    if (x.empty()) return out;
    const double sr = src.sampleRate;
    const float peakDb = gainToDb(src.peak());
    if (peakDb < -100.f) return out;

    const size_t win = std::max<size_t>(16, size_t(sr * 0.010)), hop = std::max<size_t>(8, size_t(sr * 0.005));
    const auto db = dsp::rmsFramesDb(x, win, hop);

    // Noise floor only counts when the file genuinely contains quiet passages (CD gaps, tape hiss); for a
    // continuous loop the 10th percentile is music and must not lift the gate.
    const float p10 = percentile(db, 0.10f), p50 = percentile(db, 0.50f);
    out.noiseFloorDb = p10;
    float gate = peakDb + opt_.silenceThresholdDb;
    if (p50 - p10 > 20.f && p10 > -200.f) gate = std::max(gate, p10 + opt_.noiseFloorMarginDb);
    gate = std::min(gate, peakDb - 30.f);
    out.gateDb = gate;
    const float tailDb = std::max(peakDb + opt_.tailThresholdDb, (p10 > -200.f && p50 - p10 > 20.f) ? p10 + 3.f : -240.f);

    // Active runs of frames.
    struct Run { size_t a, b; };  // inclusive frame indices
    std::vector<Run> runs;
    for (size_t i = 0; i < db.size(); ++i) {
        if (db[i] <= gate) continue;
        if (!runs.empty() && runs.back().b + 1 >= i) { runs.back().b = i; continue; }
        runs.push_back({i, i});
    }
    const size_t bridgeFrames = size_t(opt_.minSilenceMs / 5.f);
    std::vector<Run> merged;
    for (const Run& r : runs) {
        if (!merged.empty() && r.a - merged.back().b <= bridgeFrames) merged.back().b = r.b;
        else merged.push_back(r);
    }
    if (opt_.mode == SliceMode::SingleLoop && !merged.empty()) {
        const Run whole{merged.front().a, merged.back().b};
        merged.assign(1, whole);
    }

    const size_t zcR = size_t(sr * opt_.zeroCrossRadiusMs / 1000.0);
    const float gateLin = dbToGain(gate) * 1.41f;  // RMS → approximate peak level
    std::vector<Region> regions;
    for (size_t k = 0; k < merged.size(); ++k) {
        const Run& r = merged[k];
        // Precise start: first sample above the gate level around the first active frame.
        const size_t s0 = r.a * hop > win ? r.a * hop - win : 0;
        size_t s = s0;
        const size_t sLimit = std::min(x.size(), r.a * hop + win);
        while (s < sLimit && std::fabs(x[s]) < gateLin * 0.25f) ++s;
        const size_t pre = size_t(sr * opt_.preRollMs / 1000.0);
        s = s > pre ? s - pre : 0;
        s = dsp::snapToZeroCrossing(src, s, zcR, true);
        // End: extend through the tail, stopping before the next region.
        const size_t nextA = k + 1 < merged.size() ? merged[k + 1].a : db.size();
        size_t fb = r.b;
        while (fb + 1 < nextA && db[fb + 1] > tailDb) ++fb;
        size_t e = std::min(x.size(), fb * hop + win);
        if (k + 1 < merged.size()) e = std::min(e, merged[k + 1].a * hop);
        e = dsp::snapToZeroCrossing(src, e, zcR, true);
        if (e <= s || double(e - s) < sr * opt_.minHitMs / 1000.0) continue;
        Region reg{s, e, regionPeakDb(src, s, e), dsp::isZeroCrossing(src, s), dsp::isZeroCrossing(src, e)};
        regions.push_back(reg);
    }

    for (const Region& reg : regions) {
        const double dur = double(reg.end - reg.start) / sr;
        bool isLoop = opt_.mode == SliceMode::SingleLoop;
        if (opt_.mode == SliceMode::Auto && dur >= opt_.loopMinSec) {
            const std::vector<float> seg(x.begin() + long(reg.start), x.begin() + long(reg.end));
            const OnsetResult on = detectOnsets(seg, sr, opt_.onset);
            if (int(on.onsets.size()) >= opt_.loopMinOnsets) {
                const TempoEstimate t = estimateTempo(on.novelty, on.frameRate, dur, opt_.bpmMin, opt_.bpmMax);
                isLoop = t.confidence >= opt_.loopMinBpmConf;
            }
        }
        if (isLoop) out.loops.push_back(analyzeLoop(src, reg));
        else out.hits.push_back(reg);
    }
    return out;
}

LoopAnalysis Slicer::analyzeLoop(const AudioBuffer& src, Region r) const {
    LoopAnalysis la;
    const double sr = src.sampleRate;
    const auto xAll = src.mono();
    r.end = std::min(r.end, xAll.size());
    const std::vector<float> seg(xAll.begin() + long(r.start), xAll.begin() + long(r.end));
    const OnsetResult on = detectOnsets(seg, sr, opt_.onset);
    double dur = double(r.end - r.start) / sr;
    const TempoEstimate t = estimateTempo(on.novelty, on.frameRate, dur, opt_.bpmMin, opt_.bpmMax);
    la.bpm = t.bpm;
    la.bpmConfidence = t.confidence;
    const size_t zcR = size_t(sr * opt_.zeroCrossRadiusMs / 1000.0);

    if (opt_.quantizeLoopLength && la.bpm > 0) {
        const double beats = dur * la.bpm / 60.0;
        const double n = std::round(beats);
        if (n >= 1 && std::fabs(beats - n) / n <= opt_.quantizeTolerance) {
            // Region length is a whole number of beats: trust the cut, derive the exact tempo from it.
            la.bpm = n * 60.0 / dur;
            la.lengthQuantized = true;
        } else if (std::floor(beats) >= 2) {
            // Region carries a tail past the last whole beat: cut the master at the beat boundary.
            const double nb = std::floor(beats);
            const size_t len = size_t(std::llround(nb * 60.0 / la.bpm * sr));
            r.end = dsp::snapToZeroCrossing(src, r.start + len, zcR, false);
            dur = double(r.end - r.start) / sr;
            la.bpm = nb * 60.0 / dur;
            la.lengthQuantized = true;
        }
    }
    la.beats = dur * la.bpm / 60.0;
    r.peakDb = regionPeakDb(src, r.start, r.end);
    r.startOnZeroCrossing = dsp::isZeroCrossing(src, r.start);
    r.endOnZeroCrossing = dsp::isZeroCrossing(src, r.end);
    la.master = r;

    // Slice starts: master start + onsets (strongest first if over the limit).
    struct Cand { size_t pos; float strength; };
    std::vector<Cand> cands;
    const size_t minGap = size_t(sr * 0.02);
    for (size_t i = 0; i < on.onsets.size(); ++i) {
        const size_t p = r.start + on.onsets[i];
        if (p < r.start + minGap || p + minGap >= r.end) continue;
        cands.push_back({p, on.strengths[i]});
    }
    const size_t maxSlices = std::max<size_t>(1, opt_.maxSlicesPerLoop);
    if (cands.size() + 1 > maxSlices) {
        std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.strength > b.strength; });
        cands.resize(maxSlices - 1);
    }
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.pos < b.pos; });
    std::vector<Cand> starts{{r.start, on.strengths.empty() ? 1.f : on.strengths.front()}};
    for (const Cand& c : cands) {
        const size_t snapped = dsp::snapToZeroCrossing(src, c.pos, zcR, true);
        if (snapped > starts.back().pos + minGap) starts.push_back({snapped, c.strength});
    }

    const Categorizer cat;
    FeatureOptions fo;
    fo.key = false;
    fo.tempo = false;
    for (size_t i = 0; i < starts.size(); ++i) {
        BreakSlice bs;
        bs.region.start = starts[i].pos;
        bs.region.end = i + 1 < starts.size() ? starts[i + 1].pos : r.end;  // contiguous by construction
        bs.region.peakDb = regionPeakDb(src, bs.region.start, bs.region.end);
        bs.region.startOnZeroCrossing = dsp::isZeroCrossing(src, bs.region.start);
        bs.region.endOnZeroCrossing = dsp::isZeroCrossing(src, bs.region.end);
        bs.strength = starts[i].strength;
        bs.beatPosition = double(bs.region.start - r.start) / sr * la.bpm / 60.0;
        const auto rc = classifyByRise(xAll, sr, bs.region.start);
        bs.cls = rc.first;
        bs.confidence = rc.second;
        if (bs.confidence < 0.5f) {  // ambiguous rise: fall back to the full-feature drum classifier
            const Classification c = cat.classifyDrumSlice(extractFeatures(src.region(bs.region.start, bs.region.end), fo));
            if (c.confidence > bs.confidence) { bs.cls = drumSliceClass(c.best); bs.confidence = c.confidence; }
        }
        la.slices.push_back(bs);
    }
    return la;
}

AudioBuffer renderRegion(const AudioBuffer& src, const Region& r, const SlicerOptions& opt) {
    AudioBuffer b = src.region(r.start, r.end);
    if (opt.fadeInMs > 0) dsp::fadeIn(b, size_t(src.sampleRate * opt.fadeInMs / 1000.0));
    if (opt.fadeOutMs > 0) dsp::fadeOut(b, size_t(src.sampleRate * opt.fadeOutMs / 1000.0));
    return b;
}

bridge::SliceMap makeSliceMap(const LoopAnalysis& L, double sampleRate) {
    bridge::SliceMap m;
    m.sampleRate = sampleRate;
    m.length = L.master.end - L.master.start;
    if (L.bpm > 0) m.bpm = L.bpm;
    if (L.beats > 0) m.beats = std::round(L.beats * 1000.0) / 1000.0;
    std::map<std::string, int> counter;
    for (const BreakSlice& b : L.slices) {
        const char c = char(std::toupper(static_cast<unsigned char>(b.cls.empty() ? 'p' : b.cls[0])));  // K S H P
        const std::string letter(1, c);
        m.slices.push_back({b.region.start - L.master.start, b.region.end - L.master.start, letter + std::to_string(++counter[letter])});
    }
    return m;
}

SliceOutput writeSliceOutput(const AudioBuffer& src, const SliceAnalysis& a, const std::string& sourcePath,
                             const std::string& workspaceDir, const SlicerOptions& opt, const Categorizer& categorizer,
                             const SliceOutputContext& ctx) {
    SliceOutput out;
    const fs::path srcP = fs::u8path(sourcePath);
    const std::string key = ctx.sourceKey.empty() ? sourcePath : ctx.sourceKey;
    const std::string stem = ctx.displayStem.empty() ? srcP.stem().u8string() : ctx.displayStem;
    const std::string tag = hex64(fnv1a64(key.data(), key.size())).substr(0, 8);
    const std::string hint = ctx.hintPath.empty() ? key : ctx.hintPath;
    const fs::path dir = fs::u8path(workspaceDir) / "slices" / (stem + "-" + tag);
    out.dir = dir.u8string();
    fs::create_directories(dir);
    WavEncodeOptions wo;
    wo.bitDepth = 24;  // lossless for 16- and 24-bit sources; package/ES2 stages requantise later
    const uint64_t off = ctx.frameOffset;
    auto shifted = [off](Region r) { r.start += off; r.end += off; return r; };
    char name[256];

    for (size_t i = 0; i < a.hits.size(); ++i) {
        std::snprintf(name, sizeof name, "%s_hit_%03zu.wav", stem.c_str(), ctx.hitBase + i + 1);
        const fs::path p = dir / "hits" / name;
        const AudioBuffer hit = renderRegion(src, a.hits[i], opt);
        writeWavFile(p.u8string(), hit, wo);
        out.hitFiles.push_back(p.u8string());
        SlicedItem item;
        item.file = p.u8string();
        item.region = shifted(a.hits[i]);
        item.features = extractFeatures(hit);
        // Name hints come from the track/folder ("Kicks", "Hoover Stabs" …) — the strongest signal on sample CDs.
        item.cls = categorizer.classify(item.features, hint);
        item.pcmHash = pcmHash(hit);
        item.fingerprint = perceptualFingerprint(hit, 64);
        item.sampleRate = hit.sampleRate;
        item.channels = hit.channels();
        item.frames = hit.frames();
        out.hits.push_back(std::move(item));
    }

    for (size_t li = 0; li < a.loops.size(); ++li) {
        const LoopAnalysis& L = a.loops[li];
        std::snprintf(name, sizeof name, "%s_loop_%02zu", stem.c_str(), ctx.loopBase + li + 1);
        const std::string loopName = name;
        const fs::path masterP = dir / "loops" / (loopName + ".wav");
        // Master path: unbroken loop, no fades (it must loop seamlessly; edges are zero-crossing snapped).
        const AudioBuffer master = src.region(L.master.start, L.master.end);
        writeWavFile(masterP.u8string(), master, wo);
        out.masterFiles.push_back(masterP.u8string());

        SlicerOptions sliceOpt = opt;
        sliceOpt.fadeInMs = 0.f;
        for (size_t si = 0; si < L.slices.size(); ++si) {
            std::snprintf(name, sizeof name, "%s_s%02zu.wav", loopName.c_str(), si + 1);
            const fs::path sp = dir / "sliced_breaks" / loopName / name;
            writeWavFile(sp.u8string(), renderRegion(src, L.slices[si].region, sliceOpt), wo);
            out.sliceFiles.push_back(sp.u8string());
        }
        // .slice (MAXBANK_FORMAT v1): frames relative to the master WAV, at its rate; source relative to the .slice.
        const fs::path manifestP = dir / "sliced_breaks" / (loopName + ".slice");
        bridge::SliceMap sm = makeSliceMap(L, master.sampleRate);
        sm.source = bridge::relativeTo(masterP.u8string(), manifestP.parent_path().u8string());
        writeFileAtomic(manifestP.u8string(), bridge::toJson(sm).dump(1) + "\n");
        out.manifests.push_back(manifestP.u8string());

        SlicedItem item;
        item.file = masterP.u8string();
        item.region = shifted(L.master);
        FeatureOptions fo;
        fo.bpmMin = opt.bpmMin;
        fo.bpmMax = opt.bpmMax;
        item.features = extractFeatures(master, fo);
        item.features.bpm = L.bpm;  // the slicer's beat-quantised tempo is more exact than a fresh estimate
        item.features.bpmConfidence = L.bpmConfidence;
        item.features.beats = L.beats;
        item.cls = categorizer.classify(item.features, hint);
        if (item.cls.best != Category::Loop && item.cls.best != Category::Break) {
            item.cls.best = Category::Break;  // the slicer already established it's rhythmic
            item.cls.reasons.push_back("slicer: rhythmic region with stable tempo");
        }
        item.pcmHash = pcmHash(master);
        item.fingerprint = perceptualFingerprint(master, 64);
        item.manifest = manifestP.u8string();
        item.bpm = L.bpm;
        item.sampleRate = master.sampleRate;
        item.channels = master.channels();
        item.frames = master.frames();
        out.loops.push_back(std::move(item));
    }
    return out;
}

}  // namespace maxdesk
