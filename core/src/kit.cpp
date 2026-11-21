#include "maxdesk/kit.hpp"

#include <algorithm>

#include "maxdesk/audio_buffer.hpp"

namespace maxdesk {
namespace {
using json = nlohmann::ordered_json;

const char* layerModeId(LayerMode m) {
    switch (m) {
        case LayerMode::RoundRobin: return "round_robin";
        case LayerMode::Stack: return "stack";
        default: return "velocity";
    }
}
LayerMode layerModeFrom(const std::string& s) {
    if (s == "round_robin") return LayerMode::RoundRobin;
    if (s == "stack") return LayerMode::Stack;
    return LayerMode::Velocity;
}
template <class T>
T val(const json& j, const char* k, T def) { return j.contains(k) ? j.at(k).get<T>() : def; }
}  // namespace

const char* antiAliasId(BitcrushParams::AntiAlias a) {
    switch (a) {
        case BitcrushParams::AntiAlias::Gentle: return "gentle";
        case BitcrushParams::AntiAlias::Steep: return "steep";
        default: return "off";
    }
}
BitcrushParams::AntiAlias antiAliasFromId(const std::string& s) {
    if (s == "gentle") return BitcrushParams::AntiAlias::Gentle;
    if (s == "steep") return BitcrushParams::AntiAlias::Steep;
    return BitcrushParams::AntiAlias::Off;
}

int defaultPadNote(int pad) {
    // MPC-style chromatic from C1 (36): kick, snare, clap, closed hat, open hat, …
    return 36 + pad;
}

const char* padSourceId(PadSource s) { return s == PadSource::Synth ? "synth" : s == PadSource::Plugin ? "plugin" : "sample"; }
PadSource padSourceFromId(const std::string& s) { return s == "synth" ? PadSource::Synth : s == "plugin" ? PadSource::Plugin : PadSource::Sample; }

DrumKit::DrumKit() {
    for (int i = 0; i < kNumPads; ++i) {
        pads[size_t(i)].index = i;
        pads[size_t(i)].midiNote = defaultPadNote(i);
        pads[size_t(i)].name = "Pad " + std::to_string(i + 1);
    }
}

void DrumKit::addLayer(int padIdx, const PadLayer& layer) {
    if (padIdx < 0 || padIdx >= kNumPads) throw Error("pad index out of range");
    Pad& p = pads[size_t(padIdx)];
    if (int(p.layers.size()) >= kMaxLayers) throw Error("pad " + std::to_string(padIdx + 1) + " already has 4 layers");
    p.layers.push_back(layer);
    if (p.layerMode == LayerMode::Velocity) {
        const int n = int(p.layers.size());
        for (int i = 0; i < n; ++i) {
            p.layers[size_t(i)].velLo = 1 + (127 * i) / n;
            p.layers[size_t(i)].velHi = (127 * (i + 1)) / n;
        }
    }
}

void DrumKit::validate() const {
    for (const Pad& p : pads) {
        if (int(p.layers.size()) > kMaxLayers) throw Error("too many layers on pad " + std::to_string(p.index + 1));
        for (const PadLayer& l : p.layers)
            if (l.velLo < 1 || l.velHi > 127 || l.velLo > l.velHi) throw Error("bad velocity range on pad " + std::to_string(p.index + 1));
        if (p.edit.bitcrush.enabled && (p.edit.bitcrush.bits < 1 || p.edit.bitcrush.bits > 16)) throw Error("bitcrush bits must be 1..16");
        if (p.edit.bitcrush.enabled && (p.edit.bitcrush.bakePasses < 1 || p.edit.bitcrush.bakePasses > 4)) throw Error("bake passes must be 1..4");
    }
}

json kitToJson(const DrumKit& kit) {
    json j;
    j["format"] = "maxkit";
    j["version"] = "1.0.0";
    j["id"] = kit.id;
    j["name"] = kit.name;
    if (!kit.author.empty()) j["author"] = kit.author;
    j["createdBy"] = {{"app", kAppName}, {"version", kAppVersion}};
    j["tags"] = kit.tags;
    json pads = json::array();
    for (const Pad& p : kit.pads) {
        json jp;
        jp["index"] = p.index;
        jp["name"] = p.name;
        jp["midiNote"] = p.midiNote;
        if (!p.category.empty()) jp["category"] = p.category;
        jp["layerMode"] = layerModeId(p.layerMode);
        jp["chokeGroup"] = p.chokeGroup;
        jp["oneShot"] = p.oneShot;
        jp["play"] = {{"mode", p.chromatic ? "chromatic" : "one_shot"}, {"midiChannel", p.midiChannel}, {"rootNote", p.rootNote},
                      {"hold", p.hold == Pad::Hold::Loop ? "loop" : p.hold == Pad::Hold::Through ? "through" : "auto"}};
        json layers = json::array();
        for (const PadLayer& l : p.layers) {
            json jl = {{"sample", l.sample}, {"velocity", {l.velLo, l.velHi}}, {"gainDb", l.gainDb}, {"pan", l.pan}, {"tuneCents", l.tuneCents}};
            if (!l.pcmHash.empty()) jl["pcmHash"] = l.pcmHash;
            if (!l.originalPath.empty()) jl["originalPath"] = l.originalPath;
            layers.push_back(jl);
        }
        jp["layers"] = layers;
        if (p.source != PadSource::Sample)  // written only when routed, so sample banks stay byte-identical
            jp["source"] = {{"type", padSourceId(p.source)}, {"part", p.sourcePart}, {"note", p.sourceNote}};
        const PadEdit& e = p.edit;
        jp["edit"] = {
            {"pitchSemitones", e.pitchSemitones},
            {"pitchBend", {{"semitones", e.bendSemitones}, {"timeMs", e.bendTimeMs}}},
            {"trim", {{"start", e.trimStart}, {"end", e.trimEnd}}},
            {"reverse", e.reverse},
            {"decayMs", e.decayMs},
            {"transient", {{"punch", e.transient.punch}, {"sustain", e.transient.sustain}}},
            {"filter", {{"position", e.filter.position}, {"resonance", e.filter.resonance}, {"slope", e.filter.slope}}},
            {"harmonicTune", {{"enabled", e.harmonic.enabled},
                              {"mode", e.harmonic.mode == HarmonicTuneParams::Mode::TargetNote ? "target_note" : "nearest_semitone"},
                              {"targetNote", e.harmonic.targetNote}}},
            {"bitcrush", {{"enabled", e.bitcrush.enabled}, {"bits", e.bitcrush.bits}, {"sampleRateHz", e.bitcrush.rateHz},
                          {"nativeRate", e.bitcrush.nativeRate}, {"bakePasses", e.bitcrush.bakePasses},
                          {"downsample", e.bitcrush.downsample}, {"antiAlias", antiAliasId(e.bitcrush.antiAlias)}}},
            {"normalize", {{"mode", e.normalize.mode == NormalizeParams::Mode::Off ? "off" : e.normalize.mode == NormalizeParams::Mode::Rms ? "rms" : "peak"},
                           {"targetDb", e.normalize.targetDb}}},
        };
        if (!p.printed.empty()) jp["printed"] = p.printed;
        pads.push_back(jp);
    }
    j["pads"] = pads;
    return j;
}

DrumKit kitFromJson(const json& j) {
    if (val<std::string>(j, "format", "") != "maxkit") throw Error("not a maxkit manifest");
    const std::string ver = val<std::string>(j, "version", "0");
    if (ver.empty() || ver[0] != '1') throw Error("unsupported maxkit version " + ver);
    DrumKit kit;
    kit.id = val<std::string>(j, "id", "");
    kit.name = val<std::string>(j, "name", "");
    kit.author = val<std::string>(j, "author", "");
    if (j.contains("tags")) kit.tags = j["tags"].get<std::vector<std::string>>();
    for (const json& jp : j.at("pads")) {
        const int idx = jp.at("index").get<int>();
        if (idx < 0 || idx >= kNumPads) throw Error("pad index out of range in manifest");
        Pad& p = kit.pads[size_t(idx)];
        p.name = val<std::string>(jp, "name", p.name);
        p.midiNote = val<int>(jp, "midiNote", p.midiNote);
        p.category = val<std::string>(jp, "category", "");
        p.layerMode = layerModeFrom(val<std::string>(jp, "layerMode", "velocity"));
        p.chokeGroup = val<int>(jp, "chokeGroup", 0);
        p.oneShot = val<bool>(jp, "oneShot", true);
        if (jp.contains("play") && jp["play"].is_object()) {
            const json& pl = jp["play"];
            p.chromatic = val<std::string>(pl, "mode", "one_shot") == "chromatic";
            p.midiChannel = std::clamp(val<int>(pl, "midiChannel", 1), 1, 16);
            p.rootNote = std::clamp(val<int>(pl, "rootNote", 60), 0, 127);
            const std::string h = val<std::string>(pl, "hold", "auto");
            p.hold = h == "loop" ? Pad::Hold::Loop : h == "through" ? Pad::Hold::Through : Pad::Hold::Auto;
        }
        p.printed = val<std::string>(jp, "printed", "");
        if (jp.contains("source") && jp["source"].is_object()) {
            const json& so = jp["source"];
            p.source = padSourceFromId(val<std::string>(so, "type", "sample"));
            p.sourcePart = std::clamp(val<int>(so, "part", 0), 0, 15);
            p.sourceNote = std::clamp(val<int>(so, "note", 60), 0, 127);
        }
        for (const json& jl : jp.value("layers", json::array())) {
            PadLayer l;
            l.sample = jl.at("sample").get<std::string>();
            l.pcmHash = val<std::string>(jl, "pcmHash", "");
            l.originalPath = val<std::string>(jl, "originalPath", "");
            if (jl.contains("velocity")) { l.velLo = jl["velocity"][0].get<int>(); l.velHi = jl["velocity"][1].get<int>(); }
            l.gainDb = val<float>(jl, "gainDb", 0.f);
            l.pan = val<float>(jl, "pan", 0.f);
            l.tuneCents = val<float>(jl, "tuneCents", 0.f);
            p.layers.push_back(l);
        }
        if (jp.contains("edit")) {
            const json& je = jp["edit"];
            PadEdit& e = p.edit;
            e.pitchSemitones = val<float>(je, "pitchSemitones", 0.f);
            if (je.contains("pitchBend")) { e.bendSemitones = val<float>(je["pitchBend"], "semitones", 0.f); e.bendTimeMs = val<float>(je["pitchBend"], "timeMs", 0.f); }
            if (je.contains("trim")) { e.trimStart = val<uint64_t>(je["trim"], "start", 0); e.trimEnd = val<uint64_t>(je["trim"], "end", 0); }
            e.reverse = val<bool>(je, "reverse", false);
            e.decayMs = val<float>(je, "decayMs", 0.f);
            if (je.contains("transient")) { e.transient.punch = val<float>(je["transient"], "punch", 0.f); e.transient.sustain = val<float>(je["transient"], "sustain", 0.f); }
            if (je.contains("filter")) {
                e.filter.position = val<float>(je["filter"], "position", 0.f);
                e.filter.resonance = val<float>(je["filter"], "resonance", 0.1f);
                e.filter.slope = val<int>(je["filter"], "slope", 12);
            }
            if (je.contains("harmonicTune")) {
                const json& h = je["harmonicTune"];
                e.harmonic.enabled = val<bool>(h, "enabled", false);
                e.harmonic.mode = val<std::string>(h, "mode", "nearest_semitone") == "target_note" ? HarmonicTuneParams::Mode::TargetNote
                                                                                                   : HarmonicTuneParams::Mode::NearestSemitone;
                e.harmonic.targetNote = val<int>(h, "targetNote", 60);
            }
            if (je.contains("bitcrush")) {
                const json& b = je["bitcrush"];
                e.bitcrush.enabled = val<bool>(b, "enabled", false);
                e.bitcrush.bits = val<int>(b, "bits", 12);
                e.bitcrush.rateHz = val<double>(b, "sampleRateHz", 26040.0);
                e.bitcrush.nativeRate = val<bool>(b, "nativeRate", false);
                e.bitcrush.bakePasses = std::clamp(val<int>(b, "bakePasses", 1), 1, 4);
                e.bitcrush.downsample = val<bool>(b, "downsample", true);
                e.bitcrush.antiAlias = antiAliasFromId(val<std::string>(b, "antiAlias", "off"));
            }
            if (je.contains("normalize")) {
                const std::string m = val<std::string>(je["normalize"], "mode", "peak");
                e.normalize.mode = m == "off" ? NormalizeParams::Mode::Off : m == "rms" ? NormalizeParams::Mode::Rms : NormalizeParams::Mode::Peak;
                e.normalize.targetDb = val<float>(je["normalize"], "targetDb", -0.3f);
            }
        }
    }
    kit.validate();
    return kit;
}

}  // namespace maxdesk
