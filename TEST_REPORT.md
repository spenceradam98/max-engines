# Test report (Linux x86_64 VST3 build)

Every plugin loaded through JUCE 8.0.4's VST3 hosting (tools/host_check.cpp); every preset played for 2 s (4-note chord at velocity 100, or a drum pattern), state saved / scrambled / restored.

**36 of 36 plugins pass. 5,257 presets: 0 silent, 0 NaN, every plugin's state restores exactly. Median preset loudness after the engine trims: -16.0 dB RMS on every plugin.**

| Plugin | Presets | Parameters | Silent | NaN | Peaks over 0 dBFS* | Median RMS |
|---|---|---|---|---|---|---|
| MAX DX7 | 54 | 157 | 0 | 0 | 40 | -16.0 dB |
| MAX ETHERIC DRIFT | 100 | 52 | 0 | 0 | 0 | -16.0 dB |
| MAX FEEDBACK ECHO | 100 | 51 | 0 | 0 | 0 | -16.0 dB |
| MAX FIZMO-90 | 250 | 71 | 0 | 0 | 0 | -16.0 dB |
| MAX FRACTAL CASCADE | 100 | 50 | 0 | 0 | 0 | -16.0 dB |
| MAX HARMONIC WEAVER | 100 | 52 | 0 | 0 | 0 | -16.0 dB |
| MAX JP-8000 | 96 | 37 | 0 | 0 | 36 | -16.0 dB |
| MAX JUNO-106 | 245 | 32 | 0 | 0 | 102 | -16.0 dB |
| MAX MARBLE PHYSICS | 100 | 51 | 0 | 0 | 57 | -16.0 dB |
| MAX SYNTH | 158 | 70 | 0 | 0 | 92 | -16.0 dB |
| MAX MC-303 DRUMS | 48 | 40 | 0 | 0 | 0 | -16.0 dB |
| MAX MICROKORG | 250 | 61 | 0 | 0 | 40 | -16.0 dB |
| MAX MONOLOGUE | 250 | 38 | 0 | 0 | 102 | -16.0 dB |
| MAX NEURAL DECAY | 100 | 50 | 0 | 0 | 0 | -16.0 dB |
| MAX PARTICLE SWARM | 100 | 51 | 0 | 0 | 0 | -16.0 dB |
| MAX PHASE DIST | 279 | 62 | 0 | 0 | 0 | -16.0 dB |
| MAX PROPHECY | 80 | 57 | 0 | 0 | 8 | -16.0 dB |
| MAX PROTEUS | 98 | 52 | 0 | 0 | 37 | -16.0 dB |
| MAX PS2 ENGINE | 250 | 58 | 0 | 0 | 0 | -16.0 dB |
| MAX QUANTUM OSC | 100 | 51 | 0 | 0 | 0 | -16.0 dB |
| MAX RD-9 | 64 | 67 | 0 | 0 | 0 | -16.0 dB |
| MAX RESONANT MODAL | 100 | 52 | 0 | 0 | 1 | -16.0 dB |
| MAX RESON-X | 250 | 58 | 0 | 0 | 221 | -16.0 dB |
| MAX RETRO | 104 | 32 | 0 | 0 | 9 | -16.0 dB |
| MAX RING SHIFT | 100 | 51 | 0 | 0 | 0 | -16.0 dB |
| MAX SPEC-DRIVE | 250 | 65 | 0 | 0 | 0 | -16.0 dB |
| MAX STOCHASTIC MORPH | 100 | 50 | 0 | 0 | 0 | -16.0 dB |
| MAX STRINGS | 269 | 54 | 0 | 0 | 251 | -16.0 dB |
| MAX SUB BASS | 100 | 25 | 0 | 0 | 2 | -16.0 dB |
| MAX TD-3 | 250 | 24 | 0 | 0 | 0 | -16.0 dB |
| MAX TR-808 | 48 | 48 | 0 | 0 | 0 | -16.0 dB |
| MAX TR-8 | 48 | 57 | 0 | 0 | 0 | -16.0 dB |
| MAX VOCAL | 264 | 60 | 0 | 0 | 12 | -16.0 dB |
| MAX VOCODER | 82 | 21 | 0 | 0 | 0 | -16.0 dB |
| MAX VOWEL MORPH | 100 | 52 | 0 | 0 | 23 | -16.0 dB |
| MAX WAVETABLE | 270 | 60 | 0 | 0 | 4 | -16.0 dB |

\* Presets whose 4-note chord at velocity 100 peaks above 0 dBFS (float output, so nothing is clipped inside the plugin; turn OUT down for big chords on those engines).

Parameters include the plugin's OUTPUT GAIN and the host's bypass / program parameters. Measured, not listened to. Not tested here: the macOS and Windows builds (built by GitHub Actions) and real DAWs.

## Effects (v1.1)

Each FX preset played on a kick / hat / saw-chord loop for 1.2 s plus 0.8 s of tail. **19 of 19 pass: 297 presets, 0 silent, 0 NaN, state restores exactly.**

| Plugin | Presets | Parameters | Silent | NaN | Peaks over 0 dBFS | Median RMS |
|---|---|---|---|---|---|---|
| MAX ANALOG DRIVE | 16 | 10 | 0 | 0 | 1 | -13.6 dB |
| MAX BBD CHORUS | 19 | 13 | 0 | 0 | 2 | -16.6 dB |
| MAX DUB FX | 24 | 25 | 0 | 0 | 18 | -10.6 dB |
| MAX EVH WAH | 12 | 11 | 0 | 0 | 0 | -19.3 dB |
| MAX FILTER | 32 | 14 | 0 | 0 | 1 | -21.3 dB |
| MAX GRANULAR TIME | 12 | 13 | 0 | 0 | 0 | -21.9 dB |
| MAX JUNO-60 CHORUS | 16 | 11 | 0 | 0 | 3 | -16.1 dB |
| MAX MASTER FX | 22 | 16 | 0 | 0 | 0 | -15.5 dB |
| MAX MF-105M MuRF | 12 | 19 | 0 | 0 | 1 | -24.1 dB |
| MAX MICROCOSM | 12 | 15 | 0 | 0 | 0 | -17.1 dB |
| MAX PHASE ENTANGLE | 12 | 11 | 0 | 0 | 0 | -19.6 dB |
| MAX RESONANCE CHAOS | 12 | 11 | 0 | 0 | 0 | -18.0 dB |
| MAX SNAP-COMP | 12 | 17 | 0 | 0 | 0 | -16.9 dB |
| MAX SPACE ECHO | 20 | 14 | 0 | 0 | 6 | -14.3 dB |
| MAX SPECTRAL ECHO | 12 | 11 | 0 | 0 | 0 | -19.5 dB |
| MAX STAGE-IR | 12 | 10 | 0 | 0 | 6 | -12.7 dB |
| MAX STUTTER-GRID | 12 | 15 | 0 | 0 | 0 | -17.2 dB |
| MAX TAPE SATURATION | 14 | 12 | 0 | 0 | 4 | -9.9 dB |
| MAX TRACK FX | 14 | 10 | 0 | 0 | 5 | -15.5 dB |

The test input itself is about -15.5 dB RMS (TRACK FX and MASTER FX at their defaults pass it at that level).
