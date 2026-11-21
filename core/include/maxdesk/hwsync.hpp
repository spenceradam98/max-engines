// MaxDesk core — HARDWARE SYNC: follow an external transport, the TASCAM DP-01 / DP-01FX through a USB-MIDI
// interface or any DAW sending MIDI Clock (+ Song Position Pointer), MTC (quarter frames + full-frame SysEx) or MMC
// (play / stop / locate). A port of MAX Tracker's dp01Sync.js: every source becomes one running position that is
// extrapolated between messages, so a display or a chase loop reads it smoothly.
//
// Not thread-safe on its own: the app feeds it from the MIDI thread and reads it on the message thread under a lock.
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace maxdesk::hwsync {

enum class Source { None, Mtc, Clock, Mmc };
const char* sourceName(Source s);  // "MTC", "MIDI CLOCK", "MMC", "NO SIGNAL"

struct Position {
    double seconds = 0, beats = 0;
    std::string timecode, bbt;
    bool running = false;
    Source source = Source::None;
    double fps = 30, bpm = 0;  // bpm 0 = not measured
    bool receiving = false, mmc = false;
};

/// "HH:MM:SS:FF" at fps (29.97 is drop-frame, shown with ';').
std::string formatTimecode(double seconds, double fps = 30);
/// "BBB.B.TT" (1-based bars and beats, 24 ticks per beat).
std::string formatBbt(double beats, int beatsPerBar = 4);
/// "HH:MM:SS:FF" / "HH:MM:SS" / "MM:SS" / "SS.s" → seconds; false when it doesn't parse.
bool parseTime(const std::string& text, double fps, double& seconds);

class Receiver {
public:
    explicit Receiver(int beatsPerBar = 4) : beatsPerBar_(beatsPerBar) { reset(0); }
    void reset(double nowMs);
    /// One complete MIDI message (status byte first; SysEx F0 … F7) received at `atMs` (a steady millisecond clock).
    void handle(const uint8_t* data, size_t size, double atMs);
    /// Position as of `atMs`; also notices a master that went quiet without a STOP.
    Position position(double atMs);
    /// Bumped on every start / stop / source change and on every locate: a chase loop compares them.
    uint32_t stateVersion() const { return stateVersion_; }
    uint32_t locateVersion() const { return locateVersion_; }
    Source source() const { return source_; }
    double fps() const { return fps_; }

private:
    double secondsAt(double at) const { return running_ ? anchorSec_ + (at - anchorAt_) / 1000.0 * rate_ : anchorSec_; }
    void setAnchor(double sec, double at) { anchorSec_ = sec < 0 ? 0 : sec; anchorAt_ = at; }
    void useSource(Source s) { if (source_ != s) { source_ = s; ++stateVersion_; } }
    void quarterFrame(uint8_t byte, double at);
    void sysex(const uint8_t* d, size_t n, double at);
    void clockTick(double at);
    void clockStart(double at, bool fromTop);
    void clockStop(double at);
    void songPosition(int sixteenths, double at);
    double clockSeconds(double ticks) const { return ticks / 24.0 * (60.0 / (bpm_ > 0 ? bpm_ : 120.0)); }

    int beatsPerBar_ = 4;
    Source source_ = Source::None;
    bool mmcPlay_ = false, running_ = false;
    double lastMmcAt_ = 0, anchorSec_ = 0, anchorAt_ = 0, rate_ = 1, lastMsgAt_ = 0;
    double fps_ = 30;
    std::array<int, 8> qf_{};
    int qfSeen_ = 0, lastQfIndex_ = -1;
    double ticks_ = 0, bpm_ = 0;
    std::vector<double> tickTimes_;
    uint32_t stateVersion_ = 0, locateVersion_ = 0;
};

// ---- markers ---------------------------------------------------------------------------------------------------
struct Marker { std::string id, label; double time = 0; };
/// Markers the playhead passed going forward between two readings (a jump crosses nothing).
std::vector<const Marker*> crossedMarkers(const std::vector<Marker>& list, double prev, double now, double maxStep = 1);
/// The marker the playhead is in (last at or before `now`) and the next one; nullptr when none.
std::pair<const Marker*, const Marker*> markerContext(const std::vector<Marker>& sorted, double now);

}  // namespace maxdesk::hwsync
