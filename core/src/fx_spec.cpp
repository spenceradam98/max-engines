// MaxDesk core — FX parameter tables, presets, tracker JSON and MIDI learn targets (see fx.hpp).
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "maxdesk/fx.hpp"
#include "fx_pedal.hpp"

namespace maxdesk::fx {

using json = nlohmann::ordered_json;

namespace {

ParamSpec knob(const char* id, const char* label, float lo, float hi, float def, const char* unit = "", bool log = false,
               float step = 1, const char* hint = "") {
    ParamSpec p;
    p.id = id; p.label = label; p.min = lo; p.max = hi; p.def = def; p.unit = unit; p.log = log; p.step = step; p.hint = hint;
    return p;
}
ParamSpec pct(const char* id, const char* label, float lo, float hi, float def, const char* hint = "") {
    ParamSpec p = knob(id, label, lo, hi, def, "", false, 0, hint);
    p.pct = true;
    return p;
}
ParamSpec sel(const char* id, const char* label, std::vector<std::string> options, int def, const char* hint = "",
              std::vector<std::string> ids = {}) {
    ParamSpec p;
    p.id = id; p.label = label; p.min = 0; p.max = float(options.size() - 1); p.def = float(def); p.step = 1; p.hint = hint;
    p.options = std::move(options);
    p.optionIds = std::move(ids);
    return p;
}

ParamSpec swc(const char* id, const char* label, bool def, const char* hint = "") {
    ParamSpec p = sel(id, label, {"OFF", "ON"}, def ? 1 : 0, hint);
    p.sw = true;
    return p;
}

std::vector<BlockSpec> buildSpecs() {
    std::vector<BlockSpec> s(kBlockCount);
    s[Vcf] = {"vcf", "FILTER", "FLT", 0xff9ce85a, {
        sel("model", "MODEL", {"MOOG LADDER", "DIODE LADDER", "SEM STATE-VARIABLE", "MS-20", "OTA CASCADE", "BUCHLA LOW-PASS GATE"}, 0, "",
            {"moog", "diode", "sem", "ms20", "ota", "lpg"}),
        knob("cutoff", "CUTOFF", 20, 20000, 2000, "Hz", true, 0),
        pct("reso", "RESONANCE", 0, 1, 0.2f),
        pct("drive", "DRIVE", 0, 1, 0.1f),
        pct("mode", "MODE", 0, 1, 0),
        pct("env", "ENV FOLLOW", -1, 1, 0, "The track's own level opens (or closes) the filter"),
        knob("lfoRate", "LFO RATE", 0.05f, 20, 1, "Hz", true, 0),
        pct("lfoDepth", "LFO DEPTH", 0, 1, 0),
        pct("strike", "STRIKE", 0, 1, 0.8f, "How hard each note pings the low-pass gate"),
        knob("decay", "VACTROL DECAY", 0.02f, 3, 0.4f, "s", true, 0),
        pct("mix", "MIX", 0, 1, 1),
    }};
    s[ADrive] = {"adrive", "ANALOG DRIVE", "ADRV", 0xffff6a3d, {
        sel("mode", "CIRCUIT", {"DIODE", "TRANSISTOR", "TUBE", "FUZZ"}, 0, "DIODE soft clip · TRANSISTOR crunch · TUBE even harmonics · FUZZ square-up"),
        knob("drive", "DRIVE", 0, 100, 40, "%"),
        knob("bias", "BIAS", 0, 100, 20, "%", false, 1, "Asymmetry: more even harmonics, a sagging attack"),
        knob("tone", "TONE", 400, 16000, 5200, "Hz", true),
        knob("lowCut", "LOW CUT", 20, 800, 60, "Hz", true, 1, "Tightens the low end going into the clipper"),
        knob("mix", "MIX", 0, 100, 100, "%"),
        knob("level", "OUTPUT", -24, 6, -4, "dB"),
    }};
    s[Tape] = {"tape", "TAPE SATURATION", "TAPE", 0xffd9a45a, {
        sel("speed", "TAPE SPEED", {"7.5 IPS", "15 IPS", "30 IPS"}, 1, "Slower tape: a bigger head bump and an earlier top-end roll-off"),
        knob("drive", "INPUT", 0, 100, 45, "%"),
        knob("glue", "COMPRESSION", 0, 100, 35, "%", false, 1, "How hard the tape squashes peaks"),
        knob("bias", "BIAS", 0, 100, 50, "%", false, 1, "Under-bias: brighter and grittier · over-bias: darker and smoother"),
        knob("wow", "WOW", 0, 100, 10, "%"),
        knob("flutter", "FLUTTER", 0, 100, 10, "%"),
        knob("hiss", "HISS", 0, 100, 5, "%"),
        knob("mix", "MIX", 0, 100, 100, "%"),
        knob("level", "OUTPUT", -24, 6, -2, "dB"),
    }};
    s[Juno] = {"juno", "JUNO-60 CHORUS", "JUNO", 0xff5ab4ff, {
        sel("mode", "MODE", {"I", "II", "I+II"}, 0, "I slow and wide · II faster and deeper · I+II fast shimmer"),
        knob("depth", "DEPTH", 0, 150, 100, "%", false, 1, "100% is the Juno's own sweep"),
        knob("rate", "RATE TRIM", 25, 400, 100, "%", true),
        knob("mix", "MIX", 0, 100, 50, "%"),
        knob("width", "WIDTH", 0, 100, 100, "%"),
        knob("tone", "BBD TONE", 2000, 16000, 9000, "Hz", true),
        knob("noise", "HISS", 0, 100, 15, "%"),
        // Last so older strips and presets keep their slots; JUNO-60 is the tracker's default too.
        sel("model", "MODEL", {"JUNO-60", "JUNO-106"}, 0, "JUNO-60: the darker, hissier MN3009 board with the I / II buttons · JUNO-106: cleaner, adds I+II"),
    }};
    s[Bbd] = {"bbd", "BBD CHORUS", "BBD", 0xff54e0c0, {
        sel("mode", "MODE", {"CHORUS I", "CHORUS II", "CHORUS I+II", "VIBRATO", "FLANGER", "ANALOG DELAY"}, 0,
            "Loads the mode's rate / depth / delay; every knob stays free"),
        knob("rate", "RATE", 0.05f, 12, 0.5f, "Hz", true, 0.01f),
        knob("depth", "DEPTH", 0, 100, 45, "%"),
        knob("delay", "DELAY", 0.5f, 300, 6, "ms", true, 0.1f, "Longer = slower BBD clock = darker, noisier"),
        knob("feedback", "FEEDBACK", 0, 95, 0, "%"),
        knob("tone", "TONE", 0, 100, 60, "%"),
        knob("mix", "MIX", 0, 100, 50, "%"),
        knob("width", "STEREO WIDTH", 0, 100, 100, "%"),
        knob("noise", "CLOCK NOISE", 0, 100, 10, "%"),
        knob("drive", "COMPANDER", 0, 100, 25, "%"),
    }};
    s[Echo] = {"echo", "SPACE ECHO", "ECHO", 0xffe8a04a, {
        knob("modeSel", "MODE SELECTOR", 1, 12, 4, "", false, 1, "1-4 echo · 5-11 echo + reverb · 12 reverb"),
        knob("rate", "REPEAT RATE", 40, 400, 140, "ms", false, 1, "Head 1 time; heads 2 and 3 are x2 and x3"),
        sel("sync", "TEMPO SYNC", {"FREE", "1/16", "1/8T", "1/8", "1/8.", "1/4"}, 0, "Lock the head-1 time to the project tempo"),
        knob("intensity", "INTENSITY", 0, 110, 45, "%", false, 1, "Above ~95% the loop self-oscillates"),
        knob("echoVol", "ECHO VOLUME", 0, 100, 60, "%"),
        knob("revVol", "REVERB VOLUME", 0, 100, 30, "%"),
        knob("bass", "BASS", -12, 12, 0, "dB"),
        knob("treble", "TREBLE", -12, 12, -2, "dB"),
        knob("input", "INPUT VOLUME", 0, 100, 60, "%", false, 1, "Pushes the preamp / tape into saturation"),
        knob("wow", "WOW & FLUTTER", 0, 100, 25, "%"),
        knob("dry", "DRY LEVEL", 0, 100, 100, "%"),
    }};
    // The four tracker inserts of lib/fxNovaParams.js (DSP in fx_nova.hpp); values in the tracker's own units.
    s[Spectral] = {"spectral", "SPECTRAL ECHO", "SPEC", 0xff5ae8d8, {
        knob("time", "TIME", 20, 2000, 375, "ms", true, 1, "Used when SYNC is FREE"),
        sel("sync", "SYNC", {"FREE", "1/16", "1/8T", "1/8", "1/8.", "1/4", "1/4.", "1/2"}, 4, "Lock the repeats to the tempo"),
        knob("feedback", "FEEDBACK", 0, 110, 55, "%", false, 1, "Over 100% the loop saturates instead of running away"),
        knob("shift", "SHIFT", -400, 400, 40, "Hz", false, 1, "Frequency shift added on every repeat: up spirals, down sinks"),
        knob("tilt", "TILT", -100, 100, -20, "%", false, 1, "Each repeat darker <- 0 -> brighter"),
        knob("spread", "SPREAD", 0, 100, 60, "%", false, 1, "Right repeats come later and shift less"),
        knob("diffuse", "DIFFUSE", 0, 100, 20, "%", false, 1, "Smears the repeats toward a reverb"),
        knob("mix", "MIX", 0, 100, 35, "%"),
    }};
    s[Granular] = {"granular", "GRANULAR TIME", "GRAN", 0xffc88aff, {
        knob("time", "TIME", 0, 2000, 250, "ms", false, 1, "How far back the grains read"),
        knob("size", "GRAIN SIZE", 20, 500, 90, "ms", true),
        knob("density", "DENSITY", 1, 8, 4, "", false, 1, "Grains overlapping at once"),
        knob("pitch", "PITCH", -24, 24, 0, "st"),
        knob("spray", "SPRAY", 0, 100, 20, "%", false, 1, "Random spread of where each grain starts"),
        knob("reverse", "REVERSE", 0, 100, 0, "%", false, 1, "Chance a grain plays backwards"),
        knob("feedback", "FEEDBACK", 0, 95, 30, "%"),
        knob("width", "WIDTH", 0, 100, 70, "%", false, 1, "Random stereo position per grain"),
        knob("mix", "MIX", 0, 100, 50, "%"),
        swc("freeze", "FREEZE", false, "Stop recording and keep playing grains from the buffer (THROW freezes too)"),
    }};
    s[Chaos] = {"chaos", "RESONANCE CHAOS", "CHAOS", 0xffe8e05a, {
        knob("freq", "ROOT", 40, 2000, 220, "Hz", true),
        sel("chord", "CHORD", {"UNISON", "OCTAVES", "FIFTHS", "MINOR 7", "MAJOR 7", "SUS 4", "CLUSTER"}, 2,
            "The intervals the four resonators are tuned to"),
        knob("reso", "RESONANCE", 0, 100, 70, "%", false, 1, "Low: a wash, high: ringing pitches"),
        knob("chaos", "CHAOS", 0, 100, 40, "%", false, 1, "How far the attractor pulls each resonator off pitch (up to an octave)"),
        knob("speed", "SPEED", 0, 100, 30, "%", false, 1, "How fast the attractor moves"),
        knob("drive", "DRIVE", 0, 100, 20, "%"),
        knob("spread", "SPREAD", 0, 100, 60, "%"),
        knob("mix", "MIX", 0, 100, 50, "%"),
    }};
    s[Entangle] = {"entangle", "PHASE ENTANGLE", "PHENT", 0xff5a8aff, {
        sel("stages", "STAGES", {"4", "6", "8", "12"}, 1),
        knob("rate", "RATE", 0.02f, 10, 0.3f, "Hz", true, 0.01f),
        knob("depth", "DEPTH", 0, 100, 70, "%"),
        knob("center", "CENTER", 100, 4000, 800, "Hz", true),
        knob("feedback", "FEEDBACK", -95, 95, 40, "%"),
        knob("entangle", "ENTANGLE", 0, 100, 50, "%", false, 1, "How much each side feeds and steers the other"),
        knob("spin", "SPIN", 0, 180, 90, "deg", false, 1, "Sweep phase between left and right"),
        knob("mix", "MIX", 0, 100, 50, "%"),
    }};
    // The pedal and lab inserts of lib/fxPedalParams.js and lib/fxLabParams.js (DSP in fx_pedal.hpp).
    {
        std::vector<std::string> pats = {"RISE", "FALL", "BOUNCE", "STACK", "ODD EVEN", "SPLIT", "PAIRS", "OUTSIDE IN", "INSIDE OUT", "ARP 1-3-5",
                                         "ARP 1-5-8", "GALLOP", "CLAVE", "TRESILLO", "PULSE ALL", "SHIMMER", "LOW HIGH", "VOWELS", "RANDOM A",
                                         "RANDOM B", "SWEEP 3", "STAIRS", "DOUBLE RISE", "BREATH"};
        for (size_t i = 0; i < pats.size(); ++i) pats[i] = std::to_string(i + 1) + " " + pats[i];
        std::vector<ParamSpec> m = {
            sel("pattern", "PATTERN", pats, 0, "The rhythmic animation of the eight filters"),
            sel("rate", "RATE", {"1/4", "1/8", "1/8T", "1/16", "1/16T", "1/32"}, 3, "One pattern step per division of the tempo"),
            knob("envelope", "ENVELOPE", 0, 100, 30, "%", false, 1, "Low: snappy plucks · high: slow swells between steps"),
            knob("reso", "RESONANCE", 0, 100, 60, "%"),
            knob("mod", "MOD", 0, 100, 0, "%", false, 1, "Shifts every band's frequency with a slow LFO"),
            knob("drive", "DRIVE", 0, 100, 20, "%"),
            knob("mix", "MIX", 0, 100, 100, "%"),
            knob("level", "OUTPUT", -18, 12, 0, "dB"),
        };
        const char* bands[8] = {"200", "300", "450", "675", "1k", "1.5k", "2.2k", "3.4k"};
        for (int b = 0; b < 8; ++b) {
            static std::string ids[8];
            ids[b] = "b" + std::to_string(b + 1);
            m.push_back(knob(ids[b].c_str(), bands[b], 0, 100, 80, "%"));
        }
        s[Murf] = {"murf", "MF-105M MuRF", "MURF", 0xffe8c25a, m};
    }
    s[Wah] = {"wah", "EVH WAH", "WAH", 0xffe85a5a, {
        knob("pedal", "PEDAL", 0, 100, 50, "%", false, 1, "Heel (0) to toe (100): learn it on a fader or expression pedal"),
        sel("voicing", "VOICING", {"EVH", "CRY BABY", "WIDE"}, 0),
        sel("mode", "MODE", {"PEDAL", "AUTO", "ENVELOPE"}, 0, "PEDAL: the rocker · AUTO: an LFO rocks it · ENVELOPE: your playing opens it"),
        knob("rate", "AUTO RATE", 0.1f, 10, 1.5f, "Hz", true, 0.01f),
        knob("depth", "AUTO / ENV DEPTH", 0, 100, 70, "%"),
        knob("q", "VOICE (Q)", 0, 100, 50, "%", false, 1, "50 is the pedal's own inductor"),
        knob("boost", "BOOST", 0, 12, 4, "dB", false, 1, "The EVH95's built-in volume boost"),
        knob("mix", "MIX", 0, 100, 100, "%"),
    }};
    s[Microcosm] = {"microcosm", "MICROCOSM", "MCSM", 0xff9a7cff, {
        sel("algo", "ALGORITHM", {"MOSAIC", "SEQUENCE", "GLIDE", "HAZE", "TUNNEL", "STRUM", "BLOCKS", "INTERRUPT", "ARP", "PATTERN", "WARP"}, 0),
        sel("variation", "VARIATION", {"A", "B", "C", "D"}, 0),
        knob("activity", "ACTIVITY", 0, 100, 50, "%"),
        knob("repeats", "REPEATS", 0, 100, 30, "%"),
        knob("shape", "SHAPE", 0, 100, 40, "%", false, 1, "Grain envelope: percussive to swelling"),
        sel("time", "TIME", {"1/16", "1/8T", "1/8", "1/4T", "1/4", "1/2", "1 BAR"}, 2, "The step every algorithm moves on, locked to the tempo"),
        knob("filter", "FILTER", 0, 100, 50, "%", false, 1, "Below 50 low-pass, above 50 high-pass"),
        knob("space", "SPACE", 0, 100, 25, "%", false, 1, "Reverb on the wet signal"),
        knob("mix", "MIX", 0, 100, 50, "%"),
        knob("level", "OUTPUT", -18, 12, 0, "dB"),
        swc("hold", "HOLD", false, "Freeze the buffer: the grains keep playing the moment you held"),
        swc("reverse", "REVERSE", false, "Every grain plays backwards"),
    }};
    s[StageIr] = {"stageir", "STAGE-IR", "STIR", 0xffe8c87a, {
        sel("ir", "IMPULSE", pedal::stageIrNames(), 0, "A micro impulse response: sampler inputs, speakers, cabinets, tape, small spaces"),
        knob("pre", "INPUT GAIN", -12, 18, 0, "dB", false, 1, "How hard the stage is driven"),
        knob("lowCut", "LOW CUT", 20, 800, 20, "Hz", true),
        knob("highCut", "HIGH CUT", 1500, 20000, 20000, "Hz", true),
        sel("print", "PRINT", {"OFF", "12-BIT 26.04k", "12-BIT 40k", "8-BIT 22k", "16-BIT 32k"}, 1, "The converter after the stage: anti-alias filter, sample rate and bit depth"),
        knob("mix", "MIX", 0, 100, 100, "%"),
        knob("level", "OUTPUT", -18, 12, 0, "dB"),
    }};
    s[Stutter] = {"stutter", "STUTTER-GRID", "STUT", 0xffff5a8a, {
        sel("div", "SLICE", {"1/4", "1/8", "1/8T", "1/16", "1/16T", "1/32", "1/32T", "1/64"}, 3, "Slice repeated by THROW / HOLD"),
        knob("taps", "TAPS", 1, 4, 1, "", false, 1, "1 repeats the newest slice; 2-4 cycle through the last slices of the grid"),
        sel("dir", "DIRECTION", {"FWD", "REV", "PING"}, 0),
        knob("pitch", "PITCH", -12, 12, 0, "st"),
        knob("decay", "DECAY", 0, 100, 0, "%", false, 1, "Each repeat a little quieter"),
        knob("grain", "SMOOTH", 0, 100, 15, "%", false, 1, "Crossfade at the slice edges: clicky to soft"),
        sel("capture", "CAPTURE", {"1/4 NOTE", "1 BAR"}, 1, "How much the buffer holds for FREEZE"),
        knob("cloud", "CLOUD", 0, 100, 50, "%", false, 1, "FREEZE: grain density"),
        knob("grainMs", "GRAIN SIZE", 20, 400, 120, "ms", true),
        knob("mix", "MIX", 0, 100, 100, "%"),
        swc("hold", "HOLD", false, "Latch the stutter on"),
        swc("freeze", "FREEZE", false, "Stop recording and play the buffer as a grain cloud"),
    }};
    s[Snap] = {"snap", "SNAP-COMP", "SNAP", 0xff7ae85a, {
        knob("attack", "ATTACK", -100, 100, 40, "%", false, 1, "Transient: soften <- 0 -> snap"),
        knob("sustain", "SUSTAIN", -100, 100, 0, "%", false, 1, "Tail: tighter <- 0 -> longer"),
        knob("speed", "SPEED", 0, 100, 40, "%", false, 1, "Detector speed: fast clicks <- -> slow thumps"),
        knob("drive", "DRIVE", 0, 18, 0, "dB"),
        knob("thr", "THRESHOLD", -40, 0, -14, "dB"),
        knob("ratio", "RATIO", 1, 20, 4, "", false, 0.1f),
        knob("cAtt", "COMP ATTACK", 0.1f, 50, 6, "ms", true, 0.1f),
        knob("cRel", "COMP RELEASE", 20, 800, 120, "ms", true),
        sel("bits", "BITS", {"OFF", "16", "12", "10", "8", "6", "4"}, 0),
        sel("rate", "RATE", {"OFF", "40k", "32k", "26.04k", "22k", "11k"}, 0),
        swc("compand", "COMPANDER", true, "mu-law around the crush: lo-fi on the hits, clean on the tails"),
        knob("makeup", "MAKEUP", -12, 18, 3, "dB"),
        knob("ceiling", "CEILING", -12, 0, -0.5f, "dB", false, 0.1f, "Soft clip: transients cut through without clipping"),
        knob("mix", "MIX", 0, 100, 100, "%"),
    }};
    s[Track] = {"track", "TRACK FX", "TRK", 0xffe86ab0, {
        pct("drive", "DRIVE", 0, 1, 0),
        knob("delayTime", "DELAY TIME", 0.01f, 1, 0.25f, "s", false, 0.01f),
        pct("delayFeedback", "FEEDBACK", 0, 0.95f, 0.3f),
        pct("delayMix", "DELAY", 0, 1, 0),
        pct("reverbMix", "REVERB", 0, 1, 0),
        knob("cutoff", "TONE CUTOFF", 20, 20000, 20000, "Hz", true, 0),
        knob("resonance", "TONE Q", 0.1f, 24, 1, "dB", false, 0.1f),
    }};
    s[Dub] = {"dub", "DUB FX", "DUB", 0xffe8d168, {
        sel("delayDiv", "DELAY", {"1/16", "1/8T", "1/8", "1/8.", "1/4", "1/4.", "1/2"}, 3, "Tape delay time, locked to the tempo",
            {"1/16", "1/8t", "1/8", "1/8.", "1/4", "1/4.", "1/2"}),
        pct("pingPong", "PING-PONG", 0, 1, 0),
        pct("saturation", "TAPE SAT", 0, 1, 0),
        pct("flutter", "FLUTTER", 0, 1, 0),
        pct("feedback", "FEEDBACK", 0, 0.95f, 0.3f, "Up to 95% self-oscillates"),
        knob("springHp", "SPRING HP", 40, 4000, 40, "Hz", true, 0, "Rolls the low-end mud out of the spring tank"),
        pct("splash", "SPLASH", 0, 1, 0),
        pct("drip", "DRIP", 0, 0.9f, 0),
        sel("sweepType", "SWEEP", {"OFF", "LPF", "HPF"}, 0, "", {"off", "lpf", "hpf"}),
        knob("sweepRate", "SWEEP RATE", 0.05f, 8, 1.2f, "Hz", true, 0),
        pct("sweepDepth", "SWEEP DEPTH", 0, 1, 0.45f),
        knob("sweepReso", "SWEEP RESO", 0.5f, 24, 6, "", false, 0.1f),
        pct("throwLevel", "THROW LEVEL", 0, 1, 0.85f),
        knob("throwMs", "THROW LENGTH", 200, 6000, 1400, "ms", false, 10),
    }};
    s[Master] = {"master", "MASTER FX", "MST", 0xffe8e8e8, {
        sel("limiter", "LIMITER", {"OFF", "ON"}, 1),
        knob("threshold", "THRESHOLD", -24, 0, -3, "dB", false, 0.1f),
        knob("ceiling", "CEILING", -12, 0, -0.3f, "dB", false, 0.1f),
        knob("lowGain", "LOW", -12, 12, 0, "dB", false, 0.1f),
        knob("lowFreq", "LOW FREQ", 40, 400, 120, "Hz", true),
        knob("midGain", "MID", -12, 12, 0, "dB", false, 0.1f),
        knob("midFreq", "MID FREQ", 200, 8000, 1000, "Hz", true),
        knob("midQ", "MID Q", 0.3f, 6, 0.9f, "", false, 0.01f),
        knob("highGain", "HIGH", -12, 12, 0, "dB", false, 0.1f),
        knob("highFreq", "HIGH FREQ", 2000, 16000, 6000, "Hz", true),
        knob("drive", "SAT DRIVE", 1, 8, 1.6f, "", false, 0.01f),
        pct("satMix", "SAT MIX", 0, 1, 0),
        knob("width", "WIDTH", 0, 2, 1, "", false, 0.01f),
    }};
    return s;
}

std::string fmtNum(float v, int decimals) {
    char b[32];
    std::snprintf(b, sizeof b, "%.*f", decimals, v);
    return b;
}

}  // namespace

// ---- ParamSpec -----------------------------------------------------------------------------------------------
float ParamSpec::clamp(float v) const {
    if (!std::isfinite(v)) return def;
    v = std::max(min, std::min(max, v));
    if (isSelect()) v = std::round(v);
    return v;
}

float ParamSpec::fromCc(int cc) const {
    const float x = std::max(0, std::min(127, cc)) / 127.f;
    if (isSelect()) return std::round(x * (options.size() - 1));
    if (log) return clamp(std::pow(10.f, std::log10(min) + x * (std::log10(max) - std::log10(min))));
    return clamp(min + x * (max - min));
}

int ParamSpec::toCc(float v) const {
    if (isSelect()) return options.size() > 1 ? int(std::lround(v / (options.size() - 1) * 127)) : 0;
    const float n = log ? (std::log10(std::max(min, v)) - std::log10(min)) / (std::log10(max) - std::log10(min)) : (v - min) / (max - min);
    return std::max(0, std::min(127, int(std::lround(n * 127))));
}

std::string ParamSpec::format(float v) const {
    if (isSelect()) {
        const int i = std::max(0, std::min(int(options.size()) - 1, int(std::lround(v))));
        return options[i];
    }
    if (pct) return fmtNum(v * 100, 0) + "%";
    if (unit == "Hz") return v >= 1000 ? fmtNum(v / 1000, v >= 10000 ? 1 : 2) + "k" : fmtNum(v, v < 10 ? 2 : 0) + " Hz";
    if (unit == "s") return v < 1 ? fmtNum(v * 1000, 0) + " ms" : fmtNum(v, 2) + " s";
    if (unit == "ms") return fmtNum(v, v < 10 ? 1 : 0) + " ms";
    if (unit == "dB") return (v > 0 ? "+" : "") + fmtNum(v, 1) + " dB";
    if (unit == "%") return fmtNum(v, 0) + "%";
    const int dec = step >= 1 ? 0 : step >= 0.1f ? 1 : 2;
    return fmtNum(v, dec) + (unit.empty() ? "" : " " + unit);
}

std::string ParamSpec::jsonOption(int i) const {
    i = std::max(0, std::min(int(options.size()) - 1, i));
    return optionIds.empty() ? options[i] : optionIds[i];
}

int ParamSpec::optionFromJson(const std::string& s) const {
    for (size_t i = 0; i < options.size(); ++i)
        if (s == options[i] || (!optionIds.empty() && s == optionIds[i])) return int(i);
    return -1;
}

int BlockSpec::index(const std::string& paramId) const {
    for (size_t i = 0; i < params.size(); ++i)
        if (params[i].id == paramId) return int(i);
    return -1;
}

const BlockSpec& spec(int block) {
    static const std::vector<BlockSpec> s = buildSpecs();
    return s[std::max(0, std::min(int(kBlockCount) - 1, block))];
}

const char* fixedId(int f) {
    static const char* ids[] = {"drive", "delay", "reverb", "dub"};
    return ids[std::max(0, std::min(3, f))];
}

float BlockValues::get(int block, const char* id) const {
    const int i = spec(block).index(id);
    return i >= 0 ? v[i] : 0.f;
}
void BlockValues::set(int block, const char* id, float x) {
    const int i = spec(block).index(id);
    if (i >= 0) v[i] = spec(block).params[i].clamp(x);
}

BlockValues defaults(int block) {
    BlockValues b;
    const auto& s = spec(block);
    for (size_t i = 0; i < s.params.size(); ++i) b.v[i] = s.params[i].def;
    b.on = block == Master || block == Track;
    return b;
}

// MAX Tracker's INSERT_TYPES, so a new strip runs its inserts in the same order in both apps.
static constexpr int kDefaultOrder[kInsertCount] = {Vcf, Snap, Wah, ADrive, Tape, StageIr, Murf, Chaos,
                                                 Entangle, Juno, Bbd, Echo, Spectral, Microcosm, Granular, Stutter};

StripConfig::StripConfig() {
    for (int b = 0; b < kBlockCount; ++b) blocks[b] = defaults(b);
    for (int i = 0; i < kInsertCount; ++i) order[i] = kDefaultOrder[i];
}

MasterConfig::MasterConfig() : fx(defaults(Master)) {}

// ---- presets -------------------------------------------------------------------------------------------------
// Every preset loads over the block's defaults, so a preset always sounds the same whatever was dialled in before.
// BBD's first six are its MODE settings (applyModeDefaults loads preset[mode]).
namespace {
using V = std::vector<std::pair<std::string, float>>;

// Positional helpers: values in the block's parameter order, so long lists stay one line per preset.
Preset row(int block, const char* label, const char* group, std::initializer_list<float> vals) {
    Preset p{label, {}, group};
    const auto& sp = spec(block);
    size_t i = 0;
    for (float v : vals) {
        if (i >= sp.params.size()) break;
        p.values.emplace_back(sp.params[i++].id, v);
    }
    return p;
}

std::vector<Preset> vcfPresets() {
    return {
        {"ACID", {{"model", 1}, {"cutoff", 420}, {"reso", 0.82f}, {"drive", 0.45f}, {"env", 0.6f}}, "BASS & ACID"},
        {"FAT BASS", {{"model", 0}, {"cutoff", 320}, {"reso", 0.35f}, {"drive", 0.3f}, {"env", 0.2f}}, "BASS & ACID"},
        {"303 SQUELCH", {{"model", 1}, {"cutoff", 600}, {"reso", 0.9f}, {"drive", 0.55f}, {"env", 0.75f}}, "BASS & ACID"},
        {"ACID DRIP", {{"model", 1}, {"cutoff", 300}, {"reso", 0.75f}, {"drive", 0.35f}, {"env", 0.5f}, {"lfoRate", 0.12f}, {"lfoDepth", 0.3f}}, "BASS & ACID"},
        {"SUB WARM", {{"model", 0}, {"cutoff", 180}, {"reso", 0.1f}, {"drive", 0.2f}}, "BASS & ACID"},
        {"REESE GROWL", {{"model", 3}, {"cutoff", 650}, {"reso", 0.55f}, {"drive", 0.6f}, {"lfoRate", 0.3f}, {"lfoDepth", 0.35f}}, "BASS & ACID"},
        {"DIODE BITE", {{"model", 1}, {"cutoff", 1600}, {"reso", 0.6f}, {"drive", 0.7f}}, "BASS & ACID"},
        {"SCREAM", {{"model", 3}, {"cutoff", 1200}, {"reso", 0.9f}, {"drive", 0.7f}}, "LEADS"},
        {"MOOG LEAD", {{"model", 0}, {"cutoff", 2400}, {"reso", 0.55f}, {"drive", 0.35f}, {"env", 0.3f}}, "LEADS"},
        {"MS-20 HOWL", {{"model", 3}, {"cutoff", 2200}, {"reso", 0.95f}, {"drive", 0.8f}}, "LEADS"},
        {"PARALLEL GRIT", {{"model", 3}, {"cutoff", 1500}, {"reso", 0.5f}, {"drive", 0.9f}, {"mix", 0.5f}}, "LEADS"},
        {"SEM SWEEP", {{"model", 2}, {"cutoff", 900}, {"reso", 0.6f}, {"mode", 0.5f}, {"lfoRate", 0.25f}, {"lfoDepth", 0.5f}}, "SWEEPS & MOVEMENT"},
        {"SLOW OPEN", {{"model", 0}, {"cutoff", 400}, {"reso", 0.4f}, {"lfoRate", 0.05f}, {"lfoDepth", 0.7f}}, "SWEEPS & MOVEMENT"},
        {"WAH WOBBLE", {{"model", 2}, {"cutoff", 1100}, {"reso", 0.7f}, {"mode", 1}, {"lfoRate", 2}, {"lfoDepth", 0.6f}}, "SWEEPS & MOVEMENT"},
        {"AUTO WAH", {{"model", 2}, {"cutoff", 700}, {"reso", 0.65f}, {"mode", 1}, {"env", 0.8f}}, "SWEEPS & MOVEMENT"},
        {"DUCK FILTER", {{"model", 0}, {"cutoff", 3000}, {"reso", 0.3f}, {"env", -0.7f}}, "SWEEPS & MOVEMENT"},
        {"TRANCE GATE", {{"model", 4}, {"cutoff", 1500}, {"reso", 0.5f}, {"lfoRate", 8}, {"lfoDepth", 0.8f}}, "SWEEPS & MOVEMENT"},
        {"WUB", {{"model", 3}, {"cutoff", 500}, {"reso", 0.7f}, {"drive", 0.65f}, {"lfoRate", 3}, {"lfoDepth", 0.8f}}, "SWEEPS & MOVEMENT"},
        {"NOTCH PHASE", {{"model", 2}, {"cutoff", 1000}, {"reso", 0.5f}, {"mode", 0.46f}, {"lfoRate", 0.3f}, {"lfoDepth", 0.5f}}, "SWEEPS & MOVEMENT"},
        {"HP RISER", {{"model", 4}, {"cutoff", 200}, {"reso", 0.4f}, {"mode", 0.9f}, {"lfoRate", 0.05f}, {"lfoDepth", 0.6f}}, "HIGH-PASS & BAND"},
        {"HP THIN", {{"model", 2}, {"cutoff", 600}, {"reso", 0.3f}, {"mode", 0.9f}}, "HIGH-PASS & BAND"},
        {"MS-20 HIGH-PASS", {{"model", 3}, {"cutoff", 400}, {"reso", 0.6f}, {"mode", 1}, {"drive", 0.4f}}, "HIGH-PASS & BAND"},
        {"TELEPHONE", {{"model", 4}, {"cutoff", 1800}, {"reso", 0.5f}, {"mode", 0.6f}}, "HIGH-PASS & BAND"},
        {"SEM BAND", {{"model", 2}, {"cutoff", 1400}, {"reso", 0.55f}, {"mode", 1}}, "HIGH-PASS & BAND"},
        {"LPG BONGO", {{"model", 5}, {"cutoff", 200}, {"reso", 0.3f}, {"mode", 0.5f}, {"strike", 0.9f}, {"decay", 0.25f}}, "LOW-PASS GATE"},
        {"LPG PLUCK", {{"model", 5}, {"cutoff", 1200}, {"strike", 1}, {"decay", 0.15f}}, "LOW-PASS GATE"},
        {"LPG MARIMBA", {{"model", 5}, {"cutoff", 900}, {"reso", 0.2f}, {"strike", 0.85f}, {"decay", 0.5f}}, "LOW-PASS GATE"},
        {"LPG LONG", {{"model", 5}, {"cutoff", 600}, {"strike", 0.7f}, {"decay", 1.6f}}, "LOW-PASS GATE"},
        {"OTA PAD", {{"model", 4}, {"cutoff", 1800}, {"reso", 0.45f}, {"lfoRate", 0.4f}, {"lfoDepth", 0.25f}}, "PADS & TEXTURE"},
        {"OTA STRINGS", {{"model", 4}, {"cutoff", 2600}, {"reso", 0.25f}, {"lfoRate", 0.2f}, {"lfoDepth", 0.15f}}, "PADS & TEXTURE"},
        {"DARK HAZE", {{"model", 0}, {"cutoff", 800}, {"reso", 0.15f}, {"drive", 0.15f}, {"mix", 0.7f}}, "PADS & TEXTURE"},
        {"OPEN / CLEAN", {{"model", 0}, {"cutoff", 20000}, {"reso", 0}, {"drive", 0}}, "PADS & TEXTURE"},
    };
}

std::vector<Preset> adrivePresets() {
    // CIRCUIT, DRIVE, BIAS, TONE, LOW CUT, MIX, OUTPUT
    const char* sub = "SUBTLE", *crunch = "CRUNCH", *heavy = "HEAVY", *special = "DRUMS & BASS";
    return {
        row(ADrive, "SUBTLE COLOUR", sub, {2, 12, 20, 14000, 20, 100, 0}),
        row(ADrive, "WARM DIODE", sub, {0, 25, 10, 7000, 40, 100, -2}),
        row(ADrive, "TUBE GLOW", sub, {2, 30, 40, 9000, 30, 100, -2}),
        row(ADrive, "HOT MIC", sub, {2, 50, 30, 12000, 120, 100, -4}),
        row(ADrive, "CRUNCH", crunch, {1, 55, 25, 5000, 80, 100, -5}),
        row(ADrive, "TUBE PUSH", crunch, {2, 65, 55, 6000, 50, 100, -6}),
        row(ADrive, "PARALLEL TUBE", crunch, {2, 85, 45, 7000, 40, 35, -3}),
        row(ADrive, "LOFI RADIO", crunch, {1, 70, 50, 2200, 500, 100, -6}),
        row(ADrive, "FUZZ FACE", heavy, {3, 70, 30, 4000, 100, 100, -9}),
        row(ADrive, "FUZZ GATE", heavy, {3, 95, 80, 3000, 150, 100, -12}),
        row(ADrive, "BROKEN AMP", heavy, {1, 90, 90, 1800, 300, 100, -10}),
        row(ADrive, "SPLATTER", heavy, {3, 100, 100, 6000, 80, 80, -14}),
        row(ADrive, "BASS GRIT", special, {1, 45, 15, 2500, 30, 60, -4}),
        row(ADrive, "808 SATURATE", special, {0, 50, 10, 3500, 20, 100, -5}),
        row(ADrive, "DRUM SMASH", special, {1, 80, 20, 8000, 60, 55, -6}),
        row(ADrive, "SNARE BITE", special, {0, 60, 35, 10000, 200, 70, -5}),
    };
}

std::vector<Preset> tapePresets() {
    // SPEED, INPUT, COMPRESSION, BIAS, WOW, FLUTTER, HISS, MIX, OUTPUT
    const char* studio = "STUDIO", *lofi = "LO-FI", *mix = "MIX & BUS";
    return {
        row(Tape, "SUBTLE", studio, {2, 20, 15, 50, 2, 2, 0, 100, 0}),
        row(Tape, "STUDIO 15 IPS", studio, {1, 35, 30, 50, 4, 4, 2, 100, -1}),
        row(Tape, "MASTER 30 IPS", studio, {2, 30, 25, 55, 2, 2, 1, 100, -1}),
        row(Tape, "HOT 7.5 IPS", studio, {0, 80, 60, 45, 12, 12, 8, 100, -5}),
        row(Tape, "DARK REEL", studio, {0, 40, 40, 85, 15, 10, 10, 100, -2}),
        row(Tape, "BRIGHT REEL", studio, {2, 45, 30, 15, 5, 5, 5, 100, -2}),
        row(Tape, "CASSETTE", lofi, {0, 55, 45, 35, 30, 35, 25, 100, -3}),
        row(Tape, "LOFI WARBLE", lofi, {0, 50, 40, 40, 70, 50, 30, 100, -3}),
        row(Tape, "WORN VHS", lofi, {0, 60, 50, 30, 85, 70, 45, 100, -4}),
        row(Tape, "SEASICK", lofi, {0, 35, 25, 50, 100, 30, 15, 100, -2}),
        row(Tape, "DUSTY SAMPLE", lofi, {0, 50, 45, 60, 20, 25, 60, 100, -3}),
        row(Tape, "GLUE BUS", mix, {1, 45, 70, 55, 3, 3, 0, 100, -3}),
        row(Tape, "DRUM SQUASH", mix, {1, 85, 85, 40, 5, 5, 3, 70, -6}),
        row(Tape, "PARALLEL SAT", mix, {1, 90, 75, 50, 8, 8, 3, 40, -2}),
    };
}

std::vector<Preset> junoPresets() {
    // MODE, DEPTH, RATE TRIM, MIX, WIDTH, BBD TONE, HISS
    const char* classic = "CLASSIC", *wide = "WIDE & DEEP", *colour = "COLOUR";
    return {
        row(Juno, "JUNO I", classic, {0, 100, 100, 50, 100, 9000, 15, 0}),
        row(Juno, "JUNO II", classic, {1, 100, 100, 50, 100, 9000, 15, 0}),
        row(Juno, "JUNO I+II", classic, {2, 100, 100, 50, 100, 9000, 15, 1, 0}),
        row(Juno, "CLEAN I", classic, {0, 100, 100, 50, 100, 12000, 0, 0}),
        row(Juno, "FULL WET", classic, {1, 100, 100, 100, 100, 9000, 15, 0}),
        row(Juno, "WIDE PAD", wide, {0, 120, 80, 55, 100, 9000, 10, 0}),
        row(Juno, "DEEP II", wide, {1, 140, 100, 60, 100, 8000, 15, 0}),
        row(Juno, "SLOW SWIRL", wide, {0, 130, 40, 50, 100, 9000, 10, 0}),
        row(Juno, "GENTLE STRINGS", wide, {0, 110, 70, 45, 100, 10000, 12, 0}),
        row(Juno, "SHIMMER", wide, {2, 110, 120, 50, 100, 13000, 8, 1, 0}),
        row(Juno, "FAST WARBLE", wide, {2, 150, 250, 60, 100, 9000, 15, 1, 0}),
        row(Juno, "SUBTLE WIDEN", colour, {0, 60, 100, 30, 100, 11000, 5, 0}),
        row(Juno, "MONO SAFE", colour, {1, 80, 100, 40, 30, 10000, 5, 0}),
        row(Juno, "BASS CHORUS", colour, {0, 70, 100, 35, 60, 6000, 10, 0}),
        row(Juno, "DARK VINTAGE", colour, {1, 100, 90, 50, 100, 4500, 40, 0}),
        row(Juno, "HISSY 80S", colour, {0, 100, 100, 50, 100, 7000, 60, 0}),
    };
}

std::vector<Preset> bbdPresets() {
    const char* modes = "MODES", *chorus = "CHORUS & VIBRATO", *flange = "FLANGER", *delay = "DELAY";
    std::vector<Preset> p = {
        {"CHORUS I", {{"mode", 0}, {"rate", 0.5f}, {"depth", 45}, {"delay", 6}, {"feedback", 0}, {"mix", 50}, {"width", 100}}, modes},
        {"CHORUS II", {{"mode", 1}, {"rate", 0.83f}, {"depth", 70}, {"delay", 6}, {"feedback", 0}, {"mix", 50}, {"width", 100}}, modes},
        {"CHORUS I+II", {{"mode", 2}, {"rate", 8}, {"depth", 12}, {"delay", 4}, {"feedback", 0}, {"mix", 50}, {"width", 60}}, modes},
        {"VIBRATO", {{"mode", 3}, {"rate", 5.5f}, {"depth", 40}, {"delay", 3}, {"feedback", 0}, {"mix", 100}, {"width", 0}}, modes},
        {"FLANGER", {{"mode", 4}, {"rate", 0.25f}, {"depth", 60}, {"delay", 1.5f}, {"feedback", 65}, {"mix", 50}, {"width", 80}}, modes},
        {"ANALOG DELAY", {{"mode", 5}, {"rate", 0.3f}, {"depth", 8}, {"delay", 280}, {"feedback", 45}, {"mix", 35}, {"width", 40}}, modes},
    };
    // MODE, RATE, DEPTH, DELAY, FEEDBACK, TONE, MIX, WIDTH, CLOCK NOISE, COMPANDER
    const std::vector<Preset> more = {
        row(Bbd, "SLOW CHORUS", chorus, {0, 0.2f, 60, 8, 0, 60, 50, 100, 8, 25}),
        row(Bbd, "DIMENSION", chorus, {1, 0.4f, 30, 10, 0, 70, 40, 100, 5, 20}),
        row(Bbd, "THICK DOUBLE", chorus, {2, 0.15f, 20, 22, 0, 60, 45, 100, 10, 25}),
        row(Bbd, "ROTARY SLOW", chorus, {3, 0.8f, 35, 3, 0, 60, 100, 50, 10, 25}),
        row(Bbd, "ROTARY FAST", chorus, {3, 6.5f, 30, 3, 0, 60, 100, 50, 10, 25}),
        row(Bbd, "SEASICK", chorus, {3, 0.5f, 90, 8, 0, 50, 100, 100, 15, 30}),
        row(Bbd, "JET FLANGE", flange, {4, 0.1f, 80, 1, 85, 70, 50, 100, 10, 25}),
        row(Bbd, "METAL FLANGE", flange, {4, 0.5f, 50, 0.8f, 92, 80, 50, 80, 8, 30}),
        row(Bbd, "WIDE SWEEP", flange, {4, 0.08f, 95, 0.5f, 40, 70, 50, 100, 5, 20}),
        row(Bbd, "COMB RESONATOR", flange, {4, 0.1f, 5, 12, 90, 70, 50, 60, 5, 20}),
        row(Bbd, "SLAPBACK", delay, {5, 0.3f, 4, 110, 15, 45, 40, 30, 15, 30}),
        row(Bbd, "DUB ECHO", delay, {5, 0.25f, 10, 300, 70, 30, 40, 60, 20, 40}),
        row(Bbd, "DIRTY BBD", delay, {5, 0.4f, 15, 200, 55, 20, 45, 50, 60, 70}),
    };
    p.insert(p.end(), more.begin(), more.end());
    return p;
}

std::vector<Preset> echoPresets() {
    // MODE, RATE, SYNC, INTENSITY, ECHO VOL, REVERB VOL, BASS, TREBLE, INPUT, WOW, DRY
    const char* echo = "ECHO", *synced = "TEMPO SYNCED", *verb = "ECHO + REVERB", *wild = "SELF-OSCILLATION";
    return {
        row(Echo, "RE-201 CLASSIC", echo, {4, 140, 0, 45, 60, 30, 0, -2, 60, 25, 100}),
        row(Echo, "SINGLE SLAP", echo, {1, 90, 0, 15, 55, 0, 0, 0, 55, 15, 100}),
        row(Echo, "DOUBLER", echo, {1, 45, 0, 0, 60, 0, 0, 0, 50, 10, 100}),
        row(Echo, "MULTI-HEAD", echo, {3, 120, 0, 55, 60, 0, 0, -2, 60, 25, 100}),
        row(Echo, "DARK ECHO", echo, {2, 220, 0, 60, 65, 20, 4, -10, 60, 30, 100}),
        row(Echo, "BRIGHT ECHO", echo, {1, 180, 0, 40, 55, 10, -3, 6, 55, 15, 100}),
        row(Echo, "TAPE WARBLE", echo, {4, 160, 0, 50, 60, 25, 0, -6, 65, 80, 100}),
        row(Echo, "GRITTY PREAMP", echo, {4, 140, 0, 50, 60, 20, 2, 0, 100, 25, 100}),
        row(Echo, "SYNC 1/16", synced, {1, 140, 1, 35, 50, 10, 0, -2, 60, 15, 100}),
        row(Echo, "SYNC 1/8", synced, {1, 140, 3, 45, 55, 15, 0, -2, 60, 20, 100}),
        row(Echo, "SYNC 1/8.", synced, {4, 140, 4, 55, 60, 20, 0, -2, 60, 20, 100}),
        row(Echo, "SYNC 1/4", synced, {1, 140, 5, 45, 55, 15, 0, -1, 60, 20, 100}),
        row(Echo, "WET ONLY 1/8.", synced, {7, 140, 4, 55, 80, 40, 0, -2, 60, 25, 0}),
        row(Echo, "DUB SPACE", verb, {7, 300, 0, 75, 70, 45, 2, -4, 65, 30, 100}),
        row(Echo, "AMBIENT", verb, {9, 380, 0, 70, 55, 70, -2, -4, 55, 35, 100}),
        row(Echo, "SPRING ONLY", verb, {12, 140, 0, 0, 0, 70, 0, -2, 60, 10, 100}),
        row(Echo, "VERB WASH", verb, {12, 140, 0, 0, 0, 100, -2, -5, 60, 15, 100}),
        row(Echo, "SELF-OSC", wild, {4, 200, 0, 105, 70, 30, 0, -3, 75, 30, 100}),
        row(Echo, "RUNAWAY", wild, {11, 250, 0, 100, 75, 50, 3, -5, 80, 35, 100}),
        row(Echo, "SPACE SIREN", wild, {2, 60, 0, 108, 70, 20, -2, 2, 85, 40, 100}),
    };
}

std::vector<Preset> trackPresets() {
    // DRIVE, DELAY TIME, FEEDBACK, DELAY, REVERB, TONE CUTOFF, TONE Q
    const char* clean = "CLEAN & SPACE", *echo = "DELAY", *tone = "DRIVE & TONE";
    return {
        row(Track, "DRY", clean, {0, 0.25f, 0.3f, 0, 0, 20000, 1}),
        row(Track, "LIGHT ROOM", clean, {0, 0.25f, 0.3f, 0, 0.2f, 20000, 1}),
        row(Track, "BIG HALL", clean, {0, 0.25f, 0.3f, 0, 0.55f, 20000, 1}),
        row(Track, "SPACE PAD", clean, {0, 0.75f, 0.5f, 0.3f, 0.7f, 6000, 1}),
        row(Track, "SHORT SLAP", echo, {0, 0.09f, 0.1f, 0.3f, 0, 20000, 1}),
        row(Track, "QUARTER ECHO", echo, {0, 0.5f, 0.35f, 0.3f, 0.1f, 20000, 1}),
        row(Track, "DUB SEND", echo, {0.1f, 0.375f, 0.6f, 0.45f, 0.3f, 9000, 1}),
        row(Track, "WASH", echo, {0, 0.5f, 0.7f, 0.4f, 0.6f, 12000, 1}),
        row(Track, "GRIT", tone, {0.35f, 0.25f, 0.3f, 0, 0, 20000, 1}),
        row(Track, "HEAVY DRIVE", tone, {0.7f, 0.25f, 0.3f, 0, 0, 8000, 1}),
        row(Track, "LOFI", tone, {0.3f, 0.25f, 0.3f, 0, 0.1f, 3000, 3}),
        row(Track, "TELEPHONE", tone, {0.2f, 0.25f, 0.3f, 0, 0, 2500, 8}),
        row(Track, "DARK", tone, {0, 0.25f, 0.3f, 0, 0, 1500, 1}),
        row(Track, "RESONANT LP", tone, {0, 0.25f, 0.3f, 0, 0, 1200, 14}),
    };
}

std::vector<Preset> dubPresets() {
    // DELAY, PING-PONG, TAPE SAT, FLUTTER, FEEDBACK, SPRING HP, SPLASH, DRIP, SWEEP, RATE, DEPTH, RESO, THROW LVL, THROW MS
    const char* basic = "BASICS", *legends = "LEGENDS", *spring = "SPRING & PING-PONG", *sweep = "SWEEPS", *throws = "THROWS";
    return {
        {"CLEAN", {{"delayDiv", 2}, {"feedback", 0.3f}, {"springHp", 800}}, basic},
        {"DUB", {{"delayDiv", 3}, {"feedback", 0.7f}, {"springHp", 200}, {"splash", 0.4f}, {"drip", 0.3f}}, basic},
        {"TAPE", {{"delayDiv", 4}, {"feedback", 0.5f}, {"saturation", 0.6f}, {"flutter", 0.4f}, {"springHp", 400}}, basic},
        {"SPACE", {{"delayDiv", 6}, {"feedback", 0.8f}, {"springHp", 100}, {"splash", 0.8f}, {"sweepType", 1}, {"sweepDepth", 0.6f}}, basic},
        row(Dub, "ROOTS", basic, {3, 0, 0.3f, 0.15f, 0.55f, 300, 0.3f, 0.2f, 0, 1.2f, 0.45f, 6, 0.85f, 1400}),
        row(Dub, "STEPPERS", basic, {2, 0.5f, 0.2f, 0.1f, 0.6f, 250, 0.2f, 0.1f, 0, 1.2f, 0.45f, 6, 0.85f, 1400}),
        row(Dub, "HALF-TIME", basic, {6, 0.2f, 0.3f, 0.2f, 0.6f, 200, 0.4f, 0.3f, 0, 1.2f, 0.45f, 6, 0.85f, 1400}),
        row(Dub, "DUB TECHNO", basic, {3, 0.6f, 0.3f, 0.1f, 0.7f, 600, 0.5f, 0.2f, 1, 0.15f, 0.4f, 6, 0.85f, 1400}),
        row(Dub, "WARPED TAPE", basic, {4, 0, 0.8f, 0.9f, 0.65f, 300, 0.2f, 0.2f, 0, 1.2f, 0.45f, 6, 0.85f, 1400}),
        row(Dub, "TUBBY HPF", legends, {3, 0.3f, 0.45f, 0.25f, 0.75f, 150, 0.6f, 0.45f, 2, 0.3f, 0.55f, 10, 0.85f, 1400}),
        row(Dub, "SCIENTIST", legends, {4, 0.7f, 0.4f, 0.3f, 0.7f, 200, 0.5f, 0.35f, 1, 0.5f, 0.5f, 6, 0.85f, 1400}),
        row(Dub, "BLACK ARK", legends, {5, 0.2f, 0.7f, 0.6f, 0.8f, 120, 0.7f, 0.6f, 1, 0.2f, 0.6f, 12, 0.85f, 1400}),
        row(Dub, "CHANNEL ONE", legends, {2, 0.4f, 0.35f, 0.1f, 0.65f, 250, 0.4f, 0.25f, 0, 1.2f, 0.45f, 6, 0.85f, 1400}),
        row(Dub, "PING PONG 1/8", spring, {2, 1, 0.1f, 0, 0.5f, 500, 0, 0, 0, 1.2f, 0.45f, 6, 0.85f, 1400}),
        row(Dub, "PING PONG 1/4.", spring, {5, 1, 0.2f, 0.1f, 0.6f, 400, 0.2f, 0, 0, 1.2f, 0.45f, 6, 0.85f, 1400}),
        row(Dub, "SPRING SPLASH", spring, {3, 0, 0.2f, 0.1f, 0.4f, 600, 0.9f, 0.5f, 0, 1.2f, 0.45f, 6, 0.85f, 1400}),
        row(Dub, "DRIP TANK", spring, {3, 0, 0.2f, 0.1f, 0.4f, 300, 0.4f, 0.85f, 0, 1.2f, 0.45f, 6, 0.85f, 1400}),
        row(Dub, "SIREN SWEEP", sweep, {2, 0.4f, 0.3f, 0.2f, 0.78f, 200, 0.3f, 0.2f, 2, 4, 0.8f, 9, 0.85f, 1400}),  // feedback and reso trimmed: it ran 4x hotter than the rest
        row(Dub, "HPF RISE", sweep, {4, 0.3f, 0.2f, 0.1f, 0.6f, 300, 0.3f, 0.2f, 2, 0.1f, 0.9f, 8, 0.85f, 1400}),
        row(Dub, "LPF SWIRL", sweep, {3, 0.3f, 0.3f, 0.2f, 0.65f, 200, 0.4f, 0.3f, 1, 0.7f, 0.6f, 9, 0.85f, 1400}),
        row(Dub, "RUNAWAY", sweep, {3, 0.3f, 0.6f, 0.3f, 0.95f, 150, 0.5f, 0.3f, 1, 0.25f, 0.5f, 10, 0.85f, 1400}),
        row(Dub, "SHORT THROW", throws, {0, 0, 0.2f, 0, 0.4f, 500, 0.3f, 0.1f, 0, 1.2f, 0.45f, 6, 0.8f, 600}),
        row(Dub, "LONG THROW", throws, {6, 0.4f, 0.3f, 0.2f, 0.8f, 200, 0.6f, 0.4f, 0, 1.2f, 0.45f, 6, 1, 4000}),
        row(Dub, "SPLASH THROW", throws, {3, 0.2f, 0.3f, 0.1f, 0.6f, 300, 1, 0.6f, 0, 1.2f, 0.45f, 6, 1, 2500}),
    };
}

std::vector<Preset> masterPresets() {
    // LIMITER, THRESHOLD, CEILING, LOW, LOW FREQ, MID, MID FREQ, MID Q, HIGH, HIGH FREQ, SAT DRIVE, SAT MIX, WIDTH
    const char* lvl = "LEVEL", *eq = "EQ", *colour = "COLOUR", *stereo = "STEREO";
    return {
        row(Master, "DEFAULT", lvl, {1, -3, -0.3f, 0, 120, 0, 1000, 0.9f, 0, 6000, 1.6f, 0, 1}),
        row(Master, "TRANSPARENT", lvl, {1, -1, -0.3f, 0, 120, 0, 1000, 0.9f, 0, 6000, 1.6f, 0, 1}),
        row(Master, "SAFE CEILING", lvl, {1, -6, -1, 0, 120, 0, 1000, 0.9f, 0, 6000, 1.6f, 0, 1}),
        row(Master, "LOUD", lvl, {1, -8, -0.3f, 0, 120, 0, 1000, 0.9f, 0, 6000, 2, 0.2f, 1}),
        row(Master, "MAXIMISE", lvl, {1, -12, -0.1f, 1.5f, 120, 0, 1000, 0.9f, 1.5f, 6000, 2.5f, 0.3f, 1}),
        row(Master, "NO LIMITER", lvl, {0, -3, -0.3f, 0, 120, 0, 1000, 0.9f, 0, 6000, 1.6f, 0, 1}),
        row(Master, "BASS BOOST", eq, {1, -3, -0.3f, 4, 80, -1, 300, 0.8f, 0, 6000, 1.6f, 0, 1}),
        row(Master, "SMILE", eq, {1, -3, -0.3f, 3, 120, -2.5f, 900, 0.9f, 3, 6000, 1.6f, 0, 1}),
        row(Master, "DE-MUD", eq, {1, -3, -0.3f, 0, 120, -3, 300, 1.2f, 0, 6000, 1.6f, 0, 1}),
        row(Master, "MID FOCUS", eq, {1, -3, -0.3f, 0, 120, 2, 2000, 0.7f, 0, 6000, 1.6f, 0, 0.9f}),
        row(Master, "BRIGHT", eq, {1, -3, -0.3f, 0, 120, 0, 1000, 0.9f, 4, 8000, 1.6f, 0, 1}),
        row(Master, "DARK", eq, {1, -3, -0.3f, 0, 120, 0, 1000, 0.9f, -5, 5000, 1.6f, 0, 1}),
        row(Master, "CLUB SYSTEM", eq, {1, -6, -0.3f, 3, 60, -2, 400, 1.2f, 1, 10000, 1.6f, 0, 1.1f}),
        row(Master, "WARM GLUE", colour, {1, -4, -0.3f, 2, 100, 0, 1000, 0.9f, -1.5f, 8000, 2, 0.35f, 1}),
        row(Master, "VINTAGE TAPE", colour, {1, -4, -0.3f, 1.5f, 120, 0, 1000, 0.9f, -3, 9000, 3, 0.5f, 0.9f}),
        row(Master, "HOT SAT", colour, {1, -6, -0.3f, 0, 120, 0, 1000, 0.9f, 0, 6000, 5, 0.6f, 1}),
        row(Master, "RADIO", colour, {1, -6, -0.3f, -10, 300, 4, 1500, 1.5f, -10, 4000, 3, 0.4f, 0.3f}),
        row(Master, "LOFI CRUSH", colour, {1, -8, -0.3f, -4, 120, 0, 1000, 0.9f, -8, 5000, 6, 0.7f, 1}),
        row(Master, "AIR & SPACE", stereo, {1, -3, -0.3f, 0, 120, 0, 1000, 0.9f, 3, 12000, 1.6f, 0, 1.3f}),
        row(Master, "WIDE", stereo, {1, -3, -0.3f, 0, 120, 0, 1000, 0.9f, 0, 6000, 1.6f, 0, 1.6f}),
        row(Master, "SUPER WIDE", stereo, {1, -3, -0.3f, 0, 120, 0, 1000, 0.9f, 0, 6000, 1.6f, 0, 2}),
        row(Master, "MONO CHECK", stereo, {1, -3, -0.3f, 0, 120, 0, 1000, 0.9f, 0, 6000, 1.6f, 0, 0}),
    };
}

// Generated by tools/fxparity/gen_nova_presets.py with the tracker's fxNovaPresets.js: edit the table there.
std::vector<Preset> novaPresets(int block) {
    if (block == Spectral) return {
        row(Spectral, "SPIRAL UP", "SPIRALS", {375, 4, 70, 60, -10, 60, 15, 40}),
        row(Spectral, "SPIRAL DOWN", "SPIRALS", {375, 4, 70, -60, -20, 60, 15, 40}),
        row(Spectral, "BARBER POLE", "SPIRALS", {250, 3, 85, 120, 0, 40, 10, 45}),
        row(Spectral, "SLOW RISE", "SPIRALS", {500, 5, 80, 15, -15, 50, 20, 35}),
        row(Spectral, "DUB SINK", "DUB", {375, 5, 75, -25, -40, 70, 25, 40}),
        row(Spectral, "SPACE STEPS", "DUB", {375, 4, 65, 7, -30, 80, 30, 35}),
        row(Spectral, "METALLIC", "TEXTURE", {120, 1, 80, 200, 30, 30, 0, 40}),
        row(Spectral, "SHIMMER CLOUD", "TEXTURE", {600, 0, 90, 30, 20, 90, 80, 45}),
        row(Spectral, "ROBOT RING", "TEXTURE", {80, 0, 60, 300, 10, 20, 0, 50}),
        row(Spectral, "CLEAN SLAP", "CLEAN", {110, 0, 20, 0, 0, 30, 0, 30}),
        row(Spectral, "TEMPO ECHO", "CLEAN", {375, 3, 45, 0, -20, 60, 10, 35}),
        row(Spectral, "WIDE PING", "CLEAN", {375, 4, 55, 5, -10, 100, 10, 35}),
    };
    if (block == Granular) return {
        row(Granular, "CLOUD", "CLOUDS", {250, 90, 4, 0, 30, 0, 30, 70, 50, 0}),
        row(Granular, "DENSE FOG", "CLOUDS", {400, 200, 8, 0, 60, 20, 40, 100, 60, 0}),
        row(Granular, "SPARSE DUST", "CLOUDS", {600, 40, 1, 0, 80, 0, 10, 100, 45, 0}),
        row(Granular, "OCTAVE UP", "PITCH", {150, 80, 4, 12, 15, 0, 20, 60, 50, 0}),
        row(Granular, "OCTAVE DOWN", "PITCH", {300, 120, 4, -12, 15, 0, 20, 60, 50, 0}),
        row(Granular, "FIFTH SHIMMER", "PITCH", {250, 100, 6, 7, 25, 0, 55, 80, 45, 0}),
        row(Granular, "REVERSE SWELL", "REVERSE", {500, 250, 4, 0, 20, 100, 30, 70, 50, 0}),
        row(Granular, "BACKWARDS STUTTER", "REVERSE", {125, 60, 2, 0, 0, 100, 0, 40, 60, 0}),
        row(Granular, "HALF REVERSE", "REVERSE", {300, 120, 4, 0, 30, 50, 30, 80, 50, 0}),
        row(Granular, "FREEZE PAD", "FREEZE", {250, 180, 8, 0, 50, 20, 0, 100, 70, 1}),
        row(Granular, "FREEZE OCTAVE", "FREEZE", {250, 150, 6, 12, 40, 0, 0, 100, 60, 1}),
        row(Granular, "GRAIN DELAY", "DELAY", {375, 60, 3, 0, 5, 0, 50, 50, 40, 0}),
    };
    if (block == Chaos) return {
        row(Chaos, "FIFTH DRONE", "DRONES", {110, 2, 75, 20, 15, 20, 60, 50}),
        row(Chaos, "MINOR RING", "DRONES", {220, 3, 80, 30, 25, 20, 70, 50}),
        row(Chaos, "MAJOR GLOW", "DRONES", {220, 4, 70, 25, 20, 15, 70, 45}),
        row(Chaos, "OCTAVE BELL", "DRONES", {440, 1, 90, 10, 10, 10, 50, 45}),
        row(Chaos, "SUS HAZE", "DRONES", {165, 5, 60, 35, 30, 20, 80, 50}),
        row(Chaos, "CLUSTER STORM", "CHAOS", {300, 6, 70, 80, 70, 40, 100, 60}),
        row(Chaos, "WILD ATTRACTOR", "CHAOS", {220, 2, 85, 100, 90, 30, 100, 55}),
        row(Chaos, "SLOW DRIFT", "CHAOS", {110, 3, 75, 60, 8, 20, 80, 50}),
        row(Chaos, "METAL HIT", "PERCUSSION", {800, 6, 90, 40, 50, 60, 60, 50}),
        row(Chaos, "TUNED DRUMS", "PERCUSSION", {180, 2, 85, 15, 30, 50, 40, 45}),
        row(Chaos, "UNISON BEAT", "SUBTLE", {220, 0, 80, 5, 20, 20, 40, 45}),
        row(Chaos, "GENTLE BODY", "SUBTLE", {150, 2, 40, 10, 15, 10, 50, 25}),
    };
    if (block == Entangle) return {
        row(Entangle, "CLASSIC 6", "CLASSIC", {1, 0.3f, 70, 800, 40, 30, 90, 50}),
        row(Entangle, "SLOW 12", "CLASSIC", {3, 0.08f, 80, 600, 60, 40, 90, 50}),
        row(Entangle, "FAST 4", "CLASSIC", {0, 4, 50, 1200, 20, 20, 90, 50}),
        row(Entangle, "JET", "CLASSIC", {3, 0.15f, 90, 1500, 85, 30, 45, 50}),
        row(Entangle, "ENTANGLED", "ENTANGLED", {1, 0.3f, 70, 800, 50, 100, 90, 50}),
        row(Entangle, "CHASING NOTCHES", "ENTANGLED", {2, 0.5f, 60, 900, 60, 80, 180, 50}),
        row(Entangle, "HIT REACTIVE", "ENTANGLED", {1, 0.05f, 30, 700, 50, 100, 0, 50}),
        row(Entangle, "STEREO SPIN", "ENTANGLED", {1, 1.2f, 80, 1000, 30, 60, 180, 50}),
        row(Entangle, "NEGATIVE", "COLOUR", {1, 0.4f, 70, 700, -70, 40, 90, 50}),
        row(Entangle, "DEEP SWIRL", "COLOUR", {3, 0.2f, 100, 500, 75, 70, 120, 55}),
        row(Entangle, "SUBTLE MOVE", "SUBTLE", {0, 0.2f, 40, 800, 10, 20, 90, 30}),
        row(Entangle, "WIDE AIR", "SUBTLE", {1, 0.1f, 50, 2000, 20, 50, 180, 35}),
    };
    if (block == Murf) return {
        row(Murf, "RISING STEPS", "RHYTHM", {0, 3, 30, 60, 0, 20, 100, 0, 80, 80, 80, 80, 80, 80, 80, 80}),
        row(Murf, "FALLING STEPS", "RHYTHM", {1, 3, 30, 60, 0, 20, 100, 0, 80, 80, 80, 80, 80, 80, 80, 80}),
        row(Murf, "BOUNCE 16", "RHYTHM", {2, 3, 25, 70, 0, 25, 100, 0, 80, 80, 80, 80, 80, 80, 80, 80}),
        row(Murf, "GALLOP", "RHYTHM", {11, 4, 20, 65, 0, 30, 100, 0, 80, 80, 80, 80, 80, 80, 80, 80}),
        row(Murf, "CLAVE FUNK", "RHYTHM", {12, 3, 15, 70, 0, 35, 100, 0, 80, 80, 80, 80, 80, 80, 80, 80}),
        row(Murf, "SLOW SWELLS", "PADS", {23, 1, 90, 50, 30, 10, 80, 0, 80, 80, 80, 80, 80, 80, 80, 80}),
        row(Murf, "VOWEL TALK", "PADS", {17, 2, 60, 75, 20, 20, 90, 0, 80, 80, 80, 80, 80, 80, 80, 80}),
        row(Murf, "SHIMMER ARP", "ARP", {15, 5, 20, 70, 0, 20, 100, 0, 80, 80, 80, 80, 80, 80, 80, 80}),
        row(Murf, "ARP 1-3-5", "ARP", {9, 3, 25, 80, 0, 20, 100, 0, 80, 80, 80, 80, 80, 80, 80, 80}),
        row(Murf, "LOW HIGH DUB", "DUB", {16, 1, 40, 60, 40, 40, 70, 0, 100, 100, 40, 40, 40, 40, 100, 100}),
        row(Murf, "RANDOM GRIT", "DIRTY", {18, 3, 10, 85, 0, 80, 100, -3, 80, 80, 80, 80, 80, 80, 80, 80}),
        row(Murf, "SUBTLE MOTION", "SUBTLE", {21, 1, 70, 40, 20, 10, 40, 0, 80, 80, 80, 80, 80, 80, 80, 80}),
    };
    if (block == Wah) return {
        row(Wah, "HALF COCKED", "PEDAL", {55, 0, 0, 1.5f, 70, 60, 4, 100}),
        row(Wah, "TOE SCREAM", "PEDAL", {92, 0, 0, 1.5f, 70, 65, 6, 100}),
        row(Wah, "HEEL GROWL", "PEDAL", {12, 0, 0, 1.5f, 70, 55, 6, 100}),
        row(Wah, "CRY BABY MID", "PEDAL", {50, 1, 0, 1.5f, 70, 50, 4, 100}),
        row(Wah, "SLOW AUTO", "AUTO", {50, 0, 1, 0.5f, 80, 50, 4, 100}),
        row(Wah, "FAST AUTO", "AUTO", {50, 1, 1, 4, 60, 50, 3, 100}),
        row(Wah, "WIDE SWEEP", "AUTO", {50, 2, 1, 1, 100, 60, 4, 100}),
        row(Wah, "FUNK ENVELOPE", "ENVELOPE", {10, 0, 2, 1.5f, 90, 60, 4, 100}),
        row(Wah, "BASS QUACK", "ENVELOPE", {0, 2, 2, 1.5f, 100, 70, 6, 100}),
        row(Wah, "SOFT TOUCH", "ENVELOPE", {30, 1, 2, 1.5f, 60, 40, 2, 80}),
        row(Wah, "VOCAL FILTER", "COLOUR", {40, 0, 0, 1.5f, 70, 85, 5, 100}),
        row(Wah, "PARALLEL WAH", "COLOUR", {60, 1, 1, 2, 60, 50, 4, 50}),
    };
    if (block == Microcosm) return {
        row(Microcosm, "MOSAIC", "MICRO LOOP", {0, 0, 50, 30, 40, 2, 50, 25, 50, 0, 0, 0}),
        row(Microcosm, "SEQUENCE FIFTHS", "MICRO LOOP", {1, 0, 60, 30, 40, 2, 50, 30, 50, 0, 0, 0}),
        row(Microcosm, "GLIDE OCTAVES", "MICRO LOOP", {2, 0, 60, 40, 50, 4, 45, 35, 50, 0, 0, 0}),
        row(Microcosm, "HAZE", "GRANULES", {3, 1, 70, 40, 60, 2, 40, 50, 60, 0, 0, 0}),
        row(Microcosm, "TUNNEL", "GRANULES", {4, 0, 60, 50, 70, 4, 35, 60, 60, 0, 0, 0}),
        row(Microcosm, "STRUM CHORDS", "GRANULES", {5, 0, 80, 30, 50, 2, 50, 40, 50, 0, 0, 0}),
        row(Microcosm, "BLOCKS", "GLITCH", {6, 0, 60, 20, 10, 0, 55, 10, 60, 0, 0, 0}),
        row(Microcosm, "INTERRUPT", "GLITCH", {7, 1, 70, 10, 5, 0, 50, 10, 60, 0, 0, 0}),
        row(Microcosm, "ARPEGGIO", "GLITCH", {8, 0, 60, 30, 30, 0, 50, 25, 55, 0, 0, 0}),
        row(Microcosm, "MULTI TAP", "MULTI DELAY", {9, 1, 70, 50, 40, 2, 45, 30, 45, 0, 0, 0}),
        row(Microcosm, "WARPED TAPE", "MULTI DELAY", {10, 2, 60, 40, 40, 4, 40, 40, 50, 0, 0, 0}),
        row(Microcosm, "REVERSE CLOUD", "REVERSE", {3, 2, 80, 40, 70, 2, 40, 60, 60, 0, 0, 1}),
    };
    if (block == StageIr) return {
        row(StageIr, "SP-1200", "SAMPLERS", {0, 0, 20, 20000, 1, 100, 0}),
        row(StageIr, "S950", "SAMPLERS", {1, 0, 20, 20000, 4, 100, 0}),
        row(StageIr, "MPC60", "SAMPLERS", {2, 2, 20, 20000, 2, 100, 0}),
        row(StageIr, "DESK WARMTH", "STAGES", {3, 4, 20, 20000, 0, 100, -2}),
        row(StageIr, "CASSETTE", "STAGES", {4, 3, 40, 14000, 0, 100, 0}),
        row(StageIr, "BROKEN TAPE", "LO-FI", {5, 6, 80, 9000, 3, 100, -2}),
        row(StageIr, "RADIO", "LO-FI", {6, 6, 200, 6000, 0, 100, 0}),
        row(StageIr, "TELEPHONE", "LO-FI", {7, 8, 300, 3600, 3, 100, 0}),
        row(StageIr, "MEGAPHONE", "LO-FI", {8, 10, 400, 5000, 0, 100, -3}),
        row(StageIr, "GUITAR CAB", "SPEAKERS", {9, 6, 60, 8000, 0, 100, -2}),
        row(StageIr, "4X12 CAB", "SPEAKERS", {10, 8, 60, 7000, 0, 100, -3}),
        row(StageIr, "SPRING", "SPACES", {12, 0, 100, 8000, 0, 40, 0}),
    };
    if (block == Stutter) return {
        row(Stutter, "1/16 REPEAT", "STUTTER", {3, 1, 0, 0, 0, 15, 1, 50, 120, 100, 0, 0}),
        row(Stutter, "1/32 ROLL", "STUTTER", {5, 1, 0, 0, 10, 10, 1, 50, 120, 100, 0, 0}),
        row(Stutter, "1/8 TRIPLET", "STUTTER", {2, 1, 0, 0, 0, 15, 1, 50, 120, 100, 0, 0}),
        row(Stutter, "GLITCH 1/64", "STUTTER", {7, 1, 0, 0, 0, 5, 1, 50, 120, 100, 0, 0}),
        row(Stutter, "TAPE DROP", "PITCH", {3, 1, 0, -12, 20, 20, 1, 50, 120, 100, 0, 0}),
        row(Stutter, "OCTAVE UP ROLL", "PITCH", {5, 1, 0, 12, 0, 15, 1, 50, 120, 100, 0, 0}),
        row(Stutter, "REVERSE 1/8", "REVERSE", {1, 1, 1, 0, 0, 20, 1, 50, 120, 100, 0, 0}),
        row(Stutter, "PING PONG 1/16", "REVERSE", {3, 1, 2, 0, 0, 20, 1, 50, 120, 100, 0, 0}),
        row(Stutter, "GRID CYCLE", "TAPS", {3, 4, 0, 0, 0, 15, 1, 50, 120, 100, 0, 0}),
        row(Stutter, "FADING ECHO", "TAPS", {1, 2, 0, 0, 40, 25, 1, 50, 120, 100, 0, 0}),
        row(Stutter, "SOFT CLOUD", "FREEZE", {3, 1, 0, 0, 0, 15, 1, 60, 150, 100, 0, 0}),
        row(Stutter, "GRAIN STORM", "FREEZE", {3, 1, 2, 0, 0, 15, 0, 90, 60, 100, 0, 0}),
    };
    if (block == Snap) return {
        row(Snap, "PUNCHY DRUMS", "DRUMS", {40, 0, 40, 0, -14, 4, 6, 120, 0, 0, 1, 3, -0.5f, 100}),
        row(Snap, "SNAP KICK", "DRUMS", {70, -20, 30, 2, -16, 4, 8, 100, 0, 0, 1, 3, -0.5f, 100}),
        row(Snap, "TIGHT SNARE", "DRUMS", {50, -40, 30, 0, -18, 5, 4, 80, 0, 0, 1, 4, -0.5f, 100}),
        row(Snap, "LONG ROOM", "DRUMS", {10, 60, 60, 0, -20, 3, 10, 200, 0, 0, 1, 3, -0.5f, 100}),
        row(Snap, "SOFTEN HITS", "SMOOTH", {-60, 20, 40, 0, -12, 3, 10, 150, 0, 0, 1, 2, -0.5f, 100}),
        row(Snap, "BUS GLUE", "SMOOTH", {0, 0, 50, 0, -10, 2, 20, 300, 0, 0, 1, 2, -0.3f, 100}),
        row(Snap, "SP-1200 CRUNCH", "LO-FI", {40, 0, 40, 3, -14, 4, 6, 120, 2, 3, 1, 3, -0.5f, 100}),
        row(Snap, "8-BIT DRUMS", "LO-FI", {30, 0, 40, 3, -12, 4, 6, 120, 4, 4, 1, 3, -0.5f, 100}),
        row(Snap, "LINEAR CRUSH", "LO-FI", {30, 0, 40, 0, -14, 4, 6, 120, 5, 5, 0, 2, -1, 100}),
        row(Snap, "NEW YORK SMASH", "PARALLEL", {60, 20, 40, 6, -30, 10, 2, 80, 0, 0, 1, 8, -0.5f, 50}),
        row(Snap, "LIMIT HOT", "LIMIT", {0, 0, 40, 6, -6, 20, 0.5f, 60, 0, 0, 1, 0, -0.3f, 100}),
        row(Snap, "GENTLE SHAPE", "SUBTLE", {20, 0, 50, 0, -8, 2, 10, 200, 0, 0, 1, 1, -0.5f, 100}),
    };
    return {};
}

void loadPreset(BlockValues& b, int block, const Preset& p, bool reset) {
    if (reset) {
        const bool on = b.on;
        b = defaults(block);
        b.on = on;
    }
    for (const auto& [id, v] : p.values) b.set(block, id.c_str(), v);
}
}  // namespace

const std::vector<Preset>& presets(int block) {
    static const std::vector<Preset> none;
    static const std::array<std::vector<Preset>, kBlockCount> all = [] {
        std::array<std::vector<Preset>, kBlockCount> a;
        a[Vcf] = vcfPresets();
        a[ADrive] = adrivePresets();
        a[Tape] = tapePresets();
        a[Juno] = junoPresets();
        a[Bbd] = bbdPresets();
        a[Echo] = echoPresets();
        for (int b : {int(Spectral), int(Granular), int(Chaos), int(Entangle), int(Murf), int(Wah), int(Microcosm), int(StageIr), int(Stutter), int(Snap)}) a[size_t(b)] = novaPresets(b);
        a[Track] = trackPresets();
        a[Dub] = dubPresets();
        a[Master] = masterPresets();
        return a;
    }();
    return block >= 0 && block < kBlockCount ? all[size_t(block)] : none;
}

void applyPreset(StripConfig& c, int block, int presetIndex) {
    const auto& list = presets(block);
    if (block == Master || presetIndex < 0 || presetIndex >= int(list.size())) return;
    loadPreset(c.blocks[size_t(block)], block, list[size_t(presetIndex)], true);
    if (block < kInsertCount) c.blocks[size_t(block)].on = true;
}

void applyPreset(MasterConfig& c, int presetIndex) {
    const auto& list = presets(Master);
    if (presetIndex < 0 || presetIndex >= int(list.size())) return;
    loadPreset(c.fx, Master, list[size_t(presetIndex)], true);
    c.fx.on = true;
}

void applyModeDefaults(StripConfig& c, int block) {
    if (block != Bbd) return;
    const int mode = int(c.blocks[Bbd].get(Bbd, "mode"));
    loadPreset(c.blocks[Bbd], Bbd, presets(Bbd)[size_t(std::max(0, std::min(5, mode)))], false);
}

void syncDubDelay(StripConfig& c, double bpm) {
    static const double rows[] = {0.25, 0.333, 0.5, 0.75, 1, 1.5, 2};
    const auto& d = c.blocks[Dub];
    const int div = std::max(0, std::min(6, int(d.get(Dub, "delayDiv"))));
    const double quarter = 60.0 / std::max(20.0, std::min(220.0, bpm > 0 ? bpm : 120.0));
    c.blocks[Track].set(Track, "delayTime", float(std::max(0.01, std::min(1.0, rows[div] * quarter))));
    c.blocks[Track].set(Track, "delayFeedback", d.get(Dub, "feedback"));
}

double echoHeadSeconds(const BlockValues& e, double bpm) {
    static const double beats[] = {0, 0.25, 1.0 / 3, 0.5, 0.75, 1};
    const int sync = std::max(0, std::min(5, int(e.get(Echo, "sync"))));
    if (sync > 0) return std::min(0.9, 60.0 / std::max(20.0, bpm > 0 ? bpm : 120.0) * beats[sync]);
    return std::max(0.03, e.get(Echo, "rate") / 1000.0);
}

// ---- JSON ----------------------------------------------------------------------------------------------------
namespace {

double num(const json& j, const char* k, double d) {
    auto it = j.find(k);
    return it != j.end() && it->is_number() ? it->get<double>() : d;
}

json blockJson(int block, const BlockValues& b, bool withOn) {
    json o = json::object();
    if (withOn) o["on"] = b.on;
    const auto& s = spec(block);
    for (size_t i = 0; i < s.params.size(); ++i) {
        const auto& p = s.params[i];
        if (p.sw) o[p.id] = b.v[i] >= 0.5f;
        else if (p.isSelect()) o[p.id] = p.jsonOption(int(b.v[i]));
        else o[p.id] = b.v[i];
    }
    return o;
}

void blockFromJson(int block, BlockValues& b, const json& o, bool withOn) {
    if (!o.is_object()) return;
    if (withOn) b.on = o.value("on", false);
    const auto& s = spec(block);
    for (size_t i = 0; i < s.params.size(); ++i) {
        const auto& p = s.params[i];
        auto it = o.find(p.id);
        if (it == o.end()) continue;
        if (p.sw && it->is_boolean()) {
            b.v[i] = it->get<bool>() ? 1.f : 0.f;
        } else if (p.isSelect() && it->is_string()) {
            const int k = p.optionFromJson(it->get<std::string>());
            if (k >= 0) b.v[i] = float(k);
        } else if (it->is_number()) {
            b.v[i] = p.clamp(it->get<float>());
        }
    }
}

}  // namespace

json stripToJson(const StripConfig& c) {
    json j = json::object();
    j["volume"] = c.volume;
    j["pan"] = c.pan;
    j["mute"] = c.mute;
    j["solo"] = c.solo;
    j["phase"] = c.phase;
    json fx = blockJson(Track, c.blocks[Track], false);
    json off = json::object();
    for (int f = 0; f < kFixedCount; ++f)
        if (c.off[f]) off[fixedId(f)] = true;
    fx["off"] = off;
    fx["vcf"] = blockJson(Vcf, c.blocks[Vcf], true);
    fx["dub"] = blockJson(Dub, c.blocks[Dub], false);
    json order = json::array();
    for (int t : c.order) order.push_back(spec(t).id);
    fx["order"] = order;
    for (int b = ADrive; b < kInsertCount; ++b) fx[spec(b).id] = blockJson(b, c.blocks[b], true);
    j["fx"] = fx;
    return j;
}

StripConfig stripFromJson(const json& j) {
    StripConfig c;
    if (!j.is_object()) return c;
    c.volume = float(std::max(0.0, std::min(1.5, num(j, "volume", 1))));
    c.pan = float(std::max(-1.0, std::min(1.0, num(j, "pan", 0))));
    c.mute = j.value("mute", false);
    c.solo = j.value("solo", false);
    c.phase = j.value("phase", false);
    auto fit = j.find("fx");
    if (fit == j.end() || !fit->is_object()) return c;
    const json& fx = *fit;
    blockFromJson(Track, c.blocks[Track], fx, false);
    if (auto o = fx.find("off"); o != fx.end() && o->is_object())
        for (int f = 0; f < kFixedCount; ++f) c.off[f] = o->value(fixedId(f), false);
    if (auto v = fx.find("vcf"); v != fx.end()) blockFromJson(Vcf, c.blocks[Vcf], *v, true);
    else if (num(fx, "cutoff", 20000) < 19000) {
        // The tracker's migrateLegacyFilter: an old plain cutoff becomes the SEM low-pass.
        auto& v2 = c.blocks[Vcf];
        v2.on = true;
        v2.set(Vcf, "model", 2);
        v2.set(Vcf, "cutoff", float(num(fx, "cutoff", 20000)));
        v2.set(Vcf, "reso", float(std::min(0.95, std::max(0.0, (num(fx, "resonance", 1) - 0.7) / 20))));
        v2.set(Vcf, "drive", 0);
        c.blocks[Track].set(Track, "cutoff", 20000);
        c.blocks[Track].set(Track, "resonance", 1);
    }
    if (auto d = fx.find("dub"); d != fx.end()) blockFromJson(Dub, c.blocks[Dub], *d, false);
    for (int b = ADrive; b < kInsertCount; ++b)
        if (auto m = fx.find(spec(b).id); m != fx.end()) blockFromJson(b, c.blocks[b], *m, true);
    if (auto o = fx.find("order"); o != fx.end() && o->is_array()) {
        std::vector<int> ord;
        for (const auto& t : *o) {
            if (!t.is_string()) continue;
            for (int b = 0; b < kInsertCount; ++b)
                if (spec(b).id == t.get<std::string>() && std::find(ord.begin(), ord.end(), b) == ord.end()) ord.push_back(b);
        }
        for (int b : kDefaultOrder)  // as the tracker's insertOrder: missing blocks follow in the default order
            if (std::find(ord.begin(), ord.end(), b) == ord.end()) ord.push_back(b);
        for (int i = 0; i < kInsertCount; ++i) c.order[i] = ord[i];
    }
    return c;
}

json masterToJson(const MasterConfig& c) {
    json j = json::object();
    j["bypass"] = !c.fx.on;
    const auto& s = spec(Master);
    for (size_t i = 0; i < s.params.size(); ++i) {
        if (s.params[i].id == "limiter") j["limiter"] = c.fx.v[i] > 0.5f;
        else j[s.params[i].id] = c.fx.v[i];
    }
    j["volume"] = c.volume;
    return j;
}

MasterConfig masterFromJson(const json& j) {
    MasterConfig c;
    if (!j.is_object()) return c;
    c.fx.on = !j.value("bypass", false);
    const auto& s = spec(Master);
    for (size_t i = 0; i < s.params.size(); ++i) {
        auto it = j.find(s.params[i].id);
        if (it == j.end()) continue;
        if (s.params[i].id == "limiter" && it->is_boolean()) c.fx.v[i] = it->get<bool>() ? 1.f : 0.f;
        else if (it->is_number()) c.fx.v[i] = s.params[i].clamp(it->get<float>());
    }
    c.volume = float(std::max(0.0, std::min(1.5, num(j, "volume", 1))));
    return c;
}

// ---- targets -------------------------------------------------------------------------------------------------
std::string targetString(const Target& t) {
    const std::string who = t.strip < 0 ? "m" : std::to_string(t.strip);
    auto blockId = [&]() -> std::string {
        if (t.block >= kBlockCount && t.block < kBlockCount + kFixedCount) return fixedId(t.block - kBlockCount);
        return spec(t.block).id;
    };
    switch (t.kind) {
        case Target::Param: return "fx:" + who + ":" + spec(t.block).id + ":" + spec(t.block).params[t.param].id;
        case Target::On: return "fxon:" + who + ":" + blockId();
        case Target::Throw: return "fxthrow:" + who + ":" + blockId();
        case Target::Volume: return "mix:" + who + ":volume";
        case Target::Pan: return "mix:" + who + ":pan";
        case Target::Mute: return "mix:" + who + ":mute";
        case Target::Solo: return "mix:" + who + ":solo";
        default: return {};
    }
}

Target parseTarget(const std::string& s) {
    Target t;
    std::vector<std::string> p;
    size_t a = 0;
    for (size_t i = 0; i <= s.size(); ++i)
        if (i == s.size() || s[i] == ':') { p.push_back(s.substr(a, i - a)); a = i + 1; }
    if (p.size() < 3) return t;
    t.strip = p[1] == "m" ? -1 : std::atoi(p[1].c_str());
    auto findBlock = [](const std::string& id) {
        for (int b = 0; b < kBlockCount; ++b)
            if (spec(b).id == id) return b;
        for (int f = 0; f < kFixedCount; ++f)
            if (id == fixedId(f)) return int(kBlockCount) + f;
        return -1;
    };
    if (p[0] == "fx" && p.size() == 4) {
        t.block = findBlock(p[2]);
        if (t.block < 0 || t.block >= kBlockCount) return Target{};
        t.param = spec(t.block).index(p[3]);
        t.kind = t.param >= 0 ? Target::Param : Target::None;
    } else if ((p[0] == "fxon" || p[0] == "fxthrow") && p.size() == 3) {
        t.block = findBlock(p[2]);
        t.kind = t.block < 0 ? Target::None : p[0] == "fxon" ? Target::On : Target::Throw;
    } else if (p[0] == "mix" && p.size() == 3) {
        t.kind = p[2] == "volume" ? Target::Volume : p[2] == "pan" ? Target::Pan : p[2] == "mute" ? Target::Mute
               : p[2] == "solo" ? Target::Solo : Target::None;
    }
    if (t.kind == Target::None) return Target{};
    return t;
}

bool applyCc(const Target& t, int cc, StripConfig* s, MasterConfig* m) {
    const bool high = cc >= 64;
    switch (t.kind) {
        case Target::Param: {
            const float v = spec(t.block).params[t.param].fromCc(cc);
            if (t.block == Master) { if (!m) return false; m->fx.v[t.param] = v; return true; }
            if (!s) return false;
            s->blocks[t.block].v[t.param] = v;
            return true;
        }
        case Target::On:
            if (t.block == Master) { if (!m) return false; m->fx.on = high; return true; }
            if (!s) return false;
            if (t.block >= kBlockCount) s->off[t.block - kBlockCount] = !high;
            else s->blocks[t.block].on = high;
            return true;
        case Target::Volume:
            if (t.strip < 0) { if (!m) return false; m->volume = cc / 127.f; return true; }
            if (!s) return false;
            s->volume = cc / 127.f;
            return true;
        case Target::Pan:
            if (!s) return false;
            s->pan = std::max(-1.f, std::min(1.f, (cc - 64) / 63.f));
            return true;
        case Target::Mute: if (!s) return false; s->mute = high; return true;
        case Target::Solo: if (!s) return false; s->solo = high; return true;
        default: return false;  // throws are momentary: the mixer handles them
    }
}

}  // namespace maxdesk::fx
