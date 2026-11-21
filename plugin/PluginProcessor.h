// One MAX engine as a plugin instrument. Which engine is fixed at compile time (MAX_ENGINE_KIND).
#pragma once
#include <juce_audio_processors/juce_audio_processors.h>

#include <atomic>
#include <memory>
#include <vector>

#include "maxdesk/synth.hpp"

class MaxEngineProcessor : public juce::AudioProcessor {
public:
    MaxEngineProcessor();
    ~MaxEngineProcessor() override = default;

    const maxdesk::synth::EngineSpec& spec() const { return spec_; }
    juce::RangedAudioParameter* param(int i) const { return params_[size_t(i)]; }
    juce::AudioParameterFloat* outputGain() const { return gain_; }
    bool isVocoder() const { return spec_.kind == "vocoder"; }
    bool isSpecDrive() const { return spec_.kind == "specdrive"; }

    /// Loads preset i into every parameter (message thread; hosts see the change).
    void loadPreset(int i);
    /// SPEC-DRIVE: analyse an audio file and play it as the LOADED SAMPLE source. Returns an error text or "".
    juce::String loadSpecSample(const juce::File& f);
    juce::String specSampleName() const { return specName_; }

    // AudioProcessor
    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 4.0; }

    int getNumPrograms() override;
    int getCurrentProgram() override { return program_; }
    void setCurrentProgram(int index) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    std::atomic<int> programChanged{0};  // bumped when the program changes (the editor follows it)

private:
    void render(juce::AudioBuffer<float>& buf, int start, int n);
    void handleMidi(const juce::MidiMessage& m);
    void pushParams();

    const maxdesk::synth::EngineSpec& spec_;
    std::unique_ptr<maxdesk::synth::Engine> engine_;
    std::vector<juce::RangedAudioParameter*> params_;
    std::vector<float> sent_;
    juce::AudioParameterFloat* gain_ = nullptr;
    float trim_ = 1.f, gainNow_ = 1.f;
    int program_ = 0;
    bool sustain_ = false;
    std::vector<bool> held_ = std::vector<bool>(128, false), sustained_ = std::vector<bool>(128, false);
    std::vector<float> mod_;  // vocoder modulator (mono mix of the input)
    nlohmann::ordered_json specData_;
    juce::String specName_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MaxEngineProcessor)
};
