// SPDX-License-Identifier: GPL-3.0-or-later
#include "Exporter.h"
#include "Encoder.h"
#include "core/Edit.h"
#include "core/Subtitles.h"
#include "media/Mesh.h"
#include <QDir>
#include "Queue.h"
#include "media/AudioMixer.h"
#include "render/FrameRenderer.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QtEndian>
#include <cmath>
#include <future>

namespace omc {
namespace {

struct Spec { const char *id, *label; bool gpu; };
const Spec kEncoders[] = {
    {"h264_videotoolbox", "H.264 (Apple VideoToolbox)", true},
    {"h264_nvenc", "H.264 (NVIDIA NVENC)", true}, {"h264_amf", "H.264 (AMD AMF)", true}, {"h264_qsv", "H.264 (Intel Quick Sync)", true},
    {"h264_vaapi", "H.264 (VAAPI)", true}, {"libx264", "H.264 (x264, CPU)", false},
    {"hevc_videotoolbox", "H.265 (Apple VideoToolbox)", true},
    {"hevc_nvenc", "H.265 (NVIDIA NVENC)", true}, {"hevc_amf", "H.265 (AMD AMF)", true}, {"hevc_qsv", "H.265 (Intel Quick Sync)", true},
    {"hevc_vaapi", "H.265 (VAAPI)", true}, {"libx265", "H.265 (x265, CPU)", false},
    {"av1_nvenc", "AV1 (NVIDIA NVENC)", true}, {"av1_amf", "AV1 (AMD AMF)", true}, {"av1_qsv", "AV1 (Intel Quick Sync)", true},
    {"av1_vaapi", "AV1 (VAAPI)", true}, {"libsvtav1", "AV1 (SVT-AV1, CPU)", false},
    {"seq_png", "PNG", false}, {"seq_tiff", "TIFF", false}, {"seq_exr", "OpenEXR", false},
    {"prores_hq", "ProRes 422 HQ", false}, {"prores_4444", "ProRes 4444", false}, {"dnxhr_hqx", "DNxHR HQX", false},
};

const SoundCodec kSound[] = {
    {"aac", false, "mp4 mov mkv m4a"}, {"mp3", false, "mp4 mov mkv mp3"}, {"opus", false, "mp4 mkv opus"},
    {"flac", true, "mp4 mkv flac"}, {"alac", true, "mp4 mov mkv m4a"}, {"pcm", true, "mov mkv wav"}, {"float", true, "mov mkv wav"},
};

QString fi_suffix(const QString &path) { return QFileInfo(path).suffix().toLower(); }

struct Output {
    AVFormatContext *f = nullptr;
    ~Output() { if (f) { if (f->pb) avio_closep(&f->pb); avformat_free_context(f); } }
};

} // namespace

std::vector<EncoderInfo> availableEncoders()
{
    std::vector<std::future<bool>> tests;
    for (auto &s : kEncoders) for (int depth : {8, 10})
        tests.push_back(std::async(std::launch::async, [&s, depth] {
            if (sequenceCodec(s.id)) return true;
            if (depth > 8 && !canTenBits(s.id)) return false;
            VideoEncoder e;
            if (e.open(s.id, 640, 480, {30, 1}, 23, false, 0, depth) < 0) return false;
            if (!s.gpu) return true;
            ff::Frame f(av_frame_alloc()); // some drivers only fail on the first picture
            f->format = e.swFormat; f->width = 640; f->height = 480; f->pts = 0;
            if (av_frame_get_buffer(f.get(), 0) < 0) return false;
            const ptrdiff_t ls[4] = {f->linesize[0], f->linesize[1], f->linesize[2], f->linesize[3]};
            av_image_fill_black(f->data, ls, e.swFormat, AVCOL_RANGE_MPEG, 640, 480);
            if (e.send(f.get()) < 0) return false;
            ff::Packet p(av_packet_alloc());
            e.send(nullptr);
            return avcodec_receive_packet(e.ctx.get(), p.get()) >= 0;
        }));
    std::vector<EncoderInfo> out;
    for (size_t i = 0; i < tests.size(); i += 2) {
        const bool basic = tests[i].get(), ten = tests[i + 1].get();
        if (const auto &e = kEncoders[i / 2]; basic) out.push_back({e.id, e.label, e.gpu, ten});
    }
    return out;
}

const SoundCodec *SoundCodec::find(const QString &id)
{
    for (auto &c : kSound) if (id == c.id) return &c;
    return nullptr;
}

bool SoundCodec::fits(const QString &e) const { return QString(containers).split(' ').contains(e.toLower()); }

int SoundCodec::rate(int w) const
{
    if (lossless) return w;
    const QString i = id;
    if (i == "opus") return 48000;
    const int top = i == "aac" ? 96000 : 48000;
    while (w > top) w /= 2; // stays in the same family: 352.8 -> 88.2, 384 -> 96
    return w;
}

Exporter::~Exporter() { m_cancel = true; if (m_thread.joinable()) m_thread.join(); }

void Exporter::start(Snapshot p, ExportSettings s)
{
    if (m_running) return;
    if (m_thread.joinable()) m_thread.join();
    m_cancel = false;
    m_running = true;
    m_thread = std::thread([this, p, s] {
        QString e;
        const bool ok = run(*p, s, &e);
        m_running = false;
        emit finished(ok, e);
    });
}

QString sequenceFolder(const QString &path) { const QFileInfo f(path); return f.absolutePath() + "/" + f.completeBaseName(); }

bool Exporter::writePicture(const QImage &picture, const QString &path, bool alpha, bool hdr)
{
    const QString ext = fi_suffix(path);
    const bool exr = ext == "exr", png = ext == "png";
    // EXR keeps colours multiplied by the alpha; the others want them plain.
    const QImage im = picture.convertToFormat(exr ? QImage::Format_RGBA64_Premultiplied : QImage::Format_RGBA64);
    const AVCodec *enc = avcodec_find_encoder(exr ? AV_CODEC_ID_EXR : png ? AV_CODEC_ID_PNG : AV_CODEC_ID_TIFF);
    if (!enc || im.isNull()) return false;
    ff::Codec c(avcodec_alloc_context3(enc));
    c->width = im.width(); c->height = im.height(); c->time_base = {1, 25}; c->thread_count = 1;
    c->pix_fmt = exr ? (alpha ? AV_PIX_FMT_GBRAPF32 : AV_PIX_FMT_GBRPF32) : png ? (alpha ? AV_PIX_FMT_RGBA64BE : AV_PIX_FMT_RGB48BE) : (alpha ? AV_PIX_FMT_RGBA64LE : AV_PIX_FMT_RGB48LE);
    if (exr) { av_opt_set(c->priv_data, "compression", "zip16", 0); av_opt_set(c->priv_data, "format", "half", 0); }
    else if (!png) av_opt_set(c->priv_data, "compression_algo", "deflate", 0);
    else c->compression_level = 3;
    if (avcodec_open2(c.get(), enc, nullptr) < 0) return false;
    ff::Frame f(av_frame_alloc());
    f->format = c->pix_fmt; f->width = im.width(); f->height = im.height();
    if (av_frame_get_buffer(f.get(), 0) < 0) return false;
    // One table for the light of standard colours; HDR mixes the channels and is computed.
    static const std::vector<float> table = [] { std::vector<float> t(65536); for (int i = 0; i < 65536; ++i) { const double v[3] = {i / 65535.0, i / 65535.0, i / 65535.0}; double o[3]; signalToLight(false, v, o); t[size_t(i)] = float(o[0]); } return t; }();
    for (int y = 0; y < im.height(); ++y) {
        const auto *s = reinterpret_cast<const quint16 *>(im.constScanLine(y));
        if (!exr) {
            auto *d = reinterpret_cast<quint16 *>(f->data[0] + ptrdiff_t(y) * f->linesize[0]);
            for (int x = 0; x < im.width(); ++x, s += 4) for (int k = 0; k < (alpha ? 4 : 3); ++k) *d++ = png ? qToBigEndian(s[k]) : s[k];
            continue;
        }
        float *p[4]; // G B R A
        for (int k = 0; k < (alpha ? 4 : 3); ++k) p[k] = reinterpret_cast<float *>(f->data[k] + ptrdiff_t(y) * f->linesize[k]);
        for (int x = 0; x < im.width(); ++x, s += 4) {
            const float a = alpha ? float(s[3]) / 65535.f : 1.f;
            float o[3] = {};
            if (a > 0) {
                const double u[3] = {std::min(1.0, s[0] / 65535.0 / a), std::min(1.0, s[1] / 65535.0 / a), std::min(1.0, s[2] / 65535.0 / a)};
                if (hdr) { double l[3]; signalToLight(true, u, l); for (int k = 0; k < 3; ++k) o[k] = float(l[k]) * a; }
                else for (int k = 0; k < 3; ++k) o[k] = table[size_t(u[k] * 65535 + .5)] * a;
            }
            p[0][x] = o[1]; p[1][x] = o[2]; p[2][x] = o[0]; if (alpha) p[3][x] = a;
        }
    }
    ff::Packet pkt(av_packet_alloc());
    if (avcodec_send_frame(c.get(), f.get()) < 0 || avcodec_send_frame(c.get(), nullptr) < 0 || avcodec_receive_packet(c.get(), pkt.get()) < 0) return false;
    QFile out(path);
    return out.open(QIODevice::WriteOnly) && out.write(reinterpret_cast<const char *>(pkt->data), pkt->size) == pkt->size && out.flush();
}

// What stops a clip from being drawn: a missing file, a damaged 3D object.
static QString unreadable(const Project &p, const Clip &c, int depth = 0)
{
    auto gone = [](const QString &f) { return QFileInfo::exists(f) ? QString() : Exporter::tr("File not found: %1").arg(QDir::toNativeSeparators(f)); };
    QStringList media{c.mediaId};
    if (c.object) for (auto &x : c.object->extras) media << x.mediaId;
    for (auto &id : media) if (const auto *m = p.findMedia(id)) {
        if (m->nest) {
            if (depth < 8) for (auto &t : *m->nest) if (!t.muted) for (auto &k : t.clips) if (const QString e = unreadable(p, k, depth + 1); !e.isEmpty()) return e;
            continue;
        }
        if (const QString e = gone(m->path); !e.isEmpty()) return e;
        QString e;
        if (m->kind == MediaKind::Model && !loadMesh(m->path, &e)) return m->name() + ": " + e;
    }
    if (c.object) for (int i = 0; i < c.object->actors(); ++i) for (auto &a : c.object->actor(i).acts) if (!a.file.isEmpty()) if (const QString e = gone(a.file); !e.isEmpty()) return e;
    return {};
}

// Numbered pictures, and the sound beside them in a WAV file.
bool Exporter::runSequence(Project p, ExportSettings s, QString *error)
{
    auto fail = [&](const QString &m) { if (error) *error = m; return false; };
    for (auto &t : p.tracks)
        for (auto &c : t.clips) if (!t.muted) if (const QString e = unreadable(p, c); !e.isEmpty()) return fail(e);
    const QString folder = sequenceFolder(s.path), name = QFileInfo(s.path).completeBaseName(), ext = sequenceSuffix(s.encoder);
    if (QDir d(folder); d.exists() && !d.isEmpty()) return fail(tr("The folder \"%1\" already contains files; choose another name.").arg(QDir::toNativeSeparators(folder)));
    if (!QDir().mkpath(folder)) return fail(tr("Cannot write the file: %1").arg(QDir::toNativeSeparators(folder)));
    const bool exr = ext == "exr";
    // PNG and TIFF are looked at as they are: standard colours. EXR carries the light, HDR included.
    const Finish finish{true, p.hdr && !exr ? viewLut(View::Sdr) : nullptr};
    const bool alpha = s.alpha && !finish.view;
    const QSize size(std::max(16, s.width), std::max(16, s.height));
    struct Shot { int64_t n; QImage image; };
    Queue<std::vector<Item>> layers(2);
    Queue<Shot> shots(4);
    FrameRenderer renderer(Compositor::create());
    renderer.setDeep(true);
    std::atomic<bool> bad{false};
    std::atomic<int64_t> done{0};
    const int64_t total = s.to - s.from;
    QElapsedTimer clock; clock.start();
    std::thread decode([&] {
        for (int64_t i = s.from; i < s.to && !m_cancel && !bad; ++i) if (!layers.push(renderer.gather(p, i, size))) break;
        layers.close();
    });
    std::thread composite([&] {
        int64_t n = 0;
        while (auto l = layers.pop()) if (!shots.push({n++, renderer.compose(size, *l, finish)})) break;
        shots.close();
    });
    std::vector<std::thread> writers;
    for (unsigned i = 0; i < std::max(1u, std::thread::hardware_concurrency()); ++i)
        writers.emplace_back([&] {
            while (auto k = shots.pop()) {
                if (m_cancel || bad) { layers.abort(); shots.abort(); break; }
                if (!writePicture(k->image, QString("%1/%2.%3.%4").arg(folder, name).arg(k->n + 1, 5, 10, QChar('0')).arg(ext), alpha, p.hdr)) { bad = true; layers.abort(); shots.abort(); break; }
                emit progress(++done, total, double(done) * 1000 / std::max<qint64>(1, clock.elapsed()));
            }
        });
    decode.join(); composite.join();
    for (auto &w : writers) w.join();
    if (m_cancel) return fail(tr("Export cancelled."));
    if (bad) return fail(tr("Cannot write the pictures. Is the disk full?"));
    bool sound = false;
    for (auto &t : p.tracks) sound |= !t.video && !t.muted && !t.clips.empty();
    if (sound) { s.video = false; s.audioCodec = "pcm"; s.path = folder + "/" + name + ".wav"; return run(p, s, error); }
    return true;
}

bool Exporter::run(const Project &project, ExportSettings s, QString *error)
{
    Project p = project;
    const SoundCodec *sound = SoundCodec::find(s.audioCodec);
    // The mix is made again from the source files at the export rate.
    if (sound) p.sampleRate = sound->rate(s.audioRate > 0 ? s.audioRate : p.sampleRate);
    if (s.fps.num > 0 && !(s.fps == p.fps)) { // another rhythm than the project's
        const double k = s.fps.value() / p.fps.value();
        edit::setFormat(p, p.width, p.height, s.fps);
        s.from = std::llround(double(s.from) * k); s.to = std::min<int64_t>(p.duration(), std::llround(double(s.to) * k));
        for (auto &t : p.tracks) for (auto &c : t.clips) if (t.video && c.fill == Fill::Repeat) c.fill = s.fill;
    }
    s.fps = {0, 1};
    if (s.to <= 0) s.to = p.duration();
    const int64_t total = s.to - s.from;
    auto fail = [&](const QString &m) { if (error) *error = m; return false; };
    if (total <= 0) return fail(tr("The timeline is empty."));
    if (s.video && sequenceCodec(s.encoder)) return runSequence(std::move(p), s, error);
    if (masterCodec(s.encoder)) s.depth = 10;
    else if (!canTenBits(s.encoder)) s.depth = 8;
    const Range range = !p.hdr || s.depth < 10 || s.range == "sdr" ? Range::Sdr : s.range == "pq" ? Range::Pq : Range::Hlg;
    std::vector<Cue> cues;
    if (s.video && s.subtitleFile) {
        const double a = p.toSeconds(s.from), b = p.toSeconds(s.to);
        for (auto &c : subtitlesOf(p)) if (c.to > a && c.from < b) cues.push_back({std::max(0.0, c.from - a), std::min(b, c.to) - a, c.text});
        for (auto &t : p.tracks) t.muted |= t.subtitles;
    }
    s.width = std::max(16, s.width & ~1); s.height = std::max(16, s.height & ~1);
    for (auto &m : p.media) // never overwrite a source file
        if (QFileInfo::exists(m.path) && QFileInfo::exists(s.path) && QFileInfo(m.path) == QFileInfo(s.path)) return fail(tr("This file is used in the project; choose another name."));
    for (auto &t : p.tracks) // rather than a film with holes in it
        for (auto &c : t.clips)
            if (!t.muted) if (const QString e = unreadable(p, c); !e.isEmpty()) return fail(e);

    if (s.video && masterCodec(s.encoder) && fi_suffix(s.path) == "mp4") return fail(tr("ProRes and DNxHR need a .mov or .mkv file."));
    if (!sound || !sound->fits(fi_suffix(s.path))) return fail(tr("This sound format does not fit in a .%1 file.").arg(fi_suffix(s.path)));
    // Written under a temporary name: a failed export never destroys an older file.
    const QFileInfo fi(s.path);
    const QString tmp = fi.absolutePath() + "/." + fi.completeBaseName() + ".part." + fi.suffix();
    struct Cleanup { QString f; ~Cleanup() { if (!f.isEmpty()) QFile::remove(f); } } cleanup{tmp};
    {
    Output out;
    const QByteArray url = tmp.toUtf8();
    int r = avformat_alloc_output_context2(&out.f, nullptr, nullptr, url.constData());
    if (r < 0) return fail(ff::err(r));
    const bool gh = out.f->oformat->flags & AVFMT_GLOBALHEADER;
    VideoEncoder ve;
    AVStream *vs = nullptr;
    if (s.video) {
        if ((r = ve.open(s.encoder, s.width, s.height, p.fps, s.quality, gh, 0, s.depth, range)) < 0) {
            QString m = tr("Cannot start the video encoder: %1").arg(ff::err(r));
            if (s.encoder.startsWith("h264") && std::max(s.width, s.height) > 4096) m += "\n" + tr("Graphics cards do not encode H.264 above 4096 pixels: choose H.265 or AV1.");
            return fail(m);
        }
        vs = avformat_new_stream(out.f, nullptr);
        avcodec_parameters_from_context(vs->codecpar, ve.ctx.get());
        if (range == Range::Pq) addHdr10(vs);
        vs->time_base = ve.ctx->time_base; vs->avg_frame_rate = ve.ctx->framerate;
        if ((s.encoder.contains("hevc") || s.encoder == "libx265") && fi_suffix(s.path) != "mkv") vs->codecpar->codec_tag = MKTAG('h', 'v', 'c', '1');
    }

    bool hasAudio = false;
    for (auto &t : p.tracks) hasAudio |= !t.video && !t.muted && !t.clips.empty();
    if (!s.video && !hasAudio) return fail(tr("There is no sound in the timeline."));
    ff::Codec ae;
    SampleWriter writer{AV_SAMPLE_FMT_FLTP, 32};
    AVStream *as = nullptr;
    if (hasAudio) {
        const bool lossless = sound->lossless, isFloat = s.audioCodec == "float";
        int bits = s.audioBits <= 16 ? 16 : s.audioBits <= 24 || s.audioCodec == "alac" ? 24 : 32;
        const char *name = s.audioCodec == "mp3" ? "libmp3lame" : s.audioCodec == "opus" ? "libopus" : s.audioCodec == "flac" ? "flac"
            : s.audioCodec == "alac" ? "alac" : isFloat ? "pcm_f32le" : s.audioCodec == "pcm" ? (bits == 16 ? "pcm_s16le" : bits == 24 ? "pcm_s24le" : "pcm_s32le") : "aac";
        const AVCodec *enc = avcodec_find_encoder_by_name(name);
        if (!enc) return fail(tr("Cannot start the audio encoder: %1").arg(name));
        ae.reset(avcodec_alloc_context3(enc));
        ae->sample_rate = p.sampleRate;
        ae->sample_fmt = !lossless ? (s.audioCodec == "opus" ? AV_SAMPLE_FMT_FLT : AV_SAMPLE_FMT_FLTP) : isFloat ? AV_SAMPLE_FMT_FLT
            : s.audioCodec == "alac" ? (bits == 16 ? AV_SAMPLE_FMT_S16P : AV_SAMPLE_FMT_S32P) : bits == 16 ? AV_SAMPLE_FMT_S16 : AV_SAMPLE_FMT_S32;
        if (lossless && !isFloat) ae->bits_per_raw_sample = bits;
        if (!lossless) ae->bit_rate = std::min(s.audioKbps, 320) * 1000;
        ae->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL; // needed by FFmpeg for 32-bit FLAC
        ae->time_base = {1, p.sampleRate};
        av_channel_layout_default(&ae->ch_layout, 2);
        if (gh) ae->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        if ((r = avcodec_open2(ae.get(), enc, nullptr)) < 0) return fail(tr("Cannot start the audio encoder: %1").arg(ff::err(r)));
        writer = {ae->sample_fmt, bits};
        as = avformat_new_stream(out.f, nullptr);
        avcodec_parameters_from_context(as->codecpar, ae.get());
        as->time_base = ae->time_base;
    }
    if ((r = avio_open(&out.f->pb, url.constData(), AVIO_FLAG_WRITE)) < 0) return fail(tr("Cannot write the file: %1").arg(ff::err(r)));
    AVDictionary *opts = nullptr;
    if (fi_suffix(s.path) == "wav") av_dict_set(&opts, "rf64", "auto", 0); // no 4 GB limit
    else av_dict_set(&opts, "movflags", "+faststart", 0);
    out.f->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;
    r = avformat_write_header(out.f, &opts);
    av_dict_free(&opts);
    if (r < 0) return fail(ff::err(r));

    // --- pipeline
    const QSize size(s.width, s.height);
    const size_t ahead = size_t(s.width) * size_t(s.height) * size_t(s.depth > 8 ? 2 : 1) > 9000000 ? 2 : 4; // an 8K picture weighs 133 MB, twice that in 16 bits
    const Finish finish{s.depth > 8, !p.hdr || range == Range::Hlg ? nullptr : viewLut(range == Range::Pq ? View::Pq : View::Sdr)};
    Queue<std::vector<Item>> layers(ahead);
    Queue<QImage> pictures(ahead);
    Queue<ff::Frame> frames(ahead);
    FrameRenderer renderer(s.video ? Compositor::create() : Compositor::createCpu());
    renderer.setDeep(s.depth > 8);
    std::atomic<bool> bad{false};
    auto stopAll = [&] { layers.abort(); pictures.abort(); frames.abort(); };

    std::thread decode([&] {
        for (int64_t i = s.from; s.video && i < s.to && !m_cancel; ++i)
            if (!layers.push(renderer.gather(p, i, size))) break;
        layers.close();
    });
    std::thread composite([&] {
        while (auto l = layers.pop()) if (!pictures.push(renderer.compose(size, *l, finish))) break;
        pictures.close();
    });
    std::thread convert([&] {
        PictureConverter conv(s.width, s.height, ve.swFormat, 0, range);
        int64_t n = 0;
        while (auto im = pictures.pop()) {
            ff::Frame f = conv(*im, n++);
            if (!f) { bad = true; break; }
            if (!frames.push(std::move(f))) break;
        }
        if (bad) stopAll();
        frames.close();
    });

    // --- encode and mux on this thread, audio interleaved with video
    AudioMixer mixer;
    ff::Packet pkt(av_packet_alloc());
    ff::Frame af;
    std::vector<double> mix;
    const int chunk = hasAudio && ae->frame_size > 0 ? ae->frame_size : 4096;
    int64_t audioPos = 0;
    const int64_t audioStart = p.toSamples(s.from), audioTotal = p.toSamples(s.to) - audioStart;
    if (hasAudio) {
        af.reset(av_frame_alloc());
        af->format = ae->sample_fmt; af->sample_rate = p.sampleRate; af->nb_samples = chunk;
        av_channel_layout_copy(&af->ch_layout, &ae->ch_layout);
        av_frame_get_buffer(af.get(), 0);
        mix.resize(size_t(chunk) * 2);
    }
    int e = 0;
    auto drain = [&](AVCodecContext *c, AVStream *st) {
        while (e >= 0) {
            const int rr = avcodec_receive_packet(c, pkt.get());
            if (rr == AVERROR(EAGAIN) || rr == AVERROR_EOF) return;
            if (rr < 0) { e = rr; return; }
            pkt->stream_index = st->index;
            if (vs && st == vs && !pkt->duration) pkt->duration = 1;
            av_packet_rescale_ts(pkt.get(), c->time_base, st->time_base);
            e = av_interleaved_write_frame(out.f, pkt.get());
        }
    };
    auto audioUntil = [&](int64_t samples) {
        samples = std::min(samples, audioTotal);
        while (hasAudio && e >= 0 && audioPos < samples) {
            const int n = int(std::min<int64_t>(chunk, audioTotal - audioPos));
            mixer.mix(p, audioStart + audioPos, n, mix.data());
            av_frame_make_writable(af.get());
            af->nb_samples = n;
            writer.write(af.get(), mix.data(), n);
            af->pts = audioPos;
            audioPos += n;
            e = avcodec_send_frame(ae.get(), af.get());
            drain(ae.get(), as);
        }
    };
    QElapsedTimer clock, throttle;
    clock.start(); throttle.start();
    int64_t done = 0;
    while (!s.video && !m_cancel && e >= 0 && audioPos < audioTotal) {
        audioUntil(audioPos + p.sampleRate / 4);
        done = total * audioPos / audioTotal;
        if (throttle.elapsed() > 100 || audioPos >= audioTotal) {
            emit progress(done, total, double(done) * 1000 / std::max<qint64>(1, clock.elapsed()));
            throttle.restart();
        }
    }
    while (s.video && !m_cancel && e >= 0) {
        auto f = frames.pop();
        if (!f) break;
        audioUntil(p.toSamples(done + 1));
        if (e < 0) break;
        e = ve.send(f->get());
        drain(ve.ctx.get(), vs);
        ++done;
        if (throttle.elapsed() > 100 || done == total) {
            emit progress(done, total, double(done) * 1000 / std::max<qint64>(1, clock.elapsed()));
            throttle.restart();
        }
    }
    stopAll();
    decode.join(); composite.join(); convert.join();
    if (m_cancel) return fail(tr("Export cancelled."));
    if (bad) return fail(tr("Not enough memory to render the pictures."));
    if (e >= 0) { audioUntil(audioTotal); if (s.video) { if (e >= 0) e = ve.send(nullptr); drain(ve.ctx.get(), vs); } }
    if (e >= 0 && hasAudio) { e = avcodec_send_frame(ae.get(), nullptr); drain(ae.get(), as); }
    if (e >= 0) e = av_write_trailer(out.f);
    if (e >= 0 && out.f->pb) e = avio_closep(&out.f->pb);
    if (e < 0) return fail(tr("Export failed: %1").arg(ff::err(e)));
    }
    QFile::remove(s.path);
    if (!QFile::rename(tmp, s.path)) return fail(tr("Cannot replace the file: %1").arg(s.path));
    cleanup.f.clear();
    if (!cues.empty()) {
        QFile f(fi.absolutePath() + "/" + fi.completeBaseName() + ".srt");
        if (!f.open(QIODevice::WriteOnly) || f.write(toSrt(cues)) < 0) return fail(tr("The movie is ready, but its subtitles could not be written: %1").arg(f.errorString()));
    }
    return true;
}

} // namespace omc
