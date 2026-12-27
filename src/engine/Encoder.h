// SPDX-License-Identifier: GPL-3.0-or-later
// Video encoder and sample writer, shared by the export and the live studio.
#pragma once
#include "Exporter.h"
#include "core/Model.h"
#include "media/Ff.h"
extern "C" {
#include <libavutil/mastering_display_metadata.h>
}
#include <algorithm>
#include <cmath>
#include <QImage>

namespace omc {

// Colours written in the file. The picture given to the encoder already has them.
enum class Range { Sdr, Hlg, Pq };
inline AVColorTransferCharacteristic transferOf(Range r) { return r == Range::Hlg ? AVCOL_TRC_ARIB_STD_B67 : r == Range::Pq ? AVCOL_TRC_SMPTE2084 : AVCOL_TRC_BT709; }
inline bool canTenBits(const QString &id) { return masterCodec(id) || !id.contains("264"); }

struct VideoEncoder {
    ff::Codec ctx;
    ff::Buffer hwDevice, hwFrames;
    AVPixelFormat swFormat = AV_PIX_FMT_YUV420P;

    // kbps > 0: constant rate, for streaming. Otherwise constant quality q.
    int open(const QString &id, int w, int h, Rational fps, int q, bool globalHeader, int kbps = 0, int depth = 8, Range range = Range::Sdr)
    {
        const bool prores = id.startsWith("prores"), dnx = id.startsWith("dnxhr"), deep = masterCodec(id) || (depth > 8 && canTenBits(id));
        const AVCodec *enc = avcodec_find_encoder_by_name(prores ? "prores_ks" : dnx ? "dnxhd" : id.toUtf8().constData());
        if (!enc) return AVERROR_ENCODER_NOT_FOUND;
        ctx.reset(avcodec_alloc_context3(enc));
        auto *c = ctx.get();
        const bool gpu = !id.startsWith("lib") && !masterCodec(id), vaapi = id.endsWith("vaapi"), av1 = id.contains("av1");
        swFormat = id == "prores_4444" ? AV_PIX_FMT_YUVA444P10 : masterCodec(id) ? AV_PIX_FMT_YUV422P10 : gpu ? (deep ? AV_PIX_FMT_P010 : AV_PIX_FMT_NV12) : deep ? AV_PIX_FMT_YUV420P10 : AV_PIX_FMT_YUV420P;
        c->width = w; c->height = h;
        c->time_base = {fps.den, fps.num};
        c->framerate = {fps.num, fps.den};
        c->pix_fmt = vaapi ? AV_PIX_FMT_VAAPI : swFormat;
        c->gop_size = std::max(1, int(fps.value() * 2));
        c->colorspace = range == Range::Sdr ? AVCOL_SPC_BT709 : AVCOL_SPC_BT2020_NCL; c->color_primaries = range == Range::Sdr ? AVCOL_PRI_BT709 : AVCOL_PRI_BT2020;
        c->color_trc = transferOf(range); c->color_range = AVCOL_RANGE_MPEG;
        c->thread_count = 0;
        if (globalHeader) c->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        // Unknown options are simply ignored by the encoders that lack them.
        auto set = [&](const char *k, const QString &v) { av_opt_set(c, k, v.toUtf8().constData(), AV_OPT_SEARCH_CHILDREN); };
        const QString qs = QString::number(q), aq = QString::number(std::min(255, q * 5));
        if (prores) { set("profile", id == "prores_4444" ? "4444" : "hq"); set("vendor", "apl0"); c->gop_size = 1; }
        else if (dnx) { set("profile", "dnxhr_hqx"); c->gop_size = 1; }
        else if (id.endsWith("nvenc")) { set("preset", "p5"); set("rc", "vbr"); set("cq", av1 ? QString::number(std::min(63, q * 3 / 2)) : qs); c->bit_rate = 0; }
        else if (id.endsWith("amf")) {
            set("usage", "transcoding"); set("quality", "balanced"); set("rc", "cqp");
            for (const char *k : {"qp_i", "qp_p", "qp_b"}) set(k, av1 ? aq : qs);
        } else if (id.endsWith("qsv")) { c->global_quality = av1 ? q * 5 : q; set("preset", "medium"); }
        else if (vaapi) { set("rc_mode", "CQP"); c->global_quality = av1 ? q * 5 : q; if (!av1) set("qp", qs); }
        else if (id.endsWith("videotoolbox")) {
#ifdef __aarch64__                            // 1..100, the best last; the Intel Macs only know bit rates
            c->flags |= AV_CODEC_FLAG_QSCALE; c->global_quality = FF_QP2LAMBDA * std::clamp(110 - 2 * q, 20, 95);
#else
            c->bit_rate = int64_t(w * double(h) * fps.value() * (id.contains("hevc") ? .07 : .11) * std::pow(2., (23 - q) / 6.));
#endif
            if (id.contains("hevc")) set("profile", deep ? "main10" : "main");
        }
        else if (id == "libx264") { set("preset", "medium"); set("crf", qs); }
        else if (id == "libx265") { set("preset", "medium"); set("crf", QString::number(q + 3)); set("x265-params", "log-level=error"); }
        else if (id == "libsvtav1") { set("preset", "7"); set("crf", QString::number(std::min(63, q * 3 / 2 + 2))); }
        if (deep && id.endsWith("amf")) { if (!av1) set("profile", "main10"); set("bitdepth", "10"); }
        if (range == Range::Pq && id == "libx265") // HDR10: Rec.2020 display of 1000 cd/m2
            set("x265-params", "log-level=error:hdr10=1:repeat-headers=1:master-display=G(8500,39850)B(6550,2300)R(35400,14600)WP(15635,16450)L(10000000,50):max-cll=1000,400");
        if (kbps > 0) {
            c->bit_rate = c->rc_max_rate = int64_t(kbps) * 1000; c->rc_buffer_size = int(std::min<int64_t>(INT32_MAX, c->bit_rate * 2));
            c->keyint_min = c->gop_size; c->max_b_frames = av1 || id.contains("hevc") ? 0 : 2; c->global_quality = 0;
            if (id.endsWith("nvenc")) { set("rc", "cbr"); set("cq", "0"); set("preset", "p5"); set("tune", "hq"); set("forced-idr", "1"); set("no-scenecut", "1"); }
            else if (id.endsWith("amf")) { set("rc", "cbr"); set("usage", "low_latency_high_quality"); set("forced_idr", "1"); if (!av1) c->max_b_frames = 0; }
            else if (id.endsWith("qsv")) { set("preset", "faster"); set("forced_idr", "1"); set("scenario", "livestreaming"); }
            else if (vaapi) set("rc_mode", "CBR");
            else if (id.endsWith("videotoolbox")) { c->flags &= ~AV_CODEC_FLAG_QSCALE; c->max_b_frames = 0; set("realtime", "1"); }
            else if (id == "libx264") { av_opt_set(c, "crf", "-1", AV_OPT_SEARCH_CHILDREN); set("preset", h > 1080 ? "superfast" : "veryfast"); set("x264-params", "nal-hrd=cbr:scenecut=0:force-cfr=1"); set("forced-idr", "1"); }
            else if (id == "libx265") { av_opt_set(c, "crf", "-1", AV_OPT_SEARCH_CHILDREN); set("preset", "ultrafast"); set("x265-params", "log-level=error:scenecut=0"); set("forced-idr", "1"); }
            else if (id == "libsvtav1") { set("crf", "0"); set("preset", "10"); set("svtav1-params", "rc=2:pred-struct=1"); c->rc_max_rate = 0; c->rc_buffer_size = 0; }
        }
        if (vaapi) {
            AVBufferRef *d = nullptr;
            int r = av_hwdevice_ctx_create(&d, AV_HWDEVICE_TYPE_VAAPI, nullptr, nullptr, 0);
            if (r < 0) return r;
            hwDevice.reset(d);
            hwFrames.reset(av_hwframe_ctx_alloc(d));
            if (!hwFrames) return AVERROR(ENOMEM);
            auto *f = reinterpret_cast<AVHWFramesContext *>(hwFrames->data);
            f->format = AV_PIX_FMT_VAAPI; f->sw_format = swFormat; f->width = w; f->height = h; f->initial_pool_size = 24;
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

// Tells the player what the HDR10 pictures were made for. Read by the MP4, MOV and MKV writers.
inline void addHdr10(AVStream *s)
{
    size_t n = 0;
    if (auto *m = av_mastering_display_metadata_alloc_size(&n)) {
        const int xy[8] = {35400, 14600, 8500, 39850, 6550, 2300, 15635, 16450};
        for (int i = 0; i < 3; ++i) for (int k = 0; k < 2; ++k) m->display_primaries[i][k] = {xy[i * 2 + k], 50000};
        m->white_point[0] = {xy[6], 50000}; m->white_point[1] = {xy[7], 50000};
        m->min_luminance = {50, 10000}; m->max_luminance = {1000, 1};
        m->has_primaries = m->has_luminance = 1;
        if (!av_packet_side_data_add(&s->codecpar->coded_side_data, &s->codecpar->nb_coded_side_data, AV_PKT_DATA_MASTERING_DISPLAY_METADATA, m, n, 0)) av_free(m);
    }
    if (auto *l = av_content_light_metadata_alloc(&n)) {
        l->MaxCLL = 1000; l->MaxFALL = 400;
        if (!av_packet_side_data_add(&s->codecpar->coded_side_data, &s->codecpar->nb_coded_side_data, AV_PKT_DATA_CONTENT_LIGHT_LEVEL, l, n, 0)) av_free(l);
    }
}

// RGBA picture (8 or 16 bits) -> frame of the encoder. Null when memory runs out.
struct PictureConverter {
    ff::Sws sws; int w, h; AVPixelFormat fmt; int threads; Range range; bool deep = false, alpha;
    PictureConverter(int w_, int h_, AVPixelFormat f, int threads_ = 0, Range r = Range::Sdr) : w(w_), h(h_), fmt(f), threads(threads_), range(r)
    {
        const auto *d = av_pix_fmt_desc_get(f);
        alpha = d && (d->flags & AV_PIX_FMT_FLAG_ALPHA);
        make();
    }
    void make()
    {
        sws = ff::makeSws(w, h, deep ? AV_PIX_FMT_RGBA64 : AV_PIX_FMT_RGBA, w, h, fmt, threads, SWS_BILINEAR | SWS_ACCURATE_RND);
        if (sws) sws_setColorspaceDetails(sws.get(), sws_getCoefficients(SWS_CS_DEFAULT), 1, sws_getCoefficients(range == Range::Sdr ? SWS_CS_ITU709 : SWS_CS_BT2020), 0, 0, 1 << 16, 1 << 16);
    }
    ff::Frame operator()(const QImage &picture, int64_t pts)
    {
        if (deep != (picture.depth() == 64)) { deep = !deep; make(); }
        const QImage im = alpha ? picture.convertToFormat(deep ? QImage::Format_RGBA64 : QImage::Format_RGBA8888) : picture;
        ff::Frame src(av_frame_alloc()), f(av_frame_alloc());
        f->format = fmt; f->width = w; f->height = h; f->pts = pts;
        f->colorspace = range == Range::Sdr ? AVCOL_SPC_BT709 : AVCOL_SPC_BT2020_NCL; f->color_range = AVCOL_RANGE_MPEG;
        f->color_primaries = range == Range::Sdr ? AVCOL_PRI_BT709 : AVCOL_PRI_BT2020; f->color_trc = transferOf(range);
        src->format = deep ? AV_PIX_FMT_RGBA64 : AV_PIX_FMT_RGBA; src->width = w; src->height = h;
        src->data[0] = const_cast<uint8_t *>(im.constBits()); src->linesize[0] = int(im.bytesPerLine());
        src->buf[0] = im.isNull() ? nullptr : av_buffer_create(src->data[0], size_t(im.sizeInBytes()), [](void *, uint8_t *) {}, nullptr, AV_BUFFER_FLAG_READONLY);
        if (!sws || !src->buf[0] || av_frame_get_buffer(f.get(), 0) < 0 || sws_scale_frame(sws.get(), f.get(), src.get()) < 0) return {};
        return f;
    }
};

} // namespace omc
