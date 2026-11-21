// MaxDesk core — DJ decks and the DJM-600-style mixer (see dj.hpp).
#include "maxdesk/dj.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>

namespace maxdesk::dj {

namespace {
constexpr double kPi = 3.14159265358979323846;
// A jog wheel tick: 248 ticks per turn of a 33 1/3 RPM platter (the Hercules DJControl wheels), 1.8 s per turn.
constexpr double kTickSec = 1.8 / 248.0;
constexpr double kAlpha = 1.0 / 8, kBeta = kAlpha / 32;  // scratch filter (per block, as Mixxx tunes it)
constexpr int kKlWindow = 1536;                          // key lock grain (32 ms at 48 kHz)

const ParamInfo kDeckInfo[kDeckParams] = {
    {"trim", "TRIM", -40, 9, 0},       {"high", "HI", -26, 12, 0},         {"mid", "MID", -26, 12, 0},
    {"low", "LOW", -26, 12, 0},        {"knob", "FILTER", -1, 1, 0},       {"fader", "FADER", 0, 1, 1},
    {"cue", "CUE", 0, 1, 0},           {"xfAssign", "XF ASSIGN", 0, 2, 0}, {"tempo", "TEMPO", -1, 1, 0},
    {"tempoRange", "RANGE", 0, 3, 1},  {"keyLock", "MASTER TEMPO", 0, 1, 0},
    {"knobMode", "KNOB FX", 0, kKnobModes - 1, 0},                         {"reso", "RESONANCE", 0, 1, 0.35f},
};
const ParamInfo kGlobalInfo[kParamCount - GXfader] = {
    {"xfader", "CROSSFADER", -1, 1, 0}, {"master", "MASTER", 0, 1, 0.8f},  {"headMix", "CUE / MASTER", 0, 1, 0},
    {"headLevel", "PHONES", 0, 1, 0.7f}, {"xfCurve", "XF CURVE", 0, 2, 0},  {"chCurve", "FADER CURVE", 0, 2, 0},
    {"cueOut", "CUE OUT", 0, 2, 0},      {"character", "ANALOG DRIVE", 0, 1, 0.35f},
};

inline double clampd(double x, double a, double b) { return x < a ? a : x > b ? b : x; }

// RBJ biquad (direct form I, per channel state).
struct Bq {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    double x1[2]{}, x2[2]{}, y1[2]{}, y2[2]{};
    void reset() { std::fill(x1, x1 + 2, 0.0); std::fill(x2, x2 + 2, 0.0); std::fill(y1, y1 + 2, 0.0); std::fill(y2, y2 + 2, 0.0); }
    void shelf(bool low, double f, double s, double db, double sr) {
        const double A = std::pow(10.0, db / 40), w = 2 * kPi * f / sr, cw = std::cos(w), sw = std::sin(w);
        const double alpha = sw / 2 * std::sqrt((A + 1 / A) * (1 / s - 1) + 2), k = 2 * std::sqrt(A) * alpha;
        double B0, B1, B2, A0, A1, A2;
        if (low) {
            B0 = A * ((A + 1) - (A - 1) * cw + k); B1 = 2 * A * ((A - 1) - (A + 1) * cw); B2 = A * ((A + 1) - (A - 1) * cw - k);
            A0 = (A + 1) + (A - 1) * cw + k; A1 = -2 * ((A - 1) + (A + 1) * cw); A2 = (A + 1) + (A - 1) * cw - k;
        } else {
            B0 = A * ((A + 1) + (A - 1) * cw + k); B1 = -2 * A * ((A - 1) + (A + 1) * cw); B2 = A * ((A + 1) + (A - 1) * cw - k);
            A0 = (A + 1) - (A - 1) * cw + k; A1 = 2 * ((A - 1) - (A + 1) * cw); A2 = (A + 1) - (A - 1) * cw - k;
        }
        norm(B0, B1, B2, A0, A1, A2);
    }
    void peak(double f, double q, double db, double sr) {
        const double A = std::pow(10.0, db / 40), w = 2 * kPi * f / sr, cw = std::cos(w), alpha = std::sin(w) / (2 * q);
        norm(1 + alpha * A, -2 * cw, 1 - alpha * A, 1 + alpha / A, -2 * cw, 1 - alpha / A);
    }
    void norm(double B0, double B1, double B2, double A0, double A1, double A2) {
        b0 = B0 / A0; b1 = B1 / A0; b2 = B2 / A0; a1 = A1 / A0; a2 = A2 / A0;
    }
    inline float run(int c, float x) {
        const double y = b0 * x + b1 * x1[c] + b2 * x2[c] - a1 * y1[c] - a2 * y2[c];
        x2[c] = x1[c]; x1[c] = x; y2[c] = y1[c]; y1[c] = y;
        return float(y);
    }
};

// Topology-preserving state-variable filter (Zavalishin), low- or high-pass output.
struct Svf {
    double ic1[2]{}, ic2[2]{};
    void reset() { ic1[0] = ic1[1] = ic2[0] = ic2[1] = 0; }
    inline float run(int c, float x, double g, double k, bool high) {
        const double a1 = 1 / (1 + g * (g + k)), a2 = g * a1, a3 = g * a2;
        const double v3 = x - ic2[c], v1 = a1 * ic1[c] + a2 * v3, v2 = ic2[c] + a2 * ic1[c] + a3 * v3;
        ic1[c] = 2 * v1 - ic1[c];
        ic2[c] = 2 * v2 - ic2[c];
        return float(high ? x - k * v1 - v2 : v2);
    }
};

inline float hermite(float y0, float y1, float y2, float y3, float t) {
    const float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c3 * t + c2) * t + c1) * t + y1;
}

void storeMax(std::atomic<float>& a, float v) {
    float cur = a.load(std::memory_order_relaxed);
    while (v > cur && !a.compare_exchange_weak(cur, v, std::memory_order_relaxed)) {}
}
}  // namespace

const ParamInfo& paramInfo(int p) {
    if (p >= GXfader && p < kParamCount) return kGlobalInfo[p - GXfader];
    return kDeckInfo[std::max(0, p) % kDeckParams];
}

std::array<float, kParamCount> defaultParams() {
    std::array<float, kParamCount> a{};
    for (int i = 0; i < kParamCount; ++i) a[size_t(i)] = paramInfo(i).def;
    a[size_t(deckParam(1, PXfAssign))] = 2;  // deck B on the B side
    return a;
}

const char* knobModeName(int m) {
    static const char* n[kKnobModes] = {"FILTER", "SPACE ECHO", "DUB ECHO", "REVERB", "FLANGER", "CHORUS", "DRIVE", "VCF SWEEP"};
    return n[std::max(0, std::min(kKnobModes - 1, m))];
}

// ================================================================================================================
// Deck
// ================================================================================================================
Deck::Deck() { st_.hotCues.fill(-1); }

void Deck::prepare(double sr) {
    sr_ = sr > 0 ? sr : 48000;
    klL_.assign(size_t(kKlWindow) * 2, 0.f);
    klR_.assign(size_t(kKlWindow) * 2, 0.f);
    klW_ = 0;
}

void Deck::load(std::shared_ptr<const AudioBuffer> buf, double bpm, double firstBeat, const std::array<double, kHotCues>& hotCues, double cue) {
    retired_ = std::move(buf_);
    buf_ = std::move(buf);
    const bool keep = st_.keyLock, quant = st_.quantize, synced = st_.synced;
    st_ = DeckState{};
    st_.keyLock = keep;
    st_.quantize = quant;
    st_.synced = synced;
    st_.loaded = buf_ && !buf_->empty();
    st_.duration = st_.loaded ? buf_->durationSec() : 0;
    st_.bpm = bpm > 0 ? bpm : 0;
    st_.firstBeat = firstBeat;
    st_.hotCues = hotCues;
    st_.cue = cue;
    st_.pos = cue >= 0 ? cue : 0;
    touched_ = false;
    scratchV_ = 0;
    bend_ = bendTarget_ = 0;
    rollReturn_ = -1;
    gain_ = 0;
}

std::shared_ptr<const AudioBuffer> Deck::takeRetired() { return std::move(retired_); }

double Deck::beatPhase() const {
    if (st_.bpm <= 0) return 0;
    const double b = (st_.pos - st_.firstBeat) / beatSec();
    return b - std::floor(b);
}

double Deck::snapToBeat(double sec) const {
    if (st_.bpm <= 0) return sec;
    const double bs = beatSec();
    return st_.firstBeat + std::round((sec - st_.firstBeat) / bs) * bs;
}

double Deck::quantised(double sec) const { return st_.quantize ? snapToBeat(sec) : sec; }

void Deck::setLoop(double a, double b) {
    st_.loopA = std::max(0.0, a);
    st_.loopB = std::min(st_.duration, b);
    st_.loopOn = st_.loopB > st_.loopA + 0.005;
}

void Deck::jumpTo(double sec) {
    st_.pos = clampd(sec, 0, st_.duration);
    st_.ended = false;
    gain_ = 0;
}

void Deck::apply(const Command& c, const Deck* other) {
    using Op = Command::Op;
    if (!st_.loaded && c.op != Op::Quantize && c.op != Op::Slip) return;
    const double bs = beatSec();
    switch (c.op) {
        case Op::Play:
            st_.playing = true;
            break;
        case Op::Pause:
            st_.playing = false;
            break;
        case Op::TogglePlay:
            if (st_.cueHeld) { playAfterCue_ = true; break; }  // PLAY while holding CUE: keep playing on release
            st_.playing = !st_.playing;
            if (st_.playing && st_.ended) jumpTo(0);
            break;
        case Op::Cue:
            // CDJ cue: playing → back to the cue point and stop; stopped → set the cue here (if moved) and play while held.
            if (c.on) {
                if (c.shift) { jumpTo(0); st_.playing = false; break; }
                if (st_.playing && !st_.cueHeld) { jumpTo(st_.cue >= 0 ? st_.cue : 0); st_.playing = false; break; }
                if (st_.cue < 0 || std::fabs(st_.pos - st_.cue) > 0.01) { st_.cue = quantised(st_.pos); ++st_.cueVersion; }
                jumpTo(st_.cue);
                st_.cueHeld = true;
                playAfterCue_ = false;
                st_.playing = true;
            } else if (st_.cueHeld) {
                st_.cueHeld = false;
                if (!playAfterCue_) { st_.playing = false; jumpTo(st_.cue); }
                playAfterCue_ = false;
            }
            break;
        case Op::HotCue: {
            const int i = std::max(0, std::min(kHotCues - 1, c.i));
            if (!c.on) break;
            if (c.shift) { if (st_.hotCues[size_t(i)] >= 0) { st_.hotCues[size_t(i)] = -1; ++st_.cueVersion; } break; }
            if (st_.hotCues[size_t(i)] < 0) { st_.hotCues[size_t(i)] = quantised(st_.pos); ++st_.cueVersion; break; }
            jumpTo(st_.hotCues[size_t(i)]);
            if (st_.loopOn && (st_.pos < st_.loopA || st_.pos >= st_.loopB)) st_.loopOn = false;
            st_.playing = true;
            break;
        }
        case Op::BeatLoop: {
            const double len = c.a * bs;
            if (st_.loopOn && std::fabs((st_.loopB - st_.loopA) - len) < 1e-3) { st_.loopOn = false; break; }
            double a = st_.pos;
            if (st_.quantize && st_.bpm > 0) a = st_.firstBeat + std::floor((st_.pos - st_.firstBeat) / std::min(bs, len) + 1e-6) * std::min(bs, len);
            setLoop(a, a + len);
            break;
        }
        case Op::Roll: {
            if (c.on) {
                if (rollReturn_ < 0) { st_.slipPos = st_.pos; rollReturn_ = 1; }
                double a = st_.pos;
                const double len = c.a * bs;
                if (st_.quantize && st_.bpm > 0) a = st_.firstBeat + std::floor((st_.pos - st_.firstBeat) / len + 1e-6) * len;
                setLoop(a, a + len);
                st_.rolling = true;
            } else if (st_.rolling) {
                st_.rolling = false;
                st_.loopOn = false;
                jumpTo(st_.slipPos);
                rollReturn_ = -1;
            }
            break;
        }
        case Op::LoopIn:
            st_.loopA = quantised(st_.pos);
            st_.loopB = st_.loopA;
            st_.loopOn = false;
            break;
        case Op::LoopOut:
            if (st_.pos > st_.loopA + 0.01) setLoop(st_.loopA, quantised(st_.pos) > st_.loopA + 0.01 ? quantised(st_.pos) : st_.pos);
            break;
        case Op::Reloop:
            if (st_.loopB > st_.loopA + 0.005) {
                st_.loopOn = !st_.loopOn;
                if (st_.loopOn && (st_.pos < st_.loopA || st_.pos >= st_.loopB)) jumpTo(st_.loopA);
            }
            break;
        case Op::LoopExit:
            st_.loopOn = false;
            break;
        case Op::LoopHalve:
            if (st_.loopB > st_.loopA) {
                st_.loopB = st_.loopA + (st_.loopB - st_.loopA) / 2;
                if (st_.pos >= st_.loopB) jumpTo(st_.loopA + std::fmod(st_.pos - st_.loopA, st_.loopB - st_.loopA));
            }
            break;
        case Op::LoopDouble:
            if (st_.loopB > st_.loopA) st_.loopB = std::min(st_.duration, st_.loopA + (st_.loopB - st_.loopA) * 2);
            break;
        case Op::BeatJump: {
            const double d = c.a * bs;
            if (st_.loopOn) { st_.loopA += d; st_.loopB += d; }
            jumpTo(st_.pos + d);
            break;
        }
        case Op::Seek:
            jumpTo(c.a);
            break;
        case Op::ToStart:
            jumpTo(0);
            break;
        case Op::JogTouch:
            if (touched_ && !c.on) releasing_ = true;
            touched_ = c.on;
            if (c.on) { scratchX_ = scratchP_ = 0; scratchV_ = st_.playing ? st_.rate : 0; jogTicks_ = 0; }
            break;
        case Op::Jog:
            if (touched_) jogTicks_ += c.i;  // scratch
            else bendTarget_ = clampd(bendTarget_ + c.i * 0.004, -0.5, 0.5);
            break;
        case Op::Bend:
            bendTarget_ = clampd(bendTarget_ + c.i * 0.004, -0.5, 0.5);
            break;
        case Op::Search:
            jumpTo(st_.pos + c.i * (st_.bpm > 0 ? bs / 4 : 0.1));
            break;
        case Op::Sync:
            st_.synced = c.on;
            if (c.on && other && other->st_.loaded && other->st_.bpm > 0 && st_.bpm > 0) {
                // Phase: move to the same place in the beat as the other deck (the nearest way).
                double d = other->beatPhase() - beatPhase();
                if (d > 0.5) d -= 1;
                if (d < -0.5) d += 1;
                if (st_.playing || other->st_.playing) st_.pos = clampd(st_.pos + d * bs, 0, st_.duration);
            }
            break;
        case Op::Quantize:
            st_.quantize = c.on;
            break;
        case Op::Slip:
            st_.slip = c.on;
            break;
        case Op::Eject:
            if (!st_.playing) { retired_ = std::move(buf_); st_ = DeckState{}; }
            break;
        case Op::None:
            break;
    }
}

float Deck::readInterp(int ch, double frame) const {
    const auto& d = buf_->data[size_t(std::min(ch, buf_->channels() - 1))];
    const long n = long(d.size());
    const long i = long(std::floor(frame));
    const float t = float(frame - double(i));
    auto at = [&](long k) { return k >= 0 && k < n ? d[size_t(k)] : 0.f; };
    return hermite(at(i - 1), at(i), at(i + 1), at(i + 2), t);
}

void Deck::process(float* L, float* R, int n, const Deck* other) {
    std::fill(L, L + n, 0.f);
    std::fill(R, R + n, 0.f);
    if (!buf_ || buf_->empty()) { st_.scratching = false; return; }
    const double srcSr = buf_->sampleRate;
    const double dt = n / sr_;

    // Tempo: the fader, or the other deck's tempo while SYNC is on (with a gentle phase lock while both play).
    double rate = tempo_;
    if (st_.synced && other && other->st_.loaded && other->st_.bpm > 0 && st_.bpm > 0) {
        rate = other->st_.effectiveBpm() / st_.bpm;
        if (rate > 1.9) rate /= 2;
        if (rate < 0.55) rate *= 2;
    }
    st_.rate = rate;
    double lock = 1;
    if (st_.synced && st_.playing && other && other->st_.playing && st_.bpm > 0 && other->st_.bpm > 0 && !touched_) {
        double e = other->beatPhase() - beatPhase();
        if (e > 0.5) e -= 1;
        if (e < -0.5) e += 1;
        lock = 1 + clampd(e * 0.08, -0.02, 0.02);
    }
    // Pitch bend from the jog's edge decays back.
    bendTarget_ *= std::exp(-dt / 0.12);
    bend_ += (bendTarget_ - bend_) * std::min(1.0, dt / 0.02);

    // Speed in seconds of audio per second.
    double speed = st_.playing ? rate * lock * (1 + bend_) : 0;
    st_.scratching = touched_;
    if (touched_) {
        scratchX_ += jogTicks_ * kTickSec;
        jogTicks_ = 0;
        scratchP_ += scratchV_ * dt;
        const double r = scratchX_ - scratchP_;
        scratchP_ += kAlpha * r;
        scratchV_ += kBeta * r / std::max(1e-6, dt);
        scratchV_ *= 0.92;  // a hand on the platter: no ticks = it stops
        speed = scratchV_;
    } else if (releasing_ && std::fabs(scratchV_ - speed) > 1e-3) {
        // Let go: the platter spins back up (or down) to the playing speed over ~0.1 s.
        scratchV_ += (speed - scratchV_) * std::min(1.0, dt / 0.1);
        speed = scratchV_;
    } else {
        releasing_ = false;
        scratchV_ = speed;
    }

    // Slip / roll: the hidden playhead carries on at the normal speed.
    if (st_.rolling || st_.slip) st_.slipPos += (st_.playing ? rate : 0) * dt;
    else st_.slipPos = st_.pos;

    const bool keyLock = st_.keyLock && !touched_ && std::fabs(speed - 1) > 0.002 && std::fabs(speed) > 0.05;
    const double pitch = keyLock ? 1.0 / speed : 1.0;
    const double step = speed * srcSr / sr_;  // source frames per output frame
    double frame = st_.pos * srcSr;
    const double loopA = st_.loopA * srcSr, loopB = st_.loopB * srcSr, end = st_.duration * srcSr;
    const bool moving = std::fabs(speed) > 1e-4;
    const float gTarget = moving ? 1.f : 0.f;
    const float gStep = float(1.0 / (0.003 * sr_));
    const size_t W = size_t(kKlWindow), B = klL_.size();
    for (int i = 0; i < n; ++i) {
        if (st_.loopOn && step > 0 && frame >= loopB) frame = loopA + std::fmod(frame - loopB, std::max(1.0, loopB - loopA));
        if (st_.loopOn && step < 0 && frame < loopA) frame = loopB - std::fmod(loopA - frame, std::max(1.0, loopB - loopA));
        float l = 0, r = 0;
        if (frame >= 0 && frame < end) {
            l = readInterp(0, frame);
            r = readInterp(1, frame);
        }
        gain_ += gain_ < gTarget ? gStep : gain_ > gTarget ? -gStep : 0.f;
        gain_ = std::max(0.f, std::min(1.f, gain_));
        if (keyLock && B) {
            // Two taps sweep through a short delay line, crossfaded with sin² windows: the pitch moves by `pitch`.
            klL_[klW_] = l;
            klR_[klW_] = r;
            float ol = 0, orr = 0;
            for (int t = 0; t < 2; ++t) {
                double ph = klPhase_ + 0.5 * t;
                ph -= std::floor(ph);
                const double d = 2 + ph * double(W - 4);
                double rp = double(klW_) - d;
                if (rp < 0) rp += double(B);
                const size_t i0 = size_t(rp) % B, i1 = (i0 + 1) % B;
                const float f = float(rp - std::floor(rp));
                const float w = float(std::sin(kPi * ph));
                const float g = w * w;
                ol += g * (klL_[i0] + (klL_[i1] - klL_[i0]) * f);
                orr += g * (klR_[i0] + (klR_[i1] - klR_[i0]) * f);
            }
            l = ol;
            r = orr;
            klW_ = (klW_ + 1) % B;
            klPhase_ += (1 - pitch) / double(W - 4);
            klPhase_ -= std::floor(klPhase_);
        }
        L[i] = l * gain_;
        R[i] = r * gain_;
        frame += step;
        if (frame >= end && step > 0) {
            frame = end;
            if (!st_.loopOn) { st_.playing = false; st_.ended = true; }
        }
        if (frame < 0) frame = 0;
    }
    st_.pos = frame / srcSr;
}

// ================================================================================================================
// Mixer
// ================================================================================================================
struct Mixer::Impl {
    double sr = 48000;
    struct Ch {
        Bq lo, mid, hi;
        float loDb = 0, midDb = 0, hiDb = 0;
        Svf svf;
        double lastCut = -1;
        float trim = 1, fader = 0, wet = 0;
    } ch[kDecks];
    std::vector<float> cueL, cueR;
    double dcX[2]{}, dcY[2]{};
    float masterGain = 1;
    std::atomic<float> peak[4], rms[4];
    Impl() { for (int i = 0; i < 4; ++i) { peak[i] = 0; rms[i] = 0; } }
    void eq(Ch& c, float hi, float mid, float lo, bool force) {
        auto near = [](float a, float b) { return std::fabs(a - b) < 0.01f; };
        // Glide towards the knob a block at a time: no zipper when an EQ is killed fast.
        auto glide = [](float cur, float t) { const float d = t - cur; return std::fabs(d) < 0.05f ? t : cur + d * 0.5f; };
        const float nh = force ? hi : glide(c.hiDb, hi), nm = force ? mid : glide(c.midDb, mid), nl = force ? lo : glide(c.loDb, lo);
        if (force || !near(nh, c.hiDb)) { c.hiDb = nh; c.hi.shelf(false, 7000, 0.6, nh, sr); }
        if (force || !near(nm, c.midDb)) { c.midDb = nm; c.mid.peak(1000, 0.6, nm, sr); }
        if (force || !near(nl, c.loDb)) { c.loDb = nl; c.lo.shelf(true, 120, 0.6, nl, sr); }
    }
};

Mixer::Mixer() : d_(std::make_shared<Impl>()) {}

void Mixer::prepare(double sr) {
    d_->sr = sr > 0 ? sr : 48000;
    for (auto& c : d_->ch) {
        c.lo.reset(); c.mid.reset(); c.hi.reset(); c.svf.reset();
        d_->eq(c, 0, 0, 0, true);
    }
    d_->cueL.assign(16384, 0.f);
    d_->cueR.assign(16384, 0.f);
}

void Mixer::clearCue(int n) {
    n = std::min(n, int(d_->cueL.size()));
    std::fill(d_->cueL.begin(), d_->cueL.begin() + n, 0.f);
    std::fill(d_->cueR.begin(), d_->cueR.begin() + n, 0.f);
}

float Mixer::faderGain(float x, int curve) {
    x = std::max(0.f, std::min(1.f, x));
    if (curve == 1) return x;
    if (curve == 2) return std::min(1.f, std::sqrt(x * 3.f));
    return x * x;
}

float Mixer::crossfaderGain(float x, int curve, int side) {
    const float t = (std::max(-1.f, std::min(1.f, x)) + 1) / 2;  // 0 = full A
    const float u = side == 0 ? 1 - t : t;                         // 1 = full on this side
    if (curve == 1) return std::min(1.f, 2 * u);
    if (curve == 2) return std::max(0.f, std::min(1.f, u / 0.03f));
    return float(std::sin(u * kPi / 2));
}

float Mixer::channel(int deck, float* L, float* R, int n, const std::array<float, kParamCount>& p) {
    auto& im = *d_;
    auto& c = im.ch[std::max(0, std::min(kDecks - 1, deck))];
    auto P = [&](int q) { return p[size_t(deckParam(deck, q))]; };
    im.eq(c, P(PHigh), P(PMid), P(PLow), false);
    const float character = p[GCharacter];
    // Trim (smoothed across the block) and the three bands.
    const float trimT = trimGain(P(PTrim));
    const float t0 = c.trim, dtr = (trimT - t0) / float(std::max(1, n));
    // Filter knob (FILTER mode only): left = low-pass 20 kHz → 40 Hz, right = high-pass 20 Hz → 12 kHz.
    const float knob = int(P(PKnobMode)) == 0 ? P(PKnob) : 0.f;
    const bool high = knob > 0;
    const float amt = std::max(0.f, (std::fabs(knob) - 0.02f) / 0.98f);
    const double cut = high ? 20.0 * std::pow(600.0, amt) : 20000.0 * std::pow(40.0 / 20000.0, amt);
    if (c.lastCut < 0) c.lastCut = cut;
    const double g0 = std::tan(kPi * std::min(c.lastCut, im.sr * 0.45) / im.sr), g1 = std::tan(kPi * std::min(cut, im.sr * 0.45) / im.sr);
    const double k = 2.0 - 1.8 * double(P(PReso)) * std::min(1.0, amt * 4.0);  // resonance rises as it moves off centre
    const float wetT = amt > 0 ? 1.f : 0.f;
    const float w0 = c.wet, dw = (wetT - w0) / float(std::max(1, n));
    const float drive = 0.15f + 0.6f * character;  // analogue channel stage: headroom shrinks as ANALOG DRIVE rises
    const bool cue = P(PCue) > 0.5f;
    const int cn = std::min(n, int(im.cueL.size()));
    float pk = 0, sq = 0;
    for (int i = 0; i < n; ++i) {
        const float tg = t0 + dtr * float(i);
        float xs[2] = {L[i] * tg, R[i] * tg};
        const double g = g0 + (g1 - g0) * double(i) / std::max(1, n);
        const float wet = w0 + dw * float(i);
        for (int ch = 0; ch < 2; ++ch) {
            float x = c.lo.run(ch, xs[ch]);
            x = c.mid.run(ch, x);
            x = c.hi.run(ch, x);
            if (wet > 0 || c.wet > 0) {
                const float f = c.svf.run(ch, x, g, k, high);
                x = x + (f - x) * wet;
            }
            x = std::tanh(x * drive) / drive;
            xs[ch] = x;
        }
        L[i] = xs[0];
        R[i] = xs[1];
        if (cue && i < cn) { im.cueL[size_t(i)] += xs[0]; im.cueR[size_t(i)] += xs[1]; }
        const float a = std::max(std::fabs(xs[0]), std::fabs(xs[1]));
        pk = std::max(pk, a);
        sq += 0.5f * (xs[0] * xs[0] + xs[1] * xs[1]);
    }
    c.trim = trimT;
    c.wet = wetT;
    if (wetT == 0) c.svf.reset();
    c.lastCut = cut;
    storeMax(im.peak[deck], pk);
    storeMax(im.rms[deck], std::sqrt(sq / std::max(1, n)));
    // Fader and crossfader: applied by the app after the deck's FX strip.
    const int assign = int(P(PXfAssign));
    const float xf = assign == 1 ? 1.f : crossfaderGain(p[GXfader], int(p[GXfCurve]), assign == 2 ? 1 : 0);
    return faderGain(P(PFader), int(p[GChCurve])) * xf;
}

void Mixer::master(float* L, float* R, int n, const std::array<float, kParamCount>& p) {
    auto& im = *d_;
    const float m = p[GMaster];
    const float target = m <= 0 ? 0.f : (m / 0.8f) * (m / 0.8f);
    const float g0 = im.masterGain, dg = (target - g0) / float(std::max(1, n));
    const float ch = p[GCharacter];
    const float drive = 0.2f + 0.5f * ch, even = 0.08f * ch;
    const double dcA = 1 - 2 * kPi * 8 / im.sr;
    float pk[2] = {0, 0}, sq[2] = {0, 0};
    for (int i = 0; i < n; ++i) {
        const float g = g0 + dg * float(i);
        float* bufs[2] = {L, R};
        for (int c = 0; c < 2; ++c) {
            float x = bufs[c][i] * g;
            // Output stage: soft saturation with a touch of even harmonics, then a DC blocker.
            x = std::tanh(drive * (x + even * x * x)) / drive;
            const double y = x - im.dcX[c] + dcA * im.dcY[c];
            im.dcX[c] = x;
            im.dcY[c] = y;
            bufs[c][i] = float(y);
            pk[c] = std::max(pk[c], std::fabs(float(y)));
            sq[c] += float(y * y);
        }
    }
    im.masterGain = target;
    for (int c = 0; c < 2; ++c) {
        storeMax(im.peak[2 + c], pk[c]);
        storeMax(im.rms[2 + c], std::sqrt(sq[c] / std::max(1, n)));
    }
}

void Mixer::headphones(const float* mL, const float* mR, float* oL, float* oR, int n, const std::array<float, kParamCount>& p) {
    auto& im = *d_;
    const float mix = p[GHeadMix], lvl = p[GHeadLevel];
    const float g = lvl * lvl * 2.f;
    for (int i = 0; i < n; ++i) {
        const float cl = i < int(im.cueL.size()) ? im.cueL[size_t(i)] : 0.f, cr = i < int(im.cueR.size()) ? im.cueR[size_t(i)] : 0.f;
        oL[i] = std::tanh(((1 - mix) * cl + mix * mL[i]) * g);
        oR[i] = std::tanh(((1 - mix) * cr + mix * mR[i]) * g);
    }
}

Meter Mixer::takeMeter(int which) {
    which = std::max(0, std::min(3, which));
    return {d_->peak[which].exchange(0.f), d_->rms[which].exchange(0.f)};
}

}  // namespace maxdesk::dj
