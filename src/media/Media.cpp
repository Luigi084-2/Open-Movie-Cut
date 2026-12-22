// SPDX-License-Identifier: GPL-3.0-or-later
#include "Media.h"
#include "Mesh.h"
#include <QCoreApplication>
#include <QFileInfo>
#include <QImageReader>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace omc {

namespace ff {

Format open(const QString &path, QString *error)
{
    AVFormatContext *c = nullptr;
    int r = avformat_open_input(&c, path.toUtf8().constData(), nullptr, nullptr);
    Format f(c);
    if (r >= 0) r = avformat_find_stream_info(f.get(), nullptr);
    if (r < 0) { if (error) *error = err(r); return {}; }
    return f;
}

int openDecoder(AVFormatContext *f, AVMediaType type, Codec &out, int threads)
{
    const AVCodec *dec = nullptr;
    const int s = av_find_best_stream(f, type, -1, -1, &dec, 0);
    if (s < 0 || !dec) return -1;
    Codec c(avcodec_alloc_context3(dec));
    if (avcodec_parameters_to_context(c.get(), f->streams[s]->codecpar) < 0) return -1;
    c->pkt_timebase = f->streams[s]->time_base;
    c->thread_count = threads;
    c->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
    if (avcodec_open2(c.get(), dec, nullptr) < 0) return -1;
    out = std::move(c);
    return s;
}

int rotationOf(const AVStream *s)
{
    const auto *sd = av_packet_side_data_get(s->codecpar->coded_side_data, s->codecpar->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
    if (!sd || sd->size < 36) return 0;
    const double a = av_display_rotation_get(reinterpret_cast<const int32_t *>(sd->data));
    if (std::isnan(a)) return 0;
    return ((int(std::lround(-a / 90)) * 90) % 360 + 360) % 360;
}

} // namespace ff

static const QSet<QString> &imageExt()
{
    static const QSet<QString> s = [] {
        QSet<QString> r;
        for (auto &f : QImageReader::supportedImageFormats()) r << QString::fromLatin1(f).toLower();
        r.remove("gif"); r.remove("pdf"); // animated GIFs are handled as video
        return r;
    }();
    return s;
}

static const QStringList kAv = {"mp4", "m4v", "mov", "mkv", "webm", "avi", "mts", "m2ts", "ts", "mpg", "mpeg", "wmv", "flv", "3gp",
    "ogv", "vob", "mxf", "gif", "y4m", "mp3", "wav", "flac", "m4a", "aac", "ogg", "opus", "wma", "aif", "aiff", "ac3", "mka",
    "alac", "caf", "w64", "rf64", "wv", "ape", "tak", "tta", "dsf", "dff", "dts", "eac3"};

bool looksLikeMedia(const QString &path)
{
    const QFileInfo fi(path);
    const auto e = fi.suffix().toLower();
    return fi.isFile() && (kAv.contains(e) || imageExt().contains(e) || isModelFile(path));
}

QString mediaFileFilter()
{
    QStringList l;
    for (auto &e : kAv) l << "*." + e;
    for (auto &e : imageExt()) l << "*." + e;
    for (auto &e : modelExtensions()) l << "*." + e;
    l.sort();
    return QCoreApplication::translate("Media", "Media files (%1);;All files (*)").arg(l.join(' '));
}

QImage loadStill(const QString &path, int maxSide)
{
    QImageReader r(path);
    r.setAutoTransform(true);
    if (const QSize s = r.size(); s.isValid() && std::max(s.width(), s.height()) > maxSide)
        r.setScaledSize(s.scaled(maxSide, maxSide, Qt::KeepAspectRatio));
    QImage i = r.read();
    return i.isNull() ? i : i.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
}

bool probeMedia(const QString &path, MediaItem &m, QString *error)
{
    m = {};
    m.id = newId();
    m.path = QFileInfo(path).absoluteFilePath();
    if (imageExt().contains(QFileInfo(path).suffix().toLower())) {
        QImageReader r(path);
        QSize s = r.size();
        if (!s.isValid()) s = r.read().size();
        if (r.transformation() & QImageIOHandler::TransformationRotate90) s.transpose();
        if (s.isEmpty()) { if (error) *error = r.errorString(); return false; }
        m.kind = MediaKind::Image; m.width = s.width(); m.height = s.height();
        return true;
    }
    if (isModelFile(path)) {
        const auto mesh = loadMesh(m.path, error);
        if (!mesh) return false;
        m.kind = MediaKind::Model;
        m.unitHeight = double(mesh->zUp ? mesh->half.z() : mesh->half.y());
        const auto &s = mesh->size;
        m.codec = QCoreApplication::translate("Media", "%1 × %2 × %3 mm · %4 triangles · %5 part(s)").arg(s.x(), 0, 'g', 4).arg(s.y(), 0, 'g', 4).arg(s.z(), 0, 'g', 4).arg(mesh->triangles).arg(mesh->parts);
        return true;
    }
    auto f = ff::open(path, error);
    if (!f) return false;
    const int v = av_find_best_stream(f.get(), AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    const int a = av_find_best_stream(f.get(), AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    m.hasAudio = a >= 0;
    if (a >= 0) {
        const auto *c = f->streams[a]->codecpar;
        const auto *d = avcodec_descriptor_get(c->codec_id);
        m.sampleRate = c->sample_rate;
        m.codec = d ? QString::fromLatin1(d->name).toUpper() : QString();
        if (m.codec.startsWith("PCM")) m.codec = "PCM";
        if (d && (d->props & AV_CODEC_PROP_LOSSLESS))
            m.bits = c->bits_per_raw_sample ? c->bits_per_raw_sample : c->bits_per_coded_sample ? c->bits_per_coded_sample : av_get_bytes_per_sample(AVSampleFormat(c->format)) * 8;
    }
    const bool cover = v >= 0 && (f->streams[v]->disposition & AV_DISPOSITION_ATTACHED_PIC);
    if (f->duration > 0) m.duration = double(f->duration) / AV_TIME_BASE;
    if (v >= 0 && !cover) {
        auto *s = f->streams[v];
        m.kind = MediaKind::Video;
        const AVRational sar = av_guess_sample_aspect_ratio(f.get(), s, nullptr);
        m.width = s->codecpar->width; m.height = s->codecpar->height;
        if (sar.num > 0 && sar.den > 0) m.width = int(std::lround(m.width * av_q2d(sar)));
        if (ff::rotationOf(s) % 180) std::swap(m.width, m.height);
        const AVRational r = av_guess_frame_rate(f.get(), s, nullptr);
        if (r.num > 0 && r.den > 0) m.fps = {r.num, r.den};
        if (s->duration > 0) m.duration = double(s->duration) * av_q2d(s->time_base);
    } else if (m.hasAudio) m.kind = MediaKind::Audio;
    else { if (error) *error = QCoreApplication::translate("Media", "No video or audio found."); return false; }
    if (m.duration <= 0) { if (error) *error = QCoreApplication::translate("Media", "Unknown duration."); return false; }
    return true;
}

// ---------------------------------------------------------------- video

VideoDecoder::VideoDecoder(const QString &path, int threads)
    : m_cur(av_frame_alloc()), m_next(av_frame_alloc()), m_pkt(av_packet_alloc()), m_threads(threads)
{
    m_fmt = ff::open(path);
    if (!m_fmt) return;
    m_stream = ff::openDecoder(m_fmt.get(), AVMEDIA_TYPE_VIDEO, m_codec, threads);
    if (m_stream < 0) return;
    for (unsigned i = 0; i < m_fmt->nb_streams; ++i)
        if (int(i) != m_stream) m_fmt->streams[i]->discard = AVDISCARD_ALL;
    auto *s = m_fmt->streams[m_stream];
    m_tb = av_q2d(s->time_base);
    m_t0 = s->start_time != AV_NOPTS_VALUE ? double(s->start_time) * m_tb : 0;
    m_rotation = ff::rotationOf(s);
    if (const AVRational r = av_guess_frame_rate(m_fmt.get(), s, nullptr); r.num > 0) m_step = double(r.den) / r.num;
}

bool VideoDecoder::decodeNext()
{
    m_haveNext = false;
    while (!m_eof) {
        const int r = avcodec_receive_frame(m_codec.get(), m_next.get());
        if (r >= 0) {
            const int64_t pts = m_next->best_effort_timestamp;
            m_nextTime = pts != AV_NOPTS_VALUE ? double(pts) * m_tb - m_t0 : m_nextTime + m_step;
            return m_haveNext = true;
        }
        if (r == AVERROR_EOF) { m_eof = true; break; }
        if (r != AVERROR(EAGAIN)) { m_eof = true; break; }
        if (m_flushing) { m_eof = true; break; }
        const int rr = av_read_frame(m_fmt.get(), m_pkt.get());
        if (rr < 0) { avcodec_send_packet(m_codec.get(), nullptr); m_flushing = true; continue; }
        if (m_pkt->stream_index == m_stream) avcodec_send_packet(m_codec.get(), m_pkt.get()); // corrupt packets are skipped
        av_packet_unref(m_pkt.get());
    }
    return false;
}

bool VideoDecoder::seek(double t)
{
    const int64_t ts = int64_t(std::floor((std::max(0.0, t) + m_t0) / m_tb));
    if (av_seek_frame(m_fmt.get(), m_stream, ts, AVSEEK_FLAG_BACKWARD) < 0 &&
        av_seek_frame(m_fmt.get(), m_stream, 0, AVSEEK_FLAG_BACKWARD | AVSEEK_FLAG_ANY) < 0) return false;
    avcodec_flush_buffers(m_codec.get());
    m_eof = m_flushing = m_haveCur = m_haveNext = false;
    m_curTime = m_nextTime = -1;
    return decodeNext();
}

QImage VideoDecoder::frameAt(double t, QSize maxSize)
{
    if (!valid()) return {};
    const double eps = 0.002; // containers with millisecond timestamps round
    const bool started = m_haveCur || m_haveNext;
    const double ref = m_haveCur ? m_curTime : m_nextTime;
    if (!started || t + eps < ref || t > ref + 3.0) {
        const bool pastEnd = started && m_eof && t > ref;
        if (!pastEnd && !seek(t) && !m_haveCur) {
            // Seeking past the last keyframe of a damaged file: restart from 0.
            if (t <= 0 || !seek(0)) return m_last;
        }
        // Some formats land after the target: walk back.
        for (double back = 1; m_haveNext && m_nextTime > t + eps && t > 0 && back < 64; back *= 4)
            if (!seek(std::max(0.0, t - back)) || t - back <= 0) break;
    }
    while (m_haveNext && (m_nextTime <= t + eps || !m_haveCur)) {
        std::swap(m_cur, m_next);
        m_curTime = m_nextTime;
        m_haveCur = true;
        decodeNext();
        if (m_curTime > t + eps) break;
    }
    if (!m_haveCur) return m_last;
    if (m_lastTime == m_curTime && m_lastSize == maxSize && !m_last.isNull()) return m_last;
    m_last = convert(m_cur.get(), maxSize);
    m_lastTime = m_curTime;
    m_lastSize = maxSize;
    return m_last;
}

bool VideoDecoder::next(QImage &out, double &time, QSize maxSize)
{
    if (!valid() || !decodeNext()) return false;
    time = m_nextTime;
    out = convert(m_next.get(), maxSize);
    return !out.isNull();
}

QImage VideoDecoder::convert(const AVFrame *f, QSize maxSize)
{
    double dw = f->width;
    AVRational sar = av_guess_sample_aspect_ratio(m_fmt.get(), m_fmt->streams[m_stream], nullptr);
    if (sar.num > 0 && sar.den > 0) dw *= av_q2d(sar);
    const double dh = f->height;
    if (m_rotation % 180) maxSize.transpose();
    const double k = std::min({1.0, maxSize.width() / dw, maxSize.height() / dh});
    const int w = std::max(2, int(std::lround(dw * k))), h = std::max(2, int(std::lround(dh * k)));
    const int key[6] = {f->width, f->height, f->format, w, h, f->colorspace * 4 + f->color_range};
    if (!m_sws || std::memcmp(key, m_swsKey, sizeof key)) {
        std::memcpy(m_swsKey, key, sizeof key);
        m_sws = ff::makeSws(f->width, f->height, AVPixelFormat(f->format), w, h, AV_PIX_FMT_RGBA, m_threads == 1 ? 1 : 0,
                            SWS_BILINEAR | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT);
        if (!m_sws) return {};
        int cs = f->colorspace;
        if (cs == AVCOL_SPC_UNSPECIFIED || cs == AVCOL_SPC_RGB) cs = f->height >= 720 ? AVCOL_SPC_BT709 : AVCOL_SPC_SMPTE170M;
        const int full = f->color_range == AVCOL_RANGE_JPEG;
        sws_setColorspaceDetails(m_sws.get(), sws_getCoefficients(cs), full, sws_getCoefficients(SWS_CS_DEFAULT), 1, 0, 1 << 16, 1 << 16);
    }
    const auto *desc = av_pix_fmt_desc_get(AVPixelFormat(f->format));
    const bool alpha = desc && (desc->flags & AV_PIX_FMT_FLAG_ALPHA);
    QImage out(w, h, alpha ? QImage::Format_RGBA8888 : QImage::Format_RGBA8888_Premultiplied);
    if (out.isNull()) return {};
    ff::Frame d(av_frame_alloc());
    d->format = AV_PIX_FMT_RGBA; d->width = w; d->height = h;
    d->data[0] = out.bits(); d->linesize[0] = int(out.bytesPerLine());
    // The scaler wants a reference-counted destination; ours lives in `out`.
    d->buf[0] = av_buffer_create(out.bits(), size_t(out.sizeInBytes()), [](void *, uint8_t *) {}, nullptr, 0);
    if (sws_scale_frame(m_sws.get(), d.get(), f) < 0) return {};
    if (alpha) out = out.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    if (m_rotation) out = out.transformed(QTransform().rotate(m_rotation)).convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    return out;
}

// ---------------------------------------------------------------- audio

AudioDecoder::AudioDecoder(const QString &path, int rate, bool best) : m_frame(av_frame_alloc()), m_pkt(av_packet_alloc()), m_rate(rate), m_best(best)
{
    m_fmt = ff::open(path);
    if (!m_fmt) return;
    m_stream = ff::openDecoder(m_fmt.get(), AVMEDIA_TYPE_AUDIO, m_codec, 1);
    if (m_stream < 0) return;
    for (unsigned i = 0; i < m_fmt->nb_streams; ++i)
        if (int(i) != m_stream) m_fmt->streams[i]->discard = AVDISCARD_ALL;
    m_tb = av_q2d(m_fmt->streams[m_stream]->time_base);
    // Audio and video share the origin of the file, which keeps lip sync.
    const int v = av_find_best_stream(m_fmt.get(), AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    auto *ref = m_fmt->streams[v >= 0 && !(m_fmt->streams[v]->disposition & AV_DISPOSITION_ATTACHED_PIC) ? v : m_stream];
    m_t0 = ref->start_time != AV_NOPTS_VALUE ? double(ref->start_time) * av_q2d(ref->time_base) : 0;
}

void AudioDecoder::seek(int64_t pos)
{
    // Start a little early: lossy codecs need a few frames to converge.
    const double t = std::max(0.0, double(pos) / m_rate - 0.1) + m_t0;
    av_seek_frame(m_fmt.get(), m_stream, int64_t(t / m_tb), AVSEEK_FLAG_BACKWARD);
    avcodec_flush_buffers(m_codec.get());
    m_swr.reset();
    m_fifo.clear();
    m_eof = m_flushing = false;
    m_sync = true;
}

bool AudioDecoder::decodeMore()
{
    while (!m_eof) {
        const int r = avcodec_receive_frame(m_codec.get(), m_frame.get());
        if (r >= 0) {
            AVFrame *f = m_frame.get();
            if (!m_swr || f->sample_rate != m_inRate || f->format != m_inFmt || f->ch_layout.nb_channels != m_inCh) {
                AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO, in{};
                if (f->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC) av_channel_layout_default(&in, f->ch_layout.nb_channels);
                else av_channel_layout_copy(&in, &f->ch_layout);
                SwrContext *s = nullptr;
                swr_alloc_set_opts2(&s, &stereo, AV_SAMPLE_FMT_DBL, m_rate, &in, AVSampleFormat(f->format), f->sample_rate, 0, nullptr);
                av_channel_layout_uninit(&in);
                m_swr.reset(s);
                if (s && f->ch_layout.nb_channels == 1) { // same level on both sides, not 3 dB less
                    static const double both[] = {1, 1};
                    swr_set_matrix(s, both, 1);
                }
                if (s && m_best && f->sample_rate != m_rate) { // 28 bits: the noise floor stays below any converter's
                    av_opt_set_int(s, "resampler", SWR_ENGINE_SOXR, 0);
                    av_opt_set_int(s, "precision", 28, 0);
                }
                if (!s || swr_init(s) < 0) { m_eof = true; return false; }
                m_inRate = f->sample_rate; m_inFmt = f->format; m_inCh = f->ch_layout.nb_channels;
            }
            if (m_sync) {
                const int64_t pts = f->best_effort_timestamp;
                m_fifoPos = pts != AV_NOPTS_VALUE ? std::llround((double(pts) * m_tb - m_t0) * m_rate) : 0;
                m_sync = false;
            }
            const int cap = swr_get_out_samples(m_swr.get(), f->nb_samples);
            const size_t old = m_fifo.size();
            m_fifo.resize(old + size_t(std::max(0, cap)) * 2);
            auto *dst = reinterpret_cast<uint8_t *>(m_fifo.data() + old);
            const int n = swr_convert(m_swr.get(), &dst, cap, const_cast<const uint8_t **>(f->extended_data), f->nb_samples);
            m_fifo.resize(old + size_t(std::max(0, n)) * 2);
            return true;
        }
        if (r != AVERROR(EAGAIN) || m_flushing) {
            m_eof = true;
            if (!m_swr || m_inRate == m_rate) break;
            const int cap = swr_get_out_samples(m_swr.get(), 0); // the resampler still holds the last samples
            const size_t old = m_fifo.size();
            m_fifo.resize(old + size_t(std::max(0, cap)) * 2);
            auto *dst = reinterpret_cast<uint8_t *>(m_fifo.data() + old);
            const int n = cap > 0 ? swr_convert(m_swr.get(), &dst, cap, nullptr, 0) : 0;
            m_fifo.resize(old + size_t(std::max(0, n)) * 2);
            return n > 0;
        }
        if (av_read_frame(m_fmt.get(), m_pkt.get()) < 0) { avcodec_send_packet(m_codec.get(), nullptr); m_flushing = true; continue; }
        if (m_pkt->stream_index == m_stream) avcodec_send_packet(m_codec.get(), m_pkt.get());
        av_packet_unref(m_pkt.get());
    }
    return false;
}

void AudioDecoder::read(int64_t pos, int frames, double *out)
{
    std::fill_n(out, size_t(frames) * 2, 0.0);
    if (!valid()) return;
    auto have = [&] { return int64_t(m_fifo.size() / 2); };
    if (m_sync || pos < m_fifoPos || pos > m_fifoPos + have() + m_rate) {
        if (!(m_eof && pos >= m_fifoPos)) seek(pos);
    }
    while (m_sync || m_fifoPos + have() < pos + frames) {
        if (!decodeMore()) break;
        if (m_fifoPos + have() < pos) { m_fifoPos += have(); m_fifo.clear(); }
    }
    const int64_t a = std::max(pos, m_fifoPos), b = std::min(pos + frames, m_fifoPos + have());
    if (b > a) std::copy_n(m_fifo.data() + (a - m_fifoPos) * 2, (b - a) * 2, out + (a - pos) * 2);
    if (const int64_t drop = std::min(pos + frames - m_fifoPos, have()); drop > m_rate / 4) {
        m_fifo.erase(m_fifo.begin(), m_fifo.begin() + drop * 2);
        m_fifoPos += drop;
    }
}

std::vector<float> computePeaks(const QString &path, double duration, const std::function<bool()> &cancelled)
{
    constexpr int rate = 48000;
    AudioDecoder d(path, rate, false);
    if (!d.valid()) return {};
    const int step = rate / kPeaksPerSecond;
    const size_t n = size_t(std::ceil(duration * kPeaksPerSecond));
    std::vector<float> peaks(n);
    std::vector<double> buf(size_t(step) * 2);
    for (size_t i = 0; i < n && !cancelled(); ++i) {
        d.read(int64_t(i) * step, step, buf.data());
        float m = 0;
        for (double s : buf) m = std::max(m, float(std::abs(s)));
        peaks[i] = std::min(1.f, m);
    }
    return peaks;
}

} // namespace omc
