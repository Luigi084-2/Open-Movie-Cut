// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Document.h"
#include "core/Edit.h"
#include "engine/Exporter.h"
#include "engine/Playback.h"
#include "media/AudioMixer.h"
#include "media/Proxies.h"
#include "render/FrameRenderer.h"
#include "update/Updater.h"
#include <QJsonDocument>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>
#include <cmath>
extern "C" {
#include <libavutil/cpu.h>
#include "monocypher-ed25519.h"
}

using namespace omc;

class Tests : public QObject {
    Q_OBJECT
    QTemporaryDir m_dir;
    QString file(const char *n) const { return m_dir.filePath(n); }

    static Project withMedia(double seconds = 10, bool audio = true)
    {
        Project p = Project::createDefault();
        p.media.push_back({"m", "/x/a.mp4", MediaKind::Video, 1920, 1080, {25, 1}, seconds, audio});
        return p;
    }
    static const Track &track(const Project &p, const char *name)
    {
        for (auto &t : p.tracks) if (t.name == name) return t;
        qFatal("no track"); static const Track none; return none;
    }
    static void checkSane(const Project &p)
    {
        for (auto &t : p.tracks) {
            int64_t end = 0;
            for (auto &c : t.clips) {
                QVERIFY(c.start >= end); QVERIFY(c.length > 0); QVERIFY(c.in >= 0);
                QVERIFY(c.fadeIn + c.fadeOut <= c.length);
                QVERIFY(c.in + c.length <= p.sourceLength(c));
                end = c.end();
            }
        }
    }
    static double level(const QImage &i) { return qGray(i.pixel(i.width() / 2, i.height() / 2)); }
    static MediaItem probe(const QString &f) { MediaItem m; QString e; if (!probeMedia(f, m, &e)) qFatal("%s", qPrintable(e)); return m; }

private slots:
    void initTestCase()
    {
        // Pretend to be a more common processor: FFmpeg takes other code paths there.
        if (const QByteArray c = qgetenv("OMC_TEST_CPU"); !c.isEmpty()) {
            unsigned flags = 0;
            QVERIFY(av_parse_cpu_caps(&flags, c.constData()) >= 0);
            av_force_cpu_flags(int(flags));
        }
        av_log_set_level(AV_LOG_ERROR);
        // Lossless source, tagged with setparams: since FFmpeg 7, "-colorspace bt709" on an
        // untagged picture converts it, and the values would be one level off.
        // Frame n has luma 16 + 2n: a decoded picture tells which frame it is.
        QCOMPARE(QProcess::execute("ffmpeg", {"-v", "error", "-y", "-f", "lavfi", "-i", "color=black:s=320x180:r=25:d=4,format=yuv420p,geq=lum='16+2*N':cb=128:cr=128,setparams=range=tv:colorspace=bt709:color_primaries=bt709:color_trc=bt709",
            "-f", "lavfi", "-i", "sine=1000:r=44100:d=4", "-c:v", "libx264", "-crf", "0", "-g", "40", "-bf", "3", "-c:a", "aac", "-b:a", "192k", file("count.mp4")}), 0);
        QCOMPARE(QProcess::execute("ffmpeg", {"-v", "error", "-y", "-f", "lavfi", "-i", "color=0x2060c0:s=1280x720:r=25:d=1", "-vf",
            "scale=out_color_matrix=bt709:out_range=tv,format=yuv420p", "-colorspace", "bt709", "-color_range", "tv", "-c:v", "libx264", "-crf", "0", file("blue.mp4")}), 0);
    }

    void editing()
    {
        Project p = withMedia();
        const auto ids = edit::addMedia(p, "m", 0);
        QCOMPARE(ids.size(), 2);
        QCOMPARE(p.duration(), 250);
        QVERIFY(edit::split(p, {ids[0]}, 100));
        QCOMPARE(track(p, "V1").clips.size(), size_t(2));
        QCOMPARE(track(p, "A1").clips.size(), size_t(2)); // the linked sound is cut too
        const Clip right = track(p, "V1").clips[1];
        QCOMPARE(right.in, 100); QCOMPARE(right.linkId, track(p, "A1").clips[1].linkId);
        QVERIFY(right.linkId != track(p, "V1").clips[0].linkId);
        checkSane(p);
        Project r = p;
        edit::remove(r, {ids[0]}, true);
        QCOMPARE(track(r, "V1").clips[0].start, 0); QCOMPARE(track(r, "A1").clips[0].start, 0);
        QCOMPARE(r.duration(), 150);
        edit::trim(p, right.id, edit::Edge::Left, 0);          // blocked by the neighbour
        QCOMPARE(p.findClip(right.id)->start, 100);
        edit::trim(p, right.id, edit::Edge::Right, 9999);      // blocked by the source length
        QCOMPARE(p.findClip(right.id)->end(), 250);
        edit::trim(p, right.id, edit::Edge::Left, 140);
        QCOMPARE(p.findClip(right.id)->in, 140);
        edit::move(p, {right.id}, -90, 1, 0);                  // to V2, sound overwrites A1
        QCOMPARE(track(p, "V2").clips.size(), size_t(1));
        QCOMPARE(track(p, "A1").clips.size(), size_t(2));
        QCOMPARE(track(p, "A1").clips[0].length, 50);
        checkSane(p);
        edit::move(p, {right.id}, -5000, 0, 0);
        QCOMPARE(p.findClip(right.id)->start, 0);
        checkSane(p);
        bool hit = false;
        QCOMPARE(edit::snap(p, 103, 5, {}, 105, &hit), 105);
        QVERIFY(hit);
    }

    void randomEditsStaySane()
    {
        std::srand(7);
        Project p = withMedia();
        for (int i = 0; i < 4000; ++i) {
            QStringList all;
            for (auto &t : p.tracks) for (auto &c : t.clips) all << c.id;
            const QString id = all.isEmpty() ? QString() : all[std::rand() % all.size()];
            const int64_t f = std::rand() % 1200;
            switch (std::rand() % 9) {
            case 0: if (all.size() < 60) edit::addMedia(p, "m", f, std::rand() % 3); break;
            case 1: edit::split(p, std::rand() % 2 ? QStringList{id} : QStringList{}, f); break;
            case 2: edit::move(p, {id}, std::rand() % 400 - 200, std::rand() % 3 - 1, std::rand() % 3 - 1); break;
            case 3: edit::trim(p, id, std::rand() % 2 ? edit::Edge::Left : edit::Edge::Right, f); break;
            case 4: edit::remove(p, {id}, std::rand() % 2); break;
            case 5: edit::setFade(p, id, std::rand() % 2 ? edit::Edge::Left : edit::Edge::Right, std::rand() % 90); break;
            case 6: if (all.size() < 60) edit::addTitle(p, "t", f, 50); break;
            case 7: { static const Rational r[] = {{24, 1}, {30000, 1001}, {60, 1}, {25, 1}}; edit::setFormat(p, 1920, 1080, r[std::rand() % 4]); break; }
            case 8: if (std::rand() % 4 == 0) p.tracks[size_t(std::rand()) % p.tracks.size()].locked ^= true; break;
            }
            checkSane(p);
            if (QTest::currentTestFailed()) { qWarning("step %d", i); return; }
        }
    }

    void documentHistoryAndFile()
    {
        Document d;
        d.reset(withMedia());
        const Project start = d.project();
        d.apply("a", [](Project &p) { edit::addMedia(p, "m", 10); });
        d.apply("t", [](Project &p) { edit::addTitle(p, QString::fromUtf8("Été\n«test»"), 5, 40); });
        const Project full = d.project();
        d.preview(start); d.cancelPreview();
        QVERIFY(d.project() == full);
        QString e;
        QVERIFY2(d.save(file("p.omc"), &e), qPrintable(e));
        QVERIFY(!d.modified());
        Project back;
        QVERIFY2(Document::read(file("p.omc"), back, &e), qPrintable(e));
        QVERIFY(back == full);
        d.undoStack()->undo(); d.undoStack()->undo();
        QVERIFY(d.project() == start);
        QVERIFY(!Project::fromJson(QJsonDocument::fromJson("{}").object(), back, &e));
    }

    void videoIsFrameAccurate()
    {
        const auto m = probe(file("count.mp4"));
        QCOMPARE(m.width, 320); QCOMPARE(m.fps.value(), 25.0); QVERIFY(m.hasAudio);
        VideoDecoder d(m.path);
        auto frame = [&](int n) { return std::lround((level(d.frameAt(n / 25.0, {320, 180})) * 219 / 255) / 2); };
        for (int n = 0; n < 100; ++n) QCOMPARE(frame(n), n);
        for (int n : {99, 3, 57, 41, 40, 39, 0, 98, 12, 13, 80}) QCOMPARE(frame(n), n); // random access
        QCOMPARE(frame(500), 99);
    }

    void colours()
    {
        VideoDecoder d(file("blue.mp4"));
        const QColor c = d.frameAt(0.2, {1280, 720}).pixelColor(600, 300);
        QVERIFY2(std::abs(c.red() - 0x20) < 5 && std::abs(c.green() - 0x60) < 5 && std::abs(c.blue() - 0xc0) < 5, qPrintable(c.name()));
    }

    void audioIsSampleAccurate()
    {
        AudioDecoder a(file("count.mp4"), 48000), b(file("count.mp4"), 48000);
        QVERIFY(a.valid());
        std::vector<double> x(48000 * 2 * 2), y(4800 * 2);
        for (int i = 0; i < 96000; i += 480) a.read(i, 480, x.data() + i * 2);
        for (int pos : {60000, 20000, 90000}) {
            b.read(pos, 4800, y.data());
            double err = 0, peak = 0;
            for (int i = 0; i < 9600; ++i) { err = std::max(err, double(std::abs(y[size_t(i)] - x[size_t(pos * 2 + i)]))); peak = std::max(peak, double(std::abs(y[size_t(i)]))); }
            QVERIFY2(peak > 0.05, "silence");
            QVERIFY2(err < 0.02, qPrintable(QString("at %1: %2").arg(pos).arg(err)));
        }
    }

    void vulkanMatchesCpu()
    {
        qputenv("OMC_VULKAN_SOFTWARE", "1");
        auto gpu = Compositor::createVulkan();
        if (!gpu) QSKIP("no Vulkan driver");
        auto cpu = Compositor::createCpu();
        QImage a(320, 180, QImage::Format_RGBA8888_Premultiplied), b(90, 60, QImage::Format_RGBA8888_Premultiplied);
        for (int y = 0; y < 180; ++y) for (int x = 0; x < 320; ++x) a.setPixelColor(x, y, QColor(x * 255 / 320, y * 255 / 180, 90));
        b.fill(QColor(255, 120, 0, 160));
        QTransform t; t.translate(200, 90); t.rotate(30); t.scale(1.5, 1.5); t.translate(-45, -30);
        const std::vector<Layer> l{{a, QTransform::fromScale(1.25, 1.25), 1}, {b, t, 0.6f}};
        const QImage g = gpu->compose({400, 226}, l), c = cpu->compose({400, 226}, l);
        QCOMPARE(g.size(), QSize(400, 226));
        double sum = 0; int apart = 0;
        for (int y = 0; y < 226; ++y) for (int x = 0; x < 400; ++x) {
            const QRgb p = g.pixel(x, y), q = c.pixel(x, y);
            const int d = std::max({std::abs(qRed(p) - qRed(q)), std::abs(qGreen(p) - qGreen(q)), std::abs(qBlue(p) - qBlue(q))});
            sum += d; apart += d > 12;
        }
        QVERIFY2(sum / (400 * 226) < 1.5, qPrintable(QString::number(sum / (400 * 226))));
        QVERIFY2(apart < 900, qPrintable(QString::number(apart))); // only the antialiased edges may differ
        // Size changes and an empty timeline.
        QCOMPARE(gpu->compose({64, 64}, {}).pixel(3, 3), qRgb(0, 0, 0));
        QCOMPARE(gpu->compose({400, 226}, l), g);
    }

    void fadesAndTitles()
    {
        Project p = Project::createDefault();
        p.width = 640; p.height = 360;
        p.media.push_back(probe(file("blue.mp4")));
        const auto ids = edit::addMedia(p, p.media[0].id, 0);
        edit::setFade(p, ids[0], edit::Edge::Left, 10);
        FrameRenderer r(Compositor::createCpu());
        const int full = r.render(p, 20, {640, 360}).pixelColor(320, 180).blue(), half = r.render(p, 4, {640, 360}).pixelColor(320, 180).blue();
        QVERIFY(std::abs(half - full * 0.45) < 4);
        const QImage before = r.render(p, 20, {640, 360});
        edit::addTitle(p, "OPEN", 0, 25);
        const QImage after = r.render(p, 20, {640, 360});
        QVERIFY(before != after);
        QCOMPARE(after.pixel(5, 5), before.pixel(5, 5));
        QVERIFY(r.render(p, 1000, {640, 360}).pixel(10, 10) == qRgb(0, 0, 0));
    }

    void exportKeepsEveryFrameInSync_data()
    {
        QTest::addColumn<QString>("encoder"); QTest::addColumn<QString>("ext");
        QTest::newRow("h264 mp4") << "libx264" << "mp4";
        QTest::newRow("h265 mkv") << "libx265" << "mkv";
        QTest::newRow("av1 mp4") << "libsvtav1" << "mp4";
    }

    void exportKeepsEveryFrameInSync()
    {
        QFETCH(QString, encoder); QFETCH(QString, ext);
        Project p = Project::createDefault();
        p.width = 320; p.height = 180;
        p.media.push_back(probe(file("count.mp4")));
        // Frames 50..99 first, then 0..49: checks cuts as well.
        const auto ids = edit::addMedia(p, p.media[0].id, 0);
        edit::split(p, {}, 50);
        const QString first = track(p, "V1").clips[0].id;
        edit::move(p, {first}, 100, 0, 0);
        edit::move(p, {track(p, "V1").clips[0].id, first}, -50, 0, 0);
        QCOMPARE(p.duration(), 100);
        ExportSettings s; s.path = file(qPrintable("out." + ext)); s.encoder = encoder; s.width = 320; s.height = 180; s.quality = 4;
        Exporter x; QString e;
        QVERIFY2(x.run(p, s, &e), qPrintable(e));
        const auto m = probe(s.path);
        QVERIFY(m.hasAudio);
        QVERIFY2(std::abs(m.duration - 4) < 0.05, qPrintable(QString::number(m.duration)));
        VideoDecoder d(s.path);
        for (int n = 0; n < 100; ++n) {
            const double got = level(d.frameAt(n / 25.0, {320, 180})) * 219 / 255 / 2, want = n < 50 ? n + 50 : n - 50;
            // A whole frame off is 1: this also catches wrong brightness.
            QVERIFY2(std::abs(got - want) < 0.6, qPrintable(QString("frame %1: %2 instead of %3").arg(n).arg(got).arg(want)));
        }
        std::vector<double> buf(4800 * 2);
        AudioDecoder a(s.path, 48000); a.read(96000, 4800, buf.data());
        int zero = 0;
        for (int i = 1; i < 4800; ++i) zero += (buf[size_t(i) * 2] > 0) != (buf[size_t(i) * 2 - 2] > 0);
        QVERIFY2(std::abs(zero - 200) < 8, qPrintable(QString::number(zero))); // 1 kHz tone
    }

    // md5 of the decoded samples, computed by FFmpeg itself.
    static QByteArray samples(const QString &f, const char *fmt)
    {
        QProcess p; p.start("ffmpeg", {"-v", "error", "-i", f, "-vn", "-c:a", fmt, "-f", "md5", "-"}); p.waitForFinished(60000);
        return p.readAllStandardOutput();
    }

    void losslessSoundIsBitPerfect_data()
    {
        QTest::addColumn<int>("rate"); QTest::addColumn<int>("bits"); QTest::addColumn<QString>("codec"); QTest::addColumn<QString>("ext"); QTest::addColumn<bool>("video");
        QTest::newRow("flac 32/384") << 384000 << 32 << "flac" << "flac" << false;
        QTest::newRow("flac 32/352.8") << 352800 << 32 << "flac" << "flac" << false;
        QTest::newRow("flac 32/384 mkv") << 384000 << 32 << "flac" << "mkv" << true;
        QTest::newRow("flac 24/192 mp4") << 192000 << 24 << "flac" << "mp4" << true;
        QTest::newRow("flac 16/44.1") << 44100 << 16 << "flac" << "flac" << false;
        QTest::newRow("wav 32/384") << 384000 << 32 << "pcm" << "wav" << false;
        QTest::newRow("alac 24/96 mov") << 96000 << 24 << "alac" << "mov" << true;
    }

    void losslessSoundIsBitPerfect()
    {
        QFETCH(int, rate); QFETCH(int, bits); QFETCH(QString, codec); QFETCH(QString, ext); QFETCH(bool, video);
        const QString src = file("source.wav");
        const QString pcm = QString("pcm_s%1le").arg(bits);
        QCOMPARE(QProcess::execute("ffmpeg", {"-v", "error", "-y", "-f", "lavfi", "-i", QString("anoisesrc=r=%1:d=2:a=0.9:s=5,aformat=cl=stereo").arg(rate), "-c:a", pcm, src}), 0);
        const auto m = probe(src);
        QCOMPARE(m.sampleRate, rate); QCOMPARE(m.bits, bits);
        Project p = Project::createDefault();
        p.width = 64; p.height = 64;
        p.media.push_back(m);
        edit::addMedia(p, m.id, 0);
        edit::split(p, {}, 21); // cuts must not lose or repeat a single sample
        ExportSettings s; s.path = file(qPrintable("hd." + ext)); s.video = video; s.width = s.height = 64;
        s.audioCodec = codec; s.audioBits = bits; s.audioRate = rate;
        Exporter x; QString e;
        QVERIFY2(x.run(p, s, &e), qPrintable(e));
        const auto o = probe(s.path);
        QCOMPARE(o.sampleRate, rate); QCOMPARE(o.bits, bits);
        const QByteArray a = samples(src, "pcm_s32le");
        QVERIFY(a.startsWith("MD5="));
        QCOMPARE(samples(s.path, "pcm_s32le"), a);
    }

    void compressedSound()
    {
        QCOMPARE(ExportSettings().audioCodec, QString("aac")); // lossless is never imposed
        Project p = Project::createDefault();
        p.media.push_back(probe(file("count.mp4")));
        edit::addMedia(p, p.media[0].id, 0);
        const struct { const char *codec, *ext; int rate, got; } cases[] = {{"aac", "m4a", 384000, 96000}, {"mp3", "mp3", 88200, 44100}, {"opus", "opus", 192000, 48000}};
        for (auto &c : cases) {
            ExportSettings s; s.path = file(qPrintable(QString("snd.") + c.ext)); s.video = false; s.audioCodec = c.codec; s.audioRate = c.rate;
            Exporter x; QString e;
            QVERIFY2(x.run(p, s, &e), qPrintable(c.codec + (": " + e)));
            const auto m = probe(s.path);
            QCOMPARE(m.kind, MediaKind::Audio); QCOMPARE(m.sampleRate, c.got); QVERIFY(std::abs(m.duration - 4) < 0.1);
        }
        ExportSettings bad; bad.path = file("x.mov"); bad.audioCodec = "flac";
        Exporter x; QString e; QVERIFY(!x.run(p, bad, &e));
    }

    void resamplingIsClean()
    {
        // 1 kHz at 44.1 kHz rendered at 192 kHz: everything but the tone must stay under -120 dB.
        QCOMPARE(QProcess::execute("ffmpeg", {"-v", "error", "-y", "-f", "lavfi", "-i", "aevalsrc='0.5*sin(2*PI*1000*t)':s=44100:d=2", "-c:a", "pcm_f64le", file("tone.wav")}), 0);
        AudioDecoder d(file("tone.wav"), 192000);
        const int n = 192000;
        std::vector<double> x(size_t(n) * 2);
        d.read(96000, n, x.data());
        double a = 0, b = 0;
        for (int i = 0; i < n; ++i) { const double w = 2 * 3.14159265358979323846 * 1000 * i / 192000; a += x[size_t(i) * 2] * std::sin(w); b += x[size_t(i) * 2] * std::cos(w); }
        a *= 2.0 / n; b *= 2.0 / n;
        double err = 0;
        for (int i = 0; i < n; ++i) { const double w = 2 * 3.14159265358979323846 * 1000 * i / 192000; const double r = x[size_t(i) * 2] - a * std::sin(w) - b * std::cos(w); err += r * r; }
        const double db = 10 * std::log10(err / n / (0.125));
        QVERIFY2(std::abs(std::hypot(a, b) - 0.5) < 1e-4, qPrintable(QString::number(std::hypot(a, b))));
        QVERIFY2(std::abs(b) < 1e-4, "phase shift");
        QVERIFY2(db < -120, qPrintable(QString("%1 dB").arg(db)));
    }

    void at120Fps()
    {
        QCOMPARE(QProcess::execute("ffmpeg", {"-v", "error", "-y", "-f", "lavfi", "-i", "color=black:s=320x180:r=120:d=0.8,format=yuv420p,geq=lum='16+2*N':cb=128:cr=128", "-c:v", "libx264", "-crf", "0", file("fast.mp4")}), 0);
        Project p = Project::createDefault();
        p.media.push_back(probe(file("fast.mp4")));
        edit::setFormat(p, 320, 180, {120, 1});
        edit::addMedia(p, p.media[0].id, 0);
        QCOMPARE(p.duration(), 96);
        ExportSettings s; s.path = file("fast-out.mp4"); s.width = 320; s.height = 180; s.quality = 4;
        Exporter x; QString e;
        QVERIFY2(x.run(p, s, &e), qPrintable(e));
        QCOMPARE(probe(s.path).fps.value(), 120.0);
        VideoDecoder d(s.path);
        for (int n = 0; n < 96; ++n) QVERIFY(std::abs(level(d.frameAt(n / 120.0, {320, 180})) * 219 / 255 / 2 - n) < 0.6);
    }

    void proxiesKeepTheTiming()
    {
        QVERIFY(Proxies::wanted({"a", "b", MediaKind::Video, 7680, 4320, {24, 1}, 1, false}));
        QVERIFY(Proxies::wanted({"a", "b", MediaKind::Video, 3840, 2160, {120, 1}, 1, false}));
        QVERIFY(!Proxies::wanted({"a", "b", MediaKind::Video, 1920, 1080, {60, 1}, 1, false}));
        double last = 0;
        QVERIFY(Proxies::build(file("count.mp4"), file("proxy.mp4"), 4, [&](double p) { last = p; return true; }));
        QVERIFY(last > 0.9);
        VideoDecoder d(file("proxy.mp4"));
        for (int n : {0, 1, 50, 23, 99, 14, 15, 16}) QVERIFY(std::abs(level(d.frameAt(n / 25.0, {320, 180})) * 219 / 255 / 2 - n) < 0.6);
        QVERIFY(!Proxies::build(file("count.mp4"), file("stop.mp4"), 4, [](double) { return false; }));
        QVERIFY(!QFileInfo::exists(file("stop.mp4")));
    }

    void exportErrorsAreClean()
    {
        Project p = Project::createDefault();
        Exporter x; QString e; ExportSettings s; s.path = file("no.mp4");
        QVERIFY(!x.run(p, s, &e)); QVERIFY(!e.isEmpty());
        p.media.push_back(probe(file("count.mp4")));
        edit::addMedia(p, p.media[0].id, 0);
        s.path = file("count.mp4");
        QVERIFY(!x.run(p, s, &e)); // refuses to overwrite a source
        s.path = file("no.mp4"); s.encoder = "nope";
        QVERIFY(!x.run(p, s, &e));
        QVERIFY(!QFileInfo::exists(s.path));
    }

    void playbackRunsInRealTime()
    {
        Document d;
        Project p = Project::createDefault();
        p.width = 320; p.height = 180;
        p.media.push_back(probe(file("count.mp4")));
        edit::addMedia(p, p.media[0].id, 0);
        d.reset(p);
        Playback play([&] { return d.snapshot(); });
        std::vector<int> wrong; int shown = 0;
        connect(&play, &Playback::frameReady, this, [&](const QImage &i, qint64 f) { ++shown; const int n = int(std::lround(level(i) * 219 / 255 / 2)); if (n != f) wrong.push_back(int(f)); });
        play.play();
        QElapsedTimer t; t.start();
        QTest::qWait(1500);
        const auto pos = play.position();
        QVERIFY2(std::abs(double(pos) / 25 - double(t.elapsed()) / 1000) < 0.25, qPrintable(QString::number(pos)));
        play.seek(80);
        QTest::qWait(1500);
        QVERIFY(!play.playing()); // stopped by itself at the end
        QCOMPARE(play.position(), 100);
        play.seek(30);
        QTest::qWait(300);
        QVERIFY2(shown > 25, qPrintable(QString::number(shown)));
        QVERIFY(wrong.empty() || (wrong.size() == 1 && wrong[0] == 100));
    }

    void updatesMustBeSigned()
    {
        uint8_t seed[32], sk[64], pk[32], sig[64];
        for (int i = 0; i < 32; ++i) seed[i] = uint8_t(i * 7);
        crypto_ed25519_key_pair(sk, pk, seed);
        QByteArray json = "{'version':'0.2.0','files':{'deb':{'name':'a.deb','sha256':'" + QByteArray(64, 'a') + "','size':12}}}";
        json.replace('\'', '"');
        crypto_ed25519_sign(sig, sk, reinterpret_cast<const uint8_t *>(json.constData()), size_t(json.size()));
        const QByteArray s(reinterpret_cast<char *>(sig), 64), k = QByteArray(reinterpret_cast<char *>(pk), 32).toHex();
        QVERIFY(Updater::verify(json, s, k));
        QByteArray bad = json; bad[13] = '9';
        QVERIFY(!Updater::verify(bad, s, k));
        QVERIFY(!Updater::verify(json, s, ""));
        Manifest m;
        QVERIFY(Updater::parseManifest(json, Updater::Package::Deb, m));
        QCOMPARE(m.file, QString("a.deb"));
        QVERIFY(!Updater::parseManifest(json, Updater::Package::Windows, m));
        json.replace("a.deb", "../a.deb");
        QVERIFY(!Updater::parseManifest(json, Updater::Package::Deb, m));
    }
};

QTEST_MAIN(Tests)
#include "tests.moc"
