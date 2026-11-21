#include "synth_dsp.hpp"

#include <map>
#include <mutex>

namespace maxdesk::synth::dsp {

double syncBeats(const std::string& id) {
    static const std::pair<const char*, double> divs[] = {{"4/1", 16}, {"2/1", 8},  {"1/1", 4},     {"1/2", 2},     {"1/4", 1},     {"1/4T", 2.0 / 3},
                                                          {"1/8D", 0.75}, {"1/8", 0.5}, {"1/8T", 1.0 / 3}, {"1/16", 0.25}, {"1/32", 0.125}, {"4", 16},
                                                          {"2", 8},     {"1", 4}};
    for (const auto& [k, v] : divs)
        if (id == k) return v;
    return 1;
}

VoiceMode voiceModeFrom(const std::string& s) {
    if (s == "poly") return VoiceMode::Poly;
    if (s == "glide" || s == "mono_glide" || s == "legato") return VoiceMode::Glide;
    return VoiceMode::Mono;
}

TablePtr tableFromHarmonics(const std::vector<float>& amps, const std::vector<float>* phases, bool normalise) {
    auto t = std::make_shared<Table>();
    std::vector<double> sinT(Table::N), cosT(Table::N);
    for (int i = 0; i < Table::N; ++i) { sinT[size_t(i)] = std::sin(kTau * i / Table::N); cosT[size_t(i)] = std::cos(kTau * i / Table::N); }
    float peak0 = 0;
    for (int m = 0; m < Table::kMips; ++m) {
        auto& tab = t->mip[size_t(m)];
        tab.assign(Table::N, 0.f);
        const int top = std::min<int>(int(amps.size()) - 1, Table::kHarm >> m);
        std::vector<double> acc(Table::N, 0.0);
        for (int h = 1; h <= top; ++h) {
            const double a = amps[size_t(h)];
            if (a == 0) continue;
            const double ph = phases && size_t(h) < phases->size() ? (*phases)[size_t(h)] : 0.0;
            const double cs = std::cos(ph), sn = std::sin(ph);
            for (int i = 0; i < Table::N; ++i) {
                const size_t k = size_t((i * h) & (Table::N - 1));
                acc[size_t(i)] += a * (sinT[k] * cs + cosT[k] * sn);
            }
        }
        float pk = 0;
        for (int i = 0; i < Table::N; ++i) { tab[size_t(i)] = float(acc[size_t(i)]); pk = std::max(pk, std::fabs(tab[size_t(i)])); }
        if (m == 0) peak0 = pk;
    }
    if (normalise && peak0 > 1e-9f)
        for (auto& tab : t->mip)
            for (auto& x : tab) x /= peak0;
    return t;
}

TablePtr tableFromFn(const std::function<double(double)>& fn) {
    constexpr int N = 1024, H = 64;
    std::vector<double> x(N);
    for (int i = 0; i < N; ++i) x[size_t(i)] = fn(double(i) / N);
    std::vector<float> a(H, 0.f);
    for (int n = 1; n < H; ++n) {
        double re = 0, im = 0;
        for (int i = 0; i < N; i += 2) {
            const double w = kTau * n * i / N;
            re += x[size_t(i)] * std::cos(w);
            im += x[size_t(i)] * std::sin(w);
        }
        a[size_t(n)] = float(std::sqrt(re * re + im * im) / (N / 4));
    }
    return tableFromHarmonics(a);
}

TablePtr cachedTable(const std::string& key, const std::function<TablePtr()>& build) {
    static std::mutex m;
    static std::map<std::string, TablePtr> cache;
    {
        const std::lock_guard<std::mutex> l(m);
        if (auto it = cache.find(key); it != cache.end()) return it->second;
    }
    auto t = build();
    const std::lock_guard<std::mutex> l(m);
    return cache.emplace(key, std::move(t)).first->second;
}

// ---- reverb -----------------------------------------------------------------------------------------------------------
void Reverb::prepare(double sr) {
    static const int combs[8] = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617};
    static const int alls[4] = {556, 441, 341, 225};
    const double k = sr / 44100.0;
    for (int s = 0; s < 2; ++s) {
        for (int i = 0; i < 8; ++i) { auto& c = comb_[size_t(s * 8 + i)]; c.b.assign(size_t((combs[i] + s * 23) * k) + 1, 0.f); c.i = 0; c.store = 0; }
        for (int i = 0; i < 4; ++i) { auto& a = all_[size_t(s * 4 + i)]; a.b.assign(size_t((alls[i] + s * 23) * k) + 1, 0.f); a.i = 0; }
    }
    ready_ = true;
}

void Reverb::set(double size, double damp) {
    fb_ = float(0.7 + clampd(size, 0, 1) * 0.28);
    damp_ = float(clampd(damp, 0, 1) * 0.6);
}

void Reverb::clear() {
    for (auto& c : comb_) { std::fill(c.b.begin(), c.b.end(), 0.f); c.store = 0; }
    for (auto& a : all_) std::fill(a.b.begin(), a.b.end(), 0.f);
}

void Reverb::process(const float* inL, const float* inR, float* outL, float* outR, int n, float wet) {
    if (!ready_) return;
    for (int i = 0; i < n; ++i) {
        const float in = (inL[i] + inR[i]) * 0.015f;
        float o[2] = {0, 0};
        for (int s = 0; s < 2; ++s) {
            for (int c = 0; c < 8; ++c) {
                auto& cb = comb_[size_t(s * 8 + c)];
                const float y = cb.b[cb.i];
                cb.store = y * (1 - damp_) + cb.store * damp_;
                cb.b[cb.i] = in + cb.store * fb_;
                if (++cb.i >= cb.b.size()) cb.i = 0;
                o[s] += y;
            }
            for (int a = 0; a < 4; ++a) {
                auto& ap = all_[size_t(s * 4 + a)];
                const float b = ap.b[ap.i];
                ap.b[ap.i] = o[s] + b * 0.5f;
                o[s] = b - o[s];
                if (++ap.i >= ap.b.size()) ap.i = 0;
            }
        }
        outL[i] += o[0] * wet;
        outR[i] += o[1] * wet;
    }
}

// ---- FX rack ------------------------------------------------------------------------------------------------------------
void FxRack::prepare(double sr, int maxBlock) {
    sr_ = sr;
    chL_.init(size_t(sr * 0.05));
    chR_.init(size_t(sr * 0.05));
    dlL_.init(size_t(sr * 4.1));
    dlR_.init(size_t(sr * 4.1));
    toneL_.setLp(5200, sr);
    toneR_.setLp(5200, sr);
    rev_.prepare(sr);
    busL_.assign(size_t(maxBlock), 0.f);
    busR_.assign(size_t(maxBlock), 0.f);
    wL_.assign(size_t(maxBlock), 0.f);
    wR_.assign(size_t(maxBlock), 0.f);
}

void FxRack::set(const FxSettings& s, double bpm) {
    s_ = s;
    delaySec_ = std::min(3.9, 60.0 / std::max(20.0, bpm) * syncBeats(s.delayDiv));
    rev_.set(s.revSize, s.revDamp);
    active_ = s.drive > 0 || s.chorusDepth > 0 || s.delayMix > 0 || s.revMix > 0;
}

void FxRack::clear() {
    chL_.clear(); chR_.clear(); dlL_.clear(); dlR_.clear(); rev_.clear();
}

void FxRack::process(float* L, float* R, int n) {
    if (!active_) return;
    n = std::min(n, int(busL_.size()));
    const float drive = float(clampd(s_.drive, 0, 100) / 100);
    const float k = 1 + drive * 14, tk = std::tanh(k);
    const float cd = float(clampd(s_.chorusDepth, 0, 100) / 100);
    const double rate = clampd(s_.chorusRate, 0.05, 8);
    const float fb = float(clampd(s_.delayFb, 0, 92) / 100), dlWet = float(clampd(s_.delayMix, 0, 100) / 100 * 0.8);
    const float rvWet = float(clampd(s_.revMix, 0, 100) / 100 * 0.9);
    const double dSamp = delaySec_ * sr_;
    for (int i = 0; i < n; ++i) {
        float l = L[i], r = R[i];
        if (drive > 0) {
            l = l * (1 - drive * 0.85f) + std::tanh(l * k) / tk * drive * (1 - drive * 0.45f);
            r = r * (1 - drive * 0.85f) + std::tanh(r * k) / tk * drive * (1 - drive * 0.45f);
        }
        chL_.push(l);
        chR_.push(r);
        if (cd > 0) {
            lfoPh_ += rate / sr_;
            if (lfoPh_ >= 1) lfoPh_ -= 1;
            const double m = std::sin(kTau * lfoPh_) * cd * 0.004;
            l += chL_.tap((0.012 + m) * sr_) * cd * 0.8f;
            r += chR_.tap((0.017 - m) * sr_) * cd * 0.8f;
        }
        float ol = l, orr = r;
        if (dlWet > 0 || fb > 0) {
            const float tl = toneL_.lp(dlL_.tap(dSamp)), tr = toneR_.lp(dlR_.tap(dSamp));
            dlL_.push(l + tl * fb);
            dlR_.push(r + tr * fb);
            ol += tl * dlWet;
            orr += tr * dlWet;
        }
        busL_[size_t(i)] = l;
        busR_[size_t(i)] = r;
        L[i] = ol;
        R[i] = orr;
    }
    if (rvWet > 0) rev_.process(busL_.data(), busR_.data(), L, R, n, rvWet);
}

}  // namespace maxdesk::synth::dsp
