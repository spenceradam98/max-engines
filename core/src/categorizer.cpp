#include "maxdesk/categorizer.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <map>

namespace maxdesk {
namespace {

constexpr size_t kN = size_t(Category::Count);

struct Meta { const char* id; const char* label; uint16_t es2; const char* slice; };
// ES2 OSC categories: 0 Analog,1 Audio In,2 Kick,3 Snare,4 Clap,5 HiHat,6 Cymbal,7 Hits,8 Shots,9 Voice,10 SE,
// 11 FX,12 Tom,13 Perc.,14 Phrase,15 Loop,16 PCM,17 User
constexpr Meta kMeta[kN] = {
    {"kick", "Kicks", 2, "kick"},           {"snare", "Snares", 3, "snare"},
    {"clap", "Claps", 4, "snare"},          {"hihat_closed", "Closed Hats", 5, "hat"},
    {"hihat_open", "Open Hats", 5, "hat"},  {"cymbal", "Cymbals", 6, "hat"},
    {"tom", "Toms", 12, "perc"},            {"percussion", "Percussion", 13, "perc"},
    {"rave_stab", "Rave Stabs", 7, "perc"}, {"piano_hit", "Piano Hits", 7, "perc"},
    {"bass", "Bass", 16, "perc"},           {"vocal", "Vocals", 9, "perc"},
    {"loop", "Loops", 15, "perc"},          {"break", "Breaks", 15, "perc"},
    {"fx", "FX", 11, "perc"},               {"other", "Other", 17, "perc"},
};

// Fuzzy memberships.
inline float rise(float x, float a, float b) { return std::clamp((x - a) / (b - a), 0.f, 1.f); }
inline float fall(float x, float a, float b) { return 1.f - rise(x, a, b); }
inline float trap(float x, float a, float b, float c, float d) { return std::min(rise(x, a, b), fall(x, c, d)); }

using Scores = std::array<float, kN>;
inline float& S(Scores& s, Category c) { return s[size_t(c)]; }

Scores dspScores(const Features& f, bool slice) {
    Scores s{};
    const float d = float(f.activeSec);
    const float sharp = f.transientSharpness;
    const float noisy = fall(f.pitchConfidence, 0.55f, 0.85f);
    const float tonal = std::max(rise(f.pitchConfidence, 0.65f, 0.9f), rise(float(f.chordness), 1.5f, 3.f));
    const float loopGate = slice ? 0.f : rise(float(f.onsetCount), 3.f, 7.f) * rise(f.bpmConfidence, 0.15f, 0.4f) * rise(d, 0.8f, 1.4f) *
                           fall(f.firstPeakMs, 60.f, 250.f);  // loops start on a hit; risers don't
    const float one = 1.f - loopGate;
    const float durShort = slice ? 1.f : fall(d, 1.0f, 2.0f);

    S(s, Category::Kick) = one * durShort * rise(f.bandLow, 0.2f, 0.4f) *
        (0.35f * rise(f.bandLow, 0.35f, 0.65f) + 0.25f * fall(f.centroidHz, 300.f, 1500.f) + 0.25f * rise(sharp, 0.3f, 0.7f) +
         0.15f * (slice ? 1.f : fall(f.sustainRatio, 0.2f, 0.45f)));
    S(s, Category::Bass) = slice ? 0.f : one * rise(f.pitchConfidence, 0.7f, 0.9f) * fall(f.pitchHz, 150.f, 300.f) *
        rise(f.bandLow, 0.25f, 0.5f) *  // energy really sits below 150 Hz (not a chord's virtual root)
        rise(f.sustainRatio, 0.2f, 0.45f) * rise(d, 0.25f, 0.6f);
    S(s, Category::Tom) = one * durShort * rise(f.pitchConfidence, 0.6f, 0.85f) * trap(f.pitchHz, 70.f, 90.f, 320.f, 450.f) *
        rise(sharp, 0.3f, 0.6f) * fall(f.bandLow, 0.55f, 0.8f) * fall(f.bandHigh, 0.2f, 0.4f) *
        fall(float(f.chordness), 2.f, 3.f) * (slice ? 1.f : fall(f.sustainRatio, 0.35f, 0.6f));  // toms: single pitch, decaying
    const float noiseBody = rise(f.bandMid + f.bandLowMid, 0.4f, 0.7f) * trap(f.centroidHz, 600.f, 1100.f, 5000.f, 7500.f) *
        noisy * fall(f.bandHigh, 0.45f, 0.7f) * fall(f.bandLow, 0.35f, 0.6f);
    S(s, Category::Snare) = one * durShort * noiseBody * rise(sharp, 0.3f, 0.6f) * (slice ? 1.f : trap(f.decayMs, 30.f, 70.f, 450.f, 800.f)) *
        (slice ? 1.f : fall(float(f.attackBursts), 1.5f, 2.5f));
    // Claps: several slaps in the first ~40 ms; the loudest slap can come late, so no sharp-attack requirement.
    S(s, Category::Clap) = slice ? 0.f : one * durShort * noiseBody * rise(float(f.attackBursts), 1.5f, 2.5f);
    const float hatBody = rise(f.bandHigh, 0.35f, 0.65f) * rise(f.centroidHz, 3500.f, 6500.f) * noisy;
    S(s, Category::HiHatClosed) = one * hatBody * (slice ? 1.f : fall(d, 0.15f, 0.35f)) * rise(sharp, 0.3f, 0.6f);
    S(s, Category::HiHatOpen) = slice ? 0.f : one * hatBody * trap(d, 0.15f, 0.3f, 0.9f, 1.4f);
    S(s, Category::Cymbal) = slice ? 0.f : one * hatBody * rise(d, 0.8f, 1.5f);
    S(s, Category::Percussion) = one * durShort * rise(sharp, 0.3f, 0.6f) * (slice ? 0.3f : 0.3f * fall(d, 0.5f, 1.0f)) *
        (1.f - 0.7f * tonal * rise(float(f.chordness), 2.f, 3.f));  // chords aren't percussion
    S(s, Category::RaveStab) = slice ? 0.f : one * tonal * rise(sharp, 0.35f, 0.65f) * trap(d, 0.08f, 0.15f, 1.0f, 1.6f) *
        trap(f.centroidHz, 350.f, 700.f, 5000.f, 8000.f) * rise(f.sustainRatio, 0.25f, 0.5f) * (0.6f + 0.4f * rise(float(f.chordness), 1.5f, 3.f));
    S(s, Category::PianoHit) = slice ? 0.f : one * tonal * rise(sharp, 0.35f, 0.65f) * rise(f.decayMs, 300.f, 700.f) *
        trap(f.sustainRatio, 0.03f, 0.08f, 0.35f, 0.5f) * rise(d, 0.4f, 0.8f) * fall(f.pitchHz > 0 ? f.pitchHz : 300.f, 1500.f, 3000.f);
    S(s, Category::Vocal) = slice ? 0.f : one * 0.06f * rise(f.pitchConfidence, 0.6f, 0.8f) * trap(f.pitchHz, 90.f, 120.f, 700.f, 1000.f) *
        fall(float(f.chordness), 2.f, 4.f) * rise(d, 0.3f, 0.8f);
    // Drum breaks are dense with onsets; melodic/tonal loops are sparser and pitch-stable. (A kick's fundamental makes
    // YIN confident on breaks too, so density leads.)
    const float percussive = std::max(rise(f.onsetRate, 3.f, 6.f), fall(f.pitchConfidence, 0.6f, 0.85f));
    S(s, Category::Break) = loopGate * (0.2f + 0.8f * percussive);
    S(s, Category::Loop) = loopGate * (0.2f + 0.8f * (1.f - percussive));
    S(s, Category::FX) = slice ? 0.f : one * std::max({f.reversedEnvelope ? 0.9f : 0.f,
                                                       rise(f.firstPeakMs, 60.f, 250.f) * rise(d, 0.4f, 1.2f),
                                                       0.8f * rise(d, 1.5f, 3.f) * fall(f.onsetRate, 1.5f, 4.f)});
    S(s, Category::Other) = 0.06f;
    return s;
}

// ---- filename / folder hints ---------------------------------------------------------------------------------
std::vector<std::string> tokenize(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    auto flush = [&] { if (!cur.empty()) { out.push_back(cur); cur.clear(); } };
    for (size_t i = 0; i < s.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (std::isalpha(c)) {
            if (!cur.empty() && std::isdigit(static_cast<unsigned char>(cur.back()))) flush();
            cur.push_back(char(std::tolower(c)));
        } else if (std::isdigit(c)) {
            if (!cur.empty() && std::isalpha(static_cast<unsigned char>(cur.back()))) flush();
            cur.push_back(char(c));
        } else {
            flush();
        }
    }
    flush();
    return out;
}

const std::map<std::string, Category>& tokenTable() {
    static const std::map<std::string, Category> t = {
        {"kick", Category::Kick}, {"kik", Category::Kick}, {"kck", Category::Kick}, {"bd", Category::Kick}, {"bassdrum", Category::Kick},
        {"kicks", Category::Kick},
        {"snare", Category::Snare}, {"snr", Category::Snare}, {"sn", Category::Snare}, {"sd", Category::Snare}, {"snares", Category::Snare},
        {"clap", Category::Clap}, {"clp", Category::Clap}, {"cp", Category::Clap}, {"claps", Category::Clap}, {"handclap", Category::Clap},
        {"hat", Category::HiHatClosed}, {"hats", Category::HiHatClosed}, {"hh", Category::HiHatClosed}, {"hihat", Category::HiHatClosed},
        {"chh", Category::HiHatClosed}, {"closed", Category::HiHatClosed},
        {"ohh", Category::HiHatOpen}, {"oh", Category::HiHatOpen}, {"open", Category::HiHatOpen}, {"openhat", Category::HiHatOpen},
        {"crash", Category::Cymbal}, {"ride", Category::Cymbal}, {"cym", Category::Cymbal}, {"cymbal", Category::Cymbal},
        {"splash", Category::Cymbal}, {"china", Category::Cymbal},
        {"tom", Category::Tom}, {"toms", Category::Tom},
        {"perc", Category::Percussion}, {"percussion", Category::Percussion}, {"conga", Category::Percussion}, {"bongo", Category::Percussion},
        {"shaker", Category::Percussion}, {"tamb", Category::Percussion}, {"tambourine", Category::Percussion},
        {"cowbell", Category::Percussion}, {"rim", Category::Percussion}, {"rimshot", Category::Percussion},
        {"clave", Category::Percussion}, {"block", Category::Percussion}, {"timbale", Category::Percussion},
        {"agogo", Category::Percussion}, {"triangle", Category::Percussion},
        // Genre / generic words ("rave", "jungle", "hits", "drums") are deliberately absent: a "Rave CD" folder says
        // nothing about whether a sound is a kick or a stab.
        {"stab", Category::RaveStab}, {"stabs", Category::RaveStab}, {"hoover", Category::RaveStab},
        {"orch", Category::RaveStab}, {"orchestra", Category::RaveStab}, {"chord", Category::RaveStab}, {"chords", Category::RaveStab}, {"orchhit", Category::RaveStab},
        {"piano", Category::PianoHit}, {"pno", Category::PianoHit}, {"rhodes", Category::PianoHit}, {"keys", Category::PianoHit},
        {"bass", Category::Bass}, {"sub", Category::Bass}, {"reese", Category::Bass},
        {"vox", Category::Vocal}, {"vocal", Category::Vocal}, {"voice", Category::Vocal}, {"acapella", Category::Vocal},
        {"shout", Category::Vocal}, {"chant", Category::Vocal},
        {"loop", Category::Loop}, {"loops", Category::Loop},
        {"break", Category::Break}, {"breaks", Category::Break}, {"breakbeat", Category::Break}, {"amen", Category::Break},
        {"think", Category::Break}, {"apache", Category::Break},
        {"fx", Category::FX}, {"sfx", Category::FX}, {"riser", Category::FX}, {"sweep", Category::FX}, {"impact", Category::FX},
        {"whoosh", Category::FX}, {"laser", Category::FX}, {"zap", Category::FX}, {"siren", Category::FX}, {"noise", Category::FX},
        {"reverse", Category::FX}, {"rev", Category::FX},
    };
    return t;
}

struct Hint { Scores w{}; std::vector<std::string> matched; };

Hint nameHints(const std::string& path) {
    Hint h;
    if (path.empty()) return h;
    namespace fs = std::filesystem;
    const fs::path p = fs::u8path(path);
    const std::pair<std::string, float> parts[] = {
        {p.stem().u8string(), 1.0f},
        {p.parent_path().filename().u8string(), 0.6f},
        {p.parent_path().parent_path().filename().u8string(), 0.3f},
    };
    for (const auto& [part, weight] : parts) {
        const auto toks = tokenize(part);
        const bool open = std::find_if(toks.begin(), toks.end(), [](const std::string& t) { return t == "open" || t == "oh" || t == "ohh"; }) != toks.end();
        for (const auto& t : toks) {
            auto it = tokenTable().find(t);
            if (it == tokenTable().end()) continue;
            Category c = it->second;
            if (c == Category::HiHatClosed && open) c = Category::HiHatOpen;
            if (c == Category::HiHatOpen && !open) continue;
            float& slot = h.w[size_t(c)];
            if (weight > slot) {
                slot = weight;
                h.matched.push_back("name token '" + t + "' → " + kMeta[size_t(c)].label);
            }
        }
    }
    return h;
}

std::string fmt(const char* f, double v) {
    char b[96];
    std::snprintf(b, sizeof b, f, v);
    return b;
}

std::vector<std::string> explain(const Features& f, Category c) {
    std::vector<std::string> r;
    switch (c) {
        case Category::Kick: case Category::Bass: case Category::Tom:
            r.push_back(fmt("low band %.0f%% of energy", f.bandLow * 100.0));
            if (f.pitchHz > 0) r.push_back(fmt("fundamental %.1f Hz", f.pitchHz) + " (" + midiNoteName(f.midiNote) + ")");
            break;
        case Category::HiHatClosed: case Category::HiHatOpen: case Category::Cymbal:
            r.push_back(fmt("high band %.0f%% of energy", f.bandHigh * 100.0));
            r.push_back(fmt("centroid %.1f kHz", f.centroidHz / 1000.0));
            break;
        case Category::Snare: case Category::Clap: case Category::Percussion:
            r.push_back(fmt("centroid %.1f kHz", f.centroidHz / 1000.0));
            r.push_back(fmt("%.0f attack burst(s)", f.attackBursts));
            break;
        case Category::RaveStab: case Category::PianoHit:
            r.push_back(fmt("%.0f chord tone(s)", f.chordness) + (f.key >= 0 ? " · " + keyName(f.key) : ""));
            r.push_back(fmt("sustain ratio %.2f", f.sustainRatio));
            break;
        case Category::Loop: case Category::Break:
            r.push_back(fmt("%.0f onsets", f.onsetCount) + fmt(" @ %.1f BPM", f.bpm) + fmt(" (conf %.2f)", f.bpmConfidence));
            break;
        case Category::FX:
            r.push_back(f.reversedEnvelope ? "reversed / swelling envelope" : fmt("attack %.0f ms", f.attackMs));
            break;
        default: break;
    }
    r.push_back(fmt("attack %.1f ms", f.attackMs) + fmt(", decay %.0f ms", f.decayMs));
    return r;
}

Classification finish(const Scores& raw, const Hint* hint, float hintWeight) {
    Classification out;
    float sum = 0;
    for (float v : raw) sum += v;
    Scores norm{};
    for (size_t i = 0; i < kN; ++i) norm[i] = sum > 0 ? raw[i] / sum : 0.f;
    float hintSum = 0;
    if (hint) for (float v : hint->w) hintSum += v;
    if (hint && hintSum > 0) {
        out.nameHintUsed = true;
        for (size_t i = 0; i < kN; ++i) norm[i] = (1.f - hintWeight) * norm[i] + hintWeight * hint->w[i] / hintSum;
    }
    for (size_t i = 0; i < kN; ++i) out.ranked.push_back({Category(i), norm[i]});
    std::sort(out.ranked.begin(), out.ranked.end(), [](const CategoryScore& a, const CategoryScore& b) { return a.score > b.score; });
    out.best = out.ranked[0].category;
    const float b = out.ranked[0].score, s2 = out.ranked.size() > 1 ? out.ranked[1].score : 0.f;
    // Confidence: margin over runner-up, tempered by absolute rule strength.
    const float margin = b + s2 > 0 ? b / (b + s2) : 0.f;
    const float absolute = std::clamp(raw[size_t(out.best)] * 1.6f, 0.f, 1.f);
    out.confidence = std::clamp(0.6f * margin + 0.4f * std::max(absolute, out.nameHintUsed ? 0.5f : 0.f), 0.f, 1.f);
    return out;
}

}  // namespace

const char* categoryId(Category c) { return kMeta[size_t(c)].id; }
const char* categoryLabel(Category c) { return kMeta[size_t(c)].label; }
uint16_t es2CategoryFor(Category c) { return kMeta[size_t(c)].es2; }
const char* drumSliceClass(Category c) { return kMeta[size_t(c)].slice; }

bool categoryFromId(const std::string& id, Category& out) {
    for (size_t i = 0; i < kN; ++i)
        if (id == kMeta[i].id) { out = Category(i); return true; }
    return false;
}

Classification Categorizer::classify(const Features& f, const std::string& pathHint) const {
    const Scores raw = dspScores(f, false);
    Hint hint;
    if (opt_.useNameHints) hint = nameHints(pathHint);
    Classification c = finish(raw, &hint, opt_.nameHintWeight);
    c.reasons = explain(f, c.best);
    for (const auto& m : hint.matched) c.reasons.push_back(m);
    return c;
}

Classification Categorizer::classifyDrumSlice(const Features& f) const {
    Scores raw = dspScores(f, true);
    // Collapse to the four slice classes.
    Scores col{};
    col[size_t(Category::Kick)] = raw[size_t(Category::Kick)];
    col[size_t(Category::Snare)] = raw[size_t(Category::Snare)];
    col[size_t(Category::HiHatClosed)] = raw[size_t(Category::HiHatClosed)];
    col[size_t(Category::Percussion)] = std::max({raw[size_t(Category::Percussion)], raw[size_t(Category::Tom)], 0.05f});
    Classification c = finish(col, nullptr, 0.f);
    c.reasons = explain(f, c.best);
    return c;
}

}  // namespace maxdesk
