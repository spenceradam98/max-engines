#include "maxdesk/print_engine.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "maxdesk/dsp.hpp"
#include "maxdesk/features.hpp"

namespace maxdesk {
namespace stages {

void trim(AudioBuffer& b, uint64_t start, uint64_t end) {
    const size_t n = b.frames();
    const size_t e = (end == 0 || end > n) ? n : size_t(end);
    const size_t s = std::min<size_t>(size_t(start), e);
    if (s == 0 && e == n) return;
    b = b.region(s, e);
}

void reverse(AudioBuffer& b) {
    for (auto& ch : b.data) std::reverse(ch.begin(), ch.end());
}

void transientShape(AudioBuffer& b, const TransientShaperParams& p) {
    if (std::fabs(p.punch) < 1e-3f && std::fabs(p.sustain) < 1e-3f) return;
    const double sr = b.sampleRate;
    dsp::EnvFollower fastA, slowA, fastS, slowS, gainSmooth;
    fastA.set(0.5, 60.0, sr);   // attack detector: fast vs slow attack, same release
    slowA.set(20.0, 60.0, sr);
    fastS.set(1.0, 40.0, sr);   // sustain detector: same attack, fast vs slow release
    slowS.set(1.0, 350.0, sr);
    constexpr float kRangeDb = 15.f;
    const size_t n = b.frames();
    float g = 1.f;
    const double smooth = std::exp(-1.0 / (0.0005 * sr));  // 0.5 ms gain smoothing
    for (size_t i = 0; i < n; ++i) {
        float lvl = 0;
        for (const auto& ch : b.data) lvl = std::max(lvl, std::fabs(ch[i]));  // linked stereo
        const float fa = fastA.process(lvl), sa = slowA.process(lvl);
        const float fs = fastS.process(lvl), ss = slowS.process(lvl);
        const float att = fa > 1e-9f ? std::clamp((fa - sa) / fa, 0.f, 1.f) : 0.f;
        const float sus = ss > 1e-9f ? std::clamp((ss - fs) / ss, 0.f, 1.f) : 0.f;
        const float targetDb = kRangeDb * (p.punch * att + p.sustain * sus);
        const float target = dbToGain(targetDb);
        g = float(target + smooth * (g - target));
        for (auto& ch : b.data) ch[i] *= g;
    }
}

double filterCutoffHz(float pos) {
    const double a = std::clamp(double(std::fabs(pos)), 0.0, 1.0);
    // LPF sweeps 20 kHz → 20 Hz as pos goes 0 → -1; HPF sweeps 20 Hz → 20 kHz as pos goes 0 → +1.
    return pos < 0 ? 20000.0 * std::pow(20.0 / 20000.0, a) : 20.0 * std::pow(20000.0 / 20.0, a);
}

void biFilter(AudioBuffer& b, const BiFilterParams& p) {
    if (std::fabs(p.position) < 0.02f) return;  // centre detent = bypass
    const auto mode = p.position < 0 ? dsp::Svf::Mode::LowPass : dsp::Svf::Mode::HighPass;
    const double fc = filterCutoffHz(p.position);
    const int stagesN = p.slope >= 24 ? 2 : 1;
    for (auto& ch : b.data) {
        for (int s = 0; s < stagesN; ++s) {
            dsp::Svf f;
            // Resonance only on the last stage so 24 dB mode doesn't double the peak.
            f.set(mode, fc, s == stagesN - 1 ? p.resonance : 0.0, b.sampleRate);
            for (float& x : ch) x = f.process(x);
        }
    }
}

void decay(AudioBuffer& b, float t60Ms) {
    if (t60Ms <= 0) return;
    // Envelope starts at the peak so the attack is untouched.
    size_t peakAt = 0;
    float pk = 0;
    for (const auto& ch : b.data)
        for (size_t i = 0; i < ch.size(); ++i)
            if (std::fabs(ch[i]) > pk) { pk = std::fabs(ch[i]); peakAt = i; }
    const double k = std::log(1000.0) / (double(t60Ms) * 0.001 * b.sampleRate);  // −60 dB at T60
    for (auto& ch : b.data)
        for (size_t i = peakAt; i < ch.size(); ++i) ch[i] *= float(std::exp(-k * double(i - peakAt)));
}

void tailCut(AudioBuffer& b, float relDb) {
    const float pk = b.peak();
    if (pk <= 0) return;
    const float thr = pk * dbToGain(relDb);
    size_t last = 0;
    for (const auto& ch : b.data)
        for (size_t i = ch.size(); i-- > last;)
            if (std::fabs(ch[i]) > thr) { last = std::max(last, i + 1); break; }
    if (last >= b.frames()) return;
    const size_t pad = std::min<size_t>(64, b.frames() - last);
    b.resizeFrames(last + pad);
    dsp::fadeOut(b, pad);
}

static inline float quantize(float x, float q) {
    return std::clamp(std::round(x * q) / q, -1.f, (q - 1.f) / q);
}

void bitcrushBaked(AudioBuffer& b, int bits, double rateHz) {
    const float q = float(1 << (std::clamp(bits, 1, 16) - 1));
    const double inc = std::min(1.0, rateHz / b.sampleRate);
    for (auto& ch : b.data) {
        double phase = 1.0;  // sample the first frame immediately
        float held = 0;
        for (float& x : ch) {
            if (phase >= 1.0) { held = quantize(x, q); phase -= 1.0; }
            phase += inc;
            x = held;
        }
    }
}

AudioBuffer bitcrushNative(const AudioBuffer& b, int bits, double rateHz) {
    const float q = float(1 << (std::clamp(bits, 1, 16) - 1));
    const size_t outN = size_t(double(b.frames()) * rateHz / b.sampleRate);
    AudioBuffer out(b.channels(), outN, rateHz);
    for (int c = 0; c < b.channels(); ++c)
        for (size_t n = 0; n < outN; ++n) {
            // Plain S&H decimation (no anti-alias filter): the aliasing *is* the vintage sound.
            const size_t src = std::min(b.frames() - 1, size_t(double(n) * b.sampleRate / rateHz));
            out.data[size_t(c)][n] = quantize(b.data[size_t(c)][src], q);
        }
    return out;
}

float quantizeSample(float x, int bits) {
    return quantize(x, float(1 << (std::clamp(bits, 1, 16) - 1)));
}

void quantize(AudioBuffer& b, int bits) {
    const float q = float(1 << (std::clamp(bits, 1, 16) - 1));
    for (auto& ch : b.data) for (float& x : ch) x = quantize(x, q);
}

void antiAlias(AudioBuffer& b, BitcrushParams::AntiAlias mode, double cutoffHz) {
    if (mode == BitcrushParams::AntiAlias::Off) return;
    // Butterworth pole pairs as cascaded 12 dB/oct SVF sections; Svf resonance r gives Q = 1 / (2 - 2r).
    static const double qGentle[] = {0.70711};
    static const double qSteep[] = {0.50980, 0.60134, 0.89998, 2.56292};
    const bool steep = mode == BitcrushParams::AntiAlias::Steep;
    const double* qs = steep ? qSteep : qGentle;
    const int n = steep ? 4 : 1;
    for (auto& ch : b.data) {
        for (int s = 0; s < n; ++s) {
            dsp::Svf f;
            f.set(dsp::Svf::Mode::LowPass, cutoffHz, 1.0 - 1.0 / (2.0 * qs[s]), b.sampleRate);
            for (float& x : ch) x = f.process(x);
        }
    }
}

AudioBuffer bake(const AudioBuffer& src, const BitcrushParams& p, bool allowNativeRate) {
    const int passes = std::clamp(p.bakePasses, 1, 4);
    const bool reduce = p.downsample && p.rateHz > 0 && p.rateHz < src.sampleRate - 0.5;
    const bool native = reduce && p.nativeRate && allowNativeRate;
    const double rate = reduce ? p.rateHz : src.sampleRate;
    AudioBuffer b = src;
    for (int pass = 0; pass < passes; ++pass) {
        // Re-sampling the previous pass: it comes back out through the sampler's DAC reconstruction filter.
        if (pass > 0) antiAlias(b, BitcrushParams::AntiAlias::Gentle, 0.45 * rate);
        if (reduce) antiAlias(b, p.antiAlias, 0.45 * rate);
        if (native && pass == 0) b = bitcrushNative(b, p.bits, rate);  // later passes already run at `rate`
        else if (reduce && !native) bitcrushBaked(b, p.bits, rate);
        else quantize(b, p.bits);
    }
    return b;
}

}  // namespace stages

AudioBuffer printLayer(const AudioBuffer& src, const PadEdit& e, const PadLayer& layer, const PrintOptions& opt, PrintReport* rep) {
    AudioBuffer b = src;
    if (rep) rep->framesIn = src.frames();
    stages::trim(b, e.trimStart, e.trimEnd);
    if (e.reverse) stages::reverse(b);

    // Pitch stage: static + harmonic correction + layer tune + bend envelope, all in one interpolation pass.
    double semis = double(e.pitchSemitones) + double(layer.tuneCents) / 100.0;
    if (e.harmonic.enabled) {
        const PitchEstimate f0 = estimateFundamental(b);
        if (f0.hz > 0 && f0.confidence > 0.7f) {
            const float m = hzToMidi(f0.hz);
            float corr = 0;
            if (e.harmonic.mode == HarmonicTuneParams::Mode::NearestSemitone) {
                corr = std::round(m) - m;
            } else {
                corr = float(e.harmonic.targetNote) - m;
                corr -= 12.f * std::round(corr / 12.f);  // fold to the nearest octave of the target
            }
            semis += corr;
            if (rep) { rep->detectedF0 = f0.hz; rep->harmonicCorrectionSemis = corr; }
        } else if (rep) {
            rep->notes.push_back("harmonic tune skipped: no stable fundamental");
        }
    }
    const bool bend = std::fabs(e.bendSemitones) > 1e-3f && e.bendTimeMs > 0;
    if (std::fabs(semis) > 1e-4 || bend || std::fabs(b.sampleRate - opt.outputRate) > 1e-6) {
        const double outRate = opt.outputRate;
        const double bendFrames = double(e.bendTimeMs) * 0.001 * outRate;
        const double bendSemis = e.bendSemitones;
        b = dsp::resampleVariable(b, outRate, [=](size_t n) {
            double s = semis;
            if (bend && double(n) < bendFrames) {
                const double x = 1.0 - double(n) / bendFrames;
                s += bendSemis * x * x;  // fast-then-settling glide
            }
            return std::pow(2.0, s / 12.0);
        });
    }
    stages::transientShape(b, e.transient);
    stages::biFilter(b, e.filter);
    stages::decay(b, e.decayMs);
    stages::tailCut(b, opt.tailCutDb);

    if (std::fabs(layer.gainDb) > 1e-3f) b.applyGain(dbToGain(layer.gainDb));
    if (std::fabs(layer.pan) > 1e-3f) {
        if (b.channels() == 1) b.data.push_back(b.data[0]);
        const double th = (double(layer.pan) + 1.0) * 0.25 * 3.14159265358979;  // equal-power
        const float gl = float(std::cos(th) * std::sqrt(2.0)), gr = float(std::sin(th) * std::sqrt(2.0));
        for (float& x : b.data[0]) x *= gl;
        for (float& x : b.data[1]) x *= gr;
    }
    return b;
}

std::vector<AudioBuffer> printPad(const Pad& pad, const SampleLoader& load, const PrintOptions& opt, PrintReport* rep) {
    if (pad.layers.empty()) return {};
    auto policy = opt.layerPolicy;
    if (policy == PrintOptions::LayerPolicy::Auto)
        policy = pad.layerMode == LayerMode::Stack ? PrintOptions::LayerPolicy::Mix : PrintOptions::LayerPolicy::Loudest;

    std::vector<const PadLayer*> layers;
    if (policy == PrintOptions::LayerPolicy::Loudest) {
        layers.push_back(&*std::max_element(pad.layers.begin(), pad.layers.end(),
                                            [](const PadLayer& a, const PadLayer& b) { return a.velHi < b.velHi; }));
    } else {
        for (const auto& l : pad.layers) layers.push_back(&l);
    }

    std::vector<AudioBuffer> rendered;
    for (const PadLayer* l : layers) rendered.push_back(printLayer(load(*l), pad.edit, *l, opt, rep));

    if (policy == PrintOptions::LayerPolicy::Mix && rendered.size() > 1) {
        int ch = 1;
        size_t n = 0;
        for (const auto& r : rendered) { ch = std::max(ch, r.channels()); n = std::max(n, r.frames()); }
        AudioBuffer mix(ch, n, opt.outputRate);
        for (const auto& r : rendered)
            for (int c = 0; c < ch; ++c) {
                const auto& srcCh = r.data[size_t(std::min(c, r.channels() - 1))];
                for (size_t i = 0; i < srcCh.size(); ++i) mix.data[size_t(c)][i] += srcCh[i];
            }
        rendered = {mix};
    }

    for (AudioBuffer& b : rendered) {
        const PadEdit& e = pad.edit;
        if (e.normalize.mode == NormalizeParams::Mode::Peak) {
            const float g = dsp::normalizePeak(b, e.normalize.targetDb);
            if (rep) rep->preCrushGainDb = g;
        } else if (e.normalize.mode == NormalizeParams::Mode::Rms) {
            const float g = dsp::normalizeRms(b, e.normalize.targetDb);
            if (rep) rep->preCrushGainDb = g;
        }
        const BitcrushParams& bc = e.bitcrush;
        if (bc.enabled) {
            b = stages::bake(b, bc, opt.allowNativeRate);
            if (rep) {
                rep->crushed = true;
                rep->bitDepth = std::clamp(bc.bits, 1, 16);
                rep->bakePasses = std::clamp(bc.bakePasses, 1, 4);
                rep->bakeRate = bc.downsample && bc.rateHz < opt.outputRate - 0.5 ? bc.rateHz : 0;
            }
        }
        if (opt.finalNormalize) {
            const float g = dsp::normalizePeak(b, opt.finalPeakDb);
            // Snap back onto the bake grid so the 12-bit values land exactly in the 16-bit container
            // (exporters skip dither for crushed prints, ES2 included).
            if (bc.enabled) stages::quantize(b, bc.bits);
            if (rep) rep->finalGainDb = g;
        }
        if (rep) { rep->outputRate = b.sampleRate; rep->framesOut = b.frames(); }
    }
    return rendered;
}

}  // namespace maxdesk
