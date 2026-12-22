// SPDX-License-Identifier: GPL-3.0-or-later
#include "AudioMixer.h"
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
        for (auto &c : t.clips) {
            const int64_t cs = p.toSamples(c.start), ce = p.toSamples(c.end());
            if (ce <= pos || cs >= pos + frames) continue;
            const auto *m = p.findMedia(c.mediaId);
            if (!m || !m->hasAudio) continue;
            auto &e = m_decoders[c.id];
            if (!e.dec || e.path != m->path || e.rate != p.sampleRate) {
                e.dec = std::make_unique<AudioDecoder>(m->path, p.sampleRate);
                e.path = m->path; e.rate = p.sampleRate;
            }
            e.used = m_tick;
            const int64_t a = std::max(pos, cs), b = std::min(pos + frames, ce);
            const int n = int(b - a);
            m_tmp.resize(size_t(n) * 2);
            e.dec->read(p.toSamples(c.in) + a - cs, n, m_tmp.data());
            double *d = out + (a - pos) * 2;
            const bool faded = c.fadeIn > 0 || c.fadeOut > 0;
            for (int i = 0; i < n; ++i) {
                double g = c.volume;
                if (faded) g *= c.fadeGain(double(a + i) * perSample);
                d[i * 2] += m_tmp[size_t(i) * 2] * g;
                d[i * 2 + 1] += m_tmp[size_t(i) * 2 + 1] * g;
            }
        }
    }
    for (int i = 0; i < frames * 2; ++i) out[i] = std::clamp(out[i], -1.0, 1.0);
    while (m_decoders.size() > 24)
        m_decoders.erase(std::min_element(m_decoders.begin(), m_decoders.end(), [](auto &a, auto &b) { return a.second.used < b.second.used; }));
}

} // namespace omc
