// SPDX-License-Identifier: GPL-3.0-or-later
#include "Feed.h"
#include "media/Ff.h"
#include "media/Media.h"
#include "core/Document.h"
#include "core/Edit.h"
#include "render/FrameRenderer.h"
extern "C" {
#include <libavdevice/avdevice.h>
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
}
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImageReader>
#include <QOperatingSystemVersion>
#include <QScreen>
#include <chrono>
#include <cmath>
#ifdef Q_OS_WIN
#include <qscreen_platform.h>
#include <windows.h>
#include <dwmapi.h>
#elif defined(Q_OS_MACOS)
#include "MacCapture.h"
#include <CoreGraphics/CoreGraphics.h>
#endif

namespace omc {

int64_t liveNow() { return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
static QString say(const char *s) { return QCoreApplication::translate("Feed", s); }

namespace {

struct Graph { AVFilterGraph *g = nullptr; AVFilterContext *sink = nullptr; ~Graph() { avfilter_graph_free(&g); } };

class ThreadFeed : public Feed {
public:
    ~ThreadFeed() override { stop(); }
protected:
    template <class F> void begin(F f) { m_thread = std::thread(std::move(f)); }
    void stop() { m_stop = true; if (m_thread.joinable()) m_thread.join(); }
    bool nap(int ms) const { for (int i = 0; i < ms && !m_stop; i += 10) std::this_thread::sleep_for(std::chrono::milliseconds(10)); return !m_stop; }
    std::atomic<bool> m_stop{false};
    std::thread m_thread;
};

// Screens, windows and cameras, through FFmpeg.
class CaptureFeed : public ThreadFeed {
public:
    struct Way { QString format, url; QList<QPair<QByteArray, QByteArray>> options; QString graph; }; // graph: a filter that captures by itself
    CaptureFeed(QList<Way> w, bool alpha) : m_ways(std::move(w)), m_alpha(alpha) { begin([this] { run(); }); }
    ~CaptureFeed() override { stop(); }
private:
    static int interrupted(void *p) { return static_cast<CaptureFeed *>(p)->m_stop; }

    void run()
    {
        while (!m_stop) {
            QString e = say(QT_TRANSLATE_NOOP("Feed", "Nothing to capture."));
            for (auto &w : m_ways) {
                const bool worked = w.graph.isEmpty() ? device(w, e) : graph(w, e);
                if (m_stop) return;
                if (worked) { e = say(QT_TRANSLATE_NOOP("Feed", "The capture stopped, trying again…")); break; }
            }
            complain(e);
            if (!nap(1500)) return;
        }
    }

    bool graph(const Way &w, QString &e) // true when at least one picture came
    {
        Graph gr;
        gr.g = avfilter_graph_alloc();
        AVFilterInOut *in = nullptr, *out = nullptr;
        AVFilterContext *sink = nullptr;
        int r = avfilter_graph_create_filter(&sink, avfilter_get_by_name("buffersink"), "out", nullptr, nullptr, gr.g);
        if (r >= 0) {
            in = avfilter_inout_alloc();
            in->name = av_strdup("out"); in->filter_ctx = sink; in->pad_idx = 0; in->next = nullptr;
            r = avfilter_graph_parse_ptr(gr.g, w.graph.toUtf8().constData(), &in, &out, nullptr);
        }
        avfilter_inout_free(&in); avfilter_inout_free(&out);
        if (r >= 0) r = avfilter_graph_config(gr.g, nullptr);
        if (r < 0) { e = ff::err(r); return false; }
        bool any = false;
        ff::Frame f(av_frame_alloc());
        while (!m_stop) {
            r = av_buffersink_get_frame_flags(sink, f.get(), AV_BUFFERSINK_FLAG_NO_REQUEST);
            if (r == AVERROR(EAGAIN)) {
                // A still screen gives nothing: ask again rather than wait for ever.
                r = avfilter_graph_request_oldest(gr.g);
                if (r == AVERROR(EAGAIN)) { std::this_thread::sleep_for(std::chrono::milliseconds(2)); continue; }
                if (r < 0) break;
                continue;
            }
            if (r < 0) break;
            any = true;
            deliver(f.get());
            av_frame_unref(f.get());
        }
        if (!any) e = ff::err(r);
        return any;
    }

    bool device(const Way &w, QString &e)
    {
        const AVInputFormat *in = av_find_input_format(w.format.toUtf8().constData());
        if (!in) { e = say(QT_TRANSLATE_NOOP("Feed", "This capture does not exist on this system.")); return false; }
        AVDictionary *o = nullptr;
        for (auto &[k, v] : w.options) av_dict_set(&o, k.constData(), v.constData(), 0);
        AVFormatContext *raw = avformat_alloc_context();
        raw->interrupt_callback = {interrupted, this};
        raw->flags |= AVFMT_FLAG_NOBUFFER;
        int r = avformat_open_input(&raw, w.url.toUtf8().constData(), in, &o);
        av_dict_free(&o);
        if (r < 0) { e = ff::err(r); return false; }
        ff::Format f(raw);
        if ((r = avformat_find_stream_info(f.get(), nullptr)) < 0) { e = ff::err(r); return false; }
        ff::Codec c;
        const int s = ff::openDecoder(f.get(), AVMEDIA_TYPE_VIDEO, c, 1); // one thread: no waiting pictures
        if (s < 0) { e = ff::err(s); return false; }
        ff::Packet p(av_packet_alloc());
        ff::Frame fr(av_frame_alloc());
        bool any = false;
        int bad = 0;
        while (!m_stop) {
            r = av_read_frame(f.get(), p.get());
            if (r == AVERROR(EAGAIN)) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); continue; }
            if (r < 0) break;
            if (p->stream_index == s && avcodec_send_packet(c.get(), p.get()) >= 0)
                while (avcodec_receive_frame(c.get(), fr.get()) >= 0) { any = true; deliver(fr.get()); av_frame_unref(fr.get()); }
            else if (p->stream_index == s && ++bad > 100) { av_packet_unref(p.get()); r = AVERROR_INVALIDDATA; break; }
            av_packet_unref(p.get());
        }
        if (!any) e = ff::err(r);
        return any;
    }

    void deliver(const AVFrame *f)
    {
        if (f->width <= 0 || f->height <= 0) return;
        if (f->format == AV_PIX_FMT_BGRA || f->format == AV_PIX_FMT_BGR0) { // screens: only two channels to swap
            const QImage view(f->data[0], f->width, f->height, f->linesize[0], m_alpha && f->format == AV_PIX_FMT_BGRA ? QImage::Format_ARGB32_Premultiplied : QImage::Format_RGB32);
            show(view.convertToFormat(QImage::Format_RGBA8888_Premultiplied));
            return;
        }
        const int key[3] = {f->width, f->height, f->format};
        if (!m_sws || !std::equal(key, key + 3, m_key)) {
            m_sws = ff::makeSws(f->width, f->height, AVPixelFormat(f->format), f->width, f->height, AV_PIX_FMT_RGBA, 0, SWS_BILINEAR | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT);
            std::copy(key, key + 3, m_key);
            if (!m_sws) return;
            const bool full = f->color_range == AVCOL_RANGE_JPEG || f->format == AV_PIX_FMT_YUVJ422P || f->format == AV_PIX_FMT_YUVJ420P;
            const int space = f->colorspace == AVCOL_SPC_UNSPECIFIED ? (f->height > 576 ? SWS_CS_ITU709 : SWS_CS_ITU601) : f->colorspace;
            sws_setColorspaceDetails(m_sws.get(), sws_getCoefficients(space), full, sws_getCoefficients(SWS_CS_DEFAULT), 1, 0, 1 << 16, 1 << 16);
        }
        QImage im(f->width, f->height, QImage::Format_RGBA8888_Premultiplied);
        if (im.isNull()) return;
        uint8_t *dst[4] = {im.bits()}; const int ls[4] = {int(im.bytesPerLine())};
        sws_scale(m_sws.get(), f->data, f->linesize, 0, f->height, dst, ls);
        show(im);
    }

    QList<Way> m_ways;
    bool m_alpha;
    ff::Sws m_sws; int m_key[3] = {};
};

#ifdef Q_OS_MACOS
class MacFeed : public ThreadFeed {
public:
    MacFeed(const MacCapture::Wanted &w)
    {
        begin([this, w] {
            while (!m_stop) {
                {
                    std::atomic<bool> any{false};
                    MacCapture c(w, [&](const uint8_t *p, int width, int height, int stride) {
                        const QImage view(p, width, height, stride, w.kind == MacCapture::Kind::Window ? QImage::Format_ARGB32_Premultiplied : QImage::Format_RGB32);
                        show(view.convertToFormat(QImage::Format_RGBA8888_Premultiplied));
                        any = true;
                    });
                    while (!m_stop && c.running()) nap(50);
                    if (m_stop) return;
                    const QString e = c.error();
                    complain(!e.isEmpty() ? e : any ? say(QT_TRANSLATE_NOOP("Feed", "The capture stopped, trying again…")) : say(QT_TRANSLATE_NOOP("Feed", "Nothing to capture.")));
                }
                if (!nap(1500)) return;
            }
        });
    }
    ~MacFeed() override { stop(); }
};

uint32_t displayOf(const QScreen *s) // both count from the top left of the main screen, in points
{
    CGDirectDisplayID ids[32]; uint32_t n = 0;
    if (CGGetActiveDisplayList(32, ids, &n) != kCGErrorSuccess) return CGMainDisplayID();
    for (uint32_t i = 0; i < n; ++i) {
        const CGRect r = CGDisplayBounds(ids[i]);
        if (QRect(int(r.origin.x), int(r.origin.y), int(r.size.width), int(r.size.height)) == s->geometry()) return ids[i];
    }
    return CGMainDisplayID();
}
#endif

// A film or a montage, played in a loop. The sound follows the same clock.
class MovieFeed : public ThreadFeed {
public:
    MovieFeed(Snapshot p, QSize out)
    {
        m_movie = p; m_startUs = liveNow() + 150000;
        begin([this, p, out] {
            FrameRenderer r(Compositor::createCpu());
            r.setQuality(Quality::Draft, &m_stop);
            const int64_t total = std::max<int64_t>(1, p->duration());
            int64_t last = -1;
            while (!m_stop) {
                const double t = double(liveNow() - m_startUs) / 1e6;
                const int64_t n = std::max<int64_t>(0, int64_t(t * p->fps.value())) % total;
                if (n == last) { std::this_thread::sleep_for(std::chrono::milliseconds(2)); continue; }
                last = n;
                const QImage im = r.render(*p, n, out);
                if (!im.isNull()) show(im);
            }
        });
    }
    ~MovieFeed() override { stop(); }
};

class StillFeed : public Feed {
public:
    explicit StillFeed(QImage im, const QString &e = {}) { if (im.isNull()) complain(e); else show(im.convertToFormat(QImage::Format_RGBA8888_Premultiplied)); }
};

QScreen *screenNamed(const QString &n)
{
    for (auto *s : QGuiApplication::screens()) if (s->name() == n) return s;
    return QGuiApplication::primaryScreen();
}

} // namespace

QList<CaptureChoice> screenChoices()
{
    QList<CaptureChoice> l;
    int i = 0;
    for (auto *s : QGuiApplication::screens()) {
        const QSize z = (QSizeF(s->size()) * s->devicePixelRatio()).toSize();
        l << CaptureChoice{s->name(), say(QT_TRANSLATE_NOOP("Feed", "Screen %1 · %2 × %3")).arg(++i).arg(z.width()).arg(z.height()) + (s == QGuiApplication::primaryScreen() ? " · " + say(QT_TRANSLATE_NOOP("Feed", "main")) : "")};
    }
    return l;
}

#ifdef Q_OS_WIN
static QString windowTarget(HWND h, QString *title = nullptr) // executable|class|title
{
    wchar_t t[512] = {}, c[256] = {}, x[MAX_PATH] = {};
    GetWindowTextW(h, t, 512); GetClassNameW(h, c, 256);
    DWORD pid = 0; GetWindowThreadProcessId(h, &pid);
    if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) { DWORD n = MAX_PATH; QueryFullProcessImageNameW(p, 0, x, &n); CloseHandle(p); }
    if (title) *title = QString::fromWCharArray(t);
    return QFileInfo(QDir::fromNativeSeparators(QString::fromWCharArray(x))).fileName() + '|' + QString::fromWCharArray(c) + '|' + QString::fromWCharArray(t);
}
static QList<HWND> topWindows()
{
    QList<HWND> l;
    EnumWindows([](HWND h, LPARAM p) -> BOOL {
        int cloaked = 0;
        DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof cloaked);
        DWORD pid = 0; GetWindowThreadProcessId(h, &pid);
        if (IsWindowVisible(h) && !cloaked && GetWindowTextLengthW(h) > 0 && !(GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) && pid != GetCurrentProcessId())
            reinterpret_cast<QList<HWND> *>(p)->append(h);
        return TRUE;
    }, LPARAM(&l));
    return l;
}
// The same window, or the best match after a restart: the title often changes.
static HWND findWindow(const QString &target)
{
    HWND second = nullptr;
    const QString start = target.section('|', 0, 1);
    for (HWND h : topWindows()) {
        const QString t = windowTarget(h);
        if (t == target) return h;
        if (!second && t.section('|', 0, 1) == start) second = h;
    }
    return second;
}
#endif

QList<CaptureChoice> windowChoices()
{
    QList<CaptureChoice> l;
#ifdef Q_OS_WIN
    for (HWND h : topWindows()) { QString title; const QString t = windowTarget(h, &title); l << CaptureChoice{t, title + "  ·  " + t.section('|', 0, 0)}; }
#elif defined(Q_OS_MACOS)
    for (auto &w : MacCapture::windows()) l << CaptureChoice{w.target, w.label};
#endif
    return l;
}

QList<CaptureChoice> cameraChoices()
{
    QList<CaptureChoice> l;
#ifdef Q_OS_WIN
    avdevice_register_all();
    AVDeviceInfoList *d = nullptr;
    if (avdevice_list_input_sources(av_find_input_format("dshow"), nullptr, nullptr, &d) >= 0 && d)
        for (int i = 0; i < d->nb_devices; ++i) {
            bool video = false;
            for (int k = 0; k < d->devices[i]->nb_media_types; ++k) video |= d->devices[i]->media_types[k] == AVMEDIA_TYPE_VIDEO;
            if (video) l << CaptureChoice{QString::fromUtf8(d->devices[i]->device_name), QString::fromUtf8(d->devices[i]->device_description)};
        }
    avdevice_free_list_devices(&d);
#elif defined(Q_OS_MACOS)
    for (auto &c : MacCapture::cameras()) l << CaptureChoice{c.target, c.label};
#else
    for (auto &n : QDir("/sys/class/video4linux").entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        QFile f("/sys/class/video4linux/" + n + "/name"), k("/sys/class/video4linux/" + n + "/index");
        if (k.open(QIODevice::ReadOnly) && k.readAll().trimmed() != "0") continue; // metadata node of the same camera
        l << CaptureChoice{"/dev/" + n, f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()).trimmed() : n};
    }
#endif
    return l;
}

QString Feed::identity(const LiveSource &s, const LiveSetup &l)
{
    QString k = QString("%1|%2").arg(int(s.kind)).arg(s.target);
    switch (s.kind) {
    case SourceKind::Screen: case SourceKind::Window: k += QString("|%1|%2|%3x%4").arg(l.fps).arg(s.cursor).arg(s.scale <= 1 ? l.width : 0).arg(s.scale <= 1 ? l.height : 0); break;
    case SourceKind::Camera: k += '|' + s.mode; break;
    case SourceKind::Movie: case SourceKind::Project: k += '|' + s.id + QString("|%1x%2").arg(l.width).arg(l.height); break; // its own position in time
    case SourceKind::Image: k += '|' + QString::number(QFileInfo(s.target).lastModified().toMSecsSinceEpoch()); break;
    case SourceKind::Text: k += QString("|%1|%2|%3x%4").arg(s.colour.name()).arg(s.textSize).arg(l.width).arg(l.height); break;
    case SourceKind::Colour: k += '|' + s.colour.name(); break;
    }
    return k;
}

std::shared_ptr<Feed> Feed::open(const LiveSource &s, const LiveSetup &l, Snapshot timeline)
{
    static const bool once = [] { avdevice_register_all(); return true; }();
    Q_UNUSED(once);
    const QSize out(l.width, l.height);
#ifndef Q_OS_MACOS
    using Way = CaptureFeed::Way;
#endif
    const QByteArray fps = QByteArray::number(l.fps);
    switch (s.kind) {
    case SourceKind::Colour: { QImage im(l.width / 8, l.height / 8, QImage::Format_RGBA8888_Premultiplied); im.fill(s.colour); return std::make_shared<StillFeed>(im); }
    case SourceKind::Image: {
        QImageReader r(s.target);
        r.setAutoTransform(true);
        if (r.size().width() > 8192 || r.size().height() > 8192) r.setScaledSize(r.size().scaled(8192, 8192, Qt::KeepAspectRatio));
        else if (s.target.endsWith(".svg", Qt::CaseInsensitive)) r.setScaledSize(r.size().scaled(out, Qt::KeepAspectRatio)); // sharp at any size
        const QImage im = r.read();
        return std::make_shared<StillFeed>(im, r.errorString());
    }
    case SourceKind::Text: {
        Clip c;
        c.kind = ClipKind::Title; c.length = 1; c.text = s.target; c.color = s.colour; c.textSize = s.textSize;
        return std::make_shared<StillFeed>(renderTitle(c, out), QString());
    }
    case SourceKind::Movie: case SourceKind::Project: {
        Project p;
        QString e;
        if (s.kind == SourceKind::Project && s.target.isEmpty() && timeline) p = *timeline;
        else if (s.target.endsWith(".omc", Qt::CaseInsensitive)) { if (!Document::read(s.target, p, &e)) return std::make_shared<StillFeed>(QImage(), e); }
        else {
            MediaItem m;
            if (!probeMedia(s.target, m, &e)) return std::make_shared<StillFeed>(QImage(), e);
            p = Project::createDefault();
            p.width = std::max(2, m.width ? m.width : l.width); p.height = std::max(2, m.height ? m.height : l.height);
            if (m.fps.num > 0 && m.fps.value() <= 120) p.fps = m.fps;
            m.id = "m"; p.media.push_back(m);
            edit::addMedia(p, "m", 0);
        }
        if (p.duration() <= 0) return std::make_shared<StillFeed>(QImage(), say(QT_TRANSLATE_NOOP("Feed", "This montage is empty.")));
        p.sampleRate = 48000;
        const QSize z = QSize(p.width, p.height).scaled(out, Qt::KeepAspectRatio);
        return std::make_shared<MovieFeed>(std::make_shared<const Project>(p), QSize(std::max(2, z.width() & ~1), std::max(2, z.height() & ~1)));
    }
    case SourceKind::Screen: {
        QScreen *sc = screenNamed(s.target);
        if (!sc) return std::make_shared<StillFeed>(QImage(), say(QT_TRANSLATE_NOOP("Feed", "Nothing to capture.")));
#ifdef Q_OS_MACOS
        const bool small = s.scale <= 1; // shrunk by the system when the picture is smaller than the screen
        return std::make_shared<MacFeed>(MacCapture::Wanted{MacCapture::Kind::Screen, displayOf(sc), {}, small ? l.width : 0, small ? l.height : 0, double(l.fps), s.cursor});
#else
        const QSize real = (QSizeF(sc->size()) * sc->devicePixelRatio()).toSize();
        QList<Way> ways;
#ifdef Q_OS_WIN
        // Shrunk by the graphics card when the picture is smaller than the screen.
        QString size;
        if (s.scale <= 1 && (real.width() > l.width || real.height() > l.height)) {
            const QSize z = real.scaled(out, Qt::KeepAspectRatio);
            size = QString(":width=%1:height=%2:resize_mode=scale:scale_mode=bicubic").arg(z.width() & ~1).arg(z.height() & ~1);
        }
        HMONITOR mon = nullptr;
        if (auto *n = sc->nativeInterface<QNativeInterface::QWindowsScreen>()) mon = n->handle();
        const Way wgc{{}, {}, {}, QString("gfxcapture=hmonitor=%1:max_framerate=%2:capture_cursor=%3%4,hwdownload,format=bgra").arg(quint64(mon)).arg(l.fps).arg(int(s.cursor)).arg(size)};
        const Way dda{{}, {}, {}, QString("ddagrab=output_idx=%1:framerate=%2:draw_mouse=%3,hwdownload,format=bgra").arg(QGuiApplication::screens().indexOf(sc)).arg(l.fps).arg(int(s.cursor))};
        // Before Windows 11, the first one draws a yellow frame around the screen.
        if (QOperatingSystemVersion::current() >= QOperatingSystemVersion::Windows11) ways << wgc << dda; else ways << dda << wgc;
        MONITORINFO mi{}; mi.cbSize = sizeof mi;
        if (mon && GetMonitorInfoW(mon, &mi))
            ways << Way{"gdigrab", "desktop", {{"framerate", fps}, {"draw_mouse", s.cursor ? "1" : "0"}, {"offset_x", QByteArray::number(mi.rcMonitor.left)}, {"offset_y", QByteArray::number(mi.rcMonitor.top)},
                {"video_size", QByteArray::number(mi.rcMonitor.right - mi.rcMonitor.left) + 'x' + QByteArray::number(mi.rcMonitor.bottom - mi.rcMonitor.top)}}, {}};
#else
        const QPoint at = sc->geometry().topLeft();
        const QByteArray display = qgetenv("DISPLAY");
        if (!qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY"))
            return std::make_shared<StillFeed>(QImage(), say(QT_TRANSLATE_NOOP("Feed", "Under Wayland the screen cannot be captured yet: open an \"Xorg\" session at login.")));
        ways << Way{"x11grab", QString("%1+%2,%3").arg(QString::fromLatin1(display)).arg(at.x()).arg(at.y()),
            {{"framerate", fps}, {"draw_mouse", s.cursor ? "1" : "0"}, {"video_size", QByteArray::number(real.width()) + 'x' + QByteArray::number(real.height())}}, {}};
#endif
        return std::make_shared<CaptureFeed>(ways, false);
#endif
    }
    case SourceKind::Window: {
#ifdef Q_OS_WIN
        HWND h = findWindow(s.target);
        if (!h) return std::make_shared<StillFeed>(QImage(), say(QT_TRANSLATE_NOOP("Feed", "This window is not open.")));
        return std::make_shared<CaptureFeed>(QList<Way>{
            Way{{}, {}, {}, QString("gfxcapture=hwnd=%1:max_framerate=%2:capture_cursor=%3:premultiplied=1:resize_mode=scale_aspect,hwdownload,format=bgra").arg(quint64(quintptr(h))).arg(l.fps).arg(int(s.cursor))},
            Way{"gdigrab", "title=" + s.target.section('|', 2), {{"framerate", fps}, {"draw_mouse", s.cursor ? "1" : "0"}}, {}}}, true);
#elif defined(Q_OS_MACOS)
        return std::make_shared<MacFeed>(MacCapture::Wanted{MacCapture::Kind::Window, 0, s.target, 0, 0, double(l.fps), s.cursor});
#else
        return std::make_shared<StillFeed>(QImage(), say(QT_TRANSLATE_NOOP("Feed", "Capturing one window does not work on Linux yet: capture the screen and crop it.")));
#endif
    }
    case SourceKind::Camera: {
        const QByteArray size = s.mode.section('@', 0, 0).toLatin1(), rate = s.mode.section('@', 1, 1).toLatin1();
#ifdef Q_OS_MACOS
        return std::make_shared<MacFeed>(MacCapture::Wanted{MacCapture::Kind::Camera, 0, s.target, size.split('x').value(0).toInt(), size.split('x').value(1).toInt(), rate.toDouble(), false});
#else
#ifdef Q_OS_WIN
        const QString f = "dshow", url = "video=" + s.target;
        QList<QPair<QByteArray, QByteArray>> base{{"rtbufsize", "200M"}};
#else
        const QString f = "v4l2", url = s.target;
        QList<QPair<QByteArray, QByteArray>> base;
#endif
        QList<Way> ways;
        auto add = [&](const QByteArray &z, const QByteArray &r, const QByteArray &codec) {
            auto o = base;
            if (!codec.isEmpty()) {
#ifdef Q_OS_WIN
                o.append({"vcodec", codec});
#else
                o.append({"input_format", codec});
#endif
            }
            if (!z.isEmpty()) o.append({"video_size", z});
            if (!r.isEmpty()) o.append({"framerate", r});
            ways << Way{f, url, o, {}};
        };
        if (!size.isEmpty()) { add(size, rate, "mjpeg"); add(size, rate, {}); add(size, {}, {}); }
        else for (const char *z : {"1920x1080", "1280x720"}) for (const char *r : {"60", "30"}) add(z, r, "mjpeg"); // most cameras only reach these sizes in MJPEG
        add({}, {}, {});
        return std::make_shared<CaptureFeed>(ways, false);
#endif
    }
    }
    return std::make_shared<StillFeed>(QImage(), QString());
}

} // namespace omc
