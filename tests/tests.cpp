// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Document.h"
#include "core/Edit.h"
#include "engine/Exporter.h"
#include "engine/Playback.h"
#include "media/AudioMixer.h"
#include "media/Media.h"
#include "media/Mesh.h"
#include "media/Proxies.h"
#include "media/SoundFx.h"
#include "render/FrameRenderer.h"
#include "render/Layout.h"
#include "track/ObjectTracker.h"
#include "update/Updater.h"
#include "live/LiveEngine.h"
#include "media/Media.h"
#include <QTcpServer>
#include <QCryptographicHash>
#include <QTcpServer>
#include <QTcpSocket>
#include <QJsonDocument>
#include <QPainter>
#include <QProcess>
#include <QRegularExpression>
#include <QTextStream>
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
        std::vector<Item> l(2);
        l[0].a.image = a; l[0].a.toOutput = QTransform::fromScale(1.25, 1.25);
        l[1].a.image = b; l[1].a.toOutput = t; l[1].a.opacity = 0.6f;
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

    static QImage sample(bool second)
    {
        QImage i(320, 180, QImage::Format_RGBA8888_Premultiplied);
        for (int y = 0; y < 180; ++y) for (int x = 0; x < 320; ++x)
            i.setPixelColor(x, y, second ? QColor(20 + x / 4, 60 + y / 2, 200) : QColor(230 - y / 3, 110 + x / 4, 30));
        QPainter p(&i);
        p.setPen(Qt::white); QFont f; f.setPixelSize(110); f.setBold(true); p.setFont(f);
        p.drawText(i.rect(), Qt::AlignCenter, second ? "B" : "A");
        return i;
    }
    static double difference(const QImage &a, const QImage &b)
    {
        double s = 0;
        for (int y = 0; y < a.height(); ++y) for (int x = 0; x < a.width(); ++x) { const QRgb p = a.pixel(x, y), q = b.pixel(x, y); s += std::abs(qRed(p) - qRed(q)) + std::abs(qGreen(p) - qGreen(q)) + std::abs(qBlue(p) - qBlue(q)); }
        return s / (a.width() * a.height() * 3.0);
    }

    void everyTransition()
    {
        auto cpu = Compositor::createCpu();
        auto gpu = Compositor::createVulkan();
        const QImage A = sample(false), B = sample(true);
        QSet<QString> ids;
        for (auto &d : transitionDefs()) {
            QVERIFY2(!ids.contains(d.id), d.id); ids << d.id;
            std::vector<Item> l(1);
            l[0].a.image = A; l[0].b.image = B;
            l[0].transition = d.shader; l[0].dx = float(d.dx); l[0].dy = float(d.dy);
            auto at = [&](Compositor &c, float p) { l[0].progress = p; return c.compose({320, 180}, l); };
            QVERIFY2(difference(at(*cpu, 0.0f), A) < 1.0, qPrintable(QString("%1 does not start on A: %2").arg(d.id).arg(difference(at(*cpu, 0), A))));
            QVERIFY2(difference(at(*cpu, 1.0f), B) < 1.0, qPrintable(QString("%1 does not end on B: %2").arg(d.id).arg(difference(at(*cpu, 1), B))));
            const QImage mid = at(*cpu, 0.45f);
            QVERIFY2(difference(mid, A) > 2 && difference(mid, B) > 2, d.id);
            if (gpu) for (float p : {0.2f, 0.45f, 0.8f}) QVERIFY2(difference(at(*gpu, p), at(*cpu, p)) < 1.5, qPrintable(QString("%1 at %2: GPU and CPU differ by %3").arg(d.id).arg(p).arg(difference(at(*gpu, p), at(*cpu, p)))));
        }
        QCOMPARE(ids.size(), 91); // announced in the README
        if (const auto dir = qEnvironmentVariable("OMC_SHOTS"); !dir.isEmpty()) { // contact sheet
            const int cols = 10, w = 160, h = 90, rows = int(transitionDefs().size() + cols - 1) / cols;
            QImage sheet(cols * w, rows * (h + 16), QImage::Format_RGB32); sheet.fill(Qt::black);
            QPainter p(&sheet); p.setPen(Qt::white); QFont f; f.setPixelSize(10); p.setFont(f);
            int n = 0;
            for (auto &d : transitionDefs()) {
                std::vector<Item> l(1); l[0].a.image = A; l[0].b.image = B; l[0].transition = d.shader; l[0].dx = float(d.dx); l[0].dy = float(d.dy); l[0].progress = 0.42f;
                const QRect r(n % cols * w, n / cols * (h + 16), w, h); ++n;
                p.drawImage(r.adjusted(1, 1, -1, -1), cpu->compose({320, 180}, l)); p.drawText(r.left() + 3, r.bottom() + 12, d.id);
            }
            p.end(); sheet.save(dir + "/transitions.png");
        }
    }

    void colourGrading()
    {
        Clip c;
        QVERIFY(effectParams(c, {320, 180}, 0, 0, 0).empty()); // untouched clips take the fast path
        auto cpu = Compositor::createCpu();
        auto gpu = Compositor::createVulkan();
        const QImage src = sample(false);
        QImage sheet(5 * 200, 4 * 130, QImage::Format_RGB32); sheet.fill(Qt::black); QPainter sp(&sheet); int n = 0;
        auto run = [&](Compositor &k, const Grade &g) {
            c.grade = g; const auto lut = loadLut(g.lut);
            std::vector<Item> l(1); l[0].a.image = src; l[0].a.lut = lut; l[0].a.params = effectParams(c, src.size(), 0, 3, lutSize(lut.get()));
            return k.compose({320, 180}, l);
        };
        for (auto &l : looks()) {
            const QImage a = run(*cpu, l.grade);
            if (gpu) QVERIFY2(difference(a, run(*gpu, l.grade)) < 1.5, l.id);
            const QRect r(n % 5 * 200, n / 5 * 130, 198, 111); ++n; sp.drawImage(r, a); sp.setPen(Qt::white); sp.drawText(r.left() + 3, r.bottom() + 13, l.id);
        }
        sp.end();
        if (const auto dir = qEnvironmentVariable("OMC_SHOTS"); !dir.isEmpty()) sheet.save(dir + "/looks.png");
        auto px = [&](const Grade &g) { return run(*cpu, g).pixelColor(40, 150); };
        const QColor o = src.pixelColor(40, 150);
        Grade g; g.vibrance = 1e-9; // active but without effect: must not shift anything
        QVERIFY(std::abs(px(g).red() - o.red()) <= 1 && std::abs(px(g).blue() - o.blue()) <= 1);
        g = {}; g.exposure = 1; QVERIFY(px(g).blue() > o.blue() * 1.25);
        g = {}; g.saturation = 0; QVERIFY(std::abs(px(g).red() - px(g).blue()) <= 1);
        g = {}; g.temperature = 1; QVERIFY(px(g).blue() < o.blue() && px(g).red() >= o.red());
        // An identity table changes nothing; an inverting one inverts.
        for (int inv : {0, 1}) {
            QFile f(file("t.cube")); QVERIFY(f.open(QIODevice::WriteOnly));
            QTextStream t(&f); t << "TITLE \"x\"\nLUT_3D_SIZE 9\n";
            for (int b = 0; b < 9; ++b) for (int gg = 0; gg < 9; ++gg) for (int r = 0; r < 9; ++r) { auto v = [&](int k) { return inv ? 1 - k / 8.0 : k / 8.0; }; t << v(r) << ' ' << v(gg) << ' ' << v(b) << '\n'; }
            t.flush(); f.close(); QTest::qWait(20);
            g = {}; g.lut = file(inv ? "t2.cube" : "t1.cube"); QFile::remove(g.lut); QFile::copy(file("t.cube"), g.lut);
            const QColor r = px(g);
            QVERIFY(std::abs(r.red() - (inv ? 255 - o.red() : o.red())) <= 2 && std::abs(r.green() - (inv ? 255 - o.green() : o.green())) <= 2);
            if (gpu) QVERIFY(difference(run(*cpu, g), run(*gpu, g)) < 1.0);
        }
        QString e; QVERIFY(!loadLut(file("count.mp4"), &e)); QVERIFY(!e.isEmpty());
    }

    void transitionsInTheTimeline()
    {
        Project p = Project::createDefault();
        p.width = 320; p.height = 180;
        p.media.push_back(probe(file("count.mp4")));
        edit::addMedia(p, p.media[0].id, 0);
        edit::split(p, {}, 50);
        const QString right = track(p, "V1").clips[1].id, left = track(p, "V1").clips[0].id;
        edit::setTransition(p, left, edit::Edge::Right, "dissolve", 20); // dropped on the left clip: stored on the cut
        QCOMPARE(p.findClip(right)->in_.type, QString("dissolve")); QVERIFY(p.findClip(left)->out_.type.isEmpty());
        const auto &t = track(p, "V1");
        const auto s = edit::transitionSpan(t, 1, edit::Edge::Left);
        QCOMPARE(s.start, 40); QCOMPARE(s.length, 20); QVERIFY(s.cut);
        // Both clips come from the same take: through the dissolve the picture keeps counting.
        FrameRenderer r(Compositor::createCpu());
        for (int n : {30, 41, 50, 58, 70}) QVERIFY2(std::abs(level(r.render(p, n, {320, 180})) * 219 / 255 / 2 - n) < 0.8, qPrintable(QString::number(n)));
        edit::setTransition(p, right, edit::Edge::Right, "fade-black", 10);
        QVERIFY(level(r.render(p, 99, {320, 180})) < 120);
        edit::trim(p, right, edit::Edge::Right, 56);
        QCOMPARE(edit::transitionSpan(track(p, "V1"), 1, edit::Edge::Left).length, 6); // shortened with its clip
        QString e; Project back;
        QVERIFY(Project::fromJson(QJsonDocument::fromJson(QJsonDocument(p.toJson()).toJson()).object(), back, &e)); QVERIFY(back == p);
    }

    void soundEffects()
    {
        const int rate = 48000, n = 48000;
        auto tone = [&](double hz, const Sound &s, double amp = 0.1) { // level change in dB
            std::vector<double> x(size_t(n) * 2);
            for (int i = 0; i < n; ++i) x[size_t(i) * 2] = x[size_t(i) * 2 + 1] = amp * std::sin(2 * 3.14159265358979 * hz * i / rate);
            SoundFx f; for (int i = 0; i < n; i += 480) f.process(s, rate, &x[size_t(i) * 2], 480);
            double e = 0; for (int i = n / 2; i < n; ++i) e += x[size_t(i) * 2] * x[size_t(i) * 2];
            return 10 * std::log10(std::max(1e-20, e / (n / 2) / (amp * amp / 2)));
        };
        Sound s; s.eq[2] = 6;
        QVERIFY2(std::abs(tone(1000, s) - 6) < 0.1, qPrintable(QString::number(tone(1000, s)))); QVERIFY(std::abs(tone(60, s)) < 0.3);
        s = {}; s.lowCut = 200; QVERIFY(tone(50, s) < -40); QVERIFY(std::abs(tone(200, s) + 3) < 0.2); QVERIFY(std::abs(tone(2000, s)) < 0.1);
        s = {}; s.highCut = 1000; QVERIFY(tone(6000, s) < -50);
        s = {}; s.gate = -30; QVERIFY(tone(500, s, 0.005) < -45); QVERIFY(std::abs(tone(500, s, 0.2)) < 0.1);
        s = {}; s.threshold = -20; s.ratio = 4; QVERIFY2(std::abs(tone(1000, s, 1.0) + 15) < 0.7, qPrintable(QString::number(tone(1000, s, 1.0)))); QVERIFY(std::abs(tone(1000, s, 0.01)) < 0.05);
        s = {}; s.pan = 1; { std::vector<double> x(200, 0.5); SoundFx f; f.process(s, rate, x.data(), 100); QVERIFY(std::abs(x[50 * 2]) < 1e-9 && x[50 * 2 + 1] == 0.5); }
        for (auto &d : soundPresets()) for (int r : {44100, 384000}) { // stable and finite at every rate
            std::vector<double> x(size_t(r) * 2); uint32_t k = 1; for (auto &v : x) { k = k * 1664525 + 1013904223; v = (double(k) / 4294967296.0 - .5) * 1.6; }
            SoundFx f; f.process(d.sound, r, x.data(), r); for (double v : x) QVERIFY2(std::abs(v) < 40, d.id);
        }
    }

    void loudnessMatchesFfmpeg()
    {
        QCOMPARE(QProcess::execute("ffmpeg", {"-v", "error", "-y", "-f", "lavfi", "-i", "aevalsrc='0.3*sin(2*PI*440*t)*(0.4+0.6*abs(sin(t)))+0.05*sin(2*PI*3000*t)|0.2*sin(2*PI*90*t)':s=48000:d=12", "-c:a", "pcm_s24le", file("loud.wav")}), 0);
        QProcess p; p.start("ffmpeg", {"-hide_banner", "-nostats", "-i", file("loud.wav"), "-af", "ebur128", "-f", "null", "-"}); p.waitForFinished();
        const auto m = QRegularExpression("Integrated loudness:\\s+I:\\s+(-?[\\d.]+) LUFS").match(QString::fromUtf8(p.readAllStandardError()));
        QVERIFY(m.hasMatch());
        const auto l = measureLoudness(file("loud.wav"), 0, 12, [] { return false; });
        QVERIFY2(std::abs(l.lufs - m.captured(1).toDouble()) < 0.2, qPrintable(QString("%1 / %2").arg(l.lufs).arg(m.captured(1))));
    }

    void audioCrossfadeAndSeek()
    {
        QCOMPARE(QProcess::execute("ffmpeg", {"-v", "error", "-y", "-f", "lavfi", "-i", "anoisesrc=r=48000:d=8:a=0.3:s=3,aformat=cl=stereo", "-c:a", "pcm_s24le", file("noise.wav")}), 0);
        Project p = Project::createDefault();
        p.media.push_back(probe(file("noise.wav")));
        edit::addMedia(p, p.media[0].id, 0);
        edit::split(p, {}, 100);
        for (auto &t : p.tracks) for (auto &c : t.clips) c.sound = soundPresets()[2].sound;
        edit::setTransition(p, track(p, "A1").clips[1].id, edit::Edge::Left, "dissolve", 25);
        // Playing from the start or jumping in must give the same sound.
        AudioMixer a, b; std::vector<double> x(960 * 2), y(960 * 2);
        for (int64_t pos = 0; pos < 48000 * 4 + 960; pos += 960) a.mix(p, pos, 960, x.data());
        b.mix(p, 48000 * 4, 960, y.data());
        double err = 0, peak = 0; for (size_t i = 0; i < x.size(); ++i) { err = std::max(err, std::abs(x[i] - y[i])); peak = std::max(peak, std::abs(x[i])); }
        QVERIFY(peak > 0.01); QVERIFY2(err < peak * 0.05, qPrintable(QString("%1 / %2").arg(err).arg(peak)));
    }

    void trackingFollowsShiftScaleAndRotation()
    {
        // A textured sign moves, grows and turns over a different, moving background.
        QImage sign(120, 80, QImage::Format_RGB32), back(900, 600, QImage::Format_RGB32);
        std::srand(3);
        sign.fill(QColor(240, 200, 40)); { QPainter q(&sign); q.setPen(Qt::black); QFont f; f.setPixelSize(38); f.setBold(true); q.setFont(f); q.drawText(sign.rect(), Qt::AlignCenter, "AB-12"); q.setPen(QPen(Qt::red, 5)); q.drawRect(sign.rect().adjusted(4, 4, -5, -5)); }
        back.fill(QColor(70, 90, 80)); { QPainter q(&back); for (int i = 0; i < 260; ++i) q.fillRect(std::rand() % 900, std::rand() % 600, 10 + std::rand() % 40, 10 + std::rand() % 40, QColor(std::rand() % 160, std::rand() % 160, std::rand() % 160)); }
        auto truth = [](int n) { struct T { double x, y, s, r; } t{200 + 2.6 * n + 30 * std::sin(n * .09), 180 + 45 * std::sin(n * .06), 1 + 0.006 * n, 0.25 * std::sin(n * .07)}; return t; };
        QDir().mkpath(file("tr"));
        for (int n = 0; n < 90; ++n) {
            QImage f(640, 360, QImage::Format_RGB32); QPainter q(&f); q.setRenderHints(QPainter::SmoothPixmapTransform | QPainter::Antialiasing);
            q.drawImage(-n, -n / 2, back); const auto t = truth(n); q.translate(t.x, t.y); q.rotate(t.r * 57.29578); q.scale(t.s, t.s); q.drawImage(-60, -40, sign); q.end();
            f.save(file(qPrintable(QString("tr/%1.png").arg(n, 3, 10, QChar('0')))));
        }
        QCOMPARE(QProcess::execute("ffmpeg", {"-v", "error", "-y", "-framerate", "25", "-i", file("tr/%03d.png"), "-c:v", "libx264", "-crf", "18", "-pix_fmt", "yuv420p", file("track.mp4")}), 0);
        Project p = Project::createDefault();
        p.width = 640; p.height = 360;
        p.media.push_back(probe(file("track.mp4")));
        const QString id = edit::addMedia(p, p.media[0].id, 0)[0];
        const auto t0 = truth(40);
        const auto r = trackObject(p, *p.findClip(id), 40, QRectF((t0.x - 62 * t0.s) / 640, (t0.y - 42 * t0.s) / 360, 124 * t0.s / 640, 84 * t0.s / 360), [](double) { return true; });
        QVERIFY2(r.motion, qPrintable(r.error)); QVERIFY(!r.lostBefore && !r.lostAfter);
        QCOMPARE(r.motion->points.size(), size_t(90)); QCOMPARE(r.motion->first, 0);
        double worst = 0, scale = 0, turn = 0;
        for (int n = 0; n < 90; ++n) {
            const auto &k = r.motion->points[size_t(n)]; const auto t = truth(n);
            worst = std::max(worst, std::hypot(k.x * 640 - t.x, k.y * 360 - t.y));
            scale = std::max(scale, std::abs(k.w * 640 / (124 * t.s) - 1)); turn = std::max(turn, std::abs(k.rotation - (t.r - t0.r)));
        }
        QVERIFY2(worst < 2.5, qPrintable(QString("position off by %1 px").arg(worst))); QVERIFY2(scale < 0.04, qPrintable(QString("scale off by %1").arg(scale))); QVERIFY2(turn < 0.04, qPrintable(QString("angle off by %1").arg(turn)));
        // Attached title, still object, hidden area.
        Clip *c = p.findClip(id);
        c->trackers.push_back({"T", "Sign", r.motion});
        const QString title = edit::addTitle(p, "Hi", 0, 90);
        p.findClip(title)->followId = "T";
        for (int n : {0, 40, 89}) { const QPointF q = placement(p, *p.findClip(title), {100, 50}, {640, 360}, n).map(QPointF(50, 25)); QVERIFY(std::hypot(q.x() - truth(n).x, q.y() - truth(n).y) < 2.5); }
        p.findClip(id)->lockId = "T";
        for (int n : {20, 89}) { const QPointF q = placement(p, *p.findClip(id), {640, 360}, {640, 360}, n).map(QPointF(truth(n).x, truth(n).y)); QVERIFY(std::hypot(q.x() - truth(0).x, q.y() - truth(0).y) < 4); }
        p.findClip(id)->lockId.clear();
        FrameRenderer cpu(Compositor::createCpu());
        const QImage plain = cpu.render(p, 60, {640, 360});
        for (Hide h : {Hide::Pixelate, Hide::Blur, Hide::Black}) {
            p.findClip(id)->trackers[0].hide = h;
            const QImage hid = cpu.render(p, 60, {640, 360});
            const auto t = truth(60);
            const QRect sg(int(t.x) - 45, int(t.y) + 25, 90, 25);
            QVERIFY(difference(plain.copy(sg), hid.copy(sg)) > 8);
            QVERIFY(difference(plain.copy(0, 300, 200, 60), hid.copy(0, 300, 200, 60)) < 0.01);
            if (auto g = Compositor::createVulkan()) { FrameRenderer gr(std::move(g)); QVERIFY(difference(gr.render(p, 60, {640, 360}), hid) < 1.5); }
            if (const auto dir = qEnvironmentVariable("OMC_SHOTS"); !dir.isEmpty()) hid.save(dir + QString("/hide%1.png").arg(int(h)));
        }
        // A flat area is refused with an explanation.
        const auto bad = trackObject(withMedia(), Clip(), 0, {0, 0, 1, 1}, [](double) { return true; });
        QVERIFY(!bad.motion && !bad.error.isEmpty());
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

    // The whole way against a small web server: found, checked, downloaded.
    void updateDownloads()
    {
        uint8_t seed[32], sk[64], pk[32], sig[64];
        for (int i = 0; i < 32; ++i) seed[i] = uint8_t(i * 3 + 1);
        crypto_ed25519_key_pair(sk, pk, seed);
        const QByteArray key = QByteArray(reinterpret_cast<char *>(pk), 32).toHex();
        const QByteArray package(3'000'000, 'p');
        QHash<QByteArray, QByteArray> files;
        files["/app.exe"] = package;
        files["/update.json"] = "{\"version\":\"99.0.0\",\"files\":{\"windows\":{\"name\":\"app.exe\",\"size\":3000000,\"sha256\":\""
            + QCryptographicHash::hash(package, QCryptographicHash::Sha256).toHex() + "\"}}}";
        crypto_ed25519_sign(sig, sk, reinterpret_cast<const uint8_t *>(files["/update.json"].constData()), size_t(files["/update.json"].size()));
        files["/update.json.sig"] = QByteArray(reinterpret_cast<char *>(sig), 64);
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        const QByteArray base = "http://127.0.0.1:" + QByteArray::number(server.serverPort());
        QByteArray assets;
        for (auto it = files.cbegin(); it != files.cend(); ++it) assets += (assets.isEmpty() ? "" : ",") + QByteArray("{\"name\":\"") + it.key().mid(1) + "\",\"browser_download_url\":\"" + base + it.key() + "\"}";
        files["/releases"] = "[{\"tag_name\":\"v99.0.0\",\"draft\":false,\"html_url\":\"" + base + "\",\"body\":\"## 99.0.0 beta\\nnew\\n## 0.0.1\\nold\",\"assets\":[" + assets + "]}]";
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            auto *s = server.nextPendingConnection();
            connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
            connect(s, &QTcpSocket::readyRead, s, [&files, s] {
                const auto line = s->readAll().split(' ');
                const QByteArray d = files.value(line.value(1));
                s->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: " + QByteArray::number(d.size()) + "\r\n\r\n" + d);
                s->disconnectFromHost();
            });
        });
        Updater u;
        u.setSource(QUrl(base + "/releases"), key, Updater::Package::Windows);
        QVERIFY(u.canInstall());
        QString version, notes, error;
        bool ready = false;
        connect(&u, &Updater::available, this, [&](const QString &v, const QString &n) { version = v; notes = n; });
        connect(&u, &Updater::failed, this, [&](const QString &e) { error = e; });
        connect(&u, &Updater::ready, this, [&] { ready = true; });
        u.check(true);
        QTRY_COMPARE(version, QString("99.0.0"));
        QCOMPARE(Updater::newNotes(notes, QVersionNumber(0, 3)), QString("## 99.0.0 beta\nnew"));
        u.download();
        QTRY_VERIFY2_WITH_TIMEOUT(ready || !error.isEmpty(), "nothing happened", 20000);
        QVERIFY2(ready, qPrintable(error));
        QFile f(u.file()); QVERIFY(f.open(QIODevice::ReadOnly)); QCOMPARE(f.readAll() == package, true);
        // One changed byte: refused, with another package as with another key.
        files["/app.exe"][5] = 'x'; ready = false;
        u.download(); QTRY_VERIFY(!error.isEmpty()); QVERIFY(!ready);
        files["/app.exe"] = package; error.clear();
        u.setSource(QUrl(base + "/releases"), QByteArray(64, 'a'), Updater::Package::Windows);
        u.download(); QTRY_VERIFY(!error.isEmpty()); QVERIFY(!ready);
        // Cancelled: silent, and it can start again.
        u.setSource(QUrl(base + "/releases"), key, Updater::Package::Windows); error.clear();
        u.download(); u.cancel(); QTest::qWait(200); QVERIFY(error.isEmpty() && !ready);
        u.download(); QTRY_VERIFY(ready);
    }

    // ---- live studio

    void greenScreen()
    {
        QImage im(64, 64, QImage::Format_RGBA8888_Premultiplied);
        im.fill(QColor(0, 177, 64));
        for (int y = 16; y < 48; ++y) for (int x = 16; x < 48; ++x) im.setPixelColor(x, y, QColor(200, 150, 130)); // skin
        for (int x = 0; x < 64; ++x) im.setPixelColor(x, 2, QColor(0, 120, 44)); // a shadow on the background
        Clip c; c.key.on = true;
        Layer red; red.image = QImage(64, 64, QImage::Format_RGBA8888_Premultiplied); red.image.fill(Qt::red);
        Layer l; l.image = im; l.params = effectParams(c, {64, 64}, 0, 0, 0);
        for (auto &comp : {std::shared_ptr<Compositor>(Compositor::createCpu()), std::shared_ptr<Compositor>(Compositor::createVulkan())}) {
            if (!comp) continue;
            const QImage o = comp->compose({64, 64}, {{red, {}}, {l, {}}});
            QCOMPARE(o.pixelColor(5, 30), QColor(Qt::red)); QCOMPARE(o.pixelColor(30, 2), QColor(Qt::red));
            const QColor k = o.pixelColor(32, 32);
            QVERIFY2(qAbs(k.red() - 200) < 8 && qAbs(k.green() - 150) < 8 && qAbs(k.blue() - 130) < 8, qPrintable(k.name()));
        }
        QVERIFY(keyFromJson(toJson(c.key)) == c.key);
    }

    void soundCardDrift()
    {
        // A card that runs 0.1 % fast, by bursts: no hole, no jump, right pitch.
        AudioInput in(44100);
        std::vector<float> burst; std::vector<double> out(960), all;
        double phase = 0, owed = 0;
        for (int i = 0; i < 4000; ++i) { // 40 s
            owed += 441 * 1.001;
            if (i % 2) {
                const int n = int(owed); owed -= n;
                burst.resize(size_t(n) * 2);
                for (int k = 0; k < n; ++k) { burst[size_t(k) * 2] = burst[size_t(k) * 2 + 1] = float(0.5 * std::sin(phase)); phase += 2 * M_PI * 1000 / 44100; }
                in.push(burst.data(), n);
            }
            in.read(out.data(), 480);
            for (int k = 0; k < 480; ++k) all.push_back(out[size_t(k) * 2]);
        }
        QVERIFY2(qAbs(in.speed() - 1.001) < 0.0003, qPrintable(QString::number(in.speed(), 'f', 6)));
        double worst = 0; int silent = 0;
        for (size_t i = 48000 * 5; i + 2 < all.size(); ++i) { // a sine obeys x[n+1] + x[n-1] = 2 cos(w) x[n]
            worst = std::max(worst, std::abs(all[i + 1] + all[i - 1] - 2 * std::cos(2 * M_PI * 1001.0 / 48000) * all[i]));
            silent += all[i] == 0 && all[i + 1] == 0;
        }
        QCOMPARE(silent, 0);
        QVERIFY2(worst < 2e-4, qPrintable(QString::number(worst)));
    }

    void studioSetup()
    {
        LiveSetup s = LiveSetup::createDefault();
        LiveSource x; x.id = "a"; x.name = "cam"; x.kind = SourceKind::Camera; x.target = "Webcam"; x.key.on = true; x.cropLeft = 0.25; x.grade.exposure = 1;
        s.scenes[0].sources.push_back(x); s.scenes.push_back({"b", "two", {}}); s.audio[0].sound.lowCut = 80; s.destinations[1].on = true;
        const LiveSetup t = LiveSetup::fromJson(QJsonDocument::fromJson(QJsonDocument(s.toJson()).toJson()).object());
        QCOMPARE(t == s, true);
        QVERIFY(!LiveSetup::fromJson({}).scenes.empty());
        QVERIFY(!QJsonDocument(s.toJson()).toJson().contains("key\": \"")); // stream keys never land there
        // Cropping leaves the rest in place.
        const QTransform m = livePlacement(x, {1920, 1080}, {1920, 1080});
        QCOMPARE(m.map(QPointF(960, 540)), QPointF(960, 540)); QCOMPARE(liveCrop(x, {1920, 1080}), QRectF(480, 0, 1440, 1080));
        QStandardPaths::setTestModeEnabled(true);
        QVERIFY(KeyStore::save("Test", "abc_123")); QCOMPARE(KeyStore::load("Test"), QString("abc_123"));
        QFile f(QFileInfo(LiveSetup::file()).absolutePath() + "/stream-keys");
        QVERIFY(f.open(QIODevice::ReadOnly)); QVERIFY(!f.readAll().contains("abc_123"));
#ifndef Q_OS_WIN
        QCOMPARE(int(f.permissions() & (QFile::ReadGroup | QFile::ReadOther)), 0);
#endif
        f.close(); // Windows does not replace a file that is still open
        QVERIFY(KeyStore::save("Test", "")); QVERIFY(KeyStore::load("Test").isEmpty());
        QStandardPaths::setTestModeEnabled(false);
    }

    // Records and streams at once, changes scene, and checks what came out.
    void studioRecordsAndStreams()
    {
        LiveSetup s = LiveSetup::createDefault();
        s.width = 640; s.height = 360; s.fps = 30; s.videoKbps = 1500; s.transition.clear(); s.losslessSound = true;
        s.audio = {{"mic", "mic", {}, false}};
        LiveSource blue; blue.id = "blue"; blue.colour = QColor(0, 0, 255);
        LiveSource red; red.id = "red"; red.colour = QColor(255, 0, 0); red.scale = 0.5; red.x = 0.25; red.y = 0.25; // bottom right quarter
        LiveSource text; text.id = "t"; text.kind = SourceKind::Text; text.target = "LIVE"; text.colour = Qt::white; text.y = -0.3;
        s.scenes = {{"one", "one", {blue}}, {"two", "two", {blue, red, text}}};
        LiveEngine e(nullptr, false);
        e.setSetup(std::make_shared<LiveSetup>(s));
        QString err;
        // A server on this machine.
        QTcpServer probe; QVERIFY(probe.listen(QHostAddress::LocalHost)); const int port = probe.serverPort(); probe.close();
        const QString streamed = file("streamed.mkv"), recorded = file("recorded.mkv"), url = QString("rtmp://127.0.0.1:%1/live/secret").arg(port);
        QProcess server;
        server.start("ffmpeg", {"-v", "error", "-y", "-listen", "1", "-i", url, "-c", "copy", streamed});
        QVERIFY(server.waitForStarted());
        QTest::qWait(700);
        QSignalSpy done(&e, &LiveEngine::recorded);
        QVERIFY2(e.record(recorded, &err), qPrintable(err));
        QVERIFY2(e.goLive({{"here", url}}, &err), qPrintable(err));
        // Sound and picture change at the same instant, two seconds later.
        AudioInput *mic = nullptr;
        QTRY_VERIFY(mic = e.input("mic"));
        const int64_t t0 = liveNow();
        int64_t sent = 0; bool switched = false; double phase = 0;
        while (liveNow() - t0 < 5'000'000) {
            const int64_t due = (liveNow() - t0) * 48000 / 1'000'000;
            std::vector<float> b(size_t(due - sent) * 2, 0.f);
            for (int64_t i = sent; i < due; ++i) if (i >= 96000) { b[size_t(i - sent) * 2] = b[size_t(i - sent) * 2 + 1] = float(0.4 * std::sin(phase)); phase += 2 * M_PI * 440 / 48000; }
            mic->push(b.data(), int(due - sent)); sent = due;
            if (!switched && due >= 96000) { e.show("two"); switched = true; }
            QTest::qWait(5);
        }
        const LiveStats st = e.stats();
        QCOMPARE(int(st.live.size()), 1);
        QVERIFY2(st.live[0].s.state == Sink::State::Running, qPrintable(st.live[0].s.error));
        QVERIFY2(st.fps > 25, qPrintable(QString::number(st.fps)));
        const auto lv = e.levels(); QVERIFY(lv.channels["mic"].first > 0.3f);
        e.endLive(); QVERIFY(!e.live()); QVERIFY(e.recording()); // the recording goes on
        QTest::qWait(500);
        e.endRecord();
        QCOMPARE(done.size(), 1); QCOMPARE(done[0][1].toString(), QString());
        QVERIFY(server.state() == QProcess::NotRunning || server.waitForFinished(15000));
        for (const QString &f : {recorded, streamed}) {
            MediaItem m; QVERIFY2(probeMedia(f, m, &err), qPrintable(f + err));
            QCOMPARE(QSize(m.width, m.height), QSize(640, 360)); QVERIFY(m.hasAudio); QCOMPARE(m.sampleRate, 48000);
            if (f == recorded) QCOMPARE(m.bits, 24); // lossless on disk, compressed on line
            QVERIFY2(m.duration > (f == recorded ? 5.0 : 3.0), qPrintable(QString::number(m.duration)));
            VideoDecoder v(f);
            const double end = m.duration - 0.3;
            const QImage last = v.frameAt(end, {640, 360});
            auto alike = [](QColor a, QColor b) { return qAbs(a.red() - b.red()) < 14 && qAbs(a.green() - b.green()) < 14 && qAbs(a.blue() - b.blue()) < 14; };
            QVERIFY2(alike(last.pixelColor(20, 340), Qt::blue), qPrintable(last.pixelColor(20, 340).name())); QVERIFY2(alike(last.pixelColor(480, 270), Qt::red), qPrintable(last.pixelColor(480, 270).name()));
            int white = 0; for (int y = 40; y < 110; ++y) for (int x = 200; x < 440; ++x) white += last.pixelColor(x, y).green() > 200;
            QVERIFY2(white > 200, qPrintable(QString::number(white)));
            double picture = -1, sound = -1; // when each of them changed
            VideoDecoder w(f);
            for (double t = 0; t < end && picture < 0; t += 1.0 / 60) if (w.frameAt(t, {640, 360}).pixelColor(480, 270).red() > 128) picture = t;
            AudioDecoder a(f, 48000); std::vector<double> x(960);
            for (int i = 0; i < int(end * 100) && sound < 0; ++i) { a.read(i * 480, 480, x.data()); for (double q : x) if (std::abs(q) > 0.1) { sound = i / 100.0; break; } }
            QVERIFY2(picture > 0 && std::abs(sound - picture) < 0.07, qPrintable(QString("picture %1 sound %2").arg(picture).arg(sound)));
        }
    }

    // A server that does not answer: the recording does not suffer, and it is called again.
    void studioSurvivesDeadServer()
    {
        LiveSetup s = LiveSetup::createDefault();
        s.width = 320; s.height = 180; s.fps = 30; s.audio.clear();
        LiveEngine e(nullptr, false); e.setSetup(std::make_shared<LiveSetup>(s));
        QString err;
        QVERIFY(e.record(file("alone.mkv"), &err)); QVERIFY(e.goLive({{"nobody", "rtmp://127.0.0.1:9/app/key"}}, &err));
        QTRY_VERIFY_WITH_TIMEOUT(e.stats().live[0].s.state == Sink::State::Retrying, 12000);
        QVERIFY(!e.stats().live[0].s.error.isEmpty()); QVERIFY(!e.stats().live[0].s.error.contains("key"));
        QTest::qWait(1500);
        QCOMPARE(e.stats().record->state, Sink::State::Running);
        QElapsedTimer t; t.start();
        e.endLive(); QVERIFY(t.elapsed() < 6000);
        e.endRecord();
        MediaItem m; QVERIFY(probeMedia(file("alone.mkv"), m, &err)); QVERIFY(m.duration > 1.2);
    }

    // A real screen, the MP4 file and the SRT protocol.
    void studioCapturesScreen()
    {
        if (screenChoices().isEmpty()) QSKIP("no screen");
#ifndef Q_OS_WIN
        if (QGuiApplication::platformName() != "xcb") QSKIP("needs an X11 screen");
#endif
        QWidget win; win.setStyleSheet("background:#20c040"); win.setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
        win.setGeometry(QRect(QPoint(0, 0), QGuiApplication::primaryScreen()->size())); win.show(); QTest::qWait(800);
        LiveSetup s = LiveSetup::createDefault();
        s.width = 640; s.height = 360; s.fps = 30; s.audio.clear();
        LiveSource x; x.id = "screen"; x.kind = SourceKind::Screen; x.target = screenChoices().first().target; x.cursor = false;
        s.scenes[0].sources = {x};
        LiveEngine e(nullptr, false); e.setSetup(std::make_shared<LiveSetup>(s));
        QTRY_VERIFY2_WITH_TIMEOUT(!e.size("screen").isEmpty(), qPrintable(e.error("screen")), 20000);
        QString err;
        const QString mp4 = file("screen.mp4"), ts = file("srt.mkv");
        QProcess server; server.start("ffmpeg", {"-v", "error", "-y", "-i", "srt://127.0.0.1:19987?mode=listener", "-c", "copy", ts});
        QVERIFY(server.waitForStarted()); QTest::qWait(600);
        QVERIFY2(e.record(mp4, &err), qPrintable(err)); QVERIFY(e.goLive({{"srt", "srt://127.0.0.1:19987"}}, &err));
        QTest::qWait(1200); win.setStyleSheet("background:#c02040"); QTest::qWait(1800); // what moves on the screen moves in the film
        e.endLive(); e.endRecord();
        QVERIFY(server.state() == QProcess::NotRunning || server.waitForFinished(15000));
        for (const QString &f : {mp4, ts}) {
            MediaItem m; QVERIFY2(probeMedia(f, m, &err), qPrintable(f + err));
            VideoDecoder v(f);
            const QColor a = v.frameAt(0.2, {640, 360}).pixelColor(320, 180), b = v.frameAt(m.duration - 0.2, {640, 360}).pixelColor(320, 180);
            QVERIFY2(a.green() > 150 && a.red() < 70, qPrintable(a.name())); QVERIFY2(b.red() > 150 && b.green() < 70, qPrintable(b.name()));
        }
    }

    // ---- 3D objects

    static QByteArray cubeStl(bool ascii) // 20 x 10 x 30
    {
        const QVector3D c[8] = {{0, 0, 0}, {20, 0, 0}, {20, 10, 0}, {0, 10, 0}, {0, 0, 30}, {20, 0, 30}, {20, 10, 30}, {0, 10, 30}};
        const int t[12][3] = {{0, 2, 1}, {0, 3, 2}, {4, 5, 6}, {4, 6, 7}, {0, 1, 5}, {0, 5, 4}, {2, 3, 7}, {2, 7, 6}, {1, 2, 6}, {1, 6, 5}, {3, 0, 4}, {3, 4, 7}};
        QByteArray b;
        if (ascii) {
            b = "solid cube\n";
            for (auto &f : t) { b += "facet normal 0 0 0\n outer loop\n"; for (int i : f) b += QString("  vertex %1 %2 %3\n").arg(double(c[i].x()), 0, 'e').arg(double(c[i].y())).arg(double(c[i].z())).toLatin1(); b += " endloop\nendfacet\n"; }
            return b + "endsolid\n";
        }
        b = QByteArray("solid but binary").leftJustified(80, ' ');
        const uint32_t n = 12; b.append(reinterpret_cast<const char *>(&n), 4);
        for (auto &f : t) { b.append(QByteArray(12, 0)); for (int i : f) { const float v[3] = {c[i].x(), c[i].y(), c[i].z()}; b.append(reinterpret_cast<const char *>(v), 12); } b.append(QByteArray(2, 0)); }
        return b;
    }
    QString put(const char *name, const QByteArray &d) { QFile f(file(name)); if (!f.open(QIODevice::WriteOnly)) qFatal("write"); f.write(d); return f.fileName(); }
    static Project withModel(const QString &path, QString *clip)
    {
        Project p = Project::createDefault();
        p.width = 320; p.height = 180;
        MediaItem m;
        if (!probeMedia(path, m, nullptr)) qFatal("probe");
        p.media.push_back(m);
        *clip = edit::addMedia(p, m.id, 0).value(0);
        return p;
    }

    void modelFiles()
    {
        for (bool ascii : {true, false}) {
            const auto m = loadMesh(put(ascii ? "a.stl" : "b.stl", cubeStl(ascii)));
            QVERIFY(m);
            QCOMPARE(m->triangles, 12); QCOMPARE(m->parts, 1); QCOMPARE(int(m->surfaces.size()), 6); // one per side
            QCOMPARE(m->size, QVector3D(20, 10, 30)); QVERIFY(qAbs(m->half.z() - 0.5f) < 1e-5f);
        }
        put("box.mtl", "newmtl red\nKd 1 0 0\nnewmtl blue\nKd 0 0 1\n");
        const auto o = loadMesh(put("box.obj", "mtllib box.mtl\nv 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\nv 0 0 1\no one\nusemtl red\nf 1/1/1 2/2/1 3//1 4\no two\nusemtl blue\nf -1 -5 -4\n"));
        QVERIFY(o);
        QCOMPARE(o->triangles, 3); QCOMPARE(o->parts, 2); QCOMPARE(o->surfaces[0].colour, QColor(255, 0, 0)); QCOMPARE(o->surfaces[1].colour, QColor(0, 0, 255));
        const auto y = loadMesh(put("t.ply", "ply\nformat ascii 1.0\nelement vertex 4\nproperty float x\nproperty float y\nproperty float z\nelement face 1\nproperty list uchar int vertex_indices\nend_header\n0 0 0\n2 0 0\n2 1 0\n0 1 0\n4 0 1 2 3\n"));
        QVERIFY(y);
        QCOMPARE(y->triangles, 2);
        // Damaged files are refused, never a crash.
        QString e;
        QVERIFY(!loadMesh(put("bad.stl", "hello"), &e)); QVERIFY(!e.isEmpty());
        QVERIFY(!loadMesh(put("bad.obj", "v 0 0 0\nf 1 2 3\n"), &e));
        QVERIFY(!loadMesh(put("cut.stl", cubeStl(false).left(200)), &e));
        QVERIFY(!loadMesh(file("missing.stl"), &e));
#ifdef OMC_STEP
        const auto s = loadMesh(QStringLiteral(OMC_TEST_DATA "/speaker.step"), &e);
        QVERIFY2(s, qPrintable(e));
        QCOMPARE(s->parts, 9);
        QVERIFY(s->triangles > 5000);
        QVERIFY(qAbs(s->size.z() - 362) < 1.5f);
        QSet<QRgb> colours; for (auto &x : s->surfaces) { QVERIFY(x.colour.isValid()); colours << x.colour.rgb(); }
        QVERIFY(colours.size() >= 6);
        QVERIFY(!loadMesh(put("bad.step", "not a step file"), &e));
#endif
    }

    void objectAnimation()
    {
        Object3D o;
        o.pose.x = 0;
        o.keys = {{0, {}, Ease::Linear}, {100, {}, Ease::Smooth}};
        o.keys[1].pose.x = 1; o.keys[1].pose.ry = 720;
        QCOMPARE(o.poseAt(25).x, 0.25); QCOMPARE(o.poseAt(50).ry, 360.0); QCOMPARE(o.poseAt(-5).x, 0.0); QCOMPARE(o.poseAt(500).x, 1.0);
        Pose q = o.poseAt(50); q.y = 3; o.setPose(50, q); // moving between two keys makes one
        QCOMPARE(int(o.keys.size()), 3); QCOMPARE(o.keys[1].pose.y, 3.0); QCOMPARE(o.poseAt(100).y, 0.0);
        // Path: goes through its points, at constant speed.
        o = {}; o.path.points = {{0, 0, 0}, {1, 0, 0}, {1, 0, -3}}; o.path.from = 10; o.path.to = 110; o.path.ease = Ease::Linear;
        QVERIFY((o.path.at(0) - QVector3D(0, 0, 0)).length() < 1e-3f); QVERIFY((o.path.at(1) - QVector3D(1, 0, -3)).length() < 1e-3f);
        double lo = 1e9, hi = 0;
        for (int i = 0; i < 100; ++i) { const double d = double((o.path.at((i + 1) / 100.0) - o.path.at(i / 100.0)).length()); lo = std::min(lo, d); hi = std::max(hi, d); }
        QVERIFY2(hi / lo < 1.05, qPrintable(QString("%1 %2").arg(lo).arg(hi)));
        QCOMPARE(o.pathProgress(0), 0.0); QCOMPARE(o.pathProgress(60), 0.5); QCOMPARE(o.pathProgress(200), 1.0);
        for (auto &a : animationPresets()) { Object3D x; applyAnimation(x, a.id, 0, 124, 25); QVERIFY2(x.keys.size() >= 2, a.id); for (size_t i = 1; i < x.keys.size(); ++i) QVERIFY(x.keys[i].frame > x.keys[i - 1].frame); }
        // Saved and read back.
        o.paint(Scope::Object, 0, materialPresets()[0].material); o.paint(Scope::Part, 2, materialPresets()[5].material); o.keys = {{3, {}, Ease::Bounce}};
        QCOMPARE(int(o.paints.size()), 2);
        QCOMPARE(objectFromJson(QJsonDocument::fromJson(QJsonDocument(toJson(o)).toJson()).object()) == o, true);
    }

    void objectInProject()
    {
        QString id;
        Project p = withModel(put("c.stl", cubeStl(false)), &id);
        QVERIFY(p.findClip(id)->object);
        QCOMPARE(p.findClip(id)->length, 125);
        p.findClip(id)->object.edit([](Object3D &o) { applyAnimation(o, "turn", 0, 124, 25); });
        const auto before = p.findClip(id)->object->poseAt(80);
        Project q = p;
        edit::split(q, {id}, 50); // the second half goes on where the first stops
        const auto &t = track(q, "V1");
        QCOMPARE(int(t.clips.size()), 2);
        QCOMPARE(t.clips[1].object->poseAt(double(t.clips[1].in + 80 - 50)) == before, true);
        q = p; edit::setFormat(q, 320, 180, {50, 1});
        QVERIFY(qAbs(q.findClip(id)->object->poseAt(160).ry - before.ry) < 3);
        Project r; QString e;
        QVERIFY(Project::fromJson(p.toJson(), r, &e)); QVERIFY(r == p);
        // Above a video, never in its place.
        Project v = withMedia(); v.media.push_back(p.media[0]);
        edit::addMedia(v, "m", 0); const auto ids = edit::addMedia(v, p.media[0].id, 10);
        QCOMPARE(int(track(v, "V1").clips.size()), 1); QCOMPARE(int(track(v, "V2").clips.size()), 1); QCOMPARE(ids.size(), 1);
    }

    void objectPicture()
    {
        QString id;
        Project p = withModel(put("d.stl", cubeStl(false)), &id);
        const auto mesh = loadMesh(p.media[0].path);
        Material red; red.colour = QColor(220, 20, 20);
        p.findClip(id)->object.edit([&](Object3D &o) { o.paint(Scope::Object, 0, red); });
        const QSize s(320, 180);
        FrameRenderer cpu(Compositor::createCpu());
        const QImage a = cpu.render(p, 0, s);
        const QColor mid = a.pixelColor(160, 90);
        QVERIFY2(mid.red() > 110 && mid.red() > mid.green() * 2, qPrintable(mid.name()));
        QCOMPARE(a.pixelColor(3, 3), QColor(Qt::black));
        // The mouse finds the same object as the picture.
        const auto v = View3D::make(p, *p.findClip(id), s, 0);
        QVERIFY(touch(v, *mesh, {160, 90})); QVERIFY(!touch(v, *mesh, {3, 3}));
        const auto back = v.project(touch(v, *mesh, {170, 80}).point);
        QVERIFY(back && std::hypot(back->x() - 170, back->y() - 80) < 0.05);
        // Painting one surface changes that one only.
        const int side = touch(v, *mesh, {160, 90}).surface;
        Material green; green.colour = QColor(20, 200, 20);
        Project q = p;
        q.findClip(id)->object.edit([&](Object3D &o) { o.paint(Scope::Surface, side, green); });
        const QImage b = cpu.render(q, 0, s);
        QVERIFY(b.pixelColor(160, 90).green() > b.pixelColor(160, 90).red() * 2);
        int stillRed = 0;
        for (int y = 0; y < 180; ++y) for (int x = 0; x < 320; ++x) stillRed += b.pixelColor(x, y).red() > 60 && b.pixelColor(x, y).red() > b.pixelColor(x, y).green() * 2;
        QVERIFY(stillRed > 200);
        // Moved to the right, it is on the right.
        q = p; q.findClip(id)->object.edit([](Object3D &o) { o.pose.x = 0.5; });
        const QImage c = cpu.render(q, 0, s);
        QVERIFY(c.pixelColor(250, 90).red() > 60); QVERIFY(c.pixelColor(100, 60).red() < 40);
        // The shadow darkens what is below, the rest stays untouched.
        Layer white; white.image = QImage(s, QImage::Format_RGBA8888_Premultiplied); white.image.fill(Qt::white);
        auto items = cpu.gather(p, 0, s);
        items.insert(items.begin(), Item{white, {}});
        const QImage d = cpu.compose(s, items);
        QCOMPARE(d.pixelColor(3, 3), QColor(Qt::white));
        int dark = 0;
        for (int y = 100; y < 180; ++y) for (int x = 0; x < 320; ++x) { const QColor k = d.pixelColor(x, y); dark += k.red() < 225 && qAbs(k.red() - k.green()) < 6 && qAbs(k.green() - k.blue()) < 6; }
        QVERIFY2(dark > 150, qPrintable(QString::number(dark)));
        // Same picture on the graphics card.
        Renderer3D gpu;
        if (!gpu.onGpu()) return;
        const auto item = p.findClip(id);
        const QImage g = gpu.render(p, *item, mesh, 0, s, Quality::Final), h = Renderer3D(false).render(p, *item, mesh, 0, s, Quality::Final);
        double sum = 0;
        for (int y = 0; y < 180; ++y) for (int x = 0; x < 320 * 4; ++x) sum += qAbs(int(g.constScanLine(y)[x]) - int(h.constScanLine(y)[x]));
        QVERIFY2(sum / (320 * 180 * 4) < 1.0, qPrintable(QString::number(sum / (320 * 180 * 4))));
    }
};

QTEST_MAIN(Tests)
#include "tests.moc"
