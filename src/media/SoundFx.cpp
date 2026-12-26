// SPDX-License-Identifier: GPL-3.0-or-later
#include "SoundFx.h"
#include "Media.h"
#include <algorithm>
#include <cmath>

namespace omc {

static constexpr double kPi = 3.14159265358979323846;
static double fromDb(double d) { return std::pow(10, d / 20); }

void SoundFx::reset() { m_ready = false; }

void SoundFx::design(const Sound &s, int rate)
{
    const bool sameShape = m_ready && m_rate == rate;
    std::vector<Biquad> f;
    enum Kind { LowPass, HighPass, Peak, LowShelf, HighShelf };
    auto add = [&](Kind k, double hz, double q, double db) { // Audio EQ Cookbook, R. Bristow-Johnson
        if (hz >= rate * 0.49) return;
        const double w = 2 * kPi * hz / rate, c = std::cos(w), al = std::sin(w) / (2 * q), A = std::pow(10, db / 40), r = 2 * std::sqrt(A) * al;
        double b0, b1, b2, a0, a1, a2;
        switch (k) {
        case LowPass: b0 = (1 - c) / 2; b1 = 1 - c; b2 = b0; a0 = 1 + al; a1 = -2 * c; a2 = 1 - al; break;
        case HighPass: b0 = (1 + c) / 2; b1 = -1 - c; b2 = b0; a0 = 1 + al; a1 = -2 * c; a2 = 1 - al; break;
        case Peak: b0 = 1 + al * A; b1 = -2 * c; b2 = 1 - al * A; a0 = 1 + al / A; a1 = b1; a2 = 1 - al / A; break;
        case LowShelf: b0 = A * (A + 1 - (A - 1) * c + r); b1 = 2 * A * (A - 1 - (A + 1) * c); b2 = A * (A + 1 - (A - 1) * c - r); a0 = A + 1 + (A - 1) * c + r; a1 = -2 * (A - 1 + (A + 1) * c); a2 = A + 1 + (A - 1) * c - r; break;
        default: b0 = A * (A + 1 + (A - 1) * c + r); b1 = -2 * A * (A - 1 + (A + 1) * c); b2 = A * (A + 1 + (A - 1) * c - r); a0 = A + 1 - (A - 1) * c + r; a1 = 2 * (A - 1 - (A + 1) * c); a2 = A + 1 - (A - 1) * c - r;
        }
        Biquad x; x.b0 = b0 / a0; x.b1 = b1 / a0; x.b2 = b2 / a0; x.a1 = a1 / a0; x.a2 = a2 / a0;
        f.push_back(x);
    };
    if (s.lowCut > 0) { add(HighPass, s.lowCut, 0.5412, 0); add(HighPass, s.lowCut, 1.3066, 0); } // 24 dB per octave
    if (s.highCut > 0) { add(LowPass, s.highCut, 0.5412, 0); add(LowPass, s.highCut, 1.3066, 0); }
    for (int i = 0; i < 5; ++i) if (s.eq[size_t(i)] != 0) add(i == 0 ? LowShelf : i == 4 ? HighShelf : Peak, kEqFreq[i], i == 0 || i == 4 ? 0.707 : 0.9, s.eq[size_t(i)]);
    if (sameShape && f.size() == m_filters.size()) for (size_t i = 0; i < f.size(); ++i) std::copy(&m_filters[i].z[0][0], &m_filters[i].z[0][0] + 4, &f[i].z[0][0]); // no click while a slider moves
    m_filters = std::move(f);
    if (!sameShape) {
        m_gateEnv = m_compEnv = 0; m_gateGain = 1; m_hold = 0;
        static const int comb[] = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617}, all[] = {556, 441, 341, 225};
        for (int ch = 0; ch < 2; ++ch) {
            m_combs[ch].clear(); m_all[ch].clear();
            if (s.reverb <= 0) continue;
            for (int n : comb) m_combs[ch].push_back({std::vector<double>(size_t(double(n + ch * 23) * rate / 44100)), 0, 0});
            for (int n : all) m_all[ch].push_back({std::vector<double>(size_t(double(n + ch * 23) * rate / 44100)), 0, 0});
        }
    }
    m_sound = s; m_rate = rate; m_ready = true;
}

void SoundFx::process(const Sound &s, int rate, double *x, int n)
{
    if (s.neutral()) { m_ready = false; return; }
    if (m_ready && (m_sound.reverb > 0) != (s.reverb > 0)) m_ready = false;
    if (!m_ready || rate != m_rate || !(s == m_sound)) design(s, rate);
    const double makeup = fromDb(s.makeup), gain = fromDb(s.gain), slope = 1 - 1 / s.ratio;
    const double att = std::exp(-1.0 / (0.006 * rate)), rel = std::exp(-1.0 / (0.16 * rate)), envRel = std::exp(-1.0 / (0.02 * rate));
    const double gOpen = 1 - std::exp(-1.0 / (0.002 * rate)), gClose = 1 - std::exp(-1.0 / (0.09 * rate)), gate = fromDb(s.gate);
    const double wet = s.reverb * 0.45, dry = 1 - s.reverb * 0.35, feedback = 0.72 + 0.25 * s.reverb, damp = 0.25;
    const double left = s.pan > 0 ? std::cos(s.pan * kPi / 2) : 1, right = s.pan < 0 ? std::cos(s.pan * kPi / 2) : 1;
    for (int i = 0; i < n; ++i, x += 2) {
        double l = x[0], r = x[1];
        for (auto &f : m_filters) { l = f.run(0, l); r = f.run(1, r); }
        if (s.gate > -90) {
            const double p = std::max(std::abs(l), std::abs(r));
            m_gateEnv = std::max(p, m_gateEnv * envRel);
            if (m_gateEnv > gate) m_hold = rate / 12; else if (m_hold > 0) --m_hold;
            m_gateGain += m_hold > 0 ? (1 - m_gateGain) * gOpen : (0.0 - m_gateGain) * gClose;
            l *= m_gateGain; r *= m_gateGain;
        }
        if (s.threshold < 0) {
            const double p = std::max(std::abs(l), std::abs(r)), k = p > m_compEnv ? att : rel;
            m_compEnv = p + (m_compEnv - p) * k;
            const double over = 20 * std::log10(std::max(m_compEnv, 1e-9)) - s.threshold; // 6 dB soft knee
            const double cut = over <= -3 ? 0 : over >= 3 ? over * slope : slope * (over + 3) * (over + 3) / 12;
            const double g = fromDb(-cut) * makeup;
            l *= g; r *= g;
        }
        if (s.reverb > 0) { // Schroeder-Moorer, after Freeverb
            const double in = (l + r) * 0.015; double out[2] = {};
            for (int ch = 0; ch < 2; ++ch) {
                for (auto &c : m_combs[ch]) { double &b = c.buf[c.pos]; const double o = b; c.store = o * (1 - damp) + c.store * damp; b = in + c.store * feedback; if (++c.pos == c.buf.size()) c.pos = 0; out[ch] += o; }
                for (auto &a : m_all[ch]) { double &b = a.buf[a.pos]; const double o = b; b = out[ch] + o * 0.5; out[ch] = o - out[ch]; if (++a.pos == a.buf.size()) a.pos = 0; }
            }
            l = l * dry + out[0] * wet * 3; r = r * dry + out[1] * wet * 3;
        }
        x[0] = l * gain * left; x[1] = r * gain * right;
    }
}

Loudness measureLoudness(const QString &path, double from, double seconds, const std::function<bool()> &cancelled)
{
    constexpr int rate = 48000, step = rate / 10; // 400 ms blocks, 75 % overlap
    AudioDecoder d(path, rate, false);
    if (!d.valid()) return {};
    struct F { double b0, b1, b2, a1, a2, z1 = 0, z2 = 0; double run(double x) { const double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; } };
    F pre[2], rlb[2]; // K weighting, coefficients of the standard for 48 kHz
    for (int c = 0; c < 2; ++c) { pre[c] = {1.53512485958697, -2.69169618940638, 1.19839281085285, -1.69065929318241, 0.73248077421585}; rlb[c] = {1, -2, 1, -1.99004745483398, 0.99007225036621}; }
    std::vector<double> buf(size_t(step) * 2), power;
    double peak = 0;
    const int64_t steps = int64_t(seconds * 10), start = int64_t(from * rate);
    for (int64_t i = 0; i < steps; ++i) {
        if (cancelled()) return {};
        d.read(start + i * step, step, buf.data());
        double e = 0;
        for (int k = 0; k < step * 2; ++k) { const double v = buf[size_t(k)]; peak = std::max(peak, std::abs(v)); const double y = rlb[k & 1].run(pre[k & 1].run(v)); e += y * y; }
        power.push_back(e / step);
    }
    std::vector<double> blocks;
    for (size_t i = 3; i < power.size(); ++i) blocks.push_back((power[i] + power[i - 1] + power[i - 2] + power[i - 3]) / 4);
    if (blocks.empty() && !power.empty()) { double s = 0; for (double p : power) s += p; blocks.push_back(s / double(power.size())); }
    auto lufs = [](double p) { return -0.691 + 10 * std::log10(std::max(p, 1e-12)); };
    auto mean = [&](double gate) { double s = 0; int n = 0; for (double b : blocks) if (lufs(b) > gate) { s += b; ++n; } return n ? s / n : 0.0; };
    const double abs = mean(-70);
    if (abs <= 0) return {-120, 20 * std::log10(std::max(peak, 1e-6)), true};
    return {lufs(mean(std::max(-70.0, lufs(abs) - 10))), 20 * std::log10(std::max(peak, 1e-6)), true};
}

Stretch::Stretch(SoundSource &d, int rate, std::function<double(double)> where)
    : m_dec(d), m_where(std::move(where)), m_hop(std::max(32, rate / 50)), m_search(std::max(8, rate / 90)), m_step(std::max(1, rate / 12000)), m_block(size_t(m_hop) * 2), m_window(size_t(m_hop))
{
    for (int i = 0; i < m_hop; ++i) { const double s = std::sin((i + .5) / m_hop * 1.5707963267948966); m_window[size_t(i)] = s * s; }
}

const double *Stretch::input(int64_t from, int n)
{
    int64_t end = m_at + int64_t(m_store.size() / 2);
    if (m_store.empty() || from < m_at || from > end) { m_store.clear(); m_at = end = from; }
    if (from + n > end) {
        const size_t was = m_store.size();
        m_store.resize(size_t(from + n - m_at) * 2);
        m_dec.read(end, int(from + n - end), m_store.data() + was);
    }
    if (from - m_at > m_hop * 16) { m_store.erase(m_store.begin(), m_store.begin() + (from - m_at) * 2); m_at = from; }
    return m_store.data() + (from - m_at) * 2;
}

void Stretch::block(int64_t k)
{
    if (k == m_k) return;
    const auto place = [&](int64_t i) { return int64_t(std::llround(m_where(double(i) * m_hop))); };
    if (k != m_k + 1) m_prev = place(k - 1);
    // What would come next without any jump: the new piece has to look like it.
    const double *w = input(m_prev + m_hop, m_hop);
    m_want.assign(w, w + m_hop * 2);
    const int64_t aim = place(k);
    const double *in = input(aim - m_search, m_hop + 2 * m_search);
    auto score = [&](int d) {
        double ab = 0, bb = 1e-9;
        for (int i = 0; i < m_hop; i += m_step) { const double a = m_want[size_t(i) * 2] + m_want[size_t(i) * 2 + 1], b = in[(d + i) * 2] + in[(d + i) * 2 + 1]; ab += a * b; bb += b * b; }
        return ab / std::sqrt(bb);
    };
    int best = m_search; double top = score(best) * 1.0001;
    for (int d = 0; d <= 2 * m_search; d += m_step * 2) if (const double s = score(d); s > top) { top = s; best = d; }
    const int mid = best;
    for (int d = std::max(0, mid - m_step * 2); d <= std::min(2 * m_search, mid + m_step * 2); ++d) if (const double s = score(d); s > top) { top = s; best = d; }
    for (int i = 0; i < m_hop; ++i) for (int c = 0; c < 2; ++c) {
        const double u = m_window[size_t(i)];
        m_block[size_t(i * 2 + c)] = m_want[size_t(i * 2 + c)] * (1 - u) + in[(best + i) * 2 + c] * u;
    }
    m_prev = aim - m_search + best;
    m_k = k;
}

void Stretch::read(int64_t pos, int frames, double *out)
{
    while (frames > 0) {
        const int64_t k = pos >= 0 ? pos / m_hop : -((-pos + m_hop - 1) / m_hop);
        const int from = int(pos - k * m_hop), n = std::min(frames, m_hop - from);
        block(k);
        std::copy_n(m_block.data() + from * 2, size_t(n) * 2, out);
        out += n * 2; pos += n; frames -= n;
    }
}

void Tape::read(int64_t pos, int frames, double *out)
{
    // Windowed sinc, wider when the tape runs faster: nothing folds back into the audible range.
    constexpr int kHalf = 12, kPart = 256;
    for (int done = 0, n = 0; done < frames; done += n) {
        // Parts at fixed places: the result does not depend on how it is asked for.
        const int64_t now = pos + done, part = now >= 0 ? now / kPart : -((-now + kPart - 1) / kPart);
        const int skip = int(now - part * kPart);
        n = std::min(kPart - skip, frames - done);
        const double a = m_where(double(part * kPart)), b = m_where(double((part + 1) * kPart)), each = (b - a) / kPart;
        const double pace = std::max(1.0, each), reach = kHalf * pace;
        const int64_t first = int64_t(std::floor(a + each * skip - reach)) - 1, last = int64_t(std::ceil(a + each * (skip + n) + reach)) + 1;
        m_store.resize(size_t(last - first) * 2);
        m_source.read(first, int(last - first), m_store.data());
        for (int i = 0; i < n; ++i) {
            const double at = a + each * (skip + i);
            const int64_t from = int64_t(std::ceil(at - reach)), to = int64_t(std::floor(at + reach));
            double l = 0, r = 0, sum = 0;
            const double step = 3.14159265358979 / pace, w = 1.5707963267949 / reach;
            for (int64_t k = from; k <= to; ++k) {
                const double x = (double(k) - at) * step, c = std::cos((double(k) - at) * w), g = (std::abs(x) < 1e-9 ? 1 : std::sin(x) / x) * c * c;
                l += m_store[size_t(k - first) * 2] * g; r += m_store[size_t(k - first) * 2 + 1] * g; sum += g;
            }
            out[(done + i) * 2] = l / sum; out[(done + i) * 2 + 1] = r / sum;
        }
    }
}

void Backwards::read(int64_t pos, int frames, double *out)
{
    for (int i = 0; i < frames; ++i) {
        const int64_t k = m_end - 1 - pos - i, block = k >= 0 ? k / kBlock : -((-k + kBlock - 1) / kBlock);
        if (block != m_at) { m_block.resize(kBlock * 2); m_source.read(block * kBlock, kBlock, m_block.data()); m_at = block; }
        const size_t j = size_t(k - block * kBlock) * 2;
        out[i * 2] = m_block[j]; out[i * 2 + 1] = m_block[j + 1];
    }
}

} // namespace omc
