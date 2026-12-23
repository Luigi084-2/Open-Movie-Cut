// SPDX-License-Identifier: GPL-3.0-or-later
#include "LiveEngine.h"
#include "engine/Encoder.h"
#include "engine/Exporter.h"
#include "media/AudioMixer.h"
#include "media/SoundFx.h"
#include "render/Layout.h"
#include <QPainter>
#include <chrono>
#include <cmath>
#include <deque>

namespace omc {

static constexpr int kRate = AudioInput::kRate;
static constexpr int64_t kSoundDelay = 30'000;       // us; with a block of 10 ms, the age of the sound that leaves an input

// Encoders and their threads. Alive as long as something is sent or recorded.
struct LiveEngine::Encoding {
    int w, h, fps;
    VideoEncoder video;
    ff::Codec audio[2];                              // compressed for the servers, chosen by the user for the file
    int sounds = 1;
    std::mutex mutex;                                // queue and sinks
    std::condition_variable cv;
    struct Picture { QImage image; int64_t n; };
    std::deque<Picture> queue;
    bool end = false;
    std::atomic<bool> wantKey{true}, broken{false};
    struct Out { std::shared_ptr<Sink> sink; int sound; };
    std::vector<Out> outs;
    std::thread thread;
    int64_t firstPicture = -1, firstSample = -1;
    std::vector<double> pending[2]; int64_t pendingAt[2] = {-1, -1};

    ~Encoding() { finish(); }
    void finish() // the last pictures go out, then the sinks are let go
    {
        { std::lock_guard l(mutex); end = true; }
        cv.notify_all();
        if (thread.joinable()) thread.join();
        std::lock_guard l(mutex);
        outs.clear();
    }

    static ff::Codec soundEncoder(bool lossless, int kbps, QString *error)
    {
        const AVCodec *e = avcodec_find_encoder_by_name(lossless ? "flac" : "aac");
        ff::Codec c(avcodec_alloc_context3(e));
        c->sample_rate = kRate; c->time_base = {1, kRate};
        c->sample_fmt = lossless ? AV_SAMPLE_FMT_S32 : AV_SAMPLE_FMT_FLTP;
        if (lossless) c->bits_per_raw_sample = 24; else c->bit_rate = kbps * 1000;
        av_channel_layout_default(&c->ch_layout, 2);
        c->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        if (const int r = avcodec_open2(c.get(), e, nullptr); r < 0) { if (error) *error = ff::err(r); return {}; }
        return c;
    }

    void send(AVCodecContext *c, int kind) // kind: -1 picture, 0 and 1 sound
    {
        ff::Packet p(av_packet_alloc());
        while (avcodec_receive_packet(c, p.get()) >= 0) {
            std::lock_guard l(mutex);
            for (auto &o : outs) if (kind < 0 || o.sound == kind) o.sink->push(p.get(), kind < 0);
            av_packet_unref(p.get());
        }
    }

    void run()
    {
        PictureConverter conv(w, h, video.swFormat, 0);
        for (;;) {
            Picture p;
            {
                std::unique_lock l(mutex);
                cv.wait(l, [&] { return end || !queue.empty(); });
                if (queue.empty()) break;
                p = std::move(queue.front());
                queue.pop_front();
            }
            ff::Frame f = conv(p.image, p.n);
            if (!f) { broken = true; continue; }
            if (wantKey.exchange(false)) f->pict_type = AV_PICTURE_TYPE_I;
            if (video.send(f.get()) < 0) { broken = true; continue; }
            send(video.ctx.get(), -1);
        }
        video.send(nullptr);
        send(video.ctx.get(), -1);
    }

    void sound(const double *in, int frames, int64_t at) // from the sound thread
    {
        for (int k = 0; k < sounds; ++k) {
            auto &q = pending[k];
            if (pendingAt[k] < 0) pendingAt[k] = at;
            q.insert(q.end(), in, in + frames * 2);
            AVCodecContext *c = audio[k].get();
            const size_t n = size_t(c->frame_size > 0 ? c->frame_size : 4096);
            SampleWriter w{c->sample_fmt, k == 1 && c->codec_id == AV_CODEC_ID_FLAC ? 24 : 32};
            while (q.size() >= n * 2) {
                ff::Frame f(av_frame_alloc());
                f->format = c->sample_fmt; f->sample_rate = kRate; f->nb_samples = int(n);
                av_channel_layout_copy(&f->ch_layout, &c->ch_layout);
                if (av_frame_get_buffer(f.get(), 0) < 0) return;
                w.write(f.get(), q.data(), int(n));
                f->pts = pendingAt[k]; pendingAt[k] += int64_t(n);
                q.erase(q.begin(), q.begin() + ptrdiff_t(n * 2));
                if (avcodec_send_frame(c, f.get()) >= 0) send(c, k);
            }
        }
    }
};

namespace {
// Things the picture thread remembers between two frames.
struct Cache { QHash<QString, std::shared_ptr<const Lut>> luts; };
double toGain(double db) { return db <= -60 ? 0 : std::pow(10.0, db / 20); }
}

LiveEngine::LiveEngine(QObject *parent, bool devices) : QObject(parent), m_devices(devices), m_setup(std::make_shared<LiveSetup>(LiveSetup::createDefault()))
{
    m_scene = m_setup->scenes.front().id;
    m_start = liveNow() + 20'000;
    m_check.setInterval(1000);                       // a window that comes back, a microphone plugged in
    connect(&m_check, &QTimer::timeout, this, [this] { sync(); });
    m_check.start();
    m_video = std::thread([this] { pictures(); });
    m_audio = std::thread([this] { sound(); });
}

LiveEngine::~LiveEngine()
{
    endLive(); endRecord();
    m_quit = true;
    m_video.join(); m_audio.join();
}

void LiveEngine::setSetup(LiveSnapshot s, Snapshot timeline)
{
    {
        std::lock_guard l(m_mutex);
        m_setup = std::move(s);
        if (timeline) m_timeline = std::move(timeline);
        if (!m_setup->scene(m_scene) && !m_setup->scenes.empty()) { m_scene = m_setup->scenes.front().id; m_previous.clear(); }
    }
    sync();
}

void LiveEngine::sync(const QString &coming)
{
    LiveSnapshot s; Snapshot tl; QString now, before;
    std::map<QString, std::shared_ptr<Feed>> feeds;
    std::map<QString, std::shared_ptr<AudioInput>> inputs;
    { std::lock_guard l(m_mutex); s = m_setup; tl = m_timeline; now = m_scene; before = m_previous; feeds = m_feeds; inputs = m_inputs; }
    std::map<QString, std::shared_ptr<Feed>> keep;
    for (auto &sc : s->scenes)
        for (auto &x : sc.sources) {
            const bool shown = (sc.id == now || sc.id == before || sc.id == coming) && x.visible;
            // Cameras stay ready in every scene: they take seconds to start; what never moves costs nothing.
            // Screens are heavy, movies have their own time.
            const bool heavy = x.kind == SourceKind::Screen || x.kind == SourceKind::Window || x.kind == SourceKind::Movie || x.kind == SourceKind::Project;
            if (!shown && heavy) continue;
            const QString k = Feed::identity(x, *s);
            if (keep.count(k)) continue;
            auto it = feeds.find(k);
            std::shared_ptr<Feed> f = it == feeds.end() ? nullptr : it->second;
            if (f && x.kind == SourceKind::Window && !f->error().isEmpty()) { // closed, perhaps opened again since
                auto &b = m_broken[k];
                if (b.second == 0) b.second = liveNow();
                else if (liveNow() - b.second > 2'000'000) { b.second = 0; f.reset(); }
            }
            keep[k] = f ? f : Feed::open(x, *s, tl);
        }
    std::map<QString, std::shared_ptr<AudioInput>> heard;
    for (auto &a : s->audio) {
        const QString k = a.id + '|' + a.device + '|' + QString::number(a.desktop);
        auto it = inputs.find(k);
        if (it != inputs.end() && (it->second->ok() || !m_devices)) heard[k] = it->second;
        else if (!m_devices) heard[k] = std::make_shared<AudioInput>(kRate);
        else {
            auto &b = m_broken[k];
            if (it == inputs.end() || liveNow() - b.second > 5'000'000) { b.second = liveNow(); heard[k] = std::make_shared<AudioInput>(a.device, a.desktop); }
            else heard[k] = it->second;
        }
    }
    std::lock_guard l(m_mutex);
    m_feeds.swap(keep); m_inputs.swap(heard);
    // What is no longer used closes after the lock: keep and heard are destroyed last.
}

void LiveEngine::show(const QString &id, bool animated)
{
    { std::lock_guard l(m_mutex); if (!m_setup->scene(id) || id == m_scene) return; }
    sync(id); // its sources are ready first: the viewers never see it half empty
    {
        std::lock_guard l(m_mutex);
        if (!m_setup->scene(id) || id == m_scene) return;
        m_previous = animated && m_setup->transitionMs > 0 && !m_setup->transition.isEmpty() ? m_scene : QString();
        m_scene = id;
        m_changed = liveNow();
    }
    sync();
}

QString LiveEngine::scene() const { std::lock_guard l(m_mutex); return m_scene; }

static const LiveSource *anySource(const LiveSetup &s, const QString &id)
{
    for (auto &sc : s.scenes) for (auto &x : sc.sources) if (x.id == id) return &x;
    return nullptr;
}
void LiveEngine::restart(const QString &id)
{
    std::shared_ptr<Feed> old; // closed after the lock
    {
        std::lock_guard l(m_mutex);
        const LiveSource *x = anySource(*m_setup, id);
        const auto it = x ? m_feeds.find(Feed::identity(*x, *m_setup)) : m_feeds.end();
        if (it != m_feeds.end()) { old = it->second; m_feeds.erase(it); }
    }
    sync();
}
QString LiveEngine::error(const QString &id) const
{
    std::lock_guard l(m_mutex);
    const LiveSource *x = anySource(*m_setup, id);
    const auto it = x ? m_feeds.find(Feed::identity(*x, *m_setup)) : m_feeds.end();
    return it == m_feeds.end() ? QString() : it->second->error();
}
QSizeF LiveEngine::size(const QString &id) const
{
    std::lock_guard l(m_mutex);
    const LiveSource *x = anySource(*m_setup, id);
    const auto it = x ? m_feeds.find(Feed::identity(*x, *m_setup)) : m_feeds.end();
    return it == m_feeds.end() ? QSizeF() : QSizeF(it->second->picture().size());
}
AudioInput *LiveEngine::input(const QString &id)
{
    std::lock_guard l(m_mutex);
    for (auto &[k, v] : m_inputs) if (k.startsWith(id + '|')) return v.get();
    return nullptr;
}

// ---------------------------------------------------------------- picture

std::vector<Item> LiveEngine::layers(const LiveSetup &s, const QString &id)
{
    std::vector<Item> out;
    const Scene *sc = s.scene(id);
    if (!sc) return out;
    const QSize size(s.width, s.height);
    for (auto &x : sc->sources) {
        if (!x.visible || x.opacity <= 0) continue;
        std::shared_ptr<Feed> f;
        { std::lock_guard l(m_mutex); if (auto it = m_feeds.find(Feed::identity(x, s)); it != m_feeds.end()) f = it->second; }
        const QImage im = f ? f->picture() : QImage();
        if (im.isNull()) continue;
        Layer l;
        const QRect r = liveCrop(x, QSizeF(im.size())).toRect();
        l.toOutput = livePlacement(x, QSizeF(im.size()), size);
        if (r == im.rect()) l.image = im;
        else { // a window on the same memory
            l.image = QImage(im.constScanLine(r.top()) + r.left() * 4, r.width(), r.height(), im.bytesPerLine(), im.format(),
                [](void *p) { delete static_cast<QImage *>(p); }, new QImage(im));
            l.toOutput = QTransform::fromTranslate(r.left(), r.top()) * l.toOutput;
        }
        l.opacity = float(x.opacity);
        if (x.key.on || !x.grade.neutral()) {
            Clip c;
            c.grade = x.grade; c.key = x.key;
            if (!x.grade.lut.isEmpty()) l.lut = loadLut(x.grade.lut);
            l.params = effectParams(c, QSizeF(r.size()), 0, 0, lutSize(l.lut.get()));
        }
        out.push_back({std::move(l), {}});
    }
    return out;
}

QImage LiveEngine::compose(const LiveSetup &s, const QString &id, QSize size) { return m_comp->compose(size, layers(s, id)); }

void LiveEngine::pictures()
{
    m_comp = Compositor::create();
    { std::lock_guard l(m_mutex); m_backend = m_comp->name(); }
    int64_t start = m_start, n = 0, lastPreview = 0;
    int fps = 0;
    std::deque<int64_t> done;
    while (!m_quit) {
        LiveSnapshot s; QString now, before; int64_t changed;
        std::shared_ptr<Encoding> enc;
        auto look = [&] { std::lock_guard l(m_mutex); s = m_setup; now = m_scene; before = m_previous; changed = m_changed; enc = m_encoding; };
        look();
        if (s->fps != fps) { fps = s->fps; n = (liveNow() - start) * fps / 1'000'000 + 1; }
        const int64_t due = start + n * 1'000'000 / fps, t0 = liveNow();
        if (due > t0) std::this_thread::sleep_for(std::chrono::microseconds(due - t0));
        else if (t0 - due > 1'000'000 / fps * 2) { // too slow: skip rather than accumulate
            const int64_t to = (t0 - start) * fps / 1'000'000;
            m_late += int(to - n);
            n = to;
        }
        look(); // again: the scene may have changed during the wait
        const int64_t begin = liveNow();
        const QSize size(s->width, s->height);
        QImage im;
        double p = before.isEmpty() || s->transitionMs <= 0 ? 1 : double(begin - changed) / 1000 / s->transitionMs;
        const TransitionDef *def = p < 1 ? findTransition(s->transition) : nullptr;
        if (def) {
            Item it;
            it.a.image = compose(*s, before, size); it.b.image = compose(*s, now, size);
            it.transition = def->shader; it.dx = float(def->dx); it.dy = float(def->dy); it.progress = float(p);
            im = m_comp->compose(size, {it});
        } else {
            im = compose(*s, now, size);
            if (!before.isEmpty()) { std::lock_guard l(m_mutex); if (m_changed == changed) m_previous.clear(); }
        }
        if (im.isNull()) { std::this_thread::sleep_for(std::chrono::milliseconds(20)); continue; }
        if (enc && enc->w == size.width() && enc->h == size.height()) {
            std::lock_guard l(enc->mutex);
            if (enc->queue.size() >= 6) ++m_dropped;
            else { enc->queue.push_back({im, n}); enc->cv.notify_one(); }
        }
        const int64_t end = liveNow();
        m_ms = m_ms * 0.95 + double(end - begin) / 1000 * 0.05;
        done.push_back(end);
        while (done.size() > 1 && end - done.front() > 2'000'000) done.pop_front();
        if (done.size() > 1) m_fps = double(done.size() - 1) * 1e6 / double(done.back() - done.front());
        if (end - lastPreview > 30'000) { lastPreview = end; emit picture(im); } // enough for the eye, light for the interface
        ++n;
    }
    m_comp.reset();
}

// ---------------------------------------------------------------- sound

void LiveEngine::sound()
{
    constexpr int kBlock = 480;
    struct Channel { SoundFx fx; std::deque<double> delay; double gain = 0; };
    std::map<QString, Channel> channels;
    std::map<QString, std::pair<std::shared_ptr<Feed>, std::unique_ptr<AudioMixer>>> movies;
    std::vector<double> one(kBlock * 2), mix(kBlock * 2);
    double limiter = 1;
    int64_t pos = 0;
    while (!m_quit) {
        const int64_t due = m_start + kSoundDelay + (pos + kBlock) * 1'000'000 / kRate, now = liveNow();
        if (due > now) { std::this_thread::sleep_for(std::chrono::microseconds(std::min<int64_t>(due - now, 20'000))); if (liveNow() < due) continue; }
        else if (now - due > 1'000'000) pos = (now - m_start - kSoundDelay) * kRate / 1'000'000 / kBlock * kBlock; // the computer slept
        LiveSnapshot s; QString scene;
        std::map<QString, std::shared_ptr<AudioInput>> inputs;
        std::map<QString, std::shared_ptr<Feed>> feeds;
        std::shared_ptr<Encoding> enc;
        { std::lock_guard l(m_mutex); s = m_setup; scene = m_scene; inputs = m_inputs; feeds = m_feeds; enc = m_encoding; }
        std::fill(mix.begin(), mix.end(), 0.0);
        QHash<QString, QPair<float, float>> peaks;
        auto add = [&](const QString &id, const Sound &fx, double db, bool muted, int delayMs) {
            Channel &c = channels[id];
            if (!fx.neutral()) c.fx.process(fx, kRate, one.data(), kBlock);
            if (const size_t want = size_t(delayMs) * kRate / 1000 * 2; want || !c.delay.empty()) {
                c.delay.insert(c.delay.end(), one.begin(), one.end());
                while (c.delay.size() < want + one.size()) c.delay.push_front(0);
                while (c.delay.size() > want + one.size()) c.delay.pop_front();
                std::copy_n(c.delay.begin(), one.size(), one.begin());
                c.delay.erase(c.delay.begin(), c.delay.begin() + ptrdiff_t(one.size()));
            }
            const double target = muted ? 0 : toGain(db);
            float pl = 0, pr = 0;
            for (int i = 0; i < kBlock; ++i) {
                c.gain += (target - c.gain) * 0.004;  // no click when a slider moves
                const double l = one[size_t(i) * 2] * c.gain, r = one[size_t(i) * 2 + 1] * c.gain;
                mix[size_t(i) * 2] += l; mix[size_t(i) * 2 + 1] += r;
                pl = std::max(pl, float(std::abs(l))); pr = std::max(pr, float(std::abs(r)));
            }
            peaks[id] = {pl, pr};
        };
        for (auto &a : s->audio) {
            const auto it = inputs.find(a.id + '|' + a.device + '|' + QString::number(a.desktop));
            if (it == inputs.end()) continue;
            it->second->read(one.data(), kBlock);
            add(a.id, a.sound, a.gain, a.muted, a.delay);
        }
        if (const Scene *sc = s->scene(scene))
            for (auto &x : sc->sources) {
                if (!x.visible || (x.kind != SourceKind::Movie && x.kind != SourceKind::Project)) continue;
                const auto it = feeds.find(Feed::identity(x, *s));
                if (it == feeds.end() || !it->second->movie()) continue;
                auto &m = movies[x.id];
                if (m.first != it->second) m = {it->second, std::make_unique<AudioMixer>()};
                const Project &p = *it->second->movie();
                const int64_t total = std::max<int64_t>(1, p.toSamples(p.duration()));
                const int64_t at = pos - (it->second->startUs() - m_start) * kRate / 1'000'000;
                if (at < 0) continue;
                m.second->mix(p, at % total, kBlock, one.data());
                add(x.id, {}, x.gain, x.muted, 0);
            }
        for (auto it = movies.begin(); it != movies.end();) if (std::none_of(feeds.begin(), feeds.end(), [&](auto &f) { return f.second == it->second.first; })) it = movies.erase(it); else ++it;
        // The sum of several inputs must not clip.
        float ml = 0, mr = 0;
        for (int i = 0; i < kBlock; ++i) {
            double &l = mix[size_t(i) * 2], &r = mix[size_t(i) * 2 + 1];
            const double top = std::max(std::abs(l), std::abs(r));
            limiter = std::min(1.0, limiter + (1 - limiter) * 0.0004);
            if (top * limiter > 0.98) limiter = 0.98 / top;
            l *= limiter; r *= limiter;
            ml = std::max(ml, float(std::abs(l))); mr = std::max(mr, float(std::abs(r)));
        }
        {
            std::lock_guard l(m_mutex);
            for (auto it = peaks.cbegin(); it != peaks.cend(); ++it) { auto &q = m_levels.channels[it.key()]; q = {std::max(q.first, it->first), std::max(q.second, it->second)}; }
            m_levels.left = std::max(m_levels.left, ml); m_levels.right = std::max(m_levels.right, mr);
        }
        if (enc) enc->sound(mix.data(), kBlock, pos);
        pos += kBlock;
    }
}

LiveLevels LiveEngine::levels() { std::lock_guard l(m_mutex); return std::exchange(m_levels, {}); }

// ---------------------------------------------------------------- outputs

bool LiveEngine::startEncoding(QString *error)
{
    if (m_encoding) return true;
    const LiveSnapshot s = m_setup;
    auto e = std::make_shared<Encoding>();
    e->w = s->width; e->h = s->height; e->fps = s->fps;
    if (const int r = e->video.open(s->encoder, e->w, e->h, {e->fps, 1}, 0, true, s->videoKbps); r < 0) {
        if (error) *error = tr("Cannot start the video encoder: %1").arg(ff::err(r));
        return false;
    }
    if (!(e->audio[0] = Encoding::soundEncoder(false, s->audioKbps, error))) return false;
    if (s->losslessSound) { if (!(e->audio[1] = Encoding::soundEncoder(true, 0, error))) return false; e->sounds = 2; }
    e->thread = std::thread([p = e.get()] { p->run(); });
    m_dropped = 0; m_late = 0;
    std::lock_guard l(m_mutex);
    m_encoding = e;
    return true;
}

void LiveEngine::stopEncodingIfIdle()
{
    if (!m_live.empty() || m_file) return;
    std::shared_ptr<Encoding> e;
    { std::lock_guard l(m_mutex); e.swap(m_encoding); }
    if (e) e->finish();
}

bool LiveEngine::goLive(const std::vector<Target> &t, QString *error)
{
    if (live() || t.empty()) return false;
    if (!m_setup->encoder.startsWith("h264") && m_setup->encoder != "libx264")
        for (auto &x : t) if (x.name == "Twitch" || x.name == "Kick" || x.name == "Facebook") { if (error) *error = tr("%1 only accepts H.264: change the encoder in the settings.").arg(x.name); return false; }
    if (!startEncoding(error)) return false;
    std::lock_guard l(m_encoding->mutex);
    for (auto &x : t) {
        auto s = std::make_shared<Sink>(x.url, x.url.startsWith("srt") || x.url.startsWith("udp") ? "mpegts" : "flv", false, m_encoding->video.ctx.get(), m_encoding->audio[0].get());
        m_live.push_back({x.name, s});
        m_encoding->outs.push_back({s, 0});
    }
    m_encoding->wantKey = true;
    return true;
}

void LiveEngine::endLive()
{
    if (m_live.empty()) return;
    {
        std::lock_guard l(m_encoding->mutex);
        std::erase_if(m_encoding->outs, [&](auto &o) { return o.sink != m_file; });
    }
    m_live.clear();
    stopEncodingIfIdle();
}

bool LiveEngine::record(const QString &path, QString *error)
{
    if (m_file || !startEncoding(error)) return false;
    const int k = m_setup->losslessSound && m_encoding->sounds == 2 ? 1 : 0;
    std::lock_guard l(m_encoding->mutex);
    m_file = std::make_shared<Sink>(path, path.endsWith(".mp4") ? "mp4" : "matroska", true, m_encoding->video.ctx.get(), m_encoding->audio[k].get());
    m_encoding->outs.push_back({m_file, k});
    m_encoding->wantKey = true;
    return true;
}

void LiveEngine::endRecord()
{
    if (!m_file) return;
    auto f = std::move(m_file);
    m_file.reset();
    if (m_live.empty()) stopEncodingIfIdle(); // the last pictures leave the encoder before the file closes
    else { std::lock_guard l(m_encoding->mutex); std::erase_if(m_encoding->outs, [&](auto &o) { return o.sink == f; }); }
    const QString path = f->url();
    f->close();
    const QString e = f->stats().state == Sink::State::Failed ? f->stats().error : QString();
    f.reset();
    emit recorded(path, e);
}

LiveStats LiveEngine::stats()
{
    LiveStats s;
    s.fps = m_fps; s.renderMs = m_ms; s.late = m_late; s.dropped = m_dropped;
    for (auto &[n, k] : m_live) s.live.push_back({n, k->stats()});
    if (m_file) s.record = m_file->stats();
    return s;
}

} // namespace omc
