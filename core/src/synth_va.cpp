// The analogue voice core shared by the MONOLOGUE, TD-3 and MICROKORG emulations (the tracker's vaCore): two
// oscillators with SHAPE, sync / ring / cross-mod, sub and noise, LP24 / LP12 / diode ladder / BP / HP filters, filter,
// amp and pitch EGs, two LFOs, accent, glide or 303 slide, unison, then drive and the FX rack.
#include "synth_engines.hpp"

namespace maxdesk::synth {

using namespace dsp;

namespace {
const double kVowels[5][2] = {{730, 1090}, {530, 1840}, {270, 2290}, {570, 840}, {300, 870}};

double waveFn(const std::string& kind, double x, double s) {
    if (kind == "SQR" || kind == "PULSE") return x < 0.5 - s * 0.46 ? 1 : -1;
    if (kind == "TRI") {
        const double tri = x < 0.5 ? 4 * x - 1 : 3 - 4 * x;
        return std::sin(kPi / 2 * tri * (1 + s * 4));
    }
    if (kind == "SINE") return std::sin(kTau * x) * (1 - s) + std::sin(kTau * x * 2) * s * 0.6;
    return (1 - 2 * x) * (1 - s * 0.5) + (1 - 2 * frac(2 * x)) * s * 0.5;  // SAW
}
}  // namespace

TablePtr vaWave(const std::string& kind, int step) {
    step = std::clamp(step, 0, 32);
    const double s = step / 32.0;
    if (kind == "VOX")
        return cachedTable("vox" + std::to_string(int(std::lround(s * 24))), [s] {
            const double v = std::min(4 - 0.001, s * 4);
            const int i = int(v);
            const double t = v - i;
            const double f1 = kVowels[i][0] + (kVowels[i + 1][0] - kVowels[i][0]) * t, f2 = kVowels[i][1] + (kVowels[i + 1][1] - kVowels[i][1]) * t;
            std::vector<float> a(64, 0.f);
            for (int n = 1; n < 64; ++n) {
                const double f = n * 220.0;
                auto fm = [&](double c, double bw) { return 1 / (1 + std::pow((f - c) / bw, 2)); };
                a[size_t(n)] = float((1.0 / n) * (0.2 + fm(f1, 90) * 3 + fm(f2, 120) * 2));
            }
            return tableFromHarmonics(a);
        });
    if (kind == "DWGS") {
        const int k = std::clamp(int(std::lround(s * 63)), 0, 63);
        return cachedTable("dwgs" + std::to_string(k), [k] {
            std::vector<float> a(64, 0.f);
            long long seed = 9301LL * (k + 7);
            auto rnd = [&] { seed = (seed * 16807) % 2147483647; return double(seed) / 2147483647.0; };
            const double tilt = 0.5 + (k % 8) / 6.0;
            const bool odd = k % 3 == 0;
            for (int n = 1; n < 64; ++n) {
                const double base = 1 / std::pow(n, tilt), keep = odd && n % 2 == 0 ? 0.1 : 1, peak = k >= 32 && n == 3 + (k % 13) ? 3 : 1;
                a[size_t(n)] = float(base * keep * peak * (0.4 + rnd() * 0.9));
            }
            return tableFromHarmonics(a);
        });
    }
    const std::string kk = kind == "PULSE" ? "SQR" : kind;
    return cachedTable("va" + kk + std::to_string(step), [kk, s] { return tableFromFn([&](double x) { return waveFn(kk, x, s); }); });
}

void warmTables() {
    for (const char* w : {"SAW", "SQR", "TRI", "SINE", "VOX"})
        for (int s = 0; s <= 32; ++s) vaWave(w, s);
    for (int k = 0; k <= 32; ++k) vaWave("DWGS", k);
}

// ---- VaEngine -----------------------------------------------------------------------------------------------------------
void VaEngine::prepare(double sr) {
    sr_ = sr;
    pool_.init(maxPoly_ + 3);
    busL_.assign(8192, 0.f);
    busR_.assign(8192, 0.f);
    fx_.prepare(sr, 8192);
    if (chorus_) chorus_->prepare(sr);
    post_ = {};
    lfoGain_ = {1, 1};
    refresh(true);
}

float VaEngine::Bq::run(float xf, int ch) {
    const double x = xf, y = b0 * x + z1[ch];
    z1[ch] = b1 * x - a1 * y + z2[ch];
    z2[ch] = b2 * x - a2 * y;
    return float(y);
}

void VaEngine::update() {
    c_ = toCore();
    // The unified voice mode has the last word (the tracker's applyParams).
    const auto& vm = s("voiceMode");
    if (!vm.empty()) {
        mode_ = voiceModeFrom(vm);
        if (mode_ == VoiceMode::Poly) { c_.mono = false; c_.poly = std::clamp(int(n("poly") > 0 ? n("poly") : c_.poly), 1, maxPoly_); }
        else {
            c_.mono = true;
            c_.poly = 1;
            c_.slide = mode_ == VoiceMode::Glide;
            if (mode_ == VoiceMode::Glide && spec_.kind != "td3" && c_.glide > 0) c_.slideTime = c_.glide;
            if (mode_ == VoiceMode::Glide && !(c_.slideTime > 0)) c_.slideTime = 0.06;
        }
    } else mode_ = c_.mono ? (c_.slide ? VoiceMode::Glide : VoiceMode::Mono) : VoiceMode::Poly;
    for (int i = 0; i < 2; ++i) {
        const auto& oc = c_.osc[size_t(i)];
        waveKind_[size_t(i)] = !oc.used ? -1 : oc.wave == "NOISE" ? 1 : 0;
        if (oc.used && oc.wave != "NOISE")
            for (int st = 0; st <= 32; ++st) tables_[size_t(i)][size_t(st)] = vaWave(oc.wave, st);
    }
    const double d = clampd(c_.drive, 0, 1);
    toneL_.setLp(clampd(c_.driveTone, 300, 20000), sr_);
    toneR_.setLp(clampd(c_.driveTone, 300, 20000), sr_);
    outGain_ = clampd(c_.level, 0, 1.5) * (1 - d * 0.35);
    // HPF (WebAudio highpass, Q 0.6 dB) and the +4 dB low shelf at 120 Hz (WebAudio lowshelf, S = 1).
    {
        auto& h = post_[0];
        const double f = clampd(c_.hpf, 10, 4000);
        h.on = f > 10.5;
        const double w = kTau * f / sr_, cw = std::cos(w), al = std::sin(w) / (2 * qFromDb(0.6)), a0 = 1 + al;
        h.b0 = (1 + cw) / 2 / a0; h.b1 = -(1 + cw) / a0; h.b2 = h.b0; h.a1 = -2 * cw / a0; h.a2 = (1 - al) / a0;
        auto& l = post_[1];
        l.on = c_.lowBoost;
        const double A = std::pow(10.0, 4.0 / 40), w2 = kTau * 120 / sr_, c2 = std::cos(w2), al2 = std::sin(w2) / 2 * std::sqrt(2.0), sa = 2 * std::sqrt(A) * al2;
        const double b0 = (A * ((A + 1) - (A - 1) * c2 + sa)), b1 = 2 * A * ((A - 1) - (A + 1) * c2), b2 = A * ((A + 1) - (A - 1) * c2 - sa);
        const double a0s = (A + 1) + (A - 1) * c2 + sa, a1 = -2 * ((A - 1) + (A + 1) * c2), a2 = (A + 1) + (A - 1) * c2 - sa;
        l.b0 = b0 / a0s; l.b1 = b1 / a0s; l.b2 = b2 / a0s; l.a1 = a1 / a0s; l.a2 = a2 / a0s;
    }
    if (chorus_) {  // the 106's board, at the panel's mode (the tracker's applyChorus)
        fx::BlockValues jv = fx::defaults(fx::Juno);
        const auto& m = c_.junoChorus;
        jv.on = !m.empty();
        jv.set(fx::Juno, "mode", m == "II" ? 1 : m == "I+II" ? 2 : 0);
        jv.set(fx::Juno, "depth", 100); jv.set(fx::Juno, "rate", 100); jv.set(fx::Juno, "mix", 50);
        jv.set(fx::Juno, "width", 100); jv.set(fx::Juno, "tone", 9000); jv.set(fx::Juno, "noise", 12);
        jv.set(fx::Juno, "model", 1);
        chorus_->apply(jv, bpm());
    }
    fx_.set(c_.fx, bpm());
}

void VaEngine::trigger(Voice& v, float velo, bool accent) {
    const double sense = clampd(c_.velSense, 0, 1);
    const double lvl = clampd(((1 - sense) + sense * velo) * (accent ? 1 + (c_.accentAmp > 0 ? c_.accentAmp : 0.35) : 1), 0.03, 1.6);
    v.amp.gate(sr_, lvl, std::max(0.001, c_.aenv.a), std::max(0.005, c_.aenv.d), clampd(c_.aenv.s, 0, 1));
    const double peak = c_.filter.env * (0.65 + 0.35 * velo) + (accent ? c_.accentEnv : 0);
    const double fd = accent && c_.accentDecay > 0 ? std::min(c_.fenv.d, c_.accentDecay) : c_.fenv.d;
    v.fenv.gate(sr_, peak, std::max(0.001, c_.fenv.a) - kDeClick > 0 ? std::max(0.001, c_.fenv.a) - kDeClick : 0.0, std::max(0.005, fd), clampd(c_.fenv.s, 0, 1));
    v.penvAll = c_.penv.all;
    v.penvOsc2 = c_.penv.osc2;
    v.penvK = 1 - std::exp(-3.0 / std::max(1.0, std::max(0.003, c_.penv.d) * sr_));
}

void VaEngine::startNote(int note, float vel) {
    const float velo = float(clampd(vel, 0.02, 1));
    const bool accent = c_.accentOn && velo >= c_.accentAt;
    // LFO DELAY (the Juno's): the first key after silence fades the LFOs in again.
    bool sounding = false;
    for (auto& x : pool_.v) sounding = sounding || x.active();
    if (!sounding)
        for (int i = 0; i < 2; ++i)
            if (c_.lfo[size_t(i)].delay > 0.01) lfoGain_[size_t(i)] = 0;
    bool legato = false;
    Voice* v = pool_.take(mode_, std::max(1, c_.poly), sr_, legato);
    double glide = 0;
    if (c_.mono) {
        if (legato && c_.slide) glide = c_.slideTime > 0 ? c_.slideTime : 0.06;
        else if (c_.glide > 0 && (!c_.glideLegato || legato)) glide = c_.glide;
    } else if (c_.glide > 0 && !c_.glideLegato) glide = c_.glide;
    const bool fresh = !v->active();
    const double target = mtof(note);
    if (fresh) {
        *v = Voice();
        v->age = pool_.clock;
        v->rng = Rng(uint32_t(note * 7919 + pool_.clock));
        v->pitch.jump(glide > 0 && lastFreq_ > 0 ? lastFreq_ : target);
        for (auto& o : v->osc) for (auto& u : o) u.phase = 0;
    }
    v->pitch.set(target, glide / 3.0, sr_);
    if (glide <= 0) v->pitch.jump(target);
    v->note = note;
    v->freq = target;
    v->accent = accent;
    v->dying = false;
    if (!(legato && c_.slide && c_.mono)) trigger(*v, velo, accent);
    else if (v->amp.stage == Env::Release) {  // a slide keeps the envelopes running: only the release is called off
        v->amp.stage = Env::Decay;
        v->fenv.stage = Env::Decay;
    }
    v->held = true;
    lastFreq_ = target;
}

void VaEngine::releaseVoice(Voice& v) {
    v.held = false;
    v.amp.release(sr_, std::max(kDeClick, c_.aenv.r), 4.0);
    v.fenv.release(sr_, std::max(kDeClick, c_.fenv.r), 3.0);
}

void VaEngine::noteOff(int note) {
    for (auto& v : pool_.v)
        if (v.held && v.note == note) releaseVoice(v);
}

void VaEngine::allNotesOff() {
    for (auto& v : pool_.v)
        if (v.held) releaseVoice(v);
}

void VaEngine::panic() {
    for (auto& v : pool_.v) v.kill(sr_);
    fx_.clear();
    if (chorus_) chorus_->reset();
}

void VaEngine::render(float* outL, float* outR, int n) {
    bool any = false;
    for (auto& v : pool_.v) any = any || v.active();
    n = std::min(n, int(busL_.size()));
    std::fill(busL_.begin(), busL_.begin() + n, 0.f);
    std::fill(busR_.begin(), busR_.begin() + n, 0.f);
    const auto& c = c_;
    const auto& F = c.filter;
    const int uni = std::clamp(c.unison, 1, 4);
    const double bendC = bend() * 100;
    constexpr int kCtl = 16;
    for (int base = 0; base < n; base += kCtl) {
        const int len = std::min(kCtl, n - base);
        // global LFOs at control rate
        double lPitch = 0, lOsc2 = 0, lCut = 0, lAmp = 0, lShape = 0;
        for (int i = 0; i < 2; ++i) {
            const auto& l = c.lfo[size_t(i)];
            if (!l.used) continue;
            const double rate = l.sync > 0 ? (bpm() / 60) / std::max(0.0625, l.sync) : clampd(l.rate, 0.01, 40);
            double& ph = lfoPh_[size_t(i)];
            const double prev = ph;
            ph += rate * len / sr_;
            if (ph >= 1) ph -= std::floor(ph);
            double val;
            if (l.wave == "S&H") {
                if (ph < prev) lfoSh_[size_t(i)] = lfoRng_.next();
                val = lfoSh_[size_t(i)];
            } else if (l.wave == "SAW") val = 2 * ph - 1;
            else if (l.wave == "SQR") val = ph < 0.5 ? 1 : -1;
            else if (l.wave == "SINE") val = std::sin(kTau * ph);
            else val = ph < 0.25 ? ph * 4 : ph < 0.75 ? 2 - ph * 4 : ph * 4 - 4;
            double& lg = lfoGain_[size_t(i)];
            const double gk = lg;
            if (lg < 1) lg = l.delay > 0.01 ? std::min(1.0, lg + len / (l.delay * sr_)) : 1;
            lPitch += val * l.pitch * gk;
            lOsc2 += val * l.osc2Pitch * gk;
            lCut += val * l.cutoff * gk;
            lAmp += val * l.amp * gk;
            if (l.shape != 0) {
                const double tri = ph < 0.5 ? 4 * ph - 1 : 3 - 4 * ph;
                lShape += (l.wave == "SQR" ? (ph < 0.5 ? 1 : -1) : l.wave == "SAW" ? 1 - 2 * ph : tri) * l.shape;
            }
        }
        if (!any) continue;
        for (auto& v : pool_.v) {
            if (!v.active()) continue;
            // control-rate voice state
            const double fEnvC = v.fenv.v;
            const double kt = std::pow(2.0, clampd(F.keyTrack, -1, 2) * ((v.note - 60) / 12.0));
            const double fc = clampd(F.cutoff * kt * (v.accent ? 1 + c.accentCut : 1), 20, 20000) * cents(fEnvC + lCut);
            const double reso = F.reso + (v.accent ? c.accentRes : 0);
            const bool lp24 = F.type == "LP24", diode = F.type == "DIODE";
            const int stages = lp24 ? 2 : diode ? 3 : 1;
            const FMode fm = F.type == "HP" ? FMode::HP : F.type == "BP" ? FMode::BP : FMode::LP;
            const double qTop = F.type == "LP12" ? 14 : 24;
            const double qr = 0.5 + std::pow(clampd(reso, 0, 1), 1.6) * qTop;
            for (int s = 0; s < stages; ++s) {
                const bool last = s == stages - 1;
                const double mul = diode ? (s == 0 ? 1.6 : s == 1 ? 1.2 : 1.0) : 1.0;
                const double qdb = last ? qr : (stages > 1 ? 0.54 : 0.707);
                v.f[size_t(s)].set(fc * mul, fm == FMode::BP ? qdb : qFromDb(qdb), sr_);
            }
            const float pan = float(clampd(c.pan, -1, 1));
            const float gl = std::sqrt(0.5f * (1 - pan)) * 1.41421356f, gr = std::sqrt(0.5f * (1 + pan)) * 1.41421356f;
            std::array<int, 2> step{};
            for (int i = 0; i < 2; ++i) {
                const auto& oc = c.osc[size_t(i)];
                const double sh = clampd(oc.shape + (oc.lfoShape ? lShape : 0), 0, 1);
                step[size_t(i)] = int(std::lround(sh * 32));
            }
            const Table* t0 = waveKind_[0] == 0 ? tables_[0][size_t(step[0])].get() : nullptr;
            const Table* t1 = waveKind_[1] == 0 ? tables_[1][size_t(step[1])].get() : nullptr;
            for (int k = 0; k < len; ++k) {
                const double baseF = v.pitch.next();
                const double pe = v.penvAll, pe2 = v.penvOsc2;
                v.penvAll -= v.penvAll * v.penvK;
                v.penvOsc2 -= v.penvOsc2 * v.penvK;
                const double pc = pe + lPitch + bendC;
                auto fOf = [&](const CoreOsc& oc, double extra) { return baseF * std::pow(2.0, ((oc.octave * 12 + oc.semi + oc.fine / 100.0) * 100 + extra) / 1200.0); };
                const double f1 = c.osc[0].used ? fOf(c.osc[0], pc) : baseF * cents(pc);
                const double f2 = c.osc[1].used ? fOf(c.osc[1], pc + pe2 + lOsc2) : 0;
                float o1 = 0, o2 = 0, o1raw = 0;
                bool wrapped = false;
                if (waveKind_[0] == 1) o1 = v.rng.next();
                else if (t0) {
                    for (int u = 0; u < uni; ++u) {
                        const double fu = f1 * (uni > 1 ? cents((u - (uni - 1) / 2.0) * c.unisonDetune) : 1);
                        auto& os = v.osc[0][size_t(u)];
                        const bool w = os.step(fu / sr_);
                        if (u == 0) wrapped = w;
                        o1 += t0->read(os.phase, fu, sr_) * (uni > 1 ? 1.f / std::sqrt(float(uni)) : 1.f);
                    }
                }
                o1raw = o1;
                if (waveKind_[1] == 1) o2 = v.rng.next();
                else if (t1) {
                    const double xm = c.crossMod > 0 ? double(o1raw) * v.freq * clampd(c.crossMod, 0, 1) * 4 : 0;
                    for (int u = 0; u < uni; ++u) {
                        const double fu = (c.sync ? f1 : f2 + xm) * (uni > 1 ? cents((u - (uni - 1) / 2.0) * c.unisonDetune) : 1);
                        auto& os = v.osc[1][size_t(u)];
                        float smp;
                        if (c.sync) {  // the slave restarts with the master at the pitch ratio
                            const double ratio = f1 > 0 ? std::clamp(f2 / f1, 1.0, 8.0) : 1.0;
                            smp = t1->read(frac(v.osc[0][size_t(u)].phase * ratio), fu * ratio, sr_);
                        } else {
                            os.step(fu / sr_);
                            smp = t1->read(os.phase, fu, sr_);
                        }
                        o2 += smp * (uni > 1 ? 1.f / std::sqrt(float(uni)) : 1.f);
                    }
                }
                (void)wrapped;
                const float l1 = float(clampd(c.osc[0].level, 0, 1.5)), l2 = float(clampd(c.osc[1].level, 0, 1.5));
                float mix;
                if (c.ring && t0 && t1) mix = o1 * l1 + o2 * l2 * o1raw;
                else mix = o1 * l1 + o2 * l2;
                if (c.sub > 0) {
                    v.sub.step(f1 / (c.subOct == 2 ? 4 : 2) / sr_);
                    const float sb = c.subWave == "SQR" ? v.sub.pulse(f1 / (c.subOct == 2 ? 4 : 2) / sr_, 0.5) : v.sub.sine();
                    mix += sb * float(clampd(c.sub, 0, 1) * 0.7);
                }
                if (c.noise > 0) mix += v.rng.next() * float(clampd(c.noise, 0, 1) * 0.4);
                float x = mix * 0.5f;
                if (diode) x = std::tanh(x * 1.8f) / std::tanh(1.8f);
                for (int s = 0; s < stages; ++s) x = v.f[size_t(s)].run(x, fm);
                const float a = v.amp.next();
                v.fenv.next();
                x *= a * float(1 + lAmp);
                busL_[size_t(base + k)] += x * gl;
                busR_[size_t(base + k)] += x * gr;
            }
            if (!v.amp.active()) v.dying = false;
        }
    }
    // HPF → low shelf → drive → tone → (JUNO chorus) → FX → level
    for (int k = 0; k < 2; ++k)
        if (post_[size_t(k)].on)
            for (int i = 0; i < n; ++i) { busL_[size_t(i)] = post_[size_t(k)].run(busL_[size_t(i)], 0); busR_[size_t(i)] = post_[size_t(k)].run(busR_[size_t(i)], 1); }
    const double d = clampd(c.drive, 0, 1);
    if (d > 0) {
        const double kd = 1 + d * 18, asym = c.driveAsym * 0.2;
        const double off = std::tanh(asym * kd), norm = std::tanh(kd);
        for (int i = 0; i < n; ++i) {
            busL_[size_t(i)] = toneL_.lp(float((std::tanh((busL_[size_t(i)] + asym) * kd) - off) / norm));
            busR_[size_t(i)] = toneR_.lp(float((std::tanh((busR_[size_t(i)] + asym) * kd) - off) / norm));
        }
    } else if (c.driveTone < 17999)
        for (int i = 0; i < n; ++i) { busL_[size_t(i)] = toneL_.lp(busL_[size_t(i)]); busR_[size_t(i)] = toneR_.lp(busR_[size_t(i)]); }
    if (chorus_) chorus_->process(busL_.data(), busR_.data(), n);
    fx_.process(busL_.data(), busR_.data(), n);
    const float g = float(outGain_);
    for (int i = 0; i < n; ++i) { outL[i] += busL_[size_t(i)] * g; outR[i] += busR_[size_t(i)] * g; }
}

// ---- the three panels --------------------------------------------------------------------------------------------------
namespace {

class Monologue : public VaEngine {
public:
    using VaEngine::VaEngine;
    Core toCore() override {
        Core c;
        const auto& egT = s("egType");
        const double a = egSec(n("egA"), 4), d = egSec(n("egD"), 6), egInt = bip(n("egInt")), lInt = bip(n("lfoInt"));
        const auto& mode = s("lfoMode");
        const double rate = mode == "FAST" ? 0.5 * std::pow(160, unit(n("lfoRate"))) : 0.03 * std::pow(400, unit(n("lfoRate")));
        const double sync = b("lfoSync") ? syncBeats(s("lfoSync")) : 0;
        const auto& tgt = s("lfoTarget");
        const auto& o2 = s("o2Oct");
        const double oct = o2 == "16'" ? -1 : o2 == "4'" ? 1 : o2 == "2'" ? 2 : 0;
        const double pk = bip(n("o2Pitch"));
        const double semi = (pk > 0 ? 1 : pk < 0 ? -1 : 0) * pk * pk * 12;
        if (egT == "GATE") c.aenv = {0.003, 0.1, 1, 0.012};
        else if (egT == "A/D") c.aenv = {a, d, 0, d * 0.4};
        else c.aenv = {a, 0.05, 1, d};
        c.fenv = egT == "A/G/D" ? CoreEnv{a, 0.05, 1, d} : CoreEnv{a, d, 0, d * 0.5};
        c.osc[0] = {s("o1Wave"), unit(n("o1Shape")), unit(n("o1Level")), 0, 0, 0, true, true};
        c.osc[1] = {s("o2Wave"), unit(n("o2Shape")), unit(n("o2Level")), oct, semi, 0, true, true};
        c.sync = s("syncRing") == "SYNC";
        c.ring = s("syncRing") == "RING";
        c.filter.type = "LP12";
        c.filter.cutoff = cutHz(n("cutoff"), 25, 16000);
        c.filter.reso = unit(n("reso"));
        const auto& kt = s("keyTrack");
        c.filter.keyTrack = kt == "0%" ? 0 : kt == "100%" ? 1 : 0.5;
        const auto& et = s("egTarget");
        c.filter.env = et == "CUTOFF" ? egInt * 5400 : 0;
        c.penv = {et == "PITCH" ? egInt * 2400 : 0, et == "PITCH 2" ? egInt * 2400 : 0, std::max(0.01, d)};
        auto& l = c.lfo[0];
        l.used = true;
        l.wave = s("lfoWave");
        l.rate = rate;
        l.sync = sync;
        l.cutoff = tgt == "CUTOFF" ? lInt * 3600 : 0;
        l.pitch = tgt == "PITCH" ? lInt * 1200 : 0;
        l.shape = tgt == "SHAPE" ? std::fabs(lInt) : 0;
        c.mono = true;
        c.poly = 1;
        c.glide = unit(n("glide")) > 0.01 ? 0.005 + std::pow(unit(n("glide")), 2) * 1.2 : 0;
        c.slide = s("slide") == "ON";
        c.slideTime = 0.07;
        c.velSense = unit(n("velSense"));
        c.drive = unit(n("drive")) * 0.9;
        c.driveTone = 9000 - unit(n("drive")) * 3000;
        c.level = unit(n("level")) * 0.9;
        c.fx.chorusDepth = n("chorus");
        c.fx.chorusRate = 0.6;
        c.fx.delayDiv = s("delayDiv");
        c.fx.delayFb = n("delayFb");
        c.fx.delayMix = n("delayMix");
        c.fx.revMix = n("revMix");
        return c;
    }
};

class Td3 : public VaEngine {
public:
    using VaEngine::VaEngine;
    Core toCore() override {
        Core c;
        const double acc = unit(n("accent"));
        const bool dist = s("distOn") == "ON";
        const bool sq = s("wave") == "SQUARE";
        c.osc[0] = {sq ? "SQR" : "SAW", sq ? 0.08 : 0.0, 1, 0, n("tune"), n("fine"), true, true};
        c.filter.type = "DIODE";
        c.filter.cutoff = cutHz(n("cutoff"), 90, 7000);
        c.filter.reso = unit(n("reso")) * 0.97;
        c.filter.keyTrack = 0.15;
        c.filter.env = unit(n("envMod")) * 5200;
        c.fenv = {0.002, egSec(n("decay"), 2.2) + 0.05, 0, 0.03};
        c.aenv = {0.002, 4, 0.85, 0.012};
        c.mono = true;
        c.poly = 1;
        c.slide = true;
        c.slideTime = 0.02 + unit(n("slide")) * 0.22;
        c.accentOn = true;
        c.accentAt = (n("accentAt") > 0 ? n("accentAt") : 100) / 127;
        c.accentAmp = acc * 0.6;
        c.accentEnv = acc * 2600;
        c.accentRes = acc * 0.05;
        c.accentCut = acc * 0.25;
        c.accentDecay = 0.2;
        c.velSense = 0.15;
        c.drive = dist ? 0.35 + unit(n("drive")) * 0.6 : 0;
        c.driveAsym = dist ? 0.3 : 0;
        c.driveTone = dist ? 1200 * std::pow(12, unit(n("tone"))) : 18000;
        c.level = unit(n("level")) * (dist ? 0.75 : 0.95);
        c.fx.chorusDepth = n("chorus");
        c.fx.chorusRate = 0.5;
        c.fx.delayDiv = s("delayDiv");
        c.fx.delayFb = n("delayFb");
        c.fx.delayMix = n("delayMix");
        c.fx.revMix = n("revMix");
        return c;
    }
};

class Microkorg : public VaEngine {
public:
    Microkorg(const EngineSpec& s) : VaEngine(s, 4) {}
    static std::string lfoWave(const std::string& w) {
        if (w == "SQU") return "SQR";
        if (w == "S/H") return "S&H";
        if (w == "SIN") return "SINE";
        if (w == "SAW") return "SAW";
        return "TRI";
    }
    Core toCore() override {
        Core c;
        const std::string w = s("o1Wave").empty() ? "SAW" : s("o1Wave");
        const double c1 = unit(n("o1Ctl1"));
        const double fA = egSec(n("fA"), 6), fD = egSec(n("fD"), 8), fR = egSec(n("fR"), 8);
        auto lfoHz = [](double v) { return 0.05 * std::pow(600, unit(v)); };
        for (int i = 0; i < 2; ++i) {
            auto& l = c.lfo[size_t(i)];
            const std::string k = i == 0 ? "l1" : "l2";
            l.used = true;
            l.wave = lfoWave(s((k + "Wave").c_str()));
            l.rate = lfoHz(n((k + "Rate").c_str()));
            l.sync = b((k + "Sync").c_str()) ? syncBeats(s((k + "Sync").c_str())) : 0;
        }
        if (w == "SAW" || w == "PULSE" || w == "TRI") c.lfo[0].shape = unit(n("o1Ctl2"));
        c.penv = {0, 0, fD};
        double fEnvExtra = 0;
        for (int k = 1; k <= 4; ++k) {
            const std::string pre = "p" + std::to_string(k);
            const double amt = bip(n((pre + "Int").c_str()));
            if (amt == 0) continue;
            const auto& src = s((pre + "Src").c_str());
            const auto& dst = s((pre + "Dst").c_str());
            const int li = src == "LFO 1" ? 0 : src == "LFO 2" ? 1 : -1;
            if (li >= 0) {
                auto& l = c.lfo[size_t(li)];
                if (dst == "PITCH") l.pitch += amt * 1200;
                else if (dst == "OSC 2 PITCH") l.osc2Pitch += amt * 1200;
                else if (dst == "CUTOFF") l.cutoff += amt * 4800;
                else if (dst == "AMP") l.amp += std::fabs(amt) * 0.9;
                else if (dst == "OSC 1 CTRL 1") l.shape += std::fabs(amt);
            } else if (dst == "PITCH") c.penv.all += amt * 2400;
            else if (dst == "OSC 2 PITCH") c.penv.osc2 += amt * 2400;
            else if (dst == "CUTOFF") fEnvExtra += amt * 4800;
        }
        const std::string voice = s("voice").empty() ? "POLY" : s("voice");
        const auto& ftn = s("fType");
        const std::string ft = ftn == "-12 LPF" ? "LP12" : ftn == "-12 BPF" ? "BP" : ftn == "-12 HPF" ? "HP" : "LP24";
        if (w == "NOISE") c.osc[0] = {"NOISE", 0, unit(n("lvl1")), 0, 0, 0, true, true};
        else c.osc[0] = {w == "SIN" ? "SINE" : w, w == "SIN" ? 0 : c1, unit(n("lvl1")), 0, n("transpose"), 0, true, true};
        const auto& o2w = s("o2Wave");
        c.osc[1] = {o2w == "SQU" ? "SQR" : o2w == "TRI" ? "TRI" : "SAW", 0, unit(n("lvl2")), 0, n("o2Semi") + n("transpose"), n("o2Tune"), false, true};
        const auto& m = s("o2Mod");
        c.sync = m == "SYNC" || m == "RING SYNC";
        c.ring = m == "RING" || m == "RING SYNC";
        c.crossMod = w == "SIN" ? c1 : 0;
        c.noise = unit(n("lvlN"));
        c.filter.type = ft;
        c.filter.cutoff = cutHz(n("cutoff"), 30, 18000);
        c.filter.reso = unit(n("reso"));
        c.filter.keyTrack = n("keyTrack") / 63;
        c.filter.env = bip(n("egInt")) * 5400 + fEnvExtra;
        c.fenv = {fA, fD, unit(n("fS")), fR};
        c.aenv = {egSec(n("aA"), 6), egSec(n("aD"), 8), unit(n("aS")), egSec(n("aR"), 8)};
        c.mono = voice != "POLY";
        c.poly = voice == "POLY" ? 4 : 1;
        c.unison = voice == "UNISON" ? 4 : 1;
        c.unisonDetune = n("uniDetune") > 0 ? n("uniDetune") : 20;
        c.glide = unit(n("glide")) > 0.01 ? 0.005 + std::pow(unit(n("glide")), 2) * 1.5 : 0;
        c.slide = voice != "POLY";
        c.slideTime = 0.06;
        c.velSense = unit(n("velSense"));
        c.pan = bip(n("pan"));
        const bool dist = s("dist") == "ON";
        c.drive = dist ? 0.7 : 0;
        c.driveTone = dist ? 7000 : 18000;
        c.level = unit(n("level")) * (dist ? 0.7 : 0.9) * (voice == "POLY" ? 0.8 : 1);
        const auto& mt = s("modType");
        c.fx.chorusDepth = unit(n("modDepth")) * (mt == "ENSEMBLE" ? 100 : 80);
        c.fx.chorusRate = mt == "PHASER" ? 0.1 + unit(n("modSpeed")) * 2 : 0.1 + unit(n("modSpeed")) * 4;
        c.fx.delayDiv = s("dlyTime");
        c.fx.delayFb = n("dlyFb");
        c.fx.delayMix = unit(n("dlyDepth")) * 80;
        c.fx.revMix = n("revMix");
        return c;
    }
};


// ROLAND JUNO-106: the core with six voices, its HPF, and the 106's chorus after the voices (juno106Params.js).
class Juno106 : public VaEngine {
public:
    explicit Juno106(const EngineSpec& s) : VaEngine(s, 6) { chorus_ = std::make_unique<fx::InsertFx>(fx::Juno); }
    Core toCore() override {
        Core c;
        const auto& rg = s("range");
        const double oct = rg == "16'" ? -1 : rg == "4'" ? 1 : 0;
        const bool pulseOn = s("pulse") == "ON", sawOn = s("saw") == "ON", manPw = s("pwmMode") == "MAN";
        const CoreEnv env{egSec(n("a"), 3), egSec(n("d"), 12), unit(n("s")), egSec(n("r"), 12)};
        const double lfoAmt = unit(n("dcoLfo"));
        const auto& hs = s("hpf");
        const int hpf = hs.empty() ? 0 : std::clamp(hs[0] - '0', 0, 3);
        // PULSE: 50% at PWM 0, narrowing towards the top; the LFO sweeps it in LFO mode.
        c.osc[0] = {"PULSE", manPw ? unit(n("pw")) * 0.9 : unit(n("pw")) * 0.45, pulseOn ? 0.75 : 0, oct, 0, 0, !manPw, true};
        c.osc[1] = {"SAW", 0, sawOn ? 0.75 : 0, oct, 0, 0, false, true};
        c.sub = unit(n("sub")) * 0.9;
        c.subWave = "SQR";
        c.subOct = 1;
        c.noise = unit(n("noise")) * 0.8;
        static const double hpfHz[4] = {10, 10, 230, 620};
        c.hpf = hpfHz[hpf];
        c.lowBoost = hpf == 0;
        c.filter.type = "LP24";
        c.filter.cutoff = cutHz(n("cutoff"), 40, 16000);
        c.filter.reso = unit(n("reso")) * 0.96;
        c.filter.keyTrack = unit(n("kybd"));
        c.filter.env = (s("envPol") == "-" ? -1 : 1) * unit(n("vcfEnv")) * 6200;
        c.fenv = env;
        c.aenv = s("vcaMode") == "GATE" ? CoreEnv{0.002, 0.01, 1, 0.012} : env;
        auto& l = c.lfo[0];
        l.used = true;
        l.wave = "TRI";
        l.rate = 0.1 * std::pow(200, unit(n("lfoRate")));
        l.pitch = std::pow(lfoAmt, 1.6) * 300;
        l.cutoff = unit(n("vcfLfo")) * 3600;
        l.shape = manPw ? 0 : unit(n("pw")) * 0.45;
        l.delay = egSec(n("lfoDelay"), 4);
        c.mono = false;
        c.poly = 6;
        c.glide = unit(n("porta")) > 0.01 ? 0.005 + std::pow(unit(n("porta")), 2) * 1.2 : 0;
        c.velSense = 0;
        c.drive = 0;
        c.driveTone = 18000;
        c.level = unit(n("level")) * 0.8;
        const auto& ch = s("chorus");
        c.junoChorus = ch == "OFF" ? "" : ch.empty() ? "I" : ch;
        c.fx.drive = 0; c.fx.chorusDepth = 0; c.fx.chorusRate = 0.5; c.fx.delayDiv = "1/8D"; c.fx.delayFb = 40;
        c.fx.delayMix = n("delayMix");
        c.fx.revMix = n("revMix");
        return c;
    }
};
}  // namespace

std::unique_ptr<Engine> makeVa(const std::string& kind, const EngineSpec& s) {
    if (kind == "td3") return std::make_unique<Td3>(s, 1);
    if (kind == "microkorg") return std::make_unique<Microkorg>(s);
    if (kind == "juno106") return std::make_unique<Juno106>(s);
    return std::make_unique<Monologue>(s, 1);
}

}  // namespace maxdesk::synth
