// SPDX-License-Identifier: GPL-3.0-or-later
#include "Proxies.h"
#include "Media.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <cmath>
#include <mutex>

namespace omc {

static std::mutex g_mutex;
static QHash<QString, QString> g_ready; // media -> proxy

Proxies::Proxies(QObject *parent) : QObject(parent)
{
    m_pool.setMaxThreadCount(1); // each job already uses every core
    m_pool.setThreadPriority(QThread::LowPriority);
}

Proxies::~Proxies() { m_quit = true; m_pool.clear(); m_pool.waitForDone(); }

QString Proxies::folder() { return QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/proxies"; }

QString Proxies::find(const QString &media) { std::lock_guard l(g_mutex); return g_ready.value(media); }

bool Proxies::wanted(const MediaItem &m)
{
    // Above 4K30 worth of pixels per second, or anything larger than 4K.
    const double px = double(m.width) * m.height;
    return m.kind == MediaKind::Video && (px > 9e6 || px * m.fps.value() > 2.6e8);
}

QString Proxies::fileFor(const QString &media)
{
    const QFileInfo f(media); // a modified source gets a new proxy
    const QByteArray key = media.toUtf8() + '|' + QByteArray::number(f.size()) + '|' + QByteArray::number(f.lastModified().toMSecsSinceEpoch());
    return folder() + '/' + QString::fromLatin1(QCryptographicHash::hash(key, QCryptographicHash::Sha1).toHex()) + ".mp4";
}

void Proxies::setEnabled(bool on)
{
    m_enabled = on;
    if (on) return;
    ++m_run; // stops the current job
    m_pool.clear();
    m_progress.clear();
    { std::lock_guard l(g_mutex); g_ready.clear(); }
    emit ready();
}

void Proxies::clear()
{
    const bool on = m_enabled;
    setEnabled(false);
    m_pool.waitForDone();
    QDir(folder()).removeRecursively();
    m_failed.clear();
    m_enabled = on;
}

void Proxies::update(const Project &p)
{
    if (!m_enabled) return;
    bool found = false;
    for (auto &m : p.media) {
        if (!wanted(m) || m_progress.contains(m.path) || m_failed.contains(m.path) || !find(m.path).isEmpty() || !QFileInfo::exists(m.path)) continue;
        const QString target = fileFor(m.path);
        if (QFileInfo::exists(target)) { std::lock_guard l(g_mutex); g_ready[m.path] = target; found = true; continue; }
        m_progress[m.path] = 0;
        m_pool.start([this, target, path = m.path, d = m.duration, run = m_run.load()] {
            int last = -1;
            auto live = [&] { return !m_quit && run == m_run; };
            const bool ok = live() && build(path, target, d, [&](double x) {
                if (const int pc = int(x * 100); pc != last) {
                    last = pc;
                    QMetaObject::invokeMethod(this, [this, path, pc] { if (m_progress.contains(path)) { m_progress[path] = pc; emit progressed(); } }, Qt::QueuedConnection);
                }
                return live();
            });
            if (!live()) return;
            QMetaObject::invokeMethod(this, [this, path, target, ok, run] {
                if (run != m_run) return;
                m_progress.remove(path);
                if (ok) { std::lock_guard l(g_mutex); g_ready[path] = target; }
                else { m_failed.insert(path); } // the preview simply keeps using the original
                emit ready();
            }, Qt::QueuedConnection);
        });
    }
    if (found) emit ready();
}

bool Proxies::build(const QString &source, const QString &target, double duration, const std::function<bool(double)> &progress)
{
    VideoDecoder dec(source);
    QImage im; double t = 0;
    MediaItem info;
    if (!dec.valid() || !probeMedia(source, info, nullptr)) return false;
    const QSize box = info.width >= info.height ? QSize(kSide * 4, kSide) : QSize(kSide, kSide * 4);
    if (!dec.next(im, t, box)) return false;
    const int w = im.width() & ~1, h = im.height() & ~1;
    QDir().mkpath(QFileInfo(target).absolutePath());
    const QString tmp = target + ".part";
    const QByteArray url = tmp.toUtf8();
    bool ok = false;
    {
        AVFormatContext *raw = nullptr;
        avformat_alloc_output_context2(&raw, nullptr, "mp4", url.constData());
        if (!raw) return false;
        std::unique_ptr<AVFormatContext, void (*)(AVFormatContext *)> f(raw, [](AVFormatContext *c) { if (c->pb) avio_closep(&c->pb); avformat_free_context(c); });
        const AVCodec *enc = avcodec_find_encoder_by_name("libx264");
        if (!enc) return false;
        ff::Codec c(avcodec_alloc_context3(enc));
        c->width = w; c->height = h; c->pix_fmt = AV_PIX_FMT_YUV420P;
        c->time_base = {1, 90000}; c->framerate = {info.fps.num, info.fps.den};
        c->gop_size = 15; c->max_b_frames = 0; // short groups: scrubbing is immediate
        c->colorspace = AVCOL_SPC_BT709; c->color_range = AVCOL_RANGE_MPEG;
        c->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        av_opt_set(c->priv_data, "preset", "superfast", 0);
        av_opt_set(c->priv_data, "tune", "fastdecode", 0);
        av_opt_set(c->priv_data, "crf", "21", 0);
        if (avcodec_open2(c.get(), enc, nullptr) < 0 || avio_open(&f->pb, url.constData(), AVIO_FLAG_WRITE) < 0) return false;
        auto *st = avformat_new_stream(f.get(), nullptr);
        avcodec_parameters_from_context(st->codecpar, c.get());
        st->time_base = c->time_base;
        if (avformat_write_header(f.get(), nullptr) < 0) return false;
        auto sws = ff::makeSws(im.width(), im.height(), AV_PIX_FMT_RGBA, w, h, AV_PIX_FMT_YUV420P, 0, SWS_BILINEAR | SWS_ACCURATE_RND);
        if (!sws) return false;
        sws_setColorspaceDetails(sws.get(), sws_getCoefficients(SWS_CS_DEFAULT), 1, sws_getCoefficients(SWS_CS_ITU709), 0, 0, 1 << 16, 1 << 16);
        ff::Packet pkt(av_packet_alloc());
        const int64_t step = std::max<int64_t>(1, std::llround(90000 / info.fps.value()));
        int e = 0;
        auto drain = [&] {
            while (e >= 0) {
                const int r = avcodec_receive_packet(c.get(), pkt.get());
                if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) return;
                if (r < 0) { e = r; return; }
                pkt->stream_index = 0;
                if (!pkt->duration) pkt->duration = step; // without it, players drop the last picture
                av_packet_rescale_ts(pkt.get(), c->time_base, st->time_base);
                e = av_interleaved_write_frame(f.get(), pkt.get());
            }
        };
        int64_t last = -1;
        bool go = true, more = true;
        while (go && more && e >= 0) {
            ff::Frame y(av_frame_alloc());
            y->format = AV_PIX_FMT_YUV420P; y->width = w; y->height = h;
            if (av_frame_get_buffer(y.get(), 0) < 0) return false;
            const uint8_t *src[4] = {im.constBits()};
            const int stride[4] = {int(im.bytesPerLine())};
            sws_scale(sws.get(), src, stride, 0, im.height(), y->data, y->linesize);
            y->pts = std::max(last + 1, int64_t(std::llround(t * 90000)));
            last = y->pts;
            e = avcodec_send_frame(c.get(), y.get());
            drain();
            go = progress(std::clamp(t / std::max(0.01, duration), 0.0, 1.0));
            more = dec.next(im, t, box);
        }
        if (go && e >= 0) { e = avcodec_send_frame(c.get(), nullptr); drain(); }
        ok = go && e >= 0 && av_write_trailer(f.get()) >= 0;
    }
    if (ok) ok = QFile::rename(tmp, target);
    if (!ok) QFile::remove(tmp);
    return ok;
}

} // namespace omc
