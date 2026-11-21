#include "maxdesk/rhythm.hpp"

#include <algorithm>
#include <cmath>

namespace maxdesk::rhythm {

namespace {

struct Rnd {
    uint32_t a;
    explicit Rnd(uint32_t seed) : a(seed ? seed : 0x9e3779b9u) {}
    double operator()() {
        a += 0x6d2b79f5u;
        uint32_t t = a;
        t = (t ^ (t >> 15)) * (t | 1u);
        t ^= t + (t ^ (t >> 7)) * (t | 61u);
        return double(t ^ (t >> 14)) / 4294967296.0;
    }
};

struct KitDef { const char* id; const char* name; int v[size_t(Family::kCount)]; };
// kick, snare, ghost, rim, clap, chat, ohat, crash, ride, perc
const KitDef kKits[] = {
    {"tr808", "TR-808", {36, 38, 38, 37, 39, 42, 46, 49, 51, 56}},
    {"tr909", "TR-909", {36, 40, 38, 37, 39, 42, 46, 49, 51, 56}},
    {"tr606", "TR-606", {36, 38, 38, 37, 39, 42, 46, 49, 51, 56}},
    {"cr78", "CR-78", {35, 38, 38, 37, 39, 42, 46, 49, 51, 56}},
    {"techno", "TECHNO", {36, 40, 40, 37, 39, 42, 46, 49, 51, 56}},
    {"jungle", "JUNGLE / D&B", {36, 40, 38, 37, 39, 42, 46, 49, 51, 58}},
    {"house", "HOUSE", {36, 38, 38, 37, 39, 44, 46, 49, 51, 54}},
    {"hiphop", "HIP-HOP", {35, 40, 38, 37, 39, 42, 46, 57, 51, 56}},
    {"electro", "ELECTRO", {36, 40, 38, 37, 39, 42, 46, 49, 51, 58}},
    {"breakbeat", "BREAKBEAT", {36, 38, 40, 37, 39, 42, 46, 57, 51, 70}},
    {"rock", "ROCK", {35, 38, 40, 37, 39, 42, 46, 49, 51, 56}},
    {"dub", "DUB / ROOTS", {35, 38, 40, 37, 39, 44, 46, 52, 53, 67}},
};

void add(std::vector<Event>& out, int step, Family f, int vel) { out.push_back({step, f, std::clamp(vel, 1, 127), 0}); }

std::vector<Event> bar(const std::string& style, const Options& o, Rnd& rnd) {
    using F = Family;
    std::vector<Event> out;
    const double dens = std::clamp(o.density, 0, 127) / 127.0;
    const int ghost = std::max(1, int(std::lround(std::clamp(o.ghosts, 0, 127) / 127.0 * 70)));
    auto at = [&](double p) { return rnd() < p; };
    if (style == "techno" || style == "house") {
        for (int s = 0; s < 16; s += 4) add(out, s, F::Kick, s == 0 ? 127 : 112);
        add(out, 4, F::Clap, 104);
        add(out, 12, F::Clap, 104);
        for (int s = 2; s < 16; s += 4) add(out, s, F::OHat, 82);
        for (int s = 0; s < 16; ++s) {
            if (s % 4 == 2) continue;
            add(out, s, F::CHat, s % 4 == 0 ? 104 : 46 + int(std::lround(38.0 * (s % 4) / 3)));
        }
        if (style == "techno" && at(0.35 + dens * 0.4)) add(out, 14, F::Perc, 78);
        if (style == "house" && at(0.4 + dens * 0.4)) add(out, 6, F::Perc, 66);
        if (at(0.3 + dens * 0.3)) add(out, 0, F::Crash, 96);
    } else if (style == "jungle" || style == "break") {
        const std::vector<int> kicks = style == "jungle" ? std::vector<int>{0, 10} : std::vector<int>{0, 10, 3};
        for (size_t i = 0; i < kicks.size(); ++i) add(out, kicks[i], F::Kick, i == 0 ? 124 : 108);
        add(out, 4, F::Snare, 118);
        add(out, 12, F::Snare, 118);
        for (int s : {3, 7, 11, 14, 15})
            if (at(0.45 + dens * 0.45)) add(out, s, F::Ghost, ghost + int(std::lround(rnd() * 18)));
        for (int s = 0; s < 16; ++s) {
            if (s % 2 == 0) add(out, s, F::CHat, s % 4 == 0 ? 96 : 62);
            else if (at(0.35 + dens * 0.5)) add(out, s, F::CHat, 40 + int(std::lround(rnd() * 26)));
        }
        if (at(0.5)) add(out, 6, F::OHat, 70);
        if (style == "jungle" && at(0.35 + dens * 0.4)) add(out, 14, F::Rim, 84);
        if (style == "break" && at(0.5)) { add(out, 13, F::Snare, 92); add(out, 15, F::Snare, 78); }
    } else {
        add(out, 8, at(0.5 + dens * 0.4) ? F::Clap : F::Rim, 112);
        if (at(0.55)) add(out, 0, F::Kick, 104);
        if (at(0.5)) add(out, 8, F::Kick, 96);
        if (at(0.3 + dens * 0.4)) add(out, 14, F::Kick, 88);
        for (int s : {2, 6, 10, 14}) add(out, s, F::CHat, 58);
        for (int s : {4, 12})
            if (at(0.5 + dens * 0.4)) add(out, s, F::OHat, 74);
        if (at(0.35 + dens * 0.5)) add(out, 6, F::Perc, 72);
        if (at(0.3)) add(out, 10, F::Perc, 64);
        if (at(0.25 + dens * 0.3)) add(out, 0, F::Crash, 88);
    }
    const int sw = std::clamp(o.swing, 0, 100);
    if (sw > 0)
        for (auto& e : out)
            if (e.step % 2 == 1) e.shift = sw / 3;
    return out;
}

}  // namespace

const std::vector<Style>& styles() {
    static const std::vector<Style> s = {{"techno", "TECHNO"}, {"jungle", "JUNGLE / D&B"}, {"dub", "DUB / ONE-DROP"}, {"house", "HOUSE"}, {"break", "BREAKBEAT"}};
    return s;
}

Result generate(const std::string& style, const Options& o) {
    Rnd rnd(o.seed);
    const int bars = std::clamp(o.bars, 1, 4);
    Result r;
    for (int b = 0; b < bars; ++b)
        for (auto e : bar(style, o, rnd)) {
            e.step += b * 16;
            r.events.push_back(e);
        }
    if (bars > 1 && (style == "jungle" || style == "break"))
        for (int i = 0; i < 3; ++i)
            if (rnd() < 0.55) add(r.events, (bars - 1) * 16 + 13 + i, Family::Snare, 70 + i * 12);
    r.span = bars * 16;
    r.events.erase(std::remove_if(r.events.begin(), r.events.end(), [&](const Event& e) { return e.step >= r.span; }), r.events.end());
    return r;
}

int kitCount() { return int(sizeof kKits / sizeof *kKits); }
const char* kitId(int i) { return kKits[std::clamp(i, 0, kitCount() - 1)].id; }
const char* kitName(int i) { return kKits[std::clamp(i, 0, kitCount() - 1)].name; }

int noteFor(const std::string& kind, int kit, Family f) {
    const auto& k = kKits[kind == "mc303" ? std::clamp(kit, 0, kitCount() - 1) : 1];
    int n = k.v[size_t(f)];
    if (kind == "rd9") {  // the RD-9 has no toms-as-perc or cowbell: percussion lands on the high tom, the ride/crash on its cymbals
        if (f == Family::Perc) n = 50;
        if (f == Family::Ride) n = 51;
    }
    return n;
}

}  // namespace maxdesk::rhythm
