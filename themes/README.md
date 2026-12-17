# MAX themes: one theme library for every MAX app, plugin and script

103 themes, the same list everywhere:

| Pages | Themes | From |
|---|---|---|
| 1-2 | 24 | MAX Tracker's own themes |
| 3-5 | 36 | Tracker Mini v4 themes (as ported into MAX Tracker) |
| 6 | 3 | MaxSample CRT Phosphor, MAX Engines Slate, MAX Tracker VST Dark |
| 7-10 | 40 | The VSTs project's ReaPack themes (Control Hub, Sample Browser, Automation Lab, MAX49 Bridge share one set) |

## Files
| File | For |
|---|---|
| `max-themes.json` | Everything. Each theme has an `id`, `name`, `page`, `source`, every colour resolved (`bg`, `panel`, `line`, `deep`, `accent`, `accent2`, button / header / status / piano-key / fader colours, 4 `pads`, 3 `leds`), `radius`, `bevel`, `scan`, the font (`font` CSS stack, `fontFamilies`, `mono`, `weight`, `italic`) and a `hub` block: the same theme in the ReaPack scripts' format. The `fields` object says what each colour is for. Read this one from new code, the Polyend firmware tools included. |
| `MaxThemes.h` + `MaxThemes.inc` | C++ (no JUCE): `maxthemes::kThemes[]`, `indexOf(id)`, `pageName(page)`, `mix`, `contrast`, `textOn`. |
| `MaxThemeJuce.h` | JUCE: the shared theme file, the THEME menu (a submenu per page), the theme's font. |
| `reapack/MAX_themes.lua` | The 63 MAX themes in the Control Hub / Sample Browser format with every shade filled in, for the ReaPack scripts to append to their own list. Each carries `max_id`. |
| `extra-themes.json` | Source: themes that are not in MAX Tracker's `theme.js` (page 6). |
| `reapack-hub-themes.json` | Source: the 40 ReaPack themes, read from `ControlHub/ControlHub_themes.lua` with every shade worked out. |

## The theme follows you
The chosen theme is one small file per computer:

- macOS: `~/Library/Application Support/MAX/theme.json`
- Windows: `%APPDATA%\MAX\theme.json`
- Linux: `~/.config/MAX/theme.json`

It holds `{"theme": "<id>"}`. Picking a theme from the THEME button in any MAX Engines plugin writes it, and every
open MAX plugin window switches within a second. Apps and scripts that read the same file follow along.

## How the ReaPack themes map onto MAX colours
The case (`body`) is the window, the LCD (`lcd`, `lcd_text`) is the wells and the status bar, the keys (`key`,
`key_text`, `key_lo`) are the buttons, the LCD selection (`lcd_sel`) is the "on" button colour, `accent` stays the
accent and `lcd_text` becomes the second accent. They get raised (bevelled) buttons and 3 px corners.
The other way round (`hub` block), a MAX theme's background is the case, its `deep` colour is the screen, its
accent is the screen text and its buttons are the keys.

## Regenerating
```
node tools/gen_themes.mjs <max-tracker>/src/lib/theme.js
```
To add a theme that isn't in MAX Tracker, add it to `extra-themes.json` (only `id`, `name`, `bg`, `accent`,
`accent2` are needed; the rest is worked out the way the tracker's custom background does). To refresh the
ReaPack themes, re-export `reapack-hub-themes.json` from `ControlHub_themes.lua`.
