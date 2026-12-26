// SPDX-License-Identifier: GPL-3.0-or-later
#include "AudioMixer.h"
#include "core/Curves.h"
#include "core/Edit.h"
#include "core/Retime.h"
#include <algorithm>
#include <cmath>

namespace omc {

struct AudioMixer::Nested : SoundSource {
    AudioMixer mixer;
    Project p;
    void read(int64_t pos, int n, double *out) override { mixer.mix(p, pos, n, out, false); }
};

void AudioMixer::mix(const Project &p, int64_t pos, int frames, double *out, bool limit)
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
            if (!m || !m->hasAudio || c.still >= 0) continue;
            auto &e = m_decoders[c.id];
            const bool even = c.ramp.empty(), other = c.speed != 1 || !even, tape = other && !c.keepPitch;
            // Like a tape: the file is converted to another rate, then played at this one.
            const int rate = tape && even && !m->nest ? int(std::lround(p.sampleRate / c.speed)) : p.sampleRate;
            const QString path = m->nest ? "nest:" + m->id : m->path;
            if (!e.dec || e.path != path || e.rate != rate || e.speed != c.speed || e.mirror != c.mirror || e.pitch != c.keepPitch || !(e.ramp == c.ramp) || e.fps != p.fps) {
                e.slow.reset(); e.back.reset(); e.nested = nullptr;
                if (m->nest) { auto n = std::make_unique<Nested>(); e.nested = n.get(); e.dec = std::move(n); }
                else e.dec = std::make_unique<AudioDecoder>(m->path, rate);
                e.last = e.dec.get();
                if (c.mirror >= 0) { e.back = std::make_unique<Backwards>(*e.last, std::llround((c.mirror + m->lastPicture()) * rate)); e.last = e.back.get(); }
                if (other && (!tape || rate == p.sampleRate)) {
                    auto where = [r = Retime(c), perSample, k = c.speed / perSample](double n) { return r.source(n * perSample) * k; };
                    if (tape) e.slow = std::make_unique<Tape>(*e.last, where); else e.slow = std::make_unique<Stretch>(*e.last, rate, where);
                    e.last = e.slow.get();
                }
                e.path = path; e.rate = rate; e.speed = c.speed; e.mirror = c.mirror; e.pitch = c.keepPitch; e.ramp = c.ramp; e.fps = p.fps; e.next = INT64_MIN;
            }
            if (e.nested) { e.nested->p = p; e.nested->p.tracks = *m->nest; }
            auto read = [&e](int64_t pos, int n, double *to) { e.last->read(pos, n, to); };
            e.used = m_tick;
            const int64_t a = std::max(pos, first), b = std::min(pos + frames, ce), src = p.toSamples(c.in) - cs;
            const int n = int(b - a);
            bool moving = false; // are the sound settings themselves animated?
            for (auto &[id, k] : c.curves) moving |= id != "volume";
            const bool gliding = c.curves.count("volume");
            auto process = [&](int64_t at, double *buf, int len) {
                if (!moving) { e.fx.process(c.sound, p.sampleRate, buf, len); return; }
                constexpr int step = 512; // on fixed places, whatever the size of the blocks asked for
                for (int i = 0; i < len;) {
                    const int64_t slot = (at + i) / step;
                    const int l = int(std::min<int64_t>(len - i, (slot + 1) * step - at - i));
                    Sound now = clipAt(c, double(slot * step) * perSample).sound;
                    // A filter that is animated never switches off completely: that would click.
                    for (size_t b = 0; b < 5; ++b) if (now.eq[b] == 0 && c.curves.count(QString("eq%1").arg(b))) now.eq[b] = 0.001;
                    if (now.reverb <= 0 && c.curves.count("reverb")) now.reverb = 1e-5;
                    if (now.lowCut <= 0 && c.curves.count("lowCut")) now.lowCut = 5;
                    if (now.highCut <= 0 && c.curves.count("highCut")) now.highCut = 20000;
                    e.fx.process(now, p.sampleRate, buf + size_t(i) * 2, l);
                    i += l;
                }
            };
            if (!c.sound.neutral() || moving) {
                if (a != e.next) { // jumped here: let filters and reverb settle on what comes before
                    e.fx.reset();
                    const int64_t from = std::max(first, a - (c.sound.reverb > 0 || c.curves.count("reverb") ? p.sampleRate : p.sampleRate / 4));
                    for (int64_t s = from; s < a; s += 4096) {
                        const int len = int(std::min<int64_t>(4096, a - s));
                        m_tmp.resize(size_t(len) * 2);
                        read(src + s, len, m_tmp.data());
                        process(s, m_tmp.data(), len);
                    }
                }
                e.next = b;
            }
            m_tmp.resize(size_t(n) * 2);
            read(src + a, n, m_tmp.data());
            process(a, m_tmp.data(), n);
            double *d = out + (a - pos) * 2;
            const bool faded = c.fadeIn > 0 || c.fadeOut > 0;
            for (int i = 0; i < n; ++i) {
                const double f = double(a + i) * perSample;
                double g = gliding ? curveAt(c.curves.at("volume"), double(c.in) + f - double(c.start)) : c.volume;
                if (faded) g *= c.fadeGain(std::clamp(f, double(c.start), double(c.end())));
                // Equal power: the level stays constant through a crossfade.
                if (in.valid()) g *= std::sin(std::clamp((f - double(in.start)) / double(in.length), 0.0, 1.0) * 1.5707963267948966);
                if (tail.valid()) g *= std::cos(std::clamp((f - double(tail.start)) / double(tail.length), 0.0, 1.0) * 1.5707963267948966);
                d[i * 2] += m_tmp[size_t(i) * 2] * g;
                d[i * 2 + 1] += m_tmp[size_t(i) * 2 + 1] * g;
            }
        }
    }
    if (limit) {
    // Peak limiter. Samples are only touched when the sum would clip.
    if (pos != m_next) m_limiter = 0;
    m_next = pos + frames;
    const double rel = std::exp(-1.0 / (0.12 * p.sampleRate));
    for (int i = 0; i < frames; ++i) {
        double &l = out[i * 2], &r = out[i * 2 + 1];
        m_limiter = std::max(std::max(std::abs(l), std::abs(r)), m_limiter * rel);
        if (m_limiter > 1) { l /= m_limiter; r /= m_limiter; }
    }
    }
    while (m_decoders.size() > 24)
        m_decoders.erase(std::min_element(m_decoders.begin(), m_decoders.end(), [](auto &a, auto &b) { return a.second.used < b.second.used; }));
}

} // namespace omc
