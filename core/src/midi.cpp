#include "maxdesk/midi.hpp"

#include <algorithm>
#include <cmath>

namespace maxdesk {

const char* padParamId(PadParam p) {
    static const char* ids[] = {"pitch", "decay", "filter", "punch", "sustain", "crush_bits", "gain", "pan"};
    return size_t(p) < size_t(PadParam::Count) ? ids[size_t(p)] : "?";
}

// ---- Controller maps ----------------------------------------------------------------------------------------
ControllerMap ControllerMap::grid(int base) {
    ControllerMap m;
    m.name = "4x4 grid from " + std::to_string(base);
    m.padNotes.fill(-1);
    for (int i = 0; i < kCorePads; ++i) m.padNotes[size_t(i)] = base + i;
    return m;
}

ControllerMap ControllerMap::none() {
    ControllerMap m;
    m.name = "No pad map (learn)";
    return m;
}

ControllerMap ControllerMap::mpc() {
    ControllerMap m = grid(36);
    m.name = "MPC 4x4 (36-51)";
    return m;
}

ControllerMap ControllerMap::gmDrums() {
    ControllerMap m;
    m.name = "General MIDI drums";
    // Matches the auto-kit pad roles: kick, snare, clap, closed hat, kick 2, snare 2, open hat, cymbal,
    // tom, perc, perc 2, pedal hat, then four melodic/FX pads.
    const int notes[kCorePads] = {36, 38, 39, 42, 35, 40, 46, 49, 45, 37, 56, 44, 60, 61, 62, 63};
    m.padNotes.fill(-1);
    for (int i = 0; i < kCorePads; ++i) m.padNotes[size_t(i)] = notes[i];
    m.channel = 9;  // MIDI channel 10
    return m;
}

ControllerMap ControllerMap::eightPad(int base) {
    ControllerMap m;
    m.name = "8 pads + bank (CC102)";
    for (int i = 0; i < kNumPads; ++i) m.padNotes[size_t(i)] = i < 8 ? base + i : -1;
    m.bankSwitchCc = 102;
    return m;
}

nlohmann::ordered_json ControllerMap::toJson() const {
    nlohmann::ordered_json knobsJ = nlohmann::ordered_json::array();
    for (const auto& k : knobs) knobsJ.push_back({{"channel", k.channel}, {"cc", k.cc}, {"param", padParamId(k.param)}});
    const char* curves[] = {"linear", "soft", "hard", "fixed"};
    return {{"format", "maxdesk-controller"}, {"version", 1}, {"name", name}, {"channel", channel}, {"padNotes", padNotes},
            {"knobs", knobsJ}, {"velocityCurve", curves[int(curve)]}, {"fixedVelocity", fixedVelocity},
            {"bankSwitchCc", bankSwitchCc}, {"programChangeSwitchesKit", programChangeSwitchesKit}, {"keyMapMode", keyMapMode}};
}

ControllerMap ControllerMap::fromJson(const nlohmann::ordered_json& j) {
    ControllerMap m;
    m.name = j.value("name", m.name);
    m.channel = j.value("channel", -1);
    if (j.contains("padNotes") && j["padNotes"].is_array()) {
        // 0.3 and older saved 16 pads; banks have 48. Missing pads are unmapped.
        m.padNotes.fill(-1);
        const auto& a = j["padNotes"];
        for (size_t i = 0; i < a.size() && i < m.padNotes.size(); ++i) if (a[i].is_number_integer()) m.padNotes[i] = a[i].get<int>();
    }
    for (const auto& k : j.value("knobs", nlohmann::ordered_json::array())) {
        CcBinding b;
        b.channel = k.value("channel", -1);
        b.cc = k.value("cc", 0);
        const std::string p = k.value("param", "pitch");
        for (int i = 0; i < int(PadParam::Count); ++i) if (p == padParamId(PadParam(i))) b.param = PadParam(i);
        m.knobs.push_back(b);
    }
    const std::string c = j.value("velocityCurve", "linear");
    m.curve = c == "soft" ? VelocityCurve::Soft : c == "hard" ? VelocityCurve::Hard : c == "fixed" ? VelocityCurve::Fixed : VelocityCurve::Linear;
    m.fixedVelocity = j.value("fixedVelocity", 127);
    m.bankSwitchCc = j.value("bankSwitchCc", -1);
    m.programChangeSwitchesKit = j.value("programChangeSwitchesKit", true);
    m.keyMapMode = j.value("keyMapMode", false);
    return m;
}

// ---- Keyboard options ---------------------------------------------------------------------------------------
const char* scaleName(Scale s) {
    static const char* n[] = {"Chromatic", "Major", "Minor", "Dorian", "Phrygian", "Harmonic Minor", "Minor Pentatonic", "Major Pentatonic"};
    return size_t(s) < size_t(Scale::Count) ? n[size_t(s)] : "?";
}

static uint16_t scaleMask(Scale s) {
    auto m = [](std::initializer_list<int> d) { uint16_t v = 0; for (int x : d) v |= uint16_t(1u << x); return v; };
    switch (s) {
        case Scale::Major: return m({0, 2, 4, 5, 7, 9, 11});
        case Scale::NaturalMinor: return m({0, 2, 3, 5, 7, 8, 10});
        case Scale::Dorian: return m({0, 2, 3, 5, 7, 9, 10});
        case Scale::Phrygian: return m({0, 1, 3, 5, 7, 8, 10});
        case Scale::HarmonicMinor: return m({0, 2, 3, 5, 7, 8, 11});
        case Scale::MinorPentatonic: return m({0, 3, 5, 7, 10});
        case Scale::MajorPentatonic: return m({0, 2, 4, 7, 9});
        default: return 0x0FFF;
    }
}

int KeyboardSettings::map(int note) const {
    int n = note + transpose + 12 * octave;
    if (scaleLock && scale != Scale::Chromatic) {
        const uint16_t mask = scaleMask(scale);
        for (int k = 0; k < 12; ++k) {
            const int pc = (((n - k - scaleRoot) % 12) + 12) % 12;
            if (mask & (1u << pc)) { n -= k; break; }
        }
    }
    return std::clamp(n, 0, 127);
}

nlohmann::ordered_json KeyboardSettings::toJson() const {
    return {{"transpose", transpose}, {"octave", octave}, {"scaleLock", scaleLock}, {"scaleRoot", scaleRoot}, {"scale", scaleName(scale)}};
}

KeyboardSettings KeyboardSettings::fromJson(const nlohmann::ordered_json& j) {
    KeyboardSettings k;
    k.transpose = j.value("transpose", 0);
    k.octave = j.value("octave", 0);
    k.scaleLock = j.value("scaleLock", false);
    k.scaleRoot = j.value("scaleRoot", 0);
    const std::string s = j.value("scale", "Chromatic");
    for (int i = 0; i < int(Scale::Count); ++i) if (s == scaleName(Scale(i))) k.scale = Scale(i);
    return k;
}

// ---- Router -------------------------------------------------------------------------------------------------
void MidiRouter::learnPads(int firstPad, int count) {
    learnPadNext_ = std::clamp(firstPad, 0, kNumPads - 1);
    learnPadsLeft_ = std::clamp(count, 0, kNumPads - learnPadNext_);
}

void MidiRouter::learnKnob(PadParam p) { learnKnob_ = p; }

float MidiRouter::applyCurve(int v) const {
    const float x = std::clamp(v, 0, 127) / 127.f;
    switch (map_.curve) {
        case VelocityCurve::Soft: return std::pow(x, 0.6f);
        case VelocityCurve::Hard: return std::pow(x, 1.6f);
        case VelocityCurve::Fixed: return std::clamp(map_.fixedVelocity, 1, 127) / 127.f;
        default: return x;
    }
}

RoutedEvent MidiRouter::route(const MidiEvent& e) {
    RoutedEvent r = routeNote(e);
    // A pad started by a note is stopped by that note's note-off, whatever changed in between (mode, channel, key).
    if (e.isNoteOn()) {
        int8_t& hp = heldPad_[size_t(e.channel() * 128 + e.data1)];
        hp = r.kind == RoutedEvent::Kind::PadOn && r.pad >= 0 ? int8_t(r.pad + 1) : int8_t(0);
        if (r.kind == RoutedEvent::Kind::PadOn && r.note < 0) held_[size_t(e.channel() * 128 + e.data1)] = 0;
    }
    return r;
}

RoutedEvent MidiRouter::routeNote(const MidiEvent& e) {
    RoutedEvent r;
    r.raw = e;
    if (e.isNoteOn() && learnKey_ >= 0 && learnKey_ < kNumPads) {
        // The pad that had this key takes the learning pad's old key (a swap: no key is lost or doubled).
        const int prev = routes_[size_t(learnKey_)].key;
        for (auto& rt : routes_) if (rt.key == e.data1) rt.key = prev;
        routes_[size_t(learnKey_)].key = e.data1;
        r.kind = RoutedEvent::Kind::PadOn;
        r.pad = learnKey_;
        r.velocity = applyCurve(e.data2);
        learnKey_ = -1;
        return r;
    }
    if (e.isNoteOn() && learnPadsLeft_ > 0) {
        // A learned note leaves any pad it was previously on, so one key never triggers two pads.
        for (int& n : map_.padNotes) if (n == e.data1) n = -1;
        map_.padNotes[size_t(learnPadNext_)] = e.data1;
        r.kind = RoutedEvent::Kind::PadOn;
        r.pad = learnPadNext_;
        r.velocity = applyCurve(e.data2);
        ++learnPadNext_;
        --learnPadsLeft_;
        return r;
    }
    if (e.isCC() && learnKnob_) {
        map_.knobs.erase(std::remove_if(map_.knobs.begin(), map_.knobs.end(),
                                        [&](const CcBinding& b) { return b.cc == e.data1 || b.param == *learnKnob_; }), map_.knobs.end());
        map_.knobs.push_back({e.channel(), e.data1, *learnKnob_});
        learnKnob_.reset();
    }
    if (e.isCC() && e.data1 == map_.bankSwitchCc) {
        if (e.data2 >= 64) upperBank_ = !upperBank_;
        return r;
    }
    if (e.isCC()) {
        for (const CcBinding& b : map_.knobs)
            if (b.cc == e.data1 && (b.channel < 0 || b.channel == e.channel())) {
                r.kind = RoutedEvent::Kind::Param;
                r.pad = -1;  // "selected pad": the deck fills this in before handing the event to KitPlayer
                r.param = b.param;
                r.value = e.data2 / 127.f;
                return r;
            }
    }
    if (e.isProgramChange() && map_.programChangeSwitchesKit) {
        r.kind = RoutedEvent::Kind::KitSelect;
        r.program = e.data1;
        return r;
    }
    if (e.isNoteOff()) {
        int8_t& hp = heldPad_[size_t(e.channel() * 128 + e.data1)];
        if (hp > 0) {
            r.pad = hp - 1;
            r.kind = RoutedEvent::Kind::PadOff;
            int16_t& h = held_[size_t(e.channel() * 128 + e.data1)];
            if (h) { r.note = h - 1; h = 0; }
            hp = 0;
            return r;
        }
    }
    if (e.isNoteOn() || e.isNoteOff()) {
        // 1. A chromatic pad owns its MIDI channel: every key on it plays the pad, pitched (octave / transpose /
        //    scale lock apply; note-offs find the note their note-on played).
        for (int i = 0; i < kNumPads; ++i) {
            const PadRoute& rt = routes_[size_t(i)];
            if (!rt.chromatic || rt.channel != e.channel() + 1) continue;
            int16_t& h = held_[size_t(e.channel() * 128 + e.data1)];
            if (e.isNoteOn()) h = int16_t(keyboard_.map(e.data1) + 1);
            r.note = h ? h - 1 : keyboard_.map(e.data1);
            if (e.isNoteOff()) h = 0;
            r.pad = i;
            r.kind = e.isNoteOn() ? RoutedEvent::Kind::PadOn : RoutedEvent::Kind::PadOff;
            r.velocity = e.isNoteOn() ? applyCurve(e.data2) : 0.f;
            return r;
        }
        if (map_.channel < 0 || map_.channel == e.channel()) {
            // 2. KEY MAP mode: each pad on its own key (loops / sequences held).
            if (map_.keyMapMode)
                for (int i = 0; i < kNumPads; ++i) {
                    const PadRoute& rt = routes_[size_t(i)];
                    if (rt.chromatic || !rt.active || rt.key != e.data1) continue;
                    r.pad = i;
                    r.kind = e.isNoteOn() ? RoutedEvent::Kind::PadOn : RoutedEvent::Kind::PadOff;
                    r.velocity = e.isNoteOn() ? applyCurve(e.data2) : 0.f;
                    r.hold = rt.hold;
                    return r;
                }
            // 3. Controller pads.
            for (int i = 0; i < kNumPads; ++i) {
                if (map_.padNotes[size_t(i)] != e.data1) continue;
                r.pad = (upperBank_ && map_.bankSwitchCc >= 0 && i < 8) ? i + 8 : i;
                r.kind = e.isNoteOn() ? RoutedEvent::Kind::PadOn : RoutedEvent::Kind::PadOff;
                r.velocity = e.isNoteOn() ? applyCurve(e.data2) : 0.f;
                r.hold = map_.keyMapMode && routes_[size_t(r.pad)].hold;
                return r;
            }
        }
    }
    r.kind = RoutedEvent::Kind::PassThrough;  // e.g. keyboard → VST in the RESAMPLE deck
    if (e.isNoteOn() || e.isNoteOff()) {
        int16_t& h = held_[size_t(e.channel() * 128 + e.data1)];
        if (e.isNoteOn()) h = int16_t(keyboard_.map(e.data1) + 1);
        r.raw.data1 = uint8_t(h ? h - 1 : keyboard_.map(e.data1));
        if (e.isNoteOff()) h = 0;
    }
    return r;
}

// ---- Kit player ---------------------------------------------------------------------------------------------
KitPlayer::KitPlayer(int maxVoices) : voices_(size_t(std::max(1, maxVoices))) {}

std::shared_ptr<KitPlayer::Program> KitPlayer::programFromKit(const DrumKit& kit, const std::function<AudioBuffer(const PadLayer&)>& load) {
    auto p = std::make_shared<Program>();
    for (const Pad& pad : kit.pads) {
        PadSound& s = p->pads[size_t(pad.index)];
        s.mode = pad.layerMode;
        s.chokeGroup = pad.chokeGroup;
        s.oneShot = pad.oneShot;
        s.rootNote = pad.rootNote;
        s.source = pad.source;
        s.sourcePart = pad.sourcePart;
        s.sourceNote = pad.sourceNote;
        s.pitchSemis = pad.edit.pitchSemitones;
        s.decayMs = pad.edit.decayMs;
        for (const PadLayer& l : pad.layers)
            s.layers.push_back({std::make_shared<const AudioBuffer>(load(l)), l.velLo, l.velHi, dbToGain(l.gainDb), l.pan});
    }
    return p;
}

void KitPlayer::setProgram(std::shared_ptr<const Program> p) {
    retired_.push_back(p);
    if (retired_.size() > 8) retired_.erase(retired_.begin());  // freed here, on the message thread
    std::atomic_store(&pending_, std::move(p));
    hasPending_.store(true, std::memory_order_release);
}

void KitPlayer::allNotesOff() {
    for (Voice& v : voices_) if (v.active) { v.releasing = true; v.fadeStep = float(1.0 / (0.01 * sampleRate_)); }
}

int KitPlayer::activeVoices() const {
    int n = 0;
    for (const Voice& v : voices_) n += v.active ? 1 : 0;
    return n;
}

void KitPlayer::setLive(int pad, PadParam p, float x) {
    if (pad < 0 || pad >= kNumPads) return;
    x = std::clamp(x, 0.f, 1.f);
    switch (p) {
        case PadParam::Pitch: livePitch_[size_t(pad)] = std::round((x - 0.5f) * 48.f); break;  // ±24 semitones, stepped
        case PadParam::Decay: liveDecayMs_[size_t(pad)] = x < 0.02f ? 0.f : 20.f * std::pow(100.f, x); break;  // off, 20 ms … 2 s
        case PadParam::Gain: liveGainDb_[size_t(pad)] = -24.f + 30.f * x; break;
        case PadParam::Pan: livePan_[size_t(pad)] = x * 2.f - 1.f; break;
        default: break;  // filter / punch / sustain / crush are previewed via a background re-print (see ARCHITECTURE §8)
    }
}

void KitPlayer::trigger(int padIdx, float vel, int, int note, bool hold) {
    if (!program_ || padIdx < 0 || padIdx >= kNumPads) return;
    const PadSound& pad = program_->pads[size_t(padIdx)];
    if (pad.layers.empty()) return;
    if (pad.chokeGroup > 0)
        for (Voice& v : voices_)
            if (v.active && v.choke == pad.chokeGroup) { v.releasing = true; v.fadeStep = float(1.0 / (0.005 * sampleRate_)); }

    const int v127 = std::clamp(int(std::lround(vel * 127.f)), 1, 127);
    const Layer* chosen[kMaxLayers] = {};
    int n = 0;
    if (pad.mode == LayerMode::Stack) {
        for (const Layer& l : pad.layers) if (n < kMaxLayers) chosen[n++] = &l;
    } else if (pad.mode == LayerMode::RoundRobin) {
        chosen[n++] = &pad.layers[size_t(rr_[size_t(padIdx)]++ % int(pad.layers.size()))];
    } else {
        const Layer* best = &pad.layers.front();
        int bestDist = 1 << 30;
        for (const Layer& l : pad.layers) {
            const int d = v127 < l.velLo ? l.velLo - v127 : v127 > l.velHi ? v127 - l.velHi : 0;
            if (d < bestDist) { bestDist = d; best = &l; }
        }
        chosen[n++] = best;
    }
    const float pitch = pad.pitchSemis + livePitch_[size_t(padIdx)] + (note >= 0 ? float(note - pad.rootNote) : 0.f);
    const float decay = liveDecayMs_[size_t(padIdx)] > 0 ? liveDecayMs_[size_t(padIdx)] : pad.decayMs;
    const float padGain = dbToGain(pad.gainDb + liveGainDb_[size_t(padIdx)]);
    for (int i = 0; i < n; ++i) {
        const Layer& l = *chosen[i];
        if (!l.audio || l.audio->empty()) continue;
        Voice* slot = nullptr;
        for (Voice& v : voices_) if (!v.active) { slot = &v; break; }
        if (!slot) {  // steal the oldest
            slot = &voices_.front();
            for (Voice& v : voices_) if (v.age < slot->age) slot = &v;
        }
        Voice& v = *slot;
        v = Voice{};
        v.active = true;
        v.buf = l.audio.get();
        v.pad = padIdx;
        v.choke = pad.chokeGroup;
        v.note = note;
        v.loop = hold;
        v.step = std::pow(2.0, pitch / 12.0) * l.audio->sampleRate / sampleRate_;
        const float pan = std::clamp(l.pan + pad.pan + livePan_[size_t(padIdx)], -1.f, 1.f);
        const float th = (pan + 1.f) * 0.25f * 3.14159265f;
        const float amp = vel * l.gain * padGain;
        v.gainL = amp * std::cos(th) * 1.41421356f;
        v.gainR = amp * std::sin(th) * 1.41421356f;
        v.envMul = decay > 0 ? float(std::exp(-std::log(1000.0) / (decay * 0.001 * sampleRate_))) : 1.f;
        v.age = ++clock_;
    }
}

void KitPlayer::render(float* outL, float* outR, int frames, const RoutedEvent* events, int numEvents) {
    if (hasPending_.exchange(false, std::memory_order_acq_rel)) program_ = std::atomic_load(&pending_);
    std::fill(outL, outL + frames, 0.f);
    std::fill(outR, outR + frames, 0.f);
    int ev = 0;
    for (int i = 0; i < frames; ++i) {
        while (ev < numEvents && events[ev].raw.offset <= i) {
            const RoutedEvent& e = events[ev++];
            if (e.kind == RoutedEvent::Kind::PadOn) trigger(e.pad, e.velocity, i, e.note, e.hold);
            else if (e.kind == RoutedEvent::Kind::PadOff && program_ && e.pad >= 0 && e.pad < kNumPads) {
                // Gated: chromatic notes (that note only), held loops, and pads that aren't one-shots.
                const bool gated = !program_->pads[size_t(e.pad)].oneShot;
                for (Voice& v : voices_) {
                    if (!v.active || v.pad != e.pad || v.releasing) continue;
                    const bool off = e.note >= 0 ? v.note == e.note : v.note < 0 && (v.loop || gated);
                    if (off) { v.releasing = true; v.fadeStep = float(1.0 / (0.03 * sampleRate_)); }
                }
            } else if (e.kind == RoutedEvent::Kind::Param) setLive(e.pad, e.param, e.value);
        }
        for (Voice& v : voices_) {
            if (!v.active) continue;
            const size_t n = v.buf->frames();
            if (v.loop && n > 2 && v.pos >= double(n - 1)) v.pos = std::fmod(v.pos - double(n - 1), double(n - 1));  // held loop wraps
            const size_t i0 = size_t(v.pos);
            if (i0 + 1 >= n) { v.active = false; continue; }
            const float fr = float(v.pos - double(i0));
            const auto& L = v.buf->data[0];
            const auto& R = v.buf->data[size_t(std::min(1, v.buf->channels() - 1))];
            const float g = v.env * v.fade;
            outL[i] += (L[i0] + (L[i0 + 1] - L[i0]) * fr) * v.gainL * g;
            outR[i] += (R[i0] + (R[i0 + 1] - R[i0]) * fr) * v.gainR * g;
            v.pos += v.step;
            v.env *= v.envMul;
            if (v.releasing) { v.fade -= v.fadeStep; if (v.fade <= 0.f) v.active = false; }
            if (v.env < 1e-5f) v.active = false;
        }
    }
}

// ---- Keymap + chromatic player -------------------------------------------------------------------------------
Keymap Keymap::chromatic(std::shared_ptr<const AudioBuffer> audio, int rootNote, float fineTune) {
    Keymap k;
    KeyZone z;
    z.rootNote = std::clamp(rootNote, 0, 127);
    z.fineTuneCents = fineTune;
    z.audio = std::move(audio);
    k.zones.push_back(z);
    return k;
}

Keymap Keymap::fromRoots(std::vector<KeyZone> zones) {
    // Group by velocity band, then split key ranges halfway between neighbouring roots within each band.
    std::sort(zones.begin(), zones.end(), [](const KeyZone& a, const KeyZone& b) {
        return a.velLow != b.velLow ? a.velLow < b.velLow : a.rootNote < b.rootNote;
    });
    for (size_t i = 0; i < zones.size(); ++i) {
        const bool firstInBand = i == 0 || zones[i - 1].velLow != zones[i].velLow;
        const bool lastInBand = i + 1 == zones.size() || zones[i + 1].velLow != zones[i].velLow;
        zones[i].keyLow = firstInBand ? 0 : (zones[i - 1].rootNote + zones[i].rootNote) / 2 + 1;
        zones[i].keyHigh = lastInBand ? 127 : (zones[i].rootNote + zones[i + 1].rootNote) / 2;
    }
    Keymap k;
    k.zones = std::move(zones);
    return k;
}

const KeyZone* Keymap::find(int note, int vel) const {
    const KeyZone* best = nullptr;
    int bestDist = 1 << 30;
    for (const KeyZone& z : zones) {
        if (note < z.keyLow || note > z.keyHigh || !z.audio) continue;
        const int d = vel < z.velLow ? z.velLow - vel : vel > z.velHigh ? vel - z.velHigh : 0;
        if (d < bestDist) { bestDist = d; best = &z; }
    }
    return best;
}

void KeymapPlayer::setKeymap(std::shared_ptr<const Keymap> k) {
    const std::lock_guard<std::mutex> l(setLock_);
    const uint64_t gen = ++nextGen_;
    // Drop keymaps that no voice (and not the current keymap) can still be reading.
    const uint64_t live = minLiveGen_.load(std::memory_order_acquire);
    retired_.erase(std::remove_if(retired_.begin(), retired_.end(), [live](const auto& r) { return r.first < live; }), retired_.end());
    retired_.emplace_back(gen, k);
    std::atomic_store(&pending_, std::move(k));
    pendingGen_.store(gen, std::memory_order_release);
    hasPending_.store(true, std::memory_order_release);
}

int KeymapPlayer::activeVoices() const {
    int n = 0;
    for (const Voice& v : voices_) n += v.active;
    return n;
}

void KeymapPlayer::render(float* outL, float* outR, int frames, const MidiEvent* events, int numEvents) {
    if (hasPending_.exchange(false, std::memory_order_acq_rel)) {
        // retired_ still owns the old keymap, so dropping this reference never frees memory on the audio thread.
        keymapGen_ = pendingGen_.load(std::memory_order_acquire);
        keymap_ = std::atomic_load(&pending_);
    }
    std::fill(outL, outL + frames, 0.f);
    std::fill(outR, outR + frames, 0.f);
    const float relStep = keymap_ ? float(1.0 / (std::max(1.f, keymap_->releaseMs) * 0.001 * sampleRate_)) : 0.01f;
    auto release = [&](Voice& v) { v.releasing = true; v.fadeStep = relStep; };
    int ev = 0;
    for (int i = 0; i < frames; ++i) {
        while (ev < numEvents && events[ev].offset <= i) {
            const MidiEvent& e = events[ev++];
            if (e.isCC() && e.data1 == 64) {
                sustain_ = e.data2 >= 64;
                if (!sustain_) for (Voice& v : voices_) if (v.active && v.key < 0) release(v);
            } else if (e.isCC() && e.data1 == 123) {
                for (Voice& v : voices_) if (v.active) release(v);
            } else if (e.isNoteOn() && keymap_) {
                const int key = keyboard_.map(e.data1);
                mapped_[e.data1] = int16_t(key + 1);
                const KeyZone* z = keymap_->find(key, e.data2);
                if (!z || !z->audio || z->audio->channels() < 1 || z->audio->frames() < 2) continue;
                if (mode_ == VoiceMode::MonoRetrigger) for (Voice& v : voices_) if (v.active) { v.releasing = true; v.fadeStep = float(1.0 / (0.003 * sampleRate_)); }
                Voice* slot = nullptr;
                for (Voice& v : voices_) if (!v.active) { slot = &v; break; }
                if (!slot) { slot = &voices_.front(); for (Voice& v : voices_) if (v.age < slot->age) slot = &v; }
                Voice& v = *slot;
                v = Voice{};
                v.active = true;
                v.gen = keymapGen_;
                v.buf = z->audio.get();
                v.key = key;
                const double semis = double(key - z->rootNote) - double(z->fineTuneCents) / 100.0;
                v.step = std::pow(2.0, semis / 12.0) * z->audio->sampleRate / sampleRate_;
                v.gain = (e.data2 / 127.f) * dbToGain(z->gainDb);
                v.age = ++clock_;
            } else if (e.isNoteOff()) {
                const int key = mapped_[e.data1] ? mapped_[e.data1] - 1 : keyboard_.map(e.data1);
                mapped_[e.data1] = 0;
                if (keymap_ && keymap_->oneShot) continue;
                for (Voice& v : voices_)
                    if (v.active && v.key == key && !v.releasing) {
                        if (sustain_) v.key = -1;  // held by the pedal; released on pedal up
                        else release(v);
                    }
            }
        }
        for (Voice& v : voices_) {
            if (!v.active) continue;
            const size_t n = v.buf->frames();
            const size_t i0 = size_t(v.pos);
            if (i0 + 1 >= n) { v.active = false; continue; }
            const float fr = float(v.pos - double(i0));
            const auto& L = v.buf->data[0];
            const auto& R = v.buf->data[size_t(std::min(1, v.buf->channels() - 1))];
            const float g = v.gain * v.fade;
            outL[i] += (L[i0] + (L[i0 + 1] - L[i0]) * fr) * g;
            outR[i] += (R[i0] + (R[i0 + 1] - R[i0]) * fr) * g;
            v.pos += v.step;
            if (v.releasing) { v.fade -= v.fadeStep; if (v.fade <= 0.f) v.active = false; }
        }
    }
    uint64_t live = keymapGen_;
    for (const Voice& v : voices_) if (v.active) live = std::min(live, v.gen);
    minLiveGen_.store(live, std::memory_order_release);
}

}  // namespace maxdesk
