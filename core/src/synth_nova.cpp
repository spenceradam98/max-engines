// MaxDesk core — the twelve NOVA engines: the shared core (synth_nova_core.hpp) behind an Engine, with the FX rack
// on its output, as in MAX Tracker's novaSynthEngine.js.
#include "synth_engines.hpp"
#include "synth_nova_core.hpp"

namespace maxdesk::synth {

double novaPatchValue(const EngineSpec& e, const Patch& p, const std::string& id) {
    const int i = e.index(id);
    if (i < 0 || size_t(i) >= p.size()) return id == "poly" ? 8 : 0;
    const auto& q = e.params[size_t(i)];
    const double v = p[size_t(i)];
    if (id == "voiceMode") {  // the option name → 0 POLY / 1 MONO / 2 GLIDE
        if (q.options.empty()) return 0;
        const auto& m = q.options[size_t(std::clamp(int(std::lround(v)), 0, int(q.options.size()) - 1))];
        return m == "mono" ? 1 : m == "glide" ? 2 : 0;
    }
    if (id == "poly") {
        double n = v;
        if (q.kind == 's' && q.numericOptions && !q.optionValues.empty()) n = q.optionValues[size_t(std::clamp(int(std::lround(v)), 0, int(q.optionValues.size()) - 1))];
        return std::clamp(std::floor((n > 0 ? n : 8) + 0.5), 1.0, 8.0);
    }
    return v;
}

namespace {

class NovaEngine : public Engine {
public:
    explicit NovaEngine(const EngineSpec& s) : Engine(s) {}
    void prepare(double sr) override {
        sr_ = sr;
        core_ = std::make_unique<nova::Core>(sr);
        bl_.assign(8192, 0.f);
        br_.assign(8192, 0.f);
        fx_.prepare(sr, 8192);
        refresh(true);
    }
    void startNote(int note, float vel) override { if (core_) core_->on(note, vel, core_->clock); }
    void noteOff(int note) override { if (core_) core_->off(note, core_->clock); }
    void allNotesOff() override {
        if (!core_) return;
        core_->clearEvents();
        core_->allOff();
    }
    void panic() override { if (core_) core_->panic(); fx_.clear(); }

protected:
    void update() override {
        if (!core_) return;
        core_->setPatch(spec_.kind, [this](const char* id) { return novaPatchValue(spec_, p_, id); }, bpm());
        dsp::FxSettings fx;
        fx.drive = n("drive"); fx.chorusDepth = n("chorus"); fx.chorusRate = 0.5; fx.delayDiv = s("delayDiv");
        fx.delayFb = n("delayFb"); fx.delayMix = n("delayMix"); fx.revMix = n("revMix");
        fx_.set(fx, bpm());
    }
    void render(float* L, float* R, int n) override {
        if (!core_) return;
        n = std::min(n, int(bl_.size()));
        const bool live = core_->anyActive();
        if (!live && quiet_ > sr_ * 4) return;  // FX tails rung out
        quiet_ = live ? 0 : quiet_ + n;
        core_->render(bl_.data(), br_.data(), n);
        fx_.process(bl_.data(), br_.data(), n);
        for (int i = 0; i < n; ++i) { L[i] += bl_[size_t(i)]; R[i] += br_[size_t(i)]; }
    }

private:
    std::unique_ptr<nova::Core> core_;
    std::vector<float> bl_, br_;
    dsp::FxRack fx_;
    double quiet_ = 0;
};

}  // namespace

bool isNovaKind(const std::string& kind) {
    for (int i = 0; i < 12; ++i)
        if (kind == nova::kinds()[i]) return true;
    return false;
}

std::unique_ptr<Engine> makeNova(const EngineSpec& s) { return std::make_unique<NovaEngine>(s); }

}  // namespace maxdesk::synth
