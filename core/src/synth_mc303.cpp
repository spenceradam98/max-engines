// MC-303: a General-MIDI-style drum kit (GS note map 35-81) of synthesised hits, twelve kits. Hats / triangle / whistle /
// guiro / cuica choke their open variants.
#include <cctype>
#include <cstring>

#include "synth_engines.hpp"

namespace maxdesk::synth {

namespace {
// strcasecmp() is POSIX-only (MSVC has none)
bool sameNoCase(const char* a, const char* b) {
    for (; *a && *b; ++a, ++b)
        if (std::tolower(static_cast<unsigned char>(*a)) != std::tolower(static_cast<unsigned char>(*b))) return false;
    return *a == *b;
}
}  // namespace

using namespace dsp;

namespace {

struct Kit {
    const char* id;
    double kickF, kickDec, punch, snF, snTone, snNz, hatHp, hatDec, tomF, clapDec;
    int metal;
    double crush;
};
constexpr Kit kKits[] = {
    {"tr808", 50, 0.55, 0.30, 185, 0.50, 0.55, 7000, 1.0, 1.00, 1.0, 0, 0.00},
    {"tr909", 55, 0.35, 0.80, 200, 0.60, 0.80, 7500, 1.0, 1.10, 1.0, 1, 0.00},
    {"tr606", 62, 0.22, 0.40, 230, 0.40, 0.60, 9000, 0.6, 1.30, 0.8, 2, 0.00},
    {"cr78", 70, 0.25, 0.15, 250, 0.50, 0.35, 8500, 0.5, 1.20, 0.7, 2, 0.00},
    {"techno", 48, 0.50, 1.00, 190, 0.55, 0.90, 8000, 0.9, 0.95, 1.2, 1, 0.10},
    {"jungle", 58, 0.30, 0.70, 220, 0.80, 0.50, 8500, 0.7, 1.10, 0.9, 1, 0.35},
    {"house", 52, 0.42, 0.75, 195, 0.50, 0.80, 7800, 1.1, 1.00, 1.1, 1, 0.00},
    {"hiphop", 46, 0.60, 0.45, 175, 0.70, 0.50, 7000, 0.8, 0.90, 1.0, 0, 0.45},
    {"electro", 54, 0.45, 0.50, 210, 0.45, 0.70, 8200, 0.7, 1.20, 1.0, 0, 0.15},
    {"breakbeat", 56, 0.35, 0.60, 215, 0.85, 0.55, 8000, 0.75, 1.05, 0.9, 1, 0.30},
    {"rock", 60, 0.40, 0.90, 200, 0.90, 0.65, 6500, 1.2, 0.85, 0.8, 1, 0.00},
    {"dub", 44, 0.75, 0.20, 170, 0.60, 0.45, 6500, 1.3, 0.80, 1.2, 0, 0.20},
};
constexpr int kKitCount = int(sizeof kKits / sizeof *kKits);

constexpr double kMetalSets[3][6] = {{205.3, 304.4, 369.6, 522.7, 540.0, 800.0},
                                     {263.0, 400.0, 421.0, 474.0, 587.0, 845.0},
                                     {330.0, 495.0, 610.0, 720.0, 880.0, 1135.0}};

enum Fam { KICK, SNARE, CLAP, RIM, TOM, HAT, CYM, PERC };

/// One hit's recipe: a swept body (sine / triangle with an optional second partial), filtered noise, metal (pulse stack) and a click.
struct Rcp {
    Fam fam = PERC;
    int group = 0;
    double f0 = 0, f1 = 0, sweep = 0.02, bLvl = 0, bDec = 0.1, bRatio = 0, drive = 0;
    bool tri = false;
    double nLvl = 0, nDec = 0.1, nF = 3000, nQ = 1, nHp = 0, rattle = 0;
    FMode nMode = FMode::BP;
    int bursts = 1;
    double mLvl = 0, mDec = 0.1, mHp = 7000, mBp = 10000, mBase = 1;
    int mCount = 6, mSet = 0;
    double click = 0, pan = 0;
};

struct Dn {
    double v = 0, k = 1, peak = 0;
    long n = 0, na = 1;
    void start(double sr, double lvl, double dec, double atk = 0.0005) {
        peak = lvl;
        v = 1;
        k = std::exp(-4.5 / (std::max(0.004, dec) * sr));
        na = std::max(1L, long(atk * sr));
        n = 0;
    }
    double next() {
        const double a = n < na ? double(++n) / na : 1;
        const double y = peak * v * a;
        v *= k;
        return y;
    }
};

struct Hit {
    bool active = false;
    int note = 0, group = 0;
    Rcp r;
    long age = 0, maxAge = 0;
    double ph[2]{}, fc = 0, fk = 1, f1 = 0, choke = 1, chokeK = 1, clickV = 0, clickK = 1, vel = 1, atk = 0;
    Dn eb, en, em;
    Svf s0, s1, s2;
    Osc sq[6];
    Rng rng{1};
};

Rcp recipe(int note, const Kit& k, double hatTune) {
    Rcp r;
    note = std::clamp(note, 35, 81);
    auto metal = [&](double base, double hp, double bp, double lvl, double dec, int cnt = 6) {
        r.mSet = k.metal; r.mBase = base; r.mHp = hp; r.mBp = bp; r.mLvl = lvl; r.mDec = dec; r.mCount = cnt;
    };
    auto tom = [&](double f, double dec) {
        r.fam = TOM; r.f1 = f * k.tomF; r.f0 = r.f1 * 1.7; r.sweep = 0.07; r.bLvl = 1; r.bDec = dec;
        r.nLvl = 0.18; r.nDec = 0.05; r.nF = r.f1 * 6; r.nQ = 1; r.pan = (f - 120) / 200;
    };
    auto drum = [&](double f, double dec, double sw, double noise, double pan, bool tri = true) {
        r.fam = PERC; r.f1 = f; r.f0 = f * (1 + sw); r.sweep = 0.02; r.bLvl = 1; r.bDec = dec; r.tri = tri;
        r.nLvl = noise; r.nDec = 0.02; r.nF = f * 5; r.nQ = 1; r.pan = pan;
    };
    switch (note) {
        case 35: case 36:
            r.fam = KICK; r.f1 = k.kickF * (note == 35 ? 0.92 : 1); r.f0 = r.f1 * (2.5 + k.punch * 4); r.sweep = 0.012 + k.kickDec * 0.02;
            r.bLvl = 1; r.bDec = k.kickDec; r.click = k.punch * 0.6;
            break;
        case 37:
            r.fam = RIM; r.f1 = r.f0 = 520; r.tri = true; r.bLvl = 0.9; r.bDec = 0.03; r.bRatio = 3.4;
            r.nLvl = 0.5; r.nDec = 0.025; r.nF = 1800; r.nQ = 2; r.pan = 0.1;
            break;
        case 38: case 40: {
            r.fam = SNARE; r.f1 = k.snF * (note == 40 ? 1.08 : 1); r.f0 = r.f1 * 1.5; r.sweep = 0.02; r.tri = true; r.bRatio = 1.83;
            r.bLvl = 0.7; r.bDec = note == 40 ? 0.12 : 0.15;
            r.nLvl = k.snNz; r.nDec = 0.1; r.nF = 3000 + k.snTone * 8000; r.nQ = 0.9; r.nHp = 1200; r.nMode = FMode::LP; r.click = 0.15;
            break;
        }
        case 39:
            r.fam = CLAP; r.bursts = 3; r.nLvl = 1.3; r.nDec = 0.12 * k.clapDec + 0.1; r.nF = 1150; r.nQ = 1.4; r.pan = -0.1;
            break;
        case 41: tom(80, 0.45); break;
        case 43: tom(95, 0.4); break;
        case 45: tom(110, 0.36); break;
        case 47: tom(130, 0.32); break;
        case 48: tom(155, 0.28); break;
        case 50: tom(185, 0.25); break;
        case 42: r.fam = HAT; r.group = 1; metal(1.9 * hatTune, k.hatHp, 10000, 1, 0.04 * k.hatDec + 0.012); r.pan = 0.25; break;
        case 44: r.fam = HAT; r.group = 1; metal(1.75 * hatTune, k.hatHp * 0.9, 9500, 0.8, 0.07 * k.hatDec + 0.02); r.pan = 0.2; break;
        case 46: r.fam = HAT; r.group = 1; metal(1.9 * hatTune, k.hatHp * 0.9, 10000, 1, 0.35 * k.hatDec + 0.1); r.pan = 0.25; break;
        case 49: r.fam = CYM; metal(1.35, 4200, 7000, 0.9, 1.6); r.nLvl = 0.25; r.nDec = 1.0; r.nF = 5000; r.nMode = FMode::HP; r.pan = -0.3; break;
        case 57: r.fam = CYM; metal(1.5, 4600, 7500, 0.9, 1.2); r.nLvl = 0.25; r.nDec = 0.8; r.nF = 5200; r.nMode = FMode::HP; r.pan = 0.3; break;
        case 52: r.fam = CYM; metal(1.15, 3800, 6000, 0.9, 1.1); r.nLvl = 0.35; r.nDec = 0.8; r.nF = 4200; r.nMode = FMode::HP; r.pan = 0.35; break;
        case 55: r.fam = CYM; metal(1.9, 5200, 8200, 0.85, 0.5); r.nLvl = 0.2; r.nDec = 0.4; r.nF = 6000; r.nMode = FMode::HP; r.pan = -0.35; break;
        case 51: r.fam = CYM; metal(2.6, 5200, 8200, 0.7, 1.8); r.pan = 0.3; break;
        case 59: r.fam = CYM; metal(2.4, 5000, 8000, 0.7, 1.5); r.pan = 0.35; break;
        case 53: r.fam = CYM; metal(3.3, 3500, 6500, 0.8, 0.8, 4); r.pan = 0.3; break;
        case 54:
            r.fam = PERC; r.nLvl = 1; r.nDec = 0.14; r.nF = 6500; r.nMode = FMode::HP; r.nQ = 1; r.bursts = 2; r.pan = 0.2;
            metal(2.2, 6000, 9000, 0.3, 0.12, 3);
            break;
        case 56: r.fam = PERC; metal(1.0, 600, 2600, 1.1, 0.28, 2); r.mSet = 0; r.pan = -0.2; break;
        case 58: r.fam = PERC; r.nLvl = 0.8; r.nDec = 0.8; r.nF = 3500; r.nQ = 4; r.rattle = 26; r.pan = 0.2; break;
        case 60: drum(330, 0.12, 0.15, 0.2, 0.3); break;
        case 61: drum(245, 0.16, 0.15, 0.2, 0.2); break;
        case 62: drum(310, 0.1, 0.1, 0.15, -0.25); break;
        case 63: drum(300, 0.3, 0.12, 0.15, -0.3); break;
        case 64: drum(220, 0.35, 0.12, 0.15, -0.2); break;
        case 65: drum(480, 0.22, 0.1, 0.3, 0.3); r.bRatio = 2.3; break;
        case 66: drum(360, 0.25, 0.1, 0.3, 0.1); r.bRatio = 2.3; break;
        case 67: drum(1130, 0.35, 0, 0.05, -0.15, false); r.bRatio = 1.5; break;
        case 68: drum(850, 0.4, 0, 0.05, 0.15, false); r.bRatio = 1.5; break;
        case 69: r.fam = PERC; r.nLvl = 0.8; r.nDec = 0.06; r.nF = 8000; r.nMode = FMode::HP; r.pan = -0.15; break;
        case 70: r.fam = PERC; r.nLvl = 0.8; r.nDec = 0.05; r.nF = 7500; r.nQ = 1.2; r.pan = 0.15; break;
        case 71: case 72:
            drum(2400, note == 71 ? 0.12 : 0.6, 0.12, 0.2, 0.1, false);
            r.sweep = 0.05; r.nF = 2500; r.nDec = note == 71 ? 0.12 : 0.6; r.group = 3;
            break;
        case 73: case 74:
            r.fam = PERC; r.nLvl = 0.9; r.nDec = note == 73 ? 0.1 : 0.35; r.nF = 4500; r.nQ = 3; r.rattle = note == 73 ? 38 : 30; r.group = 4; r.pan = -0.1;
            break;
        case 75: drum(2500, 0.04, 0, 0.1, 0.1, false); break;
        case 76: drum(1700, 0.05, 0, 0.1, 0.2, true); r.bRatio = 2.6; break;
        case 77: drum(1100, 0.06, 0, 0.1, -0.2, true); r.bRatio = 2.6; break;
        case 78: drum(300, 0.15, 0.7, 0.05, 0, true); r.group = 5; r.sweep = 0.12; break;
        case 79: drum(250, 0.4, 1.0, 0.05, 0, true); r.group = 5; r.sweep = 0.3; r.f0 = 500; break;
        case 80: drum(3800, 0.08, 0, 0.05, 0.25, false); r.bRatio = 2.76; r.group = 2; break;
        default: drum(3800, 1.2, 0, 0.05, 0.25, false); r.bRatio = 2.76; r.group = 2; break;
    }
    return r;
}

class Mc303 : public Engine {
public:
    explicit Mc303(const EngineSpec& s) : Engine(s) {}
    void prepare(double sr) override {
        sr_ = sr;
        for (auto& b : bus_) b.assign(8192, 0.f);
        fx_.prepare(sr, 8192);
        refresh(true);
    }
    void startNote(int note, float vel) override { hit(note, clampd(vel, 0.02, 1)); }
    void noteOff(int) override {}
    void allNotesOff() override {}
    void panic() override { for (auto& h : h_) h.active = false; fx_.clear(); }

protected:
    void update() override {
        const double q = 0.6 + clampd(n("reso"), 0, 100) / 100 * 14;
        flt_.set(clampd(n("cutoff"), 40, 20000), qFromDb(q), sr_);
        flt2_ = flt_;
        FxSettings fx;
        fx.drive = n("fxDrive");
        fx.revMix = n("revMix");
        fx.revSize = n("revSize") / 100;
        fx_.set(fx, bpm());
        out_ = clampd(n("level"), 0, 100) / 100;
        kit_ = 0;
        const auto& kn = s("kit");
        for (int i = 0; i < kKitCount; ++i)
            if (sameNoCase(kn.c_str(), kKits[i].id)) kit_ = i;
        crush_ = clampd(kKits[kit_].crush + n("crush") / 100, 0, 1);
    }
    double fam(Fam f, const char* what) const {
        static const char* const p[] = {"kick", "sn", "cp", "rs", "tm", "hh", "cy", "pc"};
        static thread_local std::string t;
        t = std::string(p[f]) + what;
        return n(t.c_str());
    }
    void hit(int note, double vel) {
        const Kit& k = kKits[kit_];
        const double gTune = std::pow(2.0, n("tune") / 12);
        const double aTune = std::pow(2.0, (clampd(n("hhTune"), 0, 100) - 50) / 50 * 0.5);
        Rcp r = recipe(note, k, aTune);
        const Fam f = r.fam;
        const double lv = clampd(fam(f, "Level"), 0, 100) / 100;
        const double tn = f == CLAP || f == RIM ? 1 : std::pow(2.0, (clampd(fam(f, "Tune"), 0, 100) - 50) / 50 * 0.8) * gTune;
        double dc = std::pow(2.0, (clampd(fam(f, "Decay"), 0, 100) - 50) / 50 * 1.2) * std::pow(2.0, (clampd(n("decay"), 0, 100) - 50) / 50 * 1.2);
        if (f == HAT) dc *= note == 46 ? std::pow(2.0, (clampd(n("ohDecay"), 0, 100) - 50) / 50 * 1.2) : 1;
        if (r.group) for (auto& o : h_) if (o.active && o.group == r.group) o.chokeK = std::exp(-1 / (0.008 * sr_));
        Hit* h = nullptr;
        for (auto& x : h_) if (!x.active) { h = &x; break; }
        if (!h) for (auto& x : h_) if (!h || x.age > h->age) h = &x;
        *h = Hit();
        h->active = true;
        h->note = note;
        h->group = r.group;
        h->vel = vel;
        h->rng = Rng(uint32_t(++seed_ * 7919));
        const double atk = clampd(n("attack"), 0, 100) / 50;
        const double lvl = lv * vel;
        const bool pitched = r.bLvl > 0;
        if (pitched) {
            r.f0 *= tn; r.f1 *= tn;
            h->fc = r.f0;
            h->fk = std::exp(-1 / (std::max(0.002, r.sweep) * sr_ / 3));
            h->eb.start(sr_, lvl * r.bLvl, r.bDec * dc);
        }
        r.drive = f == KICK ? clampd(n("kickDrive"), 0, 100) / 100 : 0;
        if (r.nLvl > 0) {
            double nf = r.nF;
            if (f == SNARE) { nf *= std::pow(2.0, (clampd(n("snTone"), 0, 100) - 50) / 50 * 0.8); r.nLvl *= 0.2 + clampd(n("snSnappy"), 0, 100) / 100 * 0.8; }
            if (f == TOM || r.bLvl > 0) nf *= f == TOM ? tn : 1;
            const double nd = r.nDec * (f == SNARE ? 0.5 + clampd(n("snSnappy"), 0, 100) / 100 : dc);
            h->en.start(sr_, lvl * r.nLvl * (f == TOM ? atk : 1), nd, r.bursts > 1 ? 0.0003 : 0.0005);
            r.nDec = nd;
            h->s0.set(nf, r.nMode == FMode::BP ? r.nQ : qFromDb(r.nQ), sr_);
            h->s1.set(std::max(30.0, r.nHp), qFromDb(1), sr_);
        }
        if (r.mLvl > 0) {
            h->em.start(sr_, lvl * r.mLvl, r.mDec * dc);
            h->s2.set(r.mBp, 0.8, sr_);
            h->s0.set(r.mBp, 0.8, sr_);
            h->s1.set(r.mHp, qFromDb(1), sr_);
        }
        h->clickV = r.click * lvl * 0.7 * atk;
        h->clickK = std::exp(std::log(1e-4 / std::max(1e-4, h->clickV)) / (sr_ * 0.008));
        if (r.click > 0) h->s2.set(2200, qFromDb(1), sr_);
        h->r = r;
        const double len = std::max({pitched ? r.bDec * dc : 0.0, r.nLvl > 0 ? r.nDec : 0.0, r.mLvl > 0 ? r.mDec * dc : 0.0});
        h->maxAge = long((len * 2.4 + 0.08 + 0.03 * r.bursts) * sr_);
    }
    void render(float* L, float* R, int nf) override {
        nf = std::min(nf, 8192);
        bool any = false;
        for (auto& h : h_) any |= h.active;
        if (!any && quiet_ > sr_ * 4) return;
        quiet_ = any ? 0 : quiet_ + nf;
        float* a = bus_[0].data();
        float* b = bus_[1].data();
        std::fill(a, a + nf, 0.f);
        std::fill(b, b + nf, 0.f);
        for (auto& h : h_) {
            if (!h.active) continue;
            const float pl = float(0.5 * (1 - h.r.pan)), pr = float(0.5 * (1 + h.r.pan));
            for (int i = 0; i < nf; ++i) {
                const float y = float(tick(h) * h.choke);
                h.choke *= h.chokeK;
                a[i] += y * pl * 1.4f;
                b[i] += y * pr * 1.4f;
            }
            if (h.age > h.maxAge || h.choke < 1e-4) h.active = false;
        }
        for (int i = 0; i < nf; ++i) {
            a[i] = flt_.run(a[i], FMode::LP);
            b[i] = flt2_.run(b[i], FMode::LP);
        }
        if (crush_ > 0.005) {
            const int hold = 1 + int(crush_ * 7);
            const float q = float(std::pow(2.0, 12 - crush_ * 6));
            for (int i = 0; i < nf; ++i) {
                if (cnt_++ % hold == 0) { hl_ = std::round(a[i] * q) / q; hr_ = std::round(b[i] * q) / q; }
                a[i] = hl_; b[i] = hr_;
            }
        }
        fx_.process(a, b, nf);
        const float g = float(out_);
        for (int i = 0; i < nf; ++i) { L[i] += a[i] * g; R[i] += b[i] * g; }
    }
    double tick(Hit& h) {
        const Rcp& r = h.r;
        const double dt = 1 / sr_, t = h.age++ * dt;
        double y = 0;
        if (r.bLvl > 0) {
            h.fc = r.f1 + (h.fc - r.f1) * h.fk;
            h.ph[0] = frac(h.ph[0] + h.fc * dt);
            double w = r.tri ? (h.ph[0] < 0.25 ? h.ph[0] * 4 : h.ph[0] < 0.75 ? 2 - h.ph[0] * 4 : h.ph[0] * 4 - 4) : std::sin(kTau * h.ph[0]);
            if (r.bRatio > 0) {
                h.ph[1] = frac(h.ph[1] + h.fc * r.bRatio * dt);
                w = (w + 0.6 * std::sin(kTau * h.ph[1])) / 1.6;
            }
            w *= h.eb.next();
            if (r.drive > 0) { const double kd = 1 + r.drive * 8; w = std::tanh(w * kd) / std::tanh(kd); }
            y += w;
        }
        if (r.nLvl > 0) {
            double x = h.rng.next();
            if (r.mLvl > 0 && r.bLvl <= 0) x = h.s2.run(float(x), r.nMode);
            else x = h.s0.run(float(x), r.nMode);
            if (r.nHp > 0) x = h.s1.run(float(x), FMode::HP);
            double e = h.en.next();
            if (r.bursts > 1) {
                const double pk = h.en.peak;
                double lvl = 0;
                for (int i = 0; i < r.bursts; ++i) {
                    const double o = i * (r.bursts == 3 ? 0.011 : 0.018);
                    if (t >= o) lvl = t < o + 0.001 ? pk : pk * std::exp(-(t - o - 0.001) / 0.003);
                }
                e = (r.bursts == 3 ? e * 0.7 * (t > 0.03 ? 1 : 0) : e * 0.5) + lvl;
            }
            if (r.rattle > 0) e *= 0.35 + 0.65 * std::fabs(std::sin(kPi * r.rattle * t * (1 - 0.3 * std::min(1.0, t))));
            y += x * e;
        }
        if (r.mLvl > 0) {
            const double* set = kMetalSets[r.mSet];
            double sum = 0;
            for (int i = 0; i < r.mCount; ++i) {
                const double d = (r.mCount == 2 ? (i == 0 ? 540.0 : 800.0) : set[i]) * r.mBase * dt;
                sum += h.sq[i].pulse(d, 0.5);
                h.sq[i].step(d);
            }
            y += h.s1.run(h.s0.run(float(sum * (r.mCount == 2 ? 0.35 : 0.18)), FMode::BP), FMode::HP) * h.em.next();
        }
        if (h.clickV > 1e-5) { y += h.s2.run(h.rng.next(), FMode::HP) * h.clickV; h.clickV *= h.clickK; }
        return y;
    }

private:
    std::array<Hit, 32> h_;
    Svf flt_, flt2_;
    int kit_ = 0;
    uint32_t cnt_ = 0, seed_ = 0;
    float hl_ = 0, hr_ = 0;
    double out_ = 0.85, crush_ = 0, quiet_ = 0;
    std::vector<float> bus_[2];
    FxRack fx_;
};

using J = nlohmann::ordered_json;

J knob(const char* id, const char* label, double mn, double mx, double init, const char* unit = "%", const char* hint = "", bool lg = false) {
    J j = {{"id", id}, {"label", label}, {"kind", "knob"}, {"min", mn}, {"max", mx}, {"init", init}, {"step", 1}, {"unit", unit}, {"log", lg}};
    if (*hint) j["hint"] = hint;
    return j;
}

J group(const char* id, const char* label, const char* accent, std::initializer_list<J> ps) {
    J a = J::array();
    for (const auto& p : ps) a.push_back(p);
    return {{"id", id}, {"label", label}, {"accent", accent}, {"params", a}};
}

}  // namespace

std::unique_ptr<Engine> makeMc303(const EngineSpec& s) { return std::make_unique<Mc303>(s); }

nlohmann::ordered_json mc303Spec() {
    J kits = J::array();
    for (const auto& k : kKits) {
        std::string n = k.id;
        for (auto& c : n) c = char(std::toupper(static_cast<unsigned char>(c)));
        kits.push_back(n);
    }
    J groups = J::array();
    groups.push_back(group("kit", "KIT", "#e8a24a", {
        {{"id", "kit"}, {"label", "KIT"}, {"kind", "sel"}, {"options", kits}, {"init", kits[0]}, {"hint", "Drum kit: the character of every hit (also Program Change 1-12 on the drum part)"}},
        knob("level", "LEVEL", 0, 100, 85), knob("tune", "TUNE", -12, 12, 0, "st", "Global pitch of the pitched drums"),
        knob("attack", "ATTACK", 0, 100, 50, "%", "Click / transient amount"), knob("decay", "DECAY", 0, 100, 50, "%", "Global decay scale"),
        knob("cutoff", "CUTOFF", 40, 20000, 20000, "Hz", "Low-pass on the whole kit", true), knob("reso", "RESO", 0, 100, 0)}));
    groups.push_back(group("kick", "KICK 35-36", "#e8685a", {knob("kickLevel", "LEVEL", 0, 100, 100), knob("kickTune", "TUNE", 0, 100, 50), knob("kickDecay", "DECAY", 0, 100, 50), knob("kickDrive", "DRIVE", 0, 100, 0)}));
    groups.push_back(group("snare", "SNARE 38 40", "#e8d168", {knob("snLevel", "LEVEL", 0, 100, 95), knob("snTune", "TUNE", 0, 100, 50), knob("snDecay", "DECAY", 0, 100, 50), knob("snTone", "TONE", 0, 100, 50), knob("snSnappy", "SNAPPY", 0, 100, 60)}));
    groups.push_back(group("clap", "CLAP 39 / RIM 37", "#d97ae0", {knob("cpLevel", "CLAP", 0, 100, 90), knob("cpDecay", "DECAY", 0, 100, 50), knob("rsLevel", "RIM", 0, 100, 80), knob("rsDecay", "RIM DEC", 0, 100, 50)}));
    groups.push_back(group("toms", "TOMS 41-50", "#6ea8ff", {knob("tmLevel", "LEVEL", 0, 100, 90), knob("tmTune", "TUNE", 0, 100, 50), knob("tmDecay", "DECAY", 0, 100, 50)}));
    groups.push_back(group("hats", "HATS 42 44 46", "#54e0c0", {knob("hhLevel", "LEVEL", 0, 100, 75), knob("hhTune", "TUNE", 0, 100, 50), knob("hhDecay", "CLOSED", 0, 100, 50), knob("ohDecay", "OPEN", 0, 100, 50)}));
    groups.push_back(group("cym", "CYMBALS 49-59", "#a6e05a", {knob("cyLevel", "LEVEL", 0, 100, 70), knob("cyTune", "TUNE", 0, 100, 50), knob("cyDecay", "DECAY", 0, 100, 50)}));
    groups.push_back(group("perc", "PERCUSSION 54-81", "#e0a0a0", {knob("pcLevel", "LEVEL", 0, 100, 80), knob("pcTune", "TUNE", 0, 100, 50), knob("pcDecay", "DECAY", 0, 100, 50)}));
    groups.push_back(group("fx", "FX", "#9a8ae8", {knob("fxDrive", "DRIVE", 0, 100, 0), knob("crush", "LO-FI", 0, 100, 0, "%", "Sample-rate / bit reduction on top of the kit's own"), knob("revMix", "REVERB", 0, 100, 10), knob("revSize", "SIZE", 0, 100, 40)}));
    J presets = J::array();
    for (size_t i = 0; i < kits.size(); ++i) presets.push_back({{"name", kits[i]}, {"group", "KITS"}, {"patch", {{"kit", kits[i]}}}});
    presets.push_back({{"name", "JUNGLE CRUNCH"}, {"group", "VARIATIONS"}, {"patch", {{"kit", "JUNGLE"}, {"crush", 35}, {"decay", 40}, {"kickDrive", 25}}}});
    presets.push_back({{"name", "DUB ROOM"}, {"group", "VARIATIONS"}, {"patch", {{"kit", "DUB"}, {"revMix", 45}, {"revSize", 70}, {"cutoff", 6000}}}});
    presets.push_back({{"name", "TIGHT 909"}, {"group", "VARIATIONS"}, {"patch", {{"kit", "TR909"}, {"decay", 35}, {"kickDrive", 20}, {"revMix", 0}}}});
    return {{"kind", "mc303"}, {"label", "MC-303 DRUMS"}, {"groups", groups}, {"presets", presets}};
}

}  // namespace maxdesk::synth
