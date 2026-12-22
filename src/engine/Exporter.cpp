// SPDX-License-Identifier: GPL-3.0-or-later
#include "Exporter.h"
#include "media/Mesh.h"
#include <QDir>
#include "Queue.h"
#include "media/AudioMixer.h"
#include "render/FrameRenderer.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <cmath>
#include <future>

namespace omc {
namespace {

struct Spec { const char *id, *label; bool gpu; };
const Spec kEncoders[] = {
    {"h264_nvenc", "H.264 (NVIDIA NVENC)", true}, {"h264_amf", "H.264 (AMD AMF)", true}, {"h264_qsv", "H.264 (Intel Quick Sync)", true},
    {"h264_vaapi", "H.264 (VAAPI)", true}, {"libx264", "H.264 (x264, CPU)", false},
    {"hevc_nvenc", "H.265 (NVIDIA NVENC)", true}, {"hevc_amf", "H.265 (AMD AMF)", true}, {"hevc_qsv", "H.265 (Intel Quick Sync)", true},
    {"hevc_vaapi", "H.265 (VAAPI)", true}, {"libx265", "H.265 (x265, CPU)", false},
    {"av1_nvenc", "AV1 (NVIDIA NVENC)", true}, {"av1_amf", "AV1 (AMD AMF)", true}, {"av1_qsv", "AV1 (Intel Quick Sync)", true},
    {"av1_vaapi", "AV1 (VAAPI)", true}, {"libsvtav1", "AV1 (SVT-AV1, CPU)", false},
};

struct VideoEncoder {
    ff::Codec ctx;
    ff::Buffer hwDevice, hwFrames;
    AVPixelFormat swFormat = AV_PIX_FMT_YUV420P;

    int open(const QString &id, int w, int h, Rational fps, int q, bool globalHeader)
    {
        const AVCodec *enc = avcodec_find_encoder_by_name(id.toUtf8().constData());
        if (!enc) return AVERROR_ENCODER_NOT_FOUND;
        ctx.reset(avcodec_alloc_context3(enc));
        auto *c = ctx.get();
        const bool gpu = !id.startsWith("lib"), vaapi = id.endsWith("vaapi"), av1 = id.contains("av1");
        swFormat = gpu ? AV_PIX_FMT_NV12 : AV_PIX_FMT_YUV420P;
        c->width = w; c->height = h;
        c->time_base = {fps.den, fps.num};
        c->framerate = {fps.num, fps.den};
        c->pix_fmt = vaapi ? AV_PIX_FMT_VAAPI : swFormat;
        c->gop_size = std::max(1, int(fps.value() * 2));
        c->colorspace = AVCOL_SPC_BT709; c->color_primaries = AVCOL_PRI_BT709;
        c->color_trc = AVCOL_TRC_BT709; c->color_range = AVCOL_RANGE_MPEG;
        c->thread_count = 0;
        if (globalHeader) c->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        // Unknown options are simply ignored by the encoders that lack them.
        auto set = [&](const char *k, const QString &v) { av_opt_set(c, k, v.toUtf8().constData(), AV_OPT_SEARCH_CHILDREN); };
        const QString qs = QString::number(q), aq = QString::number(std::min(255, q * 5));
        if (id.endsWith("nvenc")) { set("preset", "p5"); set("rc", "vbr"); set("cq", av1 ? QString::number(std::min(63, q * 3 / 2)) : qs); c->bit_rate = 0; }
        else if (id.endsWith("amf")) {
            set("usage", "transcoding"); set("quality", "balanced"); set("rc", "cqp");
            for (const char *k : {"qp_i", "qp_p", "qp_b"}) set(k, av1 ? aq : qs);
        } else if (id.endsWith("qsv")) { c->global_quality = av1 ? q * 5 : q; set("preset", "medium"); }
        else if (vaapi) { set("rc_mode", "CQP"); c->global_quality = av1 ? q * 5 : q; if (!av1) set("qp", qs); }
        else if (id == "libx264") { set("preset", "medium"); set("crf", qs); }
        else if (id == "libx265") { set("preset", "medium"); set("crf", QString::number(q + 3)); set("x265-params", "log-level=error"); }
        else if (id == "libsvtav1") { set("preset", "7"); set("crf", QString::number(std::min(63, q * 3 / 2 + 2))); }
        if (vaapi) {
            AVBufferRef *d = nullptr;
            int r = av_hwdevice_ctx_create(&d, AV_HWDEVICE_TYPE_VAAPI, nullptr, nullptr, 0);
            if (r < 0) return r;
            hwDevice.reset(d);
            hwFrames.reset(av_hwframe_ctx_alloc(d));
            if (!hwFrames) return AVERROR(ENOMEM);
            auto *f = reinterpret_cast<AVHWFramesContext *>(hwFrames->data);
            f->format = AV_PIX_FMT_VAAPI; f->sw_format = AV_PIX_FMT_NV12; f->width = w; f->height = h; f->initial_pool_size = 24;
            if ((r = av_hwframe_ctx_init(hwFrames.get())) < 0) return r;
            c->hw_frames_ctx = av_buffer_ref(hwFrames.get());
        }
        return avcodec_open2(c, enc, nullptr);
    }

    int send(AVFrame *f)
    {
        if (!f || !hwFrames) return avcodec_send_frame(ctx.get(), f);
        ff::Frame hw(av_frame_alloc());
        int r = av_hwframe_get_buffer(hwFrames.get(), hw.get(), 0);
        if (r >= 0) r = av_hwframe_transfer_data(hw.get(), f, 0);
        if (r < 0) return r;
        av_frame_copy_props(hw.get(), f);
        return avcodec_send_frame(ctx.get(), hw.get());
    }
};

// Writes interleaved doubles in the sample format of the encoder.
struct SampleWriter {
    AVSampleFormat fmt; int bits;
    uint64_t rng = 0x9E3779B97F4A7C15ull;
    double noise() { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return double(rng >> 11) / double(1ull << 53) - 0.5; }
    // Samples that already fit in the target depth are kept as they are, so an
    // untouched source stays bit-perfect; the others get triangular dither.
    int64_t quantize(double v)
    {
        const double full = double(1ll << (bits - 1)), x = v * full;
        double r = std::nearbyint(x);
        if (bits < 32 && x != r) r = std::nearbyint(x + noise() + noise());
        return int64_t(std::clamp(r, -full, full - 1));
    }
    void write(AVFrame *f, const double *in, int n)
    {
        const bool planar = av_sample_fmt_is_planar(fmt);
        for (int i = 0; i < n * 2; ++i) {
            uint8_t *d = planar ? f->data[i & 1] : f->data[0];
            const int k = planar ? i >> 1 : i;
            switch (av_get_packed_sample_fmt(fmt)) {
            case AV_SAMPLE_FMT_S16: reinterpret_cast<int16_t *>(d)[k] = int16_t(quantize(in[i])); break;
            case AV_SAMPLE_FMT_S32: reinterpret_cast<int32_t *>(d)[k] = int32_t(quantize(in[i]) * (int64_t(1) << (32 - bits))); break;
            default: reinterpret_cast<float *>(d)[k] = float(in[i]);
            }
        }
    }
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
    for (auto &s : kEncoders)
        tests.push_back(std::async(std::launch::async, [&s] {
            VideoEncoder e;
            if (e.open(s.id, 640, 480, {30, 1}, 23, false) < 0) return false;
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
    for (size_t i = 0; i < tests.size(); ++i)
        if (tests[i].get()) out.push_back({kEncoders[i].id, kEncoders[i].label, kEncoders[i].gpu});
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

bool Exporter::run(const Project &project, ExportSettings s, QString *error)
{
    Project p = project;
    const SoundCodec *sound = SoundCodec::find(s.audioCodec);
    // The mix is made again from the source files at the export rate.
    if (sound) p.sampleRate = sound->rate(s.audioRate > 0 ? s.audioRate : p.sampleRate);
    if (s.to <= 0) s.to = p.duration();
    const int64_t total = s.to - s.from;
    auto fail = [&](const QString &m) { if (error) *error = m; return false; };
    if (total <= 0) return fail(tr("The timeline is empty."));
    s.width = std::max(16, s.width & ~1); s.height = std::max(16, s.height & ~1);
    for (auto &m : p.media) // never overwrite a source file
        if (QFileInfo::exists(m.path) && QFileInfo::exists(s.path) && QFileInfo(m.path) == QFileInfo(s.path)) return fail(tr("This file is used in the project; choose another name."));
    for (auto &t : p.tracks) // rather than a film with holes in it
        for (auto &c : t.clips)
            if (const auto *m = !t.muted ? p.findMedia(c.mediaId) : nullptr) {
                if (!QFileInfo::exists(m->path)) return fail(tr("File not found: %1").arg(QDir::toNativeSeparators(m->path)));
                QString e;
                if (m->kind == MediaKind::Model && !loadMesh(m->path, &e)) return fail(m->name() + ": " + e);
            }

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
        if ((r = ve.open(s.encoder, s.width, s.height, p.fps, s.quality, gh)) < 0) {
            QString m = tr("Cannot start the video encoder: %1").arg(ff::err(r));
            if (s.encoder.startsWith("h264") && std::max(s.width, s.height) > 4096) m += "\n" + tr("Graphics cards do not encode H.264 above 4096 pixels: choose H.265 or AV1.");
            return fail(m);
        }
        vs = avformat_new_stream(out.f, nullptr);
        avcodec_parameters_from_context(vs->codecpar, ve.ctx.get());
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
    const size_t ahead = size_t(s.width) * size_t(s.height) > 9000000 ? 2 : 4; // an 8K picture weighs 133 MB
    Queue<std::vector<Item>> layers(ahead);
    Queue<QImage> pictures(ahead);
    Queue<ff::Frame> frames(ahead);
    FrameRenderer renderer(s.video ? Compositor::create() : Compositor::createCpu());
    std::atomic<bool> bad{false};
    auto stopAll = [&] { layers.abort(); pictures.abort(); frames.abort(); };

    std::thread decode([&] {
        for (int64_t i = s.from; s.video && i < s.to && !m_cancel; ++i)
            if (!layers.push(renderer.gather(p, i, size))) break;
        layers.close();
    });
    std::thread composite([&] {
        while (auto l = layers.pop()) if (!pictures.push(renderer.compose(size, *l))) break;
        pictures.close();
    });
    std::thread convert([&] {
        auto sws = ff::makeSws(s.width, s.height, AV_PIX_FMT_RGBA, s.width, s.height, ve.swFormat, 0, SWS_BILINEAR | SWS_ACCURATE_RND);
        if (sws) sws_setColorspaceDetails(sws.get(), sws_getCoefficients(SWS_CS_DEFAULT), 1, sws_getCoefficients(SWS_CS_ITU709), 0, 0, 1 << 16, 1 << 16);
        int64_t n = 0;
        while (auto im = pictures.pop()) {
            ff::Frame src(av_frame_alloc()), f(av_frame_alloc());
            f->format = ve.swFormat; f->width = s.width; f->height = s.height; f->pts = n++;
            f->colorspace = AVCOL_SPC_BT709; f->color_range = AVCOL_RANGE_MPEG;
            f->color_primaries = AVCOL_PRI_BT709; f->color_trc = AVCOL_TRC_BT709;
            src->format = AV_PIX_FMT_RGBA; src->width = s.width; src->height = s.height;
            src->data[0] = const_cast<uint8_t *>(im->constBits()); src->linesize[0] = int(im->bytesPerLine());
            src->buf[0] = im->isNull() ? nullptr : av_buffer_create(src->data[0], size_t(im->sizeInBytes()), [](void *, uint8_t *) {}, nullptr, AV_BUFFER_FLAG_READONLY);
            if (!sws || !src->buf[0] || av_frame_get_buffer(f.get(), 0) < 0 || sws_scale_frame(sws.get(), f.get(), src.get()) < 0) { bad = true; break; }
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
    return true;
}

} // namespace omc
