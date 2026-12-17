#include "PluginEditor.h"

#include <map>

#include "Presets.h"

namespace syn = maxdesk::synth;

namespace {
constexpr const char* kDefaultTheme = "vst-max-engines";  // the original MAX Engines look

juce::String utf8(const std::string& s) { return juce::String(juce::CharPointer_UTF8(s.c_str())); }

// the engine's name after the MAX badge ("MAX SYNTH" shows as MAX + SYNTH)
juce::String engineTitle(const std::string& label) {
    auto t = utf8(label);
    return t.startsWith("MAX ") ? t.substring(4) : t;
}
}  // namespace

// ---- palette ---------------------------------------------------------------------------------------------------

MaxPalette MaxPalette::from(const juce::String& themeId) {
    int i = maxthemes::indexOf(themeId.toRawUTF8());
    if (i < 0) i = maxthemes::indexOf(kDefaultTheme);
    const auto& t = maxthemes::kThemes[i];
    MaxPalette p;
    p.theme = &t;
    p.ownGroupColours = themeId == kDefaultTheme || i == maxthemes::indexOf(kDefaultTheme);
    const juce::Colour bg(t.bg), panel(t.panel);
    p.bg = bg;
    // cards sit a step away from the background: the theme's panel when it is lighter (MAX Engines), else a lift
    p.card = panel.getPerceivedBrightness() > bg.getPerceivedBrightness() ? panel
                                                                           : juce::Colour(maxthemes::mix(t.bg, maxthemes::luminance(t.bg) > 0.4f ? 0xff000000u : 0xffffffffu, 0.06f));
    p.head = juce::Colour(t.hdrBg);
    p.line = juce::Colour(t.btnLine);
    p.text = juce::Colour(maxthemes::textOn(t));
    p.dim = p.text.interpolatedWith(bg, 0.42f);
    p.accent = juce::Colour(t.accent);
    p.track = juce::Colour(t.faderBg);
    if (std::abs(p.track.getPerceivedBrightness() - p.card.getPerceivedBrightness()) < 0.05f) p.track = juce::Colour(t.line);
    p.cap = juce::Colour(t.btnBg);
    if (std::abs(p.cap.getPerceivedBrightness() - p.card.getPerceivedBrightness()) < 0.04f) p.cap = p.card.contrasting(0.12f);
    p.capText = maxthemes::contrast(t.btnFg, p.cap.getARGB()) >= 4.f ? juce::Colour(t.btnFg) : p.cap.contrasting(1.f).interpolatedWith(p.cap, 0.1f);
    p.onBg = juce::Colour(t.onBg);
    p.onFg = juce::Colour(t.onFg);
    p.radius = t.radius <= 0.f ? 0.f : juce::jmin(10.f, t.radius * 2.f);
    p.bevel = t.bevel;
    return p;
}

juce::Colour MaxPalette::readable(juce::Colour c, juce::Colour on, float min) const {
    if (maxthemes::contrast(c.getARGB(), on.getARGB()) >= min) return c;
    return maxthemes::contrast(text.getARGB(), on.getARGB()) >= min ? text : on.contrasting(1.f);
}

juce::Colour MaxPalette::groupColour(uint32_t engineAccent, int groupIndex) const {
    if (ownGroupColours || theme == nullptr) return juce::Colour(engineAccent);
    return juce::Colour(theme->pads[groupIndex % 4]);
}

juce::Font MaxPalette::font(float size, bool bold) const {
    if (theme == nullptr) return juce::Font(juce::FontOptions(size, bold ? juce::Font::bold : juce::Font::plain));
    return maxthemes::themeFont(*theme, size, bold);
}

// ---- look ------------------------------------------------------------------------------------------------------

MaxLook::MaxLook() { apply(MaxPalette::from(kDefaultTheme)); }

void MaxLook::apply(const MaxPalette& p) {
    pal_ = p;
    setColour(juce::ResizableWindow::backgroundColourId, p.bg);
    setColour(juce::ComboBox::backgroundColourId, p.cap);
    setColour(juce::ComboBox::outlineColourId, p.line);
    setColour(juce::ComboBox::textColourId, p.capText);
    setColour(juce::ComboBox::arrowColourId, p.capText.interpolatedWith(p.cap, 0.35f));
    setColour(juce::PopupMenu::backgroundColourId, p.card);
    setColour(juce::PopupMenu::textColourId, p.text);
    setColour(juce::PopupMenu::headerTextColourId, p.accent);
    setColour(juce::PopupMenu::highlightedBackgroundColourId, p.onBg);
    setColour(juce::PopupMenu::highlightedTextColourId, p.onFg);
    setColour(juce::TextButton::buttonColourId, p.cap);
    setColour(juce::TextButton::buttonOnColourId, p.onBg);
    setColour(juce::TextButton::textColourOffId, p.capText);
    setColour(juce::TextButton::textColourOnId, p.onFg);
    setColour(juce::Label::textColourId, p.text);
    setColour(juce::Slider::textBoxTextColourId, p.text);
    setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    setColour(juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
    setColour(juce::Label::outlineColourId, juce::Colours::transparentBlack);
    setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
    setColour(juce::TextEditor::focusedOutlineColourId, p.accent);
    setColour(juce::TextEditor::backgroundColourId, p.card);
    setColour(juce::TextEditor::textColourId, p.text);
    setColour(juce::ToggleButton::textColourId, p.text);
    setColour(juce::ToggleButton::tickDisabledColourId, p.dim);
    setColour(juce::ScrollBar::thumbColourId, p.line.brighter(0.2f));
    setColour(juce::TooltipWindow::backgroundColourId, p.card);
    setColour(juce::TooltipWindow::textColourId, p.text);
    setColour(juce::TooltipWindow::outlineColourId, p.line);
}

void MaxLook::drawButtonBackground(juce::Graphics& g, juce::Button& b, const juce::Colour& c, bool over, bool down) {
    auto r = b.getLocalBounds().toFloat().reduced(0.5f);
    const float rad = juce::jmin(pal_.radius * 0.5f, 6.f);
    auto col = b.getToggleState() ? b.findColour(juce::TextButton::buttonOnColourId) : c;
    if (down) col = col.brighter(0.2f);
    else if (over) col = col.brighter(0.08f);
    g.setColour(col);
    g.fillRoundedRectangle(r, rad);
    if (pal_.bevel) {  // raised edge: light top-left, dark bottom-right (the tracker's inset bevel)
        g.setColour(juce::Colours::white.withAlpha(down ? 0.05f : 0.22f));
        g.fillRect(r.getX(), r.getY(), r.getWidth(), 1.f);
        g.fillRect(r.getX(), r.getY(), 1.f, r.getHeight());
        g.setColour(juce::Colours::black.withAlpha(down ? 0.1f : 0.45f));
        g.fillRect(r.getX(), r.getBottom() - 1.f, r.getWidth(), 1.f);
        g.fillRect(r.getRight() - 1.f, r.getY(), 1.f, r.getHeight());
    } else {
        g.setColour(pal_.line);
        g.drawRoundedRectangle(r, rad, 1.f);
    }
}

void MaxLook::drawRotarySlider(juce::Graphics& g, int x, int y, int w, int h, float pos, float a0, float a1, juce::Slider& s) {
    const auto accent = s.findColour(juce::Slider::rotarySliderFillColourId);
    const auto r = juce::Rectangle<float>(float(x), float(y), float(w), float(h)).reduced(4);
    const float radius = juce::jmin(r.getWidth(), r.getHeight()) / 2;
    const auto c = r.getCentre();
    const float ang = a0 + pos * (a1 - a0);
    juce::Path track, val;
    track.addCentredArc(c.x, c.y, radius - 2, radius - 2, 0, a0, a1, true);
    g.setColour(pal_.track);
    g.strokePath(track, juce::PathStrokeType(3.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    val.addCentredArc(c.x, c.y, radius - 2, radius - 2, 0, a0, ang, true);
    g.setColour(accent);
    g.strokePath(val, juce::PathStrokeType(3.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setColour(pal_.cap);
    g.fillEllipse(r.withSizeKeepingCentre(radius * 1.25f, radius * 1.25f));
    juce::Path tick;
    tick.addRoundedRectangle(-1.25f, -radius * 0.62f, 2.5f, radius * 0.38f, 1.f);
    g.setColour(pal_.text);
    g.fillPath(tick, juce::AffineTransform::rotation(ang).translated(c));
}

// ---- controls --------------------------------------------------------------------------------------------------

ParamControl::ParamControl(MaxPluginBase& p, int index, juce::Colour accent, const MaxPalette& pal) {
    accent = pal.readable(accent, pal.card, 2.f);
    const auto& sp = p.spec().params[size_t(index)];
    auto* param = p.param(index);
    label_.setText(utf8(sp.label).toUpperCase(), juce::dontSendNotification);
    label_.setJustificationType(juce::Justification::centred);
    label_.setFont(pal.font(11.f, true));
    label_.setColour(juce::Label::textColourId, pal.text.interpolatedWith(pal.bg, 0.25f));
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
        knob_->setColour(juce::Slider::textBoxTextColourId, pal.text);
        knob_->setTextBoxStyle(juce::Slider::TextBoxBelow, false, kW - 6, 16);
        knob_->setPopupDisplayEnabled(false, false, nullptr);
        addAndMakeVisible(*knob_);
        ka_ = std::make_unique<juce::SliderParameterAttachment>(*param, *knob_);
        knob_->setDoubleClickReturnValue(true, double(sp.init));
        knob_->textFromValueFunction = [param](double v) { return param->getText(param->convertTo0to1(float(v)), 12); };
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

GroupCard::GroupCard(MaxPluginBase& p, const syn::Group& g, juce::Colour accent, const MaxPalette& pal)
    : title_(utf8(g.label).toUpperCase()), accent_(accent), pal_(pal) {
    for (int i : g.params)
        if (i >= 0 && i < int(p.spec().params.size())) {
            controls_.push_back(std::make_unique<ParamControl>(p, i, accent_, pal));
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
    g.setColour(pal_.card);
    g.fillRoundedRectangle(r, pal_.radius);
    if (pal_.radius <= 0.f) {  // square-cornered themes (pixel / LCD looks) get an outline instead of soft corners
        g.setColour(pal_.line);
        g.drawRect(r, 1.f);
    }
    g.setColour(accent_);
    g.fillRoundedRectangle(r.removeFromTop(4).reduced(pal_.radius > 0.f ? 8.f : 0.f, 0), juce::jmin(2.f, pal_.radius));
    g.setFont(pal_.font(13.f, true));
    g.setColour(pal_.readable(accent_, pal_.card));
    g.drawText(title_, getLocalBounds().reduced(12, 6).removeFromTop(20), juce::Justification::centredLeft);
}

void GroupCard::resized() {
    const int cols = juce::jmax(1, (getWidth() - 16) / ParamControl::kW);
    for (int i = 0; i < count(); ++i)
        controls_[size_t(i)]->setBounds(8 + (i % cols) * ParamControl::kW, 30 + (i / cols) * ParamControl::kH, ParamControl::kW,
                                        ParamControl::kH);
}

GroupsView::GroupsView(MaxPluginBase& p, const MaxPalette& pal) {
    int n = 0;
    for (const auto& g : p.spec().groups)
        if (!g.params.empty()) {
            cards_.push_back(std::make_unique<GroupCard>(p, g, pal.groupColour(g.accent, n++), pal));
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

MaxEngineEditor::MaxEngineEditor(MaxPluginBase& p) : AudioProcessorEditor(p), proc_(p) {
    setLookAndFeel(&look_);
    addAndMakeVisible(themeBtn_);
    themeBtn_.setTooltip("Theme: shared by every MAX plugin, MAX Tracker and MaxSample on this computer");
    themeBtn_.onClick = [this] { showThemeMenu(); };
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

    outA_ = std::make_unique<juce::SliderParameterAttachment>(*proc_.outputGain(), out_);
    out_.setDoubleClickReturnValue(true, 0.0);
    out_.setTooltip("Output gain (dB)");
    addAndMakeVisible(out_);
    outLabel_.setText("OUT", juce::dontSendNotification);
    outLabel_.setFont(juce::FontOptions(11.f, juce::Font::bold));
    addAndMakeVisible(outLabel_);

    view_.setScrollBarsShown(true, false);
    addAndMakeVisible(view_);
    themeStamp_ = maxthemes::sharedThemeStamp();
    setTheme(maxthemes::sharedThemeId(kDefaultTheme), false);
    refreshPresetBox();
    setResizable(true, true);
    setResizeLimits(560, 360, 2400, 1800);
    setSize(980, 640);
    startTimerHz(10);
}

MaxEngineEditor::~MaxEngineEditor() { setLookAndFeel(nullptr); }

void MaxEngineEditor::refreshPresetBox() {
    presets_.clear(juce::dontSendNotification);
    const auto& b = proc_.bank();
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

void MaxEngineEditor::setTheme(const juce::String& id, bool share) {
    themeId_ = id;
    if (share) {
        maxthemes::setSharedThemeId(id);
        themeStamp_ = maxthemes::sharedThemeStamp();
    }
    look_.apply(MaxPalette::from(id));
    const auto& pal = look_.palette();
    out_.setColour(juce::Slider::rotarySliderFillColourId, pal.text);
    outLabel_.setColour(juce::Label::textColourId, pal.dim);
    outLabel_.setFont(pal.font(11.f, true));
    sampleName_.setColour(juce::Label::textColourId, pal.dim);
    const int scroll = view_.getViewPositionY();
    view_.setViewedComponent(nullptr, false);
    groups_ = std::make_unique<GroupsView>(proc_, pal);
    view_.setViewedComponent(groups_.get(), false);
    resized();
    view_.setViewPosition(0, scroll);
    sendLookAndFeelChange();
    repaint();
}

void MaxEngineEditor::showThemeMenu() {
    auto m = maxthemes::themeMenu(themeId_, 1);
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&themeBtn_), [safe = juce::Component::SafePointer<MaxEngineEditor>(this)](int r) {
        if (safe != nullptr && r > 0 && r <= maxthemes::kNumThemes) safe->setTheme(maxthemes::kThemes[r - 1].id, true);
    });
}

void MaxEngineEditor::timerCallback() {
    if (++themeTick_ >= 10) {  // once a second: follow a theme picked in another MAX window
        themeTick_ = 0;
        const auto stamp = maxthemes::sharedThemeStamp();
        if (stamp != themeStamp_) {
            themeStamp_ = stamp;
            const auto id = maxthemes::sharedThemeId(kDefaultTheme);
            if (id != themeId_) setTheme(id, false);
        }
    }
    if (proc_.getCurrentProgram() != seenProgram_ || proc_.programChanged.load() != 0) {
        proc_.programChanged.store(0);
        seenProgram_ = proc_.getCurrentProgram();
        presets_.setText(juce::String(seenProgram_ + 1) + "  " + proc_.getProgramName(seenProgram_), juce::dontSendNotification);
        if (proc_.isSpecDrive()) sampleName_.setText(proc_.specSampleName(), juce::dontSendNotification);
    }
}

void MaxEngineEditor::paint(juce::Graphics& g) {
    const auto& pal = look_.palette();
    g.fillAll(pal.bg);
    auto head = getLocalBounds().removeFromTop(52);
    g.setColour(pal.head);
    g.fillRect(head);
    g.setColour(pal.line);
    g.fillRect(head.removeFromBottom(1));
    g.setColour(pal.accent);
    g.setFont(pal.font(20.f, true));
    g.drawText("MAX", head.reduced(14, 0).removeFromLeft(54), juce::Justification::centredLeft);
    g.setColour(juce::Colour(maxthemes::contrast(pal.theme->hdrFg, pal.theme->hdrBg) >= 3.f ? pal.theme->hdrFg : pal.text.getARGB()));
    g.drawText(engineTitle(proc_.spec().label), head.reduced(14, 0).withTrimmedLeft(54).removeFromLeft(240), juce::Justification::centredLeft);
}

void MaxEngineEditor::paintOverChildren(juce::Graphics& g) {
    const auto* t = look_.palette().theme;
    if (t == nullptr || t->scan <= 0.f) return;  // CRT / LCD themes: faint scanlines like the tracker's
    g.setColour(juce::Colours::black.withAlpha(juce::jmin(0.35f, t->scan)));
    for (int y = 0; y < getHeight(); y += 3) g.fillRect(0, y, getWidth(), 1);
}

void MaxEngineEditor::resized() {
    auto r = getLocalBounds();
    auto head = r.removeFromTop(52).reduced(10, 10);
    head.removeFromLeft(54 + juce::jmin(240, juce::GlyphArrangement::getStringWidthInt(look_.palette().font(20.f, true),
                                                                                       engineTitle(proc_.spec().label)) + 24));
    themeBtn_.setBounds(head.removeFromRight(70));
    head.removeFromRight(8);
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
    if (groups_) groups_->layout(r.getWidth() - view_.getScrollBarThickness());
}
