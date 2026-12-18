// The shared MAX theme library for C++ (plugins, MaxSample, firmware tools). No JUCE needed.
// Every theme from MAX Tracker (pages 1-2), Tracker Mini (pages 3-5), MaxSample and the MAX plugins (page 6) and the
// VSTs project's ReaPack scripts: Control Hub, Sample Browser, Automation Lab, MAX49 Bridge (pages 7-10), with every
// colour resolved exactly as the tracker's applyTheme() resolves it. The table is generated from themes/max-themes.json
// (tools/gen_themes.mjs); colours are 0xAARRGGBB.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>

namespace maxthemes {

struct Theme {
    const char* id;
    const char* name;
    int page;  // 1-2 MAX Tracker, 3-5 Tracker Mini, 6 MaxSample + plugins, 7-10 Control Hub ReaPacks
    uint32_t bg, panel, line, deep, accent, accent2;
    uint32_t btnBg, btnFg, btnLine, onBg, onFg, hdrBg, hdrFg;
    uint32_t statusBg, statusFg, keyBg, keyIn, keyFg, faderBg, grip;
    uint32_t pads[4], leds[3];
    float radius;      // px
    bool bevel;        // raised 3D buttons
    float scan;        // scanline strength, 0 = none
    const char* font;  // comma-separated family names, first installed wins; "" = system / monospace
    bool mono;
    int weight;
    bool italic;
};

inline const Theme kThemes[] = {
#include "MaxThemes.inc"
};
constexpr int kNumThemes = int(sizeof(kThemes) / sizeof(kThemes[0]));
constexpr int kNumPages = 10;

inline const char* pageName(int page) {
    switch (page) {
        case 1: return "MAX Tracker 1";
        case 2: return "MAX Tracker 2";
        case 3: return "Tracker Mini 1";
        case 4: return "Tracker Mini 2";
        case 5: return "Tracker Mini 3";
        case 6: return "MaxSample + VSTs";
        case 7: return "Control Hub 1";
        case 8: return "Control Hub 2";
        case 9: return "Control Hub 3";
        default: return "Control Hub 4";
    }
}

/// Index of a theme id, or -1. "gameboy" saved by the tracker's page 2 picker is "gameboy-2" here.
inline int indexOf(const char* id) {
    if (id == nullptr) return -1;
    for (int i = 0; i < kNumThemes; ++i)
        if (std::strcmp(kThemes[i].id, id) == 0) return i;
    if (std::strcmp(id, "maxdesk") == 0) return indexOf("crt");  // MaxDesk 0.2 settings
    return -1;
}

/// The tracker's mix(): blend a toward b by t, per channel, rounded.
inline uint32_t mix(uint32_t a, uint32_t b, float t) {
    auto ch = [t](uint32_t x, uint32_t y) {
        const float v = float(x) + (float(y) - float(x)) * t + 0.5f;
        return uint32_t(v < 0 ? 0 : v > 255 ? 255 : v);
    };
    return 0xff000000u | ch((a >> 16) & 255, (b >> 16) & 255) << 16 | ch((a >> 8) & 255, (b >> 8) & 255) << 8 | ch(a & 255, b & 255);
}

/// Relative luminance 0-1 (sRGB, WCAG).
inline float luminance(uint32_t c) {
    auto lin = [](uint32_t v) {
        const float s = float(v) / 255.f;
        return s <= 0.03928f ? s / 12.92f : float(std::pow((s + 0.055) / 1.055, 2.4));
    };
    return 0.2126f * lin((c >> 16) & 255) + 0.7152f * lin((c >> 8) & 255) + 0.0722f * lin(c & 255);
}
inline float contrast(uint32_t a, uint32_t b) {
    const float x = luminance(a), y = luminance(b);
    return x > y ? (x + 0.05f) / (y + 0.05f) : (y + 0.05f) / (x + 0.05f);
}

/// Body text for the theme's background: the button text if it reads on the background, otherwise the header or
/// status text, otherwise near-black / near-white.
inline uint32_t textOn(const Theme& t) {
    for (uint32_t c : {t.btnFg, t.hdrFg, t.statusFg})
        if (contrast(c, t.bg) >= 4.5f) return c;
    return luminance(t.bg) > 0.35f ? 0xff141414u : 0xffe6e8eeu;
}

}  // namespace maxthemes
