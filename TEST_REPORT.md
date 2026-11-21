# Test report (Linux x86_64 VST3 build, 2026-11-21)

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
