#include "maxdesk/autosampler.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>

#include "maxdesk/bridge.hpp"
#include "maxdesk/dsp.hpp"
#include "maxdesk/features.hpp"
#include "maxdesk/wav_io.hpp"

namespace fs = std::filesystem;

namespace maxdesk {

// ---- Reference synth ----------------------------------------------------------------------------------------
void ReferenceSynth::reset() {
    voices_.clear();
    delayL_.assign(size_t(latency_), 0.f);
    delayR_.assign(size_t(latency_), 0.f);
}

void ReferenceSynth::process(float* const* out, int frames, const std::vector<MidiMsg>& events) {
    size_t ev = 0;
    const double att = 1.0 - std::exp(-1.0 / (0.002 * sr_)), dec = std::exp(-1.0 / (0.25 * sr_)), rel = std::exp(-1.0 / (0.08 * sr_));
    for (int i = 0; i < frames; ++i) {
        while (ev < events.size() && events[ev].offset <= i) {
            const MidiMsg& m = events[ev++];
            const uint8_t type = m.status & 0xF0;
            if (type == 0x90 && m.data2 > 0) {
                Voice v;
                v.note = m.data1;
                v.vel = m.data2 / 127.f;
                voices_.push_back(v);
            } else if (type == 0x80 || (type == 0x90 && m.data2 == 0)) {
                for (Voice& v : voices_) if (v.note == m.data1) v.releasing = true;
            }
        }
        double l = 0, r = 0;
        for (Voice& v : voices_) {
            const double f0 = 440.0 * std::pow(2.0, (v.note - 69) / 12.0);
            const double det[3] = {1.0, 1.0059, 0.9942};
            double s = 0;
            for (int k = 0; k < 3; ++k) {
                v.phase[k] += f0 * det[k] / sr_;
                v.phase[k] -= std::floor(v.phase[k]);
                s += 2.0 * v.phase[k] - 1.0;
            }
            if (v.releasing) v.env *= rel;
            else if (!v.attackDone) { v.env += (1.0 - v.env) * att; if (v.env > 0.999) v.attackDone = true; }
            else v.env = 0.35 + (v.env - 0.35) * dec;  // decay to sustain
            const double y = s / 3.0 * v.env * (0.25 + 0.75 * v.vel * v.vel) * 0.5;
            l += y;
            r += y * 0.97;
        }
        voices_.erase(std::remove_if(voices_.begin(), voices_.end(), [](const Voice& v) { return v.releasing && v.env < 1e-6; }), voices_.end());
        if (latency_ > 0) {  // emulate plugin delay so latency compensation is exercised
            delayL_.push_back(float(l));
            delayR_.push_back(float(r));
            l = delayL_.front(); r = delayR_.front();
            delayL_.erase(delayL_.begin());
            delayR_.erase(delayR_.begin());
        }
        out[0][i] = float(l);
        if (outputChannels() > 1) out[1][i] = float(r);
    }
}

// ---- Auto sampler -------------------------------------------------------------------------------------------
namespace {

AudioBuffer renderOne(IInstrumentHost& host, const AutoSamplePlan& plan, int note, int vel, bool& truncated) {
    const int ch = std::max(1, std::min(2, host.outputChannels()));
    const int B = std::max(32, plan.blockSize);
    std::vector<std::vector<float>> block(size_t(host.outputChannels()), std::vector<float>(size_t(B)));
    std::vector<float*> ptrs;
    for (auto& b : block) ptrs.push_back(b.data());
    auto render = [&](int frames, const std::vector<MidiMsg>& ev) { host.process(ptrs.data(), frames, ev); };

    host.reset();
    for (int left = int(plan.flushSec * plan.sampleRate); left > 0; left -= B) render(std::min(B, left), {});

    const int lat = std::max(0, host.latencySamples());
    const uint8_t chan = uint8_t(plan.midiChannel & 0x0F);
    const size_t holdFrames = size_t(plan.holdSec * plan.sampleRate);
    const size_t maxFrames = holdFrames + size_t(plan.maxTailSec * plan.sampleRate) + size_t(lat);
    AudioBuffer cap(ch, 0, plan.sampleRate);
    for (auto& c : cap.data) c.reserve(maxFrames);

    size_t t = 0;
    bool off = false;
    float runPeak = 0;
    size_t quietFrames = 0;
    const size_t quietNeeded = size_t(0.06 * plan.sampleRate);
    truncated = true;
    while (t < maxFrames) {
        std::vector<MidiMsg> ev;
        if (t == 0) ev.push_back({0, uint8_t(0x90 | chan), uint8_t(note), uint8_t(vel)});
        if (!off && t + size_t(B) > holdFrames) {
            ev.push_back({int(holdFrames - t), uint8_t(0x80 | chan), uint8_t(note), 0});
            off = true;
        }
        render(B, ev);
        for (int i = 0; i < B; ++i) {
            float m = 0;
            for (int c = 0; c < ch; ++c) { cap.data[size_t(c)].push_back(block[size_t(c)][size_t(i)]); m = std::max(m, std::fabs(block[size_t(c)][size_t(i)])); }
            runPeak = std::max(runPeak, m);
            const bool afterOff = t + size_t(i) > holdFrames + size_t(lat);
            if (afterOff && runPeak > 0 && m < runPeak * dbToGain(plan.tailSilenceDb)) ++quietFrames; else quietFrames = 0;
        }
        t += size_t(B);
        if (quietFrames >= quietNeeded) { truncated = false; break; }
    }
    // Latency compensation: drop the plugin's reported delay from the front.
    if (lat > 0) cap = cap.region(size_t(lat), cap.frames());
    return cap;
}

void trimCapture(AudioBuffer& a, float tailDb) {
    const float pk = a.peak();
    if (pk <= 0) return;
    const float startThr = pk * dbToGain(-60.f), endThr = pk * dbToGain(tailDb);
    size_t s = 0, e = a.frames();
    auto lvl = [&](size_t i) { float m = 0; for (const auto& c : a.data) m = std::max(m, std::fabs(c[i])); return m; };
    while (s < e && lvl(s) < startThr) ++s;
    while (e > s && lvl(e - 1) < endThr) --e;
    s = dsp::snapToZeroCrossing(a, s, size_t(a.sampleRate * 0.002), true);
    const size_t fade = std::min<size_t>(size_t(a.sampleRate * 0.005), e - s);
    a = a.region(s, std::min(a.frames(), e + fade));
    dsp::fadeOut(a, fade);
}

}  // namespace

AutoSampleResult runAutoSampler(IInstrumentHost& host, const AutoSamplePlan& planIn, const std::string& outputDir,
                                const std::function<void(size_t, size_t)>& progress, const std::atomic<bool>* cancel) {
    AutoSamplePlan plan = planIn;
    if (plan.velocities.empty()) plan.velocities = {127};
    if (plan.velocities.size() > 4) {
        plan.velocities.resize(4);
    }
    std::sort(plan.velocities.begin(), plan.velocities.end());
    for (int& v : plan.velocities) v = std::clamp(v, 1, 127);
    std::vector<int> notes;
    if (plan.mode == AutoSamplePlan::Mode::Hit) notes = {std::clamp(plan.hitNote, 0, 127)};
    else for (int n = std::clamp(plan.lowNote, 0, 127); n <= std::clamp(plan.highNote, 0, 127); n += std::max(1, plan.noteStep)) notes.push_back(n);

    AutoSampleResult res;
    res.outputDir = outputDir;
    if (planIn.velocities.size() > 4) res.warnings.push_back("only 4 velocity layers are kept (pad/zone limit)");
    host.prepare(plan.sampleRate, plan.blockSize);
    const size_t total = notes.size() * plan.velocities.size();
    size_t done = 0;
    for (size_t ni = 0; ni < notes.size(); ++ni) {
        for (size_t vi = 0; vi < plan.velocities.size(); ++vi) {
            if (cancel && cancel->load()) { res.warnings.push_back("cancelled"); goto finished; }
            CapturedSample c;
            c.note = notes[ni];
            c.velocity = plan.velocities[vi];
            c.audio = renderOne(host, plan, c.note, c.velocity, c.tailTruncated);
            res.renderSeconds += plan.flushSec + c.audio.durationSec();
            trimCapture(c.audio, plan.tailSilenceDb);
            if (c.audio.peak() < 1e-6f) {
                res.warnings.push_back("silent capture: " + midiNoteName(c.note) + " v" + std::to_string(c.velocity));
                ++done;
                continue;
            }
            if (c.tailTruncated) res.warnings.push_back(midiNoteName(c.note) + " v" + std::to_string(c.velocity) + ": tail cut at maxTailSec");
            // Zones: halfway between neighbouring sampled notes; velocity bands split at the midpoints.
            c.keyLow = ni == 0 ? 0 : (notes[ni - 1] + notes[ni]) / 2 + 1;
            c.keyHigh = ni + 1 == notes.size() ? 127 : (notes[ni] + notes[ni + 1]) / 2;
            c.velLow = vi == 0 ? 1 : (plan.velocities[vi - 1] + plan.velocities[vi]) / 2 + 1;
            c.velHigh = vi + 1 == plan.velocities.size() ? 127 : (plan.velocities[vi] + plan.velocities[vi + 1]) / 2;
            res.samples.push_back(std::move(c));
            if (progress) progress(++done, total);
        }
    }
finished:
    // Normalisation: Global keeps the instrument's dynamics across keys and velocities.
    if (plan.normalize == AutoSamplePlan::Normalize::Global) {
        float pk = 0;
        for (const auto& c : res.samples) pk = std::max(pk, c.audio.peak());
        if (pk > 0) for (auto& c : res.samples) c.audio.applyGain(dbToGain(plan.normalizeDb) / pk);
    } else if (plan.normalize == AutoSamplePlan::Normalize::PerNote) {
        for (int n : notes) {
            float pk = 0;
            for (const auto& c : res.samples) if (c.note == n) pk = std::max(pk, c.audio.peak());
            if (pk > 0) for (auto& c : res.samples) if (c.note == n) c.audio.applyGain(dbToGain(plan.normalizeDb) / pk);
        }
    }

    fs::create_directories(fs::u8path(outputDir));
    WavEncodeOptions wo;
    wo.bitDepth = plan.bitDepth == 16 ? 16 : 24;
    wo.dither = wo.bitDepth == 16;
    bridge::MaxBank bank;
    bank.name = (plan.namePrefix + " " + host.name()).substr(0, bridge::kBankNameChars);
    bank.id = bridge::slug(plan.namePrefix + "-" + host.name());
    bank.category = plan.categoryHint ? bridge::trackerCategory(*plan.categoryHint) : "Resampled";
    bank.description = "Auto-sampled in MaxDesk RESAMPLE deck from " + host.name();
    const Categorizer cat;
    char nm[160];
    for (auto& c : res.samples) {
        const std::string prefix = plan.namePrefix.empty() ? "Resample" : plan.namePrefix;
        std::snprintf(nm, sizeof nm, "%s_%s_v%03d.wav", prefix.c_str(), midiNoteName(c.note).c_str(), c.velocity);
        for (char& ch : nm) if (ch == '#') ch = 's';  // "C#3" → "Cs3": safe on every filesystem / sampler
        c.name = fs::u8path(nm).stem().u8string();
        c.path = (fs::u8path(outputDir) / nm).u8string();
        writeWavFile(c.path, c.audio, wo);
        bridge::BankSample s;
        s.id = bridge::slug(c.name);
        s.name = (bridge::noteName(c.note) + " V" + std::to_string(c.velocity)).substr(0, bridge::kSlotNameChars);
        const Category cc = plan.categoryHint ? *plan.categoryHint : cat.classify(extractFeatures(c.audio), c.path).best;
        s.category = bridge::trackerCategory(cc);
        s.tags = {"resampled", host.name(), "vel " + std::to_string(c.velocity)};
        s.rootNote = c.note;  // the played note is known exactly: the tracker pitches chromatically from it
        s.mode = "oneshot";
        s.slot = int(bank.samples.size() + 1);
        s.sourcePath = c.path;
        bank.samples.push_back(s);
    }
    if (bank.samples.size() > bridge::kMaxSlots) {
        res.warnings.push_back(std::to_string(bank.samples.size()) + " captures: a bank holds 48 slots; the package keeps the first 48 "
                               "(all WAVs stay on disk)");
        bank.samples.resize(bridge::kMaxSlots);
    }
    if (!bank.samples.empty()) {
        res.bank = bank;
        res.bankPath = bridge::writePackage(bank, (fs::u8path(outputDir) / (bridge::slug(bank.name) + ".zip")).u8string()).path;
    }
    return res;
}

}  // namespace maxdesk
