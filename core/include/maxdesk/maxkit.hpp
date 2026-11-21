// MaxDesk core — portable .maxkit bundles (kit.json + deduplicated samples + optional printed pads).
#pragma once
#include <functional>
#include <map>
#include <string>

#include "maxdesk/audio_buffer.hpp"
#include "maxdesk/kit.hpp"
#include "maxdesk/print_engine.hpp"

namespace maxdesk {

struct MaxKitSaveOptions {
    bool includePrinted = true;    // renders each pad (LayerPolicy from print options) into printed/padNN.wav
    PrintOptions print;
    int sampleBitDepth = 24;       // bundled source layers
};

/// Resolves a PadLayer::sample (library path) to audio. Default: readAudioFile.
using LayerResolver = std::function<AudioBuffer(const PadLayer&)>;

/// Writes the archive. Layer `sample` fields are rewritten to archive paths; the originals go to `originalPath`.
void saveMaxKit(const std::string& path, const DrumKit& kit, const MaxKitSaveOptions& opt = {},
                const LayerResolver& resolve = {});

struct MaxKitBundle {
    DrumKit kit;                                   // layer.sample = archive path
    std::map<std::string, AudioBuffer> samples;    // archive path → audio (sources and printed)
    /// Loader that serves layers from the bundle (for printPad / audition).
    SampleLoader loader() const;
};
MaxKitBundle loadMaxKit(const std::string& path);

}  // namespace maxdesk
