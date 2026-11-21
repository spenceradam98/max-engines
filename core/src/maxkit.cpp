#include "maxdesk/maxkit.hpp"

#include <cctype>
#include <cstdio>
#include <filesystem>

#include "maxdesk/fingerprint.hpp"
#include "maxdesk/wav_io.hpp"
#include "maxdesk/zip.hpp"

namespace fs = std::filesystem;

namespace maxdesk {
namespace {
std::string safeName(const std::string& s) {
    std::string o;
    for (char c : s) o.push_back(std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' ? c : '_');
    if (o.size() > 40) o.resize(40);
    return o.empty() ? "sample" : o;
}
}  // namespace

void saveMaxKit(const std::string& path, const DrumKit& kitIn, const MaxKitSaveOptions& opt, const LayerResolver& resolveIn) {
    kitIn.validate();
    const LayerResolver resolve = resolveIn ? resolveIn : [](const PadLayer& l) { return readAudioFile(l.sample); };
    DrumKit kit = kitIn;
    ZipWriter zip;
    std::map<std::string, std::string> hashToArchive;   // dedupe identical audio across layers/pads
    std::map<std::string, AudioBuffer> cache;           // archive path → audio (for printing)
    WavEncodeOptions wo;
    wo.bitDepth = opt.sampleBitDepth;

    for (Pad& pad : kit.pads) {
        for (PadLayer& l : pad.layers) {
            if (l.sample.rfind("samples/", 0) == 0 && cache.count(l.sample)) continue;
            AudioBuffer a = resolve(l);
            const std::string h = hex64(pcmHash(a));
            if (l.originalPath.empty()) l.originalPath = l.sample;
            l.pcmHash = h;
            auto it = hashToArchive.find(h);
            if (it == hashToArchive.end()) {
                const std::string arc = "samples/" + h + "_" + safeName(fs::u8path(l.originalPath).stem().u8string()) + ".wav";
                zip.add(arc, encodeWav(a, wo));
                hashToArchive[h] = arc;
                cache[arc] = std::move(a);
                l.sample = arc;
            } else {
                l.sample = it->second;
            }
        }
    }
    if (opt.includePrinted) {
        const SampleLoader fromCache = [&](const PadLayer& l) { return cache.at(l.sample); };
        for (Pad& pad : kit.pads) {
            if (pad.layers.empty()) continue;
            PrintOptions po = opt.print;
            if (po.layerPolicy == PrintOptions::LayerPolicy::Each) po.layerPolicy = PrintOptions::LayerPolicy::Auto;
            PrintReport rep;
            const auto printed = printPad(pad, fromCache, po, &rep);
            if (printed.empty()) continue;
            char name[32];
            std::snprintf(name, sizeof name, "printed/pad%02d.wav", pad.index + 1);
            WavEncodeOptions pw;
            pw.bitDepth = 16;
            pw.dither = !rep.crushed;
            zip.add(name, encodeWav(printed[0], pw));
            pad.printed = name;
        }
    }
    auto manifest = kitToJson(kit);
    manifest["print"] = {{"sampleRate", opt.print.outputRate}, {"normalizeTargetDb", opt.print.finalPeakDb},
                         {"layerPolicy", opt.print.layerPolicy == PrintOptions::LayerPolicy::Mix ? "mix"
                                         : opt.print.layerPolicy == PrintOptions::LayerPolicy::Each ? "each" : "loudest"}};
    zip.add("kit.json", manifest.dump(2) + "\n");
    writeFileAtomic(path, zip.finish());
}

SampleLoader MaxKitBundle::loader() const {
    return [this](const PadLayer& l) {
        const auto it = samples.find(l.sample);
        if (it == samples.end()) throw Error("layer sample not in bundle: " + l.sample);
        return it->second;
    };
}

MaxKitBundle loadMaxKit(const std::string& path) {
    ZipReader zip(readFileBytes(path));
    if (!zip.has("kit.json")) throw Error("not a .maxkit (kit.json missing)");
    const auto mj = zip.read("kit.json");
    MaxKitBundle b;
    b.kit = kitFromJson(nlohmann::ordered_json::parse(mj.begin(), mj.end()));
    for (const std::string& n : zip.names()) {
        if (n.size() < 4 || n.substr(n.size() - 4) != ".wav") continue;
        const auto bytes = zip.read(n);
        b.samples[n] = decodeWav(bytes.data(), bytes.size());
    }
    for (const Pad& p : b.kit.pads)
        for (const PadLayer& l : p.layers)
            if (!b.samples.count(l.sample)) throw Error("kit references missing sample " + l.sample);
    return b;
}

}  // namespace maxdesk
