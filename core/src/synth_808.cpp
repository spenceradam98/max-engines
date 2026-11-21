// Ported into the MAX plugins from the MAX firmware (maxfw/src/synth_808.cpp); the desktop renders in 256-frame chunks.
#define MAXPTFX_BUS 256
// TR-808: sixteen analogue-modelled 808 voices for the MAX firmware (not part of MaxSample). Every hit is a one-shot:
// bridged-T bass drum with its long boom, two-resonator snare with filtered snappy noise, toms and congas, rim shot,
// four-slap clap with its tail, six-oscillator metal for the hats and cymbal, the two-square cowbell, claves and
// maracas. The closed hat chokes the open hat; accent comes from the velocity.
#include "synth_engines.hpp"

namespace maxdesk::synth {

using namespace dsp;

namespace {

// The 808's six square oscillators (Hz).
constexpr double kMetal808[6] = {205.3, 304.4, 369.6, 522.7, 540.0, 800.0};
enum V8 { BD, SD, LT, MT, HT, LC, MC, HC, RS, CP, CH, OH, CY, CB, CL, MA, kV8 };
const char* const kIds8[kV8] = {"bd", "sd", "lt", "mt", "ht", "lc", "mc", "hc", "rs", "cp", "ch", "oh", "cy", "cb", "cl", "ma"};
// GM-style note map (C1 = 36 bass drum)
constexpr int kNotes8[kV8] = {36, 38, 41, 45, 48, 64, 63, 62, 37, 39, 42, 46, 49, 56, 75, 70};

int voice808(int n) {
    for (int i = 0; i < kV8; ++i)
        if (kNotes8[i] == n) return i;
    switch (n) {
        case 35: return BD;
        case 40: return SD;
        case 43: return LT;
        case 47: return MT;
        case 50: return HT;
        case 44: return CH;
        case 51: case 52: case 53: case 55: case 57: case 59: return CY;
        case 54: case 69: case 82: return MA;
        case 60: case 61: return HC;
        case 65: case 66: return LC;
        case 76: case 77: return CL;
        default: return (((n - 36) % kV8) + kV8) % kV8;
    }
}

/// Exponential decay from a fast linear attack (an RC discharge, the way the 808's VCAs fall).
struct Dec8 {
    long n = 0, att = 1, delay = 0;
    double peak = 0, v = 0, k = 0;
    void start(double sr, double pk, double decaySec, double attackSec = 0.0007, double delaySec = 0) {
        peak = pk;
        att = std::max(1L, long(attackSec * sr));
        k = std::exp(-1 / (std::max(0.004, decaySec) / 6.9 * sr));  // -60 dB after decaySec
        delay = long(delaySec * sr);
        n = 0;
        v = 0;
    }
    double next() {
        if (delay > 0) { --delay; return 0; }
        ++n;
        if (n <= att) v = peak * double(n) / double(att);
        else v *= k;
        return v;
    }
    bool done() const { return n > att && v < 1e-4; }
};

struct Hit8 {
    int voice = -1;
    bool active = false;
    long age = 0, maxAge = 0;
    double ph[6]{}, f[6]{};
    double f0 = 0, fBend = 0, bendK = 1;  // pitch drop: f = f0 * (1 + fBend), fBend *= bendK
    Dec8 e[3];
    Svf s[3];
    Osc sq[6];
    Rng rng{1};
    double choke = 1, chokeK = 1, drive = 1, driveN = 1, pk = 0, tone = 0.5;
};

class Tr808 : public Engine {
public:
    explicit Tr808(const EngineSpec& s) : Engine(s) {}
    void prepare(double sr) override {
        sr_ = sr;
        for (auto& b : bus_) b.assign(MAXPTFX_BUS, 0.f);
        fx_.prepare(sr, MAXPTFX_BUS);
        refresh(true);
    }
    void startNote(int note, float vel) override { hit(voice808(note), clampd(vel, 0.02, 1)); }
    void noteOff(int) override {}
    void allNotesOff() override {}
    void panic() override { for (auto& h : h_) h.active = false; fx_.clear(); }

protected:
    void update() override {
        FxSettings fx;
        fx.drive = n("fxDrive");
        fx.revMix = n("revMix");
        fx_.set(fx, bpm());
        out_ = clampd(n("level"), 0, 100) / 100;
    }
    double P(int v, const char* k) const {
        static thread_local std::string t;
        t = std::string(kIds8[v]) + k;
        return clampd(n(t.c_str()), 0, 100) / 100;
    }
    static double oct(double knob01, double span) { return std::pow(2.0, (knob01 - 0.5) * 2 * span); }

    void hit(int voice, double vel) {
        if (voice == CH)
            for (auto& o : h_)
                if (o.active && o.voice == OH) o.chokeK = std::exp(-1 / (0.006 * sr_));
        Hit8* h = nullptr;
        for (auto& x : h_)
            if (!x.active) { h = &x; break; }
        if (!h)
            for (auto& x : h_)
                if (!h || x.age > h->age) h = &x;
        *h = Hit8();
        h->voice = voice;
        h->active = true;
        h->rng = Rng(uint32_t(++seed_ * 7919 + 3));
        const double acc = vel >= 0.86 ? 1 + clampd(n("accent"), 0, 100) / 100 * 0.7 : 1;
        const double v = vel * acc;
        const double lv = P(voice, "Level");
        const double sr = sr_;
        double len = 0.3;
        auto bend = [&](double f0, double amount, double sec) {
            h->f0 = f0;
            h->fBend = amount;
            h->bendK = std::exp(-1 / (sec * sr));
        };
        switch (voice) {
            case BD: {
                // bridged-T: the 808's 56 Hz-ish body (TUNE moves it ±7 semitones), a short pitch bump at the attack,
                // the long boom on DECAY, TONE = the click, DRIVE = a modern overdriven 808
                const double f = 52 * oct(P(BD, "Tune"), 0.6);
                bend(f, 1.2, 0.012);
                len = 0.18 + P(BD, "Decay") * P(BD, "Decay") * 2.6;
                h->e[0].start(sr, lv * v, len, 0.0005);
                h->tone = P(BD, "Tone");
                h->e[1].start(sr, lv * v * (0.15 + h->tone * 0.6), 0.006, 0.0001);
                h->s[0].set(900 + h->tone * 3000, 0.7, sr);
                const double d = P(BD, "Drive");
                h->drive = 1 + d * d * 9;
                h->driveN = std::tanh(h->drive);
                break;
            }
            case SD: {
                // two bridged-T resonators (low and high head) plus noise through the TONE low-pass and a high-pass
                const double t = oct(P(SD, "Tune"), 0.5);
                h->f[0] = 238 * t;
                h->f[1] = 476 * t;
                bend(1, 0.18, 0.01);
                h->e[0].start(sr, lv * v * 0.55, 0.16);
                h->e[1].start(sr, lv * v * 0.35, 0.09);
                const double sn = P(SD, "Snappy");
                h->s[0].set(2500 + P(SD, "Tone") * 9000, 0.7, sr);
                h->s[1].set(1800, 0.7, sr);
                h->e[2].start(sr, lv * v * (0.15 + sn * 0.85), 0.12 + sn * 0.18);
                len = 0.32;
                break;
            }
            case LT: case MT: case HT: case LC: case MC: case HC: {
                static const double base[6] = {82, 116, 164, 168, 244, 360};
                const int i = voice - LT;
                const bool conga = voice >= LC;
                const double f = base[i] * oct(P(voice, "Tune"), 0.5);
                bend(f, conga ? 0.12 : 0.28, conga ? 0.02 : 0.06);
                const double dk = conga ? 0.5 : P(voice, "Decay");
                len = conga ? 0.16 + 0.12 * (2 - i % 3) / 2 : 0.18 + dk * 0.9;
                h->e[0].start(sr, lv * v, len);
                if (!conga) {  // the 808 toms carry a little pink-ish noise
                    h->s[0].set(f * 4, 0.8, sr);
                    h->e[1].start(sr, lv * v * 0.08, len * 0.6);
                }
                break;
            }
            case RS: {
                h->f[0] = 455;
                h->f[1] = 1667;
                h->s[0].set(2400, 0.9, sr);
                h->e[0].start(sr, lv * v * 1.5, 0.028, 0.0002);
                len = 0.05;
                break;
            }
            case CP: {
                // four short slaps 10 ms apart, then the reverberant tail (DECAY)
                h->s[0].set(1100, 1.6, sr);
                h->s[1].set(800, 0.7, sr);
                h->pk = lv * v * 1.4;
                const double tail = 0.12 + P(CP, "Decay") * 0.5;
                h->e[0].start(sr, h->pk * 0.55, tail, 0.002, 0.032);
                len = tail + 0.05;
                break;
            }
            case CH: case OH: case CY: {
                for (int i = 0; i < 6; ++i) h->f[i] = kMetal808[i];
                if (voice == CY) {
                    // the cymbal: the six squares through a low and a high band; TONE mixes them
                    h->tone = P(CY, "Tone");
                    h->s[0].set(3440, 1.2, sr);
                    h->s[1].set(7100, 1.0, sr);
                    h->s[2].set(5000, 0.7, sr);
                    len = 0.7 + P(CY, "Decay") * 2.3;
                    h->e[0].start(sr, lv * v * 0.9, len * 0.45);  // the low band falls first
                    h->e[1].start(sr, lv * v * 0.9, len);
                } else {
                    h->s[0].set(7100, 1.0, sr);
                    h->s[1].set(6500, 0.7, sr);
                    len = voice == CH ? 0.03 + P(CH, "Decay") * 0.12 : 0.2 + P(OH, "Decay") * 0.9;
                    h->e[0].start(sr, lv * v, len);
                }
                break;
            }
            case CB: {
                h->f[0] = 540 * oct(P(CB, "Tune"), 0.3);
                h->f[1] = 800 * oct(P(CB, "Tune"), 0.3);
                h->s[0].set(2640, 1.2, sr);
                len = 0.08 + P(CB, "Decay") * 0.5;
                h->e[0].start(sr, lv * v * 0.9, 0.02);    // the click of the strike
                h->e[1].start(sr, lv * v * 0.5, len);     // and the ring
                break;
            }
            case CL: {
                h->f[0] = 2500 * oct(P(CL, "Tune"), 0.3);
                h->e[0].start(sr, lv * v, 0.03, 0.0001);
                len = 0.05;
                break;
            }
            case MA: {
                h->s[0].set(5200, 0.7, sr);
                h->e[0].start(sr, lv * v * 0.8, 0.03 + P(MA, "Decay") * 0.08, 0.004);
                len = 0.15;
                break;
            }
            default: break;
        }
        h->maxAge = long((len + 0.3) * sr);
    }

    void render(float* L, float* R, int nf) override {
        nf = std::min(nf, MAXPTFX_BUS);
        bool any = false;
        for (auto& h : h_) any |= h.active;
        if (!any && quiet_ > sr_ * 4) return;
        quiet_ = any ? 0 : quiet_ + nf;
        float* l = bus_[0].data();
        float* r = bus_[1].data();
        std::fill(l, l + nf, 0.f);
        for (auto& h : h_) {
            if (!h.active) continue;
            for (int i = 0; i < nf; ++i) {
                l[i] += float(tick(h) * h.choke);
                h.choke *= h.chokeK;
            }
            if (h.age > h.maxAge || h.choke < 1e-4) h.active = false;
        }
        std::copy(l, l + nf, r);
        fx_.process(l, r, nf);
        const float g = float(out_);
        for (int i = 0; i < nf; ++i) { L[i] += l[i] * g; R[i] += r[i] * g; }
    }

    double metal(Hit8& h, double dt) {
        double sum = 0;
        for (int k = 0; k < 6; ++k) {
            const double d = h.f[k] * dt;
            sum += h.sq[k].pulse(d, 0.5);
            h.sq[k].step(d);
        }
        return sum * 0.16;
    }

    double tick(Hit8& h) {
        ++h.age;
        const double dt = 1 / sr_;
        switch (h.voice) {
            case BD: {
                const double f = h.f0 * (1 + h.fBend);
                h.fBend *= h.bendK;
                h.ph[0] = frac(h.ph[0] + f * dt);
                double body = std::sin(kTau * h.ph[0]) * h.e[0].next();
                if (h.drive > 1.01) body = std::tanh(body * h.drive) / h.driveN;
                const double click = h.s[0].run(float(h.rng.next()), FMode::BP) * h.e[1].next();
                return body + click;
            }
            case SD: {
                const double b = 1 + h.fBend;
                h.fBend *= h.bendK;
                h.ph[0] = frac(h.ph[0] + h.f[0] * b * dt);
                h.ph[1] = frac(h.ph[1] + h.f[1] * b * dt);
                const double body = std::sin(kTau * h.ph[0]) * h.e[0].next() + std::sin(kTau * h.ph[1]) * h.e[1].next();
                const double nz = h.s[1].run(h.s[0].run(float(h.rng.next()), FMode::LP), FMode::HP) * h.e[2].next();
                return body + nz;
            }
            case LT: case MT: case HT: case LC: case MC: case HC: {
                const double f = h.f0 * (1 + h.fBend);
                h.fBend *= h.bendK;
                h.ph[0] = frac(h.ph[0] + f * dt);
                double y = std::sin(kTau * h.ph[0]) * h.e[0].next();
                if (h.voice <= HT) y += h.s[0].run(float(h.rng.next()), FMode::BP) * h.e[1].next();
                return y;
            }
            case RS: {
                h.ph[0] = frac(h.ph[0] + h.f[0] * dt);
                h.ph[1] = frac(h.ph[1] + h.f[1] * dt);
                const double x = std::sin(kTau * h.ph[0]) * 0.6 + std::sin(kTau * h.ph[1]);
                return std::tanh(h.s[0].run(float(x), FMode::HP) * 2.0) * h.e[0].next();
            }
            case CP: {
                const double x = h.s[0].run(float(h.rng.next()), FMode::BP);
                const double t = double(h.age) * dt;
                double slap = 0;
                for (double o : {0.0, 0.0105, 0.021, 0.0315})
                    if (t >= o) slap = h.pk * std::exp(-(t - o) / 0.0028);
                return (x * slap + h.s[1].run(float(x), FMode::HP) * h.e[0].next()) * 1.5;
            }
            case CH: case OH: {
                const double m = metal(h, dt);
                return h.s[1].run(h.s[0].run(float(m), FMode::BP), FMode::HP) * h.e[0].next() * 7.0;
            }
            case CY: {
                const double m = metal(h, dt);
                const double lo = h.s[0].run(float(m), FMode::BP) * h.e[0].next() * (1.2 - h.tone);
                const double hi = h.s[2].run(h.s[1].run(float(m), FMode::BP), FMode::HP) * h.e[1].next() * (0.4 + h.tone);
                return (lo + hi) * 4.5;
            }
            case CB: {
                double sum = 0;
                for (int k = 0; k < 2; ++k) {
                    const double d = h.f[k] * dt;
                    sum += h.sq[k].pulse(d, 0.5);
                    h.sq[k].step(d);
                }
                return h.s[0].run(float(sum * 0.4), FMode::BP) * (h.e[0].next() + h.e[1].next()) * 1.4;
            }
            case CL: {
                h.ph[0] = frac(h.ph[0] + h.f[0] * dt);
                return std::sin(kTau * h.ph[0]) * h.e[0].next();
            }
            case MA: return h.s[0].run(float(h.rng.next()), FMode::HP) * h.e[0].next();
            default: return 0;
        }
    }

    std::array<Hit8, 24> h_;
    double out_ = 0.85, quiet_ = 0;
    uint32_t seed_ = 0;
    std::vector<float> bus_[2];
    FxRack fx_;
};
}  // namespace

std::unique_ptr<Engine> makeTr808(const EngineSpec& s) { return std::make_unique<Tr808>(s); }


nlohmann::ordered_json tr808Spec() {
    using J = nlohmann::ordered_json;
    struct V { const char* id; const char* label; std::vector<std::pair<const char*, int>> ps; };
    const std::vector<V> voices = {
        {"bd", "BASS DRUM 36", {{"Level", 90}, {"Tune", 45}, {"Tone", 40}, {"Decay", 55}, {"Drive", 0}}},
        {"sd", "SNARE 38", {{"Level", 80}, {"Tune", 50}, {"Tone", 50}, {"Snappy", 55}}},
        {"lt", "LOW TOM 41", {{"Level", 75}, {"Tune", 50}, {"Decay", 50}}},
        {"mt", "MID TOM 45", {{"Level", 75}, {"Tune", 50}, {"Decay", 50}}},
        {"ht", "HI TOM 48", {{"Level", 75}, {"Tune", 50}, {"Decay", 45}}},
        {"lc", "LOW CONGA 64", {{"Level", 70}, {"Tune", 50}}},
        {"mc", "MID CONGA 63", {{"Level", 70}, {"Tune", 50}}},
        {"hc", "HI CONGA 62", {{"Level", 70}, {"Tune", 50}}},
        {"rs", "RIM SHOT 37", {{"Level", 70}}},
        {"cp", "HAND CLAP 39", {{"Level", 75}, {"Decay", 45}}},
        {"ch", "CLOSED HAT 42", {{"Level", 70}, {"Decay", 30}}},
        {"oh", "OPEN HAT 46", {{"Level", 65}, {"Decay", 45}}},
        {"cy", "CYMBAL 49", {{"Level", 60}, {"Tone", 50}, {"Decay", 55}}},
        {"cb", "COWBELL 56", {{"Level", 65}, {"Tune", 50}, {"Decay", 35}}},
        {"cl", "CLAVES 75", {{"Level", 65}, {"Tune", 50}}},
        {"ma", "MARACAS 70", {{"Level", 60}, {"Decay", 40}}},
    };
    const char* accents[] = {"#e8685a", "#e8d168", "#6ea8ff", "#54e0c0", "#d97ae0", "#a6e05a", "#e8a24a", "#9a8ae8"};
    auto upper = [](std::string t) { for (auto& c : t) c = char(std::toupper(static_cast<unsigned char>(c))); return t; };
    J groups = J::array();
    int gi = 0;
    for (const auto& v : voices) {
        J ps = J::array();
        for (const auto& [suf, init] : v.ps)
            ps.push_back({{"id", std::string(v.id) + suf}, {"label", upper(suf)}, {"kind", "knob"}, {"min", 0}, {"max", 100}, {"init", init}, {"step", 1}, {"unit", "%"}});
        groups.push_back({{"id", v.id}, {"label", v.label}, {"accent", accents[gi++ % 8]}, {"params", ps}});
    }
    J master = J::array();
    master.push_back({{"id", "accent"}, {"label", "ACCENT"}, {"kind", "knob"}, {"min", 0}, {"max", 100}, {"init", 50}, {"step", 1}, {"unit", "%"}, {"hint", "Extra level on hits with velocity 110 and up"}});
    master.push_back({{"id", "fxDrive"}, {"label", "BUS DRIVE"}, {"kind", "knob"}, {"min", 0}, {"max", 100}, {"init", 0}, {"step", 1}, {"unit", "%"}});
    master.push_back({{"id", "revMix"}, {"label", "ROOM"}, {"kind", "knob"}, {"min", 0}, {"max", 100}, {"init", 0}, {"step", 1}, {"unit", "%"}});
    master.push_back({{"id", "level"}, {"label", "MASTER"}, {"kind", "knob"}, {"min", 0}, {"max", 100}, {"init", 85}, {"step", 1}, {"unit", "%"}, {"cc", 7}});
    groups.push_back({{"id", "master"}, {"label", "ACCENT \xC2\xB7 MASTER"}, {"accent", "#e8e8e8"}, {"params", master}});
    J presets = J::array();
    presets.push_back({{"name", "808 CLASSIC"}, {"group", "808"}, {"patch", J::object()}});
    return {{"kind", "tr808"}, {"label", "TR-808"}, {"groups", groups}, {"presets", presets}};
}

}  // namespace maxdesk::synth
