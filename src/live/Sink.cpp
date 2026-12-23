// SPDX-License-Identifier: GPL-3.0-or-later
#include "Sink.h"
#include "Feed.h"
#include <chrono>

namespace omc {

Sink::Sink(QString url, QString format, bool file, const AVCodecContext *v, const AVCodecContext *a)
    : m_url(std::move(url)), m_format(std::move(format)), m_file(file)
{
    const AVCodecContext *c[2] = {v, a};
    int64_t rate = 0;
    for (int i = 0; i < 2; ++i) {
        m_par[i] = avcodec_parameters_alloc();
        avcodec_parameters_from_context(m_par[i], c[i]);
        m_tb[i] = c[i]->time_base;
        rate += c[i]->bit_rate;
    }
    // A server may fall four seconds behind, a disk half a minute.
    m_limit = std::max<int64_t>(4 << 20, rate / 8 * (file ? 30 : 4));
    m_thread = std::thread([this] { run(); });
}

Sink::~Sink()
{
    close();
    for (auto &p : m_par) avcodec_parameters_free(&p);
}

void Sink::close()
{
    if (!m_thread.joinable()) return;
    { std::lock_guard l(m_mutex); m_end = true; }
    m_deadline = liveNow() + (m_file ? 30'000'000 : 4'000'000);
    m_cv.notify_all();
    m_thread.join();
}

int Sink::interrupted(void *p) { const int64_t d = static_cast<Sink *>(p)->m_deadline; return d && liveNow() > d; }

void Sink::push(const AVPacket *p, bool video)
{
    std::lock_guard l(m_mutex);
    if (m_state == State::Failed || m_end) return;
    const bool key = video && (p->flags & AV_PKT_FLAG_KEY);
    if (m_waiting > m_limit && !m_needKey) { // too slow: forget the past, start again on a full picture
        for (auto &e : m_queue) m_lost += e.video;
        m_queue.clear(); m_waiting = 0; m_needKey = true;
    }
    if (m_needKey) {
        if (!key) { if (video && m_begun) ++m_lost; return; }
        m_needKey = false;
    }
    m_queue.push_back({ff::Packet(av_packet_clone(p)), video});
    m_waiting += p->size;
    m_cv.notify_one();
}

Sink::Stats Sink::stats() const
{
    std::lock_guard l(m_mutex);
    return {m_state, m_kbps, m_bytes, m_lost, m_begun ? double(liveNow() - m_begun) / 1e6 : 0, m_error};
}

void Sink::run()
{
    int wait = 1;
    while (session()) {
        const State after = m_file ? State::Failed : State::Retrying;
        { std::lock_guard l(m_mutex); m_state = after; m_queue.clear(); m_waiting = 0; m_needKey = true; m_kbps = 0; }
        if (m_file) return;
        std::unique_lock l(m_mutex);
        if (m_cv.wait_for(l, std::chrono::seconds(wait), [&] { return m_end; })) break;
        wait = std::min(10, wait * 2);
    }
    if (m_state != State::Failed) m_state = State::Stopped;
}

// Returns true when it broke and is worth another try.
bool Sink::session()
{
    auto fail = [this](int e) { std::lock_guard l(m_mutex); if (!m_end) m_error = ff::err(e); return !m_end; };
    {
        std::unique_lock l(m_mutex); // nothing to say before the first full picture
        m_cv.wait(l, [&] { return m_end || !m_queue.empty(); });
        if (m_queue.empty()) return false;
    }
    struct Out { AVFormatContext *f = nullptr; ~Out() { if (f) { if (f->pb && !(f->oformat->flags & AVFMT_NOFILE)) avio_closep(&f->pb); avformat_free_context(f); } } } out;
    const QByteArray url = m_url.toUtf8();
    int r = avformat_alloc_output_context2(&out.f, nullptr, m_format.toUtf8().constData(), url.constData());
    if (r < 0) return fail(r);
    out.f->interrupt_callback = {interrupted, this};
    out.f->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;
    AVStream *st[2];
    for (int i = 0; i < 2; ++i) {
        st[i] = avformat_new_stream(out.f, nullptr);
        avcodec_parameters_copy(st[i]->codecpar, m_par[i]);
        st[i]->codecpar->codec_tag = 0;
        if (m_format == "mp4" && m_par[i]->codec_id == AV_CODEC_ID_HEVC) st[i]->codecpar->codec_tag = MKTAG('h', 'v', 'c', '1');
        st[i]->time_base = m_tb[i];
        if (!i) st[0]->avg_frame_rate = av_inv_q(m_tb[0]);
    }
    // A transport stream has no header: every full picture must carry its own.
    std::unique_ptr<AVBSFContext, ff::Del<av_bsf_free>> bsf;
    if (m_format == "mpegts") {
        AVBSFContext *b = nullptr;
        if (av_bsf_alloc(av_bsf_get_by_name("dump_extra"), &b) >= 0) {
            bsf.reset(b);
            avcodec_parameters_copy(b->par_in, m_par[0]); b->time_base_in = m_tb[0];
            if (av_bsf_init(b) < 0) bsf.reset();
        }
    }
    m_deadline = liveNow() + 10'000'000;
    AVDictionary *o = nullptr;
    if (m_url.startsWith("rtmp")) av_dict_set(&o, "rtmp_live", "live", 0);
    if (!(out.f->oformat->flags & AVFMT_NOFILE)) r = avio_open2(&out.f->pb, url.constData(), AVIO_FLAG_WRITE, &out.f->interrupt_callback, &o);
    av_dict_free(&o);
    if (r < 0) return fail(r);
    if (m_format == "flv") av_dict_set(&o, "flvflags", "no_duration_filesize", 0);
    if (m_format == "mp4") av_dict_set(&o, "movflags", "hybrid_fragmented+frag_keyframe", 0); // readable even after a power cut
    out.f->max_interleave_delta = 2'000'000;
    r = avformat_write_header(out.f, &o);
    av_dict_free(&o);
    if (r < 0) return fail(r);

    double zero = -1;                         // time of the first picture, in seconds
    int64_t count = 0, since = liveNow();
    for (;;) {
        Entry e;
        {
            std::unique_lock l(m_mutex);
            m_cv.wait(l, [&] { return m_end || !m_queue.empty(); });
            if (m_queue.empty()) break;
            e = std::move(m_queue.front());
            m_queue.pop_front();
            m_waiting -= e.p->size;
            if (!m_end) m_deadline = liveNow() + 10'000'000;
        }
        AVPacket *p = e.p.get();
        const int i = e.video ? 0 : 1;
        if (zero < 0) { if (!e.video) continue; zero = double(p->dts) * av_q2d(m_tb[0]); }
        const int64_t shift = std::llround(zero / av_q2d(m_tb[i]));
        p->dts -= shift; p->pts -= shift;
        if (i == 1 && p->pts < 0) continue;   // sound from before the first picture
        const int size = p->size;
        if (bsf && e.video) { if ((r = av_bsf_send_packet(bsf.get(), p)) < 0 || (r = av_bsf_receive_packet(bsf.get(), p)) < 0) return fail(r); }
        if (e.video && !p->duration) p->duration = 1;
        p->stream_index = i;
        av_packet_rescale_ts(p, m_tb[i], st[i]->time_base);
        if ((r = av_interleaved_write_frame(out.f, p)) < 0) return fail(r);
        if (m_state != State::Running) { std::lock_guard l(m_mutex); m_state = State::Running; m_error.clear(); if (!m_begun) m_begun = liveNow(); }
        m_bytes += size; count += size;
        if (const int64_t now = liveNow(); now - since > 1'000'000) { m_kbps = double(count) * 8000 / double(now - since); count = 0; since = now; }
    }
    m_deadline = liveNow() + (m_file ? 60'000'000 : 4'000'000);
    r = av_write_trailer(out.f);
    if (r < 0 && m_file) { fail(r); std::lock_guard l(m_mutex); m_error = ff::err(r); m_state = State::Failed; }
    return false;
}

} // namespace omc
