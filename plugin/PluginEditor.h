#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <memory>
#include <vector>

#include "PluginProcessor.h"

class MaxLook : public juce::LookAndFeel_V4 {
public:
    MaxLook();
    void drawRotarySlider(juce::Graphics&, int x, int y, int w, int h, float pos, float a0, float a1, juce::Slider&) override;
};

/// One parameter: a knob, a selector or a switch, with its label, attached to the plugin parameter.
class ParamControl : public juce::Component {
public:
    ParamControl(MaxEngineProcessor& p, int index, juce::Colour accent);
    void resized() override;
    static constexpr int kW = 78, kH = 88;

private:
    juce::Label label_;
    std::unique_ptr<juce::Slider> knob_;
    std::unique_ptr<juce::ComboBox> box_;
    std::unique_ptr<juce::ToggleButton> sw_;
    std::unique_ptr<juce::SliderParameterAttachment> ka_;
    std::unique_ptr<juce::ComboBoxParameterAttachment> ba_;
    std::unique_ptr<juce::ButtonParameterAttachment> sa_;
};

/// A titled card holding one parameter group.
class GroupCard : public juce::Component {
public:
    GroupCard(MaxEngineProcessor& p, const maxdesk::synth::Group& g);
    void paint(juce::Graphics&) override;
    void resized() override;
    int widthFor(int cols) const { return cols * ParamControl::kW + 16; }
    int heightFor(int width) const;
    int count() const { return int(controls_.size()); }

private:
    juce::String title_;
    juce::Colour accent_;
    std::vector<std::unique_ptr<ParamControl>> controls_;
};

class GroupsView : public juce::Component {
public:
    explicit GroupsView(MaxEngineProcessor& p);
    void layout(int width);

private:
    std::vector<std::unique_ptr<GroupCard>> cards_;
};

class MaxEngineEditor : public juce::AudioProcessorEditor, private juce::Timer {
public:
    explicit MaxEngineEditor(MaxEngineProcessor&);
    ~MaxEngineEditor() override;
    void paint(juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    void refreshPresetBox();
    void step(int d);

    MaxEngineProcessor& proc_;
    MaxLook look_;
    juce::ComboBox presets_;
    juce::TextButton prev_{"<"}, next_{">"}, load_{"LOAD SAMPLE"};
    juce::Label sampleName_;
    juce::Slider out_;
    juce::Label outLabel_;
    std::unique_ptr<juce::SliderParameterAttachment> outA_;
    juce::Viewport view_;
    GroupsView groups_;
    std::unique_ptr<juce::FileChooser> chooser_;
    int seenProgram_ = -1;
};
