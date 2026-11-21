#include "Presets.h"

#include <cstring>

namespace maxplug {
namespace {
#include MAX_PRESETS_INC
#include "trims.inc"
}  // namespace

const PresetBank& presets() {
    static const PresetBank b{kPresetCount, kPresetParams, kPresetNames, kPresetGroups, kPresetValues};
    return b;
}

float engineTrimDb() {
    for (const auto& t : kTrims)
        if (std::strcmp(t.kind, MAX_ENGINE_KIND) == 0) return t.db;
    return 0.f;
}

}  // namespace maxplug
