// MaxDesk core — STAGE-IR's impulse responses: the tracker's IR_RECIPES (lib/fxLab.js stageIrData), drawn the same
// way into float buffers so both apps convolve with the same IR.
#include "fx_pedal.hpp"

#include <map>
#include <mutex>

namespace maxdesk::fx::pedal {

namespace {

struct Eq { char type; double f, q, g; };  // 'l' low-pass · 'h' high-pass · 'p' peak
struct Recipe {
    const char* name;
    std::vector<Eq> eq;
    double len;
    std::vector<std::pair<double, double>> refl;
    bool tail = false;
    double tailDecay = 0, comb = 0, fb = 0;
};

const std::vector<Recipe>& recipes() {
    static const std::vector<Recipe> r = {
        {"SP-1200 INPUT", {{'h', 30, 0.7, 0}, {'l', 11500, 0.8, 0}, {'p', 120, 0.9, 2.5}, {'p', 3000, 0.8, 1.5}}, 0.05, {}},
        {"S950 INPUT", {{'h', 25, 0.7, 0}, {'l', 16000, 0.7, 0}, {'p', 200, 0.8, 1.5}, {'p', 9000, 0.7, -1.5}}, 0.05, {}},
        {"MPC60 INPUT", {{'h', 35, 0.7, 0}, {'l', 15000, 0.7, 0}, {'p', 90, 0.9, 2}, {'p', 6000, 0.8, -1}}, 0.05, {}},
        {"DESK PREAMP", {{'h', 20, 0.7, 0}, {'p', 60, 0.7, 2}, {'p', 10000, 0.5, 1.5}, {'p', 2500, 1, 0.8}}, 0.04, {}},
        {"CASSETTE DECK", {{'h', 40, 0.7, 0}, {'l', 9500, 0.8, 0}, {'p', 90, 1.1, 3}, {'p', 4000, 1, 1}}, 0.05, {{0.7, 0.08}}},
        {"BROKEN TAPE", {{'h', 80, 0.8, 0}, {'l', 6000, 1.2, 0}, {'p', 100, 1.3, 4}, {'p', 2200, 3, -9}}, 0.08, {{1.1, 0.3}, {2.3, -0.2}, {6.8, 0.15}}},
        {"RADIO SPEAKER", {{'h', 350, 1, 0}, {'l', 4500, 1.2, 0}, {'p', 1500, 1.5, 6}}, 0.06, {{1.3, 0.35}, {2.9, 0.2}, {4.4, 0.12}}},
        {"TELEPHONE", {{'h', 400, 1.2, 0}, {'h', 400, 1.2, 0}, {'l', 3200, 1.2, 0}, {'l', 3200, 1.2, 0}, {'p', 1800, 1.2, 4}}, 0.05, {}},
        {"MEGAPHONE", {{'h', 600, 1.4, 0}, {'l', 4000, 1.4, 0}, {'p', 2000, 2.5, 8}, {'p', 1100, 3, 4}}, 0.08, {{0.9, 0.45}, {1.8, 0.3}, {2.7, 0.2}}},
        {"GUITAR CAB 1\xC3\x97" "12", {{'h', 80, 0.9, 0}, {'l', 5500, 1.3, 0}, {'l', 6500, 0.9, 0}, {'p', 2500, 2, 5}, {'p', 400, 1.4, -5}, {'p', 110, 1.2, 3}}, 0.06, {{0.6, 0.25}, {1.5, 0.12}}},
        {"CAB 4\xC3\x97" "12", {{'h', 70, 0.9, 0}, {'l', 4800, 1.3, 0}, {'l', 5800, 0.9, 0}, {'p', 120, 1.1, 4}, {'p', 2000, 1.6, 4}, {'p', 600, 1.2, -3}}, 0.07, {{0.8, 0.3}, {1.9, 0.2}, {3.1, 0.1}}},
        {"CARDBOARD BOX", {{'h', 150, 1, 0}, {'l', 7000, 1, 0}, {'p', 700, 2.5, 6}}, 0.05, {{0.5, 0.5}, {1.1, 0.4}, {1.7, 0.35}, {2.4, 0.3}, {3.2, 0.2}, {4.1, 0.15}}},
        {"SPRING TANK", {{'h', 120, 0.8, 0}, {'l', 4200, 1, 0}}, 1.8, {}, true, 2.6, 29, 0.55},
        {"SMALL ROOM", {{'h', 60, 0.7, 0}, {'l', 9000, 0.7, 0}}, 0.5, {{3.1, 0.5}, {5.3, 0.4}, {7.9, 0.3}, {11.2, 0.25}}, true, 9, 0, 0},
        {"PLATE", {{'h', 150, 0.7, 0}, {'p', 6000, 0.6, 2}}, 2, {}, true, 2.2, 0, 0},
        {"CLEAN", {}, 0.01, {}},
    };
    return r;
}

// lib/fxLab.js biquad + runBiquad: double state, the buffer rounded to float on every pass.
void runEq(std::vector<float>& d, const Eq& e, double sr) {
    const double A = std::pow(10.0, e.g / 40), w = (2 * kPi * e.f) / sr, cs = std::cos(w), al = std::sin(w) / (2 * e.q);
    double b0, b1, b2, a0, a1, a2;
    if (e.type == 'l') { b0 = (1 - cs) / 2; b1 = 1 - cs; b2 = b0; a0 = 1 + al; a1 = -2 * cs; a2 = 1 - al; }
    else if (e.type == 'h') { b0 = (1 + cs) / 2; b1 = -(1 + cs); b2 = b0; a0 = 1 + al; a1 = -2 * cs; a2 = 1 - al; }
    else { b0 = 1 + al * A; b1 = -2 * cs; b2 = 1 - al * A; a0 = 1 + al / A; a1 = -2 * cs; a2 = 1 - al / A; }
    b0 /= a0; b1 /= a0; b2 /= a0; a1 /= a0; a2 /= a0;
    double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    for (auto& v : d) {
        const double x = v, y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1; x1 = x; y2 = y1; y1 = y; v = float(y);
    }
}

}  // namespace

const std::vector<std::string>& stageIrNames() {
    static const std::vector<std::string> n = [] { std::vector<std::string> v; for (const auto& r : recipes()) v.push_back(r.name); return v; }();
    return n;
}

std::array<std::vector<float>, 2> stageIrData(int index, double sr) {
    static std::mutex mu;
    static std::map<std::pair<int, int>, std::array<std::vector<float>, 2>> cache;
    const auto& all = recipes();
    const Recipe& R = all[size_t(std::clamp(index, 0, int(all.size()) - 1))];
    {
        std::lock_guard<std::mutex> lk(mu);
        if (auto it = cache.find({index, int(sr)}); it != cache.end()) return it->second;
    }
    const size_t len = size_t(std::max(64.0, jround(sr * R.len)));
    std::array<std::vector<float>, 2> out{std::vector<float>(len, 0.f), std::vector<float>(len, 0.f)};
    for (int ch = 0; ch < 2; ++ch) {
        auto& d = out[size_t(ch)];
        d[0] = 1;
        for (const auto& [ms, g] : R.refl) {
            const double i = jround((ms * (1 + ch * 0.07) * sr) / 1000);
            if (i < double(len)) d[size_t(i)] = float(double(d[size_t(i)]) + g);
        }
        if (R.tail) {
            uint32_t s = uint32_t(17 + ch * 31);
            if (!s) s = 1;
            const size_t comb = R.comb > 0 ? size_t(jround((R.comb + ch * 3.7) * sr / 1000)) : 0;
            for (size_t i = 1; i < len; ++i) {
                const double t = double(i) / sr;
                s = s * 1664525u + 1013904223u;
                const double n = s / 4294967296.0 * 2 - 1;
                d[i] = float(double(d[i]) + (n * std::exp(-t * R.tailDecay) * 0.35 + (comb && i >= comb ? double(d[i - comb]) * R.fb : 0)));
            }
        }
        for (const auto& e : R.eq) runEq(d, e, sr);
    }
    double e = 0;
    for (const auto& d : out) for (float v : d) e += double(v) * v;
    const double g = 1 / std::sqrt(std::max(1e-9, e / 2));
    for (auto& d : out) for (auto& v : d) v = float(v * g);
    std::lock_guard<std::mutex> lk(mu);
    return cache.emplace(std::make_pair(index, int(sr)), out).first->second;
}

}  // namespace maxdesk::fx::pedal
