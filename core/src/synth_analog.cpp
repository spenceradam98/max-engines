// MAX SYNTH, JP-8000, SUB BASS, RETRO and PROPHECY: the engines with their own voice architecture.
#include "synth_engines.hpp"

namespace maxdesk::synth {

using namespace dsp;

namespace {

float panL(double p) { return float(std::cos((clampd(p, -1, 1) + 1) * kPi / 4) * 1.41421356); }
float panR(double p) { return float(std::sin((clampd(p, -1, 1) + 1) * kPi / 4) * 1.41421356); }

// The tracker's morphWave: saw → square (0..50) → narrowing pulse (50..100).
TablePtr morphWave(double wave) {
    const int w = int(std::lround(clampd(wave, 0, 100) / 4)) * 4;
    return cachedTable("morph" + std::to_string(w), [w] {
        std::vector<float> a(64, 0.f);
        for (int n = 1; n < 64; ++n) {
            const double saw = 1.0 / n;
            double pulse;
            if (w <= 50) { const double sq = n % 2 ? 1.0 / n : 0; pulse = saw + (sq - saw) * (w / 50.0); }
            else { const double duty = 0.5 - ((w - 50) / 50.0) * 0.42; pulse = std::fabs(std::sin(kPi * n * duty)) / n; }
            a[size_t(n)] = float(pulse);
        }
        return tableFromHarmonics(a);
    });
}

double lfoValue(int wave, double ph, float sh) {  // 0 sine, 1 tri, 2 saw, 3 square, 4 random
    switch (wave) {
        case 1: return ph < 0.25 ? ph * 4 : ph < 0.75 ? 2 - ph * 4 : ph * 4 - 4;
        case 2: return 2 * ph - 1;
        case 3: return ph < 0.5 ? 1 : -1;
        case 4: return sh;
        default: return std::sin(kTau * ph);
    }
}

/// The two-delay stereo chorus of MAX SYNTH / JP-8000 (I gentle, II deep, flanger with feedback).
struct DualChorus {
    Delay a, b;
    double ph = 0, rate = 0.6, depth = 0.0026, ta = 0.0135, tb = 0.0205, fb = 0, sr = 48000;
    float dry = 1, wet = 0, panA = -0.7f, panB = 0.7f;
    void prepare(double s) { sr = s; a.init(size_t(s * 0.08)); b.init(size_t(s * 0.08)); }
    void process(float* L, float* R, int n) {
        if (wet <= 0) return;
        const float al = float(std::cos((panA + 1) * kPi / 4)), ar = float(std::sin((panA + 1) * kPi / 4));
        const float bl = float(std::cos((panB + 1) * kPi / 4)), br = float(std::sin((panB + 1) * kPi / 4));
        for (int i = 0; i < n; ++i) {
            ph += rate / sr;
            if (ph >= 1) ph -= 1;
            const double m = std::sin(kTau * ph) * depth;
            const float x = (L[i] + R[i]) * 0.5f;
            const float ya = a.tap((ta + m) * sr), yb = b.tap((tb - m) * sr);
            a.push(x + float(fb) * (ya + yb) * 0.5f);
            b.push(x);
            L[i] = L[i] * dry + (ya * al + yb * bl) * wet;
            R[i] = R[i] * dry + (ya * ar + yb * br) * wet;
        }
    }
};

// ================================================================================================================
// MAX SYNTH — osc 1 saw / pulse (PW + PWM) / noise, osc 2 with semi / fine / phase / FM, rectangle sub, ring, hard
// sync to the sub, pre-filter crush, LP 24 / 18 / 12 / 6, HP, BP, notch with drive and a 1-pole HP, amp and filter
// ADSRs, two per-voice LFOs (delay, cutoff / pitch / FM / PW / pan), chorus I / II, tempo delay, reverb.
struct MsVoice : VoiceBase {
    Osc o1, o2, sub;
    Rng rng{1};
    double freq = 440, from = 440, glideK = 1, curF = 440;
    Env fenv;
    double fBase = 1000, fDepth = 0;
    Svf f1, f2, hp;
    double lfoPh[2]{0, 0}, lfoAge = 0;
    float lfoSh[2]{0, 0};
    float hold = 0;
    int holdN = 0;
};

class MaxSynth : public PolyEngine<MsVoice> {
public:
    explicit MaxSynth(const EngineSpec& s) : PolyEngine(s, 6) {}

protected:
    void prepared() override { chorus_.prepare(sr_); delay_.init(size_t(sr_ * 2.1)); delayR_.init(size_t(sr_ * 2.1)); rev_.prepare(sr_); }
    void update() override {
        const double g = n("glideTime");
        const auto& gm = s("glideMode");
        voiceSetup(std::pow(clampd(g, 0, 100) / 100, 2) * 0.9 + 0.005, gm == "off" ? 0 : gm == "auto" ? 2 : 1);
        if (gm == "off" && mode_ != VoiceMode::Glide) glideSec_ = 0;
        const auto& mode = s("chorusMode");
        chorus_.dry = mode == "off" ? 1.f : 0.72f;
        chorus_.wet = mode == "off" ? 0.f : mode == "II" ? 0.95f : 0.55f;
        chorus_.rate = clampd(n("chorusRate"), 0.05, 8);
        chorus_.depth = std::max(0.0002, n("chorusDepth") / 100 * (mode == "II" ? 0.0044 : 0.0026));
        delaySec_ = clampd(60.0 / std::max(20.0, bpm()) * syncBeats(s("delayDiv")), 0.01, 2);
        delayFb_ = float(clampd(n("delayFB") / 100, 0, 0.95));
        delayWet_ = b("delayOn") ? float(clampd(n("delayMix") / 100, 0, 1)) : 0.f;
        revWet_ = float(clampd(n("revMix") / 100, 0, 1));
        rev_.set(clampd(n("revSize"), 0, 100) / 100, 0.25);
        outGain_ = clampd(n("level") / 100, 0, 1.2);
    }
    double lfoRate(int k) {
        const std::string i = std::to_string(k);
        if (!b(("lfo" + i + "Sync").c_str())) return clampd(n(("lfo" + i + "Rate").c_str()), 0.05, 20);
        return clampd((bpm() / 60) / syncBeats(s(("lfo" + i + "Div").c_str())), 0.02, 40);
    }
    void start(MsVoice& v, int note, float vel, bool fresh, bool slide, double glide) override {
        const double f = mtof(note);
        v.from = glide > 0 && lastFreq_ > 0 ? (fresh ? lastFreq_ : v.curF) : f;
        v.curF = v.from;
        v.freq = f;
        v.glideK = glide > 0 ? 1 - std::exp(-std::log(1000.0) / std::max(1.0, glide * sr_)) : 1;
        if (fresh) { v.rng = Rng(uint32_t(note * 131 + pool_.clock)); v.o2.phase = clampd(n("osc2Phase"), 0, 360) / 360; }
        const double S = clampd(n("ampS") / 127, 0.0001, 1);
        const double peak = std::max(0.0002, vel * 0.9);
        if (slide) {
            if (v.amp.stage == Env::Release) v.amp.stage = Env::Decay;
            if (v.fenv.stage == Env::Release) v.fenv.stage = Env::Decay;
        } else {
            v.amp.gate(sr_, peak, msEnvTime(n("ampA"), 3), msEnvTime(n("ampD"), 4), std::max(0.05, S), 5.0);
            v.fenv.linearAttack = true;
            v.fenv.gate(sr_, 1.0, msEnvTime(n("fEnvA"), 3), msEnvTime(n("fEnvD"), 4), clampd(n("fEnvS") / 127, 0, 1), 4.0);
            v.lfoAge = 0;
        }
    }
    void release(MsVoice& v) override {
        v.amp.release(sr_, std::max(kDeClick, msEnvTime(n("ampR"), 6)), 5.0);
        v.fenv.release(sr_, msEnvTime(n("fEnvR"), 6), 4.0);
    }
    void renderVoice(MsVoice& v, float* L, float* R, int nFrames) override {
        const auto& w1 = s("osc1Wave");
        const int wave1 = w1 == "pulse" ? 1 : w1 == "noise" ? 2 : 0;
        const auto& w2 = s("osc2Wave");
        const int wave2 = w2 == "rect" ? 1 : w2 == "tri" ? 2 : w2 == "sine" ? 3 : 0;
        const float l1 = float(n("osc1Level") / 100), l2 = b("osc2On") ? float(n("osc2Level") / 100) : 0.f;
        const double semi = clampd(n("osc2Semi"), -24, 24), fine = clampd(n("osc2Fine"), -50, 50);
        const double o2mul = std::pow(2.0, (semi * 100 + fine) / 1200);
        const double fmAmt = n("osc2FM") / 100 * 4, ring = n("ringMod") / 100 * 0.8, sync = n("hardSync") / 100, subL = n("subLevel") / 100 * 0.9;
        const double subDiv = n("subOct") <= -2 ? 0.25 : 0.5;
        const bool crush = b("crushOn");
        const double q = std::pow(2, clampd(n("crushBits"), 1, 16)) - 1;
        const int srRed = int(clampd(n("crushSR"), 1, 64));
        const auto& ft = s("filtType");
        const double cutoff = clampd(n("cutoff"), 20, 18000), reso = n("reso");
        const double qq = 0.7 + reso / 100 * 18;
        const double drv = n("filtDrive") / 100, dk = std::max(0.0001, drv * 8), dn = std::tanh(dk);
        const double dir = b("fEnvInv") ? -1 : 1;
        const double depth = dir * (n("fEnvAmt") / 100) * (dir > 0 ? std::min(9000.0, 18000 - cutoff) : std::min(9000.0, cutoff - 20));
        v.hp.set(20 + n("hp1") / 100 * 1800, 0.5, sr_);
        const double pwBase = clampd(4 + n("osc1PW") / 100 * 92, 2, 98) / 100;
        const double rates[2] = {lfoRate(1), lfoRate(2)};
        int lw[2];
        double cut[2], pit[2], fmL[2], pwL[2], panL_[2], del[2];
        for (int k = 0; k < 2; ++k) {
            const std::string i = std::to_string(k + 1);
            const auto& wv = s(("lfo" + i + "Wave").c_str());
            lw[k] = wv == "tri" ? 1 : wv == "saw" ? 2 : wv == "square" ? 3 : wv == "random" ? 4 : 0;
            cut[k] = n(("lfo" + i + "Cut").c_str()) / 100 * 3200;
            pit[k] = n(("lfo" + i + "Pitch").c_str()) / 100 * 1200;
            fmL[k] = n(("lfo" + i + "FM").c_str()) / 100 * 3;
            pwL[k] = n(("lfo" + i + "PW").c_str()) / 100 * 0.45;
            panL_[k] = n(("lfo" + i + "Pan").c_str()) / 100 * 0.9;
            del[k] = n(("lfo" + i + "Delay").c_str()) / 100 * 2;
        }
        const double bendC = bend() * 100;
        constexpr int kCtl = 16;
        for (int base = 0; base < nFrames; base += kCtl) {
            const int len = std::min(kCtl, nFrames - base);
            double mCut = 0, mPitch = 0, mFm = 0, mPw = 0, mPan = 0;
            for (int k = 0; k < 2; ++k) {
                const double prev = v.lfoPh[k];
                v.lfoPh[k] += rates[k] * len / sr_;
                if (v.lfoPh[k] >= 1) v.lfoPh[k] -= std::floor(v.lfoPh[k]);
                if (v.lfoPh[k] < prev) v.lfoSh[k] = v.rng.next();
                const double fade = del[k] > 0 ? std::min(1.0, v.lfoAge / del[k]) : 1.0;
                const double x = lfoValue(lw[k], v.lfoPh[k], v.lfoSh[k]) * fade;
                mCut += x * cut[k]; mPitch += x * pit[k]; mFm += x * fmL[k]; mPw += x * pwL[k]; mPan += x * panL_[k];
            }
            v.lfoAge += double(len) / sr_;
            const double fc = clampd(cutoff + depth * v.fenv.v, 20, 18000) * cents(mCut);
            const FMode fm = ft == "hp" ? FMode::HP : ft == "bp" ? FMode::BP : ft == "notch" ? FMode::Notch : FMode::LP;
            if (ft == "lp24") { v.f1.set(fc, qFromDb(qq), sr_); v.f2.set(fc, qFromDb(std::max(0.5, qq * 0.6)), sr_); }
            else if (ft == "lp18") { v.f1.set(fc, qFromDb(qq), sr_); v.f2.set(fc, qFromDb(0.5), sr_); }
            else if (ft == "lp12") v.f1.set(fc, qFromDb(qq), sr_);
            else if (ft == "lp6") v.f1.set(fc, qFromDb(0.5), sr_);
            else if (ft == "hp") v.f1.set(fc, qFromDb(std::max(0.5, qq * 0.5)), sr_);
            else if (ft == "bp") v.f1.set(fc, std::max(0.5, qq * 0.7), sr_);
            else v.f1.set(fc, std::max(0.5, qq * 0.5), sr_);
            const bool two = ft == "lp24" || ft == "lp18";
            const float pan = float(clampd(mPan, -1, 1));
            const float gl = panL(pan), gr = panR(pan);
            for (int k = 0; k < len; ++k) {
                v.curF += (v.freq - v.curF) * v.glideK;
                const double f = v.curF * cents(mPitch + bendC);
                const double dt1 = f / sr_;
                const bool wrapSub = v.sub.step(f * subDiv / sr_);
                v.o1.step(dt1);
                float s1;
                if (wave1 == 0) s1 = v.o1.saw(dt1);
                else if (wave1 == 1) s1 = v.o1.pulse(dt1, clampd(pwBase + mPw, 0.02, 0.98));
                else s1 = v.rng.next() * 0.7f;
                const double f2 = f * o2mul + s1 * f * clampd(fmAmt + mFm, 0, 8);
                const double dt2 = std::fabs(f2) / sr_;
                v.o2.step(dt2);
                if (sync > 0 && wrapSub) v.o2.phase = 0;
                float s2 = wave2 == 0 ? v.o2.saw(dt2) : wave2 == 1 ? v.o2.pulse(dt2, 0.5) : wave2 == 2 ? v.o2.triangle(dt2) : v.o2.sine();
                const float sb = v.sub.pulse(f * subDiv / sr_, 0.5);
                float mix = s1 * l1 + s2 * l2 + float(ring) * s1 * s2 + float(subL) * sb;
                if (sync > 0) mix += float(sync * 0.6) * s2 * sb;
                if (crush && (srRed > 1 || q < 65535)) {
                    if (v.holdN <= 0) { v.hold = float(std::round(mix * q) / q); v.holdN = srRed - 1; } else --v.holdN;
                    mix = v.hold;
                }
                float x = drv > 0 ? float(std::tanh(mix * dk) / dn) : mix;
                x = v.f1.run(x, fm);
                if (two) x = v.f2.run(x, FMode::LP);
                x = v.hp.run(x, FMode::HP);
                x *= v.amp.next() * 0.5f;
                v.fenv.next();
                L[base + k] += x * gl;
                R[base + k] += x * gr;
            }
        }
    }
    void post(float* L, float* R, int nFrames) override {
        chorus_.process(L, R, nFrames);
        const double d = delaySec_ * sr_;
        for (int i = 0; i < nFrames; ++i) {
            const float yl = delay_.tap(d), yr = delayR_.tap(d);
            delay_.push(L[i] + yl * delayFb_);
            delayR_.push(R[i] + yr * delayFb_);
            L[i] += yl * delayWet_;
            R[i] += yr * delayWet_;
        }
        if (revWet_ > 0) {
            std::copy(L, L + nFrames, tmpL_.begin());
            std::copy(R, R + nFrames, tmpR_.begin());
            rev_.process(tmpL_.data(), tmpR_.data(), L, R, nFrames, revWet_ * 1.4f);
        }
    }

private:
    DualChorus chorus_;
    Delay delay_, delayR_;
    Reverb rev_;
    double delaySec_ = 0.5;
    float delayFb_ = 0, delayWet_ = 0, revWet_ = 0;
    std::vector<float> tmpL_ = std::vector<float>(8192), tmpR_ = std::vector<float>(8192);
};

// ================================================================================================================
// JP-8000 — Supersaw (7 saws: detune spread and mix), saw, triangle, square, noise or the Feedback Osc; osc 2 with a
// balance control; 24 dB LP / HP / BP with its ADSR (exponential sweep, key track); the ribbon; chorus / flanger.
struct JpVoice : VoiceBase {
    std::array<Osc, 7> saws;
    Osc o2;
    Rng rng{3};
    double freq = 440, curF = 440, glideK = 1;
    Env fenv;
    Svf f1, f2;
};
const double kSawOff[7] = {-1, -0.66, -0.34, 0, 0.34, 0.66, 1};
const double kSawPan[7] = {-0.5, -0.3, -0.1, 0, 0.1, 0.3, 0.5};

class Jp8000 : public PolyEngine<JpVoice> {
public:
    explicit Jp8000(const EngineSpec& s) : PolyEngine(s, 6) {}

protected:
    void prepared() override { chorus_.prepare(sr_); dl_.init(size_t(sr_ * 3)); dr_.init(size_t(sr_ * 3)); }
    void update() override {
        const auto& gm = s("glideMode");
        voiceSetup(std::max(0.004, clampd(n("glide"), 0, 100) / 100 * 0.5), gm == "off" ? 0 : gm == "auto" ? 2 : 1);
        const auto& mode = s("chorusMode");
        const bool on = !mode.empty() && mode != "off";
        chorus_.wet = on ? 0.55f : 0.f;
        chorus_.dry = on ? 0.72f : 1.f;
        chorus_.rate = clampd(n("chorusRate"), 0.05, 8);
        const double d = clampd(n("chorusDepth") / 100, 0, 1);
        if (mode == "flanger") { chorus_.ta = 0.0026; chorus_.tb = 0.0036; chorus_.depth = 0.0008 + d * 0.0022; chorus_.fb = 0.55; }
        else if (mode == "II") { chorus_.ta = 0.018; chorus_.tb = 0.026; chorus_.depth = 0.0016 + d * 0.0048; chorus_.fb = 0.04; }
        else { chorus_.ta = 0.0125; chorus_.tb = 0.0195; chorus_.depth = 0.0008 + d * 0.0026; chorus_.fb = 0; }
        delaySec_ = clampd(syncBeats(s("delayDiv")) * 60 / std::max(40.0, bpm()), 0.01, 2.9);
        dFb_ = float(clampd(n("delayFb") / 100, 0, 0.95));
        dWet_ = float(clampd(n("delayMix") / 100, 0, 1));
        outGain_ = 1.2;
    }
    double ribbon() { return ((n("ribbon") - 64) / 64) * (clampd(n("ribbonRange"), 1, 24) / 12); }
    void start(JpVoice& v, int note, float vel, bool fresh, bool slide, double glide) override {
        const double f = mtof(note) * std::pow(2.0, ribbon());
        if (fresh) {
            v.rng = Rng(uint32_t(note * 977 + pool_.clock));
            for (auto& o : v.saws) o.phase = v.rng.uni();
            v.curF = glide > 0 && lastFreq_ > 0 ? lastFreq_ : f;
        }
        v.freq = f;
        v.glideK = glide > 0 ? 1 - std::exp(-3.0 / std::max(1.0, glide / 3 * 3 * sr_)) : 1;
        if (glide <= 0) v.curF = f;
        if (slide) {
            if (v.amp.stage == Env::Release) v.amp.stage = Env::Decay;
            if (v.fenv.stage == Env::Release) v.fenv.stage = Env::Decay;
            return;
        }
        const double lvl = clampd(vel * clampd(n("level"), 0, 100) / 100, 0.0001, 1);
        v.amp.gate(sr_, lvl, std::max(0.002, msEnvTime(n("aA"), 0.6)), std::max(0.01, msEnvTime(n("aD"), 3)), clampd(n("aS") / 127, 0, 1), 4.0);
        v.fenv.linearAttack = true;
        v.fenv.gate(sr_, 1.0, std::max(0.003, msEnvTime(n("fA"), 0.6)), std::max(0.01, msEnvTime(n("fD"), 3)), clampd(n("fS") / 127, 0, 1), 4.0);
    }
    void release(JpVoice& v) override {
        v.amp.release(sr_, std::max(kDeClick, msEnvTime(n("aR"), 4)), 5.0);
        v.fenv.release(sr_, std::max(0.02, msEnvTime(n("fR"), 4)), 5.0);
    }
    void renderVoice(JpVoice& v, float* L, float* R, int nFrames) override {
        const auto& w = s("osc1Wave");
        const int wave = w == "saw" ? 1 : w == "triangle" ? 2 : w == "square" ? 3 : w == "noise" ? 4 : w == "feedback" ? 5 : 0;
        const auto& w2s = s("osc2Wave");
        const int w2 = w2s == "square" ? 1 : w2s == "triangle" ? 2 : w2s == "sine" ? 3 : w2s == "noise" ? 4 : 0;
        const double bal = clampd(n("balance"), 0, 100) / 100;
        const float g1 = float(std::cos(bal * kPi / 2) * clampd(n("osc1Level") / 100, 0, 1)), g2 = float(std::sin(bal * kPi / 2));
        const double spread = clampd(n("superDetune"), 0, 100) / 100 * 42, mix = clampd(n("superMix") / 100, 0, 1);
        const double mul2 = std::pow(2.0, clampd(n("osc2Semi"), -24, 24) / 12 + clampd(n("osc2Fine"), -50, 50) / 1200);
        const auto& ft = s("filtType");
        const FMode fm = ft == "hp24" ? FMode::HP : ft == "bp24" ? FMode::BP : FMode::LP;
        const double reso = clampd(n("reso"), 0, 100) / 100;
        const double q1 = fm == FMode::LP ? 0.7 + std::pow(reso, 1.4) * 22 : 1 + reso * 18;
        const double kt = clampd(n("keyTrack"), 0, 100) / 100;
        const double baseCut = clampd(clampd(n("cutoff"), 20, 18000) * std::pow(2.0, kt * ((v.note - 60) / 12.0)), 20, 18000);
        const double depth = clampd(n("envDepth"), 0, 100) / 100 * 4;
        const double bendC = bend() * 100;
        constexpr int kCtl = 16;
        for (int base = 0; base < nFrames; base += kCtl) {
            const int len = std::min(kCtl, nFrames - base);
            const double fc = clampd(baseCut * std::pow(2.0, depth * v.fenv.v), 20, 18000);
            v.f1.set(fc, fm == FMode::LP || fm == FMode::HP ? qFromDb(q1) : q1, sr_);
            v.f2.set(fc, fm == FMode::BP ? 0.7 : qFromDb(0.7), sr_);
            for (int k = 0; k < len; ++k) {
                v.curF += (v.freq - v.curF) * v.glideK;
                const double f = v.curF * cents(bendC);
                float l = 0, r = 0;
                if (wave == 0 || wave == 1) {
                    const int cnt = wave == 0 ? 7 : 1;
                    for (int i = 0; i < cnt; ++i) {
                        const double fi = f * (wave == 0 ? cents(kSawOff[i] * spread) : 1.0);
                        auto& o = v.saws[size_t(wave == 0 ? i : 3)];
                        o.step(fi / sr_);
                        const float sm = o.saw(fi / sr_) * float(wave == 1 ? 1.0 : i == 3 ? 1 - mix * 0.45 : mix * 0.62);
                        const double pn = wave == 0 ? kSawPan[i] : 0;
                        l += sm * panL(pn) * 0.7071f;
                        r += sm * panR(pn) * 0.7071f;
                    }
                } else {
                    auto& o = v.saws[3];
                    o.step(f / sr_);
                    float sm;
                    if (wave == 2) sm = o.triangle(f / sr_);
                    else if (wave == 3) sm = o.pulse(f / sr_, 0.5);
                    else if (wave == 4) sm = v.rng.next();
                    else {  // feedback osc: a saw through two saturating stages
                        const float sw = o.saw(f / sr_);
                        sm = float(std::tanh(std::tanh(sw * 6.4) / std::tanh(6.4) * 0.75 * 4.0) / std::tanh(4.0));
                    }
                    l = r = sm;
                }
                v.o2.step(f * mul2 / sr_);
                const float s2 = w2 == 0 ? v.o2.saw(f * mul2 / sr_) : w2 == 1 ? v.o2.pulse(f * mul2 / sr_, 0.5) : w2 == 2 ? v.o2.triangle(f * mul2 / sr_)
                               : w2 == 3 ? v.o2.sine() : v.rng.next();
                const float a = v.amp.next();
                v.fenv.next();
                float xl = l * g1 + s2 * g2, xr = r * g1 + s2 * g2;
                // the stereo stack shares one filter pair per side
                const float mono = 0.5f * (xl + xr), side = 0.5f * (xl - xr);
                float y = v.f2.run(v.f1.run(mono, fm), fm);
                L[base + k] += (y + side * 0.5f) * a * 0.5f;
                R[base + k] += (y - side * 0.5f) * a * 0.5f;
            }
        }
    }
    void post(float* L, float* R, int nFrames) override {
        chorus_.process(L, R, nFrames);
        const double d = delaySec_ * sr_;
        for (int i = 0; i < nFrames; ++i) {
            const float yl = dl_.tap(d), yr = dr_.tap(d);
            dl_.push(L[i] + yl * dFb_);
            dr_.push(R[i] + yr * dFb_);
            L[i] += yl * dWet_;
            R[i] += yr * dWet_;
        }
    }

private:
    DualChorus chorus_;
    Delay dl_, dr_;
    double delaySec_ = 0.5;
    float dFb_ = 0, dWet_ = 0;
};

// ================================================================================================================
// SUB BASS — sine / triangle / analog (sine body + a slightly detuned saw), sub an octave down, body, drift, drive
// with warmth (asymmetry), punch, a resonant low-pass with key track.
struct SubVoice : VoiceBase {
    Osc o, sub, saw;
    double freq = 55, curF = 55, glideK = 1, driftPh = 0, punch = 0;
    Svf lp;
};

class SubBass : public PolyEngine<SubVoice> {
public:
    explicit SubBass(const EngineSpec& s) : PolyEngine(s, 4) {}

protected:
    void update() override {
        const auto& gm = s("glideMode");
        voiceSetup(std::max(0.004, clampd(n("glide"), 0, 100) / 100 * 0.45), gm == "off" ? 0 : 1);
        outGain_ = clampd(n("level"), 0, 100) / 100 * 0.9;
        fx_.set({}, bpm());
    }
    void start(SubVoice& v, int note, float vel, bool fresh, bool slide, double glide) override {
        const double ratio = std::pow(2.0, clampd(n("tune"), -24, 24) / 12 + clampd(n("fine"), -50, 50) / 1200);
        const double f = mtof(note) * ratio;
        if (fresh) v.curF = glide > 0 && lastFreq_ > 0 ? lastFreq_ * ratio : f;
        v.freq = f;
        v.glideK = glide > 0 ? 1 - std::exp(-3.0 / std::max(1.0, glide * sr_)) : 1;
        if (glide <= 0) v.curF = f;
        if (slide) { if (v.amp.stage == Env::Release) v.amp.stage = Env::Decay; return; }
        const double sense = clampd(n("velSense"), 0, 100) / 100;
        const double lvl = clampd((1 - sense) + sense * vel, 0.05, 1);
        v.amp.linearAttack = true;
        v.amp.gate(sr_, lvl, std::max(0.002, msEnvTime(n("aA"), 0.6)), std::max(0.01, msEnvTime(n("aD"), 3)), clampd(n("aS") / 127, 0, 1), 4.0);
        v.punch = clampd(n("punch"), 0, 100) / 100;
    }
    void release(SubVoice& v) override { v.amp.release(sr_, std::max(kDeClick, msEnvTime(n("aR"), 4)), 5.0); }
    void renderVoice(SubVoice& v, float* L, float* R, int nFrames) override {
        const auto& w = s("wave");
        const float body = float(clampd(n("body"), 0, 100) / 100), subL = float(clampd(n("subLevel"), 0, 100) / 100);
        const float tri = w == "triangle" ? 1.f : w == "analog" ? 0.55f : 0.f, sawL = w == "analog" ? body : 0.f;
        const double drive = clampd(n("drive"), 0, 100) / 100, warmth = clampd(n("warmth"), 0, 100) / 100 * 0.35;
        const double k = std::max(0.0001, drive * 8), tk = std::tanh(k);
        const double drift = clampd(n("drift"), 0, 100) / 100 * 14;
        const double kt = clampd(n("keyTrack"), 0, 100) / 100;
        v.lp.set(clampd(clampd(n("cutoff"), 20, 3000) * std::pow(2.0, kt * ((v.note - 60) / 12.0)), 20, 4000), qFromDb(0.7 + clampd(n("reso"), 0, 100) / 100 * 14), sr_);
        for (int i = 0; i < nFrames; ++i) {
            v.curF += (v.freq - v.curF) * v.glideK;
            v.driftPh += 0.13 / sr_;
            const double dr = cents(std::sin(kTau * v.driftPh) * drift + bend() * 100);
            const double f = v.curF * dr;
            v.o.step(f / sr_); v.sub.step(f * 0.5 / sr_); v.saw.step(f * 1.004 / sr_);
            float x = (w == "triangle" ? 0.f : v.o.sine()) * body + v.o.triangle(f / sr_) * tri + v.saw.saw(f * 1.004 / sr_) * sawL + v.sub.sine() * subL;
            if (drive > 0) x = float((std::tanh((x + warmth) * k) - std::tanh(warmth * k)) / tk);
            x = v.lp.run(x, FMode::LP);
            const float a = v.amp.next();
            const float p = v.amp.stage == Env::Attack || v.amp.stage == Env::Decay ? float(1 + v.punch * 0.6 * (v.amp.v / std::max(1e-4, v.amp.peak))) : 1.f;
            L[i] += x * a * p * 0.6f;
            R[i] += x * a * p * 0.6f;
        }
    }
};

// ================================================================================================================
// RETRO — NES / Game Boy / C64 / Mega Drive / PS1: pulse (duty snapped on the NES and Game Boy, PWM elsewhere),
// triangle, saw, white or periodic noise, two-operator FM with a decaying index; the DAC bit depth (capped by the
// console), a resonant SID filter on the C64 (a tone low-pass elsewhere), vibrato and the per-hit pitch sweep.
struct RetroVoice : VoiceBase {
    Osc saw, car, mod, pwm, vib;
    Rng rng{5};
    double freq = 440, curF = 440, glideK = 1, sweep = 1, sweepK = 0, fmIdx = 0, fmK = 0, noisePh = 0;
    uint16_t lfsr = 1;
    float noiseHold = 0;
    Svf filt;
};

class Retro : public PolyEngine<RetroVoice> {
public:
    explicit Retro(const EngineSpec& s) : PolyEngine(s, 4) {}

protected:
    void update() override {
        const auto& gm = s("glideMode");
        voiceSetup(std::max(0.004, clampd(n("glide"), 0, 100) / 100 * 0.45), gm == "off" ? 0 : 1);
        outGain_ = clampd(n("level"), 0, 100) / 100;
        fx_.set({}, bpm());
    }
    void start(RetroVoice& v, int note, float vel, bool fresh, bool slide, double glide) override {
        const double base = mtof(note) * std::pow(2.0, clampd(n("tune"), -24, 24) / 12 + clampd(n("fine"), -50, 50) / 1200);
        if (fresh) v.curF = glide > 0 && lastFreq_ > 0 ? lastFreq_ : base;
        v.freq = base;
        v.glideK = glide > 0 ? 1 - std::exp(-3.0 / std::max(1.0, glide * sr_)) : 1;
        if (glide <= 0) v.curF = base;
        const double sw = clampd(n("sweep"), -24, 24);
        v.sweep = glide <= 0 && sw != 0 ? std::pow(2.0, sw / 12) : 1;
        v.sweepK = std::pow(1.0 / std::max(1e-9, v.sweep), 1.0 / std::max(1.0, std::max(0.004, msEnvTime(n("sweepTime"), 0.6)) * sr_));
        const double idx = clampd(n("fmIndex"), 0, 100) / 100 * 8;
        v.fmIdx = idx * clampd(n("fmRatio"), 0.5, 8);
        v.fmK = std::pow(0.12, 1.0 / std::max(1.0, std::max(0.02, msEnvTime(n("fmDecay"), 2.5)) * sr_));
        if (slide) { if (v.amp.stage == Env::Release) v.amp.stage = Env::Decay; return; }
        const double sense = clampd(n("velSense"), 0, 100) / 100;
        v.amp.linearAttack = true;
        v.amp.gate(sr_, clampd((1 - sense) + sense * vel, 0.05, 1), std::max(0.002, msEnvTime(n("aA"), 0.6)), std::max(0.01, msEnvTime(n("aD"), 3)),
                   clampd(n("aS") / 127, 0, 1), 4.0);
    }
    void release(RetroVoice& v) override { v.amp.release(sr_, std::max(kDeClick, msEnvTime(n("aR"), 4)), 5.0); }
    void renderVoice(RetroVoice& v, float* L, float* R, int nFrames) override {
        const auto& con = s("console");
        const bool snap = con == "nes" || con == "gameboy", sid = con == "c64";
        const double maxBits = snap ? 4 : con == "ps1" ? 16 : 8;
        const auto& w = s("wave");
        double duty = clampd(n("duty"), 5, 95);
        if (snap) {
            const double steps[4] = {12.5, 25, 50, 75};
            double best = steps[0];
            for (double st : steps) if (std::fabs(st - duty) < std::fabs(best - duty)) best = st;
            duty = best;
        }
        const double pwmD = snap ? 0 : clampd(n("pwmDepth"), 0, 100) / 100 * 0.85 * 0.5, pwmR = 0.2 + clampd(n("pwmRate"), 0, 100) / 100 * 9;
        const double vibR = 2 + clampd(n("vibRate"), 0, 100) / 100 * 10, vibD = clampd(n("vibDepth"), 0, 100) / 100 * 70;
        const double levels = std::pow(2.0, std::round(std::min(clampd(n("bits"), 2, 16), maxBits)));
        const auto& fmode = s("filterMode");
        const FMode fm = sid && fmode == "bp" ? FMode::BP : sid && fmode == "hp" ? FMode::HP : FMode::LP;
        const double qv = sid ? 0.7 + clampd(n("reso"), 0, 100) / 100 * 16 : 0.7 + clampd(n("reso"), 0, 100) / 100 * 1.5;
        v.filt.set(clampd(n("cutoff"), 100, 12000), fm == FMode::BP ? qv : qFromDb(qv), sr_);
        const bool periodic = s("noiseMode") == "periodic";
        const double ratio = clampd(n("fmRatio"), 0.5, 8);
        for (int i = 0; i < nFrames; ++i) {
            v.curF += (v.freq - v.curF) * v.glideK;
            if (v.sweep != 1) { v.sweep *= v.sweepK; if ((v.sweepK > 1 && v.sweep > 1) || (v.sweepK < 1 && v.sweep < 1)) v.sweep = 1; }
            v.vib.step(vibR / sr_);
            const double f = v.curF * v.sweep * cents(v.vib.sine() * vibD + bend() * 100);
            const double dt = f / sr_;
            float x = 0;
            if (w == "pulse") {
                v.pwm.step(pwmR / sr_);
                v.saw.step(dt);
                x = v.saw.pulse(dt, clampd(duty / 100 + v.pwm.sine() * pwmD, 0.02, 0.98));
            } else if (w == "triangle") { v.saw.step(dt); const double ph = v.saw.phase; x = float(ph < 0.5 ? 4 * ph - 1 : 3 - 4 * ph); if (snap) x = std::round(x * 7.5f) / 7.5f; }
            else if (w == "saw") { v.saw.step(dt); x = v.saw.saw(dt); }
            else if (w == "fm") {
                v.mod.step(f * ratio / sr_);
                v.fmIdx *= v.fmK;
                v.car.step(std::fabs(f + v.mod.sine() * v.fmIdx * f) / sr_);
                x = v.car.sine();
            } else {  // noise: white, or the 93-step LFSR loop clocked at the note
                if (periodic) {
                    v.noisePh += f * 93 / sr_ / 93.0 * 1.0;
                    while (v.noisePh >= 1.0 / 93) {
                        v.noisePh -= 1.0 / 93;
                        const uint16_t bit = uint16_t((v.lfsr ^ (v.lfsr >> 6)) & 1);
                        v.lfsr = uint16_t((v.lfsr >> 1) | (bit << 14));
                        v.noiseHold = (v.lfsr & 1) ? 0.9f : -0.9f;
                    }
                    x = v.noiseHold;
                } else {
                    v.noisePh += clampd(f / 261.63, 0.3, 6) * 44100.0 / sr_;
                    while (v.noisePh >= 1) { v.noisePh -= 1; v.noiseHold = v.rng.next(); }
                    x = v.noiseHold;
                }
            }
            x = float(std::round((x + 1) * 0.5 * (levels - 1)) / (levels - 1) * 2 - 1);
            x = v.filt.run(x * 0.45f, fm);
            const float a = v.amp.next();
            L[i] += x * a;
            R[i] += x * a;
        }
    }
};

// ================================================================================================================
// PROPHECY — MOSS models (STANDARD, COMB, VPM, MOD, BRASS, REED, PLUCK) for two oscillators, sub, noise, the wave
// shaper (CLIP / RESONANT / FOLD / ASYM), two multimode filters in series or parallel, filter / amp EGs, the LFO and
// ribbon, the effects rack.
struct MossOsc {
    Osc car, mod;
    Delay dl;
    Svf f1, f2;
    Rng rng{9};
    double burst = 0, lipF = 0, lipT = 0, scoop = 0, fbz = 0;
    OnePole damp;
    void init(double sr) { dl.init(size_t(sr * 0.1)); }
};
struct ProVoice : VoiceBase {
    MossOsc a, b;
    Osc sub;
    Rng rng{11};
    double freq = 220, curF = 220, glideK = 1;
    Env fenv;
    Svf f1, f2;
    bool init = false;
};

class Prophecy : public PolyEngine<ProVoice> {
public:
    explicit Prophecy(const EngineSpec& s) : PolyEngine(s, 4) {}

protected:
    void update() override {
        const auto& gm = s("glideMode");
        voiceSetup(std::max(0.004, clampd(n("glide"), 0, 100) / 100 * 0.5), gm == "off" ? 0 : gm == "auto" ? 2 : 1);
        outGain_ = clampd(n("level"), 0, 100) / 100;
        FxSettings f;
        f.drive = n("fxDist"); f.chorusDepth = n("chorusDepth"); f.chorusRate = n("chorusRate"); f.delayDiv = s("delayDiv");
        f.delayFb = n("delayFb"); f.delayMix = n("delayMix"); f.revMix = n("revMix");
        fx_.set(f, bpm());
        m_[0] = model(s("o1Model"));
        m_[1] = model(s("o2Model"));
        tab_[0] = morphWave(m_[0] == 4 ? n("o1Wave") * 0.4 : m_[0] == 5 ? 50 + clampd(n("o1Wave"), 0, 100) * 0.45 : n("o1Wave"));
        tab_[1] = morphWave(n("o2Wave"));
    }
    static int model(const std::string& m) {
        if (m == "COMB") return 1;
        if (m == "VPM") return 2;
        if (m == "MOD") return 3;
        if (m == "BRASS") return 4;
        if (m == "REED") return 5;
        if (m == "PLUCK") return 6;
        return 0;
    }
    void start(ProVoice& v, int note, float vel, bool fresh, bool slide, double glide) override {
        if (!v.init) { v.a.init(sr_); v.b.init(sr_); v.init = true; v.rng = Rng(uint32_t(note * 31 + pool_.clock)); }
        const double f = mtof(note);
        if (fresh) v.curF = glide > 0 && lastFreq_ > 0 ? lastFreq_ : f;
        v.freq = f;
        v.glideK = glide > 0 ? 1 - std::exp(-3.0 / std::max(1.0, glide * sr_)) : 1;
        if (glide <= 0) v.curF = f;
        if (slide) {
            if (v.amp.stage == Env::Release) v.amp.stage = Env::Decay;
            if (v.fenv.stage == Env::Release) v.fenv.stage = Env::Decay;
            return;
        }
        const double sense = clampd(n("velSense"), 0, 100) / 100;
        const double lvl = clampd((1 - sense) + sense * vel, 0.05, 1);
        v.amp.gate(sr_, lvl, std::max(0.002, msEnvTime(n("aA"), 3)), std::max(0.01, msEnvTime(n("aD"), 6)), clampd(n("aS") / 127, 0, 1), 3.0);
        v.fenv.linearAttack = true;
        v.fenv.gate(sr_, 1.0, std::max(0.002, msEnvTime(n("fA"), 3)), std::max(0.01, msEnvTime(n("fD"), 6)), clampd(n("fS") / 127, 0, 1), 3.0);
        excite(v.a, m_[0], n("o1Edit") / 100, vel, f * std::pow(2.0, clampd(n("o1Semi"), -24, 24) / 12));
        excite(v.b, m_[1], n("o2Edit") / 100, vel, f);
    }
    static void excite(MossOsc& o, int m, double e, double vel, double f) {
        if (m == 6) o.burst = 0.9 * vel;
        if (m == 4) { o.lipF = f * 1.2; o.lipT = f * (2 + (e + vel) * 6); o.scoop = -70 * (0.4 + e); }
    }
    void release(ProVoice& v) override {
        v.amp.release(sr_, std::max(kDeClick, msEnvTime(n("aR"), 6)), 4.0);
        v.fenv.release(sr_, std::max(0.01, msEnvTime(n("fR"), 6)), 3.0);
    }
    float runOsc(MossOsc& o, int m, const Table& tab, double f, double e) {
        const double dt = f / sr_;
        switch (m) {
            case 2: {  // VPM: sine carrier, ratio from WAVE, index from EDIT
                o.mod.step(f * vpmRatio_ / sr_);
                o.car.step(std::fabs(f + o.mod.sine() * f * e * 5) / sr_);
                return o.car.sine();
            }
            case 3: {  // MOD: ring modulation blend
                o.car.step(dt);
                o.mod.step(f * (1.5 + e * 2.7) / sr_);
                const float c = tab.read(o.car.phase, f, sr_);
                return c * float(1 - e) + c * o.mod.sine() * float(e);
            }
            case 1: {  // COMB: carrier + noise into a tuned feedback delay
                o.car.step(dt);
                const float in = (tab.read(o.car.phase, f, sr_) + o.rng.next() * float(0.25 + e * 0.3)) * 0.35f;
                const float y = o.dl.tap(sr_ / std::max(20.0, f));
                o.dl.push(in + y * float(0.5 + e * 0.47));
                return y;
            }
            case 6: {  // PLUCK: Karplus-Strong
                const float ex = o.burst > 0 ? o.rng.next() * float(o.burst) : 0.f;
                o.burst = std::max(0.0, o.burst - 0.9 / (0.012 * sr_));
                o.damp.setLp(1200 + e * 10000, sr_);
                const float y = o.damp.lp(o.dl.tap(sr_ / std::max(20.0, f)));
                o.dl.push(ex + y * float(0.985 + e * 0.012));
                return y;
            }
            case 4: {  // BRASS: lip low-pass opening with the breath, a scoop into the note
                o.scoop *= 1 - 1.0 / (0.03 * sr_);
                const double ff = f * cents(o.scoop);
                o.car.step(ff / sr_);
                o.lipF += (o.lipT - o.lipF) * (1 - std::exp(-1.0 / ((0.05 + (1 - e) * 0.08) * sr_)));
                o.f1.set(std::max(30.0, o.lipF), qFromDb(2 + e * 4), sr_);
                return o.f1.run(tab.read(o.car.phase, ff, sr_), FMode::LP);
            }
            case 5: {  // REED: bore band-pass + breath noise
                o.car.step(dt);
                o.f1.set(f * 3, 0.9, sr_);
                o.f2.set(f * 2, 2, sr_);
                return o.f1.run(tab.read(o.car.phase, f, sr_), FMode::BP) + o.f2.run(o.rng.next(), FMode::BP) * float(e * 0.45);
            }
            default:
                o.car.step(dt);
                return tab.read(o.car.phase, f, sr_);
        }
    }
    float shape(float x, int table, double d, double k) const {
        double f;
        if (table == 1) f = std::sin(x * (1 + d * 7)) * (0.6 + 0.4 * std::cos(x * 3));
        else if (table == 2) f = std::sin(kPi / 2 * x * (1 + d * 5));
        else if (table == 3) f = std::tanh((x + 0.35 * d) * (1 + d * 4)) - std::tanh(0.35 * d * (1 + d * 4));
        else f = std::tanh(x * (1 + d * 6)) / std::tanh(1 + d * 6);
        const double y = (1 - d) * x + d * f;
        return float(std::tanh(y * k) / std::tanh(k));
    }
    void renderVoice(ProVoice& v, float* L, float* R, int nFrames) override {
        vpmRatio_ = 1 + std::round(clampd(n("o1Wave"), 0, 100) / 25);
        const double e1 = clampd(n("o1Edit"), 0, 100) / 100, e2 = clampd(n("o2Edit"), 0, 100) / 100;
        const double s1 = std::pow(2.0, clampd(n("o1Semi"), -24, 24) / 12), s2 = std::pow(2.0, (clampd(n("o2Semi"), -24, 24) + clampd(n("o2Fine"), -50, 50) / 100) / 12);
        const float l1 = float(n("o1Level") / 100), l2 = float(n("o2Level") / 100), subL = float(n("subLevel") / 100 * 0.8), nz = float(n("noise") / 100 * 0.5);
        const double rib = (clampd(n("ribbon"), 0, 127) - 64) / 64;
        const auto& rd = s("ribbonDest");
        const auto& wt = s("wsTable");
        const int table = wt == "RESONANT" ? 1 : wt == "FOLD" ? 2 : wt == "ASYM" ? 3 : 0;
        const double wsD = std::round(clampd(n("wsDepth") + (rd == "SHAPE" ? rib * 60 : 0), 0, 100)) / 100;
        const double wsK = 1 + std::round(clampd(n("drive"), 0, 100)) / 100 * 9;
        auto ftype = [](const std::string& t) { return t == "HPF" ? FMode::HP : t == "BPF" ? FMode::BP : t == "BRF" ? FMode::Notch : FMode::LP; };
        const FMode t1 = ftype(s("f1Type")), t2 = ftype(s("f2Type"));
        const bool thru = s("f2Type") == "THRU", par = s("fRoute") == "PARALLEL" && !thru;
        const double kt = std::pow(2.0, clampd(n("keyTrack"), 0, 100) / 100 * ((v.note - 60) / 12.0));
        const double q1 = 0.5 + clampd(n("reso"), 0, 100) / 100 * 18, q2 = 0.5 + clampd(n("f2Reso"), 0, 100) / 100 * 18;
        const double feg = clampd(n("fegAmt"), -100, 100) / 100 * 4800;
        const double ribP = rd == "PITCH" ? rib * clampd(n("ribbonRange"), 1, 24) * 100 : 0, ribC = rd == "CUTOFF" ? rib * 4800 : 0;
        // the global LFO
        const double rate = clampd(n("lfoRate"), 0.05, 20);
        const auto& lw = s("lfoWave");
        const int lwave = lw == "SAW" ? 2 : lw == "SQUARE" ? 3 : lw == "S&H" ? 4 : 1;
        const double lfoP = clampd(n("lfoPitch"), 0, 100) / 100 * 600, lfoC = clampd(n("lfoCut"), 0, 100) / 100 * 3600, lfoA = clampd(n("lfoAmp"), 0, 100) / 100 * 0.9;
        constexpr int kCtl = 16;
        for (int base = 0; base < nFrames; base += kCtl) {
            const int len = std::min(kCtl, nFrames - base);
            const double lv = lfoValue(lwave, frac(lfoPh_ + rate * base / sr_), lfoSh_);
            const double fcMod = cents(lv * lfoC + ribC + feg * v.fenv.v);
            const auto setF = [&](Svf& f, double fc, FMode m, double q) { f.set(clampd(fc * kt, 20, 20000) * fcMod, m == FMode::LP || m == FMode::HP ? qFromDb(q) : q, sr_); };
            setF(v.f1, n("cutoff"), t1, q1);
            setF(v.f2, n("f2Cut"), t2, q2);
            for (int k = 0; k < len; ++k) {
                v.curF += (v.freq - v.curF) * v.glideK;
                const double f = v.curF * cents(lv * lfoP + ribP + bend() * 100);
                const float o1 = runOsc(v.a, m_[0], *tab_[0], f * s1, e1), o2 = runOsc(v.b, m_[1], *tab_[1], f * s2, e2);
                v.sub.step(f * s1 * 0.5 / sr_);
                float x = (o1 * l1 + o2 * l2 + v.sub.sine() * subL + v.rng.next() * nz) * 0.6f;
                x = shape(x, table, wsD, wsK);
                float y;
                if (par) y = v.f1.run(x, t1) + v.f2.run(x, t2);
                else { y = v.f1.run(x, t1); if (!thru) y = v.f2.run(y, t2); }
                const float a = v.amp.next();
                v.fenv.next();
                y *= a * float(1 + lv * lfoA);
                L[base + k] += y;
                R[base + k] += y;
            }
        }
    }
    void post(float* L, float* R, int nFrames) override {
        const double rate = clampd(n("lfoRate"), 0.05, 20);
        const double prev = lfoPh_;
        lfoPh_ += rate * nFrames / sr_;
        if (lfoPh_ >= 1) { lfoPh_ -= std::floor(lfoPh_); }
        if (lfoPh_ < prev) lfoSh_ = lfoRng_.next();
        fx_.process(L, R, nFrames);
    }

private:
    int m_[2]{0, 0};
    TablePtr tab_[2];
    double vpmRatio_ = 1, lfoPh_ = 0;
    float lfoSh_ = 0;
    Rng lfoRng_{99};
};

}  // namespace

std::unique_ptr<Engine> makeMaxSynth(const EngineSpec& s) { return std::make_unique<MaxSynth>(s); }
std::unique_ptr<Engine> makeJp8000(const EngineSpec& s) { return std::make_unique<Jp8000>(s); }
std::unique_ptr<Engine> makeSubBass(const EngineSpec& s) { return std::make_unique<SubBass>(s); }
std::unique_ptr<Engine> makeRetro(const EngineSpec& s) { return std::make_unique<Retro>(s); }
std::unique_ptr<Engine> makeProphecy(const EngineSpec& s) { return std::make_unique<Prophecy>(s); }

}  // namespace maxdesk::synth
