#include "FxProcessor.h"

#include <cmath>

#include "PluginEditor.h"

namespace fx = maxdesk::fx;
namespace syn = maxdesk::synth;

namespace {

// a ParamSpec's 0..1 mapping (log knobs sweep exponentially, stepped knobs snap)
float toNorm(const fx::ParamSpec& p, float v) {
    if (p.isSelect()) return p.options.size() > 1 ? juce::jlimit(0.f, 1.f, v / float(p.options.size() - 1)) : 0.f;
    if (p.max <= p.min) return 0.f;
    if (p.log && p.min > 0) return juce::jlimit(0.f, 1.f, std::log(std::max(p.min, v) / p.min) / std::log(p.max / p.min));
    return juce::jlimit(0.f, 1.f, (v - p.min) / (p.max - p.min));
}
float fromNorm(const fx::ParamSpec& p, float x) {
    x = juce::jlimit(0.f, 1.f, x);
    if (p.isSelect()) return std::round(x * float(std::max<size_t>(1, p.options.size()) - 1));
    float v = p.log && p.min > 0 ? p.min * std::pow(p.max / p.min, x) : p.min + x * (p.max - p.min);
    if (p.step > 0) v = p.min + std::round((v - p.min) / p.step) * p.step;
    return juce::jlimit(p.min, p.max, v);
}

juce::String upper(const std::string& s) { return juce::String(juce::CharPointer_UTF8(s.c_str())).toUpperCase(); }

}  // namespace

MaxFxProcessor::MaxFxProcessor()
    : MaxPluginBase(BusesProperties()
                        .withInput("Input", juce::AudioChannelSet::stereo(), true)
                        .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      block_(MAX_FX_BLOCK) {
    if (block_ == fx::Master) master_ = std::make_unique<fx::MasterBus>();
    else strip_ = std::make_unique<fx::ChannelStrip>();
    buildSpec();

    params_.assign(spec_.params.size(), nullptr);
    for (size_t gi = 0; gi < spec_.groups.size(); ++gi) {
        const auto& g = spec_.groups[gi];
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>("g" + juce::String(int(gi)), upper(g.label), " | ");
        for (int i : g.params) {
            const auto& sp = spec_.params[size_t(i)];
            const juce::ParameterID id{juce::String(sp.id), 1};
            juce::String name = upper(sp.label);
            if (spec_.groups.size() > 1) name = upper(g.label) + " " + name;
            std::unique_ptr<juce::RangedAudioParameter> p;
            if (i == throwParam_) {
                p = std::make_unique<juce::AudioParameterBool>(id, name, false);
            } else if (sp.kind == 's') {
                juce::StringArray opts;
                for (const auto& o : sp.options) opts.add(upper(o));
                p = std::make_unique<juce::AudioParameterChoice>(id, name, opts, juce::jlimit(0, opts.size() - 1, int(std::lround(sp.init))));
            } else {
                const fx::ParamSpec f = fxSpecs_[size_t(i)];
                juce::NormalisableRange<float> r(
                    f.min, f.max > f.min ? f.max : f.min + 1,
                    [f](float, float, float x) { return fromNorm(f, x); },
                    [f](float, float, float v) { return toNorm(f, v); },
                    [f](float, float, float v) { return fromNorm(f, toNorm(f, v)); });
                auto attrs = juce::AudioParameterFloatAttributes()
                                 .withStringFromValueFunction([f](float v, int) { return juce::String(f.format(v)); })
                                 .withValueFromStringFunction([f](const juce::String& t) {
                                     float v = t.retainCharacters("-0123456789.").getFloatValue();
                                     if (t.trim().endsWithIgnoreCase("k")) v *= 1000;
                                     if (f.pct && t.containsChar('%')) v /= 100;
                                     return juce::jlimit(f.min, f.max, v);
                                 });
                p = std::make_unique<juce::AudioParameterFloat>(id, name, r, float(sp.init), attrs);
            }
            params_[size_t(i)] = p.get();
            group->addChild(std::move(p));
        }
        addParameterGroup(std::move(group));
    }
    auto out = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{"outGain", 1}, "OUTPUT GAIN",
                                                           juce::NormalisableRange<float>(-36.f, 12.f, 0.1f), 0.f,
                                                           juce::AudioParameterFloatAttributes().withLabel("dB"));
    gain_ = out.get();
    addParameter(out.release());
    sent_.assign(params_.size(), std::nanf(""));
    if (bank_.count > 0) loadPreset(0);
}

void MaxFxProcessor::buildSpec() {
    // which core blocks this plugin shows: an insert alone, TRACK, DUB (+ the TRACK levels that feed it), MASTER
    std::vector<int> blocks;
    if (block_ == fx::Dub) blocks = {fx::Track, fx::Dub};
    else blocks = {block_};
    const auto& main = fx::spec(block_);
    spec_.kind = main.id;
    spec_.label = main.label;
    for (int b : blocks) {
        const auto& bs = fx::spec(b);
        syn::Group g;
        g.id = bs.id;
        g.label = b == fx::Track && block_ == fx::Dub ? "SENDS (TRACK FX)" : bs.label;
        g.accent = bs.accent;
        for (int k = 0; k < int(bs.params.size()); ++k) {
            const auto& f = bs.params[size_t(k)];
            syn::Param p;
            p.id = (blocks.size() > 1 ? bs.id + "_" : std::string()) + f.id;
            p.label = f.label;
            p.unit = f.unit;
            p.hint = f.hint;
            p.kind = f.isSelect() ? 's' : 'k';
            p.min = f.min;
            p.max = f.max;
            p.step = f.step;
            p.log = f.log;
            p.options = f.options;
            p.init = f.def;
            if (block_ == fx::Dub && b == fx::Track) {
                // dub mode lives in the sends: start with them up so every DUB preset is heard
                if (f.id == "delayMix") p.init = 0.35;
                if (f.id == "reverbMix") p.init = 0.25;
            }
            g.params.push_back(int(spec_.params.size()));
            spec_.byId[p.id] = int(spec_.params.size());
            spec_.params.push_back(p);
            fxSpecs_.push_back(f);
            slots_.push_back({b, k});
        }
        spec_.groups.push_back(g);
    }
    if (block_ == fx::Dub) {
        // THROW: the tracker's dub throw (a burst into the delay), automatable
        syn::Param t;
        t.id = "throw";
        t.label = "THROW";
        t.kind = 'w';
        t.max = 1;
        t.hint = "Switch on to throw the input into the dub delay (THROW LEVEL / LENGTH)";
        throwParam_ = int(spec_.params.size());
        spec_.groups.back().params.push_back(throwParam_);
        spec_.byId[t.id] = throwParam_;
        spec_.params.push_back(t);
        fx::ParamSpec f;
        f.id = "throw";
        f.max = 1;
        fxSpecs_.push_back(f);
        slots_.push_back({-1, -1});
    }
    spec_.defaults.resize(spec_.params.size());
    for (size_t i = 0; i < spec_.params.size(); ++i) spec_.defaults[i] = spec_.params[i].init;

    // presets: the block's own (they load over the plugin's defaults, so they always sound the same)
    const auto& ps = fx::presets(block_);
    for (size_t pi = 0; pi < ps.size(); ++pi) {
        names_.push_back(ps[pi].label);
        groups_.push_back(ps[pi].group.empty() ? "PRESETS" : ps[pi].group);
        std::vector<float> v(spec_.defaults.begin(), spec_.defaults.end());
        if (block_ == fx::Master) {
            fx::MasterConfig mc;
            fx::applyPreset(mc, int(pi));
            for (size_t i = 0; i < slots_.size(); ++i) v[i] = mc.fx.v[size_t(slots_[i].index)];
        } else {
            fx::StripConfig sc;
            fx::applyPreset(sc, block_, int(pi));
            for (size_t i = 0; i < slots_.size(); ++i)
                if (slots_[i].block == block_) v[i] = sc.blocks[size_t(block_)].v[size_t(slots_[i].index)];
        }
        values_.insert(values_.end(), v.begin(), v.end());
    }
    for (auto& s : names_) namePtrs_.push_back(s.c_str());
    for (auto& s : groups_) groupPtrs_.push_back(s.c_str());
    bank_ = {int(names_.size()), int(spec_.params.size()), namePtrs_.data(), groupPtrs_.data(), values_.data()};
}

const juce::String MaxFxProcessor::getProgramName(int i) {
    if (i < 0 || i >= bank_.count) return {};
    return juce::String(juce::CharPointer_UTF8(bank_.names[i]));
}

void MaxFxProcessor::loadPreset(int i) {
    if (i < 0 || i >= bank_.count) return;
    program_ = i;
    const float* v = bank_.values + size_t(i) * size_t(bank_.params);
    for (int k = 0; k < bank_.params; ++k) {
        if (k == throwParam_) continue;
        auto* p = params_[size_t(k)];
        const float norm = p->convertTo0to1(v[k]);
        if (std::abs(p->getValue() - norm) > 1e-7f) p->setValueNotifyingHost(norm);
    }
    programChanged.fetch_add(1);
    updateHostDisplay(ChangeDetails().withProgramChanged(true));
}

bool MaxFxProcessor::isBusesLayoutSupported(const BusesLayout& l) const {
    const auto in = l.getMainInputChannelSet(), out = l.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::stereo() && out != juce::AudioChannelSet::mono()) return false;
    return in == out || (in == juce::AudioChannelSet::mono() && out == juce::AudioChannelSet::stereo());
}

void MaxFxProcessor::prepareToPlay(double sr, int) {
    if (strip_) strip_->prepare(sr);
    if (master_) master_->prepare(sr);
    std::fill(sent_.begin(), sent_.end(), std::nanf(""));
    applyConfig(true);
    gainNow_ = juce::Decibels::decibelsToGain(gain_->get());
}

void MaxFxProcessor::reset() {
    if (strip_) strip_->reset();
    if (master_) master_->reset();
}

void MaxFxProcessor::applyConfig(bool force) {
    bool changed = force || sentBpm_ != bpm_;
    for (size_t i = 0; i < params_.size(); ++i) {
        const float v = params_[i]->convertFrom0to1(params_[i]->getValue());
        if (!(v == sent_[i])) { sent_[i] = v; changed = true; }
    }
    if (!changed) return;
    sentBpm_ = bpm_;
    if (master_) {
        fx::MasterConfig mc;
        mc.fx.on = true;
        for (size_t i = 0; i < slots_.size(); ++i) mc.fx.v[size_t(slots_[i].index)] = sent_[i];
        master_->setConfig(mc);
        return;
    }
    fx::StripConfig sc;
    for (int b = 0; b < fx::kInsertCount; ++b) sc.blocks[size_t(b)].on = false;
    const bool isInsert = block_ < fx::kInsertCount;
    // inserts run alone; TRACK and DUB switch on the strip's drive / delay / reverb (DUB also its dub mode)
    sc.off[fx::FDrive] = sc.off[fx::FDelay] = sc.off[fx::FReverb] = isInsert;
    sc.off[fx::FDub] = block_ != fx::Dub;
    if (isInsert) {
        // no tone filter / drive from the strip: TRACK at its neutral defaults
        sc.blocks[fx::Track] = fx::defaults(fx::Track);
        sc.blocks[size_t(block_)].on = true;
    }
    for (size_t i = 0; i < slots_.size(); ++i)
        if (slots_[i].block >= 0) sc.blocks[size_t(slots_[i].block)].v[size_t(slots_[i].index)] = sent_[i];
    if (block_ == fx::Dub) {
        sc.blocks[fx::Dub].on = true;
        fx::syncDubDelay(sc, bpm_);
    }
    strip_->setConfig(sc, bpm_);
}

void MaxFxProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) {
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples();
    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
            if (auto bpm = pos->getBpm()) bpm_ = *bpm;
    applyConfig(false);
    if (throwParam_ >= 0) {
        const bool on = params_[size_t(throwParam_)]->getValue() > 0.5f;
        if (on && !throwWas_ && strip_) strip_->dubThrow();
        throwWas_ = on;
    }
    // FILTER: a note pings its low-pass gate (STRIKE / VACTROL DECAY), like a note on the tracker's track
    for (const auto meta : midi)
        if (meta.getMessage().isNoteOn() && strip_) strip_->ping();
    midi.clear();

    if (getTotalNumInputChannels() == 1 && buffer.getNumChannels() > 1) buffer.copyFrom(1, 0, buffer, 0, 0, n);
    float* L = buffer.getWritePointer(0);
    float* R = buffer.getNumChannels() > 1 ? buffer.getWritePointer(1) : nullptr;
    static thread_local std::vector<float> monoR;
    if (!R) {
        if (monoR.size() < size_t(n)) monoR.resize(size_t(n));
        std::copy(L, L + n, monoR.begin());
        R = monoR.data();
    }
    for (int pos = 0; pos < n;) {
        const int c = juce::jmin(2048, n - pos);
        if (strip_) strip_->process(L + pos, R + pos, c);
        if (master_) master_->process(L + pos, R + pos, c);
        pos += c;
    }
    if (buffer.getNumChannels() == 1)
        for (int k = 0; k < n; ++k) L[k] = 0.5f * (L[k] + R[k]);

    const float target = juce::Decibels::decibelsToGain(gain_->get());
    for (int c = 0; c < buffer.getNumChannels(); ++c) buffer.applyGainRamp(c, 0, n, gainNow_, target);
    gainNow_ = target;
    for (int c = 0; c < buffer.getNumChannels(); ++c) {
        const float* d = buffer.getReadPointer(c);
        for (int k = 0; k < n; ++k)
            if (!std::isfinite(d[k])) { buffer.clear(); reset(); return; }
    }
}

void MaxFxProcessor::getStateInformation(juce::MemoryBlock& dest) {
    juce::XmlElement x("MAXFX");
    x.setAttribute("fx", juce::String(spec_.kind));
    x.setAttribute("version", 1);
    x.setAttribute("program", program_);
    auto* ps = x.createNewChildElement("PARAMS");
    for (size_t i = 0; i < params_.size(); ++i)
        if (int(i) != throwParam_) ps->setAttribute(juce::String(spec_.params[i].id), double(params_[i]->convertFrom0to1(params_[i]->getValue())));
    x.setAttribute("outGain", double(gain_->get()));
    copyXmlToBinary(x, dest);
}

void MaxFxProcessor::setStateInformation(const void* data, int size) {
    auto x = getXmlFromBinary(data, size);
    if (!x || !x->hasTagName("MAXFX")) return;
    program_ = juce::jlimit(0, getNumPrograms() - 1, x->getIntAttribute("program", 0));
    if (auto* ps = x->getChildByName("PARAMS"))
        for (size_t i = 0; i < params_.size(); ++i) {
            if (int(i) == throwParam_) continue;
            const juce::String id(spec_.params[i].id);
            auto* p = params_[i];
            const float v = ps->hasAttribute(id) ? float(ps->getDoubleAttribute(id)) : p->convertFrom0to1(p->getDefaultValue());
            p->setValueNotifyingHost(p->convertTo0to1(v));
        }
    gain_->setValueNotifyingHost(gain_->convertTo0to1(float(x->getDoubleAttribute("outGain", 0.0))));
    programChanged.fetch_add(1);
}

juce::AudioProcessorEditor* MaxFxProcessor::createEditor() { return new MaxEngineEditor(*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new MaxFxProcessor(); }
