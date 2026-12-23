// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/display.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}
#include <QString>
#include <memory>

namespace omc::ff {
template <auto Fn> struct Del { template <class T> void operator()(T *p) const { Fn(&p); } };
using Format = std::unique_ptr<AVFormatContext, Del<avformat_close_input>>;
using Codec = std::unique_ptr<AVCodecContext, Del<avcodec_free_context>>;
using Frame = std::unique_ptr<AVFrame, Del<av_frame_free>>;
using Packet = std::unique_ptr<AVPacket, Del<av_packet_free>>;
using Swr = std::unique_ptr<SwrContext, Del<swr_free>>;
using Buffer = std::unique_ptr<AVBufferRef, Del<av_buffer_unref>>;
struct SwsDel { void operator()(SwsContext *p) const { sws_freeContext(p); } };
using Sws = std::unique_ptr<SwsContext, SwsDel>;

inline QString err(int e)
{
    char b[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(e, b, sizeof b);
    return QString::fromUtf8(b);
}

// Multithreaded scaler (slices are spread over `threads` threads).
inline Sws makeSws(int sw, int sh, AVPixelFormat sf, int dw, int dh, AVPixelFormat df, int threads, int flags = SWS_BILINEAR)
{
    Sws c(sws_alloc_context());
    if (!c) return {};
    av_opt_set_int(c.get(), "srcw", sw, 0); av_opt_set_int(c.get(), "srch", sh, 0);
    av_opt_set_int(c.get(), "dstw", dw, 0); av_opt_set_int(c.get(), "dsth", dh, 0);
    av_opt_set_pixel_fmt(c.get(), "src_format", sf, 0);
    av_opt_set_pixel_fmt(c.get(), "dst_format", df, 0);
    av_opt_set_int(c.get(), "sws_flags", flags, 0);
    av_opt_set_int(c.get(), "threads", threads, 0);
    if (sws_init_context(c.get(), nullptr, nullptr) < 0) return {};
    return c;
}

Format open(const QString &path, QString *error = nullptr, bool still = false);
// Opens the decoder of the best stream of a type. Returns the stream index or <0.
int openDecoder(AVFormatContext *, AVMediaType, Codec &out, int threads);
int rotationOf(const AVStream *); // clockwise degrees: 0, 90, 180, 270
} // namespace omc::ff
