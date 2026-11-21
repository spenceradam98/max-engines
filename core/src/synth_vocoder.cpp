// VOCODER: a channel vocoder. The input (setInput: the speech synth, a mic, a track) or the internal saw + noise exciter
// is split into 8–24 log-spaced bands; each band's follower drives the matching band of every carrier voice.
#include "synth_engines.hpp"

namespace maxdesk::synth {

using namespace dsp;

namespace {

struct Ramp {
    double v = 0, inc = 0, target = 0;
    void to(double t, double sec, double sr) { target = t; inc = (t - v) / std::max(1.0, sec * sr); if (inc == 0) v = t; }
    void set(double t) { v = target = t; inc = 0; }
    double next() {
        if (inc != 0) { v += inc; if ((inc > 0 && v >= target) || (inc < 0 && v <= target)) { v = target; inc = 0; } }
        return v;
    }
};

constexpr int kMaxBands = 24, kMaxVoices = 8;

struct CVoice {
    std::array<Osc, 3> osc;
    std::array<Svf, kMaxBands> car;
    Ramp gate, direct;
    double ratio = 1, ratioTarget = 1, ratioK = 1;
    int note = 60;
    uint64_t age = 0;
    bool held = false, used = false;
    Rng rng{7};
};

class Vocoder : public Engine {
public:
    explicit Vocoder(const EngineSpec& s) : Engine(s) {}
    void prepare(double sr) override {
        sr_ = sr;
        bus_.assign(8192, 0.f);
        for (auto& v : v_) v = CVoice();
        gate_.set(0);
        refresh(true);
    }
    void setInput(const float* in, int n) override { in_ = in; inN_ = n; }
    void startNote(int note, float vel) override {
        const double velo = clampd(vel, 0.05, 1), level = 0.72 + velo * 0.28;
        const double ratio = mtof(note) / mtof(60);
        const double a = std::max(kDeClick, clampd(n("attack"), 0, 127) / 127 * 0.08);
        CVoice* v = nullptr;
        if (cap_ <= 1) v = &v_[0];
        else {
            for (int i = 0; i < cap_; ++i)
                if (v_[size_t(i)].held && v_[size_t(i)].note == note) v = &v_[size_t(i)];
            if (!v)
                for (int i = 0; i < cap_; ++i)
                    if (!v_[size_t(i)].held && v_[size_t(i)].gate.v < 1e-3) { v = &v_[size_t(i)]; break; }
            if (!v)
                for (int i = 0; i < cap_; ++i)
                    if (!v || v_[size_t(i)].age < v->age) v = &v_[size_t(i)];
        }
        const bool legato = mode_ == VoiceMode::Glide && v->held;
        const bool glide = legato || ((glideMode_ == 1 || glideMode_ == 2) && v->used && v->ratio != ratio);
        v->ratioTarget = ratio;
        if (glide && glideSec_ > 0) v->ratioK = 1 - std::exp(-1 / (std::max(0.004, glideSec_ / 3) * sr_));
        else { v->ratio = ratio; v->ratioK = 1; }
        v->note = note;
        v->age = ++clock_;
        v->held = true;
        v->used = true;
        if (cap_ <= 1) {
            v->gate.set(1);
            gate_.to(level, legato ? 0.01 : a, sr_);
        } else {
            v->gate.to(level, a, sr_);
            v->direct.to(direct_ * std::min(1.0, level), a, sr_);
            gate_.to(1, a, sr_);
        }
    }
    void noteOff(int note) override {
        const double rel = std::max(kDeClick, msEnvTime(n("aEnv"), 3));
        bool any = false;
        for (int i = 0; i < kMaxVoices; ++i) {
            auto& v = v_[size_t(i)];
            if (v.held && (note < 0 || v.note == note)) {
                v.held = false;
                if (cap_ > 1) { v.gate.to(0, rel, sr_); v.direct.to(0, kDeClick, sr_); }
            }
            any |= v.held;
        }
        if (!any && !freeRun_) gate_.to(0, rel, sr_);
    }
    void allNotesOff() override { noteOff(-1); }
    void panic() override {
        for (auto& v : v_) { v.held = false; v.gate.set(0); v.direct.set(0); }
        gate_.set(0);
    }

protected:
    void update() override {
        nb_ = std::clamp(int(n("bands")), 8, 24);
        const double q = clampd(n("bandQ"), 0.5, 10);
        const double formant = std::pow(2.0, clampd(n("formant"), -24, 24) / 12 + n("carrierOct"));
        for (int i = 0; i < nb_; ++i) {
            hz_[size_t(i)] = 120 * std::pow(2.0, double(i) / (nb_ - 1) * 5.9);
            an_[size_t(i)].set(hz_[size_t(i)], q, sr_);
        }
        q_ = q;
        formant_ = formant;
        const double aHz = std::max(2.0, std::pow(clampd(n("attack"), 0, 127) / 127, 2) * 60 + 3);
        const double rHz = std::max(2.0, std::pow(clampd(n("release"), 0, 127) / 127, 2) * 8 + 3);
        for (int i = 0; i < nb_; ++i) { f1_[size_t(i)].set(aHz, qFromDb(0.8), sr_); f2_[size_t(i)].set(rHz, qFromDb(0.7), sr_); }
        driveK_ = std::max(0.0001, (0.05 + clampd(n("bandDrive"), 0, 100) / 100 * 0.6) * 8);
        driveN_ = std::tanh(driveK_);
        direct_ = clampd(n("direct"), 0, 100) / 100 * 0.45;
        sib_ = clampd(n("sib"), 0, 100) / 100 * 0.9;
        inGain_ = clampd(n("inGain") / 100, 0, 2);
        exciter_ = b("exciter");
        out_ = clampd(n("level") / 100, 0, 1) * 0.85;
        const auto& w = s("carrierWave");
        wave_ = w == "pulse" || w == "square" ? 1 : w == "triangle" ? 2 : 0;
        spread_ = 5 + clampd(n("carrierDetune"), 0, 100) / 100 * 38;
        sibHp_.set(4500, qFromDb(1), sr_);
        exBp_.set(760, 1.3, sr_);
        const auto& vm = s("voiceMode");
        mode_ = vm.empty() ? VoiceMode::Mono : voiceModeFrom(vm);
        cap_ = mode_ == VoiceMode::Poly ? std::clamp(int(n("poly") > 0 ? n("poly") : 4), 1, kMaxVoices) : 1;
        const auto& gm = s("glideMode");
        glideMode_ = gm == "on" ? 1 : gm == "auto" ? 2 : 0;
        glideSec_ = std::max(0.004, clampd(n("glide"), 0, 100) / 100 * 0.4);
        const bool fr = b("freeRun");
        if (fr && !freeRun_) { gate_.to(1, kDeClick, sr_); v_[0].held = true; v_[0].used = true; v_[0].gate.set(1); }
        freeRun_ = fr;
    }
    void render(float* L, float* R, int nf) override {
        nf = std::min(nf, 8192);
        const float* in = in_ && inN_ >= nf ? in_ : nullptr;
        in_ = nullptr;
        bool live = gate_.v > 1e-5 || gate_.inc != 0;
        for (auto& v : v_) live |= v.held || v.gate.v > 1e-5;
        if (!live && !in) return;
        const double c4 = mtof(60);
        const double dets[3] = {cents(-spread_), 1, cents(spread_)};
        const float og[3] = {0.33f, 0.6f, 0.33f};
        for (int i = 0; i < nf; ++i) {
            float x;
            if (in) x = in[i];
            else if (exciter_) {
                exPh_ = frac(exPh_ + 128 / sr_);
                lfoPh_ = frac(lfoPh_ + 0.85 / sr_);
                if ((i & 15) == 0) {
                    const double tri = lfoPh_ < 0.25 ? lfoPh_ * 4 : lfoPh_ < 0.75 ? 2 - lfoPh_ * 4 : lfoPh_ * 4 - 4;
                    exBp_.set(760 + tri * 420, 1.3, sr_);
                }
                x = exBp_.run(float((2 * exPh_ - 1) + rng_.next()) * 0.55f, FMode::BP);
            } else x = 0;
            x *= float(inGain_);
            float env[kMaxBands];
            for (int b2 = 0; b2 < nb_; ++b2) {
                const float y = std::fabs(an_[size_t(b2)].run(x, FMode::BP));
                env[b2] = f2_[size_t(b2)].run(f1_[size_t(b2)].run(y, FMode::LP), FMode::LP);
            }
            float voc = 0, dir = 0;
            for (int vi = 0; vi < cap_; ++vi) {
                auto& v = v_[size_t(vi)];
                const double g = v.gate.next(), d = cap_ > 1 ? v.direct.next() : direct_;
                if (g < 1e-6 && d < 1e-6 && !v.held) continue;
                if (v.ratio != v.ratioTarget) {
                    v.ratio += (v.ratioTarget - v.ratio) * v.ratioK;
                    if (std::fabs(v.ratio - v.ratioTarget) < 1e-6) v.ratio = v.ratioTarget;
                }
                if ((i & 15) == 0)
                    for (int b2 = 0; b2 < nb_; ++b2) v.car[size_t(b2)].set(clampd(hz_[size_t(b2)] * formant_ * v.ratio, 40, 16000), q_, sr_);
                float carrier = 0;
                for (int k = 0; k < 3; ++k) {
                    const double dt = c4 * dets[k] / sr_;
                    float o;
                    if (wave_ == 1) o = v.osc[size_t(k)].pulse(dt, 0.5);
                    else if (wave_ == 2) o = v.osc[size_t(k)].triangle(dt);
                    else o = v.osc[size_t(k)].saw(dt);
                    v.osc[size_t(k)].step(dt);
                    carrier += o * og[k];
                }
                float sum = 0;
                for (int b2 = 0; b2 < nb_; ++b2) sum += v.car[size_t(b2)].run(carrier, FMode::BP) * env[b2];
                voc += sum * float(g);
                dir += carrier * float(d);
            }
            const float shaped = float(std::tanh(voc * driveK_) / driveN_);
            const float sib = sibHp_.run(x, FMode::HP) * float(sib_);
            const float y = (shaped + sib + dir) * float(gate_.next() * out_);
            bus_[size_t(i)] = y;
        }
        for (int i = 0; i < nf; ++i) { L[i] += bus_[size_t(i)]; R[i] += bus_[size_t(i)]; }
    }

private:
    std::array<CVoice, kMaxVoices> v_;
    std::array<Svf, kMaxBands> an_, f1_, f2_;
    std::array<double, kMaxBands> hz_{};
    Svf sibHp_, exBp_;
    Ramp gate_;
    const float* in_ = nullptr;
    int inN_ = 0, nb_ = 16, wave_ = 0, cap_ = 1, glideMode_ = 0;
    double q_ = 4, formant_ = 1, driveK_ = 1, driveN_ = 1, direct_ = 0, sib_ = 0, inGain_ = 1, out_ = 0.66, spread_ = 16, glideSec_ = 0.05;
    double exPh_ = 0, lfoPh_ = 0;
    bool exciter_ = true, freeRun_ = false;
    VoiceMode mode_ = VoiceMode::Mono;
    uint64_t clock_ = 0;
    Rng rng_{31};
    std::vector<float> bus_;
};

}  // namespace

std::unique_ptr<Engine> makeVocoder(const EngineSpec& s) { return std::make_unique<Vocoder>(s); }

}  // namespace maxdesk::synth
