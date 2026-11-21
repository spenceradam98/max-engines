// MaxDesk core — drum rhythm generator (MC-303 style): five styles over a 16-step bar, seeded and reproducible, with the
// note numbers of the General MIDI / GS map (MC-303 kits) or the RD-9.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace maxdesk::rhythm {

enum class Family { Kick, Snare, Ghost, Rim, Clap, CHat, OHat, Crash, Ride, Perc, kCount };

struct Style { const char* id; const char* name; };
const std::vector<Style>& styles();   // techno, jungle, dub, house, break

struct Options {
    int density = 70;    // 0..127: how many optional hits
    int ghosts = 45;     // 0..127: ghost-note loudness
    int swing = 0;       // 0..100: off-beat 16ths pushed late
    int bars = 1;        // 1..4
    uint32_t seed = 1;
};

struct Event {
    int step = 0;        // 16th-note step
    Family family = Family::Kick;
    int vel = 100;       // 1..127
    int shift = 0;       // micro-timing, percent of a step (late > 0)
};

struct Result { std::vector<Event> events; int span = 16; };

Result generate(const std::string& style, const Options& o);

/// Kits of the MC-303 (Program Change 1..12 on the drum channel).
int kitCount();
const char* kitId(int i);
const char* kitName(int i);
/// MIDI note of a family for an engine ("mc303": by kit; "rd9" and anything else: the 909-style map).
int noteFor(const std::string& engineKind, int kit, Family f);

}  // namespace maxdesk::rhythm
