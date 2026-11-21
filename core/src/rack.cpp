#include "maxdesk/rack.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace maxdesk::synth {

namespace {

float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }

struct Cands { Macro m; std::vector<const char*> ids; };
const std::vector<Cands>& candidates() {
    static const std::vector<Cands> c = {
        {Macro::Cutoff, {"cutoff", "fltCut", "f1Cut"}},
        {Macro::Reso, {"reso", "fltRes"}},
        {Macro::Attack, {"aA", "ampA", "pA", "attack", "bdAttack"}},
        {Macro::Decay, {"aD", "ampD", "decay", "pD", "bdDecay"}},
        {Macro::Release, {"aR", "ampR", "release", "pR", "aEnv"}},
        {Macro::Glide, {"glide", "glideTime"}},
        {Macro::ModSpeed, {"modSpeed", "lfoRate", "lfo1Rate", "l1Rate", "vibRate", "lfo2Rate"}},
        {Macro::Pitch, {"tune", "transpose", "pCoarse", "o1Tune", "fine"}},
    };
    return c;
}
const std::array<std::vector<const char*>, 3>& modCands() {
    static const std::array<std::vector<const char*>, 3> c = {{
        {"lfoPitch", "lfo1Pitch", "vibDepth", "l1Pitch", "lfo2Pitch"},
        {"lfoCut", "lfo1Cut", "lfo2Cut", "l1Cut"},
        {"lfoAmp", "lfoTim", "lfo1Amp", "lfo1PW", "l1Amp"},
    }};
    return c;
}

const IfxInfo kIfx[kIfxCount] = {
    {"FILTER", fx::Vcf, "cutoff"},       {"DRIVE", fx::ADrive, "drive"}, {"TAPE", fx::Tape, "speed"},
    {"CHORUS", fx::Juno, "depth"},       {"BBD", fx::Bbd, "feedback"},   {"SPACE ECHO", fx::Echo, "intensity"}};

const char* const kDivNames[kArpDivs] = {"1/4", "1/8", "1/16", "1/32", "1/64"};
constexpr double kDivBeats[kArpDivs] = {1.0, 0.5, 0.25, 0.125, 0.0625};

struct Spin {
    std::atomic_flag f = ATOMIC_FLAG_INIT;
    void lock() { while (f.test_and_set(std::memory_order_acquire)) {} }
    void unlock() { f.clear(std::memory_order_release); }
};

struct AtomicF {
    std::atomic<float> v{0};
    AtomicF() = default;
    AtomicF(float x) : v(x) {}
};

}  // namespace

const char* macroName(Macro m) {
    static const char* n[] = {"CUTOFF", "RESONANCE", "ATTACK", "DECAY", "RELEASE", "GLIDE", "MOD SPEED", "MOD AMOUNT", "PITCH"};
    return n[int(m)];
}
const char* cornerTargetName(CornerTarget t) {
    static const char* n[] = {"—", "CUTOFF", "RESONANCE", "PITCH", "MOD AMOUNT", "MOD SPEED", "IFX AMOUNT", "IFX PARAM", "LO-FI", "MFX SEND", "PAN"};
    return n[int(t)];
}
const char* mfxFxName(MfxFx f) {
    static const char* n[] = {"—", "RESO FILTER", "TAPE STOP", "LO-FI", "REVERB / DELAY"};
    return n[int(f)];
}
const char* arpDivName(int i) { return kDivNames[std::clamp(i, 0, kArpDivs - 1)]; }
const IfxInfo& ifxInfo(int i) { return kIfx[std::clamp(i, 0, kIfxCount - 1)]; }

int macroParam(const EngineSpec& e, Macro m, ModTarget t) {
    if (m == Macro::ModAmount) {
        for (const char* id : modCands()[size_t(t)])
            if (int i = e.index(id); i >= 0) return i;
        return -1;
    }
    for (const auto& c : candidates())
        if (c.m == m)
            for (const char* id : c.ids)
                if (int i = e.index(id); i >= 0 && e.params[size_t(i)].kind != 's' && e.params[size_t(i)].kind != 'w') return i;
    return -1;
}

CornerMap::CornerMap() {
    // A: clean / base filter, B: modulated IFX, C: lo-fi / drive, D: reverb send / space sweep
    slots[0][0] = {CornerTarget::Cutoff, 0.35f};
    slots[1][0] = {CornerTarget::IfxAmount, 0.8f};
    slots[1][1] = {CornerTarget::IfxParam, 0.6f};
    slots[2][0] = {CornerTarget::LoFi, 0.8f};
    slots[2][1] = {CornerTarget::Cutoff, -0.2f};
    slots[3][0] = {CornerTarget::MfxSend, 0.8f};
    slots[3][1] = {CornerTarget::ModSpeed, 0.3f};
}

std::array<float, 4> cornerWeights(float x, float y) {
    x = clamp01(x);
    y = clamp01(y);
    return {(1 - x) * y, x * y, (1 - x) * (1 - y), x * (1 - y)};
}

// ---------------------------------------------------------------------------------------------------------------
struct Rack::Impl {
    struct Ev { int part, note; float vel; };   // vel < 0: note off, note < 0 && vel < 0: all off
    struct Part {
        std::shared_ptr<Engine> eng;           // atomic_load / atomic_store
        std::string kind;
        Patch patch;                           // message-thread mirror
        std::array<float, size_t(Macro::kCount)> macro{};
        ModTarget modTarget = ModTarget::Pitch;
        std::atomic<float> volume{0.8f}, pan{0}, ifxAmt{0}, ifxParam{0.5f}, mfxSend{0}, lofi{0};
        std::atomic<bool> mute{false};
        std::atomic<int> ifx{-1};
        std::unique_ptr<fx::ChannelStrip> strip;
        fx::StripConfig cfg;
        std::atomic<bool> stripReady{false};
        float lastIfxParam = -1;
        // touch offsets published by the audio thread
        std::atomic<float> offIfxParam{0}, offIfxAmt{0}, offLofi{0}, offSend{0}, offPan{0};
        std::array<float, size_t(Macro::kCount)> applied{};
        std::array<bool, 128> held{};
        std::vector<float> L, R;
        float gain = 0, peakAcc = 0;
        std::atomic<float> peak{0};
        std::atomic<bool> sounding{false};
        int lastNote = -1;
        double crushPh = 0;
        float crushHoldL = 0, crushHoldR = 0;
    };
    std::array<Part, kParts> parts;
    double sr = 48000, bpm = 120;
    std::atomic<double> bpmA{120}, beatReq{-1};

    // notes
    std::array<Ev, 2048> ring;
    std::atomic<unsigned> head{0}, tail{0};
    Spin prod;
    void push(const Ev& e) {
        prod.lock();
        const unsigned t = tail.load(std::memory_order_relaxed);
        if (t - head.load(std::memory_order_acquire) < ring.size()) { ring[t % ring.size()] = e; tail.store(t + 1, std::memory_order_release); }
        prod.unlock();
    }

    // touchpad (raw, written by any thread)
    std::atomic<float> tx{0.5f}, ty{0.5f};
    std::atomic<bool> tdown{false};
    std::atomic<int> tmode{0};
    CornerMap map;
    Spin mapLock;
    std::atomic<int> arpDivReq{-1};
    // audio-thread touch state
    TouchState ts;
    int prevMode = 0;
    bool prevTouch = false;
    mutable Spin tsLock;
    TouchState tsPub;
    std::array<float, size_t(CornerTarget::kCount)> off{};
    std::array<float, size_t(MfxFx::kCount)> mfxAmt{};
    std::array<AtomicF, size_t(MfxFx::kCount)> mfxPub;
    int touchPartAudio = 0;
    // arp
    double beat = 0;
    bool arpOn = false;
    int arpPart = 0;
    std::vector<int> arpNotes;
    double arpNextBeat = 0, arpOffBeat = -1;
    std::array<int, 16> arpHeld{};
    int nArpHeld = 0;

    // buses
    std::vector<float> mixL, mixR, sendL, sendR, tmpL, tmpR;
    std::unique_ptr<fx::ChannelStrip> sendStrip, masterStrip;
    fx::StripConfig masterCfg;
    std::array<float, size_t(MfxFx::kCount)> mfxApplied{};
    std::vector<std::shared_ptr<Engine>> graveyard;
    double graveTime = 0;
    double crushMasterPh = 0; float crushHL = 0, crushHR = 0;
};

Rack::Rack() : d_(new Impl) {
    for (auto& p : d_->parts) p.macro.fill(0.5f);
}
Rack::~Rack() = default;

void Rack::prepare(double sr) {
    auto& d = *d_;
    d.sr = sr;
    const int maxN = 8192;
    for (auto& p : d.parts) { p.L.assign(maxN, 0.f); p.R.assign(maxN, 0.f); }
    for (auto* v : {&d.mixL, &d.mixR, &d.sendL, &d.sendR, &d.tmpL, &d.tmpR}) v->assign(maxN, 0.f);
    d.sendStrip = std::make_unique<fx::ChannelStrip>();
    d.sendStrip->prepare(sr);
    fx::StripConfig c;
    c.blocks[fx::Echo].on = true;
    c.blocks[fx::Echo].set(fx::Echo, "dry", 0);
    d.sendStrip->setConfig(c, d.bpm);
    d.masterStrip = std::make_unique<fx::ChannelStrip>();
    d.masterStrip->prepare(sr);
    d.masterCfg = fx::StripConfig();
    d.masterStrip->setConfig(d.masterCfg, d.bpm);
    for (auto& p : d.parts) {
        if (auto e = std::atomic_load(&p.eng)) e->prepare(sr);
        if (p.strip) { p.stripReady.store(false); p.strip->prepare(sr); p.strip->setConfig(p.cfg, d.bpm); p.stripReady.store(p.ifx.load() >= 0); }
    }
}

void Rack::assignDefaults() {
    static const char* k[kParts] = {"maxsynth", "jp8000", "subbass", "retro", "prophecy", "proteus", "dx7", "microkorg",
                                    "monologue", "rd9", "td3", "pd", "wavetable", "strings", "vocal", "ps2"};
    for (int i = 0; i < kParts; ++i)
        if (d_->parts[size_t(i)].kind.empty()) setEngine(i, k[i]);
}

static void syncMacros(Rack::Impl::Part& p, const EngineSpec& spec) {
    for (int m = 0; m < int(Macro::kCount); ++m) {
        const int i = macroParam(spec, Macro(m), p.modTarget);
        if (i >= 0) p.macro[size_t(m)] = float(toNorm(spec.params[size_t(i)], p.patch[size_t(i)]));
        p.applied[size_t(m)] = p.macro[size_t(m)];
    }
}

void Rack::setEngine(int part, const std::string& kind) {
    auto& d = *d_;
    auto& p = d.parts[size_t(std::clamp(part, 0, kParts - 1))];
    const EngineSpec& spec = engineOrDefault(kind);
    auto e = make(spec.kind);
    p.kind = spec.kind;
    p.patch = defaults(spec);
    e->setPatch(p.patch);
    e->setBpm(d.bpm);
    e->prepare(d.sr);
    syncMacros(p, spec);
    d.graveyard.push_back(std::atomic_exchange(&p.eng, std::shared_ptr<Engine>(std::move(e))));
}
const std::string& Rack::kind(int part) const { return d_->parts[size_t(std::clamp(part, 0, kParts - 1))].kind; }

void Rack::setPatch(int part, const Patch& pt) {
    auto& p = d_->parts[size_t(std::clamp(part, 0, kParts - 1))];
    auto e = std::atomic_load(&p.eng);
    if (!e || pt.size() != p.patch.size()) return;
    p.patch = pt;
    e->setPatch(pt);
    syncMacros(p, e->spec());
}
Patch Rack::patch(int part) const { return d_->parts[size_t(std::clamp(part, 0, kParts - 1))].patch; }
void Rack::setParam(int part, int index, double v) {
    auto& p = d_->parts[size_t(std::clamp(part, 0, kParts - 1))];
    auto e = std::atomic_load(&p.eng);
    if (!e || index < 0 || index >= int(p.patch.size())) return;
    p.patch[size_t(index)] = v;
    e->setParam(index, v);
    for (int m = 0; m < int(Macro::kCount); ++m)
        if (macroParam(e->spec(), Macro(m), p.modTarget) == index) { p.macro[size_t(m)] = float(toNorm(e->spec().params[size_t(index)], v)); p.applied[size_t(m)] = p.macro[size_t(m)]; }
}
double Rack::param(int part, int index) const {
    const auto& p = d_->parts[size_t(std::clamp(part, 0, kParts - 1))];
    return index >= 0 && index < int(p.patch.size()) ? p.patch[size_t(index)] : 0.0;
}

#define PART(p) d_->parts[size_t(std::clamp(p, 0, kParts - 1))]
void Rack::setVolume(int part, float v) { PART(part).volume.store(clamp01(v)); }
void Rack::setPan(int part, float v) { PART(part).pan.store(clampf(v, -1, 1)); }
void Rack::setMute(int part, bool m) { PART(part).mute.store(m); }
void Rack::setIfxAmount(int part, float v) { PART(part).ifxAmt.store(clamp01(v)); }
void Rack::setMfxSend(int part, float v) { PART(part).mfxSend.store(clamp01(v)); }
void Rack::setLoFi(int part, float v) { PART(part).lofi.store(clamp01(v)); }
float Rack::volume(int part) const { return PART(part).volume.load(); }
float Rack::pan(int part) const { return PART(part).pan.load(); }
bool Rack::mute(int part) const { return PART(part).mute.load(); }
int Rack::ifx(int part) const { return PART(part).ifx.load(); }
float Rack::ifxAmount(int part) const { return PART(part).ifxAmt.load(); }
float Rack::ifxParam(int part) const { return PART(part).ifxParam.load(); }
float Rack::mfxSend(int part) const { return PART(part).mfxSend.load(); }
float Rack::lofi(int part) const { return PART(part).lofi.load(); }
ModTarget Rack::modTarget(int part) const { return PART(part).modTarget; }

static void applyIfxParam(Rack::Impl::Part& p, double bpm) {
    const int i = p.ifx.load();
    if (i < 0 || !p.strip) return;
    const IfxInfo& f = ifxInfo(i);
    const auto& spec = fx::spec(f.block);
    const int pi = spec.index(f.param);
    if (pi < 0) return;
    const auto& ps = spec.params[size_t(pi)];
    const float n = clamp01(p.ifxParam.load() + p.offIfxParam.load());
    const float v = ps.log && ps.min > 0 ? ps.min * std::pow(ps.max / ps.min, n) : ps.min + n * (ps.max - ps.min);
    p.cfg.blocks[size_t(f.block)].set(f.block, f.param, v);
    p.strip->setConfig(p.cfg, bpm);
    p.lastIfxParam = n;
}

void Rack::setIfx(int part, int ifx) {
    auto& d = *d_;
    auto& p = PART(part);
    ifx = ifx < 0 || ifx >= kIfxCount ? -1 : ifx;
    p.stripReady.store(false);
    p.ifx.store(ifx);
    if (ifx < 0) return;
    if (!p.strip) { p.strip = std::make_unique<fx::ChannelStrip>(); p.strip->prepare(d.sr); }
    p.cfg = fx::StripConfig();
    const IfxInfo& f = ifxInfo(ifx);
    p.cfg.blocks[size_t(f.block)].on = true;
    // 100 % wet inside the block: the part's IFX AMOUNT is the dry/wet
    if (f.block == fx::Juno || f.block == fx::Bbd) p.cfg.blocks[size_t(f.block)].set(f.block, "mix", 100);
    if (f.block == fx::Echo) p.cfg.blocks[size_t(f.block)].set(f.block, "dry", 0);
    p.strip->reset();
    p.lastIfxParam = -1;
    applyIfxParam(p, d.bpm);
    p.stripReady.store(true);
}
void Rack::setIfxParam(int part, float norm) {
    auto& p = PART(part);
    p.ifxParam.store(clamp01(norm));
}
void Rack::setModTarget(int part, ModTarget t) {
    auto& p = PART(part);
    p.modTarget = t;
    if (auto e = std::atomic_load(&p.eng)) syncMacros(p, e->spec());
}

void Rack::setMacro(int part, Macro m, float norm) {
    auto& p = PART(part);
    auto e = std::atomic_load(&p.eng);
    p.macro[size_t(m)] = clamp01(norm);
    if (!e) return;
    const int i = macroParam(e->spec(), m, p.modTarget);
    if (i < 0) return;
    p.applied[size_t(m)] = p.macro[size_t(m)];
    p.patch[size_t(i)] = fromNorm(e->spec().params[size_t(i)], p.macro[size_t(m)]);
    e->setParam(i, p.patch[size_t(i)]);
}
float Rack::macro(int part, Macro m) const { return PART(part).macro[size_t(m)]; }
bool Rack::hasMacro(int part, Macro m) const {
    auto e = std::atomic_load(&PART(part).eng);
    return e && macroParam(e->spec(), m, PART(part).modTarget) >= 0;
}

void Rack::syncBeat(double beats) { d_->beatReq.store(beats < 0 ? 0 : beats); }

void Rack::setBpm(double bpm) {
    d_->bpm = bpm > 1 ? bpm : 120;
    d_->bpmA.store(d_->bpm);
    for (auto& p : d_->parts)
        if (auto e = std::atomic_load(&p.eng)) e->setBpm(d_->bpm);
}
void Rack::setCornerMap(const CornerMap& m) { d_->mapLock.lock(); d_->map = m; d_->mapLock.unlock(); }
CornerMap Rack::cornerMap() const { d_->mapLock.lock(); auto m = d_->map; d_->mapLock.unlock(); return m; }

void Rack::noteOn(int part, int note, float vel) {
    noteSerial_.fetch_add(1, std::memory_order_relaxed);
    d_->push({std::clamp(part, 0, kParts - 1), std::clamp(note, 0, 127), clampf(vel, 0.01f, 1)});
}
void Rack::noteOff(int part, int note) { d_->push({std::clamp(part, 0, kParts - 1), std::clamp(note, 0, 127), -1}); }
void Rack::allNotesOff(int part) { d_->push({part, -1, -1}); }
void Rack::panic() { d_->push({-1, -1, -2}); }

void Rack::touchpad(float x, float y, bool touching) {
    d_->tx.store(clamp01(x));
    d_->ty.store(clamp01(y));
    d_->tdown.store(touching);
}
void Rack::setTouchMode(TouchMode m) { d_->tmode.store(int(m)); }
TouchState Rack::touchState() const { d_->tsLock.lock(); auto t = d_->tsPub; d_->tsLock.unlock(); return t; }
float Rack::takePeak(int part) { return PART(part).peak.exchange(0); }
bool Rack::partActive(int part) const { return PART(part).sounding.load(); }

// ---------------------------------------------------------------------------------------------------------------
// audio
// ---------------------------------------------------------------------------------------------------------------
namespace {
void crush(float* L, float* R, int n, float amt, double& ph, float& hl, float& hr) {
    if (amt <= 0.002f) return;
    const double step = 1.0 / (1.0 + amt * amt * 40);   // sample-rate reduction factor
    const float levels = std::pow(2.f, 12.f - amt * 9.f);  // 12 → 3 bits
    const float drive = 1 + amt * 3;
    for (int i = 0; i < n; ++i) {
        ph += step;
        if (ph >= 1) { ph -= 1; hl = std::round(std::tanh(L[i] * drive) * levels) / levels; hr = std::round(std::tanh(R[i] * drive) * levels) / levels; }
        L[i] = L[i] * (1 - amt * 0.85f) + hl * amt * 0.85f;
        R[i] = R[i] * (1 - amt * 0.85f) + hr * amt * 0.85f;
    }
}
}  // namespace

void Rack::process(float* outL, float* outR, int n) {
    auto& d = *d_;
    n = std::min(n, int(d.mixL.size()));
    const double secs = n / d.sr;
    // ---- notes
    for (unsigned t = d.tail.load(std::memory_order_acquire), h = d.head.load(std::memory_order_relaxed); h != t; ++h) {
        const auto e = d.ring[h % d.ring.size()];
        if (e.vel == -2.f) {
            for (auto& p : d.parts) { if (auto en = std::atomic_load(&p.eng)) en->panic(); p.held.fill(false); }
            d.arpOn = false;
        } else if (e.note < 0) {
            for (int i = 0; i < kParts; ++i)
                if (e.part < 0 || e.part == i) { auto& p = d.parts[size_t(i)]; if (auto en = std::atomic_load(&p.eng)) en->allNotesOff(); p.held.fill(false); }
        } else {
            auto& p = d.parts[size_t(e.part)];
            auto en = std::atomic_load(&p.eng);
            if (e.vel > 0) { p.held[size_t(e.note)] = true; p.lastNote = e.note; if (en && !(d.arpOn && d.arpPart == e.part)) en->noteOn(e.note, e.vel); }
            else { p.held[size_t(e.note)] = false; if (en && !(d.arpOn && d.arpPart == e.part)) en->noteOff(e.note); }
        }
        d.head.store(h + 1, std::memory_order_release);
    }

    // ---- touchpad
    TouchState& ts = d.ts;
    const int mode = d.tmode.load();
    const bool down = d.tdown.load();
    const float tx = d.tx.load(), ty = d.ty.load();
    const int tp = d.touchPartAudio = (touchPart_.load() < 0 ? selected_.load() : touchPart_.load());
    CornerMap map;
    d.mapLock.lock(); map = d.map; d.mapLock.unlock();
    auto releaseMode = [&](int m) {   // a touch-up for mode m
        if (m == int(TouchMode::GateArp) && d.arpOn) {
            auto& p = d.parts[size_t(d.arpPart)];
            auto en = std::atomic_load(&p.eng);
            if (en) {
                for (int i = 0; i < d.nArpHeld; ++i) en->noteOff(d.arpHeld[size_t(i)]);
                en->allNotesOff();
                for (int nt = 0; nt < 128; ++nt)
                    if (p.held[size_t(nt)]) en->noteOn(nt, 0.8f);   // sustained keys carry on
            }
            d.nArpHeld = 0;
            d.arpOn = false;
        }
    };
    if (mode != d.prevMode) {   // switching mid-gesture: the previous mode gets its touch-up
        releaseMode(d.prevMode);
        d.prevMode = mode;
        d.off.fill(0);
        d.mfxAmt.fill(0);
        ts.level = 0;
    }
    ts.mode = TouchMode(mode);
    ts.touching = down;
    if (down) { ts.x += (tx - ts.x) * (d.prevTouch ? 0.35f : 1.f); ts.y += (ty - ts.y) * (d.prevTouch ? 0.35f : 1.f); }
    ts.w = cornerWeights(ts.x, ts.y);
    // soft takeover: the morph fades in over ~8 ms from nothing and out over ~60 ms
    {
        const float tau = down ? 0.008f : 0.06f;
        ts.level += ((down ? 1.f : 0.f) - ts.level) * (1 - std::exp(-float(secs) / tau));
        if (!down && ts.level < 0.001f) ts.level = 0;
    }
    if (!down && d.prevTouch) releaseMode(mode);
    d.prevTouch = down;
    ts.arpDiv = std::clamp(int(ts.x * kArpDivs), 0, kArpDivs - 1);
    ts.arpGate = 0.1f + 0.85f * ts.y;
    if (mode == int(TouchMode::TrackPart)) {
        d.off.fill(0);
        for (int c = 0; c < 4; ++c)
            for (const auto& s : map.slots[size_t(c)])
                if (s.target != CornerTarget::None) d.off[size_t(s.target)] += ts.w[size_t(c)] * ts.level * s.amount;
        auto& p = d.parts[size_t(tp)];
        if (auto en = std::atomic_load(&p.eng)) {
            auto push = [&](Macro m, CornerTarget t) {
                const int i = macroParam(en->spec(), m, p.modTarget);
                if (i < 0) return;
                const float v = clamp01(p.macro[size_t(m)] + d.off[size_t(t)]);
                if (std::fabs(v - p.applied[size_t(m)]) > 2e-4f) { p.applied[size_t(m)] = v; en->setParam(i, fromNorm(en->spec().params[size_t(i)], v)); }
            };
            push(Macro::Cutoff, CornerTarget::Cutoff);
            push(Macro::Reso, CornerTarget::Reso);
            push(Macro::Pitch, CornerTarget::Pitch);
            push(Macro::ModAmount, CornerTarget::ModAmount);
            push(Macro::ModSpeed, CornerTarget::ModSpeed);
        }
        p.offIfxParam.store(d.off[size_t(CornerTarget::IfxParam)]);
        p.offIfxAmt.store(d.off[size_t(CornerTarget::IfxAmount)]);
        p.offLofi.store(d.off[size_t(CornerTarget::LoFi)]);
        p.offSend.store(d.off[size_t(CornerTarget::MfxSend)]);
        p.offPan.store(d.off[size_t(CornerTarget::Pan)]);
    } else {
        for (auto& p : d.parts) { p.offIfxParam.store(0); p.offIfxAmt.store(0); p.offLofi.store(0); p.offSend.store(0); p.offPan.store(0); }
    }
    d.mfxAmt.fill(0);
    if (mode == int(TouchMode::Mfx))
        for (int c = 0; c < 4; ++c) d.mfxAmt[size_t(map.mfx[size_t(c)])] += ts.w[size_t(c)] * ts.level;
    for (size_t k = 0; k < d.mfxAmt.size(); ++k) d.mfxPub[k].v.store(d.mfxAmt[k]);
    d.tsLock.lock(); d.tsPub = ts; d.tsLock.unlock();

    // ---- render, split at arp events
    for (auto& p : d.parts) { std::fill(p.L.begin(), p.L.begin() + n, 0.f); std::fill(p.R.begin(), p.R.begin() + n, 0.f); }
    if (const double br = d.beatReq.exchange(-1); br >= 0) d.beat = br;
    const double bpb = d.bpmA.load() / 60.0 / d.sr;   // beats per sample
    const bool arpWanted = mode == int(TouchMode::GateArp) && down;
    if (arpWanted && !d.arpOn) {   // touch-down: the repeat engages on the clock grid
        auto& p = d.parts[size_t(tp)];
        d.arpNotes.clear();
        for (int nt = 0; nt < 128; ++nt) if (p.held[size_t(nt)]) d.arpNotes.push_back(nt);
        if (d.arpNotes.empty() && p.lastNote >= 0) d.arpNotes.push_back(p.lastNote);
        if (!d.arpNotes.empty()) {
            d.arpOn = true;
            d.arpPart = tp;
            d.arpNextBeat = std::ceil(d.beat / kDivBeats[ts.arpDiv] - 1e-9) * kDivBeats[ts.arpDiv];
            d.arpOffBeat = -1;
            d.nArpHeld = 0;
            if (auto en = std::atomic_load(&p.eng)) en->allNotesOff();
        }
    }
    int pos = 0;
    while (pos < n) {
        int seg = n - pos;
        enum { None, Step, Off } ev = None;
        if (d.arpOn) {
            auto toSamples = [&](double b) { return int(std::ceil((b - d.beat) / bpb)); };
            const int sOn = std::max(0, toSamples(d.arpNextBeat));
            if (sOn < seg) { seg = sOn; ev = Step; }
            if (d.arpOffBeat >= 0) { const int sOff = std::max(0, toSamples(d.arpOffBeat)); if (sOff < seg) { seg = sOff; ev = Off; } }
        }
        if (seg > 0) {
            for (auto& p : d.parts)
                if (auto en = std::atomic_load(&p.eng)) {
                    if (en->spec().kind == "vocoder" && in_ && inN_ >= pos + seg) en->setInput(in_ + pos, seg);
                    en->process(p.L.data() + pos, p.R.data() + pos, seg);
                }
            d.beat += seg * bpb;
            pos += seg;
        }
        if (ev == Off && d.arpOn) {
            if (auto en = std::atomic_load(&d.parts[size_t(d.arpPart)].eng)) for (int i = 0; i < d.nArpHeld; ++i) en->noteOff(d.arpHeld[size_t(i)]);
            d.nArpHeld = 0;
            d.arpOffBeat = -1;
        } else if (ev == Step && d.arpOn) {
            auto& p = d.parts[size_t(d.arpPart)];
            if (auto en = std::atomic_load(&p.eng)) {
                for (int i = 0; i < d.nArpHeld; ++i) en->noteOff(d.arpHeld[size_t(i)]);
                d.nArpHeld = 0;
                for (int nt : d.arpNotes) if (d.nArpHeld < 16) { en->noteOn(nt, 0.85f); d.arpHeld[size_t(d.nArpHeld++)] = nt; }
            }
            const double div = kDivBeats[ts.arpDiv];
            d.arpOffBeat = d.arpNextBeat + div * ts.arpGate;
            d.arpNextBeat += div;
            if (d.arpNextBeat < d.beat - 1e-9) d.arpNextBeat = std::ceil(d.beat / div) * div;
        } else if (seg == 0 && ev == None) break;
        if (!d.arpOn && pos < n) {   // the arp ended mid-block: render the rest plainly
            for (auto& p : d.parts)
                if (auto en = std::atomic_load(&p.eng)) en->process(p.L.data() + pos, p.R.data() + pos, n - pos);
            d.beat += (n - pos) * bpb;
            pos = n;
        }
    }

    // ---- part strips
    std::fill(d.mixL.begin(), d.mixL.begin() + n, 0.f);
    std::fill(d.mixR.begin(), d.mixR.begin() + n, 0.f);
    std::fill(d.sendL.begin(), d.sendL.begin() + n, 0.f);
    std::fill(d.sendR.begin(), d.sendR.begin() + n, 0.f);
    for (int pi = 0; pi < kParts; ++pi) {
        auto& p = d.parts[size_t(pi)];
        if (!p.eng) continue;
        float* L = p.L.data();
        float* R = p.R.data();
        float pk = 0;
        for (int i = 0; i < n; ++i) pk = std::max(pk, std::max(std::fabs(L[i]), std::fabs(R[i])));
        p.sounding.store(pk > 1e-5f);
        if (pk <= 1e-6f && p.peakAcc <= 1e-6f && p.gain == 0) { p.peakAcc = 0; continue; }
        p.peakAcc = pk;
        const bool mute = p.mute.load();
        const float vol = mute ? 0.f : p.volume.load();
        const float pan = clampf(p.pan.load() + p.offPan.load(), -1, 1);
        const float lo = clamp01(p.lofi.load() + p.offLofi.load());
        const float amt = clamp01(p.ifxAmt.load() + p.offIfxAmt.load());
        const float send = clamp01(p.mfxSend.load() + p.offSend.load());
        crush(L, R, n, lo, p.crushPh, p.crushHoldL, p.crushHoldR);
        if (p.ifx.load() >= 0 && p.stripReady.load() && amt > 0.002f) {
            std::copy(L, L + n, d.tmpL.begin());
            std::copy(R, R + n, d.tmpR.begin());
            p.strip->process(d.tmpL.data(), d.tmpR.data(), n);
            for (int i = 0; i < n; ++i) { L[i] += (d.tmpL[size_t(i)] - L[i]) * amt; R[i] += (d.tmpR[size_t(i)] - R[i]) * amt; }
        }
        const float a = (pan + 1) * 0.78539816f;
        const float gl = std::cos(a) * 1.41421356f * vol, gr = std::sin(a) * 1.41421356f * vol;
        p.gain = 1;
        float out = 0;
        for (int i = 0; i < n; ++i) {
            const float l = L[i] * gl, r = R[i] * gr;
            d.mixL[size_t(i)] += l;
            d.mixR[size_t(i)] += r;
            d.sendL[size_t(i)] += l * send;
            d.sendR[size_t(i)] += r * send;
            out = std::max(out, std::max(std::fabs(l), std::fabs(r)));
        }
        p.peak.store(std::max(p.peak.load(), out));
    }
    // MFX send bus (space echo + reverb, wet only), then the master-FX morph strip over the whole mix
    d.sendStrip->process(d.sendL.data(), d.sendR.data(), n);
    for (int i = 0; i < n; ++i) { d.mixL[size_t(i)] += d.sendL[size_t(i)]; d.mixR[size_t(i)] += d.sendR[size_t(i)]; }
    if (!d.masterStrip->idle() || d.mfxAmt[size_t(MfxFx::TapeStop)] > 0 || d.mfxAmt[size_t(MfxFx::ReverbDelay)] > 0) d.masterStrip->process(d.mixL.data(), d.mixR.data(), n);
    crush(d.mixL.data(), d.mixR.data(), n, d.mfxAmt[size_t(MfxFx::LoFi)], d.crushMasterPh, d.crushHL, d.crushHR);
    for (int i = 0; i < n; ++i) { outL[i] += d.mixL[size_t(i)]; outR[i] += d.mixR[size_t(i)]; }
}

// ---------------------------------------------------------------------------------------------------------------
void Rack::pump() {
    auto& d = *d_;
    for (auto& p : d.parts) {
        if (p.ifx.load() < 0 || !p.strip) continue;
        const float n = clamp01(p.ifxParam.load() + p.offIfxParam.load());
        if (std::fabs(n - p.lastIfxParam) > 0.004f) applyIfxParam(p, d.bpm);
    }
    // master-FX morph → the master strip's blocks
    bool changed = false;
    std::array<float, size_t(MfxFx::kCount)> a;
    for (size_t k = 0; k < a.size(); ++k) { a[k] = d.mfxPub[k].v.load(); if (std::fabs(a[k] - d.mfxApplied[k]) > 0.004f || (a[k] == 0) != (d.mfxApplied[k] == 0)) changed = true; }
    if (changed) {
        d.mfxApplied = a;
        auto& c = d.masterCfg;
        const float rf = a[size_t(MfxFx::ResoFilter)], ts = a[size_t(MfxFx::TapeStop)], lf = a[size_t(MfxFx::LoFi)], rd = a[size_t(MfxFx::ReverbDelay)];
        c.blocks[fx::Vcf].on = rf > 0.01f;
        c.blocks[fx::Vcf].set(fx::Vcf, "cutoff", 20000.f * std::pow(300.f / 20000.f, rf));
        c.blocks[fx::Vcf].set(fx::Vcf, "reso", 0.2f + 0.65f * rf);
        c.blocks[fx::Vcf].set(fx::Vcf, "mix", 1.f);
        c.blocks[fx::Tape].on = ts > 0.01f;
        c.blocks[fx::Tape].set(fx::Tape, "speed", 1.f - 0.97f * ts);
        c.blocks[fx::Tape].set(fx::Tape, "mix", 100);
        c.blocks[fx::ADrive].on = lf > 0.01f;
        c.blocks[fx::ADrive].set(fx::ADrive, "drive", 30 + 60 * lf);
        c.blocks[fx::ADrive].set(fx::ADrive, "tone", 16000.f * std::pow(1800.f / 16000.f, lf));
        c.blocks[fx::ADrive].set(fx::ADrive, "mix", 100.f * lf);
        c.blocks[fx::Track].set(fx::Track, "reverbMix", 0.55f * rd);
        c.blocks[fx::Track].set(fx::Track, "delayMix", 0.4f * rd);
        c.blocks[fx::Track].set(fx::Track, "delayFeedback", 0.35f + 0.3f * rd);
        d.masterStrip->setConfig(c, d.bpm);
    }
    d.graveTime += 1.0 / 60;
    if (d.graveTime > 2 && !d.graveyard.empty()) { d.graveyard.clear(); d.graveTime = 0; }
}

nlohmann::ordered_json Rack::toJson() const {
    nlohmann::ordered_json j = nlohmann::ordered_json::array();
    for (int i = 0; i < kParts; ++i) {
        const auto& p = d_->parts[size_t(i)];
        nlohmann::ordered_json o;
        o["kind"] = p.kind;
        if (!p.kind.empty()) o["patch"] = patchToJson(engineOrDefault(p.kind), p.patch);
        o["volume"] = p.volume.load(); o["pan"] = p.pan.load(); o["mute"] = p.mute.load();
        o["ifx"] = p.ifx.load(); o["ifxAmount"] = p.ifxAmt.load(); o["ifxParam"] = p.ifxParam.load();
        o["mfxSend"] = p.mfxSend.load(); o["lofi"] = p.lofi.load(); o["modTarget"] = int(p.modTarget);
        j.push_back(o);
    }
    return j;
}

void Rack::fromJson(const nlohmann::ordered_json& j) {
    if (!j.is_array()) return;
    for (int i = 0; i < kParts && i < int(j.size()); ++i) {
        const auto& o = j[size_t(i)];
        const std::string k = o.value("kind", "");
        if (k.empty()) continue;
        setEngine(i, k);
        if (o.contains("patch")) setPatch(i, patchFromJson(engineOrDefault(k), o["patch"]));
        setVolume(i, o.value("volume", 0.8f)); setPan(i, o.value("pan", 0.f)); setMute(i, o.value("mute", false));
        setIfxAmount(i, o.value("ifxAmount", 0.f)); setIfxParam(i, o.value("ifxParam", 0.5f));
        setMfxSend(i, o.value("mfxSend", 0.f)); setLoFi(i, o.value("lofi", 0.f));
        setModTarget(i, ModTarget(std::clamp(o.value("modTarget", 0), 0, 2)));
        setIfx(i, o.value("ifx", -1));
    }
}

}  // namespace maxdesk::synth
