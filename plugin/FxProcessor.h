// One MAX FX unit as an effect plugin. Which one is fixed at compile time (MAX_FX_BLOCK, a maxdesk::fx::Block):
// an insert (FILTER ... SNAP-COMP) runs alone in a channel strip with everything else off; TRACK FX is the strip's
// drive / delay / reverb / tone; DUB FX is the dub-mode sends plus their TRACK levels; MASTER FX is the master bus.
#pragma once
#include <memory>
#include <string>
#include <vector>

#include "PluginBase.h"
#include "maxdesk/fx.hpp"

class MaxFxProcessor : public MaxPluginBase {
public:
    MaxFxProcessor();
    ~MaxFxProcessor() override = default;

    const maxdesk::synth::EngineSpec& spec() const override { return spec_; }
    const maxplug::PresetBank& bank() const override { return bank_; }
    void loadPreset(int i) override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;
    void reset() override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 10.0; }

    int getNumPrograms() override { return juce::jmax(1, bank_.count); }
    int getCurrentProgram() override { return program_; }
    void setCurrentProgram(int index) override { loadPreset(index); }
    const juce::String getProgramName(int index) override;
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

private:
    struct Slot { int block, index; };  // where a plugin parameter lives in the strip / master config
    void buildSpec();
    void applyConfig(bool force);

    const int block_;
    maxdesk::synth::EngineSpec spec_;
    std::vector<Slot> slots_;
    std::vector<maxdesk::fx::ParamSpec> fxSpecs_;
    int throwParam_ = -1;  // DUB FX: the THROW switch
    bool throwWas_ = false;

    // preset bank built from the core's preset tables
    std::vector<std::string> names_, groups_;
    std::vector<const char*> namePtrs_, groupPtrs_;
    std::vector<float> values_;
    maxplug::PresetBank bank_;
    int program_ = 0;

    std::unique_ptr<maxdesk::fx::ChannelStrip> strip_;
    std::unique_ptr<maxdesk::fx::MasterBus> master_;
    std::vector<float> sent_;
    double bpm_ = 120, sentBpm_ = 0;
    float gainNow_ = 1.f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MaxFxProcessor)
};
