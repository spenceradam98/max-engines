#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <memory>
#include <vector>

#include "MaxThemeJuce.h"
#include "PluginBase.h"

/// The editor's colours, taken from one of the shared MAX themes (themes/MaxThemes.h).
struct MaxPalette {
    const maxthemes::Theme* theme = nullptr;
    juce::Colour bg, card, head, line, text, dim, accent, track, cap, capText, onBg, onFg;
    /// c if it reads on `on`, else the body text
    juce::Colour readable(juce::Colour c, juce::Colour on, float min = 2.6f) const;
    float radius = 8.f;  // card corners
    bool bevel = false, ownGroupColours = true;
    /// The group's colour: the engine's own on the MAX Engines theme, else the theme's pad colours in turn.
    juce::Colour groupColour(uint32_t engineAccent, int groupIndex) const;
    juce::Font font(float size, bool bold = false) const;
    static MaxPalette from(const juce::String& themeId);
};

class MaxLook : public juce::LookAndFeel_V4 {
public:
    MaxLook();
    void apply(const MaxPalette&);
    void drawRotarySlider(juce::Graphics&, int x, int y, int w, int h, float pos, float a0, float a1, juce::Slider&) override;
    void drawButtonBackground(juce::Graphics&, juce::Button&, const juce::Colour&, bool over, bool down) override;
    juce::Font getComboBoxFont(juce::ComboBox&) override { return pal_.font(13.f); }
    juce::Font getPopupMenuFont() override { return pal_.font(14.f); }
    juce::Font getTextButtonFont(juce::TextButton&, int h) override { return pal_.font(juce::jmin(13.f, h * 0.55f), true); }
    juce::Font getLabelFont(juce::Label& l) override { return pal_.font(l.getFont().getHeight(), l.getFont().isBold()); }
    const MaxPalette& palette() const { return pal_; }

private:
    MaxPalette pal_;
};

/// One parameter: a knob, a selector or a switch, with its label, attached to the plugin parameter.
class ParamControl : public juce::Component {
public:
    ParamControl(MaxPluginBase& p, int index, juce::Colour accent, const MaxPalette& pal);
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
    GroupCard(MaxPluginBase& p, const maxdesk::synth::Group& g, juce::Colour accent, const MaxPalette& pal);
    void paint(juce::Graphics&) override;
    void resized() override;
    int widthFor(int cols) const { return cols * ParamControl::kW + 16; }
    int heightFor(int width) const;
    int count() const { return int(controls_.size()); }

private:
    juce::String title_;
    juce::Colour accent_;
    const MaxPalette& pal_;
    std::vector<std::unique_ptr<ParamControl>> controls_;
};

class GroupsView : public juce::Component {
public:
    GroupsView(MaxPluginBase& p, const MaxPalette& pal);
    void layout(int width);

private:
    std::vector<std::unique_ptr<GroupCard>> cards_;
};

class MaxEngineEditor : public juce::AudioProcessorEditor, private juce::Timer {
public:
    explicit MaxEngineEditor(MaxPluginBase&);
    ~MaxEngineEditor() override;
    void paint(juce::Graphics&) override;
    void paintOverChildren(juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    void setTheme(const juce::String& id, bool share);
    void showThemeMenu();
    void refreshPresetBox();
    void step(int d);

    MaxPluginBase& proc_;
    MaxLook look_;
    juce::ComboBox presets_;
    juce::TextButton prev_{"<"}, next_{">"}, load_{"LOAD SAMPLE"}, themeBtn_{"THEME"};
    juce::Label sampleName_;
    juce::Slider out_;
    juce::Label outLabel_;
    std::unique_ptr<juce::SliderParameterAttachment> outA_;
    juce::Viewport view_;
    std::unique_ptr<GroupsView> groups_;
    juce::String themeId_;
    juce::Time themeStamp_;
    int themeTick_ = 0;
    std::unique_ptr<juce::FileChooser> chooser_;
    int seenProgram_ = -1;
};
