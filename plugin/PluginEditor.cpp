#include "PluginEditor.h"

#include <map>

#include "Presets.h"

namespace syn = maxdesk::synth;

namespace {
const juce::Colour kBg{0xff121419}, kPanel{0xff1b1e25}, kText{0xffe6e8ee}, kDim{0xff8a90a0};

juce::String utf8(const std::string& s) { return juce::String(juce::CharPointer_UTF8(s.c_str())); }

// the engine's name after the MAX badge ("MAX SYNTH" shows as MAX + SYNTH)
juce::String engineTitle(const std::string& label) {
    auto t = utf8(label);
    return t.startsWith("MAX ") ? t.substring(4) : t;
}

juce::Colour accentOf(uint32_t argb) { return juce::Colour(argb); }
}  // namespace

// ---- look ------------------------------------------------------------------------------------------------------

MaxLook::MaxLook() {
    setColour(juce::ResizableWindow::backgroundColourId, kBg);
    setColour(juce::ComboBox::backgroundColourId, kPanel.brighter(0.08f));
    setColour(juce::ComboBox::outlineColourId, juce::Colour(0xff343946));
    setColour(juce::ComboBox::textColourId, kText);
    setColour(juce::ComboBox::arrowColourId, kDim);
    setColour(juce::PopupMenu::backgroundColourId, kPanel);
    setColour(juce::PopupMenu::textColourId, kText);
    setColour(juce::PopupMenu::headerTextColourId, juce::Colour(0xff4ad9d9));
    setColour(juce::PopupMenu::highlightedBackgroundColourId, juce::Colour(0xff2c6e6e));
    setColour(juce::TextButton::buttonColourId, kPanel.brighter(0.1f));
    setColour(juce::TextButton::textColourOffId, kText);
    setColour(juce::Label::textColourId, kText);
    setColour(juce::Slider::textBoxTextColourId, kText);
    setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    setColour(juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
    setColour(juce::Label::outlineColourId, juce::Colours::transparentBlack);
    setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
    setColour(juce::TextEditor::focusedOutlineColourId, juce::Colour(0xff4ad9d9));
    setColour(juce::TextEditor::backgroundColourId, kPanel);
    setColour(juce::ToggleButton::textColourId, kText);
    setColour(juce::ScrollBar::thumbColourId, juce::Colour(0xff3a4050));
}

void MaxLook::drawRotarySlider(juce::Graphics& g, int x, int y, int w, int h, float pos, float a0, float a1, juce::Slider& s) {
    const auto accent = s.findColour(juce::Slider::rotarySliderFillColourId);
    const auto r = juce::Rectangle<float>(float(x), float(y), float(w), float(h)).reduced(4);
    const float radius = juce::jmin(r.getWidth(), r.getHeight()) / 2;
    const auto c = r.getCentre();
    const float ang = a0 + pos * (a1 - a0);
    juce::Path track, val;
    track.addCentredArc(c.x, c.y, radius - 2, radius - 2, 0, a0, a1, true);
    g.setColour(juce::Colour(0xff2a2f3a));
    g.strokePath(track, juce::PathStrokeType(3.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    val.addCentredArc(c.x, c.y, radius - 2, radius - 2, 0, a0, ang, true);
    g.setColour(accent);
    g.strokePath(val, juce::PathStrokeType(3.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setColour(kPanel.brighter(0.15f));
    g.fillEllipse(r.withSizeKeepingCentre(radius * 1.25f, radius * 1.25f));
    juce::Path tick;
    tick.addRoundedRectangle(-1.25f, -radius * 0.62f, 2.5f, radius * 0.38f, 1.f);
    g.setColour(kText);
    g.fillPath(tick, juce::AffineTransform::rotation(ang).translated(c));
}

// ---- controls --------------------------------------------------------------------------------------------------

ParamControl::ParamControl(MaxEngineProcessor& p, int index, juce::Colour accent) {
    const auto& sp = p.spec().params[size_t(index)];
    auto* param = p.param(index);
    label_.setText(utf8(sp.label).toUpperCase(), juce::dontSendNotification);
    label_.setJustificationType(juce::Justification::centred);
    label_.setFont(juce::FontOptions(11.f, juce::Font::bold));
    label_.setColour(juce::Label::textColourId, kDim.brighter(0.4f));
    label_.setMinimumHorizontalScale(0.6f);
    addAndMakeVisible(label_);
    if (!sp.hint.empty()) label_.setTooltip(utf8(sp.hint));
    if (sp.kind == 's') {
        box_ = std::make_unique<juce::ComboBox>();
        box_->setColour(juce::ComboBox::outlineColourId, accent.withAlpha(0.5f));
        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*>(param)) box_->addItemList(choice->choices, 1);
        box_->setJustificationType(juce::Justification::centred);
        addAndMakeVisible(*box_);
        ba_ = std::make_unique<juce::ComboBoxParameterAttachment>(*param, *box_);
        if (!sp.hint.empty()) box_->setTooltip(utf8(sp.hint));
    } else if (sp.kind == 'w') {
        sw_ = std::make_unique<juce::ToggleButton>("");
        sw_->setColour(juce::ToggleButton::tickColourId, accent);
        addAndMakeVisible(*sw_);
        sa_ = std::make_unique<juce::ButtonParameterAttachment>(*param, *sw_);
    } else {
        knob_ = std::make_unique<juce::Slider>(juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::TextBoxBelow);
        knob_->setColour(juce::Slider::rotarySliderFillColourId, accent);
        knob_->setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        knob_->setColour(juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
        knob_->setColour(juce::Slider::textBoxTextColourId, kText);
        knob_->setTextBoxStyle(juce::Slider::TextBoxBelow, false, kW - 6, 16);
        knob_->setPopupDisplayEnabled(false, false, nullptr);
        addAndMakeVisible(*knob_);
        ka_ = std::make_unique<juce::SliderParameterAttachment>(*param, *knob_);
        knob_->setDoubleClickReturnValue(true, double(sp.init));
        const syn::Param copy = sp;
        knob_->textFromValueFunction = [copy](double v) { return juce::String(syn::display(copy, v)); };
        knob_->updateText();
        if (!sp.hint.empty()) knob_->setTooltip(utf8(sp.hint));
    }
}

void ParamControl::resized() {
    auto r = getLocalBounds().reduced(3);
    label_.setBounds(r.removeFromTop(16));
    if (knob_) knob_->setBounds(r);
    if (box_) box_->setBounds(r.withSizeKeepingCentre(r.getWidth(), 24));
    if (sw_) sw_->setBounds(r.withSizeKeepingCentre(26, 26));
}

GroupCard::GroupCard(MaxEngineProcessor& p, const syn::Group& g) : title_(utf8(g.label).toUpperCase()), accent_(accentOf(g.accent)) {
    for (int i : g.params)
        if (i >= 0 && i < int(p.spec().params.size())) {
            controls_.push_back(std::make_unique<ParamControl>(p, i, accent_));
            addAndMakeVisible(*controls_.back());
        }
}

int GroupCard::heightFor(int width) const {
    const int cols = juce::jmax(1, (width - 16) / ParamControl::kW);
    const int rows = (count() + cols - 1) / cols;
    return 30 + rows * ParamControl::kH + 8;
}

void GroupCard::paint(juce::Graphics& g) {
    auto r = getLocalBounds().toFloat().reduced(2);
    g.setColour(kPanel);
    g.fillRoundedRectangle(r, 8);
    g.setColour(accent_);
    g.fillRoundedRectangle(r.removeFromTop(4).reduced(8, 0), 2);
    g.setFont(juce::FontOptions(13.f, juce::Font::bold));
    g.drawText(title_, getLocalBounds().reduced(12, 6).removeFromTop(20), juce::Justification::centredLeft);
}

void GroupCard::resized() {
    const int cols = juce::jmax(1, (getWidth() - 16) / ParamControl::kW);
    for (int i = 0; i < count(); ++i)
        controls_[size_t(i)]->setBounds(8 + (i % cols) * ParamControl::kW, 30 + (i / cols) * ParamControl::kH, ParamControl::kW,
                                        ParamControl::kH);
}

GroupsView::GroupsView(MaxEngineProcessor& p) {
    for (const auto& g : p.spec().groups)
        if (!g.params.empty()) {
            cards_.push_back(std::make_unique<GroupCard>(p, g));
            addAndMakeVisible(*cards_.back());
        }
}

void GroupsView::layout(int width) {
    // flow the cards into rows; a card is as wide as its controls (up to the full width)
    const int gap = 8, maxCols = juce::jmax(1, (width - 2 * gap - 16) / ParamControl::kW);
    int x = gap, y = gap, rowH = 0;
    for (auto& c : cards_) {
        const int cols = juce::jmin(maxCols, juce::jmax(2, c->count()));
        const int w = juce::jmin(width - 2 * gap, c->widthFor(cols));
        const int h = c->heightFor(w);
        if (x > gap && x + w > width - gap) { x = gap; y += rowH + gap; rowH = 0; }
        c->setBounds(x, y, w, h);
        x += w + gap;
        rowH = juce::jmax(rowH, h);
    }
    setSize(width, y + rowH + gap);
}

// ---- editor ----------------------------------------------------------------------------------------------------

MaxEngineEditor::MaxEngineEditor(MaxEngineProcessor& p) : AudioProcessorEditor(p), proc_(p), groups_(p) {
    setLookAndFeel(&look_);
    addAndMakeVisible(presets_);
    presets_.setTextWhenNothingSelected("Presets");
    presets_.onChange = [this] {
        const int id = presets_.getSelectedId();
        if (id > 0 && id - 1 != proc_.getCurrentProgram()) proc_.loadPreset(id - 1);
    };
    for (auto* b : {&prev_, &next_}) addAndMakeVisible(*b);
    prev_.onClick = [this] { step(-1); };
    next_.onClick = [this] { step(1); };
    if (proc_.isSpecDrive()) {
        addAndMakeVisible(load_);
        addAndMakeVisible(sampleName_);
        sampleName_.setColour(juce::Label::textColourId, kDim);
        sampleName_.setText(proc_.specSampleName(), juce::dontSendNotification);
        load_.onClick = [this] {
            chooser_ = std::make_unique<juce::FileChooser>("Sample for SPEC-DRIVE", juce::File(), "*.wav;*.aif;*.aiff;*.flac;*.ogg");
            chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this](const juce::FileChooser& fc) {
                const auto f = fc.getResult();
                if (!f.existsAsFile()) return;
                const auto err = proc_.loadSpecSample(f);
                sampleName_.setText(err.isEmpty() ? proc_.specSampleName() : err, juce::dontSendNotification);
            });
        };
    }
    out_.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    out_.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    out_.setColour(juce::Slider::rotarySliderFillColourId, juce::Colour(0xffe8e8e8));
    outA_ = std::make_unique<juce::SliderParameterAttachment>(*proc_.outputGain(), out_);
    out_.setDoubleClickReturnValue(true, 0.0);
    out_.setTooltip("Output gain (dB)");
    addAndMakeVisible(out_);
    outLabel_.setText("OUT", juce::dontSendNotification);
    outLabel_.setFont(juce::FontOptions(11.f, juce::Font::bold));
    outLabel_.setColour(juce::Label::textColourId, kDim);
    addAndMakeVisible(outLabel_);

    view_.setViewedComponent(&groups_, false);
    view_.setScrollBarsShown(true, false);
    addAndMakeVisible(view_);
    refreshPresetBox();
    setResizable(true, true);
    setResizeLimits(560, 360, 2400, 1800);
    setSize(980, 640);
    startTimerHz(10);
}

MaxEngineEditor::~MaxEngineEditor() { setLookAndFeel(nullptr); }

void MaxEngineEditor::refreshPresetBox() {
    presets_.clear(juce::dontSendNotification);
    const auto& b = maxplug::presets();
    // a submenu per preset group, in the order the groups first appear
    std::vector<juce::String> order;
    std::map<juce::String, juce::PopupMenu> menus;
    for (int i = 0; i < b.count; ++i) {
        const juce::String g = juce::String(juce::CharPointer_UTF8(b.groups[i]));
        if (!menus.count(g)) order.push_back(g);
        menus[g].addItem(i + 1, juce::String(juce::CharPointer_UTF8(b.names[i])));
    }
    auto* root = presets_.getRootMenu();
    for (const auto& g : order) root->addSubMenu(g, menus[g]);
    // ComboBox only shows the text of items it knows about: register them (hidden) so the name shows
    seenProgram_ = proc_.getCurrentProgram();
    presets_.setText(juce::String(seenProgram_ + 1) + "  " + proc_.getProgramName(seenProgram_), juce::dontSendNotification);
}

void MaxEngineEditor::step(int d) {
    const int n = proc_.getNumPrograms();
    proc_.loadPreset((proc_.getCurrentProgram() + d + n) % n);
}

void MaxEngineEditor::timerCallback() {
    if (proc_.getCurrentProgram() != seenProgram_ || proc_.programChanged.load() != 0) {
        proc_.programChanged.store(0);
        seenProgram_ = proc_.getCurrentProgram();
        presets_.setText(juce::String(seenProgram_ + 1) + "  " + proc_.getProgramName(seenProgram_), juce::dontSendNotification);
        if (proc_.isSpecDrive()) sampleName_.setText(proc_.specSampleName(), juce::dontSendNotification);
    }
}

void MaxEngineEditor::paint(juce::Graphics& g) {
    g.fillAll(kBg);
    auto head = getLocalBounds().removeFromTop(52);
    g.setColour(kPanel.darker(0.2f));
    g.fillRect(head);
    g.setColour(juce::Colour(0xff4ad9d9));
    g.setFont(juce::FontOptions(20.f, juce::Font::bold));
    g.drawText("MAX", head.reduced(14, 0).removeFromLeft(54), juce::Justification::centredLeft);
    g.setColour(kText);
    g.drawText(engineTitle(proc_.spec().label), head.reduced(14, 0).withTrimmedLeft(54).removeFromLeft(240), juce::Justification::centredLeft);
}

void MaxEngineEditor::resized() {
    auto r = getLocalBounds();
    auto head = r.removeFromTop(52).reduced(10, 10);
    head.removeFromLeft(54 + juce::jmin(240, juce::GlyphArrangement::getStringWidthInt(juce::Font(juce::FontOptions(20.f, juce::Font::bold)),
                                                                                       engineTitle(proc_.spec().label)) + 24));
    auto outArea = head.removeFromRight(70);
    outLabel_.setBounds(outArea.removeFromLeft(30));
    out_.setBounds(outArea.withSizeKeepingCentre(34, 34));
    if (proc_.isSpecDrive()) {
        load_.setBounds(head.removeFromRight(110));
        head.removeFromRight(6);
        sampleName_.setBounds(head.removeFromRight(juce::jmin(160, head.getWidth() / 3)));
    }
    next_.setBounds(head.removeFromRight(32));
    head.removeFromRight(4);
    prev_.setBounds(head.removeFromRight(32));
    head.removeFromRight(8);
    presets_.setBounds(head);
    view_.setBounds(r);
    groups_.layout(r.getWidth() - view_.getScrollBarThickness());
}
