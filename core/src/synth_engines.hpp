// MaxDesk core — synth engine classes (internal header).
#pragma once
#include "maxdesk/synth.hpp"
#include "synth_dsp.hpp"
#include "maxdesk/fx.hpp"

namespace maxdesk::synth {

/// Shared voice bookkeeping: POLY (steal the oldest beyond the cap, with a de-click fade), MONO RETRIG and MONO GLIDE.
template <class V>
struct VoicePool {
    std::vector<V> v;
    uint64_t clock = 0;
    void init(int n) { v.assign(size_t(n), V()); }
    /// Picks the voice for a new note. `legato` is set when a mono patch's sounding voice takes the note while held.
    V* take(dsp::VoiceMode mode, int cap, double sr, bool& legato) {
        legato = false;
        if (mode != dsp::VoiceMode::Poly) {
            V* best = nullptr;
            for (auto& x : v)
                if (x.active() && !x.dying && (!best || x.age > best->age)) best = &x;
            for (auto& x : v)
                if (&x != best && x.active()) x.kill(sr);
            if (best) { legato = best->held; best->age = ++clock; return best; }
        } else {
            int sounding = 0;
            for (auto& x : v) sounding += x.active() && !x.dying ? 1 : 0;
            while (sounding >= cap) {
                V* old = nullptr;
                for (auto& x : v)
                    if (x.active() && !x.dying && (!old || x.age < old->age)) old = &x;
                if (!old) break;
                old->kill(sr);
                --sounding;
            }
        }
        V* f = nullptr;
        for (auto& x : v)
            if (!x.active()) { f = &x; break; }
        if (!f) {  // everything is fading: reuse the oldest
            for (auto& x : v)
                if (!f || x.age < f->age) f = &x;
        }
        f->age = ++clock;
        return f;
    }
};

/// Base for the engines with their own voice: voice mode / capacity / glide from the patch, the voice pool, a stereo bus,
/// the FX rack and the output level. A voice type V has held, dying, note, age, active() and kill(sr).
template <class V>
class PolyEngine : public Engine {
public:
    PolyEngine(const EngineSpec& s, int maxPoly) : Engine(s), maxPoly_(maxPoly) {}
    void prepare(double sr) override {
        sr_ = sr;
        pool_.init(maxPoly_ + 3);
        busL_.assign(8192, 0.f);
        busR_.assign(8192, 0.f);
        fx_.prepare(sr, 8192);
        prepared();
        refresh(true);
    }
    void startNote(int note, float vel) override {
        bool legato = false;
        V* v = pool_.take(mode_, cap_, sr_, legato);
        const bool slide = legato && mode_ == dsp::VoiceMode::Glide;
        double glide = 0;
        if (slide) glide = std::max(0.01, glideSec_);
        else if (glideSec_ > 0 && lastFreq_ > 0 && (glideMode_ == 1 || (glideMode_ == 2 && held_ > 0))) glide = glideSec_;
        const bool fresh = !v->active();
        if (fresh) { const auto age = v->age; *v = V(); v->age = age; }
        start(*v, note, float(dsp::clampd(vel, 0.01, 1)), fresh, slide, glide);
        v->held = true;
        v->dying = false;
        v->note = note;
        lastFreq_ = dsp::mtof(note);
        ++held_;
    }
    void noteOff(int note) override {
        for (auto& v : pool_.v)
            if (v.held && v.note == note) { v.held = false; release(v); held_ = std::max(0, held_ - 1); }
    }
    void allNotesOff() override {
        for (auto& v : pool_.v)
            if (v.held) { v.held = false; release(v); }
        held_ = 0;
    }
    void panic() override {
        for (auto& v : pool_.v) v.kill(sr_);
        held_ = 0;
        fx_.clear();
    }

protected:
    virtual void prepared() {}
    virtual void start(V& v, int note, float vel, bool fresh, bool slide, double glideSec) = 0;
    virtual void release(V& v) = 0;
    virtual void renderVoice(V& v, float* L, float* R, int n) = 0;
    /// After the voices, before the level (the engine's own FX); default: the FX rack.
    virtual void post(float* L, float* R, int n) { fx_.process(L, R, n); }
    /// Reads voiceMode / poly; glideMode: 0 off, 1 on, 2 auto (overlapping notes).
    void voiceSetup(double glideSec, int glideMode = 1) {
        const auto& vm = s("voiceMode");
        mode_ = vm.empty() ? dsp::VoiceMode::Poly : dsp::voiceModeFrom(vm);
        cap_ = mode_ == dsp::VoiceMode::Poly ? std::clamp(int(n("poly") > 0 ? n("poly") : maxPoly_), 1, maxPoly_) : 1;
        glideSec_ = glideSec;
        glideMode_ = glideMode;
    }
    void render(float* outL, float* outR, int n) override {
        n = std::min(n, int(busL_.size()));
        std::fill(busL_.begin(), busL_.begin() + n, 0.f);
        std::fill(busR_.begin(), busR_.begin() + n, 0.f);
        bool any = false;
        for (auto& v : pool_.v)
            if (v.active()) { renderVoice(v, busL_.data(), busR_.data(), n); any = true; }
        if (!any && quiet_ > sr_ * 4) return;  // FX tails rung out
        quiet_ = any ? 0 : quiet_ + n;
        post(busL_.data(), busR_.data(), n);
        const float g = float(outGain_);
        for (int i = 0; i < n; ++i) { outL[i] += busL_[size_t(i)] * g; outR[i] += busR_[size_t(i)] * g; }
    }

    int maxPoly_, cap_ = 1, glideMode_ = 1, held_ = 0;
    dsp::VoiceMode mode_ = dsp::VoiceMode::Poly;
    double glideSec_ = 0, lastFreq_ = 0, outGain_ = 0.8, quiet_ = 0;
    VoicePool<V> pool_;
    std::vector<float> busL_, busR_;
    dsp::FxRack fx_;
};

/// The common per-voice fields of PolyEngine voices.
struct VoiceBase {
    bool held = false, dying = false;
    int note = 60;
    uint64_t age = 0;
    dsp::Env amp;
    bool active() const { return amp.active(); }
    void kill(double sr) { amp.kill(sr); dying = true; held = false; }
};

// ---- the analogue voice core (MONOLOGUE, TD-3, MICROKORG) -----------------------------------------------------------
struct CoreOsc { std::string wave = "SAW"; double shape = 0, level = 0, octave = 0, semi = 0, fine = 0; bool lfoShape = true; bool used = false; };
struct CoreLfo { std::string wave = "TRI"; double rate = 1, sync = 0, pitch = 0, osc2Pitch = 0, cutoff = 0, amp = 0, shape = 0, delay = 0; bool used = false; };
struct CoreEnv { double a = 0.001, d = 0.1, s = 1, r = 0.05; };
struct Core {
    std::array<CoreOsc, 2> osc;
    bool sync = false, ring = false;
    double crossMod = 0, sub = 0, noise = 0;
    std::string subWave = "SQR";
    int subOct = 1;
    struct { std::string type = "LP24"; double cutoff = 8000, reso = 0, keyTrack = 0, env = 0; } filter;
    CoreEnv fenv, aenv;
    struct { double all = 0, osc2 = 0, d = 0.1; } penv;
    std::array<CoreLfo, 2> lfo;
    bool mono = false;
    int poly = 4;
    double glide = 0;
    bool glideLegato = false, slide = false;
    double slideTime = 0;
    bool accentOn = false;
    double accentAt = 0.8, accentAmp = 0.35, accentEnv = 1800, accentRes = 0, accentCut = 0, accentDecay = 0;
    double velSense = 0.5;
    int unison = 1;
    double unisonDetune = 12, pan = 0, drive = 0, driveAsym = 0, driveTone = 18000, level = 0.8;
    // The non-resonant high-pass and +4 dB low shelf after the voices (the JUNO-106's HPF switch).
    double hpf = 10;
    bool lowBoost = false;
    std::string junoChorus;      // "" off, or "I" / "II" / "I+II" (the JUNO-106's chorus after the voices)
    dsp::FxSettings fx;
};

class VaEngine : public Engine {
public:
    explicit VaEngine(const EngineSpec& s, int maxPoly = 6) : Engine(s), maxPoly_(maxPoly) {}
    void prepare(double sr) override;
    void startNote(int note, float vel) override;
    void noteOff(int note) override;
    void allNotesOff() override;
    void panic() override;

protected:
    virtual Core toCore() = 0;
    void update() override;
    void render(float* L, float* R, int n) override;

    struct Voice {
        bool held = false, dying = false, accent = false;
        int note = 60;
        uint64_t age = 0;
        double freq = 0;
        dsp::Glide pitch;            // Hz of the base note
        std::array<std::array<dsp::Osc, 4>, 2> osc;
        dsp::Osc sub;
        dsp::Rng rng{12345};
        dsp::Env amp, fenv;
        double penvAll = 0, penvOsc2 = 0, penvK = 0;
        std::array<dsp::Svf, 3> f;
        double fOff = 0;             // filter EG offset (cents) baseline for legato
        bool active() const { return amp.active(); }
        void kill(double sr) { amp.kill(sr); dying = true; held = false; }
    };
    void trigger(Voice& v, float velo, bool accent);
    void releaseVoice(Voice& v);

    Core c_;
    int maxPoly_;
    dsp::VoiceMode mode_ = dsp::VoiceMode::Poly;
    VoicePool<Voice> pool_;
    double lastFreq_ = 0;
    std::array<double, 2> lfoPh_{};
    std::array<float, 2> lfoSh_{};
    dsp::Rng lfoRng_{777};
    std::array<std::array<dsp::TablePtr, 33>, 2> tables_;
    std::array<int, 2> waveKind_{};
    std::vector<float> busL_, busR_;
    dsp::OnePole toneL_, toneR_;
    dsp::FxRack fx_;
    double outGain_ = 0.8;
    // HPF / low shelf (RBJ, double state): [0] = HP, [1] = shelf, per channel.
    struct Bq { double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0; double z1[2]{}, z2[2]{}; bool on = false; float run(float x, int ch); };
    std::array<Bq, 2> post_;
    std::array<double, 2> lfoGain_{1, 1};   // LFO DELAY: the fade-in after the first key from silence
    std::unique_ptr<fx::InsertFx> chorus_;
};

std::unique_ptr<Engine> makeVa(const std::string& kind, const EngineSpec& s);
std::unique_ptr<Engine> makeMaxSynth(const EngineSpec& s);
std::unique_ptr<Engine> makeJp8000(const EngineSpec& s);
std::unique_ptr<Engine> makeSubBass(const EngineSpec& s);
std::unique_ptr<Engine> makeRetro(const EngineSpec& s);
std::unique_ptr<Engine> makeProphecy(const EngineSpec& s);
std::unique_ptr<Engine> makeProteus(const EngineSpec& s);
std::unique_ptr<Engine> makeDx7(const EngineSpec& s);
std::unique_ptr<Engine> makeXSynth(const std::string& kind, const EngineSpec& s);
std::unique_ptr<Engine> makeNova(const EngineSpec& s);
std::unique_ptr<Engine> makeXcore(const EngineSpec& s);  // RESON-X, SPEC-DRIVE, FIZMO-90 (synth_xcore.cpp)
bool isNovaKind(const std::string& kind);
/// A NOVA patch value as the core takes it (selector = option index, switch 0 / 1, voiceMode 0 / 1 / 2, poly = voices).
double novaPatchValue(const EngineSpec& e, const Patch& p, const std::string& id);
std::unique_ptr<Engine> makeVocoder(const EngineSpec& s);
std::unique_ptr<Engine> makePs2(const EngineSpec& s);
std::unique_ptr<Engine> makeRd9(const EngineSpec& s);
std::unique_ptr<Engine> makeTr8(const EngineSpec& s);
std::unique_ptr<Engine> makeMc303(const EngineSpec& s);
/// The MC-303 drum engine's spec, built in code.
nlohmann::ordered_json mc303Spec();
std::unique_ptr<Engine> makeTr808(const EngineSpec& s);
nlohmann::ordered_json tr808Spec();
/// VA oscillator tables (SAW / SQR / PULSE / TRI / SINE with SHAPE, VOX, DWGS), 33 shape steps.
dsp::TablePtr vaWave(const std::string& kind, int shapeStep);

}  // namespace maxdesk::synth
