#include "PluginProcessor.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <cmath>

#include "PluginEditor.h"
#include "Presets.h"

namespace syn = maxdesk::synth;

namespace {

constexpr int kChunk = 2048;          // the engines' scratch holds 8192 frames; stay well inside it
constexpr double kBendSemis = 2.0;    // pitch wheel range

juce::NormalisableRange<float> rangeFor(const syn::Param& p) {
    // The engine's own 0..1 mapping (log knobs sweep exponentially, integer knobs snap), so host automation,
    // the editor and the tracker's MIDI CCs all move a knob the same way.
    const float lo = float(p.min), hi = float(p.max) > float(p.min) ? float(p.max) : float(p.min) + 1.f;
    return juce::NormalisableRange<float>(
        lo, hi,
        [p](float, float, float x) { return float(syn::fromNorm(p, x)); },
        [p](float, float, float v) { return float(syn::toNorm(p, v)); },
        [p](float, float, float v) { return float(syn::fromNorm(p, syn::toNorm(p, v))); });
}

juce::String upper(const std::string& s) { return juce::String(juce::CharPointer_UTF8(s.c_str())).toUpperCase(); }

}  // namespace

MaxEngineProcessor::MaxEngineProcessor()
    : AudioProcessor([] {
          BusesProperties b;
          if (juce::String(MAX_ENGINE_KIND) == "vocoder") b = b.withInput("Modulator", juce::AudioChannelSet::stereo(), true);
          return b.withOutput("Output", juce::AudioChannelSet::stereo(), true);
      }()),
      spec_(syn::engineOrDefault(MAX_ENGINE_KIND)) {
    syn::warmTables();
    engine_ = syn::make(spec_.kind);

    std::vector<bool> placed(spec_.params.size(), false);
    params_.assign(spec_.params.size(), nullptr);
    auto makeParam = [&](int i, const juce::String& groupLabel) -> std::unique_ptr<juce::RangedAudioParameter> {
        const auto& p = spec_.params[size_t(i)];
        const juce::ParameterID id{juce::String(p.id), 1};
        juce::String name = upper(p.label);
        if (groupLabel.isNotEmpty() && !name.startsWith(groupLabel)) name = groupLabel + " " + name;
        std::unique_ptr<juce::RangedAudioParameter> out;
        if (p.kind == 's') {
            juce::StringArray opts;
            for (const auto& o : p.options) opts.add(upper(o));
            if (opts.isEmpty()) opts.add("-");
            out = std::make_unique<juce::AudioParameterChoice>(id, name, opts, juce::jlimit(0, opts.size() - 1, int(std::lround(p.init))));
        } else if (p.kind == 'w') {
            out = std::make_unique<juce::AudioParameterBool>(id, name, p.init > 0.5);
        } else {
            auto attrs = juce::AudioParameterFloatAttributes()
                             .withStringFromValueFunction([p](float v, int) { return juce::String(syn::display(p, v)); })
                             .withValueFromStringFunction([p](const juce::String& t) {
                                 double v = t.retainCharacters("-0123456789.").getDoubleValue();
                                 if (p.unit == "Hz" && t.trim().endsWithIgnoreCase("k")) v *= 1000;
                                 return float(juce::jlimit(p.min, p.max, v));
                             });
            if (!p.unit.empty()) attrs = attrs.withLabel(juce::String(juce::CharPointer_UTF8(p.unit.c_str())));
            out = std::make_unique<juce::AudioParameterFloat>(id, name, rangeFor(p), float(p.init), attrs);
        }
        params_[size_t(i)] = out.get();
        placed[size_t(i)] = true;
        return out;
    };

    int gi = 0;
    for (const auto& g : spec_.groups) {
        const juce::String gl = upper(g.label);
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>("g" + juce::String(gi++), gl.isEmpty() ? "MAIN" : gl, " | ");
        for (int i : g.params)
            if (i >= 0 && i < int(spec_.params.size()) && !placed[size_t(i)]) group->addChild(makeParam(i, gl));
        addParameterGroup(std::move(group));
    }
    for (int i = 0; i < int(spec_.params.size()); ++i)
        if (!placed[size_t(i)]) addParameter(makeParam(i, {}).release());

    auto out = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{"outGain", 1}, "OUTPUT GAIN",
                                                           juce::NormalisableRange<float>(-36.f, 12.f, 0.1f), 0.f,
                                                           juce::AudioParameterFloatAttributes().withLabel("dB"));
    gain_ = out.get();
    addParameter(out.release());

    sent_.assign(params_.size(), std::nanf(""));
    trim_ = juce::Decibels::decibelsToGain(maxplug::engineTrimDb());
    if (maxplug::presets().count > 0) loadPreset(0);
}

int MaxEngineProcessor::getNumPrograms() { return juce::jmax(1, maxplug::presets().count); }

const juce::String MaxEngineProcessor::getProgramName(int i) {
    const auto& b = maxplug::presets();
    if (i < 0 || i >= b.count) return {};
    return juce::String(juce::CharPointer_UTF8(b.names[i]));
}

void MaxEngineProcessor::setCurrentProgram(int i) { loadPreset(i); }

void MaxEngineProcessor::loadPreset(int i) {
    const auto& b = maxplug::presets();
    if (i < 0 || i >= b.count) return;
    program_ = i;
    const float* v = b.values + size_t(i) * size_t(b.params);
    for (int k = 0; k < b.params && k < int(params_.size()); ++k) {
        auto* p = params_[size_t(k)];
        const float norm = p->convertTo0to1(v[k]);
        if (std::abs(p->getValue() - norm) > 1e-7f) p->setValueNotifyingHost(norm);
    }
    // the parameters this bank does not set go back to their defaults
    for (int k = b.params; k < int(params_.size()); ++k) params_[size_t(k)]->setValueNotifyingHost(params_[size_t(k)]->getDefaultValue());
    programChanged.fetch_add(1);
    updateHostDisplay(ChangeDetails().withProgramChanged(true));
}

bool MaxEngineProcessor::isBusesLayoutSupported(const BusesLayout& l) const {
    const auto o = l.getMainOutputChannelSet();
    if (o != juce::AudioChannelSet::stereo() && o != juce::AudioChannelSet::mono()) return false;
    if (isVocoder()) {
        const auto in = l.getMainInputChannelSet();
        return in.isDisabled() || in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo();
    }
    return true;
}

void MaxEngineProcessor::prepareToPlay(double sr, int block) {
    engine_->prepare(sr);
    if (!specData_.is_null()) engine_->setSpecData(specData_);
    std::fill(sent_.begin(), sent_.end(), std::nanf(""));
    pushParams();
    mod_.assign(size_t(juce::jmax(block, 512)) * 2, 0.f);
    gainNow_ = trim_ * juce::Decibels::decibelsToGain(gain_->get());
    std::fill(held_.begin(), held_.end(), false);
    std::fill(sustained_.begin(), sustained_.end(), false);
    sustain_ = false;
}

void MaxEngineProcessor::pushParams() {
    for (size_t i = 0; i < params_.size(); ++i) {
        auto* p = params_[i];
        const float v = p->convertFrom0to1(p->getValue());
        if (!(v == sent_[i])) {
            engine_->setParam(int(i), v);
            sent_[i] = v;
        }
    }
}

void MaxEngineProcessor::render(juce::AudioBuffer<float>& buf, int start, int n) {
    float* L = buf.getWritePointer(0);
    float* R = buf.getNumChannels() > 1 ? buf.getWritePointer(1) : nullptr;
    static thread_local std::vector<float> monoR;
    if (!R) {
        if (monoR.size() < size_t(kChunk)) monoR.resize(size_t(kChunk));
    }
    const bool vocIn = isVocoder() && getTotalNumInputChannels() > 0;
    for (int pos = 0; pos < n;) {
        const int c = juce::jmin(kChunk, n - pos);
        if (isVocoder()) engine_->setInput(vocIn ? mod_.data() + start + pos : nullptr, vocIn ? c : 0);
        if (R) {
            engine_->process(L + start + pos, R + start + pos, c);
        } else {
            std::fill(monoR.begin(), monoR.begin() + c, 0.f);
            engine_->process(L + start + pos, monoR.data(), c);
            for (int k = 0; k < c; ++k) L[start + pos + k] = 0.5f * (L[start + pos + k] + monoR[size_t(k)]);
        }
        pos += c;
    }
}

void MaxEngineProcessor::handleMidi(const juce::MidiMessage& m) {
    if (m.isNoteOn()) {
        const int n = m.getNoteNumber();
        if (sustained_[size_t(n)]) { engine_->noteOff(n); sustained_[size_t(n)] = false; }
        engine_->noteOn(n, m.getFloatVelocity());
        held_[size_t(n)] = true;
    } else if (m.isNoteOff()) {
        const int n = m.getNoteNumber();
        held_[size_t(n)] = false;
        if (sustain_) sustained_[size_t(n)] = true;
        else engine_->noteOff(n);
    } else if (m.isPitchWheel()) {
        engine_->setPitchBend((m.getPitchWheelValue() - 8192) / 8192.0 * kBendSemis);
    } else if (m.isAllSoundOff()) {
        engine_->panic();
    } else if (m.isAllNotesOff() || m.isResetAllControllers()) {
        engine_->allNotesOff();
        std::fill(held_.begin(), held_.end(), false);
        std::fill(sustained_.begin(), sustained_.end(), false);
    } else if (m.isController()) {
        const int cc = m.getControllerNumber(), v = m.getControllerValue();
        if (cc == 1) engine_->setModWheel(v / 127.0);
        if (cc == 64) {
            sustain_ = v >= 64;
            if (!sustain_)
                for (int n = 0; n < 128; ++n)
                    if (sustained_[size_t(n)]) { sustained_[size_t(n)] = false; if (!held_[size_t(n)]) engine_->noteOff(n); }
            return;
        }
        // the tracker's reserved automation CCs move their knob (and the host sees it)
        for (size_t i = 0; i < spec_.params.size(); ++i)
            if (spec_.params[i].cc == cc) {
                auto* p = params_[i];
                const float norm = float(syn::toNorm(spec_.params[i], syn::fromNorm(spec_.params[i], v / 127.0)));
                p->setValueNotifyingHost(norm);
                const float val = p->convertFrom0to1(norm);
                engine_->setParam(int(i), val);
                sent_[i] = val;
            }
    }
}

void MaxEngineProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) {
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples();
    if (isVocoder()) {
        if (mod_.size() < size_t(n)) mod_.resize(size_t(n));  // hosts may exceed the announced block size
        const int ins = getTotalNumInputChannels();
        std::fill(mod_.begin(), mod_.begin() + n, 0.f);
        for (int c = 0; c < ins; ++c) {
            const float* in = buffer.getReadPointer(c);
            for (int k = 0; k < n; ++k) mod_[size_t(k)] += in[k] / float(ins);
        }
    }
    buffer.clear();

    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
            if (auto bpm = pos->getBpm()) engine_->setBpm(*bpm);
    pushParams();

    int done = 0;
    for (const auto meta : midi) {
        const int t = juce::jlimit(0, n, meta.samplePosition);
        if (t > done) { render(buffer, done, t - done); done = t; }
        handleMidi(meta.getMessage());
    }
    if (done < n) render(buffer, done, n - done);
    midi.clear();

    const float target = trim_ * juce::Decibels::decibelsToGain(gain_->get());
    for (int c = 0; c < buffer.getNumChannels(); ++c) buffer.applyGainRamp(c, 0, n, gainNow_, target);
    gainNow_ = target;
    // a broken patch must never blow up a mix: catch NaN / inf
    for (int c = 0; c < buffer.getNumChannels(); ++c) {
        float* d = buffer.getWritePointer(c);
        for (int k = 0; k < n; ++k)
            if (!std::isfinite(d[k])) { buffer.clear(); engine_->panic(); return; }
    }
}

juce::String MaxEngineProcessor::loadSpecSample(const juce::File& f) {
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r(fm.createReaderFor(f));
    if (!r) return "Can't read " + f.getFileName();
    const auto len = int(juce::jmin<juce::int64>(r->lengthInSamples, juce::int64(r->sampleRate * 30)));
    if (len < 64) return "That file is too short";
    juce::AudioBuffer<float> b(int(r->numChannels), len);
    r->read(&b, 0, len, 0, true, true);
    std::vector<float> mono(size_t(len), 0.f);
    for (int c = 0; c < b.getNumChannels(); ++c)
        for (int k = 0; k < len; ++k) mono[size_t(k)] += b.getSample(c, k) / float(b.getNumChannels());
    const auto name = f.getFileNameWithoutExtension().toStdString();
    auto j = syn::analyzeSpecSample(mono.data(), mono.size(), r->sampleRate, name);
    if (j.is_null() || !engine_->setSpecData(j)) return "Couldn't analyse " + f.getFileName();
    specData_ = j;
    specName_ = f.getFileNameWithoutExtension();
    // switch source A to the loaded sample
    const int a = spec_.index("srcA");
    if (a >= 0)
        for (size_t o = 0; o < spec_.params[size_t(a)].options.size(); ++o)
            if (upper(spec_.params[size_t(a)].options[o]) == "LOADED SAMPLE")
                params_[size_t(a)]->setValueNotifyingHost(params_[size_t(a)]->convertTo0to1(float(o)));
    return {};
}

void MaxEngineProcessor::getStateInformation(juce::MemoryBlock& dest) {
    juce::XmlElement x("MAXENGINE");
    x.setAttribute("engine", juce::String(spec_.kind));
    x.setAttribute("version", 1);
    x.setAttribute("program", program_);
    auto* ps = x.createNewChildElement("PARAMS");
    for (size_t i = 0; i < params_.size(); ++i)
        ps->setAttribute(juce::String(spec_.params[i].id), double(params_[i]->convertFrom0to1(params_[i]->getValue())));
    x.setAttribute("outGain", double(gain_->get()));
    if (!specData_.is_null()) {
        x.setAttribute("specName", specName_);
        x.setAttribute("specData", juce::String(specData_.dump()));
    }
    copyXmlToBinary(x, dest);
}

void MaxEngineProcessor::setStateInformation(const void* data, int size) {
    auto x = getXmlFromBinary(data, size);
    if (!x || !x->hasTagName("MAXENGINE")) return;
    program_ = juce::jlimit(0, getNumPrograms() - 1, x->getIntAttribute("program", 0));
    if (auto* ps = x->getChildByName("PARAMS"))
        for (size_t i = 0; i < params_.size(); ++i) {
            const juce::String id(spec_.params[i].id);
            auto* p = params_[i];
            const float v = ps->hasAttribute(id) ? float(ps->getDoubleAttribute(id)) : p->convertFrom0to1(p->getDefaultValue());
            p->setValueNotifyingHost(p->convertTo0to1(v));
        }
    gain_->setValueNotifyingHost(gain_->convertTo0to1(float(x->getDoubleAttribute("outGain", 0.0))));
    if (x->hasAttribute("specData")) {
        try {
            specData_ = nlohmann::ordered_json::parse(x->getStringAttribute("specData").toStdString());
            specName_ = x->getStringAttribute("specName");
            engine_->setSpecData(specData_);
        } catch (...) { specData_ = nullptr; }
    }
    programChanged.fetch_add(1);
}

juce::AudioProcessorEditor* MaxEngineProcessor::createEditor() { return new MaxEngineEditor(*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new MaxEngineProcessor(); }
