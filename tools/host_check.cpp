// Test host: loads MAX engine VST3s through JUCE's VST3 hosting (the way a DAW does) and checks them.
//
//   max_host_check [--json out.json] [--shots dir] [--quick] plugin.vst3 ...
//
// For every plugin: parameters and programs are listed, every program is loaded and played (a held chord on the
// synths, a drum pattern on the drum machines), the output is checked for NaN / silence / clipping and its loudness
// measured, the state is saved, scrambled and restored, and (with --shots) the editor is opened and captured.
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <algorithm>
#include <cmath>
#include <iostream>

namespace {

struct Stats {
    double peak = 0, sumSq = 0;
    long n = 0;
    bool bad = false;
    double rmsDb() const { return n ? 10 * std::log10(sumSq / double(n) + 1e-20) : -200; }
    double peakDb() const { return 20 * std::log10(peak + 1e-20); }
};

bool isDrum(const juce::String& name) {
    return name.contains("RD-9") || name.contains("TR-8") || name.contains("MC-303") || name.contains("TR-808");
}

Stats play(juce::AudioPluginInstance& p, bool drum, bool effect, double sr, int block, double seconds) {
    Stats s;
    juce::AudioBuffer<float> buf(juce::jmax(2, juce::jmax(p.getTotalNumInputChannels(), p.getTotalNumOutputChannels())), block);
    const long total = long(seconds * sr);
    const long release = long(seconds * 0.6 * sr);
    const int chord[] = {48, 55, 60, 64};
    const int kit[] = {36, 42, 38, 42, 36, 46, 38, 49};
    int hit = 0;
    for (long t = 0; t < total; t += block) {
        juce::MidiBuffer m;
        if (drum) {
            const long step = long(0.125 * sr);
            for (long k = (t + step - 1) / step * step; k < t + block; k += step) {
                const int note = kit[hit++ % 8];
                m.addEvent(juce::MidiMessage::noteOn(10, note, juce::uint8(hit % 4 == 1 ? 120 : 96)), int(k - t));
                m.addEvent(juce::MidiMessage::noteOff(10, note), juce::jmin(block - 1, int(k - t) + 64));
            }
        } else {
            if (t == 0)
                for (int n : chord) m.addEvent(juce::MidiMessage::noteOn(1, n, juce::uint8(100)), 0);
            if (t <= release && release < t + block)
                for (int n : chord) m.addEvent(juce::MidiMessage::noteOff(1, n), int(release - t));
        }
        buf.clear();
        if (effect) {
            // an effect's input: a kick-and-hat loop over a saw chord for the first 60 %, then silence for the tail
            for (int i = 0; i < block; ++i) {
                const long n = t + i;
                if (n >= release) break;
                const double ph = double(n) / sr, beat = std::fmod(ph, 0.5);
                double x = 0;
                for (double f : {110.0, 164.8, 220.0}) x += 0.12 * (std::fmod(ph * f, 1.0) * 2 - 1);
                x += 0.6 * std::sin(6.283 * 55 * beat) * std::exp(-beat * 18);
                x += 0.15 * (((n * 1103515245 + 12345) >> 16 & 1023) / 512.0 - 1) * std::exp(-std::fmod(ph + 0.25, 0.5) * 60);
                for (int c = 0; c < p.getTotalNumInputChannels(); ++c) buf.setSample(c, i, float(x));
            }
        } else if (p.getTotalNumInputChannels() > 0)
            // the vocoder's modulator: a buzzy vowel-ish test signal on the input
            for (int i = 0; i < block; ++i) {
                const double ph = double(t + i) / sr;
                const float x = float(0.3 * (std::fmod(ph * 110, 1.0) * 2 - 1) * (0.6 + 0.4 * std::sin(ph * 6.28 * 3)));
                for (int c = 0; c < p.getTotalNumInputChannels(); ++c) buf.setSample(c, i, x);
            }
        p.processBlock(buf, m);
        for (int c = 0; c < juce::jmin(2, p.getTotalNumOutputChannels()); ++c) {
            const float* d = buf.getReadPointer(c);
            for (int i = 0; i < block; ++i) {
                if (!std::isfinite(d[i])) { s.bad = true; continue; }
                s.peak = std::max(s.peak, double(std::abs(d[i])));
                s.sumSq += double(d[i]) * d[i];
                ++s.n;
            }
        }
    }
    return s;
}

}  // namespace

int main(int argc, char** argv) {
    juce::ScopedJuceInitialiser_GUI gui;
    juce::String jsonOut, shots;
    bool quick = false;
    juce::StringArray paths;
    for (int i = 1; i < argc; ++i) {
        const juce::String a(argv[i]);
        if (a == "--json" && i + 1 < argc) jsonOut = argv[++i];
        else if (a == "--shots" && i + 1 < argc) shots = argv[++i];
        else if (a == "--quick") quick = true;
        else paths.add(a);
    }
    juce::AudioPluginFormatManager fm;
    fm.addFormat(new juce::VST3PluginFormat());
    auto* fmt = fm.getFormat(0);
    const double sr = 48000;
    const int block = 512;
    juce::var report;
    int failures = 0;

    for (const auto& path : paths) {
        juce::OwnedArray<juce::PluginDescription> descs;
        fmt->findAllTypesForFile(descs, path);
        if (descs.isEmpty()) { std::cout << "FAIL load " << path << "\n"; ++failures; continue; }
        juce::String err;
        auto inst = fm.createPluginInstance(*descs[0], sr, block, err);
        if (!inst) { std::cout << "FAIL instantiate " << path << ": " << err << "\n"; ++failures; continue; }
        const auto name = inst->getName();
        const bool drum = isDrum(name);
        const bool effect = !descs[0]->isInstrument;
        inst->enableAllBuses();
        inst->prepareToPlay(sr, block);
        const int progs = inst->getNumPrograms();
        int nparams = 0;
        for (auto* p : inst->getParameters())
            if (!p->getName(64).startsWith("MIDI CC")) ++nparams;
        int silent = 0, nan = 0, hot = 0;
        juce::Array<double> loud;
        juce::Array<juce::var> silentNames, nanNames;
        const int stride = quick ? juce::jmax(1, progs / 8) : 1;
        for (int i = 0; i < progs; i += stride) {
            inst->setCurrentProgram(i);
            inst->reset();
            const auto s = play(*inst, drum, effect, sr, block, 2.0);
            // let tails die, so the next program starts clean
            juce::MidiBuffer off;
            off.addEvent(juce::MidiMessage::allSoundOff(1), 0);
            juce::AudioBuffer<float> tmp(juce::jmax(2, inst->getTotalNumInputChannels()), block);
            tmp.clear();
            inst->processBlock(tmp, off);
            if (s.bad) { ++nan; nanNames.add(inst->getProgramName(i)); }
            else if (s.peak < 1e-4) { ++silent; silentNames.add(inst->getProgramName(i)); }
            else loud.add(s.rmsDb());
            if (s.peak > 1.0) ++hot;
        }
        std::sort(loud.begin(), loud.end());
        const double median = loud.isEmpty() ? -200 : loud[loud.size() / 2];

        // state round trip: save, load another program and scramble, restore, compare
        juce::MemoryBlock st;
        inst->setCurrentProgram(juce::jmin(3, progs - 1));
        auto& ps = inst->getParameters();
        if (ps.size() > 2) ps[1]->setValueNotifyingHost(0.37f);
        inst->getStateInformation(st);
        std::vector<juce::String> before;
        for (auto* p : ps) before.push_back(p->getCurrentValueAsText());  // what the plugin plays (knobs snap to their steps)
        inst->setCurrentProgram(0);
        for (auto* p : ps) p->setValueNotifyingHost(0.5f);
        inst->setStateInformation(st.getData(), int(st.getSize()));
        int stateDiff = 0;
        for (int k = 0; k < ps.size(); ++k) {
            // the VST3 wrapper's MIDI CC / program-change parameters are not plugin state
            const auto pn = ps[k]->getName(64);
            if (pn.startsWith("MIDI CC") || pn.startsWith("Program") || pn.containsIgnoreCase("Bypass") || pn.endsWith("THROW")) continue;  // THROW is a momentary switch, not state
            if (ps[k]->getCurrentValueAsText() != before[size_t(k)]) { ++stateDiff; std::cout << "  state differs: " << pn << " " << before[size_t(k)] << " -> " << ps[k]->getCurrentValueAsText() << "\n"; }
        }

        bool editorOk = true;
        if (shots.isNotEmpty()) {
            std::unique_ptr<juce::AudioProcessorEditor> ed(inst->createEditorIfNeeded());
            if (!ed) editorOk = false;
            else {
                ed->setSize(1100, 760);
                juce::MessageManager::getInstance()->runDispatchLoopUntil(200);
                auto img = ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f);
                juce::File out = juce::File(shots).getChildFile(name.replaceCharacters(" /", "__") + ".png");
                out.deleteFile();
                juce::FileOutputStream os(out);
                juce::PNGImageFormat().writeImageToStream(img, os);
                inst->editorBeingDeleted(ed.get());
            }
        }
        inst->releaseResources();

        const bool ok = nan == 0 && stateDiff == 0 && editorOk && progs > 1;
        if (!ok) ++failures;
        std::cout << (ok ? "PASS " : "FAIL ") << name << "  programs " << progs << "  params " << nparams << "  silent " << silent
                  << "  nan " << nan << "  over0dB " << hot << "  medianRms " << juce::String(median, 1) << " dB  stateDiff " << stateDiff
                  << (editorOk ? "" : "  NO EDITOR") << "\n";
        auto* o = new juce::DynamicObject();
        o->setProperty("name", name);
        o->setProperty("programs", progs);
        o->setProperty("params", nparams);
        o->setProperty("silent", silent);
        o->setProperty("silentNames", silentNames);
        o->setProperty("nan", nan);
        o->setProperty("nanNames", nanNames);
        o->setProperty("over0dB", hot);
        o->setProperty("medianRmsDb", median);
        o->setProperty("stateDiff", stateDiff);
        o->setProperty("ok", ok);
        report.append(juce::var(o));
        std::cout.flush();
    }
    if (jsonOut.isNotEmpty()) juce::File(jsonOut).replaceWithText(juce::JSON::toString(report));
    std::cout << (failures ? "FAILURES " : "ALL PASS ") << failures << "\n";
    return failures ? 1 : 0;
}
