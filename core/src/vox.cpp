#include "maxdesk/vox.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <random>

#include "maxdesk/dsp.hpp"

namespace maxdesk {
namespace {
constexpr double kPi = 3.14159265358979323846;

void bandpass(std::vector<float>& x, double lo, double hi, double sr, int order = 2) {
    for (int i = 0; i < order; ++i) {
        dsp::Svf h, l;
        h.set(dsp::Svf::Mode::HighPass, lo, 0.3, sr);
        l.set(dsp::Svf::Mode::LowPass, hi, 0.3, sr);
        for (float& v : x) v = l.process(h.process(v));
    }
}
void lowpass(std::vector<float>& x, double hz, double sr) {
    dsp::Svf l;
    l.set(dsp::Svf::Mode::LowPass, hz, 0.2, sr);
    for (float& v : x) v = l.process(v);
}
void sampleHold(std::vector<float>& x, double rate, double sr, int bits) {
    const double inc = std::min(1.0, rate / sr);
    const float q = float(1 << (bits - 1));
    double ph = 1.0;
    float held = 0;
    for (float& v : x) {
        if (ph >= 1.0) { held = std::round(std::clamp(v, -1.f, 1.f) * q) / q; ph -= 1.0; }
        ph += inc;
        v = held;
    }
}
void feedbackDelay(std::vector<float>& x, double sr, double sec, float fb, float mix, double darkHz, size_t tailFrames) {
    const size_t d = std::max<size_t>(1, size_t(sec * sr));
    x.resize(x.size() + tailFrames, 0.f);
    std::vector<float> line(d, 0.f);
    dsp::Svf tone;
    tone.set(dsp::Svf::Mode::LowPass, darkHz, 0.1, sr);
    size_t w = 0;
    for (float& v : x) {
        const float echo = line[w];
        line[w] = tone.process(v + echo * fb);
        w = (w + 1) % d;
        v = v + echo * mix;
    }
}
}  // namespace

const std::vector<VoxPreset>& voxPresets() {
    using F = VoxPreset::Fx;
    static const std::vector<VoxPreset> p = {
        {"clean", "Clean", 0, F::Clean},
        {"deep-male", "Deep Male", -5, F::Clean},
        {"pitched-female", "Pitched Female", 5, F::Clean},
        {"chipmunk", "Chipmunk", 12, F::Clean},
        {"demon", "Demon", -12, F::Clean},
        {"robotic", "Robotic", 0, F::Robot},
        {"robo-deep", "Robo Bass", -7, F::Robot},
        {"arcade", "Arcade (8-bit)", 0, F::Arcade},
        {"speak-spell", "Speak & Spell", 2, F::SpeakSpell},
        {"lofi-radio", "Lo-Fi Radio", 0, F::Radio},
        {"telephone", "Telephone", 0, F::Telephone},
        {"megaphone", "Megaphone MC", 0, F::Megaphone},
        {"dub-echo", "Dub Echo", 0, F::Dub},
        {"stutter", "Stutter Stab", 0, F::Stutter},
        {"reverse", "Reverse", 0, F::Reverse},
        {"choir", "Choir Stack", 0, F::Choir},
        {"whisper", "Ghost Whisper", 0, F::Whisper},
    };
    return p;
}

const VoxPreset* findVoxPreset(const std::string& id) {
    for (const auto& p : voxPresets()) if (p.id == id) return &p;
    return nullptr;
}

AudioBuffer trimSpeech(const AudioBuffer& b, float thresholdDb) {
    if (b.empty()) return b;
    const auto m = b.mono();
    float pk = 0;
    for (float v : m) pk = std::max(pk, std::fabs(v));
    if (pk <= 0) return b;
    const float th = pk * dbToGain(thresholdDb);
    size_t s = 0, e = m.size();
    while (s < e && std::fabs(m[s]) < th) ++s;
    while (e > s && std::fabs(m[e - 1]) < th) --e;
    const size_t pre = size_t(0.004 * b.sampleRate), post = size_t(0.03 * b.sampleRate);
    s = s > pre ? s - pre : 0;
    e = std::min(m.size(), e + post);
    AudioBuffer out = b.region(s, e);
    dsp::fadeIn(out, std::min<size_t>(out.frames() / 4, size_t(0.002 * b.sampleRate)));
    dsp::fadeOut(out, std::min<size_t>(out.frames() / 4, size_t(0.02 * b.sampleRate)));
    return out;
}

AudioBuffer applyVoxPreset(const AudioBuffer& speech, const VoxPreset& p, double outRate) {
    using F = VoxPreset::Fx;
    if (speech.empty()) return speech;
    AudioBuffer mono(1, 0, speech.sampleRate);
    mono.data[0] = speech.mono();
    // Repitch + rate conversion in one Lanczos pass (sampler-style: higher = shorter).
    const double ratio = std::pow(2.0, p.semitones / 12.0);
    AudioBuffer b = trimSpeech(dsp::resampleVariable(mono, outRate, [ratio](size_t) { return ratio; }), -50.f);  // effects start on the word
    auto& x = b.data[0];
    const double sr = b.sampleRate;
    std::mt19937 rng(0x5eed);
    std::uniform_real_distribution<float> noise(-1.f, 1.f);

    switch (p.fx) {
        case F::Clean: break;
        case F::Robot: {
            // Ring mod + short metallic comb: the classic vocoder-less robot.
            const size_t d = size_t(sr / 180.0);
            std::vector<float> comb(d, 0.f);
            size_t w = 0;
            for (size_t i = 0; i < x.size(); ++i) {
                const float rm = x[i] * float(std::sin(2 * kPi * 70.0 * double(i) / sr));
                const float y = 0.6f * rm + 0.5f * comb[w];
                comb[w] = y;
                w = (w + 1) % d;
                x[i] = y;
            }
            break;
        }
        case F::Arcade:
            for (float& v : x) v = std::tanh(v * 3.f);
            sampleHold(x, 11025.0, sr, 8);
            break;
        case F::SpeakSpell:
            bandpass(x, 200, 3200, sr);
            sampleHold(x, 8000.0, sr, 4);
            lowpass(x, 5000, sr);
            break;
        case F::Radio:
            bandpass(x, 300, 3000, sr);
            for (float& v : x) v = std::tanh(v * 2.5f) * 0.8f + noise(rng) * 0.012f;
            break;
        case F::Telephone:
            bandpass(x, 400, 3400, sr, 3);
            sampleHold(x, 8000.0, sr, 8);
            lowpass(x, 3600, sr);
            break;
        case F::Megaphone:
            bandpass(x, 600, 4000, sr);
            for (float& v : x) v = std::clamp(v * 6.f, -0.7f, 0.7f);
            bandpass(x, 500, 5000, sr, 1);
            break;
        case F::Dub:
            feedbackDelay(x, sr, 60.0 / 170.0 * 0.75, 0.55f, 0.6f, 2500.0, size_t(sr * 2.5));  // dotted 8th @ 170
            break;
        case F::Stutter: {
            // "R-r-r-rinse": the first 70 ms three times, then the whole word.
            const size_t chunk = std::min(x.size(), size_t(0.07 * sr));
            std::vector<float> head(x.begin(), x.begin() + long(chunk));
            const size_t f = std::min<size_t>(chunk / 4, size_t(0.004 * sr));
            for (size_t i = 0; i < f; ++i) head[chunk - 1 - i] *= float(i) / float(f);
            std::vector<float> y;
            for (int r = 0; r < 3; ++r) y.insert(y.end(), head.begin(), head.end());
            y.insert(y.end(), x.begin(), x.end());
            x = std::move(y);
            break;
        }
        case F::Reverse:
            std::reverse(x.begin(), x.end());
            break;
        case F::Choir: {
            // Three detuned copies (±12 cents, -1 octave quiet) for a stacked "crowd" stab.
            const AudioBuffer src = b;
            for (double cents : {-12.0, 12.0, -1200.0}) {
                const double r = std::pow(2.0, cents / 1200.0);
                const AudioBuffer v = dsp::resampleVariable(src, sr, [r](size_t) { return r; });
                const float g = cents < -100 ? 0.35f : 0.7f;
                for (size_t i = 0; i < x.size() && i < v.frames(); ++i) x[i] += g * v.data[0][i];
            }
            break;
        }
        case F::Whisper: {
            // Noise excitation shaped by the speech envelope + a breathy high band.
            dsp::EnvFollower env;
            env.set(2.0, 40.0, sr);
            dsp::Svf hp;
            hp.set(dsp::Svf::Mode::HighPass, 1500, 0.2, sr);
            for (float& v : x) v = hp.process(noise(rng) * env.process(std::fabs(v)) * 2.f + v * 0.15f);
            feedbackDelay(x, sr, 0.09, 0.35f, 0.3f, 6000.0, size_t(sr * 0.6));
            break;
        }
    }
    AudioBuffer out = trimSpeech(b, -50.f);
    dsp::normalizePeak(out, -1.f);
    return out;
}

std::vector<std::string> voxTags(const std::string& text, const std::string& voice, const std::string& preset) {
    std::vector<std::string> t = {"vox", "text: " + text};
    if (!voice.empty()) t.push_back("voice: " + voice);
    if (!preset.empty() && preset != "Clean") t.push_back("character: " + preset);
    return t;
}

std::string voxFileStem(const std::string& text, const std::string& voice, const std::string& preset) {
    auto clean = [](const std::string& s, size_t max) {
        std::string o;
        for (char c : s) o += (std::isalnum(static_cast<unsigned char>(c)) || c == ' ' || c == '-' || c == '\'') ? c : ' ';
        while (o.find("  ") != std::string::npos) o.erase(o.find("  "), 1);
        while (!o.empty() && o.back() == ' ') o.pop_back();
        while (!o.empty() && o.front() == ' ') o.erase(0, 1);
        return o.substr(0, max);
    };
    std::string s = clean(text, 40);
    if (s.empty()) s = "Vox";
    if (!voice.empty()) s += " - " + clean(voice, 24);
    if (!preset.empty() && preset != "Clean") s += " - " + clean(preset, 24);
    return s;
}

}  // namespace maxdesk
