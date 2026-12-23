// SPDX-License-Identifier: GPL-3.0-or-later
#include "AudioMixer.h"
#include "core/Edit.h"
#include <algorithm>
#include <cmath>

namespace omc {

void AudioMixer::mix(const Project &p, int64_t pos, int frames, double *out)
{
    std::fill_n(out, size_t(frames) * 2, 0.0);
    ++m_tick;
    const double perSample = double(p.fps.num) / p.fps.den / p.sampleRate;
    for (auto &t : p.tracks) {
        if (t.video || t.muted) continue;
        for (size_t k = 0; k < t.clips.size(); ++k) {
            const Clip &c = t.clips[k];
            // Crossfades reach beyond the cut, into the unused part of the files.
            const auto in = edit::transitionSpan(t, k, edit::Edge::Left), end = edit::transitionSpan(t, k, edit::Edge::Right);
            const auto next = k + 1 < t.clips.size() ? edit::transitionSpan(t, k + 1, edit::Edge::Left) : edit::Span{};
            const auto tail = next.cut ? next : end;
            const int64_t cs = p.toSamples(c.start), first = in.cut ? p.toSamples(in.start) : cs, ce = next.cut ? p.toSamples(next.start + next.length) : p.toSamples(c.end());
            if (ce <= pos || first >= pos + frames) continue;
            const auto *m = p.findMedia(c.mediaId);
            if (!m || !m->hasAudio) continue;
            auto &e = m_decoders[c.id];
            const bool other = c.speed != 1, tape = other && !c.keepPitch;
            // Like a tape: the file is converted to another rate, then played at this one.
            const int rate = tape ? int(std::lround(p.sampleRate / c.speed)) : p.sampleRate;
            if (!e.dec || e.path != m->path || e.rate != rate || e.speed != c.speed || (other && !tape) != bool(e.slow)) {
                e.slow.reset();
                e.dec = std::make_unique<AudioDecoder>(m->path, rate);
                if (other && !tape) e.slow = std::make_unique<Stretch>(*e.dec, rate, c.speed);
                e.path = m->path; e.rate = rate; e.speed = c.speed; e.next = INT64_MIN;
            }
            auto read = [&e](int64_t pos, int n, double *to) { if (e.slow) e.slow->read(pos, n, to); else e.dec->read(pos, n, to); };
            e.used = m_tick;
            const int64_t a = std::max(pos, first), b = std::min(pos + frames, ce), src = p.toSamples(c.in) - cs;
            const int n = int(b - a);
            if (!c.sound.neutral()) {
                if (a != e.next) { // jumped here: let filters and reverb settle on what comes before
                    e.fx.reset();
                    const int64_t from = std::max(first, a - (c.sound.reverb > 0 ? p.sampleRate : p.sampleRate / 4));
                    for (int64_t s = from; s < a; s += 4096) {
                        const int len = int(std::min<int64_t>(4096, a - s));
                        m_tmp.resize(size_t(len) * 2);
                        read(src + s, len, m_tmp.data());
                        e.fx.process(c.sound, p.sampleRate, m_tmp.data(), len);
                    }
                }
                e.next = b;
            }
            m_tmp.resize(size_t(n) * 2);
            read(src + a, n, m_tmp.data());
            e.fx.process(c.sound, p.sampleRate, m_tmp.data(), n);
            double *d = out + (a - pos) * 2;
            const bool faded = c.fadeIn > 0 || c.fadeOut > 0;
            for (int i = 0; i < n; ++i) {
                double g = c.volume;
                const double f = double(a + i) * perSample;
                if (faded) g *= c.fadeGain(std::clamp(f, double(c.start), double(c.end())));
                // Equal power: the level stays constant through a crossfade.
                if (in.valid()) g *= std::sin(std::clamp((f - double(in.start)) / double(in.length), 0.0, 1.0) * 1.5707963267948966);
                if (tail.valid()) g *= std::cos(std::clamp((f - double(tail.start)) / double(tail.length), 0.0, 1.0) * 1.5707963267948966);
                d[i * 2] += m_tmp[size_t(i) * 2] * g;
                d[i * 2 + 1] += m_tmp[size_t(i) * 2 + 1] * g;
            }
        }
    }
    // Peak limiter. Samples are only touched when the sum would clip.
    if (pos != m_next) m_limiter = 0;
    m_next = pos + frames;
    const double rel = std::exp(-1.0 / (0.12 * p.sampleRate));
    for (int i = 0; i < frames; ++i) {
        double &l = out[i * 2], &r = out[i * 2 + 1];
        m_limiter = std::max(std::max(std::abs(l), std::abs(r)), m_limiter * rel);
        if (m_limiter > 1) { l /= m_limiter; r /= m_limiter; }
    }
    while (m_decoders.size() > 24)
        m_decoders.erase(std::min_element(m_decoders.begin(), m_decoders.end(), [](auto &a, auto &b) { return a.second.used < b.second.used; }));
}

} // namespace omc
