// MaxDesk core — hardware sync receiver (see hwsync.hpp; a port of MAX Tracker's dp01Sync.js).
#include "maxdesk/hwsync.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace maxdesk::hwsync {

namespace {
constexpr double kRates[4] = {24, 25, 29.97, 30};  // MTC rate code 0-3 (2 = 30 drop-frame)
constexpr int kPpqn = 24;
constexpr double kMtcTimeoutMs = 180, kClockTimeoutMs = 600;

std::string pad2(long n) {
    char b[24];
    std::snprintf(b, sizeof b, "%02ld", std::max(0L, n));
    return b;
}
}  // namespace

const char* sourceName(Source s) {
    switch (s) {
        case Source::Mtc: return "MTC";
        case Source::Clock: return "MIDI CLOCK";
        case Source::Mmc: return "MMC";
        default: return "NO SIGNAL";
    }
}

std::string formatTimecode(double seconds, double fps) {
    const double s = std::max(0.0, std::isfinite(seconds) ? seconds : 0.0);
    const bool df = std::fabs(fps - 29.97) < 0.01;
    const long nominal = df ? 30 : std::lround(fps);
    long h, m, sec, f;
    if (df) {
        long frames = long(std::floor(s * 29.97));
        const long per10 = 17982, per1 = 1798;
        const long d = frames / per10, r = frames % per10;
        frames += 18 * d + (r > 1 ? 2 * ((r - 2) / per1) : 0);
        f = frames % 30; sec = (frames / 30) % 60; m = (frames / 1800) % 60; h = frames / 108000;
    } else {
        const long total = long(std::floor(s * nominal));
        f = total % nominal; sec = (total / nominal) % 60; m = (total / (nominal * 60)) % 60; h = total / (nominal * 3600);
    }
    return pad2(h) + ":" + pad2(m) + ":" + pad2(sec) + (df ? ";" : ":") + pad2(f);
}

std::string formatBbt(double beats, int beatsPerBar) {
    const double b = std::max(0.0, std::isfinite(beats) ? beats : 0.0);
    const long bar = long(std::floor(b / beatsPerBar)) + 1;
    const long beat = long(std::floor(std::fmod(b, beatsPerBar))) + 1;
    const long tick = long(std::floor(std::fmod(b, 1.0) * kPpqn));
    char buf[72];
    std::snprintf(buf, sizeof buf, "%03ld.%ld.%02ld", bar, beat, tick);
    return buf;
}

bool parseTime(const std::string& text, double fps, double& out) {
    std::vector<double> parts;
    std::string cur;
    bool any = false;
    for (char c : text + ":") {
        if (c == ':' || c == ';') {
            if (cur.empty()) { if (any || !parts.empty()) return false; continue; }
            char* end = nullptr;
            const double v = std::strtod(cur.c_str(), &end);
            if (!end || *end) return false;
            parts.push_back(v);
            cur.clear();
            any = true;
        } else if (c != ' ') {
            cur += c;
        }
    }
    if (parts.empty()) return false;
    if (parts.size() == 4) out = parts[0] * 3600 + parts[1] * 60 + parts[2] + parts[3] / fps;
    else if (parts.size() == 3) out = parts[0] * 3600 + parts[1] * 60 + parts[2];
    else if (parts.size() == 2) out = parts[0] * 60 + parts[1];
    else if (parts.size() == 1) out = parts[0];
    else return false;
    return true;
}

void Receiver::reset(double nowMs) {
    source_ = Source::None;
    mmcPlay_ = false;
    lastMmcAt_ = 0;
    running_ = false;
    anchorSec_ = 0;
    anchorAt_ = nowMs;
    rate_ = 1;
    lastMsgAt_ = 0;
    fps_ = 30;
    qf_.fill(0);
    qfSeen_ = 0;
    lastQfIndex_ = -1;
    ticks_ = 0;
    bpm_ = 0;
    tickTimes_.clear();
    ++stateVersion_;
}

void Receiver::handle(const uint8_t* d, size_t n, double at) {
    if (!d || !n) return;
    const uint8_t st = d[0];
    if (st == 0xF1 && n >= 2) quarterFrame(d[1], at);
    else if (st == 0xF0) sysex(d, n, at);
    else if (st == 0xF8) clockTick(at);
    else if (st == 0xFA) clockStart(at, true);
    else if (st == 0xFB) clockStart(at, false);
    else if (st == 0xFC) clockStop(at);
    else if (st == 0xF2 && n >= 3) songPosition(d[1] | (d[2] << 7), at);
}

// MTC quarter frames: eight nibbles, piece 0 (frames low) … piece 7 (hours high + rate). A full time is known once
// all eight have arrived; it describes the frame at which piece 0 was sent, so playing forward it is two frames old.
void Receiver::quarterFrame(uint8_t byte, double at) {
    const int piece = (byte >> 4) & 7, nib = byte & 0x0F;
    useSource(Source::Mtc);
    lastMsgAt_ = at;
    const bool forward = piece == (lastQfIndex_ + 1) % 8;
    lastQfIndex_ = piece;
    qf_[size_t(piece)] = nib;
    qfSeen_ |= 1 << piece;
    if (piece == 7 && qfSeen_ == 0xFF) {
        const int fr = qf_[0] | (qf_[1] << 4), sc = qf_[2] | (qf_[3] << 4), mn = qf_[4] | (qf_[5] << 4);
        const int hr = qf_[6] | ((qf_[7] & 1) << 4);
        fps_ = kRates[(qf_[7] >> 1) & 3];
        const double sec = hr * 3600 + mn * 60 + sc + fr / fps_ + (forward ? 2 / fps_ : 0);
        // Re-anchor gently: a small drift is absorbed, a jump (locate) snaps.
        const double predicted = secondsAt(at);
        const bool wasRunning = running_;
        running_ = forward;
        rate_ = 1;
        if (!wasRunning || std::fabs(predicted - sec) > 0.25) setAnchor(sec, at);
        else setAnchor(predicted + (sec - predicted) * 0.2, at);
        if (!wasRunning && running_) ++stateVersion_;
    } else if (running_ && !forward) {
        // Pieces arriving backwards = rewinding: hold until the next full frame.
        setAnchor(secondsAt(at), at);
        running_ = false;
        ++stateVersion_;
    }
}

// MTC full frame (on locate / while stopped): F0 7F <dev> 01 01 hr mn sc fr F7.
// MMC: F0 7F <dev> 06 <cmd> …: 01 STOP · 02 PLAY · 03 DEFERRED PLAY · 09 PAUSE · 44 LOCATE (06 01 hr mn sc fr sf).
void Receiver::sysex(const uint8_t* d, size_t n, double at) {
    if (n >= 6 && d[1] == 0x7F && d[3] == 0x06) {
        const int cmd = d[4];
        lastMmcAt_ = at;
        if (cmd == 0x44 && n >= 12 && d[6] == 0x01) {
            const int hrByte = d[7];
            const double fps = kRates[(hrByte >> 5) & 3];
            setAnchor((hrByte & 0x1F) * 3600 + d[8] * 60 + d[9] + d[10] / fps, at);
            if (source_ == Source::Clock) ticks_ = std::round(anchorSec_ * (bpm_ > 0 ? bpm_ : 120) / 60 * kPpqn);
            ++locateVersion_;
        } else if (cmd == 0x02 || cmd == 0x03) {
            mmcPlay_ = true;
            // MMC drives the position itself unless a clock or timecode is streaming.
            if (source_ == Source::None || lastMsgAt_ == 0 || at - lastMsgAt_ > 300) useSource(Source::Mmc);
            if (source_ == Source::Mmc) { running_ = true; rate_ = 1; lastMsgAt_ = at; setAnchor(anchorSec_, at); }
            ++stateVersion_;
        } else if (cmd == 0x01 || cmd == 0x09) {
            mmcPlay_ = false;
            setAnchor(secondsAt(at), at);
            running_ = false;
            ++stateVersion_;
        }
        return;
    }
    if (n >= 10 && d[1] == 0x7F && d[3] == 0x01 && d[4] == 0x01) {
        const int hrByte = d[5];
        fps_ = kRates[(hrByte >> 5) & 3];
        const double sec = (hrByte & 0x1F) * 3600 + d[6] * 60 + d[7] + d[8] / fps_;
        useSource(Source::Mtc);
        running_ = false;
        qfSeen_ = 0;
        setAnchor(sec, at);
        ++stateVersion_;
        ++locateVersion_;
    }
}

void Receiver::clockTick(double at) {
    useSource(Source::Clock);
    lastMsgAt_ = at;
    // Tempo from the last two beats of ticks, smoothed.
    tickTimes_.push_back(at);
    if (tickTimes_.size() > size_t(kPpqn * 2 + 1)) tickTimes_.erase(tickTimes_.begin());
    if (tickTimes_.size() >= size_t(kPpqn + 1)) {
        const double span = (tickTimes_.back() - tickTimes_.front()) / double(tickTimes_.size() - 1);
        const double bpm = 60000.0 / (span * kPpqn);
        if (bpm > 20 && bpm < 400) bpm_ = bpm_ > 0 ? bpm_ + (bpm - bpm_) * 0.25 : bpm;
    }
    if (!running_) return;
    ticks_ += 1;
    rate_ = 1;
    const double sec = clockSeconds(ticks_);
    const double predicted = secondsAt(at);
    setAnchor(std::fabs(predicted - sec) > 0.2 ? sec : predicted + (sec - predicted) * 0.3, at);
}

void Receiver::clockStart(double at, bool fromTop) {
    useSource(Source::Clock);
    if (fromTop) ticks_ = 0;
    running_ = true;
    lastMsgAt_ = at;
    setAnchor(clockSeconds(ticks_), at);
    ++stateVersion_;
}

void Receiver::clockStop(double at) {
    setAnchor(secondsAt(at), at);
    running_ = false;
    ++stateVersion_;
}

// Song Position Pointer: sixteenth notes since the top (6 clock ticks each).
void Receiver::songPosition(int sixteenths, double at) {
    useSource(Source::Clock);
    ticks_ = sixteenths * 6.0;
    setAnchor(clockSeconds(ticks_), at);
    ++locateVersion_;
}

Position Receiver::position(double at) {
    if (running_ && source_ != Source::Mmc && lastMsgAt_ > 0 &&
        at - lastMsgAt_ > (source_ == Source::Mtc ? kMtcTimeoutMs : kClockTimeoutMs)) {
        setAnchor(secondsAt(lastMsgAt_), lastMsgAt_);
        running_ = false;
        ++stateVersion_;
    }
    Position p;
    p.seconds = secondsAt(at);
    const double bpm = bpm_ > 0 ? bpm_ : 120;
    if (source_ == Source::Clock)
        p.beats = running_ ? ticks_ / kPpqn + (at - anchorAt_) / 1000.0 * (bpm / 60) : ticks_ / kPpqn;
    else
        p.beats = p.seconds * bpm / 60;
    p.beats = std::max(0.0, p.beats);
    p.timecode = formatTimecode(p.seconds, fps_);
    p.bbt = formatBbt(p.beats, beatsPerBar_);
    p.running = running_;
    p.source = source_;
    p.fps = fps_;
    p.bpm = bpm_;
    p.receiving = (lastMsgAt_ > 0 && at - lastMsgAt_ < 1500) || (lastMmcAt_ > 0 && at - lastMmcAt_ < 1500);
    p.mmc = lastMmcAt_ > 0;
    return p;
}

std::vector<const Marker*> crossedMarkers(const std::vector<Marker>& list, double prev, double now, double maxStep) {
    std::vector<const Marker*> out;
    if (!(now > prev) || now - prev > maxStep) return out;
    for (const auto& m : list)
        if (m.time > prev && m.time <= now) out.push_back(&m);
    return out;
}

std::pair<const Marker*, const Marker*> markerContext(const std::vector<Marker>& sorted, double now) {
    const Marker* cur = nullptr;
    for (const auto& m : sorted) {
        if (m.time <= now) cur = &m;
        else return {cur, &m};
    }
    return {cur, nullptr};
}

}  // namespace maxdesk::hwsync
