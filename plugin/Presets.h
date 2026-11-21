// The engine's preset bank, generated from the MAX Tracker Mini firmware v10 patches (tools/gen_presets.py).
#pragma once

namespace maxplug {

struct PresetBank {
    int count = 0, params = 0;
    const char* const* names = nullptr;
    const char* const* groups = nullptr;
    const float* values = nullptr;  // count x params, the engine's stored values (selector = option index)
};

const PresetBank& presets();

/// Output trim in dB per engine, so a typical preset of every plugin plays at about the same loudness.
float engineTrimDb();

}  // namespace maxplug
