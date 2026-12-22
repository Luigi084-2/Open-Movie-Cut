// SPDX-License-Identifier: GPL-3.0-or-later
#include "Playback.h"
#include "media/AudioMixer.h"
#include "media/Proxies.h"
#include "render/FrameRenderer.h"
#include <chrono>
#include <cmath>
#define MA_NO_ENCODING
#define MA_NO_DECODING
#define MA_NO_GENERATION
#define MA_NO_ENGINE
#define MA_NO_NODE_GRAPH
#define MA_NO_RESOURCE_MANAGER
#include "miniaudio.h"

namespace omc {

using Clock = std::chrono::steady_clock;
static int64_t nowUs() { return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch()).count(); }

// Lock-free ring buffer between the mixer thread and the sound card callback.
struct Playback::Audio {
    const int rate;
    const bool exclusive;
    const uint64_t kFrames; // power of two, 340 to 680 ms
    std::vector<float> ring;
    std::atomic<uint64_t> written{0}, read{0};
    std::atomic<uint64_t> played{0};
    std::atomic<int64_t> stamp{0};
    std::atomic<bool> stop{false};
    std::atomic<float> peakL{0}, peakR{0};
    ma_device device{};
    bool ok = false;

    static void callback(ma_device *d, void *out, const void *, ma_uint32 n)
    {
        auto *a = static_cast<Audio *>(d->pUserData);
        auto *o = static_cast<float *>(out);
        const uint64_t r = a->read.load(std::memory_order_relaxed);
        const uint64_t avail = a->written.load(std::memory_order_acquire) - r;
        const uint32_t k = uint32_t(std::min<uint64_t>(n, avail));
        float pl = 0, pr = 0;
        for (uint32_t i = 0; i < k; ++i) {
            const uint64_t j = ((r + i) % a->kFrames) * 2;
            o[i * 2] = a->ring[j]; o[i * 2 + 1] = a->ring[j + 1];
            pl = std::max(pl, std::abs(o[i * 2])); pr = std::max(pr, std::abs(o[i * 2 + 1]));
        }
        std::fill(o + k * 2, o + n * 2, 0.f);
        a->read.store(r + k, std::memory_order_release);
        // On underrun the clock waits for the mixer, so sound and picture stay together.
        a->played.fetch_add(k);
        a->stamp.store(nowUs());
        a->peakL = std::max(a->peakL * 0.9f, pl); a->peakR = std::max(a->peakR * 0.9f, pr);
    }
    static uint64_t ringSize(int rate) { uint64_t n = 1 << 14; while (n < uint64_t(rate) / 3) n *= 2; return n; }
    Audio(int r, bool ex) : rate(r), exclusive(ex), kFrames(ringSize(r)), ring(kFrames * 2)
    {
        ma_device_config c = ma_device_config_init(ma_device_type_playback);
        c.playback.format = ma_format_f32; c.playback.channels = 2; c.sampleRate = ma_uint32(rate);
        c.dataCallback = callback; c.pUserData = this; c.periodSizeInMilliseconds = 10;
        c.resampling.linear.lpfOrder = MA_MAX_FILTER_ORDER; // only used when the output refuses this rate
        c.playback.shareMode = exclusive ? ma_share_mode_exclusive : ma_share_mode_shared;
        ok = ma_device_init(nullptr, &c, &device) == MA_SUCCESS; // falls back to a silent device by itself
        if (exclusive && (!ok || device.pContext->backend == ma_backend_null)) {
            if (ok) ma_device_uninit(&device);
            c.playback.shareMode = ma_share_mode_shared;
            ok = ma_device_init(nullptr, &c, &device) == MA_SUCCESS;
        }
    }
    ~Audio() { if (ok) ma_device_uninit(&device); }
};

Playback::Playback(std::function<Snapshot()> src, QObject *parent) : QObject(parent), m_source(std::move(src))
{
    m_render = std::thread([this] { renderLoop(); });
    m_timer.setTimerType(Qt::PreciseTimer);
    m_timer.setInterval(4);
    connect(&m_timer, &QTimer::timeout, this, &Playback::tick);
}

Playback::~Playback()
{
    m_playing = false;
    stopAudio();
    { std::lock_guard l(m_mutex); m_quit = true; m_dirty = true; }
    m_cv.notify_all();
    m_render.join();
}

QString Playback::backend() const { std::lock_guard l(m_mutex); return m_backend; }

QSize Playback::outSize(const Project &p) const
{
    const int h = m_height ? std::min(m_height.load(), p.height) : p.height;
    return {std::max(2, int(std::lround(double(p.width) * h / p.height)) & ~1), std::max(2, h & ~1)};
}

void Playback::setPreviewHeight(int h) { m_height = h; refresh(); }

void Playback::refresh()
{
    {
        std::lock_guard l(m_mutex);
        m_dirty = true;
        ++m_generation;
        if (m_playing) { m_ready.clear(); m_next = int64_t(clockFrame()) + 1; }
    }
    m_cv.notify_all();
}

void Playback::seek(qint64 f)
{
    f = std::max<qint64>(0, f);
    const bool was = m_playing;
    if (was) { stopAudio(); }
    {
        std::lock_guard l(m_mutex);
        m_position = f; m_want = f; m_dirty = true;
        ++m_generation;
        m_ready.clear();
        m_next = f; m_startFrame = f;
    }
    if (was) startAudio();
    m_cv.notify_all();
    emit positionChanged(f);
}

void Playback::play()
{
    if (m_playing) return;
    const auto p = m_source();
    if (p->duration() <= 0) return;
    if (m_position >= p->duration()) seek(0);
    if (!m_audio || m_audio->rate != p->sampleRate || m_audio->exclusive != m_exclusive) {
        m_audio.reset(); // an exclusive device must be released first
        m_audio = std::make_unique<Audio>(p->sampleRate, m_exclusive);
        emit outputReady(!m_audio->ok || m_audio->device.pContext->backend == ma_backend_null ? QString()
            : QString("%1 kHz").arg(m_audio->device.playback.internalSampleRate / 1000.0));
    }
    m_startFrame = m_position.load();
    startAudio();
    {
        std::lock_guard l(m_mutex);
        m_next = m_startFrame.load();
        m_ready.clear();
        ++m_generation;
        m_playing = true; // last: the renderer only reads the clock from now on
    }
    m_cv.notify_all();
    m_timer.start();
    emit playingChanged(true);
}

void Playback::pause()
{
    if (!m_playing) return;
    m_playing = false;
    m_timer.stop();
    stopAudio();
    { std::lock_guard l(m_mutex); m_want = m_position; m_dirty = true; m_ready.clear(); ++m_generation; }
    m_cv.notify_all();
    emit levels(0, 0);
    emit playingChanged(false);
}

void Playback::startAudio()
{
    auto &a = *m_audio;
    a.stop = false;
    a.written = 0; a.read = 0; a.played = 0;
    a.stamp = nowUs();
    const auto p = m_source();
    m_mix = std::thread([this, s = p->toSamples(m_startFrame)] { audioLoop(s); });
    // Let the mixer get slightly ahead before opening the tap.
    for (int i = 0; i < 50 && a.written < uint64_t(a.rate) / 20; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    if (a.ok) ma_device_start(&a.device);
}

void Playback::stopAudio()
{
    if (!m_audio) return;
    if (m_audio->ok) ma_device_stop(&m_audio->device);
    m_audio->stop = true;
    if (m_mix.joinable()) m_mix.join();
    m_audio->played = 0;
    m_audio->stamp = nowUs();
}

void Playback::audioLoop(int64_t pos)
{
    AudioMixer mixer;
    auto &a = *m_audio;
    const int n = a.rate / 96;
    std::vector<double> buf(size_t(n) * 2);
    while (!a.stop) {
        const uint64_t w = a.written.load(std::memory_order_relaxed);
        if (a.kFrames - (w - a.read.load(std::memory_order_acquire)) < uint64_t(n)) { std::this_thread::sleep_for(std::chrono::milliseconds(3)); continue; }
        const auto p = m_source(); // a fresh snapshot each time: volume edits are heard live
        if (p->sampleRate == a.rate) mixer.mix(*p, pos, n, buf.data());
        else std::fill(buf.begin(), buf.end(), 0.0); // the rate was just changed
        for (int i = 0; i < n; ++i) {
            const uint64_t j = ((w + uint64_t(i)) % a.kFrames) * 2;
            a.ring[j] = float(buf[size_t(i) * 2]); a.ring[j + 1] = float(buf[size_t(i) * 2 + 1]);
        }
        a.written.store(w + uint64_t(n), std::memory_order_release);
        pos += n;
    }
}

double Playback::clockFrame() const
{
    if (!m_audio) return double(m_startFrame);
    const auto p = m_source();
    const double since = double(nowUs() - m_audio->stamp) / 1e6;
    // Interpolate between two callbacks (or free-run without any sound device).
    const double t = m_audio->ok ? double(m_audio->played) / m_audio->rate + std::min(since, 0.03) : since;
    return double(m_startFrame) + t * p->fps.value();
}

void Playback::tick()
{
    const auto p = m_source();
    const int64_t f = int64_t(clockFrame());
    if (f >= p->duration()) { const auto end = p->duration(); pause(); seek(end); return; }
    QImage show;
    int64_t shown = -1;
    {
        std::lock_guard l(m_mutex);
        while (!m_ready.empty() && m_ready.front().frame <= f) {
            show = std::move(m_ready.front().image); shown = m_ready.front().frame;
            m_ready.pop_front();
        }
    }
    if (shown >= 0) { m_cv.notify_all(); emit frameReady(show, shown); }
    if (f != m_position) {
        m_position = f;
        emit positionChanged(f);
        emit levels(m_audio->peakL, m_audio->peakR);
    }
}

void Playback::renderLoop()
{
    FrameRenderer r;
    { std::lock_guard l(m_mutex); m_backend = r.backend(); }
    emit backendReady(r.backend());
    std::unique_lock l(m_mutex);
    while (!m_quit) {
        int64_t f;
        const bool play = m_playing;
        if (play) {
            // Up to 256 MB of pictures in advance: 24 in 720p, 3 in 8K.
            const size_t bytes = m_ready.empty() ? 0 : size_t(m_ready.front().image.sizeInBytes());
            if (m_ready.size() >= std::clamp<size_t>(bytes ? (size_t(256) << 20) / bytes : 24, 3, 24)) { m_cv.wait_for(l, std::chrono::milliseconds(20)); continue; }
            const int64_t now = int64_t(clockFrame());
            if (m_next < now) m_next = now + 1; // too slow: skip ahead
            f = m_next++;
        } else {
            if (!m_dirty) { m_cv.wait(l); continue; }
            m_dirty = false;
            f = m_want;
        }
        const uint64_t gen = m_generation;
        l.unlock();
        const auto p = m_source();
        QImage im;
        if (!play || f < p->duration()) {
            r.setUseProxies(m_height > 0 && m_height <= Proxies::kSide);
            r.setQuality(Quality::Draft);
            im = r.render(*p, f, outSize(*p));
        }
        else std::this_thread::sleep_for(std::chrono::milliseconds(5));
        l.lock();
        if (im.isNull()) continue;
        if (play) { if (gen == m_generation) m_ready.push_back({f, im}); }
        else if (!m_playing) { // scrubbing shows every finished picture
            l.unlock();
            emit frameReady(im, f);
            if (r.sawObjects()) { // then a finer one, as long as nothing moves
                r.setQuality(Quality::Preview, &m_dirty);
                im = m_dirty ? QImage() : r.render(*p, f, outSize(*p));
                if (!m_dirty && !im.isNull()) emit frameReady(im, f);
            }
            l.lock();
        }
    }
}

} // namespace omc
