// DX7: six sine operators, the 32 algorithms with feedback, 4-rate / 4-level EGs on the log level scale, key level and
// rate scaling, velocity sensitivity, pitch EG and the LFO.
#include "synth_engines.hpp"

namespace maxdesk::synth {

using namespace dsp;

namespace {

struct Alg { int car, fb, into[6]; };  // bit masks of operator numbers (1..6)
const Alg kAlgs[32] = {
    {10, 6, {4, 0, 16, 32, 64, 0}},
    {10, 2, {4, 0, 16, 32, 64, 0}},
    {18, 6, {4, 8, 0, 32, 64, 0}},
    {18, 6, {4, 8, 0, 32, 64, 0}},
    {42, 6, {4, 0, 16, 0, 64, 0}},
    {42, 6, {4, 0, 16, 0, 64, 0}},
    {10, 6, {4, 0, 48, 0, 64, 0}},
    {10, 4, {4, 0, 48, 0, 64, 0}},
    {10, 2, {4, 0, 48, 0, 64, 0}},
    {18, 3, {4, 8, 0, 96, 0, 0}},
    {18, 6, {4, 8, 0, 96, 0, 0}},
    {10, 2, {4, 0, 112, 0, 0, 0}},
    {10, 6, {4, 0, 112, 0, 0, 0}},
    {10, 6, {4, 0, 16, 96, 0, 0}},
    {10, 2, {4, 0, 16, 96, 0, 0}},
    {2, 6, {44, 0, 16, 0, 64, 0}},
    {2, 2, {44, 0, 16, 0, 64, 0}},
    {2, 3, {28, 0, 0, 32, 64, 0}},
    {50, 6, {4, 8, 0, 64, 64, 0}},
    {22, 3, {8, 8, 0, 96, 0, 0}},
    {54, 3, {8, 8, 0, 64, 64, 0}},
    {58, 6, {4, 0, 64, 64, 64, 0}},
    {54, 6, {0, 8, 0, 64, 64, 0}},
    {62, 6, {0, 0, 64, 64, 64, 0}},
    {62, 6, {0, 0, 0, 64, 64, 0}},
    {22, 6, {0, 8, 0, 96, 0, 0}},
    {22, 3, {0, 8, 0, 96, 0, 0}},
    {74, 5, {4, 0, 16, 32, 0, 0}},
    {46, 6, {0, 0, 16, 0, 64, 0}},
    {78, 5, {0, 0, 16, 32, 0, 0}},
    {62, 6, {0, 0, 0, 0, 64, 0}},
    {126, 6, {0, 0, 0, 0, 0, 0}},
};
const char* const kCurves[] = {"-LIN", "-EXP", "+EXP", "+LIN"};
const char* const kLfoWaves[] = {"TRIANGLE", "SAW DOWN", "SAW UP", "SQUARE", "SINE", "S/HOLD"};
constexpr int kTab = 4096;
constexpr double kMod = 6.5;

const float* sinTab() {
    static const std::vector<float> t = [] {
        std::vector<float> v(kTab + 1);
        for (int i = 0; i <= kTab; ++i) v[size_t(i)] = float(std::sin(double(i) / kTab * kTau));
        return v;
    }();
    return t.data();
}
inline float sinc(const float* S, double ph) {
    const double x = (ph - std::floor(ph)) * kTab;
    const int i = int(x);
    return S[i] + (S[i + 1] - S[i]) * float(x - i);
}
inline double lvl(double l) { return l <= 0 ? 0 : std::pow(2.0, (l - 99) / 8); }
inline double rateSpeed(double r) { return 0.28 * std::pow(2.0, r * 0.168); }
int indexOf(const std::string& s, const char* const* list, int n) {
    for (int i = 0; i < n; ++i)
        if (s == list[i]) return i;
    return 0;
}

struct OpCfg { bool on; double r[4], l[4], ol, fc, ff, det, kvs, ams, rs, bp, ld, rd; int mode, lc, rc; };
struct OpState { double ph = 0, lev = 0, target = 0, rateBoost = 0, freq = 0, detune = 1; int stage = 0; };
struct Voice {
    OpState op[6];
    float out[7]{};
    float fb[2]{};
    int note = 60, stage = 0;
    double vel = 100, baseHz = 440, pitchLev = 50, pf = 1, gMul = 1, kill = 0;
    uint64_t age = 0;
    bool held = false, killing = false, dead = true;
};

class Dx7 : public Engine {
public:
    explicit Dx7(const EngineSpec& s) : Engine(s) {}
    void prepare(double sr) override { sr_ = sr; sinTab(); for (auto& v : v_) v.dead = true; refresh(true); }
    void startNote(int note, float vel) override {
        const double velo = clampd(vel, 0, 1) * 127;
        if (mode_ == VoiceMode::Glide) {
            Voice* h = nullptr;
            for (auto& x : v_)
                if (!x.dead && !x.killing && x.held && (!h || x.age > h->age)) h = &x;
            if (h && h->note != note) {
                const double from = h->baseHz;
                h->note = note;
                h->age = ++clock_;
                setPitch(*h, note);
                h->gMul *= from / h->baseHz;
                return;
            }
        }
        const int cap = mode_ == VoiceMode::Poly ? maxV_ : 1;
        int live = 0;
        for (auto& x : v_) {
            if (x.dead || x.killing) continue;
            if (mode_ == VoiceMode::Poly && x.note == note) steal(x);
            else ++live;
        }
        while (live >= cap) {
            Voice* o = nullptr;
            for (auto& x : v_)
                if (!x.dead && !x.killing && (!o || x.age < o->age)) o = &x;
            if (!o) break;
            steal(*o);
            --live;
        }
        Voice* v = nullptr;
        for (auto& x : v_)
            if (x.dead) { v = &x; break; }
        if (!v) {
            for (auto& x : v_)
                if (x.killing && (!v || x.kill < v->kill)) v = &x;
            if (!v) v = &v_[0];
        }
        const auto keepPh = *v;
        *v = Voice();
        if (!oks_)
            for (int i = 0; i < 6; ++i) v->op[i].ph = keepPh.op[i].ph;
        v->note = note; v->vel = velo; v->age = ++clock_; v->held = true; v->dead = false;
        v->pitchLev = pl_[3];
        setPitch(*v, note);
        const int key = note + trnsp_ - 24;
        for (int i = 0; i < 6; ++i) {
            const auto& o = ops_[i];
            auto& st = v->op[i];
            const double d = key - (o.bp + 21), grp = std::fabs(d) / 3;
            const double depth = d < 0 ? o.ld : o.rd;
            const int curve = d < 0 ? o.lc : o.rc;
            double scale = 0;
            if (depth > 0 && grp > 0) {
                const double amt = curve == 0 || curve == 3 ? depth * grp / 45 * 1.5 : depth * (std::pow(2.0, grp / 4) - 1) / 18;
                scale = (curve <= 1 ? -1 : 1) * std::min(99.0, amt);
            }
            st.target = clampd(o.ol + scale - o.kvs * (1 - velo / 127) * 6, 0, 99);
            st.rateBoost = o.rs * std::max(0, key - 21) / 24.0;
            st.detune = o.mode ? 1 : std::pow(2.0, (o.det - 7) * 0.8 / 1200);
        }
        if (lfks_) { lfoPh_ = 0; lfoAge_ = 0; }
    }
    void noteOff(int note) override {
        for (auto& v : v_)
            if (!v.dead && v.note == note && v.held && !v.killing) {
                v.held = false;
                for (auto& o : v.op) o.stage = 3;
                v.stage = 3;
            }
    }
    void allNotesOff() override {
        for (auto& v : v_)
            if (!v.dead && v.held) { v.held = false; for (auto& o : v.op) o.stage = 3; v.stage = 3; }
    }
    void panic() override { for (auto& v : v_) v.dead = true; }

protected:
    void update() override {
        const int a = std::clamp(int(std::lround(n("alg"))) - 1, 0, 31);
        alg_ = kAlgs[a];
        for (int k = 0; k < 6; ++k) {
            auto id = [k](const char* f) { static thread_local std::string t; t = "o" + std::to_string(k + 1) + f; return t.c_str(); };
            auto& o = ops_[k];
            o.on = b(id("on"));
            for (int j = 0; j < 4; ++j) { o.r[j] = n(id(("r" + std::to_string(j + 1)).c_str())); o.l[j] = n(id(("l" + std::to_string(j + 1)).c_str())); }
            o.ol = n(id("ol")); o.mode = s(id("mode")) == "FIXED" ? 1 : 0; o.fc = n(id("fc")); o.ff = n(id("ff")); o.det = n(id("det"));
            o.kvs = n(id("kvs")); o.ams = n(id("ams")); o.rs = n(id("rs")); o.bp = n(id("bp")); o.ld = n(id("ld")); o.rd = n(id("rd"));
            o.lc = indexOf(s(id("lc")), kCurves, 4); o.rc = indexOf(s(id("rc")), kCurves, 4);
        }
        static const double pms[8] = {0, 0.082, 0.16, 0.3, 0.5, 0.79, 1.26, 2};
        const int fb = int(n("fb"));
        fbAmt_ = fb ? kPi * std::pow(2.0, fb - 7) * 0.5 : 0;
        oks_ = b("oks");
        trnsp_ = int(n("trnsp"));
        if (trnsp_ == 0 && spec_.index("trnsp") < 0) trnsp_ = 24;
        for (int j = 0; j < 4; ++j) { pr_[j] = n(("pr" + std::to_string(j + 1)).c_str()); pl_[j] = n(("pl" + std::to_string(j + 1)).c_str()); }
        lfHz_ = 0.062 * std::pow(2.0, n("lfs") * 0.1);
        lfd_ = n("lfd") / 99 * 4;
        lfw_ = indexOf(s("lfw"), kLfoWaves, 6);
        lfks_ = b("lfks");
        pmd_ = n("lpmd") / 99 * pms[std::clamp(int(n("lpms")), 0, 7)] * 12;
        amd_ = n("lamd") / 99;
        gain_ = clampd(n("level") / 100, 0, 1) * 1.2;
        const auto& vm = s("voiceMode");
        mode_ = vm.empty() ? VoiceMode::Poly : voiceModeFrom(vm);
        maxV_ = std::clamp(int(std::lround(n("poly") > 0 ? n("poly") : 16)), 1, 16);
        glideTau_ = std::max(0.01, clampd(n("glide"), 0, 100) / 100) / 3;
        for (auto& v : v_)
            if (!v.dead) setPitch(v, v.note);
    }
    void setPitch(Voice& v, int note) {
        const int key = note + trnsp_ - 24;
        v.baseHz = mtof(key);
        for (int i = 0; i < 6; ++i) {
            const auto& o = ops_[i];
            v.op[i].freq = o.mode ? std::pow(10.0, int(o.fc) & 3) * std::exp(std::log(10.0) * o.ff / 100) : v.baseHz * (o.fc == 0 ? 0.5 : o.fc) * (1 + o.ff / 100);
        }
    }
    void steal(Voice& v) { if (!v.killing) { v.killing = true; v.kill = 1; v.held = false; } }
    static void egStep(double& cur, int& stage, const double* r, const double* l, double boost, double dt) {
        const double target = l[stage];
        const double spd = rateSpeed(std::min(99.0, r[stage] + boost)) * dt * (target > cur ? 6 : 1);
        if (std::fabs(target - cur) <= spd) { cur = target; if (stage < 2) ++stage; return; }
        cur += target > cur ? spd : -spd;
    }
    void render(float* L, float* R, int nf) override {
        const float* S = sinTab();
        const double dt = 1 / sr_;
        const double bendM = cents(bend() * 100);
        int ncar = 0;
        for (int k = 1; k <= 6; ++k) ncar += (alg_.car >> k) & 1;
        const float carNorm = float(1 / std::sqrt(std::max(1, ncar)));
        bool any = false;
        for (auto& v : v_) any |= !v.dead;
        if (!any) return;
        for (int i = 0; i < nf; ++i) {
            if ((i & 15) == 0) {
                lfoAge_ += 16 * dt;
                const double delayed = clampd((lfoAge_ - lfd_) / 0.3, 0, 1);
                const double prev = lfoPh_;
                lfoPh_ = frac(lfoPh_ + lfHz_ * 16 * dt);
                const double p = lfoPh_;
                double w;
                switch (lfw_) {
                    case 1: w = 1 - 2 * p; break;
                    case 2: w = 2 * p - 1; break;
                    case 3: w = p < 0.5 ? 1 : -1; break;
                    case 4: w = std::sin(p * kTau); break;
                    case 5: if (lfoPh_ < prev) lfoSh_ = rng_.next(); w = lfoSh_; break;
                    default: w = p < 0.5 ? 4 * p - 1 : 3 - 4 * p;
                }
                lfoVal_ = w * delayed;
            }
            const double pitchMod = std::pow(2.0, lfoVal_ * pmd_ / 12) * bendM;
            const double ampLfo = (1 - lfoVal_) * 0.5 * amd_;
            double mix = 0;
            for (auto& vc : v_) {
                if (vc.dead) continue;
                if ((i & 15) == 0) {
                    egStep(vc.pitchLev, vc.stage, pr_, pl_, 0, 16 * dt);
                    if (vc.gMul != 1) { vc.gMul = 1 + (vc.gMul - 1) * std::exp(-16 * dt / std::max(0.004, glideTau_)); if (std::fabs(vc.gMul - 1) < 1e-4) vc.gMul = 1; }
                    vc.pf = std::pow(2.0, (vc.pitchLev - 50) / 50 * 4) * pitchMod * vc.gMul;
                }
                bool alive = false;
                for (int k = 6; k >= 1; --k) {
                    const auto& o = ops_[k - 1];
                    auto& st = vc.op[k - 1];
                    if ((i & 15) == 0) egStep(st.lev, st.stage, o.r, o.l, st.rateBoost, 16 * dt);
                    if (!o.on) { vc.out[k] = 0; continue; }
                    double amp = lvl(st.lev <= 0.5 ? 0 : st.lev + st.target - 99);
                    if (o.ams) amp *= 1 - ampLfo * o.ams / 3;
                    if (((alg_.car >> k) & 1) && (vc.held || st.lev > 0.5)) alive = true;
                    double pm = 0;
                    const int m = alg_.into[k - 1];
                    for (int j = 1; j <= 6; ++j)
                        if ((m >> j) & 1) pm += vc.out[j];
                    if (k == alg_.fb && fbAmt_) pm += (vc.fb[0] + vc.fb[1]) * 0.5 * fbAmt_;
                    const double f = o.mode ? st.freq : st.freq * vc.pf * st.detune;
                    st.ph += f * dt;
                    if (st.ph > 1e6) st.ph -= std::floor(st.ph);
                    const float y = sinc(S, st.ph + pm * kMod / kTau) * float(amp);
                    if (k == alg_.fb) { vc.fb[1] = vc.fb[0]; vc.fb[0] = y; }
                    vc.out[k] = y;
                }
                double sum = 0;
                for (int k = 1; k <= 6; ++k)
                    if ((alg_.car >> k) & 1) sum += vc.out[k];
                double kg = 1;
                if (vc.killing) { vc.kill = std::max(0.0, vc.kill - dt / 0.005); kg = vc.kill; if (kg <= 0) vc.dead = true; }
                mix += sum * carNorm * kg;
                if (!alive && !vc.held) vc.dead = true;
            }
            const float y = float(std::tanh(mix * 0.45 * gain_));
            L[i] += y;
            R[i] += y;
        }
    }

private:
    std::array<Voice, 20> v_;
    OpCfg ops_[6]{};
    Alg alg_ = kAlgs[0];
    double fbAmt_ = 0, pr_[4]{99, 99, 99, 99}, pl_[4]{50, 50, 50, 50}, lfHz_ = 1, lfd_ = 0, pmd_ = 0, amd_ = 0, gain_ = 1, glideTau_ = 0.03;
    double lfoPh_ = 0, lfoAge_ = 0, lfoVal_ = 0;
    float lfoSh_ = 0;
    int lfw_ = 0, trnsp_ = 24, maxV_ = 16;
    bool oks_ = true, lfks_ = true;
    VoiceMode mode_ = VoiceMode::Poly;
    uint64_t clock_ = 0;
    Rng rng_{99};
};

}  // namespace

std::unique_ptr<Engine> makeDx7(const EngineSpec& s) { return std::make_unique<Dx7>(s); }

}  // namespace maxdesk::synth
