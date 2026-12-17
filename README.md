# MAX Engines: the MAX Tracker synth engines and FX as VST3 / AU plugins

All 36 engines from MAX Tracker / Tracker Mini MAX firmware v10, each as its own instrument plugin, with every v10
preset (5,257 in all), and all 19 MAX FX units as effect plugins (297 presets). The DSP is MaxSample 0.8.1's C++ engine core (the line-for-line port of the tracker's engines,
verified sample for sample against the tracker), plus the firmware-only TR-808.

![MAX JUNO-106](docs/juno106.png)

| Plugin | Kind | Presets | Parameters |
|---|---|---|---|
| MAX SYNTH | `maxsynth` | 158 | 67 |
| MAX JP-8000 | `jp8000` | 96 | 34 |
| MAX VOCODER | `vocoder` | 82 | 18 |
| MAX SUB BASS | `subbass` | 100 | 22 |
| MAX RETRO | `retro` | 104 | 29 |
| MAX PS2 ENGINE | `ps2` | 250 | 55 |
| MAX DX7 | `dx7` | 54 | 154 |
| MAX PROPHECY | `prophecy` | 80 | 54 |
| MAX RD-9 | `rd9` | 64 | 64 |
| MAX PROTEUS | `proteus` | 98 | 49 |
| MAX MONOLOGUE | `monologue` | 250 | 35 |
| MAX TD-3 | `td3` | 250 | 21 |
| MAX MICROKORG | `microkorg` | 250 | 58 |
| MAX PHASE DIST | `pd` | 279 | 59 |
| MAX WAVETABLE | `wavetable` | 270 | 57 |
| MAX STRINGS | `strings` | 269 | 51 |
| MAX VOCAL | `vocal` | 264 | 57 |
| MAX HARMONIC WEAVER | `weaver` | 100 | 49 |
| MAX FEEDBACK ECHO | `fbecho` | 100 | 48 |
| MAX RESONANT MODAL | `modal` | 100 | 49 |
| MAX STOCHASTIC MORPH | `stoch` | 100 | 47 |
| MAX RING SHIFT | `ringshift` | 100 | 48 |
| MAX PARTICLE SWARM | `swarm` | 100 | 48 |
| MAX QUANTUM OSC | `quantum` | 100 | 48 |
| MAX VOWEL MORPH | `vowel` | 100 | 49 |
| MAX MARBLE PHYSICS | `marble` | 100 | 48 |
| MAX FRACTAL CASCADE | `fractal` | 100 | 47 |
| MAX ETHERIC DRIFT | `etheric` | 100 | 49 |
| MAX NEURAL DECAY | `neural` | 100 | 47 |
| MAX JUNO-106 | `juno106` | 245 | 29 |
| MAX TR-8 | `tr8` | 48 | 54 |
| MAX RESON-X | `resonx` | 250 | 55 |
| MAX SPEC-DRIVE | `specdrive` | 250 | 62 |
| MAX FIZMO-90 | `fizmo` | 250 | 68 |
| MAX MC-303 DRUMS | `mc303` | 48 | 37 |
| MAX TR-808 | `tr808` | 48 | 45 |

### Effects
| Plugin | Presets | Parameters |
|---|---|---|
| MAX FILTER | 32 | 11 |
| MAX ANALOG DRIVE | 16 | 7 |
| MAX TAPE SATURATION | 14 | 9 |
| MAX JUNO-60 CHORUS | 16 | 8 |
| MAX BBD CHORUS | 19 | 10 |
| MAX SPACE ECHO | 20 | 11 |
| MAX SPECTRAL ECHO | 12 | 8 |
| MAX GRANULAR TIME | 12 | 10 |
| MAX RESONANCE CHAOS | 12 | 8 |
| MAX PHASE ENTANGLE | 12 | 8 |
| MAX MF-105M MuRF | 12 | 16 |
| MAX EVH WAH | 12 | 8 |
| MAX MICROCOSM | 12 | 12 |
| MAX STAGE-IR | 12 | 7 |
| MAX STUTTER-GRID | 12 | 12 |
| MAX SNAP-COMP | 12 | 14 |
| MAX TRACK FX | 14 | 7 |
| MAX DUB FX | 24 | 22 |
| MAX MASTER FX | 22 | 13 |

The 16 inserts run exactly as in a MAX Tracker / MaxSample channel strip with every other block off. TRACK FX is the
strip's drive, delay and reverb sends and tone filter; DUB FX is dub mode (tape delay locked to the host tempo, spring
reverb, sweep filter) with the send levels that feed it and a THROW switch; MASTER FX is the master bus (3-band EQ,
saturation, width, limiter). FILTER takes MIDI: a note pings its low-pass gate.

## Download / install
- **macOS 11 Big Sur or newer** (Intel + Apple Silicon): `MAX-Engines-<version>-macOS.dmg` from the GitHub release.
  Open it, right-click **Install MAX Engines.pkg** > Open. Installs VST3 + AU into `/Library/Audio/Plug-Ins`.
- **Windows 10/11 x64**: `MAX-Engines-<version>-Windows-Setup.exe`. Installs the VST3s into
  `C:\Program Files\Common Files\VST3\MAX Engines`.
- **Linux**: copy the `.vst3` folders into `~/.vst3`.

The installers are built by GitHub Actions (`.github/workflows/release.yml`) on every tag `v*`, or by hand from the
Actions tab ("Build installers" > Run workflow; the files are then under the run's Artifacts).

## In the plugin
- Every engine parameter is a host-automatable parameter, grouped like the tracker's panels.
- Presets: the host's program / preset list, or the plugin's own menu (grouped; `<` `>` step through them).
  Variations made in v10 sit in the group of the preset they came from, marked `+`.
- MIDI: notes and velocity, pitch bend (±2 semitones), mod wheel, sustain pedal, all-notes-off, and the tracker's
  reserved automation CCs (e.g. CC 74 cutoff on the engines that map it) move their knobs.
- Host tempo drives tempo-synced LFOs and delays.
- **VOCODER** has an audio input: the track's audio (voice, drums...) is the modulator; play the carrier from MIDI.
- **SPEC-DRIVE**: LOAD SAMPLE analyses any WAV / AIFF / FLAC / OGG and plays it as source A (saved with the project).
- OUT knob: output gain. Each engine also has a fixed trim so a typical preset of every plugin plays at about the same
  loudness (measured, `presets/trims.inc`).
- **THEME**: 103 themes, the same list as MAX Tracker, MaxSample and the Control Hub / Sample Browser ReaPacks
  (pages: MAX Tracker 1-2, Tracker Mini 1-3, MaxSample + VSTs, Control Hub 1-4). The choice is shared: pick one in any
  MAX plugin and every open MAX window follows it. See [`themes/`](themes/README.md).

## What changed from the device presets
v10 turned some presets' heaviest setting down to fit the Tracker Mini's CPU (voices, unison, choir size, partial
count, layers). A computer has the headroom, so the plugins use the factory value there; everything else, including
v10's re-levelling, is exactly the v10 patch.

## Build it yourself
| | |
|---|---|
| macOS 11+ | Xcode / Command Line Tools 12.4+ (13.2 recommended on Big Sur) and CMake 3.22+: `./build-macos.sh` (add `--universal` for Intel + Apple Silicon). Installs into `~/Library/Audio/Plug-Ins`. `packaging/macos/make_dmg.sh` makes the .dmg. |
| Windows | Visual Studio 2022 (Desktop C++) + CMake: `build-windows.bat`. Inno Setup 6: `ISCC packaging\windows\installer.iss` after staging (see the workflow). |
| Linux | `./build-linux.sh` (package list at the top of the script). |

One engine only: `./build-macos.sh juno106 td3` or `cmake -DMAX_ENGINES="juno106;td3"`. JUCE 8.0.4 is fetched on the
first configure (or pass `-DJUCE_DIR=`).

## Layout
- `core/`: the engines (MaxSample 0.8.1 core, unchanged apart from adding `synth_808.cpp` and registering it).
- `plugin/`: the JUCE plugins: `PluginProcessor` (instruments, compiled once per engine with `MAX_ENGINE_KIND`),
  `FxProcessor` (effects, once per FX with `MAX_FX_BLOCK`) and the shared editor.
- `themes/`: the shared MAX theme library (`max-themes.json`, C++ and ReaPack Lua forms), generated by
  `tools/gen_themes.mjs` from MAX Tracker's `theme.js` plus the MaxSample / plugin and ReaPack themes.
- `presets/`: the generated preset banks (`tools/gen_presets.py` from the firmware v10 `SD card/Patches`) and trims.
- `tools/`: `gen_presets.py`, `make_trims.py`, `dump_specs.cpp`, and the test host `host_check.cpp` (+ `hostcheck/`).
- `packaging/`: the macOS .dmg / .pkg script and the Windows Inno Setup script.

## How it was checked (Linux build)
`max_host_check` loads every plugin through JUCE's VST3 hosting, like a DAW, then plays every preset (a held 4-note
chord, or a drum pattern on the drum machines, 2 s each), checks for NaN and silence, measures loudness, and saves,
scrambles and restores the plugin state. Result: see `TEST_REPORT.md`.

Regenerate the presets: `max_dump_specs > specs.json` then
`python3 tools/gen_presets.py "<firmware-v10>/SD card/Patches" specs.json presets`.
