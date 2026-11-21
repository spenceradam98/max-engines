// RD-9: eleven analogue-modelled 909 voices. Every hit is a one-shot; Wave Designer and filter sends per voice, the
// closed hat chokes the open hat.
#include "synth_engines.hpp"

namespace maxdesk::synth {

using namespace dsp;

namespace {

constexpr double kMetal[6] = {205.3, 304.4, 369.6, 522.7, 540.0, 800.0};
enum V { BD, SD, LT, MT, HT, RS, CP, CH, OH, CR, RD, kVoices };
const char* const kIds[kVoices] = {"bd", "sd", "lt", "mt", "ht", "rs", "cp", "ch", "oh", "cr", "rd"};
constexpr int kNotes[kVoices] = {36, 38, 43, 47, 50, 37, 39, 42, 46, 49, 51};

int voiceFor(int n) {
    for (int i = 0; i < kVoices; ++i)
        if (kNotes[i] == n) return i;
    switch (n) {
        case 35: return BD; case 40: return SD; case 41: return LT; case 45: return MT; case 48: return HT; case 44: return CH;
        case 57: case 52: case 55: return CR;
        case 59: case 53: return RD;
        default: return (((n - 36) % kVoices) + kVoices) % kVoices;
    }
}

/// The Wave Designer envelope: linear rise (overshoot with ATTACK > 50), then setTargetAtTime toward silence.
struct WdEnv {
    long n = 0, delay = 0, t1 = 1, t12 = 1;
    double p1 = 0, peak = 0, k = 0, v = 0;
    bool over = false;
    void start(double sr, double pk, double decay, double atk, double sus, double delaySec = 0) {
        const double d = std::max(0.01, decay * sus);
        peak = pk;
        p1 = pk * (1 + std::max(0.0, atk) * 0.9);
        over = atk > 0;
        t1 = std::max(1L, long((0.0015 + std::max(0.0, -atk) * 0.012) * sr));
        t12 = std::max(t1, long(0.012 * sr));
        k = std::exp(-1 / (d / 4.5 * sr));
        delay = long(delaySec * sr);
        n = 0;
        v = 0;
    }
    double next() {
        if (delay > 0) { --delay; return 0; }
        ++n;
        if (n <= t1) v = p1 * n / t1;
        else if (n <= t12) { if (over) v = p1 + (peak - p1) * double(n - t1) / std::max(1L, t12 - t1); }
        else v = 1e-4 + (v - 1e-4) * k;
        return v;
    }
    bool done() const { return n > t12 && v < 2e-4; }
};

/// f0 → f1 over T1 → f2 by T2 (exponential ramps).
struct Sweep {
    double f0 = 100, f1 = 100, f2 = 100;
    long T1 = 1, T2 = 1, n = 0;
    double at() {
        const long i = n++;
        if (i < T1) return f0 * std::pow(f1 / f0, double(i) / T1);
        if (i < T2) return f1 * std::pow(f2 / f1, double(i - T1) / std::max(1L, T2 - T1));
        return f2;
    }
};

struct Hit {
    int voice = -1;
    bool active = false, flt = false;
    long age = 0, maxAge = 0;
    double ph[8]{}, f[8]{};
    Sweep sw[2];
    WdEnv e[3];
    Svf s[3];
    double shK = 1, shN = 1, clickV = 0, clickK = 0, choke = 1, chokeK = 1;
    double cpPk = 0;
    Osc sq[8];
    Rng rng{1};
};

class Rd9 : public Engine {
public:
    explicit Rd9(const EngineSpec& s) : Engine(s) {}
    void prepare(double sr) override {
        sr_ = sr;
        for (auto& b : bus_) b.assign(8192, 0.f);
        fx_.prepare(sr, 8192);
        refresh(true);
    }
    void startNote(int note, float vel) override { hit(voiceFor(note), clampd(vel, 0.02, 1)); }
    void noteOff(int) override {}
    void allNotesOff() override {}
    void panic() override { for (auto& h : h_) h.active = false; fx_.clear(); }

protected:
    void update() override {
        const auto& m = s("fltMode");
        fMode_ = m == "HP" ? FMode::HP : m == "BP" ? FMode::BP : FMode::LP;
        const double q = 0.6 + clampd(n("fltRes"), 0, 100) / 100 * 16;
        flt_[0].set(clampd(n("fltCut"), 40, 18000), fMode_ == FMode::BP ? q : qFromDb(q), sr_);
        flt_[1] = flt_[0];
        FxSettings fx;
        fx.drive = n("fxDrive");
        fx.revMix = n("revMix");
        fx_.set(fx, bpm());
        out_ = clampd(n("level"), 0, 100) / 100;
        wdAtk_ = (clampd(n("wdAttack"), 0, 100) - 50) / 50;
        wdSus_ = std::pow(2.0, (clampd(n("wdSustain"), 0, 100) - 50) / 50 * 1.3);
    }
    /// A knob as the 909 voices read it (the TR-8 maps its own knobs onto the RD-9's here).
    virtual double nn(const char* id) const { return n(id); }
    /// The TR-8's own voices, mixed into the dry bus before the FX.
    virtual void extra(float*, int) {}
    double P(int v, const char* k) const { static thread_local std::string t; t = std::string(kIds[v]) + k; return nn(t.c_str()); }
    bool B(int v, const char* k) const { static thread_local std::string t; t = std::string(kIds[v]) + k; return b(t.c_str()); }
    void env(Hit& h, int i, double peak, double decay, double delay = 0) {
        const bool wd = B(h.voice, "Wd");
        h.e[i].start(sr_, peak, decay, wd ? wdAtk_ : 0, wd ? wdSus_ : 1, delay);
    }
    void hit(int voice, double vel) {
        if (voice == CH)
            for (auto& o : h_)
                if (o.active && o.voice == OH) o.chokeK = std::exp(-1 / (0.008 * sr_));
        Hit* h = nullptr;
        for (auto& x : h_)
            if (!x.active) { h = &x; break; }
        if (!h) {
            for (auto& x : h_)
                if (!h || x.age > h->age) h = &x;
        }
        *h = Hit();
        h->voice = voice;
        h->active = true;
        h->rng = Rng(uint32_t(++seed_ * 7919));
        h->flt = B(voice, "Flt");
        const double acc = vel >= 0.86 ? 1 + clampd(nn("accent"), 0, 100) / 100 * 0.6 : 1, v = vel * acc;
        const double lv = clampd(P(voice, "Level"), 0, 100) / 100;
        const double tn = std::pow(2.0, (clampd(P(voice, "Tune"), 0, 100) - 50) / 50);
        auto dc = [&](double lo, double hi) { return lo + clampd(P(voice, "Decay"), 0, 100) / 100 * (hi - lo); };
        auto ms = [this](double s) { return std::max(1L, long(s * sr_)); };
        double len = 0.5;
        switch (voice) {
            case BD: {
                const double base = 42 * std::pow(2.0, (clampd(nn("bdTune"), 0, 100) - 50) / 50 * 0.8);
                h->sw[0] = {base * 5.5, base * 1.6, base, ms(0.012), ms(0.09)};
                const double drive = clampd(nn("bdDrive"), 0, 100) / 100;
                h->shK = 1 + drive * 8;
                h->shN = std::tanh(h->shK);
                len = dc(0.18, 1.3);
                env(*h, 0, lv * v, len);
                const double ca = clampd(nn("bdAttack"), 0, 100) / 100;
                h->clickV = ca * 0.7 * v;
                h->clickK = std::exp(std::log(1e-4 / std::max(1e-4, h->clickV)) / (sr_ * (0.006 + ca * 0.006)));
                h->s[0].set(2200, qFromDb(1), sr_);
                break;
            }
            case SD: {
                h->sw[0] = {180 * tn * 1.5, 180 * tn, 180 * tn, ms(0.02), ms(0.02)};
                h->sw[1] = {330 * tn * 1.5, 330 * tn, 330 * tn, ms(0.02), ms(0.02)};
                env(*h, 0, lv * v * 0.7, 0.16);
                h->s[0].set(3000 + clampd(nn("sdTone"), 0, 100) / 100 * 9000, qFromDb(1), sr_);
                h->s[1].set(1200, qFromDb(1), sr_);
                const double sn = clampd(nn("sdSnappy"), 0, 100) / 100;
                env(*h, 1, lv * v * (0.2 + sn * 0.8), 0.1 + sn * 0.25);
                len = std::max(0.16, 0.1 + sn * 0.25);
                break;
            }
            case LT: case MT: case HT: {
                const double bf = (voice == LT ? 95 : voice == MT ? 135 : 185) * tn;
                h->sw[0] = {bf * 1.7, bf, bf, ms(0.08), ms(0.08)};
                len = dc(0.15, 1.1);
                env(*h, 0, lv * v, len);
                h->s[0].set(bf * 6, 1, sr_);
                env(*h, 1, lv * v * 0.18, 0.05);
                break;
            }
            case RS:
                h->f[0] = 480 * tn; h->f[1] = 1680 * tn;
                h->s[0].set(1200 * tn, 2, sr_);
                env(*h, 0, lv * v * 1.4, 0.035);
                len = 0.035;
                break;
            case CP:
                h->s[0].set(1150, 1.4, sr_);
                h->cpPk = lv * v * 1.3;
                len = dc(0.12, 0.6) + 0.03;
                env(*h, 0, h->cpPk * 0.7, dc(0.12, 0.6), 0.03);
                break;
            case CH: case OH: case CR: case RD: {
                double base, hp, bp = 10000, lvl;
                if (voice == CH) { base = 1.9 * tn; hp = 7000; len = dc(0.03, 0.2); lvl = lv * v; }
                else if (voice == OH) { base = 1.9; hp = 6500; len = dc(0.18, 1.1); lvl = lv * v; }
                else if (voice == CR) { base = 1.35 * tn; hp = 4200; len = dc(0.8, 2.6); lvl = lv * v * 0.9; bp = 7000; }
                else { base = 2.6 * tn; hp = 5200; len = dc(0.9, 3); lvl = lv * v * 0.7; bp = 8200; }
                for (int i = 0; i < 6; ++i) h->f[i] = kMetal[i] * base;
                h->s[0].set(bp, 0.8, sr_);
                h->s[1].set(hp, qFromDb(1), sr_);
                env(*h, 0, lvl, len);
                if (voice == CR) { h->s[2].set(5000, qFromDb(1), sr_); env(*h, 1, lv * v * 0.25, dc(0.5, 1.8)); }
                break;
            }
            default: break;
        }
        const double wdS = B(voice, "Wd") ? wdSus_ : 1;
        h->maxAge = long((len * std::max(1.0, wdS) + 0.6) * sr_);
    }
    void render(float* L, float* R, int nf) override {
        nf = std::min(nf, 8192);
        bool any = false;
        for (auto& h : h_) any |= h.active;
        any = any || busy();
        if (!any && quiet_ > sr_ * 4) return;
        quiet_ = any ? 0 : quiet_ + nf;
        float* dry = bus_[0].data();
        float* wet = bus_[1].data();
        std::fill(dry, dry + nf, 0.f);
        std::fill(wet, wet + nf, 0.f);
        for (auto& h : h_) {
            if (!h.active) continue;
            float* o = h.flt ? wet : dry;
            for (int i = 0; i < nf; ++i) o[i] += float(tick(h) * h.choke), h.choke *= h.chokeK;
            if (h.age > h.maxAge || h.choke < 1e-4) h.active = false;
        }
        extra(dry, nf);
        for (int i = 0; i < nf; ++i) {
            const float w = wet[i];
            dry[i] += flt_[0].run(w, fMode_);
            wet[i] = dry[i];
        }
        fx_.process(dry, wet, nf);
        const float g = float(out_);
        for (int i = 0; i < nf; ++i) { L[i] += dry[i] * g; R[i] += wet[i] * g; }
    }
    virtual bool busy() const { return false; }
    double tick(Hit& h) {
        ++h.age;
        const double dt = 1 / sr_;
        switch (h.voice) {
            case BD: {
                const double f = h.sw[0].at();
                h.ph[0] = frac(h.ph[0] + f * dt);
                const double body = std::tanh(std::sin(kTau * h.ph[0]) * h.shK) / h.shN * h.e[0].next();
                const double click = h.s[0].run(h.rng.next(), FMode::HP) * h.clickV;
                h.clickV *= h.clickK;
                return body + click;
            }
            case SD: {
                const double f1 = h.sw[0].at(), f2 = h.sw[1].at();
                h.ph[0] = frac(h.ph[0] + f1 * dt);
                h.ph[1] = frac(h.ph[1] + f2 * dt);
                const double tri = h.ph[0] < 0.25 ? h.ph[0] * 4 : h.ph[0] < 0.75 ? 2 - h.ph[0] * 4 : h.ph[0] * 4 - 4;
                const double body = (tri + std::sin(kTau * h.ph[1])) * h.e[0].next();
                const double snap = h.s[1].run(h.s[0].run(h.rng.next(), FMode::LP), FMode::HP) * h.e[1].next();
                return body + snap;
            }
            case LT: case MT: case HT: {
                const double f = h.sw[0].at();
                h.ph[0] = frac(h.ph[0] + f * dt);
                return std::sin(kTau * h.ph[0]) * h.e[0].next() + h.s[0].run(h.rng.next(), FMode::BP) * h.e[1].next();
            }
            case RS: {
                h.ph[0] = frac(h.ph[0] + h.f[0] * dt);
                const double tri = h.ph[0] < 0.25 ? h.ph[0] * 4 : h.ph[0] < 0.75 ? 2 - h.ph[0] * 4 : h.ph[0] * 4 - 4;
                const double sq = h.sq[0].pulse(h.f[1] * dt, 0.5);
                h.sq[0].step(h.f[1] * dt);
                return h.s[0].run(float(tri + sq), FMode::BP) * h.e[0].next();
            }
            case CP: {
                const double x = h.s[0].run(h.rng.next(), FMode::BP);
                const double t = h.age * dt;
                // each slap restarts the level; the latest one wins
                double lvl = 0;
                for (double o : {0.0, 0.011, 0.022})
                    if (t >= o) lvl = t < o + 0.001 ? h.cpPk : h.cpPk * std::exp(-(t - o - 0.001) / 0.003);
                return x * (lvl + h.e[0].next());
            }
            default: {
                double sum = 0;
                for (int i = 0; i < 6; ++i) {
                    const double d = h.f[i] * dt;
                    sum += h.sq[i].pulse(d, 0.5);
                    h.sq[i].step(d);
                }
                double y = h.s[1].run(h.s[0].run(float(sum * 0.18), FMode::BP), FMode::HP) * h.e[0].next();
                if (h.voice == CR) y += h.s[2].run(h.rng.next(), FMode::HP) * h.e[1].next();
                return y;
            }
        }
    }

protected:
    std::array<Hit, 40> h_;
    Svf flt_[2];
    FMode fMode_ = FMode::LP;
    double out_ = 0.85, wdAtk_ = 0, wdSus_ = 1, quiet_ = 0;
    uint32_t seed_ = 0;
    std::vector<float> bus_[2];
    FxRack fx_;
};


// ---- ROLAND TR-8 (tr8Engine.js) ---------------------------------------------------------------------------------
// Eleven instruments, each on its own model (808 / 909 / 707 / 606). The 909 voices are the RD-9's own with the
// TR-8's knobs mapped onto them; the 808, 707 and 606 voices are built here, one-shot per hit, the open hat choked
// by the closed.

/// Web Audio's BiquadFilterNode (RBJ cookbook, as the spec gives it), double state.
struct WaBq {
    enum T { LP, HP, BP, Peak };
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    void set(T t, double f, double Q, double sr, double gainDb = 0) {
        const double w = kTau * clampd(f, 10, sr * 0.49) / sr, cw = std::cos(w), sw = std::sin(w);
        double a0;
        if (t == LP || t == HP) {
            const double al = sw / (2 * std::pow(10.0, Q / 20));
            a0 = 1 + al;
            b0 = (t == LP ? (1 - cw) : (1 + cw)) / 2; b1 = t == LP ? 1 - cw : -(1 + cw); b2 = b0;
            a1 = -2 * cw; a2 = 1 - al;
        } else if (t == BP) {
            const double al = sw / (2 * Q);
            a0 = 1 + al; b0 = al; b1 = 0; b2 = -al; a1 = -2 * cw; a2 = 1 - al;
        } else {
            const double A = std::pow(10.0, gainDb / 40), al = sw / (2 * Q);
            a0 = 1 + al / A; b0 = 1 + al * A; b1 = -2 * cw; b2 = 1 - al * A; a1 = -2 * cw; a2 = 1 - al / A;
        }
        b0 /= a0; b1 /= a0; b2 /= a0; a1 /= a0; a2 /= a0;
    }
    double run(double x) { const double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
};

struct Tr8Model {
    double bd, bdDrop, bdDec[2], sd[2], sdBody, tom[3], tomDrop, tomDec[2], hatBp, hatHp;
    bool metal;
    double cymBase, rs[2];
};
const Tr8Model& tr8Model(int m) {
    static const Tr8Model M[3] = {
        {49, 1.4, {0.25, 2.6}, {185, 330}, 0.22, {82, 118, 165}, 1.2, {0.2, 1.4}, 10000, 7500, true, 1.0, {1700, 480}},   // 808
        {56, 2.6, {0.15, 0.7}, {220, 380}, 0.1, {110, 150, 200}, 1.5, {0.15, 0.6}, 9000, 6500, false, 1.2, {2000, 800}},  // 707
        {62, 1.8, {0.08, 0.45}, {240, 420}, 0.08, {120, 160, 210}, 1.3, {0.1, 0.5}, 12000, 9000, true, 1.5, {2400, 900}}, // 606
    };
    return M[std::clamp(m, 0, 2)];
}

/// A gain under setTargetAtTime(0.0001, …, tc) from a held level (the clap's slaps, the choke).
struct TrHit {
    int voice = -1, model = 0;   // model: 0 = 808, 1 = 707, 2 = 606
    bool active = false;
    long age = 0, maxAge = 0;
    double ph[8]{}, f[8]{};
    Sweep sw[2];
    WdEnv e[2];
    WaBq q[3];
    Osc sq[8];
    Rng rng{1};
    double compK = 1, compN = 1, clickV = 0, clickK = 1, choke = 1, chokeK = 1, pk = 0, dt = 0;
};

class Tr8 : public Rd9 {
public:
    using Rd9::Rd9;
    void startNote(int note, float vel) override {
        const int voice = voiceFor(note);
        const double v = clampd(vel, 0.02, 1);
        if (voice == CH) {  // the closed hat chokes every open hat, on any model
            for (auto& o : t_) if (o.active && o.voice == OH) o.chokeK = std::exp(-1 / (0.008 * sr_));
        }
        const int m = model(voice);
        if (m == 909) hit(voice, v);
        else tr8Hit(voice, m == 707 ? 1 : m == 606 ? 2 : 0, v);
    }
    void panic() override { Rd9::panic(); for (auto& h : t_) h.active = false; }

protected:
    void update() override {
        FxSettings fx;
        fx.drive = 0;
        fx.revMix = n("revMix");
        fx.chorusDepth = 0;
        fx.delayMix = n("delayMix");
        fx.delayDiv = s("delayDiv");
        fx.delayFb = n("delayFb");
        fx_.set(fx, bpm());
        out_ = clampd(n("level"), 0, 100) / 100;
        wdAtk_ = 0; wdSus_ = 1;
    }
    double nn(const char* id) const override {
        const std::string k = id;
        if (k == "bdDrive") return n("bdComp");
        if (k == "sdTone") return 55;
        return n(id);
    }
    bool busy() const override { for (auto& h : t_) if (h.active) return true; return false; }
    void extra(float* dry, int nf) override {
        for (auto& h : t_) {
            if (!h.active) continue;
            for (int i = 0; i < nf; ++i) { dry[i] += float(tick8(h) * h.choke); h.choke *= h.chokeK; }
            if (h.age > h.maxAge || h.choke < 1e-4) h.active = false;
        }
    }

private:
    int model(int v) const {
        static thread_local std::string t;
        t = std::string(kIds[v]) + "Model";
        const auto& m = s(t.c_str());
        return m.empty() ? 808 : std::atoi(m.c_str());
    }
    static double comp(double x, double k, double nrm) { return std::tanh(clampd(x, -1, 1) * k) / nrm; }
    void tr8Hit(int voice, int mi, double vel) {
        TrHit* h = nullptr;
        for (auto& x : t_) if (!x.active) { h = &x; break; }
        if (!h) for (auto& x : t_) if (!h || x.age > h->age) h = &x;
        *h = TrHit();
        h->voice = voice; h->model = mi; h->active = true;
        h->rng = Rng(uint32_t(++seed8_ * 6007 + 11));
        h->dt = 1 / sr_;
        const Tr8Model& M = tr8Model(mi);
        const double acc = vel >= 0.86 ? 1 + clampd(n("accent"), 0, 100) / 100 * 0.6 : 1, v = vel * acc;
        const double lv = clampd(P(voice, "Level"), 0, 100) / 100;
        auto tn = [&](double span) { return std::pow(2.0, (clampd(P(voice, "Tune"), 0, 100) - 50) / 50 * span); };
        auto dc = [&](double lo, double hi) { return lo + clampd(P(voice, "Decay"), 0, 100) / 100 * (hi - lo); };
        auto ms = [this](double sec) { return std::max(1L, long(sec * sr_)); };
        auto env = [&](int i, double peak, double decay, double delay = 0) { h->e[i].start(sr_, peak, decay, 0, 1, delay); return delay + std::max(0.01, decay) + 0.05; };
        double end = 0.5;
        switch (voice) {
            case BD: {
                const double f = M.bd * tn(0.7);
                h->sw[0] = {f * M.bdDrop * 2, f * M.bdDrop, f, ms(0.006), ms(mi == 0 ? 0.05 : 0.03)};
                const double ca = clampd(n("bdComp"), 0, 100) / 100;
                h->compK = 1 + ca * 6; h->compN = std::tanh(h->compK);
                end = std::max(end, env(0, lv * v, dc(M.bdDec[0], M.bdDec[1])));
                const double at = clampd(n("bdAttack"), 0, 100) / 100;
                h->f[1] = mi == 1 ? 2400 : 1500;
                h->clickV = at * 0.6 * v;
                h->clickK = h->clickV > 0 ? std::pow(1e-4 / h->clickV, 1 / ((0.004 + at * 0.004) * sr_)) : 0;
                h->pk = (0.004 + at * 0.004) * sr_;   // the click's ramp length, in samples
                break;
            }
            case SD: {
                const double t = tn(0.5);
                for (int i = 0; i < 2; ++i) h->sw[i] = {M.sd[i] * t * 1.3, M.sd[i] * t, M.sd[i] * t, ms(0.015), ms(0.015)};
                const double ca = clampd(n("sdComp"), 0, 100) / 100;
                h->compK = 1 + ca * 6; h->compN = std::tanh(h->compK);
                end = std::max(end, env(0, lv * v * 0.7, M.sdBody + dc(0, 0.15)));
                h->q[0].set(WaBq::HP, mi == 2 ? 2500 : 1800, 1, sr_);
                h->q[1].set(WaBq::LP, mi == 1 ? 12000 : 9000, 1, sr_);
                const double sn = clampd(n("sdSnappy"), 0, 100) / 100;
                end = std::max(end, env(1, lv * v * (0.2 + sn * 0.9), 0.08 + sn * 0.2 + dc(0, 0.12)));
                break;
            }
            case LT: case MT: case HT: {
                const double f = M.tom[voice - LT] * tn(0.6);
                h->sw[0] = {f * M.tomDrop, f, f, ms(0.1), ms(0.1)};
                end = std::max(end, env(0, lv * v, dc(M.tomDec[0], M.tomDec[1])));
                if (mi != 0) { h->q[0].set(WaBq::BP, f * 5, 1, sr_); end = std::max(end, env(1, lv * v * 0.12, 0.04)); }
                break;
            }
            case RS: {
                const double t = tn(0.5);
                h->q[0].set(WaBq::BP, M.rs[0] * t, 3, sr_);
                end = std::max(end, env(0, lv * v * 1.5, 0.02 + dc(0, 0.06)));
                h->f[0] = M.rs[0] * t; h->f[1] = M.rs[1] * t;
                break;
            }
            case CP: {
                h->q[0].set(WaBq::BP, (mi == 2 ? 1400 : 1000) * tn(0.5), 1.2, sr_);
                h->pk = lv * v * 1.3;
                end = std::max(end, env(0, h->pk * 0.6, dc(0.1, 0.7), 0.03));
                break;
            }
            default: {  // CH OH CR RD
                static const double dec[4][2] = {{0.03, 0.25}, {0.2, 1.3}, {0.8, 3}, {0.6, 2.4}};
                const int di = voice == CH ? 0 : voice == OH ? 1 : voice == CR ? 2 : 3;
                const double lvl = lv * v * (voice == CR || voice == RD ? 0.8 : 1);
                if (mi == 0 && voice == RD) {  // the 808 kit's RC is its COWBELL
                    h->model = 3;  // marks the cowbell for tick8
                    const double t = tn(0.4);
                    h->q[0].set(WaBq::BP, 2600 * t, 1.5, sr_);
                    h->f[0] = 540 * t; h->f[1] = 800 * t;
                    end = std::max(end, env(0, lvl * 0.9, dc(0.08, 0.6)));
                } else if (M.metal) {
                    const double base = (voice == CR || voice == RD ? M.cymBase : 1.9) * tn(0.4);
                    for (int i = 0; i < 6; ++i) h->f[i] = kMetal[i] * base;
                    h->q[0].set(WaBq::BP, voice == CR ? 7000 : M.hatBp, 0.8, sr_);
                    h->q[1].set(WaBq::HP, voice == CR ? 4500 : M.hatHp, 1, sr_);
                    end = std::max(end, env(0, lvl, dc(dec[di][0], dec[di][1])));
                } else {  // the 707's hats and cymbals: filtered noise
                    h->q[0].set(WaBq::HP, (voice == CR ? 5000 : M.hatHp) * tn(0.3), 1, sr_);
                    h->q[1].set(WaBq::Peak, M.hatBp, 2, sr_, 8);
                    end = std::max(end, env(0, lvl * 0.8, dc(dec[di][0], dec[di][1])));
                }
                break;
            }
        }
        h->maxAge = long((end + 0.6) * sr_);
    }
    double tick8(TrHit& h) {
        const long i = h.age++;
        const double dt = h.dt;
        auto tri = [](double p) { return p < 0.25 ? p * 4 : p < 0.75 ? 2 - p * 4 : p * 4 - 4; };
        switch (h.voice) {
            case BD: {
                h.ph[0] = frac(h.ph[0] + h.sw[0].at() * dt);
                const double body = comp(std::sin(kTau * h.ph[0]), h.compK, h.compN) * h.e[0].next();
                h.ph[1] = frac(h.ph[1] + h.f[1] * dt);
                double click = 0;
                if (h.clickV > 0 && i < long(h.pk) + 1) { click = tri(h.ph[1]) * h.clickV; h.clickV *= h.clickK; }
                return body + click;
            }
            case SD: {
                h.ph[0] = frac(h.ph[0] + h.sw[0].at() * dt);
                h.ph[1] = frac(h.ph[1] + h.sw[1].at() * dt);
                const double body = (tri(h.ph[0]) + std::sin(kTau * h.ph[1])) * h.e[0].next();
                const double nz = h.q[1].run(h.q[0].run(h.rng.next())) * h.e[1].next();
                return comp(body + nz, h.compK, h.compN);
            }
            case LT: case MT: case HT: {
                h.ph[0] = frac(h.ph[0] + h.sw[0].at() * dt);
                double y = std::sin(kTau * h.ph[0]) * h.e[0].next();
                if (h.model != 0) y += h.q[0].run(h.rng.next()) * h.e[1].next();
                return y;
            }
            case RS: {
                h.ph[0] = frac(h.ph[0] + h.f[0] * dt);
                const double sq = h.sq[0].pulse(h.f[1] * dt, 0.5);
                h.sq[0].step(h.f[1] * dt);
                return h.q[0].run(tri(h.ph[0]) + sq) * h.e[0].next();
            }
            case CP: {
                const double x = h.q[0].run(h.rng.next());
                const double t = i * dt;
                double lvl = 0;
                const double offs[4] = {0, 0.008, 0.016, 0.026}, offs3[3] = {0, 0.01, 0.02};
                const double* o = h.model == 1 ? offs : offs3;
                const int no = h.model == 1 ? 4 : 3;
                for (int k = 0; k < no; ++k)
                    if (t >= o[k]) lvl = t < o[k] + 0.001 ? h.pk : 1e-4 + (h.pk - 1e-4) * std::exp(-(t - o[k] - 0.001) / 0.003);
                return x * lvl + x * h.e[0].next();
            }
            default: {
                if (h.model == 3) {  // cowbell
                    double sum = 0;
                    for (int k = 0; k < 2; ++k) { const double d = h.f[k] * dt; sum += h.sq[k].pulse(d, 0.5); h.sq[k].step(d); }
                    return h.q[0].run(sum) * h.e[0].next();
                }
                if (tr8Model(h.model).metal) {
                    double sum = 0;
                    for (int k = 0; k < 6; ++k) { const double d = h.f[k] * dt; sum += h.sq[k].pulse(d, 0.5); h.sq[k].step(d); }
                    return h.q[1].run(h.q[0].run(sum * 0.18)) * h.e[0].next();
                }
                return h.q[1].run(h.q[0].run(h.rng.next())) * h.e[0].next();
            }
        }
    }

    std::array<TrHit, 40> t_;
    uint32_t seed8_ = 0;
};
}  // namespace

std::unique_ptr<Engine> makeRd9(const EngineSpec& s) { return std::make_unique<Rd9>(s); }
std::unique_ptr<Engine> makeTr8(const EngineSpec& s) { return std::make_unique<Tr8>(s); }

}  // namespace maxdesk::synth
