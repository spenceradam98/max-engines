cmake_minimum_required(VERSION 3.22)  # JUCE 8 needs 3.22

# MAX Engines: every MAX Tracker / MaxSample synth engine as its own VST3 (and AU on macOS) instrument.
#
#   cmake -B build -DCMAKE_BUILD_TYPE=Release            # fetches JUCE 8 on first configure
#   cmake --build build --config Release -j               # all 36 plugins
#   cmake --build build --target MAX_JUNO106_VST3         # just one
#
# Options:
#   -DMAX_ENGINES="juno106;td3"   build only these engine kinds (default: all)
#   -DMAX_COPY_PLUGINS=ON         install each plugin into the system plugin folder after it builds
#   -DMAX_UNIVERSAL=ON            macOS: one binary for Intel + Apple Silicon
#   -DJUCE_DIR=/path/to/JUCE      use a local JUCE checkout instead of fetching one

if(APPLE OR CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
  set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS version")
  option(MAX_UNIVERSAL "Build a universal (x86_64 + arm64) binary" OFF)
  if(MAX_UNIVERSAL AND NOT CMAKE_OSX_ARCHITECTURES)
    set(CMAKE_OSX_ARCHITECTURES "x86_64;arm64" CACHE STRING "" FORCE)
  endif()
endif()

project(MaxEngines VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()
if(MSVC)
  add_compile_options(/bigobj /utf-8)
endif()

option(MAX_COPY_PLUGINS "Copy the plugins into the system plugin folders after building" OFF)
option(MAX_BUILD_PLUGINS "Build the plugins (OFF = only the engine core and the test tools)" ON)

# ---- the engines: MaxSample 0.8.1's portable core (the line-for-line C++ port of MAX Tracker's engines) + TR-808 ----
set(MAX_CORE_SOURCES
  core/src/audio_buffer.cpp core/src/wav_io.cpp core/src/fft.cpp core/src/dsp.cpp core/src/onset.cpp
  core/src/features.cpp core/src/categorizer.cpp core/src/fingerprint.cpp core/src/crawler.cpp
  core/src/slicer.cpp core/src/bridge.cpp core/src/kit.cpp core/src/print_engine.cpp core/src/zip.cpp
  core/src/maxkit.cpp core/src/es2.cpp core/src/library.cpp core/src/sort_files.cpp core/src/autosampler.cpp core/src/midi.cpp
  core/src/vox.cpp core/src/music.cpp core/src/speech.cpp
  core/src/fx_spec.cpp core/src/fx_dsp.cpp core/src/fx_pedal.cpp core/src/hwsync.cpp core/src/dj.cpp
  core/src/synth_spec.cpp core/src/synth_dsp.cpp core/src/synth_va.cpp core/src/synth_analog.cpp core/src/synth_proteus.cpp
  core/src/synth_dx7.cpp core/src/synth_xsynth.cpp core/src/synth_nova.cpp core/src/synth_xcore.cpp core/src/synth_vocoder.cpp
  core/src/synth_ps2.cpp core/src/synth_rd9.cpp core/src/synth_mc303.cpp core/src/synth_808.cpp
  core/src/synth_data.cpp core/src/rack.cpp core/src/rhythm.cpp)
add_library(max_core STATIC ${MAX_CORE_SOURCES})
target_include_directories(max_core PUBLIC core/include third_party)
if(MSVC)
  target_compile_definitions(max_core PUBLIC _USE_MATH_DEFINES NOMINMAX)  # M_PI; no min/max macros from windows.h
else()
  target_compile_options(max_core PRIVATE -Wno-sign-compare)
endif()
find_package(Threads REQUIRED)
target_link_libraries(max_core PUBLIC Threads::Threads)

# build tool (no JUCE): dumps every engine's parameters and factory presets for tools/gen_presets.py
add_executable(max_dump_specs tools/dump_specs.cpp)
target_link_libraries(max_dump_specs PRIVATE max_core)

if(NOT MAX_BUILD_PLUGINS)
  return()
endif()

# ---- JUCE ----
if(JUCE_DIR)
  add_subdirectory(${JUCE_DIR} juce)
else()
  include(FetchContent)
  FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 8.0.4 GIT_SHALLOW TRUE)
  FetchContent_MakeAvailable(JUCE)
endif()

set(MAX_FORMATS VST3)
if(APPLE)
  list(APPEND MAX_FORMATS AU)
endif()

# kind | plugin name | 4-char plugin code | VST3 category
set(MAX_ENGINE_TABLE
  "maxsynth|MAX SYNTH|Mx01|Synth"        "jp8000|JP-8000|Mx02|Synth"            "vocoder|VOCODER|Mx03|Synth"
  "subbass|SUB BASS|Mx04|Synth"          "retro|RETRO|Mx05|Synth"               "ps2|PS2 ENGINE|Mx06|Synth"
  "dx7|DX7|Mx07|Synth"                   "prophecy|PROPHECY|Mx08|Synth"         "rd9|RD-9|Mx09|Drum"
  "proteus|PROTEUS|Mx10|Synth"           "monologue|MONOLOGUE|Mx11|Synth"       "td3|TD-3|Mx12|Synth"
  "microkorg|MICROKORG|Mx13|Synth"       "pd|PHASE DIST|Mx14|Synth"             "wavetable|WAVETABLE|Mx15|Synth"
  "strings|STRINGS|Mx16|Synth"           "vocal|VOCAL|Mx17|Synth"               "weaver|HARMONIC WEAVER|Mx18|Synth"
  "fbecho|FEEDBACK ECHO|Mx19|Synth"      "modal|RESONANT MODAL|Mx20|Synth"      "stoch|STOCHASTIC MORPH|Mx21|Synth"
  "ringshift|RING SHIFT|Mx22|Synth"      "swarm|PARTICLE SWARM|Mx23|Synth"      "quantum|QUANTUM OSC|Mx24|Synth"
  "vowel|VOWEL MORPH|Mx25|Synth"         "marble|MARBLE PHYSICS|Mx26|Synth"     "fractal|FRACTAL CASCADE|Mx27|Synth"
  "etheric|ETHERIC DRIFT|Mx28|Synth"     "neural|NEURAL DECAY|Mx29|Synth"       "juno106|JUNO-106|Mx30|Synth"
  "tr8|TR-8|Mx31|Drum"                   "resonx|RESON-X|Mx32|Synth"            "specdrive|SPEC-DRIVE|Mx33|Synth"
  "fizmo|FIZMO-90|Mx34|Synth"            "mc303|MC-303 DRUMS|Mx35|Drum"         "tr808|TR-808|Mx36|Drum")

set(MAX_ENGINES "" CACHE STRING "Engine kinds to build (empty = all)")

foreach(row IN LISTS MAX_ENGINE_TABLE)
  string(REPLACE "|" ";" f "${row}")
  list(GET f 0 kind)
  list(GET f 1 label)
  list(GET f 2 code)
  list(GET f 3 cat)
  if(MAX_ENGINES AND NOT kind IN_LIST MAX_ENGINES)
    continue()
  endif()
  string(MAKE_C_IDENTIFIER "${label}" ident)
  string(REPLACE "_" "" ident "${ident}")
  set(target "MAX_${ident}")
  if(cat STREQUAL "Drum")
    set(vst3cat Instrument Drum)
  else()
    set(vst3cat Instrument Synth)
  endif()
  if(label MATCHES "^MAX ")
    set(product "${label}")
  else()
    set(product "MAX ${label}")
  endif()
  juce_add_plugin(${target}
    PRODUCT_NAME "${product}"
    VERSION ${PROJECT_VERSION}
    COMPANY_NAME "MAX Audio"
    COMPANY_WEBSITE ""
    BUNDLE_ID "com.maxaudio.engine.${kind}"
    PLUGIN_MANUFACTURER_CODE MaxA
    PLUGIN_CODE ${code}
    FORMATS ${MAX_FORMATS}
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    VST3_CATEGORIES ${vst3cat}
    AU_MAIN_TYPE kAudioUnitType_MusicDevice
    COPY_PLUGIN_AFTER_BUILD ${MAX_COPY_PLUGINS})
  target_sources(${target} PRIVATE plugin/PluginProcessor.cpp plugin/PluginEditor.cpp plugin/Presets.cpp)
  target_include_directories(${target} PRIVATE plugin presets)
  target_compile_definitions(${target} PRIVATE
    MAX_ENGINE_KIND="${kind}" MAX_PRESETS_INC="${kind}.inc"
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0 JUCE_DISPLAY_SPLASH_SCREEN=0
    JUCE_USE_FLAC=1 JUCE_USE_OGGVORBIS=1 JUCE_USE_MP3AUDIOFORMAT=0)
  target_link_libraries(${target} PRIVATE max_core juce::juce_audio_utils juce::juce_audio_formats
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
  list(APPEND MAX_PLUGIN_TARGETS ${target}_All)
endforeach()

add_custom_target(max_all_plugins DEPENDS ${MAX_PLUGIN_TARGETS})
