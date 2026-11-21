#include "maxdesk/features.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

#include "maxdesk/dsp.hpp"
#include "maxdesk/fft.hpp"

namespace maxdesk {
namespace {

// Krumhansl-Kessler key profiles.
constexpr float kMajor[12] = {6.35f, 2.23f, 3.48f, 2.33f, 4.38f, 4.09f, 2.52f, 5.19f, 2.39f, 3.66f, 2.29f, 2.88f};
constexpr float kMinor[12] = {6.33f, 2.68f, 3.52f, 5.38f, 2.60f, 3.53f, 2.54f, 4.75f, 3.98f, 2.69f, 3.34f, 3.17f};
const char* kPc[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

float pearson(const float* a, const float* b, int n) {
    float ma = 0, mb = 0;
    for (int i = 0; i < n; ++i) { ma += a[i]; mb += b[i]; }
    ma /= float(n); mb /= float(n);
    float num = 0, da = 0, db = 0;
    for (int i = 0; i < n; ++i) {
        num += (a[i] - ma) * (b[i] - mb);
        da += (a[i] - ma) * (a[i] - ma);
        db += (b[i] - mb) * (b[i] - mb);
    }
    return (da > 0 && db > 0) ? num / std::sqrt(da * db) : 0.f;
}

float median(std::vector<float> v) {
    if (v.empty()) return 0.f;
    std::nth_element(v.begin(), v.begin() + long(v.size() / 2), v.end());
    return v[v.size() / 2];
}

}  // namespace

PitchEstimate estimatePitchYin(const std::vector<float>& x, double sr, size_t start, size_t W, float fmin, float fmax) {
    PitchEstimate pe;
    const size_t tauMax = size_t(sr / fmin), tauMin = std::max<size_t>(2, size_t(sr / fmax));
    if (start + W + tauMax + 2 > x.size()) {
        // Shrink the lag range to what fits (short one-shots).
        if (start + W + tauMin + 4 > x.size()) return pe;
    }
    const size_t maxTau = std::min(tauMax, x.size() - start - W - 1);
    std::vector<float> d(maxTau + 2, 0.f);
    for (size_t tau = 1; tau <= maxTau; ++tau) {
        double acc = 0;
        const float* a = &x[start];
        const float* b = &x[start + tau];
        for (size_t j = 0; j < W; ++j) {
            const double diff = double(a[j]) - b[j];
            acc += diff * diff;
        }
        d[tau] = float(acc);
    }
    // Cumulative mean normalised difference.
    std::vector<float> dn(maxTau + 2, 1.f);
    double running = 0;
    for (size_t tau = 1; tau <= maxTau; ++tau) {
        running += d[tau];
        dn[tau] = running > 0 ? float(d[tau] * double(tau) / running) : 1.f;
    }
    constexpr float kThresh = 0.15f;
    size_t best = 0;
    for (size_t tau = tauMin; tau < maxTau; ++tau) {
        if (dn[tau] < kThresh) {
            while (tau + 1 < maxTau && dn[tau + 1] < dn[tau]) ++tau;
            best = tau;
            break;
        }
    }
    if (!best) {  // no dip below threshold: take the global minimum, low confidence
        best = size_t(std::min_element(dn.begin() + long(tauMin), dn.begin() + long(maxTau)) - dn.begin());
    }
    double tauF = double(best);
    if (best > 1 && best + 1 <= maxTau) {  // parabolic interpolation
        const double a = dn[best - 1], b = dn[best], c = dn[best + 1];
        const double den = a - 2 * b + c;
        if (std::fabs(den) > 1e-12) tauF += 0.5 * (a - c) / den;
    }
    pe.hz = float(sr / tauF);
    pe.confidence = std::clamp(1.f - dn[best], 0.f, 1.f);
    return pe;
}

PitchEstimate estimateFundamental(const AudioBuffer& buf, float fmin, float fmax) {
    const auto x = buf.mono();
    if (x.empty()) return {};
    const double sr = buf.sampleRate;
    size_t peakAt = 0;
    float pk = 0;
    for (size_t i = 0; i < x.size(); ++i)
        if (std::fabs(x[i]) > pk) { pk = std::fabs(x[i]); peakAt = i; }
    const size_t W = size_t(sr * 0.025);  // 25 ms integration window
    std::vector<float> hz, conf;
    for (double offMs : {20.0, 45.0, 80.0, 130.0, 200.0, 300.0}) {
        const size_t s = peakAt + size_t(sr * offMs / 1000.0);
        const PitchEstimate p = estimatePitchYin(x, sr, s, W, fmin, fmax);
        if (p.hz > 0 && p.confidence > 0.6f) { hz.push_back(p.hz); conf.push_back(p.confidence); }
    }
    if (hz.empty()) return {};
    return {median(hz), median(conf)};
}

TempoEstimate estimateTempo(const std::vector<float>& nov, double fr, double dur, double bpmMin, double bpmMax) {
    TempoEstimate te;
    if (nov.size() < 16 || dur < 0.5) return te;
    // Clip at the 95th percentile so one huge onset (e.g. the very first hit out of silence) can't dominate the
    // autocorrelation energy and wash out the periodic structure.
    std::vector<float> sorted(nov.begin(), nov.end());
    std::nth_element(sorted.begin(), sorted.begin() + long(sorted.size() * 95 / 100), sorted.end());
    const double clipAt = std::max(1e-6f, sorted[sorted.size() * 95 / 100]);
    std::vector<double> v(nov.size());
    for (size_t i = 0; i < nov.size(); ++i) v[i] = std::min(double(nov[i]), clipAt);
    const double mean = std::accumulate(v.begin(), v.end(), 0.0) / double(v.size());
    for (double& s : v) s -= mean;
    const size_t maxLag = std::min(v.size() - 1, size_t(60.0 * fr / bpmMin * 4.0) + 2);
    std::vector<double> ac(maxLag + 1, 0.0);
    for (size_t l = 0; l <= maxLag; ++l) {
        double acc = 0;
        for (size_t i = 0; i + l < v.size(); ++i) acc += v[i] * v[i + l];
        ac[l] = acc / double(v.size() - l);  // unbiased: long lags are not penalised on short loops
    }
    if (ac[0] <= 0) return te;
    const double ac0 = ac[0];
    for (double& a : ac) a /= ac0;
    auto acAt = [&](double lag) {
        if (lag < 0 || lag >= double(maxLag)) return 0.0;
        const size_t i = size_t(lag);
        const double f = lag - double(i);
        return ac[i] * (1 - f) + ac[std::min(i + 1, maxLag)] * f;
    };
    // Best of nearby lags absorbs frame quantisation.
    auto peakNear = [&](double lag) { return std::max({acAt(lag - 1), acAt(lag), acAt(lag + 1)}); };
    double bestScore = -1e9, bestBpm = 0, bestRaw = 0;
    for (double bpm = bpmMin; bpm <= bpmMax; bpm += 0.25) {
        const double lag = 60.0 * fr / bpm;
        const double raw = peakNear(lag);
        double score = raw + 0.5 * peakNear(2 * lag) + 0.25 * peakNear(4 * lag);
        // Loop-length prior: sampled loops are almost always a whole number of beats (multiple of 4 ideal).
        const double beats = dur * bpm / 60.0;
        const double frac = std::fabs(beats - std::round(beats));
        if (frac < 0.04 * std::max(1.0, beats / 4.0)) score += (int(std::round(beats)) % 4 == 0) ? 0.15 : 0.07;
        // Mild perceptual prior around 120 BPM (one octave σ).
        const double o = std::log2(bpm / 120.0);
        score += 0.1 * std::exp(-0.5 * o * o);
        if (score > bestScore) { bestScore = score; bestBpm = bpm; bestRaw = raw; }
    }
    te.bpm = bestBpm;
    te.confidence = float(std::clamp(bestRaw, 0.0, 1.0));
    te.beats = dur * bestBpm / 60.0;
    return te;
}

float correctMissingFundamental(const std::vector<float>& x, double sr, float f0) {
    // YIN reports the common period of a chord (C-E-G → C two octaves down) or of a sound whose fundamental was
    // filtered away. For a playable root note we want the lowest partial that actually carries energy.
    const size_t N = 8192;
    if (x.size() < 1024) return f0;
    size_t peakAt = 0;
    float pk = 0;
    for (size_t i = 0; i < x.size(); ++i) if (std::fabs(x[i]) > pk) { pk = std::fabs(x[i]); peakAt = i; }
    const size_t start = std::min(peakAt + size_t(sr * 0.02), x.size() > N ? x.size() - N : 0);
    std::vector<float> frame(N, 0.f), mags;
    for (size_t i = 0; i < N && start + i < x.size(); ++i) frame[i] = x[start + i];
    static thread_local Fft fft(N);
    fft.magnitudes(frame.data(), mags);
    const double binHz = sr / double(N);
    auto bandMag = [&](double hz) {
        const size_t c = size_t(hz / binHz + 0.5);
        float m = 0;
        for (size_t k = (c > 2 ? c - 2 : 1); k <= std::min(mags.size() - 1, c + 2); ++k) m = std::max(m, mags[k]);
        return m;
    };
    const float maxMag = *std::max_element(mags.begin() + 1, mags.end());
    float f = f0;
    for (int oct = 0; oct < 4 && f * 2 < 4000.f && bandMag(f) < 0.05f * maxMag; ++oct) f *= 2.f;
    return f;
}

Features extractFeatures(const AudioBuffer& buf, const FeatureOptions& opt) {
    Features f;
    const auto x = buf.mono();
    const double sr = buf.sampleRate;
    f.durationSec = buf.durationSec();
    if (x.empty() || sr <= 0) return f;

    // ---- Level, crest, ZCR -----------------------------------------------------------------------------------
    float pk = 0;
    double sq = 0;
    size_t zc = 0;
    for (size_t i = 0; i < x.size(); ++i) {
        pk = std::max(pk, std::fabs(x[i]));
        sq += double(x[i]) * x[i];
        if (i && ((x[i - 1] < 0) != (x[i] < 0))) ++zc;
    }
    if (pk < 1e-7f) return f;  // digital silence
    const float rms = float(std::sqrt(sq / double(x.size())));
    f.peakDb = gainToDb(pk);
    f.rmsDb = gainToDb(rms);
    f.crestDb = f.peakDb - f.rmsDb;

    // Active region (above -60 dB re peak) — analysis ignores leading/trailing silence.
    const float gate = pk * 0.001f;
    size_t a0 = 0, a1 = x.size();
    while (a0 < x.size() && std::fabs(x[a0]) < gate) ++a0;
    while (a1 > a0 && std::fabs(x[a1 - 1]) < gate) --a1;
    f.activeSec = double(a1 - a0) / sr;
    f.zcr = float(zc) / float(x.size());

    // ---- Envelope (1 ms RMS frames) --------------------------------------------------------------------------
    const size_t msW = std::max<size_t>(1, size_t(sr / 1000.0));
    std::vector<float> env;
    for (size_t s = a0; s < a1; s += msW) {
        double acc = 0;
        const size_t e = std::min(a1, s + msW);
        for (size_t i = s; i < e; ++i) acc += double(x[i]) * x[i];
        env.push_back(float(std::sqrt(acc / double(e - s))));
    }
    const size_t peakMs = size_t(std::max_element(env.begin(), env.end()) - env.begin());
    // Smoothed (10 ms) peak: robust against single-frame spikes from phase-aligned oscillators or clicks.
    float smPk = 0;
    {
        double run = 0;
        for (size_t i = 0; i < env.size(); ++i) {
            run += env[i];
            if (i >= 10) run -= env[i - 10];
            smPk = std::max(smPk, float(run / double(std::min<size_t>(i + 1, 10))));
        }
        smPk = std::max(smPk, 1e-9f);
    }
    size_t i10 = 0, i90 = peakMs;
    while (i10 < peakMs && env[i10] < 0.1f * smPk) ++i10;
    for (size_t i = i10; i <= peakMs; ++i) if (env[i] >= 0.9f * smPk) { i90 = i; break; }
    f.attackMs = float(i90 - i10);
    // First envelope peak ≥ 50% of the smoothed peak: short for anything that starts with a hit (incl. breaks),
    // long for swells/risers.
    f.firstPeakMs = float(peakMs);
    for (size_t i = i10 + 1; i + 1 < env.size(); ++i)
        if (env[i] >= 0.5f * smPk && env[i] >= env[i - 1] && env[i] >= env[i + 1]) { f.firstPeakMs = float(i - i10); break; }
    f.transientSharpness = std::clamp(1.f - std::log10(1.f + f.attackMs) / std::log10(101.f), 0.f, 1.f);
    // Decay and sustain use a 20 ms-smoothed envelope: unison/detuned material beats, and a momentary beat null
    // must not read as the end of the sound.
    std::vector<float> env20(env.size());
    {
        double run = 0;
        for (size_t i = 0; i < env.size(); ++i) {
            run += env[i];
            if (i >= 20) run -= env[i - 20];
            env20[i] = float(run / double(std::min<size_t>(i + 1, 20)));
        }
    }
    const size_t pk20 = size_t(std::max_element(env20.begin(), env20.end()) - env20.begin());
    const float env20Pk = std::max(env20[pk20], 1e-9f);
    size_t lastAbove = pk20;
    for (size_t i = pk20; i < env20.size(); ++i) if (env20[i] >= 0.1f * env20Pk) lastAbove = i;
    f.decayMs = float(lastAbove - std::min(lastAbove, peakMs));
    if (peakMs + 50 < env.size()) {
        double acc = 0;
        for (size_t i = peakMs + 50; i < env20.size(); ++i) acc += env20[i];
        f.sustainRatio = std::min(1.f, float(acc / double(env20.size() - peakMs - 50) / env20Pk));
    }
    f.reversedEnvelope = env.size() > 30 && peakMs > env.size() * 2 / 3 && f.attackMs > 0.4f * float(env.size());
    {
        // Count distinct bursts in the first 60 ms on a high-passed (≥ 400 Hz) 2 ms-RMS envelope: claps show 3-4
        // separate slaps, snares one. High-passing keeps low-frequency ripple (kicks, toms) from looking like bursts.
        dsp::Svf hp;
        hp.set(dsp::Svf::Mode::HighPass, 400.0, 0.0, sr);
        const size_t from = a0 + i10 * msW, to = std::min(a1, from + size_t(sr * 0.06));
        std::vector<float> h;
        h.reserve(to - from);
        for (size_t i = (from > size_t(sr * 0.002) ? from - size_t(sr * 0.002) : 0); i < to; ++i) {
            const float y = hp.process(x[i]);
            if (i >= from) h.push_back(y);
        }
        const size_t w = std::max<size_t>(4, size_t(sr * 0.002)), hop = std::max<size_t>(2, size_t(sr * 0.001));
        std::vector<float> be;
        for (size_t s0 = 0; s0 + w <= h.size(); s0 += hop) {
            double acc = 0;
            for (size_t i = s0; i < s0 + w; ++i) acc += double(h[i]) * h[i];
            be.push_back(float(std::sqrt(acc / double(w))));
        }
        if (!be.empty()) {
            const float bpk = *std::max_element(be.begin(), be.end());
            float valley = 0;
            bool armed = true;
            for (size_t i = 1; i + 1 < be.size(); ++i) {
                const bool isMax = be[i] >= be[i - 1] && be[i] > be[i + 1];
                if (armed && isMax && be[i] >= 0.25f * bpk && (f.attackBursts == 0 || be[i] >= 2.f * valley)) {
                    ++f.attackBursts;
                    armed = false;
                    valley = be[i];
                }
                if (!armed) {
                    valley = std::min(valley, be[i]);
                    if (be[i] <= 0.5f * be[i - 1] || valley <= 0.5f * bpk) armed = true;  // fell ≥ 6 dB: next rise is a new burst
                }
            }
        }
    }

    // ---- STFT aggregates -------------------------------------------------------------------------------------
    const size_t N = 2048, hop = 512;
    const Fft fft(N);
    std::vector<float> frame(N), mags;
    const double binHz = sr / double(N);
    double wSum = 0, cenAcc = 0, rollAcc = 0, flatAcc = 0, eLow = 0, eLowMid = 0, eMid = 0, eHigh = 0;
    double attCen = 0, attW = 0, bodyCen = 0, bodyW = 0;
    std::array<double, 24> bands{};
    std::array<double, 12> chroma{};
    const double bLo = std::log(40.0), bHi = std::log(16000.0);
    const size_t attackEnd = a0 + size_t(sr * 0.03);
    for (size_t s = a0; s < a1 || s == a0; s += hop) {
        for (size_t i = 0; i < N; ++i) frame[i] = (s + i < x.size()) ? x[s + i] : 0.f;
        fft.magnitudes(frame.data(), mags);
        double e = 0, num = 0, logSum = 0;
        for (size_t k = 1; k < mags.size(); ++k) {
            const double p = double(mags[k]) * mags[k];
            e += p;
            num += p * double(k) * binHz;
            logSum += std::log(p + 1e-20);
        }
        if (e < 1e-14) { if (s >= a1) break; continue; }
        const double cen = num / e;
        double cum = 0, roll = 0;
        for (size_t k = 1; k < mags.size(); ++k) {
            cum += double(mags[k]) * mags[k];
            if (cum >= 0.85 * e) { roll = double(k) * binHz; break; }
        }
        const double geo = std::exp(logSum / double(mags.size() - 1));
        const double flat = geo / (e / double(mags.size() - 1));
        wSum += e;
        cenAcc += cen * e;
        rollAcc += roll * e;
        flatAcc += flat * e;
        if (s < attackEnd) { attCen += cen * e; attW += e; } else { bodyCen += cen * e; bodyW += e; }
        for (size_t k = 1; k < mags.size(); ++k) {
            const double hz = double(k) * binHz, p = double(mags[k]) * mags[k];
            if (hz < 150) eLow += p; else if (hz < 800) eLowMid += p; else if (hz < 5000) eMid += p; else eHigh += p;
            if (hz >= 40 && hz < 16000) {
                const size_t b = std::min<size_t>(23, size_t((std::log(hz) - bLo) / (bHi - bLo) * 24.0));
                bands[b] += p;
            }
            if (s >= attackEnd && hz >= 55 && hz <= 4200) {
                const int pc = ((int(std::lround(12.0 * std::log2(hz / 440.0))) + 69) % 12 + 12) % 12;
                chroma[size_t(pc)] += mags[k];
            }
        }
        if (s >= a1) break;
    }
    if (wSum > 0) {
        f.centroidHz = float(cenAcc / wSum);
        f.rolloffHz = float(rollAcc / wSum);
        f.flatness = float(flatAcc / wSum);
        const double eT = eLow + eLowMid + eMid + eHigh;
        f.bandLow = float(eLow / eT);
        f.bandLowMid = float(eLowMid / eT);
        f.bandMid = float(eMid / eT);
        f.bandHigh = float(eHigh / eT);
        f.attackCentroidHz = attW > 0 ? float(attCen / attW) : f.centroidHz;
        f.bodyCentroidHz = bodyW > 0 ? float(bodyCen / bodyW) : f.centroidHz;
        const double bMax = *std::max_element(bands.begin(), bands.end());
        for (size_t b = 0; b < 24; ++b) f.spectralEnvelope[b] = bMax > 0 ? float(10.0 * std::log10((bands[b] + 1e-20) / bMax)) : -120.f;
    }

    // ---- Tonal -----------------------------------------------------------------------------------------------
    if (opt.pitch) {
        PitchEstimate p = estimateFundamental(buf);
        if (p.hz > 0) p.hz = correctMissingFundamental(x, sr, p.hz);
        f.pitchHz = p.hz;
        f.pitchConfidence = p.confidence;
        if (p.hz > 0) {
            const float m = hzToMidi(p.hz);
            f.midiNote = int(std::lround(m));
            f.centsOffset = (m - float(f.midiNote)) * 100.f;
        }
    }
    const double cMax = *std::max_element(chroma.begin(), chroma.end());
    if (cMax > 0) {
        for (size_t i = 0; i < 12; ++i) f.chroma[i] = float(chroma[i] / cMax);
        for (float c : f.chroma) if (c > 0.55f) ++f.chordness;
        if (opt.key) {
            float best = -2, second = -2;
            for (int k = 0; k < 24; ++k) {
                float prof[12];
                for (int i = 0; i < 12; ++i) prof[i] = (k < 12 ? kMajor : kMinor)[(i - (k % 12) + 12) % 12];
                const float r = pearson(f.chroma.data(), prof, 12);
                if (r > best) { second = best; best = r; f.key = k; } else if (r > second) second = r;
            }
            f.keyConfidence = std::clamp(best, 0.f, 1.f) * std::clamp((best - second) * 5.f, 0.f, 1.f);
        }
    }

    // ---- Rhythm ----------------------------------------------------------------------------------------------
    const OnsetResult on = detectOnsets(x, sr, opt.onset);
    f.onsetCount = int(on.onsets.size());
    f.onsetRate = f.activeSec > 0 ? float(f.onsetCount / f.activeSec) : 0.f;
    if (opt.tempo && f.activeSec >= 1.0 && f.onsetCount >= 3) {
        const TempoEstimate t = estimateTempo(on.novelty, on.frameRate, f.activeSec, opt.bpmMin, opt.bpmMax);
        f.bpm = t.bpm;
        f.bpmConfidence = t.confidence;
        f.beats = t.beats;
    }
    return f;
}

std::string keyName(int key) {
    if (key < 0 || key > 23) return "";
    return std::string(kPc[key % 12]) + (key < 12 ? " maj" : " min");
}

std::string midiNoteName(int note) {
    if (note < 0 || note > 127) return "";
    return std::string(kPc[note % 12]) + std::to_string(note / 12 - 1);
}

}  // namespace maxdesk
