// What the shared editor needs from a MAX plugin: the instruments (MaxEngineProcessor) and the effects (MaxFxProcessor).
#pragma once
#include <juce_audio_processors/juce_audio_processors.h>

#include <atomic>
#include <vector>

#include "Presets.h"
#include "maxdesk/synth.hpp"

class MaxPluginBase : public juce::AudioProcessor {
public:
    using juce::AudioProcessor::AudioProcessor;

    /// Parameters, groups and presets in the engines' table format (the FX build one from their own specs).
    virtual const maxdesk::synth::EngineSpec& spec() const = 0;
    virtual const maxplug::PresetBank& bank() const = 0;
    virtual void loadPreset(int i) = 0;
    virtual bool isSpecDrive() const { return false; }
    virtual juce::String loadSpecSample(const juce::File&) { return {}; }
    virtual juce::String specSampleName() const { return {}; }

    juce::RangedAudioParameter* param(int i) const { return params_[size_t(i)]; }
    juce::AudioParameterFloat* outputGain() const { return gain_; }

    std::atomic<int> programChanged{0};  // bumped when the program changes (the editor follows it)

protected:
    std::vector<juce::RangedAudioParameter*> params_;
    juce::AudioParameterFloat* gain_ = nullptr;
};
