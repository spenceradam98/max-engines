// JUCE helpers for the shared MAX themes: the theme every MAX app and plugin is using (one small file per computer),
// the THEME menu (one submenu per page) and the theme's font.
//
// The choice lives in  macOS: ~/Library/Application Support/MAX/theme.json
//                      Windows: %APPDATA%\MAX\theme.json      Linux: ~/.config/MAX/theme.json
// as {"theme": "<id>"}. Pick a theme in any MAX plugin (or in MaxSample) and every open MAX window follows it.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

#include "MaxThemes.h"

namespace maxthemes {

inline juce::File sharedThemeFile() {
    auto dir = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory);
#if JUCE_MAC
    dir = dir.getChildFile("Application Support");
#endif
    return dir.getChildFile("MAX").getChildFile("theme.json");
}

/// The shared theme id, or `fallback` when none has been chosen yet.
inline juce::String sharedThemeId(const juce::String& fallback) {
    const auto f = sharedThemeFile();
    if (!f.existsAsFile()) return fallback;
    const auto id = juce::JSON::parse(f).getProperty("theme", {}).toString();
    return indexOf(id.toRawUTF8()) >= 0 ? id : fallback;
}

inline void setSharedThemeId(const juce::String& id) {
    const auto f = sharedThemeFile();
    f.getParentDirectory().createDirectory();
    auto* o = new juce::DynamicObject();
    o->setProperty("theme", id);
    f.replaceWithText(juce::JSON::toString(juce::var(o)));
}

/// Last-modified time of the shared file, to notice another window changing it.
inline juce::Time sharedThemeStamp() { return sharedThemeFile().getLastModificationTime(); }

/// A menu with one submenu per page; item ids are firstId + theme index. The current theme is ticked.
inline juce::PopupMenu themeMenu(const juce::String& currentId, int firstId = 1) {
    juce::PopupMenu m;
    for (int p = 1; p <= kNumPages; ++p) {
        juce::PopupMenu sub;
        bool tickedHere = false;
        for (int i = 0; i < kNumThemes; ++i)
            if (kThemes[i].page == p) {
                const bool on = currentId == kThemes[i].id;
                tickedHere = tickedHere || on;
                sub.addItem(firstId + i, juce::String(juce::CharPointer_UTF8(kThemes[i].name)), true, on);
            }
        m.addSubMenu(pageName(p), sub, true, nullptr, tickedHere);
    }
    return m;
}

/// The theme's font if one of its families is installed, else the system UI font (or monospace for mono themes).
inline juce::Font themeFont(const Theme& t, float size, bool bold = false) {
    static const juce::StringArray installed = juce::Font::findAllTypefaceNames();
    int style = (bold || t.weight >= 700 ? juce::Font::bold : juce::Font::plain) | (t.italic ? juce::Font::italic : 0);
    for (auto& fam : juce::StringArray::fromTokens(juce::String(t.font), ",", ""))
        if (installed.contains(fam.trim(), true)) return juce::Font(juce::FontOptions(fam.trim(), size, style));
    if (t.mono) return juce::Font(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), size, style));
    return juce::Font(juce::FontOptions(size, style));
}

}  // namespace maxthemes
