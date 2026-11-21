#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <mutex>

#include "maxdesk/synth.hpp"
#include "synth_engines.hpp"

namespace maxdesk::synth {
namespace data {
extern const unsigned char kSpecJson[];
extern const unsigned long kSpecJsonSize;
extern const unsigned char kPs2Index[];
extern const unsigned long kPs2IndexSize;
}  // namespace data

using json = nlohmann::ordered_json;

namespace {

uint32_t parseColour(const std::string& s) {
    if (s.size() == 7 && s[0] == '#') return 0xff000000u | uint32_t(std::stoul(s.substr(1), nullptr, 16));
    return 0xff4ad9d9u;
}

std::string optText(const json& o) {
    if (o.is_string()) return o.get<std::string>();
    if (o.is_number_integer()) return std::to_string(o.get<long long>());
    if (o.is_number()) {
        char b[32];
        std::snprintf(b, sizeof b, "%g", o.get<double>());
        return b;
    }
    if (o.is_boolean()) return o.get<bool>() ? "ON" : "OFF";
    return o.dump();
}

// A JSON patch value → the stored value for a parameter.
double valueFor(const Param& p, const json& v) {
    if (p.kind == 'w') {
        if (v.is_boolean()) return v.get<bool>() ? 1 : 0;
        if (v.is_number()) return v.get<double>() > 0 ? 1 : 0;
        if (v.is_string()) return v == "ON" || v == "on" || v == "1" || v == "true" ? 1 : 0;
        return 0;
    }
    if (p.kind == 's') {
        const std::string t = optText(v);
        for (size_t i = 0; i < p.options.size(); ++i)
            if (p.options[i] == t) return double(i);
        if (p.numericOptions && v.is_number())
            for (size_t i = 0; i < p.optionValues.size(); ++i)
                if (std::fabs(p.optionValues[i] - v.get<double>()) < 1e-9) return double(i);
        if (v.is_number_integer() && !p.numericOptions) return std::clamp(double(v.get<int>()), 0.0, double(p.options.size() - 1));
        return std::nan("");  // not one of the options: keep what is there
    }
    if (v.is_number()) return std::clamp(v.get<double>(), p.min, p.max);
    if (v.is_boolean()) return v.get<bool>() ? p.max : p.min;
    if (v.is_string()) { try { return std::clamp(std::stod(v.get<std::string>()), p.min, p.max); } catch (...) {} }
    return p.init;
}

void addVoiceParams(EngineSpec& e, const json& vs) {
    if (!vs.is_object()) return;
    Group g;
    g.id = "voicemode";
    g.label = "VOICE MODE";
    g.accent = 0xffe8d168;
    Param m;
    m.id = "voiceMode";
    m.label = "VOICE MODE";
    m.kind = 's';
    for (const auto& x : vs["modes"]) m.options.push_back(x.get<std::string>());
    m.hint = "POLY: a voice per note · MONO RETRIG: every note re-triggers · MONO GLIDE: overlapping notes slide (legato)";
    const auto it = std::find(m.options.begin(), m.options.end(), e.defaultVoiceMode);
    m.init = it == m.options.end() ? 0 : double(it - m.options.begin());
    e.byId[m.id] = int(e.params.size());
    g.params.push_back(int(e.params.size()));
    e.params.push_back(m);
    if (e.index("poly") < 0) {
        Param p;
        p.id = "poly";
        p.label = "MAX VOICES";
        p.kind = 's';
        p.numericOptions = true;
        for (const auto& x : vs["polyOptions"]) { p.options.push_back(optText(x)); p.optionValues.push_back(x.get<double>()); }
        p.init = double(p.options.size() - 1);
        e.byId[p.id] = int(e.params.size());
        g.params.push_back(int(e.params.size()));
        e.params.push_back(p);
    }
    e.groups.push_back(g);
}

std::vector<EngineSpec> load() {
    std::vector<EngineSpec> out;
    json root;
    try { root = json::parse(reinterpret_cast<const char*>(data::kSpecJson), reinterpret_cast<const char*>(data::kSpecJson) + data::kSpecJsonSize); } catch (...) { return out; }
    root.push_back(mc303Spec());
    root.push_back(tr808Spec());
    for (const auto& ej : root) {
        EngineSpec e;
        e.kind = ej.value("kind", "");
        e.label = ej.value("label", e.kind);
        e.defaultVoiceMode = ej.contains("defaultMode") && ej["defaultMode"].is_string() ? ej["defaultMode"].get<std::string>() : "poly";
        for (const auto& gj : ej["groups"]) {
            Group g;
            g.id = gj.value("id", "");
            g.label = gj.value("label", "");
            g.accent = parseColour(gj.value("accent", ""));
            for (const auto& pj : gj["params"]) {
                Param p;
                p.id = pj.value("id", "");
                if (p.id.empty() || e.byId.count(p.id)) continue;
                p.label = pj.value("label", p.id);
                const std::string k = pj.value("kind", "knob");
                p.kind = k == "sel" ? 's' : k == "sw" ? 'w' : 'k';
                if (pj.contains("hint") && pj["hint"].is_string()) p.hint = pj["hint"].get<std::string>();
                if (pj.contains("cc") && pj["cc"].is_number()) p.cc = pj["cc"].get<int>();
                if (p.kind == 'k') {
                    p.min = pj.value("min", 0.0);
                    p.max = pj.value("max", 1.0);
                    p.step = pj.value("step", 1.0);
                    p.unit = pj.value("unit", "");
                    p.log = pj.value("log", false);
                    p.init = pj.contains("init") && pj["init"].is_number() ? pj["init"].get<double>() : p.min;
                } else if (p.kind == 's') {
                    bool numeric = true;
                    for (const auto& o : pj["options"]) {
                        p.options.push_back(optText(o));
                        numeric = numeric && o.is_number();
                        p.optionValues.push_back(o.is_number() ? o.get<double>() : 0.0);
                    }
                    p.numericOptions = numeric && !p.options.empty();
                    p.min = 0;
                    p.max = double(std::max<size_t>(1, p.options.size()) - 1);
                    const double v = pj.contains("init") ? valueFor(p, pj["init"]) : 0;
                    p.init = std::isfinite(v) ? v : 0;
                } else {
                    p.max = 1;
                    p.init = pj.contains("init") ? valueFor(p, pj["init"]) : 0;
                }
                e.byId[p.id] = int(e.params.size());
                g.params.push_back(int(e.params.size()));
                e.params.push_back(std::move(p));
            }
            e.groups.push_back(std::move(g));
        }
        addVoiceParams(e, ej.contains("voice") ? ej["voice"] : json());
        e.defaults.resize(e.params.size());
        for (size_t i = 0; i < e.params.size(); ++i) e.defaults[i] = e.params[i].init;
        if (auto d = ej.find("defaults"); d != ej.end() && d->is_object())
            for (auto it = d->begin(); it != d->end(); ++it) {
                const int i = e.index(it.key());
                if (i < 0) continue;
                const double v = valueFor(e.params[size_t(i)], it.value());
                if (std::isfinite(v)) e.defaults[size_t(i)] = v;
            }
        for (const auto& pr : ej["presets"]) {
            Preset p;
            p.name = pr.value("name", "");
            if (pr.contains("group") && pr["group"].is_string()) p.group = pr["group"].get<std::string>();
            if (auto pp = pr.find("patch"); pp != pr.end() && pp->is_object())
                for (auto it = pp->begin(); it != pp->end(); ++it) {
                    const int i = e.index(it.key());
                    if (i < 0) continue;
                    const double v = valueFor(e.params[size_t(i)], it.value());
                    if (std::isfinite(v)) p.values.push_back({i, v});
                }
            if (!p.name.empty()) e.presets.push_back(std::move(p));
        }
        out.push_back(std::move(e));
    }
    return out;
}

}  // namespace

const std::vector<EngineSpec>& engines() {
    static const std::vector<EngineSpec> all = load();
    return all;
}

const EngineSpec* engine(const std::string& kind) {
    for (const auto& e : engines())
        if (e.kind == kind) return &e;
    return nullptr;
}

const EngineSpec& engineOrDefault(const std::string& kind) {
    if (const auto* e = engine(kind)) return *e;
    return engines().front();
}

Patch defaults(const EngineSpec& e) { return e.defaults; }

Patch presetPatch(const EngineSpec& e, int preset) {
    Patch p = e.defaults;
    if (preset >= 0 && preset < int(e.presets.size()))
        for (const auto& [i, v] : e.presets[size_t(preset)].values) p[size_t(i)] = v;
    return p;
}

json patchToJson(const EngineSpec& e, const Patch& p) {
    json j = json::object();
    for (size_t i = 0; i < e.params.size() && i < p.size(); ++i) {
        const auto& q = e.params[i];
        if (q.kind == 's') {
            const int k = std::clamp(int(std::lround(p[i])), 0, int(q.options.size()) - 1);
            if (q.numericOptions) j[q.id] = q.optionValues[size_t(k)];
            else j[q.id] = q.options[size_t(k)];
        } else if (q.kind == 'w') j[q.id] = p[i] > 0.5;
        else j[q.id] = p[i];
    }
    return j;
}

Patch patchFromJson(const EngineSpec& e, const json& j) {
    Patch p = e.defaults;
    if (!j.is_object()) return p;
    for (auto it = j.begin(); it != j.end(); ++it) {
        const int i = e.index(it.key());
        if (i < 0) continue;
        const double v = valueFor(e.params[size_t(i)], it.value());
        if (std::isfinite(v)) p[size_t(i)] = v;
    }
    return p;
}

double toNorm(const Param& p, double v) {
    if (p.kind == 'w') return v > 0.5 ? 1 : 0;
    if (p.kind == 's') return p.options.size() > 1 ? std::clamp(v / double(p.options.size() - 1), 0.0, 1.0) : 0;
    if (p.max <= p.min) return 0;
    if (p.log && p.min > 0) return std::clamp((std::log(std::max(p.min, v)) - std::log(p.min)) / (std::log(p.max) - std::log(p.min)), 0.0, 1.0);
    return std::clamp((v - p.min) / (p.max - p.min), 0.0, 1.0);
}

double fromNorm(const Param& p, double x) {
    x = std::clamp(x, 0.0, 1.0);
    if (p.kind == 'w') return x >= 0.5 ? 1 : 0;
    if (p.kind == 's') return std::round(x * double(std::max<size_t>(1, p.options.size()) - 1));
    double v = p.log && p.min > 0 ? std::exp(std::log(p.min) + x * (std::log(p.max) - std::log(p.min))) : p.min + x * (p.max - p.min);
    if (p.step >= 1 && !p.log) v = std::round(v);
    return std::clamp(v, p.min, p.max);
}

std::string display(const Param& p, double v) {
    char b[48];
    if (p.kind == 'w') return v > 0.5 ? "ON" : "OFF";
    if (p.kind == 's') {
        if (p.options.empty()) return "-";
        std::string s = p.options[size_t(std::clamp(int(std::lround(v)), 0, int(p.options.size()) - 1))];
        for (auto& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
        return s;
    }
    if (p.unit == "Hz" && v >= 1000) std::snprintf(b, sizeof b, v >= 10000 ? "%.0fk" : "%.1fk", v / 1000);
    else if (p.step < 1) std::snprintf(b, sizeof b, "%.2f%s", v, p.unit == "%" ? "%" : p.unit.c_str());
    else std::snprintf(b, sizeof b, "%ld%s", std::lround(v), p.unit.c_str());
    return b;
}

// ---- Engine base ----------------------------------------------------------------------------------------------
Engine::Engine(const EngineSpec& spec) : spec_(spec), p_(spec.defaults), live_(new std::atomic<double>[spec.params.size()]) {
    for (size_t i = 0; i < spec.params.size(); ++i) live_[i].store(spec.defaults[i]);
}

void Engine::setPatch(const Patch& p) {
    for (size_t i = 0; i < spec_.params.size(); ++i) live_[i].store(i < p.size() ? p[i] : spec_.defaults[i], std::memory_order_relaxed);
    dirty_.store(true);
}

void Engine::setParam(int i, double v) {
    if (i < 0 || i >= int(spec_.params.size())) return;
    const auto& q = spec_.params[size_t(i)];
    live_[size_t(i)].store(std::clamp(v, q.min, q.kind == 'k' ? q.max : double(std::max(1, q.count()) - 1)), std::memory_order_relaxed);
    dirty_.store(true);
}

double Engine::param(int i) const { return i >= 0 && i < int(spec_.params.size()) ? live_[size_t(i)].load(std::memory_order_relaxed) : 0.0; }

Patch Engine::patch() const {
    Patch p(spec_.params.size());
    for (size_t i = 0; i < p.size(); ++i) p[i] = live_[i].load(std::memory_order_relaxed);
    return p;
}

void Engine::refresh(bool force) {
    if (dirty_.exchange(false, std::memory_order_acq_rel) || force) {
        for (size_t i = 0; i < p_.size(); ++i) p_[i] = live_[i].load(std::memory_order_relaxed);
        bpmNow_ = bpm_.load();
        update();
    }
}

void Engine::process(float* L, float* R, int n) {
    refresh();
    // the engine's own output, then a soft knee above full scale (a squelching 303 or a stacked chord never slams the mix)
    if (int(scratch_[0].size()) < n) { scratch_[0].resize(size_t(n)); scratch_[1].resize(size_t(n)); }
    float* a = scratch_[0].data();
    float* b = scratch_[1].data();
    std::fill(a, a + n, 0.f);
    std::fill(b, b + n, 0.f);
    render(a, b, n);
    auto knee = [](float x) { const float m = std::fabs(x); return m <= 1.f ? x : std::copysign(1.f + std::tanh(m - 1.f), x); };
    for (int i = 0; i < n; ++i) { L[i] += knee(a[i]); R[i] += knee(b[i]); }
}

double Engine::n(const char* id) const {
    const int i = spec_.index(id);
    if (i < 0) return 0;
    const auto& q = spec_.params[size_t(i)];
    const double v = p_[size_t(i)];
    if (q.kind == 's') {
        const int k = std::clamp(int(std::lround(v)), 0, int(q.options.size()) - 1);
        if (q.numericOptions) return q.optionValues[size_t(k)];
        try { return std::stod(q.options[size_t(k)]); } catch (...) { return 0; }
    }
    return v;
}

const std::string& Engine::s(const char* id) const {
    static const std::string none, on = "ON", off = "OFF";
    const int i = spec_.index(id);
    if (i < 0) return none;
    const auto& q = spec_.params[size_t(i)];
    if (q.kind == 'w') return p_[size_t(i)] > 0.5 ? on : off;
    if (q.kind != 's' || q.options.empty()) return none;
    return q.options[size_t(std::clamp(int(std::lround(p_[size_t(i)])), 0, int(q.options.size()) - 1))];
}

bool Engine::b(const char* id) const {
    const int i = spec_.index(id);
    if (i < 0) return false;
    const auto& q = spec_.params[size_t(i)];
    if (q.kind == 's') { const auto& t = s(id); return !t.empty() && t != "OFF" && t != "off" && t != "—"; }
    return p_[size_t(i)] > 0.5;
}

const std::vector<Ps2SampleInfo>& ps2Samples() {
    static const std::vector<Ps2SampleInfo> all = [] {
        std::vector<Ps2SampleInfo> v;
        try {
            const auto j = json::parse(reinterpret_cast<const char*>(data::kPs2Index), reinterpret_cast<const char*>(data::kPs2Index) + data::kPs2IndexSize);
            for (const auto& e : j) v.push_back({e.value("id", ""), e.value("label", ""), e.value("group", ""), e.value("kind", "")});
        } catch (...) {}
        return v;
    }();
    return all;
}

std::unique_ptr<Engine> make(const std::string& kind) {
    const EngineSpec& e = engineOrDefault(kind);
    const std::string& k = e.kind;
    if (k == "maxsynth") return makeMaxSynth(e);
    if (k == "jp8000") return makeJp8000(e);
    if (k == "subbass") return makeSubBass(e);
    if (k == "retro") return makeRetro(e);
    if (k == "prophecy") return makeProphecy(e);
    if (k == "proteus") return makeProteus(e);
    if (k == "dx7") return makeDx7(e);
    if (k == "vocoder") return makeVocoder(e);
    if (k == "ps2") return makePs2(e);
    if (k == "rd9") return makeRd9(e);
    if (k == "tr8") return makeTr8(e);
    if (k == "mc303") return makeMc303(e);
    if (k == "tr808") return makeTr808(e);
    if (k == "pd" || k == "wavetable" || k == "strings" || k == "vocal") return makeXSynth(k, e);
    if (isNovaKind(k)) return makeNova(e);
    if (k == "resonx" || k == "specdrive" || k == "fizmo") return makeXcore(e);
    return makeVa(k, e);
}

}  // namespace maxdesk::synth
