// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Curves.h"
#include "core/Document.h"
#include "core/Edit.h"
#include "core/Retime.h"
#include "core/Subtitles.h"
#include "engine/Exporter.h"
#include "engine/Playback.h"
#include "media/AudioMixer.h"
#include "media/Media.h"
#include "media/SoundSync.h"
#include "media/Mesh.h"
#include "media/Rig.h"
#include "media/Proxies.h"
#include "media/SoundFx.h"
#include "render/ColourSpace.h"
#include "render/FrameRenderer.h"
#include "render/ParticleRenderer.h"
#include "render/Layout.h"
#include "render/FrameGen.h"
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
#include <random>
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
                // A nested edit may be shortened from inside: its clip keeps its place, empty at the end.
                if (const auto *m = p.findMedia(c.mediaId); !m || !m->nest) QVERIFY(c.in + c.length <= p.sourceLength(c));
                end = c.end();
            }
        }
    }
    static double level(const QImage &i) { return qGray(i.pixel(i.width() / 2, i.height() / 2)); }
    static MediaItem probe(const QString &f) { MediaItem m; QString e; if (!probeMedia(f, m, &e)) qFatal("%s", qPrintable(e)); return m; }

    // Other tests ask for a graphics card imitated by the processor: far too slow for those that watch the clock.
    struct RealTime {
        const bool was = qEnvironmentVariableIsSet("OMC_NO_VULKAN");
        RealTime() { qputenv("OMC_NO_VULKAN", "1"); }
        ~RealTime() { if (!was) qunsetenv("OMC_NO_VULKAN"); }
    };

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
        // The same draws on every system; OMC_TEST_SEEDS=500 for a long search.
        const int seeds = std::max(4, qEnvironmentVariableIntValue("OMC_TEST_SEEDS"));
        for (int seed = 1; seed <= seeds; ++seed) {
        std::mt19937 draw{unsigned(seed)};
        auto dice = [&] { return int(draw() >> 1); };
        Project p = withMedia();
        for (int i = 0; i < 2500; ++i) {
            QStringList all;
            for (auto &t : p.tracks) for (auto &c : t.clips) all << c.id;
            const QString id = all.isEmpty() ? QString() : all[dice() % all.size()];
            const int64_t f = dice() % 1200;
            const int op = dice() % 14;
            switch (op) {
            case 0: if (all.size() < 60) edit::addMedia(p, "m", f, dice() % 3); break;
            case 1: edit::split(p, dice() % 2 ? QStringList{id} : QStringList{}, f); break;
            case 2: { const int by = dice() % 400 - 200, v = dice() % 3 - 1; edit::move(p, {id}, by, v, dice() % 3 - 1); }; break;
            case 3: edit::trim(p, id, dice() % 2 ? edit::Edge::Left : edit::Edge::Right, f); break;
            case 4: edit::remove(p, {id}, dice() % 2); break;
            case 5: edit::setFade(p, id, dice() % 2 ? edit::Edge::Left : edit::Edge::Right, dice() % 90); break;
            case 6: if (all.size() < 60) edit::addTitle(p, "t", f, 50); break;
            case 7: { static const Rational r[] = {{24, 1}, {30000, 1001}, {60, 1}, {25, 1}}; edit::setFormat(p, 1920, 1080, r[dice() % 4]); break; }
            case 9: edit::reverse(p, {id}); break;
            case 10: edit::setRamp(p, {id}, rampPreset(rampPresets()[size_t(dice()) % rampPresets().size()].id, dice() % 100, 100 + dice() % 150), dice() % 2); break;
            case 11: edit::setSpeed(p, {id}, .25 * (1 + dice() % 8), dice() % 2); break;
            case 12: if (all.size() < 60) edit::freeze(p, id, f, 1 + dice() % 60); break;
            case 13:
                if (dice() % 3 == 0 && p.media.size() < 12) edit::nestClips(p, {id, all.isEmpty() ? QString() : all[dice() % all.size()]}, "n");
                else if (dice() % 2) { if (all.size() < 60) edit::unnest(p, id); }
                else if (dice() % 2) edit::closeNest(p);
                else edit::openNest(p, p.media[size_t(dice()) % p.media.size()].id);
                break;
            case 8: if (dice() % 4 == 0) p.tracks[size_t(dice()) % p.tracks.size()].locked ^= true; break;
            }
            checkSane(p);
            if (QTest::currentTestFailed()) { qWarning("seed %d, step %d, operation %d", seed, i, op); return; }
        }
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
        QVERIFY(effectParams(c, {320, 180}, 0, 0).empty()); // untouched clips take the fast path
        auto cpu = Compositor::createCpu();
        auto gpu = Compositor::createVulkan();
        const QImage src = sample(false);
        QImage sheet(5 * 200, 4 * 130, QImage::Format_RGB32); sheet.fill(Qt::black); QPainter sp(&sheet); int n = 0;
        auto run = [&](Compositor &k, const Grade &g) {
            c.grade = g; const auto lut = loadLut(g.lut);
            std::vector<Item> l(1); l[0].a.image = src; l[0].a.lut = lut; l[0].a.params = effectParams(c, src.size(), 3, lutSize(lut.get()));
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

    void animatedSettings()
    {
        { // every entry of the table reads what it writes, and nothing else moves
            QSet<QString> seen;
            Clip c; c.particles.set({}); c.shape.set({});
            for (auto &p : params()) {
                QVERIFY2(!seen.contains(p.id), p.id); seen << p.id;
                Clip k = c; const double v = p.lo + (p.hi - p.lo) * .37;
                p.set(k, v); QVERIFY2(std::abs(p.get(k) - v) < 1e-9, p.id); QVERIFY2(!(k == c), p.id);
                p.set(k, p.get(c)); QVERIFY2(k == c, p.id);
            }
        }
        QImage(320, 180, QImage::Format_RGB32).save(file("w.png")); { QImage w(320, 180, QImage::Format_RGB32); w.fill(Qt::white); w.save(file("w.png")); }
        Project p = Project::createDefault(); p.width = 320; p.height = 180;
        p.media.push_back(probe(file("w.png")));
        const QString id = edit::addMedia(p, p.media[0].id, 10)[0];
        Clip *c = p.findClip(id); c->length = 100; c->scale = .2;
        toggleKey(*c, "x", 10); QVERIFY(hasKey(*c, "x", 10));
        editAt(*c, 60, [](Clip &k) { k.x = .4; k.y = .1; }); // x is animated: a key; y is not: simply changed
        QCOMPARE(c->curves.size(), size_t(1)); QCOMPARE(c->curves["x"].size(), size_t(2)); QCOMPARE(c->y, .1); QCOMPARE(c->x, 0.0);
        QCOMPARE(clipAt(*c, 10).x, 0.0); QCOMPARE(clipAt(*c, 60).x, .4); QCOMPARE(clipAt(*c, 35).x, .2); QCOMPARE(clipAt(*c, 109).x, .4); QVERIFY(clipAt(*c, 20).x < .08); // smooth start
        editAt(*c, 60, [](Clip &k) { k.y = .2; }); QCOMPARE(c->curves["x"].size(), size_t(2)); // untouched: no new key
        QCOMPARE(neighbourKey(*c, 10, true), 60); QCOMPARE(neighbourKey(*c, 60, false), 10); QCOMPARE(neighbourKey(*c, 60, true), -1);
        // On the picture: the white square is where the curve says, on both renderers.
        FrameRenderer cpu(Compositor::createCpu()); std::unique_ptr<FrameRenderer> gpu; if (auto g = Compositor::createVulkan()) gpu = std::make_unique<FrameRenderer>(std::move(g));
        auto centre = [&](const Project &q, int64_t f) { const QImage i = cpu.render(q, f, {320, 180}); double x = 0, n = 0; for (int k = 0; k < 320; ++k) { const double v = qGray(i.pixel(k, 126)); x += v * (k + .5); n += v; } return n > 0 ? x / n / 320 - .5 : -9; };
        for (int f : {10, 23, 35, 60, 90}) { QVERIFY2(std::abs(centre(p, f) - clipAt(*p.findClip(id), f).x) < .004, qPrintable(QString("%1: %2").arg(f).arg(centre(p, f)))); if (gpu) QVERIFY(difference(gpu->render(p, f, {320, 180}), cpu.render(p, f, {320, 180})) < 1.5); }
        // Cutting, slowing down, another rhythm, saving: the movement stays the same.
        Project q = p; QVERIFY(edit::split(q, {}, 40));
        for (int f : {20, 39, 40, 41, 70}) QVERIFY(std::abs(centre(q, f) - centre(p, f)) < 1e-6);
        q = p; edit::trim(q, id, edit::Edge::Left, 0); QVERIFY(std::abs(centre(q, 35) - centre(p, 35)) < 1e-6);
        q = p; edit::setFormat(q, 320, 180, {50, 1}); QVERIFY(std::abs(centre(q, 70) - centre(p, 35)) < .004);
        Project back; QString e; QVERIFY(Project::fromJson(p.toJson(), back, &e)); QVERIFY(back.tracks == p.tracks);
        c = p.findClip(id); clearCurve(*c, "x", 60); QVERIFY(c->curves.empty()); QCOMPARE(c->x, .4);
        toggleKey(*c, "x", 30); toggleKey(*c, "x", 30); QVERIFY(c->curves.empty()); QCOMPARE(c->x, .4);
        // Titles too, without trembling: an animated size is drawn large, then reduced.
        const QString title = edit::addTitle(p, "TEXT", 0, 50); c = p.findClip(title);
        c->curves["scale"] = {{0, 1, Ease::Linear}, {40, 3, Ease::Linear}};
        double last = 0;
        for (int f = 0; f <= 40; f += 5) { const auto l = cpu.gather(p, f, {320, 180}); const double w = l.back().a.toOutput.mapRect(QRectF(l.back().a.image.rect())).width(); QVERIFY(w > last); last = w; }
        // Sound: the volume glides, an equaliser band too, and jumping there gives the same sound.
        QCOMPARE(QProcess::execute("ffmpeg", {"-v", "error", "-y", "-f", "lavfi", "-i", "sine=1000:r=48000:d=4", "-c:a", "pcm_s16le", file("tone.wav")}), 0);
        Project a = Project::createDefault(); a.media.push_back(probe(file("tone.wav")));
        const QString s = edit::addMedia(a, a.media[0].id, 0)[0];
        a.findClip(s)->curves["volume"] = {{0, 0, Ease::Linear}, {100, 1, Ease::Linear}};
        auto level = [](const Project &p, double from) { AudioMixer m; std::vector<double> v(4800 * 2); m.mix(p, int64_t(from * 48000), 4800, v.data()); double x = 0; for (double k : v) x = std::max(x, std::abs(k)); return x; };
        const double full = 1.0 / 8;
        for (double t : {1.0, 2.0, 3.0}) QVERIFY2(std::abs(level(a, t) / full - (t + .1) / 4) < .02, qPrintable(QString::number(level(a, t) / full)));
        a.findClip(s)->curves = {{"eq2", {{0, 0, Ease::Linear}, {100, -18, Ease::Linear}}}};
        QVERIFY(level(a, 0.1) > full * .85); QVERIFY(level(a, 3.7) < full * .2);
        std::vector<double> one(48000 * 2 * 2), two(9600 * 2); AudioMixer m1, m2; m1.mix(a, 0, 96000, one.data()); m2.mix(a, 48000, 9600, two.data());
        double jump = 0, off = 0; for (size_t i = 2; i < 96000 * 2; ++i) jump = std::max(jump, std::abs(one[i] - one[i - 2])); for (size_t i = 0; i < two.size(); ++i) off = std::max(off, std::abs(two[i] - one[96000 + i]));
        QVERIFY2(jump < full * .14 && off < full * .01, qPrintable(QString("%1 %2").arg(jump).arg(off)));
    }

    void effectLayers()
    {
        { QImage i(320, 180, QImage::Format_RGB32); i.fill(QColor(200, 40, 40)); i.save(file("red.png")); i.fill(QColor(40, 40, 200)); i.save(file("blue.png")); }
        Project p = Project::createDefault(); p.width = 320; p.height = 180;
        p.media.push_back(probe(file("red.png"))); p.media.push_back(probe(file("blue.png")));
        edit::addMedia(p, p.media[0].id, 0); p.tracks[1].clips[0].length = 60;
        const QString layer = edit::addAdjust(p, 10, 40, 1);
        const QString top = edit::addMedia(p, p.media[1].id, 0, 2)[0]; p.findClip(top)->length = 60; p.findClip(top)->scale = .25; p.findClip(top)->x = .3;
        p.findClip(layer)->grade.saturation = 0;
        std::vector<std::unique_ptr<FrameRenderer>> all; all.push_back(std::make_unique<FrameRenderer>(Compositor::createCpu())); if (auto g = Compositor::createVulkan()) all.push_back(std::make_unique<FrameRenderer>(std::move(g)));
        for (auto &r : all) {
            Project q = p;
            const QSize s(320, 180);
            auto at = [&](int64_t f, int x = 60) { return QColor(r->render(q, f, s).pixel(x, 90)); };
            auto grey = [](QColor c) { return std::max({c.red(), c.green(), c.blue()}) - std::min({c.red(), c.green(), c.blue()}); };
            QVERIFY(grey(at(5)) > 150); QVERIFY(grey(at(55)) > 150); // before and after the layer
            QVERIFY(grey(at(30)) < 4); QVERIFY(grey(at(30, 256)) > 150); // below it, not above
            q.findClip(layer)->opacity = .5; QVERIFY(std::abs(grey(at(30)) - 80) < 6);
            q.findClip(layer)->opacity = 1; q.findClip(layer)->fadeIn = 20; QVERIFY(grey(at(20)) > 40 && grey(at(20)) < 120); q.findClip(layer)->fadeIn = 0;
            q.findClip(layer)->mask.shape = MaskShape::Rectangle; q.findClip(layer)->mask.w = .2; q.findClip(layer)->mask.feather = 0; q.findClip(layer)->mask.colourOnly = true;
            QVERIFY(grey(at(30, 160)) < 4 && grey(at(30, 60)) > 150);
            q.findClip(layer)->mask = {}; q.findClip(layer)->scale = 2; q.findClip(layer)->grade = {}; // zooms on everything below
            QVERIFY(difference(r->render(q, 30, s), r->render(q, 5, s)) < 1.5);
        }
        if (all.size() > 1) for (auto &x : fxPresets()) { Project q = p; q.findClip(layer)->fx = x.fx; QVERIFY2(difference(all[0]->render(q, 30, {320, 180}), all[1]->render(q, 30, {320, 180})) < 1.5, x.id); }
        // A blur keeps the amount of light, and only softens.
        FrameRenderer &r = *all[0];
        auto wide = [&](double blur) { Project q = p; q.findClip(layer)->grade = {}; q.findClip(layer)->fx.blur = blur; q.tracks.erase(q.tracks.begin()); QImage half(320, 180, QImage::Format_RGB32); half.fill(Qt::black); { QPainter g(&half); g.fillRect(160, 0, 160, 180, Qt::white); } half.save(file("half.png")); q.media.push_back(probe(file("half.png"))); for (auto &t : q.tracks) for (auto &c : t.clips) if (c.kind == ClipKind::Media) c.mediaId = q.media.back().id; const QImage i = r.render(q, 30, {320, 180}); int n = 0; double sum = 0; for (int x = 0; x < 320; ++x) { const int v = qGray(i.pixel(x, 90)); n += v > 12 && v < 243; sum += v; } if (std::abs(sum / 320 - 127.5) > 2) return -1; return n; };
        const int a = wide(0), b = wide(.2), c = wide(.6), d = wide(1); QVERIFY2(a <= 1 && b > a && c > b * 2 && d > c, qPrintable(QString("%1 %2 %3 %4").arg(a).arg(b).arg(c).arg(d)));
        // Glow spills around a title.
        Project t = Project::createDefault(); t.width = 320; t.height = 180; const QString id = edit::addTitle(t, "I", 0, 20); t.findClip(id)->textSize = .5;
        auto around = [&] { const QImage i = r.render(t, 5, {320, 180}); double s = 0; for (int y = 0; y < 180; ++y) for (int x = 0; x < 320; ++x) s += qGray(i.pixel(x, y)); return s; };
        const double plain = around(); t.findClip(id)->fx.glow = 1; QVERIFY(around() > plain * 1.2);
        // It goes through a file and a real export.
        Project back; QString e; QVERIFY(Project::fromJson(p.toJson(), back, &e)); QVERIFY(back.tracks == p.tracks);
        ExportSettings s; s.path = file("layer.mp4"); s.width = 320; s.height = 180; Exporter x; QVERIFY2(x.run(p, s, &e), qPrintable(e));
        VideoDecoder dec(s.path); const QColor k = dec.frameAt(30.5 / 25, {320, 180}).pixelColor(60, 90); QVERIFY(std::abs(k.red() - k.blue()) < 12);
    }

    void particlesAreExact()
    {
        Project p = Project::createDefault(); p.width = 320; p.height = 180;
        FrameRenderer r(Compositor::createCpu()), other(Compositor::createCpu());
        auto light = [](const QImage &i) { double s = 0; for (int y = 0; y < i.height(); ++y) for (int x = 0; x < i.width(); ++x) s += qGray(i.pixel(x, y)); return s; };
        for (auto &k : particlePresets()) {
            Project q = p; const QString id = edit::addParticles(q, k.id, 0, 200); QVERIFY(!id.isEmpty());
            const QImage i = r.render(q, 60, {320, 180});
            QVERIFY2(light(i) > 2000, k.id);
            for (int f : {61, 3, 150}) r.render(q, f, {320, 180});
            QVERIFY2(r.render(q, 60, {320, 180}) == i, k.id); QVERIFY(other.render(q, 60, {320, 180}) == i); // wherever one comes from
            if (k.p.warm) QVERIFY2(light(r.render(q, 0, {320, 180})) > 2000, k.id); // already there at the first frame
            Project cut = q; QVERIFY(edit::split(cut, {}, 40)); QVERIFY2(r.render(cut, 60, {320, 180}) == i, k.id); // a cut changes nothing
            Project back; QString e; QVERIFY(Project::fromJson(q.toJson(), back, &e)); QVERIFY2(back.tracks == q.tracks, k.id);
        }
        // Quantity: what was asked, also when it changes with time.
        const QString id = edit::addParticles(p, "sparks", 0, 200); Clip *c = p.findClip(id);
        c->particles.edit([](Particles &k) { k.rate = 100; k.life = 50; k.lifeVar = 0; });
        const size_t n = particlesAt(p, *c, 100, {320, 180}).size(); QVERIFY2(n >= 400 && n <= 401, qPrintable(QString::number(n)));
        c->curves["pRate"] = {{0, 0, Ease::Linear}, {100, 200, Ease::Linear}}; const size_t m = particlesAt(p, *c, 100, {320, 180}).size(); QVERIFY2(m > 380 && m < 420, qPrintable(QString::number(m)));
        c->curves.clear();
        // A moving emitter leaves a trail: the oldest ones stay behind.
        c->particles.edit([](Particles &k) { k.speed = 0; k.gravity = 0; k.life = 1; k.spread = 0; k.turbulence = 0; });
        c->curves["x"] = {{0, -.4, Ease::Linear}, {100, .4, Ease::Linear}};
        const auto v = particlesAt(p, *c, 60, {320, 180}); double lo = 1e9, hi = 0; for (auto &k : v) { lo = std::min(lo, k.x); hi = std::max(hi, k.x); }
        QVERIFY2(std::abs(hi - (.5 + .08) * 320) < 4 && std::abs(lo - (.5 + .08 - .2) * 320) < 5, qPrintable(QString("%1 %2").arg(lo).arg(hi)));
        // Light adds up, matter covers.
        Project s = Project::createDefault(); s.width = 320; s.height = 180; const QString f = edit::addParticles(s, "fog", 0, 200); QImage grey(320, 180, QImage::Format_RGB32); grey.fill(QColor(250, 250, 250)); grey.save(file("g.png")); s.media.push_back(probe(file("g.png"))); edit::addMedia(s, s.media[0].id, 0); for (auto &t : s.tracks) for (auto &k : t.clips) k.length = 200;
        const double before = 250.0 * 320 * 180; QVERIFY(light(r.render(s, 100, {320, 180})) < before * .995); s.findClip(f)->particles.edit([](Particles &k) { k.additive = 1; }); QVERIFY(light(r.render(s, 100, {320, 180})) >= before);
        if (auto g = Compositor::createVulkan()) { FrameRenderer h(std::move(g)); QVERIFY(difference(h.render(s, 100, {320, 180}), r.render(s, 100, {320, 180})) < 1.5); }
    }

    void speedOfClips()
    {
        QCOMPARE(QProcess::execute("ffmpeg", {"-v", "error", "-y", "-f", "lavfi", "-i", "testsrc2=s=320x180:r=25:d=4", "-f", "lavfi", "-i", "sine=440:r=48000:d=4", "-c:v", "libx264", "-pix_fmt", "yuv420p", "-c:a", "pcm_s16le", file("speed.mkv")}), 0);
        Project p = Project::createDefault(); p.width = 320; p.height = 180;
        p.media.push_back(probe(file("speed.mkv")));
        const auto a = edit::addMedia(p, p.media[0].id, 0), b = edit::addMedia(p, p.media[0].id, 100);
        const QString title = edit::addTitle(p, "x", 120, 20, 2);
        edit::trim(p, a[0], edit::Edge::Left, 20); // starts 20 frames into the file
        const Project before = p;
        edit::setSpeed(p, {a[0]}, 0.5);
        for (auto &id : a) { const Clip *c = p.findClip(id); QCOMPARE(c->start, 20); QCOMPARE(c->length, 160); QCOMPARE(c->in, 40); QCOMPARE(c->speed, 0.5); QVERIFY(c->in + c->length <= p.sourceLength(*c)); }
        QCOMPARE(p.findClip(b[0])->start, 180); QCOMPARE(p.findClip(b[1])->start, 180); QCOMPARE(p.findClip(title)->start, 200);
        QCOMPARE(p.sourceSeconds(*p.findClip(a[0]), 20), 0.8); QCOMPARE(p.sourceSeconds(*p.findClip(a[0]), 120), 2.8);
        Project back; QString e; QVERIFY(Project::fromJson(p.toJson(), back, &e)); QVERIFY(back.tracks == p.tracks);
        Project cutp = p; QVERIFY(edit::split(cutp, {}, 101)); // the right part goes on where the left one stops
        for (auto &t : cutp.tracks) for (auto &c : t.clips) if (c.start == 101) QCOMPARE(cutp.sourceSeconds(c, 101), 0.8 + 81 * .02);
        edit::setSpeed(p, {a[0]}, 1); QVERIFY(p.tracks == before.tracks);
        edit::setSpeed(p, {a[1]}, 4); QCOMPARE(p.findClip(a[0])->length, 20); QCOMPARE(p.findClip(b[0])->start, 40);
        p = before; edit::setSpeed(p, {a[0]}, 0.5, false); QCOMPARE(p.findClip(a[0])->length, 80); QCOMPARE(p.findClip(b[0])->start, 100);
        // Sound: twice as slow, same note; or an octave lower, like a tape.
        auto note = [&](const Project &q) {
            std::vector<double> s(48000 * 2 * 2); AudioMixer m; m.mix(q, 48000, 96000, s.data());
            int up = 0; double peak = 0, jump = 0;
            for (size_t i = 1; i < 96000; ++i) { up += s[i * 2 - 2] < 0 && s[i * 2] >= 0; peak = std::max(peak, std::abs(s[i * 2])); jump = std::max(jump, std::abs(s[i * 2] - s[i * 2 - 2])); }
            return std::array<double, 3>{up / 2.0, peak, jump / std::max(peak, 1e-9)};
        };
        p = before; const auto plain = note(p);
        for (double v : {0.5, 0.8, 0.25}) {
            p = before; edit::setSpeed(p, {a[0]}, v);
            const auto kept = note(p);
            QVERIFY2(std::abs(kept[0] - 440) < 3 && std::abs(kept[1] / plain[1] - 1) < .05 && kept[2] < plain[2] * 1.3, qPrintable(QString("%1: %2 Hz, level %3, jump %4 / %5").arg(v).arg(kept[0]).arg(kept[1]).arg(kept[2]).arg(plain[2])));
            for (auto &id : a) p.findClip(id)->keepPitch = false;
            const auto tape = note(p); QVERIFY2(std::abs(tape[0] - 440 * v) < 3, qPrintable(QString::number(tape[0])));
        }
        // The same place in the sound whether read in one go or after a jump.
        edit::setSpeed(p, {a[0]}, 0.5); for (auto &id : a) p.findClip(id)->keepPitch = true;
        QCOMPARE(QProcess::execute("ffmpeg", {"-v", "error", "-y", "-f", "lavfi", "-i", "aevalsrc='sin(2*PI*1000*t)*lt(mod(t,0.5),0.05)':s=48000:d=4", "-c:a", "pcm_s16le", file("beeps.wav")}), 0);
        AudioDecoder d1(file("beeps.wav"), 48000), d2(file("beeps.wav"), 48000);
        const auto half = [](double n) { return n * .5; };
        Stretch s1(d1, 48000, half), s2(d2, 48000, half);
        std::vector<double> x(48000 * 4 * 2), y(48000 * 2);
        s1.read(0, 48000 * 4, x.data()); s2.read(48000 * 2, 48000, y.data());
        auto onset = [](const double *v, int from, int n) { for (int i = from; i < from + n; ++i) if (std::abs(v[i * 2]) > .3) return i; return -1; };
        for (int k = 1; k < 4; ++k) { const int o = onset(x.data(), 48000 * k - 9600, 19200); QVERIFY2(std::abs(o - 48000 * k) < 1500, qPrintable(QString("beep %1 at %2").arg(k).arg(o))); }
        QVERIFY(std::abs(onset(y.data(), 0, 9600)) < 1500);
    }

    void missingPicturesAreGenerated()
    {
        const auto net = FrameGen::shared();
        QVERIFY2(net, "the network or its model is missing");
        std::srand(4);
        QImage back(700, 400, QImage::Format_RGB32), ball(90, 90, QImage::Format_ARGB32_Premultiplied);
        back.fill(QColor(90, 120, 150)); { QPainter q(&back); for (int i = 0; i < 300; ++i) q.fillRect(std::rand() % 700, std::rand() % 400, 6 + std::rand() % 50, 6 + std::rand() % 50, QColor(80 + std::rand() % 120, 80 + std::rand() % 120, 80 + std::rand() % 120)); }
        ball.fill(Qt::transparent); { QPainter q(&ball); q.setRenderHint(QPainter::Antialiasing); q.setPen(Qt::NoPen); q.setBrush(QColor(230, 60, 30)); q.drawEllipse(ball.rect()); q.setBrush(Qt::white); for (int i = 0; i < 4; ++i) q.drawPie(ball.rect().adjusted(8, 8, -8, -8), i * 1440, 720); }
        auto scene = [&](double n) { // the camera pans, the ball flies the other way
            QImage f(512, 288, QImage::Format_RGB32); QPainter q(&f); q.setRenderHints(QPainter::SmoothPixmapTransform | QPainter::Antialiasing);
            q.drawImage(QPointF(-20 - 3 * n, -30), back); q.translate(100 + 9 * n, 150 - 4 * n); q.rotate(4 * n); q.drawImage(QPointF(-45, -45), ball); return f.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
        };
        auto noise = [](const QImage &a, const QImage &b) { double s = 0; for (int y = 0; y < a.height(); ++y) { const uchar *p = a.constScanLine(y), *q = b.constScanLine(y); for (int x = 0; x < a.width() * 4; ++x) s += double(p[x] - q[x]) * (p[x] - q[x]); } return -10 * std::log10(s / (double(a.width()) * a.height() * 3) / 65025 + 1e-9); };
        for (double t : {.25, .5, .75}) {
            const QImage a = scene(5), b = scene(6), truth = scene(5 + t);
            const double drawn = noise(net->between(a, b, t), truth), mixed = noise(mixPictures(a, b, t), truth);
            qInfo("%.2f: generated %.1f dB, mixed %.1f dB", t, drawn, mixed);
            QVERIFY(drawn > mixed + 5);
        }
        { // 16 bits stay 16 bits, and a cut is not melted
            const QImage a = scene(5).convertToFormat(QImage::Format_RGBA64_Premultiplied), b = scene(6).convertToFormat(QImage::Format_RGBA64_Premultiplied);
            const QImage o = net->between(a, b, .5); QCOMPARE(o.format(), QImage::Format_RGBA64_Premultiplied); QVERIFY(noise(o.convertToFormat(QImage::Format_RGBA8888_Premultiplied), scene(5.5)) > 25);
            QImage other = back.copy(150, 90, 512, 288).mirrored(true, true); other.invertPixels(); other = other.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
            const QImage s = scene(5); QVERIFY(net->between(s, other, .3) == s); QVERIFY(net->between(s, other, .7) == other);
        }
        // A whole film: 12 pictures per second exported at 24, and slowed down.
        QDir().mkpath(file("fg"));
        for (int n = 0; n < 16; ++n) scene(n).convertToFormat(QImage::Format_RGB32).save(file(qPrintable(QString("fg/%1.png").arg(n, 3, 10, QChar('0')))));
        QCOMPARE(QProcess::execute("ffmpeg", {"-v", "error", "-y", "-framerate", "12", "-i", file("fg/%03d.png"), "-c:v", "libx264", "-qp", "4", "-pix_fmt", "yuv444p", file("fg.mkv")}), 0);
        Project p = Project::createDefault(); p.width = 512; p.height = 288; p.fps = {12, 1};
        p.media.push_back(probe(file("fg.mkv")));
        const QString id = edit::addMedia(p, p.media[0].id, 0)[0];
        ExportSettings s; s.path = file("fg24.mp4"); s.width = 512; s.height = 288; s.quality = 8; s.fps = {24, 1};
        Exporter x; QString e; QVERIFY2(x.run(p, s, &e), qPrintable(e));
        MediaItem out; QVERIFY(probeMedia(s.path, out, &e)); QCOMPARE(out.fps.value(), 24.0); QVERIFY2(std::abs(out.duration - 16 / 12.) < .03, qPrintable(QString("%1 %2").arg(out.duration).arg(p.media[0].duration)));
        VideoDecoder dec(s.path);
        for (int n : {4, 5, 13, 21}) QVERIFY2(noise(dec.frameAt((n + .5) / 24., {512, 288}), scene(n / 2.)) > 24, qPrintable(QString("picture %1: %2 dB").arg(n).arg(noise(dec.frameAt((n + .5) / 24., {512, 288}), scene(n / 2.)))));
        p.fps = {24, 1}; p.findClip(id)->length = 32;
        edit::setSpeed(p, {id}, 0.5); p.findClip(id)->fill = Fill::Generate;
        FrameRenderer r(Compositor::createCpu());
        for (int n : {8, 9, 10, 11, 12}) QVERIFY(noise(r.render(p, n, {512, 288}).convertToFormat(QImage::Format_RGBA8888_Premultiplied), scene(n / 4.)) > 24);
        r.setQuality(Quality::Draft); r.render(p, 9, {512, 288}); QVERIFY(r.canBeFiner()); r.render(p, 8, {512, 288}); QVERIFY(!r.canBeFiner());
    }

    // A sign crosses the picture, goes out on the right, and the background moves the other way.
    void trackingStopsOutsideAndTakesShapes()
    {
        std::srand(9);
        QImage back(1200, 400, QImage::Format_RGB32), sign(120, 120, QImage::Format_ARGB32_Premultiplied);
        back.fill(QColor(80, 90, 100)); { QPainter q(&back); for (int i = 0; i < 400; ++i) q.fillRect(std::rand() % 1200, std::rand() % 400, 8 + std::rand() % 40, 8 + std::rand() % 40, QColor(std::rand() % 200, std::rand() % 200, std::rand() % 200)); }
        // A thin ring: most of its box is background.
        sign.fill(Qt::transparent); { QPainter q(&sign); q.setRenderHint(QPainter::Antialiasing); for (int i = 0; i < 24; ++i) { q.setPen(QPen(QColor::fromHsv((i * 97) % 360, 255, i % 2 ? 255 : 120), 26, Qt::SolidLine, Qt::FlatCap)); q.drawArc(16, 16, 88, 88, i * 240, 240); } }
        for (double speed : {2.0, 7.0}) {
            const int frames = speed < 3 ? 110 : 60;
            const double x0 = 640 + 60 - speed * (frames - 15); // completely out at frame `frames - 15`
            QDir(file("out")).removeRecursively(); QDir().mkpath(file("out"));
            for (int n = 0; n < frames; ++n) {
                QImage f(640, 360, QImage::Format_RGB32); QPainter q(&f); q.setRenderHints(QPainter::SmoothPixmapTransform | QPainter::Antialiasing);
                q.drawImage(QPointF(-560 + n * 2, 0), back); q.drawImage(QPointF(x0 + speed * n - 60, 120), sign); q.end();
                f.save(file(qPrintable(QString("out/%1.png").arg(n, 3, 10, QChar('0')))));
            }
            QCOMPARE(QProcess::execute("ffmpeg", {"-v", "error", "-y", "-framerate", "25", "-i", file("out/%03d.png"), "-c:v", "libx264", "-crf", "16", "-pix_fmt", "yuv420p", file("out.mp4")}), 0);
            Project p = Project::createDefault(); p.width = 640; p.height = 360;
            p.media.push_back(probe(file("out.mp4")));
            const QString id = edit::addMedia(p, p.media[0].id, 0)[0];
            std::vector<QPointF> ring; for (int i = 0; i < 16; ++i) ring.push_back({std::cos(i * .3927), std::sin(i * .3927)});
            for (auto shape : {MaskShape::Ellipse, MaskShape::Free}) {
                const auto r = trackObject(p, *p.findClip(id), 2, QRectF((x0 + 2 * speed - 60) / 640, 120 / 360., 120 / 640., 120 / 360.), [](double) { return true; }, shape, ring);
                QVERIFY2(r.motion, qPrintable(r.error));
                const auto &pts = r.motion->points;
                double worst = 0; for (size_t i = 0; i < pts.size(); ++i) worst = std::max(worst, std::abs(pts[i].x * 640 - x0 - speed * double(r.motion->first + int64_t(i))));
                const QString what = QString("speed %1, shape %2: %3 points from %4, out %5, lost %6, %7 px off").arg(speed).arg(int(shape)).arg(pts.size()).arg(r.motion->first).arg(r.motion->outAfter).arg(r.lostAfter).arg(worst);
                qInfo("%s", qPrintable(what));
                QVERIFY2(r.motion->outAfter && !r.lostAfter && !r.motion->outBefore, qPrintable(what));
                QVERIFY2(std::abs(double(pts.size()) - (frames - 15)) <= 3, qPrintable(what)); QVERIFY2(worst < 6, qPrintable(what));
                // Whatever is hidden or attached goes with it.
                Project q = p;
                Tracker t{"T", "Ring", r.motion, Hide::Black}; t.shape = shape; t.points = ring; t.grow = 1;
                q.findClip(id)->trackers = {t};
                const QString title = edit::addTitle(q, "HELLO", 0, frames);
                q.findClip(title)->followId = "T";
                FrameRenderer cpu(Compositor::createCpu());
                QCOMPARE(cpu.gather(q, frames - 30, {640, 360}).size(), size_t(2)); QCOMPARE(cpu.gather(q, frames - 5, {640, 360}).size(), size_t(1));
                QVERIFY(effectParams(q, *q.findClip(id), {640, 360}, frames - 5, 0, false).empty());
                q.tracks[0].clips.clear();
                const int at = 10; const double cx = x0 + speed * at;
                const QImage im = cpu.render(q, at, {640, 360});
                QVERIFY(qGray(im.pixel(int(cx), 180)) < 12 && qGray(im.pixel(int(cx + 50), 180)) < 12);
                int light = 0; for (int i = 0; i < 12; ++i) light += qGray(im.pixel(int(cx + 48 + i), 180 + 48 + i)); QVERIFY(light > 200); // the corner of the box stays visible
                if (auto g = Compositor::createVulkan()) { FrameRenderer gr(std::move(g)); QVERIFY(difference(gr.render(q, at, {640, 360}), im) < 1.5); }
                Project back; QString e; QVERIFY(Project::fromJson(q.toJson(), back, &e)); QVERIFY(back.findClip(id)->trackers[0].motion->outAfter); QCOMPARE(int(back.findClip(id)->trackers[0].shape), int(shape));
            }
        }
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
        { // the same clip backwards, with a slow moment: found at the same places of the film
            Project b = p; edit::reverse(b, {id}); edit::setRamp(b, {id}, {{20, 1}, {30, .4}, {50, 1}}); const Clip &c = *b.findClip(id);
            int64_t f = 0; while (b.sourceSeconds(c, f) > 40 / 25.0 + .001) ++f;
            const auto o = trackObject(b, c, f, QRectF((t0.x - 62 * t0.s) / 640, (t0.y - 42 * t0.s) / 360, 124 * t0.s / 640, 84 * t0.s / 360), [](double) { return true; }); QVERIFY2(o.motion, qPrintable(o.error));
            for (int64_t k = 0; k < c.length; k += 7) { const double s = std::max(0.0, b.sourceSeconds(c, k)); const auto at = o.motion->at(s); const auto want = truth(int(std::lround(s * 25))); QVERIFY2(std::hypot(at.x * 640 - want.x, at.y * 360 - want.y) < 6, qPrintable(QString("%1: %2 %3").arg(k).arg(at.x * 640 - want.x).arg(at.y * 360 - want.y))); }
        }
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
        const RealTime clock;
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

    // A new version takes the place of the old one on macOS, or nothing changes.
    // With false system tools anywhere, then with the real ones and a real disk image on GitHub's Mac.
    void macUpdate()
    {
#ifdef Q_OS_WIN
        QSKIP("not for Windows");
#else
        auto run = [](QStringList c) { const QString p = c.takeFirst(); return QProcess::execute(p, c); };
        auto put = [](const QString &path, const QByteArray &text, bool program = false) {
            QDir().mkpath(QFileInfo(path).path());
            QFile f(path); QVERIFY(f.open(QIODevice::WriteOnly)); f.write(text); f.close();
            if (program) f.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        };
        auto text = [](const QString &path) { QFile f(path); return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray("nothing"); };
        const QString image = qEnvironmentVariable("OMC_TEST_DMG"), real = qEnvironmentVariable("OMC_TEST_APP");
        if (!image.isEmpty()) {
            put(real + "/Contents/Resources/old", "old");
            QCOMPARE(run(Updater::macInstall(image, real)), 0);
            QVERIFY(!QFile::exists(real + "/Contents/Resources/old")); QVERIFY(QFile::exists(real + "/Contents/Info.plist"));
        }
        const QString d = file("mac update"), app = d + "/Applications/My Cut.app", bin = d + "/bin";
        put(bin + "/hdiutil", "#!/bin/sh\ncase $1 in attach) for a; do m=$k; k=$a; done; cp -R \"$k\"/. \"$m\";; detach) for a; do k=$a; done; rm -rf \"$k\"/*;; esac\n", true);
        put(bin + "/ditto", "#!/bin/sh\ncp -R \"$1\" \"$2\"\n", true);
        put(bin + "/codesign", "#!/bin/sh\nfor a; do k=$a; done\n[ ! -e \"$k/broken\" ]\n", true);
        put(d + "/image/Open-Movie-Cut.app/version", "new"); put(app + "/version", "old"); put(app + "/left", "over");
        const QByteArray path = qgetenv("PATH");
        qputenv("PATH", (bin + ':').toLocal8Bit() + path);
        put(d + "/image/Open-Movie-Cut.app/broken", "");
        const int refused = run(Updater::macInstall(d + "/image", app));
        const QByteArray kept = text(app + "/version");
        QFile::remove(d + "/image/Open-Movie-Cut.app/broken");
        const int accepted = run(Updater::macInstall(d + "/image", app));
        qputenv("PATH", path);
        QVERIFY(refused != 0); QCOMPARE(kept, QByteArray("old"));
        QCOMPARE(accepted, 0); QCOMPARE(text(app + "/version"), QByteArray("new")); QVERIFY(!QFile::exists(app + "/left"));
        QCOMPARE(QDir(d + "/Applications").entryList(QDir::AllEntries | QDir::NoDotAndDotDot), QStringList("My Cut.app"));
#endif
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
        Layer l; l.image = im; l.params = effectParams(c, {64, 64}, 0, 0);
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
        const RealTime clock;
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
            QVERIFY2(m.duration > (f == recorded ? 4.6 : 3.0), qPrintable(QString::number(m.duration)));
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

    // ---- animated scenes
    void animatedModels()
    {
        QString e;
        const auto post = loadMesh(QString(OMC_TEST_DATA "/post.glb"), &e);
        QVERIFY2(post && post->rig, qPrintable(e));
        QCOMPARE(actionsOf(*post), QStringList({"Bend", "Walk"}));
        QCOMPARE(post->triangles, 96); QVERIFY(std::abs(post->half.y() - .5f) < 1e-5f); QVERIFY(!post->zUp);
        // The box around the whole object, in units of the file.
        auto box = [&](const std::shared_ptr<const Mesh> &m) { const float *d = m->data.data(); const Rig &r = *post->rig; return std::pair(QVector3D(d[0], d[1], d[2]) * r.side + r.mid, QVector3D(d[4], d[5], d[6]) * r.side + r.mid); };
        QVERIFY((box(post).second - QVector3D(.3f, 3, .3f)).length() < 1e-4f);
        // Bent at a right angle above the first unit: two units long, lying towards -X.
        auto [lo, hi] = box(posed(post, {{nullptr, 0, 1.0}}, false));
        QVERIFY2(std::abs(lo.x() + 2) < 1e-3 && std::abs(hi.y() - 1.3) < .02 && std::abs(lo.y()) < 1e-3, qPrintable(QString("%1 %2 %3").arg(lo.x()).arg(hi.y()).arg(lo.y())));
        // Every box still holds what is under it: a ray from above finds the arm.
        const auto bent = posed(post, {{nullptr, 0, 1.0}}, false);
        View3D v; v.eye = QVector3D(-1.5f / 3, 5, 0); v.forward = {0, -1, 0}; v.right = {1, 0, 0}; v.up = {0, 0, -1};
        QVERIFY(touch(v, *bent, {0, 0})); QVERIFY(!touch(v, *post, {0, 0}));
        // Mixed half and half with the straight pose.
        std::tie(lo, hi) = box(posed(post, {{nullptr, -1, 0}, {nullptr, 0, 1.0, true, .5}}, false));
        QVERIFY2(std::abs(lo.x() + std::sqrt(2.)) < .25 && hi.y() > 2.3, qPrintable(QString::number(lo.x()) + " " + QString::number(hi.y())));
        // A walk goes on lap after lap, two units each, or stays on the spot.
        auto z = [&](double t, bool stay) { return double(box(posed(post, {{nullptr, 1, t}}, stay)).first.z()) + .3; };
        QVERIFY(std::abs(z(.5, false) - 1) < 1e-3); QVERIFY(std::abs(z(3.25, false) - 6.5) < 1e-3); QVERIFY(std::abs(z(3.25, true)) < 1e-3);
        QVERIFY(std::abs(double(box(posed(post, {{nullptr, 1, 7, false}}, false)).first.z()) + .3 - 2) < 1e-3); // played once
        // Movements of another file with the same bones.
        const auto moves = loadMotion(QString(OMC_TEST_DATA "/moves.glb"), &e);
        QVERIFY2(moves && !moves->triangles, qPrintable(e)); QVERIFY(!loadMesh(QString(OMC_TEST_DATA "/moves.glb"), &e)); QVERIFY(!e.isEmpty());
        std::tie(lo, hi) = box(posed(post, {{moves, 0, 1.0, false}}, false));
        QVERIFY2(std::abs(hi.x() - 2) < 1e-3, qPrintable(QString::number(hi.x())));
        // FBX, in centimetres and standing along Z: two metres high here, sliding by two metres.
        const auto fbx = loadMesh(QString(OMC_TEST_DATA "/mover.fbx"), &e);
        QVERIFY2(fbx, qPrintable(e)); QVERIFY((fbx->size - QVector3D(1, 2, .5f)).length() < 1e-4f); QCOMPARE(actionsOf(*fbx), QStringList{"Slide"});
        const float *d = posed(fbx, {{nullptr, 0, .5}}, false)->data.data();
        QVERIFY2(std::abs((d[0] + d[4]) / 2 * 2 - 1) < .02, qPrintable(QString::number(d[0]) + " " + QString::number(d[4])));
        QVERIFY(fbx->fixed->looks[0].base.colour.green() > fbx->fixed->looks[0].base.colour.red());
        // Damaged files are refused, not followed.
        QFile f(QString(OMC_TEST_DATA "/post.glb")); QVERIFY(f.open(QIODevice::ReadOnly)); const QByteArray all = f.readAll();
        for (int k = 0; k < 60; ++k) {
            QByteArray b = all; if (k < 20) b.truncate(b.size() * k / 20); else for (int i = 0; i < 12; ++i) b[(k * 7919 + i * 104729) % b.size()] = char(k * 31 + i * 17);
            const QString n = m_dir.filePath(QString("broken%1.glb").arg(k)); QFile o(n); QVERIFY(o.open(QIODevice::WriteOnly)); o.write(b); o.close();
            if (const auto m = loadMesh(n)) posed(m, {{nullptr, 0, .3}}, false);
        }
    }

    void sceneOfSeveral()
    {
        Project p; p.width = 320; p.height = 180;
        MediaItem a, b; QString e;
        QVERIFY2(probeMedia(OMC_TEST_DATA "/post.glb", a, &e), qPrintable(e)); QVERIFY2(probeMedia(OMC_TEST_DATA "/mover.fbx", b, &e), qPrintable(e));
        p.media = {a, b};
        const QString id = edit::addMedia(p, a.id, 0)[0];
        QCOMPARE(edit::addActor(p, id, b.id), 1);
        Clip *c = p.findClip(id);
        QCOMPARE(c->object->actors(), 2);
        c->object.edit([](Object3D &o) {
            o.pose.ry = 0; o.actor(1).pose.ry = 0; o.actor(1).acts = {{0, {}, kNoMove}};
            o.acts = {{0, {}, kNoMove}, {50, {}, "Bend", 1, false}};
        });
        const QSize s(320, 180);
        FrameRenderer r; r.setQuality(Quality::Preview);
        auto at = [&](const QImage &i, int actor, int64_t f) { const auto v = View3D::make(p, *c, s, double(f), actor); const auto q = v.project(v.object.map(QVector3D())); return q ? i.pixelColor(q->toPoint()) : QColor(); };
        QImage i = r.render(p, 0, s);
        QVERIFY2(at(i, 1, 0).green() > at(i, 1, 0).red() + 30, qPrintable(at(i, 1, 0).name())); // the green block beside
        const QPoint mid = View3D::make(p, *c, s, 0).project({0, 0, 0})->toPoint();
        QVERIFY(i.pixelColor(mid.x() - 3, mid.y()).red() > 120 && i.pixelColor(mid.x() - 3, mid.y()).blue() < 90); // the texture: red on the left…
        QVERIFY(i.pixelColor(mid.x() + 3, mid.y()).blue() > 120 && i.pixelColor(mid.x() + 3, mid.y()).red() < 90); // …blue on the right
        // The mouse tells one from the other.
        const auto all = sceneMeshes(p, *c, 0);
        QCOMPARE(touch(p, *c, all, s, {}, 0, mid).actor, 0);
        QCOMPARE(touch(p, *c, all, s, {}, 0, *View3D::make(p, *c, s, 0, 1).project(c->object->actor(1).matrixAt(0).map(QVector3D()))).actor, 1);
        // The movement starts at its frame and bends the post out of its place.
        const QImage later = r.render(p, 75, s);
        const auto top = View3D::make(p, *c, s, 0).project(c->object->matrixAt(0).map(QVector3D(0, .45f, 0)));
        QVERIFY(i.pixelColor(top->toPoint()).value() > 60); QVERIFY(later.pixelColor(top->toPoint()).value() < 10);
        // Still objects do not cost a new picture; the same frame twice is the same.
        QCOMPARE(r.render(p, 75, s), later);
        // The camera: from behind, left and right are exchanged.
        c->object.edit([](Object3D &o) { o.camera.turn = 180; });
        const auto behind = View3D::make(p, *c, s, 0, 1);
        QVERIFY(behind.project(behind.object.map(QVector3D()))->x() < 160);
        c->object.edit([](Object3D &o) { o.camera.turn = 0; applyCamera(o, "in", 0, 100); });
        const auto far_ = View3D::make(p, *c, s, 0), close = View3D::make(p, *c, s, 100);
        QVERIFY(std::abs((close.eye - QVector3D()).length() * 2.4f - far_.eye.length()) < .01f);
        // Seen, projected and back: the ray goes through the point.
        for (auto &v : {far_, behind}) { const QVector3D w(.2f, .1f, -.3f), d = v.ray(*v.project(w)); QVERIFY(QVector3D::crossProduct(d, (w - v.eye).normalized()).length() < 1e-4f); }
        // Vertigo: the point looked at keeps its size.
        c->object.edit([](Object3D &o) { o.cameraKeys.clear(); o.camera = {}; applyCamera(o, "vertigo", 0, 100); });
        for (int f : {0, 50, 100}) { const auto v = View3D::make(p, *c, s, f); QVERIFY(std::abs(v.project(v.up * .5f)->y()) < 1.0); }
        // Its own surroundings: no hole left in the picture.
        c->object.edit([](Object3D &o) { o.cameraKeys.clear(); o.backdrop = true; o.camera.blur = .5; o.shake = .5; });
        const QImage own = Renderer3D(false).render(p, *c, sceneMeshes(p, *c, 0), 0, s, Quality::Draft);
        for (int y = 0; y < 180; y += 7) for (int x = 0; x < 320; x += 7) QCOMPARE(own.pixelColor(x, y).alpha(), 255);
        // Saved and read again.
        c->object.edit([](Object3D &o) { o.acts.push_back({80, OMC_TEST_DATA "/moves.glb", "mixamo.com", .5, false}); o.inPlace = true; applyCamera(o, "fly", 0, 40); o.floor = Qt::darkGreen; });
        Project q; QVERIFY(Project::fromJson(QJsonDocument::fromJson(QJsonDocument(p.toJson("/tmp/x")).toJson()).object(), q, &e, "/tmp/x"));
        QVERIFY(*q.findClip(id)->object == *c->object);
        // Cut in two, everything goes on without a jump.
        const auto cam = c->object->cameraAt(30);
        QVERIFY(edit::split(p, {id}, 20));
        const Clip &two = p.tracks[0].clips[1]; QVERIFY(two.object->cameraAt(double(two.in) + 10) == cam);
        // Taking away the main one leaves the other in its place.
        edit::removeActor(q, id, 0);
        QCOMPARE(q.findClip(id)->mediaId, b.id); QCOMPARE(q.findClip(id)->object->actors(), 1);
        edit::removeMedia(p, {b.id}); QCOMPARE(p.tracks[0].clips[0].object->actors(), 1);
        // The graphics card draws the same scene.
        Renderer3D gpu;
        if (!gpu.onGpu()) return;
        const Clip *k = q.findClip(id); Q_UNUSED(k);
        Project w; w.width = 320; w.height = 180; w.media = {a, b};
        const QString n = edit::addMedia(w, a.id, 0)[0]; edit::addActor(w, n, b.id); edit::addActor(w, n, a.id);
        w.findClip(n)->object.edit([](Object3D &o) { o.camera.blur = .4; o.reflection = .4; o.backdrop = true; });
        for (int f : {0, 13, 26}) { // poses change in between: only they are sent again
            const auto m = sceneMeshes(w, *w.findClip(n), f);
            const QImage x = gpu.render(w, *w.findClip(n), m, f, s, Quality::Preview), y = Renderer3D(false).render(w, *w.findClip(n), m, f, s, Quality::Preview);
            int bad = 0;
            for (int yy = 0; yy < 180; ++yy) for (int xx = 0; xx < 320; ++xx) { const QRgb g = x.pixel(xx, yy), h = y.pixel(xx, yy); bad += std::abs(qRed(g) - qRed(h)) > 24 || std::abs(qGreen(g) - qGreen(h)) > 24 || std::abs(qBlue(g) - qBlue(h)) > 24; }
            QVERIFY2(bad < 320 * 180 / 200, qPrintable(QString::number(bad)));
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
        const auto s = loadMesh(QString(OMC_TEST_DATA "/speaker.step"), &e);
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
    // ---------------------------------------------------------------- cinema picture (0.5)

    static QByteArray tool(const char *name, const QStringList &a) { QProcess p; p.start(name, a); p.waitForFinished(60000); return p.readAllStandardOutput() + p.readAllStandardError(); }
    static bool run(const QStringList &a) { return QProcess::execute("ffmpeg", QStringList{"-v", "error", "-y"} + a) == 0; }
    static int levels(const QImage &im) // different greys along the middle row
    {
        QSet<int> s;
        for (int x = 0; x < im.width(); ++x) s << int(im.pixelColor(x, im.height() / 2).rgba64().green());
        return int(s.size());
    }

    void cameraColours()
    {
        // Values computed by another program (the Python library colour-science 0.4).
        const struct { const char *id; double in[3], signal[3]; } t[] = {
            {"slog3cine", {.5, .45, .4}, {.72017823, .49736463, .34326285}}, {"vlog", {.5, .45, .4}, {.7152117, .4592156, .32753398}},
            {"applelog", {.5, .45, .4}, {.48802017, .32609546, .246276}}, {"logc3", {.4, .42, .45}, {.38828154, .45767741, .57685623}}};
        for (auto &k : t) {
            double o[3]; convertColour(k.id, false, k.in, o);
            for (int i = 0; i < 3; ++i) QVERIFY2(std::abs(o[i] - k.signal[i]) < 0.0005, qPrintable(QString("%1 %2: %3 instead of %4").arg(k.id).arg(i).arg(o[i]).arg(k.signal[i])));
        }
        const struct { const char *id; double at0, at02, at06, at1; } c[] = {
            {"slog3", -.0140237, .01851309, 1.036797, 38.42093}, {"vlog", -.02232143, .01371964, 1.008521, 46.08553}, {"logc3", -.01729042, .02255701, 1.317608, 55.07958},
            {"logc4", -.018057, .06153444, 6.481584, 469.8}, {"clog2", -.0147269, .01838207, 1.293976, 59.2345}, {"clog3", -.07381334, .03763672, 1.139524, 14.6683},
            {"dlog", -.01541909, .02117639, 1.150242, 41.99939}, {"flog", -.01063049, .01780782, .4872885, 7.281325}, {"flog2", -.01055337, .02023324, 1.351679, 58.25087},
            {"nlog", -.0075, .02368723, .9659273, 14.78086}, {"applelog", -.05641088, .008623589, .4594768, 12.0}, {"log3g10", -.01, .03355519, 3.018511, 184.3223},
            {"bmd5", -.0111625, .01695816, 2.231434, 222.8609}, {"linear", -.006916878, .01345233, 1.731473, 222.8609}};
        for (auto &k : c) {
            const double want[4] = {k.at0, k.at02, k.at06, k.at1}, v[4] = {0, .2, .6, 1};
            for (int i = 0; i < 4; ++i) { const double got = cameraToLinear(k.id, v[i]); QVERIFY2(std::abs(got - want[i]) < 1e-3 * std::max(.05, std::abs(want[i])), qPrintable(QString("%1(%2) = %3 instead of %4").arg(k.id).arg(v[i]).arg(got).arg(want[i]))); }
        }
        // Every source: neutral stays neutral, brighter stays brighter, nothing leaves 0..1.
        for (auto &d : sourceColours()) for (bool hdr : {false, true}) {
            double last = -1;
            for (double v = 0; v <= 1.0001; v += 1.0 / 64) {
                const double in[3] = {v, v, v}; double o[3];
                convertColour(d.id, hdr, in, o);
                QVERIFY2(std::abs(o[0] - o[1]) < 2e-3 && std::abs(o[2] - o[1]) < 2e-3, d.id);
                QVERIFY2(o[1] >= last - 1e-9 && o[1] >= 0 && o[1] <= 1, d.id);
                last = o[1];
            }
            QVERIFY2(last > (hdr && QString(d.id) == "rec709" ? 0.74 : 0.9), qPrintable(QString("%1 %2").arg(d.id).arg(last)));
        }
        // Impossible colours keep their hue: no black hole, no red turning to magenta.
        const struct { double in[3]; int strongest, weakest; } hues[] = {{{1, 0, 0}, 0, 1}, {{0, 1, 0}, 1, 0}, {{0, 0, 1}, 2, -1}};
        for (auto &d : sourceColours()) for (auto &k : hues) for (bool hdr : {false, true}) {
            double o[3]; convertColour(d.id, hdr, k.in, o);
            for (int i = 0; i < 3; ++i) QVERIFY2(o[k.strongest] >= o[i], d.id);
            QVERIFY2(o[k.strongest] > 0.2, d.id); // blue is the darkest of the primaries
            if (k.weakest >= 0 && !hdr) QVERIFY2(o[k.weakest] < 0.3, d.id);
        }
        // White of a standard picture in HDR: 203 cd/m2, that is 75 % in HLG and 58 % in PQ (BT.2408).
        const double white[3] = {1, 1, 1}; double h[3]; convertColour("rec709", true, white, h);
        QVERIFY2(std::abs(h[1] - 0.75) < 0.003, qPrintable(QString::number(h[1])));
        QImage im(1, 1, QImage::Format_RGBA64_Premultiplied); im.setPixelColor(0, 0, QColor::fromRgbF(float(h[0]), float(h[1]), float(h[2])));
        const double pq = applyLut(im, *viewLut(View::Pq)).pixelColor(0, 0).greenF();
        QVERIFY2(std::abs(pq - 0.5807) < 0.003, qPrintable(QString::number(pq)));
    }

    void tenBitPicture()
    {
        // A dark ramp over 1024 pixels: 8 bits only have about 50 steps to draw it.
        QVERIFY(run({"-f", "lavfi", "-i", "color=black:s=1024x64:r=25:d=1,format=yuv420p10le,geq=lum='64+X/5':cb=512:cr=512,setparams=range=tv:colorspace=bt709", "-c:v", "libx265", "-x265-params", "lossless=1:log-level=error", file("ramp10.mp4")}));
        const MediaItem m = probe(file("ramp10.mp4"));
        QCOMPARE(m.depth, 10); QCOMPARE(m.colour, QString("rec709"));
        VideoDecoder d(m.path);
        QVERIFY(levels(d.frameAt(0, {1024, 64})) < 70);
        QVERIFY(levels(d.frameAt(0, {1024, 64}, true)) > 190);
        // Vivid colours come out the same in 8 and 16 bits, whatever the sampling of the chroma.
        for (const char *fmt : {"yuv420p10le", "yuv422p10le", "yuv444p12le"}) {
            QVERIFY(run({"-f", "lavfi", "-i", "testsrc2=s=1280x720:r=25:d=0.1", "-vf", QString("scale=out_color_matrix=bt709:out_range=tv,format=%1").arg(fmt), "-c:v", "ffv1", file("vivid.mkv")}));
            VideoDecoder v(file("vivid.mkv"));
            const QImage a = v.frameAt(0, {1280, 720}), b = v.frameAt(0, {1280, 720}, true), h = v.frameAt(0, {640, 360}, true);
            QCOMPARE(b.depth(), 64);
            for (int k = 0; k < 6; ++k) {
                const QColor x = a.pixelColor(106 + 213 * k, 420), y = b.pixelColor(106 + 213 * k, 420), z = h.pixelColor(53 + 106 * k, 210);
                QVERIFY2(std::abs(x.red() - y.red()) + std::abs(x.green() - y.green()) + std::abs(x.blue() - y.blue()) < 7, qPrintable(QString("%1 %2: %3 %4").arg(fmt).arg(k).arg(x.name(), y.name())));
                QVERIFY2(std::abs(x.red() - z.red()) + std::abs(x.green() - z.green()) + std::abs(x.blue() - z.blue()) < 7, qPrintable(QString("%1 %2: %3 %4").arg(fmt).arg(k).arg(x.name(), z.name())));
            }
        }
        qputenv("OMC_VULKAN_SOFTWARE", "1");
        Project p = Project::createDefault(); p.width = 1024; p.height = 64; p.media.push_back(m);
        const auto ids = edit::addMedia(p, m.id, 0);
        p.findClip(ids[0])->grade.exposure = 1;
        QImage pictures[2];
        for (int gpu = 0; gpu < 2; ++gpu) {
            auto c = gpu ? Compositor::createVulkan() : Compositor::createCpu();
            if (!c) break;
            FrameRenderer r(std::move(c));
            r.setDeep(true);
            pictures[gpu] = r.compose({1024, 64}, r.gather(p, 0, {1024, 64}), {true, nullptr});
            QCOMPARE(pictures[gpu].depth(), 64);
            QVERIFY2(levels(pictures[gpu]) > 190, qPrintable(QString::number(levels(pictures[gpu]))));
        }
        if (!pictures[1].isNull()) for (int x = 0; x < 1024; ++x) QVERIFY(std::abs(pictures[0].pixelColor(x, 30).greenF() - pictures[1].pixelColor(x, 30).greenF()) < 0.002);
    }

    void deepVulkanMatchesCpu()
    {
        qputenv("OMC_VULKAN_SOFTWARE", "1");
        auto gpu = Compositor::createVulkan(), cpu = Compositor::createCpu();
        if (!gpu) QSKIP("no Vulkan driver");
        std::vector<Item> l(3);
        l[0].a.image = sample(false).convertToFormat(QImage::Format_RGBA64_Premultiplied); l[0].a.input = inputLut("slog3cine", true); // 16 bits, camera colours
        l[1].a.image = sample(true); l[1].a.toOutput = QTransform::fromTranslate(100, 60);                                             // 8 bits over it
        Clip c; c.grade.denoise = 0.5; c.grade.contrast = 0.3; c.mask = {MaskShape::Ellipse, .5, .5, .6, .7, 25, .3, false, false, {}};
        l[1].a.params = effectParams(c, {320, 180}, 0, 0);
        l[0].a.params = effectParams(Project(), Clip(), {320, 180}, 0, 0, true);
        l[2].a.image = sample(false); l[2].b.image = sample(true); l[2].transition = findTransition("dissolve")->shader; l[2].progress = 0.5f; l[2].a.opacity = l[2].b.opacity = 0.4f;
        for (const Finish &f : {Finish{true, nullptr}, Finish{false, viewLut(View::Sdr)}, Finish{true, viewLut(View::Pq)}}) {
            const QImage g = gpu->compose({320, 180}, l, f), h = cpu->compose({320, 180}, l, f);
            QCOMPARE(g.depth(), f.deep ? 64 : 32); QCOMPARE(h.depth(), g.depth());
            double sum = 0;
            for (int y = 0; y < 180; ++y) for (int x = 0; x < 320; ++x) { const QColor a = g.pixelColor(x, y), b = h.pixelColor(x, y); sum += std::abs(a.redF() - b.redF()) + std::abs(a.greenF() - b.greenF()) + std::abs(a.blueF() - b.blueF()); }
            QVERIFY2(sum / (320 * 180 * 3) < 0.004, qPrintable(QString::number(sum / (320 * 180 * 3))));
        }
        const QImage nothing = gpu->compose({16, 16}, {}, {false, viewLut(View::Sdr)});
        QVERIFY(qGray(nothing.pixel(5, 5)) == 0); QCOMPARE(qAlpha(nothing.pixel(5, 5)), 255);
    }

    void tenBitAndHdrExport_data()
    {
        QTest::addColumn<QString>("encoder"); QTest::addColumn<QString>("name"); QTest::addColumn<QString>("range"); QTest::addColumn<QString>("format"); QTest::addColumn<QString>("transfer"); QTest::addColumn<double>("grey");
        // grey: luma expected for a 50 % grey, by the published formulas (BT.709, BT.2100, BT.2408).
        QTest::newRow("h265 sdr") << "libx265" << "t.mp4" << "sdr" << "yuv420p10le" << "bt709" << 0.5;
        QTest::newRow("h265 hlg") << "libx265" << "h.mp4" << "hlg" << "yuv420p10le" << "arib-std-b67" << 0.0;
        QTest::newRow("h265 pq") << "libx265" << "p.mp4" << "pq" << "yuv420p10le" << "smpte2084" << 0.0;
        QTest::newRow("av1 pq") << "libsvtav1" << "a.mkv" << "pq" << "yuv420p10le" << "smpte2084" << 0.0;
        QTest::newRow("prores") << "prores_hq" << "r.mov" << "sdr" << "yuv422p10le" << "bt709" << 0.5;
        QTest::newRow("prores 4444 hlg") << "prores_4444" << "q.mov" << "hlg" << "yuva444p1" << "arib-std-b67" << 0.0;
        QTest::newRow("dnxhr") << "dnxhr_hqx" << "d.mov" << "sdr" << "yuv422p10le" << "bt709" << 0.5;
        QTest::newRow("h264 from hdr") << "libx264" << "s.mp4" << "hlg" << "yuv420p" << "bt709" << 0.5;
    }
    void tenBitAndHdrExport()
    {
        QFETCH(QString, encoder); QFETCH(QString, name); QFETCH(QString, range); QFETCH(QString, format); QFETCH(QString, transfer); QFETCH(double, grey);
        QImage g(64, 64, QImage::Format_RGB32); g.fill(QColor(128, 128, 128)); QVERIFY(g.save(file("grey.png")));
        Project p = Project::createDefault(); p.width = 320; p.height = 192; p.hdr = grey == 0.0 || encoder == "libx264";
        p.media.push_back(probe(file("grey.png")));
        const auto ids = edit::addMedia(p, p.media[0].id, 0);
        p.findClip(ids[0])->length = 10; p.findClip(ids[0])->scale = 4;
        ExportSettings s; s.path = m_dir.filePath(name); s.encoder = encoder; s.width = 320; s.height = 192; s.depth = 10; s.range = range; s.quality = 14;
        Exporter x; QString e;
        QVERIFY2(x.run(p, s, &e), qPrintable(e));
        const QString info = tool("ffmpeg", {"-hide_banner", "-i", s.path});
        QVERIFY2(info.contains(format) && info.contains(transfer), qPrintable(info));
        if (range == "pq") QVERIFY2(info.contains("Mastering") || tool("ffmpeg", {"-hide_banner", "-i", s.path, "-frames:v", "1", "-vf", "showinfo", "-f", "null", "-"}).contains("astering"), qPrintable(info));
        // Read back by FFmpeg alone: the luma of the picture.
        QVERIFY(run({"-i", s.path, "-frames:v", "1", "-f", "rawvideo", "-pix_fmt", "gray16le", file("raw")}));
        QFile f(file("raw")); QVERIFY(f.open(QIODevice::ReadOnly));
        const QByteArray b = f.readAll(); QCOMPARE(b.size(), 320 * 192 * 2);
        const double y = reinterpret_cast<const quint16 *>(b.constData())[320 * 96 + 160] / 65535.0;
        // SDR grey of 50.2 %: 0.1912 of the light, 38.8 cd/m2 when white is 203.
        const double nits = 203 * std::pow(128 / 255.0, 2.4), sceneLight = std::pow(nits / 1000, 1 / 1.2), m = std::pow(nits / 10000, 0.1593017578125);
        const double hlg = std::sqrt(3 * sceneLight) <= 0.5 ? std::sqrt(3 * sceneLight) : 0.17883277 * std::log(12 * sceneLight - 0.28466892) + 0.55991073, pq = std::pow((0.8359375 + 18.8515625 * m) / (1 + 18.6875 * m), 78.84375);
        const double signal = grey > 0 ? 128 / 255.0 : range == "pq" ? pq : hlg;
        const double want = y > 0 ? (16 + 219 * signal) / 256 : 0, full = signal; // gray16 keeps or expands the range, depending on the version
        QVERIFY2(std::min(std::abs(y - want), std::abs(y - full)) < 0.008, qPrintable(QString("%1, expected %2 (or %3)").arg(y).arg(want).arg(full)));
    }

    void vividColoursSurviveExport()
    {
        QVERIFY(run({"-f", "lavfi", "-i", "testsrc2=s=1280x720:r=25:d=0.2", "-vf", "scale=out_color_matrix=bt709:out_range=tv,format=yuv422p10le", "-c:v", "ffv1", file("bars.mkv")}));
        const MediaItem m = probe(file("bars.mkv"));
        const QImage ref = VideoDecoder(m.path).frameAt(0, {1280, 720});
        for (const QString &enc : {QString("prores_hq"), QString("libx265"), QString("libx264")}) for (bool hdr : {false, true}) {
            Project p = Project::createDefault(); p.width = 1280; p.height = 720; p.hdr = hdr; p.media.push_back(m); edit::addMedia(p, m.id, 0);
            ExportSettings s; s.path = file("bars.mov"); s.encoder = enc; s.width = 1280; s.height = 720; s.depth = 10; s.range = "hlg"; s.quality = 12;
            Exporter x; QString e; QVERIFY2(x.run(p, s, &e), qPrintable(e));
            const MediaItem back = probe(s.path);
            QCOMPARE(back.colour, QString(hdr && enc != "libx264" ? "hlg" : "rec709"));
            QImage im = VideoDecoder(s.path).frameAt(0, {1280, 720}, true);
            if (const auto t = inputLut(back.colour, false)) im = applyLut(im, *t);
            for (int k = 0; k < 6; ++k) {
                const QColor a = ref.pixelColor(106 + 213 * k, 420), b = im.pixelColor(106 + 213 * k, 420);
                const int limit = hdr ? 32 : 5; // there and back: HDR rolls the highlights off, on purpose
                QVERIFY2(std::abs(a.red() - b.red()) <= limit && std::abs(a.green() - b.green()) <= limit && std::abs(a.blue() - b.blue()) <= limit, qPrintable(QString("%1 hdr %2 bar %3: %4 became %5").arg(enc).arg(hdr).arg(k).arg(a.name(), b.name())));
            }
        }
    }

    void pictureSequences()
    {
        // Light above white must survive: the right half is 4 times brighter than paper.
        QDir(m_dir.path()).mkdir("render 100%");
        const QString dir = m_dir.filePath("render 100%/");
        QVERIFY(run({"-f", "lavfi", "-i", "color=black:s=64x48:r=25:d=0.4,format=gbrpf32le,geq=r='if(gt(X,31),4,0.18)':g='if(gt(X,31),4,0.18)':b='N/10'", "-start_number", "8", QString(dir).replace('%', "%%") + "shot.%04d.exr"}));
        int n = 0;
        QCOMPARE(sequenceStart(dir + "shot.0011.exr", &n), dir + "shot.0008.exr"); QCOMPARE(n, 10);
        MediaItem m; QString e;
        QVERIFY2(probeSequence(dir + "shot.0012.exr", {24, 1}, m, &e), qPrintable(e));
        QCOMPARE(QSize(m.width, m.height), QSize(64, 48)); QCOMPARE(m.colour, QString("linear")); QVERIFY(std::abs(m.duration - 10 / 24.0) < 1e-6); QVERIFY(m.sequence);
        Project p = Project::createDefault(); p.width = 64; p.height = 48; p.fps = {24, 1}; p.media.push_back(m);
        const auto ids = edit::addMedia(p, m.id, 0);
        QCOMPARE(p.duration(), int64_t(10));
        FrameRenderer r(Compositor::createCpu());
        double last = -1;
        for (int64_t i = 0; i < 10; ++i) { // each picture at its own place, blue goes up
            const QImage im = r.render(p, i, {64, 48});
            QVERIFY2(std::abs(im.pixelColor(10, 20).red() - 0.409 * 255) < 6, qPrintable(im.pixelColor(10, 20).name())); // middle grey
            QVERIFY(im.pixelColor(50, 20).red() > 235);
            QVERIFY2(im.pixelColor(10, 20).blue() > last || i > 8, qPrintable(QString("%1: %2 after %3").arg(i).arg(im.pixelColor(10, 20).blue()).arg(last)));
            last = im.pixelColor(10, 20).blue();
        }
        p.findClip(ids[0])->grade.exposure = 0;
        // Alone, it is a still.
        const MediaItem one = probe(dir + "shot.0010.exr");
        QCOMPARE(int(one.kind), int(MediaKind::Image)); QCOMPARE(QSize(one.width, one.height), QSize(64, 48)); QCOMPARE(one.colour, QString("linear"));
        QVERIFY(!loadStill(one.path, 4096).isNull());
        QVERIFY(sequenceStart(file("grey.png")).isEmpty());
        // The project remembers it.
        Project q; QVERIFY2(Project::fromJson(p.toJson(), q, &e), qPrintable(e)); QCOMPARE(q, p);
    }

    void masks()
    {
        Clip c; c.length = 100; c.grade.exposure = -6; c.mask = {MaskShape::Rectangle, .25, .5, .3, .4, 0, 0, false, true, {}};
        auto draw = [&] {
            std::vector<Item> l(1); l[0].a.image = QImage(320, 180, QImage::Format_RGBA8888_Premultiplied); l[0].a.image.fill(QColor(200, 200, 200));
            l[0].a.params = effectParams(c, {320, 180}, 0, 0);
            return Compositor::createCpu()->compose({320, 180}, l);
        };
        QImage i = draw();
        QVERIFY(i.pixelColor(80, 90).red() < 60); QCOMPARE(i.pixelColor(200, 90).red(), 200); QCOMPARE(i.pixelColor(80, 40).red(), 200);
        c.mask.invert = true; i = draw(); QCOMPARE(i.pixelColor(80, 90).red(), 200); QVERIFY(i.pixelColor(200, 90).red() < 60);
        c.mask.invert = false; c.mask.colourOnly = false; c.grade = {}; i = draw(); QCOMPARE(i.pixelColor(80, 90).red(), 200); QCOMPARE(i.pixelColor(200, 90).red(), 0);
        c.mask.shape = MaskShape::Ellipse; i = draw(); QCOMPARE(i.pixelColor(80, 90).red(), 200); QCOMPARE(i.pixelColor(35, 57).red(), 0); // the corner of the box is out
        // Follows an object: same place on it, and back again for the mouse.
        auto m = std::make_shared<Motion>(); m->fps = 25; for (int k = 0; k < 100; ++k) m->points.push_back({.2 + k * .005, .5, .1 + k * .001, .1 + k * .001, 0});
        c.trackers.push_back({"t", "face", m}); c.mask.followId = "t"; c.mask.x = .25;
        Project p; const Mask at = maskAt(p, c, 50);
        QVERIFY(std::abs(at.x - (.45 + .05 * 1.5)) < 1e-6); QVERIFY(std::abs(at.w - .45) < 1e-6);
        const Mask back = maskFromFrame(p, c, 50, at); QVERIFY(std::abs(back.x - .25) < 1e-9 && std::abs(back.w - .3) < 1e-9);
    }

    void noiseReduction()
    {
        QImage im(320, 180, QImage::Format_RGBA8888_Premultiplied);
        std::srand(1);
        for (int y = 0; y < 180; ++y) for (int x = 0; x < 320; ++x) { auto n = [] { return std::rand() % 31 - 15; }; const int v = x < 160 ? 80 : 180; im.setPixelColor(x, y, QColor(v + n(), v + n(), v + n())); }
        auto spread = [](const QImage &i) { double a = 0, b = 0; int n = 0; for (int y = 20; y < 160; ++y) for (int x = 20; x < 140; ++x, ++n) { const double v = i.pixelColor(x, y).green(); a += v; b += v * v; } a /= n; return std::sqrt(b / n - a * a); };
        Clip c; c.grade.denoise = 0.6;
        std::vector<Item> l(1); l[0].a.image = im; l[0].a.params = effectParams(c, {320, 180}, 0, 0);
        const QImage o = Compositor::createCpu()->compose({320, 180}, l);
        QVERIFY2(spread(o) < spread(im) * 0.3, qPrintable(QString("%1 -> %2").arg(spread(im)).arg(spread(o))));
        double left = 0, right = 0; for (int y = 40; y < 140; ++y) { left += o.pixelColor(157, y).green(); right += o.pixelColor(162, y).green(); }
        QVERIFY2(right - left > 9000, qPrintable(QString::number(right - left))); // the edge is still sharp: 90 of the 100 levels within 5 pixels
    }

    void subtitles()
    {
        const auto a = parseSubtitles("\xEF\xBB\xBF" "1\r\n00:00:01,000 --> 00:00:02,500\r\n<i>Bonjour</i> \xC3\xA0 tous\r\n2\u00e9\r\n\r\n3\r\n00:01:00,040 --> 00:01:03,000 X1:1\r\n{\\an8}Tom &amp; L\xC3\xA9o\r\n");
        QCOMPARE(a.size(), size_t(2)); QCOMPARE(a[0].from, 1.0); QCOMPARE(a[0].to, 2.5); QVERIFY(a[0].text.startsWith(QString::fromUtf8("Bonjour \xC3\xA0 tous"))); QCOMPARE(a[1].text, QString::fromUtf8("Tom & L\xC3\xA9o"));
        const auto v = parseSubtitles("WEBVTT\n\nNOTE x\n\nid\n00:01.200 --> 00:02.000 align:start\nHello\n00:03.000 --> 00:04.000\nWorld");
        QCOMPARE(v.size(), size_t(2)); QCOMPARE(v[0].from, 1.2); QCOMPARE(v[0].text, QString("Hello"));
        QCOMPARE(parseSubtitles("1\n00:00:01,000 --> 00:00:02,000\nd\xE9j\xE0\n")[0].text, QString::fromUtf8("d\xC3\xA9j\xC3\xA0")); // old Windows file
        QVERIFY(parseSubtitles("nothing").empty()); QCOMPARE(parseSubtitles(toSrt(a)), a);
        Project p = Project::createDefault(); p.media.push_back(probe(file("count.mp4"))); edit::addMedia(p, p.media[0].id, 0);
        p.width = 320; p.height = 180;
        QCOMPARE(addSubtitles(p, {{1, 2, "Hello"}, {1.9, 3, "World"}}, "Subtitles").size(), 2); // overlapping ones are put one after the other
        checkSane(p);
        const auto back = subtitlesOf(p); QCOMPARE(back.size(), size_t(2)); QCOMPARE(back[0].from, 1.0); QCOMPARE(back[1].from, 2.0); QCOMPARE(back[1].to, 3.0);
        Project q; QString e; QVERIFY(Project::fromJson(p.toJson(), q, &e)); QCOMPARE(subtitlesOf(q).size(), size_t(2));
        // Burnt in, or beside the movie. The part exported starts at zero.
        for (bool apart : {false, true}) {
            ExportSettings s; s.path = file(apart ? "apart.mp4" : "burnt.mp4"); s.width = 320; s.height = 180; s.subtitleFile = apart; s.from = 12; s.to = 75;
            Exporter x; QVERIFY2(x.run(p, s, &e), qPrintable(e));
            const QImage im = VideoDecoder(s.path).frameAt(1.0, {320, 180});
            int white = 0; for (int y = 140; y < 178; ++y) for (int k = 0; k < 320; ++k) white += im.pixelColor(k, y).green() > 200;
            QVERIFY2(apart ? white == 0 : white > 15, qPrintable(QString::number(white)));
        }
        QFile f(file("apart.srt")); QVERIFY(f.open(QIODevice::ReadOnly)); const auto w = parseSubtitles(f.readAll());
        QCOMPARE(w.size(), size_t(2)); QVERIFY(std::abs(w[0].from - 0.52) < 0.002); QVERIFY(!QFileInfo::exists(file("burnt.srt")));
    }

    void gpuDecodingFallsBack()
    {
        setGpuDecoding(true); // no usable card on the test machines: same pictures, from the processor
        VideoDecoder d(file("count.mp4"));
        setGpuDecoding(false);
        VideoDecoder ref(file("count.mp4"));
        QVERIFY(d.valid());
        for (double t : {0.0, 2.0, 0.4}) QCOMPARE(qGray(d.frameAt(t, {320, 180}).pixel(9, 9)), qGray(ref.frameAt(t, {320, 180}).pixel(9, 9)));
    }
    // ---------------------------------------------------------------- multicam (0.5.1)

    // A made-up conversation: syllables of random length, pitch and level, with pauses.
    static std::vector<double> speech(double seconds, unsigned seed)
    {
        const int rate = 48000;
        std::vector<double> v(size_t(seconds * rate));
        std::mt19937 g(seed); std::uniform_real_distribution<double> u(0, 1);
        for (double t = 0.2; t < seconds - 0.4;) {
            const double len = 0.06 + 0.2 * u(g), f = 90 + 160 * u(g), a = 0.1 + 0.4 * u(g), hiss = u(g);
            const size_t from = size_t(t * rate), n = size_t(len * rate);
            for (size_t i = 0; i < n && from + i < v.size(); ++i) {
                const double x = double(i) / rate, env = std::sin(M_PI * double(i) / double(n));
                double s = 0; for (int h = 1; h < 12; ++h) s += std::sin(2 * M_PI * f * h * x) / h;
                v[from + i] += a * env * (s * 0.5 + hiss * (u(g) - 0.5));
            }
            t += len + (u(g) < 0.15 ? 0.3 + u(g) : 0.02 + 0.08 * u(g));
        }
        return v;
    }
    // The same moment heard by another microphone: part of it, level, noise, echo, tone.
    void record(const std::vector<double> &v, const QString &path, double from, double to, double level, double noise, double echo, double tone, unsigned seed)
    {
        std::mt19937 g(seed); std::normal_distribution<double> n(0, noise);
        const size_t a = size_t(std::llround(from * 48000)), b = std::min(v.size(), size_t(std::llround(to * 48000)));
        QByteArray raw; raw.resize(qsizetype(b - a) * 2);
        auto *o = reinterpret_cast<qint16 *>(raw.data());
        double low = 0;
        const size_t d = size_t(0.043 * 48000);
        for (size_t i = a; i < b; ++i) { const double x = v[i] + (i > d ? echo * v[i - d] : 0) + n(g); low += (x - low) * tone; o[i - a] = qint16(std::clamp(low * level, -1.0, 1.0) * 32000); }
        QFile f(file("raw.pcm")); QVERIFY(f.open(QIODevice::WriteOnly)); f.write(raw); f.close();
        QVERIFY(run({"-f", "s16le", "-ar", "48000", "-ac", "1", "-i", file("raw.pcm"), "-f", "lavfi", "-i", QString("color=c=0x%1:s=160x90:r=25").arg(seed * 0x305070 % 0xffffff, 6, 16, QChar('0')), "-t", QString::number(double(b - a) / 48000), "-pix_fmt", "yuv420p", path}));
    }

    void syncBySound()
    {
        const auto v = speech(70, 1);
        record(v, file("camA.mkv"), 0, 60, 0.9, 0.002, 0, 1, 1);
        record(v, file("camB.mkv"), 7.2345, 52, 0.15, 0.02, 0.5, 0.25, 2);  // far away, dull, noisy, with echo
        record(v, file("camC.mkv"), 0, 25, 0.8, 0.03, 0.3, 0.6, 3);
        record(speech(40, 99), file("other.mkv"), 0, 40, 0.9, 0.002, 0, 1, 4);
        const auto a = soundPrint(file("camA.mkv")), b = soundPrint(file("camB.mkv")), c = soundPrint(file("camC.mkv")), x = soundPrint(file("other.mkv"));
        QVERIFY(!a.empty() && !b.empty());
        auto check = [&](const SoundPrint &p, const SoundPrint &q, const char *f, const char *g, double want) {
            SyncResult r = align(p, q);
            QVERIFY2(r.found && std::abs(r.offset - want) < 0.011, qPrintable(QString("%1 %2: %3 (%4)").arg(f, g).arg(r.offset).arg(r.confidence)));
            r = refine(file(f), file(g), r);
            QVERIFY2(std::abs(r.offset - want) < 0.002, qPrintable(QString("%1 %2: %3 refined").arg(f, g).arg(r.offset)));
        };
        check(a, b, "camA.mkv", "camB.mkv", 7.2345);
        check(b, a, "camB.mkv", "camA.mkv", -7.2345);
        check(b, c, "camB.mkv", "camC.mkv", -7.2345);
        const SyncResult no = align(a, x);
        QVERIFY2(!no.found, qPrintable(QString("%1").arg(no.confidence)));
        QVERIFY(!align(a, SoundPrint()).found);
    }

    void multicamEditing()
    {
        Project p = Project::createDefault();
        for (const char *f : {"camA.mkv", "camB.mkv", "camC.mkv"}) p.media.push_back(probe(file(f)));
        const QString A = p.media[0].id, B = p.media[1].id, C = p.media[2].id;
        const QString cam = edit::addMulticam(p, "Interview", {{A, 0}, {B, 7.2345}, {C, 0.013}});
        QVERIFY(!cam.isEmpty());
        auto ids = edit::addMedia(p, cam, 50);
        QCOMPARE(ids.size(), 2);
        auto video = [&]() -> const Track & { return p.tracks[1]; };
        QCOMPARE(video().clips.size(), size_t(1)); QCOMPARE(video().clips[0].length, int64_t(1500)); QCOMPARE(video().clips[0].start, int64_t(50));
        const Clip sound = p.tracks[2].clips[0];
        // What each frame shows, in time of the shared moment. Must never change, whatever the angles.
        auto moment = [&](int64_t f) { for (auto &c : video().clips) if (c.start <= f && c.end() > f) return p.toSeconds(c.in + f - c.start) + p.findMulticam(cam)->find(c.mediaId)->offset; return -1.0; };
        auto shown = [&](int64_t f) { for (auto &c : video().clips) if (c.start <= f && c.end() > f) return c.mediaId; return QString(); };
        std::vector<double> want; for (int64_t f = 50; f < 1550; ++f) want.push_back(moment(f));
        auto same = [&]() -> QString {
            checkSane(p);
            for (int64_t f = 50; f < 1550; ++f) if (std::abs(moment(f) - want[size_t(f - 50)]) > 0.0201) return QString("frame %1: %2 instead of %3").arg(f).arg(moment(f)).arg(want[size_t(f - 50)]);
            return {};
        };
        // B did not film the beginning.
        QVERIFY(!edit::angleAvailable(p, video().clips[0], *p.findMulticam(cam)->find(B), 60));
        QVERIFY(!edit::setAngle(p, ids[0], B, 60));
        p.findClip(ids[0])->grade.exposure = 1; // look of camera A
        QVERIFY(edit::setAngle(p, ids[0], B, 400));
        QCOMPARE(shown(399), A); QCOMPARE(shown(400), B); QCOMPARE(shown(1300), B); QCOMPARE(shown(1549), A); // B stops at 52 s, A takes over
        QCOMPARE(same(), QString());
        const Clip *b = edit::multicamAt(p, 500); QVERIFY(b && b->mediaId == B); QCOMPARE(b->grade.exposure, 0.0);
        QVERIFY(edit::setAngle(p, b->id, C, 600)); QCOMPARE(shown(600), C); QCOMPARE(shown(674), C); QCOMPARE(shown(690), B); // C stopped at 25 s
        QCOMPARE(same(), QString());
        QCOMPARE(p.tracks[2].clips.size(), size_t(1)); QCOMPARE(p.tracks[2].clips[0], sound); // the sound was never cut
        // Going round a hundred times does not drift.
        for (int i = 0; i < 100; ++i) for (const QString &m : {A, C, B}) edit::setAngle(p, edit::multicamAt(p, 450)->id, m, 450);
        QCOMPARE(same(), QString());
        // Back to the same camera: one piece again, with its look.
        for (const Clip *c = edit::multicamAt(p, 399); ;) { bool changed = false; for (auto &k : std::vector<Clip>(video().clips)) if (k.mediaId != A) { changed = edit::setAngle(p, k.id, A, k.start); break; } if (!changed) break; Q_UNUSED(c); }
        QCOMPARE(video().clips.size(), size_t(1)); QCOMPARE(video().clips[0].grade.exposure, 1.0); QCOMPARE(same(), QString());
        // Moving a cut between two angles leaves no hole; the outer edges still trim the sound.
        QVERIFY(edit::setAngle(p, video().clips[0].id, B, 400));
        const QString bid = edit::multicamAt(p, 400)->id;
        edit::trim(p, bid, edit::Edge::Left, 350); QCOMPARE(shown(349), A); QCOMPARE(shown(350), B); QCOMPARE(same(), QString());
        edit::trim(p, bid, edit::Edge::Left, 10); QCOMPARE(edit::multicamAt(p, 300)->mediaId, B); QCOMPARE(p.findClip(bid)->in, int64_t(0)); // no further than where B begins
        QCOMPARE(p.tracks[2].clips[0], sound);
        edit::trim(p, video().clips[0].id, edit::Edge::Left, 80); QCOMPARE(p.tracks[2].clips[0].start, int64_t(80)); QCOMPARE(video().clips[0].start, int64_t(80));
        // A real cut separates the two halves, picture and sound.
        QVERIFY(edit::split(p, {bid}, 700));
        const Clip *left = edit::multicamAt(p, 690), *right = edit::multicamAt(p, 700);
        QVERIFY(left->linkId != right->linkId);
        for (auto &t : p.tracks) for (auto &c : t.clips) QCOMPARE(c.linkId, c.start >= 700 ? right->linkId : left->linkId);
        {   // One piece alone: its picture goes, the sound stays.
            Project q = p; const Clip r = *right;
            edit::remove(q, {r.id}, false); checkSane(q);
            QCOMPARE(q.duration(), int64_t(1550)); QVERIFY(!edit::multicamAt(q, 700)); QCOMPARE(q.tracks[2].clips.size(), size_t(2));
            // With the gap closed: this moment goes, picture and sound together, and the rest stays in time.
            q = p; edit::remove(q, {r.id}, true); checkSane(q);
            QCOMPARE(q.duration(), int64_t(1550) - r.length); QCOMPARE(q.tracks[1].clips.back().end(), q.tracks[2].clips.back().end());
            const Clip &v = q.tracks[1].clips.back(), &s = q.tracks[2].clips.back();
            const auto *m = q.findMulticam(cam);
            QVERIFY(std::abs(q.toSeconds(v.in + 5 - v.start) + m->find(v.mediaId)->offset - q.toSeconds(s.in + 5 - s.start) - m->find(s.mediaId)->offset) < 0.0201);
        }
        QStringList half; for (auto &t : p.tracks) for (auto &c : t.clips) if (c.start >= 700) half << c.id;
        edit::remove(p, half, false); QCOMPARE(p.duration(), int64_t(700)); checkSane(p);
        // Another sound, looks shared, saved and read again, removal.
        const double before = p.toSeconds(p.tracks[2].clips[0].in) + p.findMulticam(cam)->find(A)->offset, at = p.toSeconds(p.tracks[2].clips[0].start);
        edit::setMulticamSound(p, bid, B);
        const Clip &s = p.tracks[2].clips[0]; QCOMPARE(s.mediaId, B);
        QVERIFY(std::abs(p.toSeconds(s.in) + p.findMulticam(cam)->find(B)->offset - p.toSeconds(s.start) - (before - at)) < 0.0201);
        Project q; QString e; QVERIFY2(Project::fromJson(p.toJson(), q, &e), qPrintable(e)); QCOMPARE(q, p);
        edit::removeMedia(p, {B}); QCOMPARE(p.multicams[0].angles.size(), size_t(2)); checkSane(p);
        edit::removeMedia(p, {cam}); QVERIFY(p.multicams.empty()); QCOMPARE(p.duration(), int64_t(0));
    }
    void freeMasks()
    {
        // An L: concave, so that the hollow corner must stay outside.
        Clip c; c.length = 100; c.grade.exposure = -6;
        c.mask.shape = MaskShape::Free; c.mask.x = .5; c.mask.y = .5; c.mask.w = .5; c.mask.h = .8; c.mask.feather = 0; c.mask.curved = false;
        c.mask.points = {{-1, -1}, {0, -1}, {0, 0}, {1, 0}, {1, 1}, {-1, 1}};
        qputenv("OMC_VULKAN_SOFTWARE", "1");
        for (int pass = 0; pass < 3; ++pass) {
            std::vector<Item> l(1); l[0].a.image = QImage(320, 180, QImage::Format_RGBA8888_Premultiplied); l[0].a.image.fill(QColor(200, 200, 200));
            l[0].a.params = effectParams(c, {320, 180}, 0, 0);
            const QImage i = Compositor::createCpu()->compose({320, 180}, l);
            auto dark = [&](int x, int y) { return i.pixelColor(x, y).red() < 60; };
            if (pass == 0) { QVERIFY(dark(100, 40)); QVERIFY(dark(100, 140)); QVERIFY(dark(220, 140)); QVERIFY(!dark(220, 40)); QVERIFY(!dark(60, 90)); QVERIFY(!dark(300, 90)); }
            if (auto gpu = Compositor::createVulkan()) QVERIFY2(difference(gpu->compose({320, 180}, l), i) < 1.0, qPrintable(QString::number(pass)));
            if (pass == 0) { c.mask.curved = true; c.mask.feather = .3; }
            else { c.mask.rotation = 40; c.mask.invert = true; c.mask.colourOnly = false; }
        }
        QCOMPARE(c.mask.outline().size(), size_t(60));
        for (size_t k = 0; k < 6; ++k) QCOMPARE(c.mask.outline()[k * 10], c.mask.points[k]); // the curve goes through every point
        Project p = Project::createDefault(), q; edit::addTitle(p, "x", 0, 10); p.tracks[0].clips.empty() ? p.tracks[1].clips[0].mask = c.mask : p.tracks[0].clips[0].mask = c.mask;
        QString e; QVERIFY(Project::fromJson(p.toJson(), q, &e)); QCOMPARE(q, p);
    }

    // ---- compositing
    Project coloured(const std::vector<QColor> &c) // one picture of a plain colour per track, the first one below
    {
        Project p = Project::createDefault(); p.width = 160; p.height = 90;
        for (size_t i = 0; i < c.size(); ++i) {
            QImage im(160, 90, QImage::Format_RGBA8888); im.fill(c[i]);
            const QString f = file(qPrintable("k" + c[i].name(QColor::HexArgb).mid(1) + ".png")); im.save(f);
            p.media.push_back(probe(f)); edit::addMedia(p, p.media.back().id, 0, int(i));
        }
        return p;
    }
    static Project again(const Project &p) { Project q; if (!Project::fromJson(p.toJson(), q, nullptr)) qFatal("project"); return q; }
    static Clip &onTrack(Project &p, int nth) { for (size_t t = 0; t < p.tracks.size(); ++t) if (p.tracks[t].video && edit::nthOfTrack(p, int(t)) == nth && !p.tracks[t].clips.empty()) return p.tracks[t].clips[0]; qFatal("no clip"); }
    static int apart(const QImage &a, const QImage &b) { int d = a.size() == b.size() ? 0 : 999; for (int y = 0; d < 999 && y < a.height(); ++y) for (int x = 0; x < a.width(); ++x) { const QColor u = a.pixelColor(x, y), v = b.pixelColor(x, y); d = std::max({d, std::abs(u.red() - v.red()), std::abs(u.green() - v.green()), std::abs(u.blue() - v.blue()), std::abs(u.alpha() - v.alpha())}); } return d; }

    void blendModes()
    {
        const QColor below(200, 90, 40), above(80, 160, 230);
        Project p = coloured({below, above});
        FrameRenderer cpu(Compositor::createCpu());
        auto vk = Compositor::createVulkan(); std::unique_ptr<FrameRenderer> gpu; if (vk) gpu = std::make_unique<FrameRenderer>(std::move(vk));
        auto want = [&](Blend m, auto f) {
            onTrack(p, 1).blend = m; const QColor g = cpu.render(p, 5, {160, 90}).pixelColor(80, 45);
            const double b[3] = {below.redF(), below.greenF(), below.blueF()}, s[3] = {above.redF(), above.greenF(), above.blueF()}; const int k[3] = {g.red(), g.green(), g.blue()};
            for (int i = 0; i < 3; ++i) QVERIFY2(std::abs(std::clamp(f(b[i], s[i]), 0.0, 1.0) * 255 - k[i]) < 1.6, qPrintable(QString("%1 %2").arg(int(m)).arg(k[i])));
        };
        want(Blend::Multiply, [](double b, double s) { return b * s; }); want(Blend::Screen, [](double b, double s) { return b + s - b * s; });
        want(Blend::Add, [](double b, double s) { return b + s; }); want(Blend::Difference, [](double b, double s) { return std::abs(b - s); });
        want(Blend::Overlay, [](double b, double s) { return b < .5 ? 2 * b * s : 1 - 2 * (1 - b) * (1 - s); }); want(Blend::ColourDodge, [](double b, double s) { return b / (1 - s); });
        want(Blend::Subtract, [](double b, double s) { return b - s; }); want(Blend::Lighten, [](double b, double s) { return std::max(b, s); });
        // Luminosity: the colour of what is below, the light of the clip.
        onTrack(p, 1).blend = Blend::Luminosity; { const QColor g = cpu.render(p, 5, {160, 90}).pixelColor(80, 45); auto l = [](QColor c) { return c.red() * .3 + c.green() * .59 + c.blue() * .11; }; QVERIFY(std::abs(l(g) - l(above)) < 2.5); QVERIFY(g.red() > g.blue()); }
        // Every mode: same on the card, in 16 bits, half transparent, on nothing, turned, in a transition.
        for (auto &b : blendDefs()) {
            Clip &c = onTrack(p, 1); c.blend = b.mode; c.opacity = .6; c.scale = .7; c.rotation = 20;
            for (const bool alone : {false, true}) {
                Project q = p; if (alone) onTrack(q, 0).scale = .4; // the clip goes over an empty part
                const QImage a = cpu.render(q, 5, {160, 90}), d = cpu.compose({160, 90}, cpu.gather(q, 5, {160, 90}), {true, nullptr});
                QImage flat(160, 90, QImage::Format_RGBA64_Premultiplied); flat.fill(Qt::black); { QPainter k(&flat); k.drawImage(0, 0, d); }
                QVERIFY2(apart(a, flat) <= 2, b.id); QCOMPARE(a.pixelColor(0, 0).alpha(), 255);
                if (gpu && b.mode != Blend::Normal) QVERIFY2(apart(a, gpu->render(q, 5, {160, 90})) <= 2, b.id);
            }
            QCOMPARE(again(p), p);
        }
        Project t = p; Clip &c = onTrack(t, 1); c.opacity = 1; c.scale = 1; c.rotation = 0; c.blend = Blend::Multiply; c.in_ = {"dissolve", 20};
        QVERIFY(cpu.render(t, 1, {160, 90}).pixelColor(80, 45).red() > cpu.render(t, 30, {160, 90}).pixelColor(80, 45).red() + 60); // comes in, already multiplied
    }

    void mattes()
    {
        Project p = coloured({QColor(20, 40, 200), QColor(250, 200, 30)});
        QImage half(160, 90, QImage::Format_RGBA8888); half.fill(Qt::transparent); { QPainter k(&half); k.fillRect(0, 0, 80, 90, QColor(128, 128, 128)); } half.save(file("half.png"));
        p.media.push_back(probe(file("half.png"))); edit::addMedia(p, p.media.back().id, 0, 2);
        FrameRenderer cpu(Compositor::createCpu()); auto vk = Compositor::createVulkan(); std::unique_ptr<FrameRenderer> gpu; if (vk) gpu = std::make_unique<FrameRenderer>(std::move(vk));
        auto at = [&](const Project &q, int x) { const QImage a = cpu.render(q, 5, {160, 90}); if (gpu && apart(a, gpu->render(q, 5, {160, 90})) > 2) return QColor(1, 2, 3); return a.pixelColor(x, 45); };
        const QColor blue(20, 40, 200), yellow(250, 200, 30);
        auto close = [](QColor a, QColor b) { return std::abs(a.red() - b.red()) + std::abs(a.green() - b.green()) + std::abs(a.blue() - b.blue()) < 6; };
        Clip &c = onTrack(p, 1);
        QVERIFY(close(at(p, 40), QColor(128, 128, 128))); QVERIFY(close(at(p, 120), yellow));
        c.matte = Matte::Alpha; QVERIFY(close(at(p, 40), yellow)); QVERIFY(close(at(p, 120), blue));
        c.matte = Matte::AlphaInverted; QVERIFY(close(at(p, 40), blue)); QVERIFY(close(at(p, 120), yellow));
        const QColor mid((20 + 250) / 2, 120, 115);
        c.matte = Matte::Luma; QVERIFY(close(at(p, 40), mid)); QVERIFY(close(at(p, 120), blue));
        c.matte = Matte::LumaInverted; QVERIFY(close(at(p, 40), mid)); QVERIFY(close(at(p, 120), yellow));
        c.matte = Matte::Alpha; c.blend = Blend::Add; QVERIFY(close(at(p, 40), QColor(255, 240, 230))); QVERIFY(close(at(p, 120), blue)); c.blend = Blend::Normal;
        QCOMPARE(again(p), p);
        // The picture that cuts is gone after its end: the clip is whole again.
        { Project q = p; onTrack(q, 2).length = 3; QVERIFY(close(at(q, 120), yellow)); }
        // It fades: so does what it shows.
        { Project q = p; onTrack(q, 2).opacity = .5; QVERIFY(close(at(q, 40), mid)); }
        // The shadow of a title lets nothing through.
        { Project q = coloured({blue, yellow}); const QString t = edit::addTitle(q, "OO", 0, 50, 2); q.findClip(t)->textSize = .5; onTrack(q, 1).matte = Matte::Alpha; const QImage a = cpu.render(q, 5, {160, 90}); q.findClip(t)->shadow = false; QCOMPARE(cpu.render(q, 5, {160, 90}), a); }
        // One that is itself cut out, and an effect layer seen through a shape.
        { Project q = p; const QString s = edit::addShape(q, "rect", 0, 50, 3); q.findClip(s)->shape.edit([](Shape &k) { k.w = 10; k.h = .5; }); onTrack(q, 2).matte = Matte::Alpha; QVERIFY(close(at(q, 40), yellow)); QVERIFY(close(cpu.render(q, 5, {160, 90}).pixelColor(40, 5), blue)); }
        { Project q = coloured({yellow}); const QString l = edit::addAdjust(q, 0, 50, 1); q.findClip(l)->grade.saturation = 0; q.media.push_back(probe(file("half.png"))); edit::addMedia(q, q.media.back().id, 0, 2); q.findClip(l)->matte = Matte::Alpha;
          const QColor in = at(q, 40), out = at(q, 120); QVERIFY2(std::abs(in.red() - in.blue()) < 40, qPrintable(in.name() + out.name())); QVERIFY(close(out, yellow)); }
    }

    void keyingInDetail()
    {
        QImage im(320, 180, QImage::Format_RGBA8888); im.fill(QColor(0, 200, 60)); { QPainter k(&im); k.fillRect(100, 40, 120, 100, QColor(200, 60, 60)); k.fillRect(20, 20, 30, 30, QColor(60, 190, 90)); } im.save(file("key.png"));
        Project p = Project::createDefault(); p.width = 320; p.height = 180; p.media.push_back(probe(file("key.png"))); edit::addMedia(p, p.media[0].id, 0);
        FrameRenderer cpu(Compositor::createCpu()); cpu.setQuality(Quality::Preview); auto vk = Compositor::createVulkan(); std::unique_ptr<FrameRenderer> gpu; if (vk) { gpu = std::make_unique<FrameRenderer>(std::move(vk)); gpu->setQuality(Quality::Preview); }
        Clip &c = onTrack(p, 0); c.key.on = true; c.key.colour = 0x00c83c; c.key.show = true; c.key.tolerance = .1;
        auto kept = [&](const Key &k) { c.key = k; const QImage a = cpu.render(p, 0, {320, 180}); if (gpu && apart(a, gpu->render(p, 0, {320, 180})) > 2) return -1; int n = 0; for (int y = 0; y < 180; ++y) for (int x = 60; x < 320; ++x) n += qRed(a.pixel(x, y)) > 127; return n; };
        const Key plain = c.key; const int n = kept(plain); QVERIFY2(std::abs(n - 12000) < 150, qPrintable(QString::number(n)));
        Key k = plain; k.choke = .8; const int in = kept(k); k.choke = -.8; const int out = kept(k); QVERIFY2(in > 0 && in < n - 300 && out > n + 300, qPrintable(QString("%1 %2").arg(in).arg(out)));
        k = plain; k.edge = 1; QVERIFY(std::abs(kept(k) - n) < 300); { const QImage a = cpu.render(p, 0, {320, 180}); int grey = 0; for (int x = 85; x < 115; ++x) { const int v = qRed(a.pixel(x, 90)); grey += v > 20 && v < 235; } QVERIFY2(grey >= 2, qPrintable(QString::number(grey))); }
        // A badly lit corner of the background, removed by the cleaning.
        k = plain; k.softness = .6; kept(k); const int before = qRed(cpu.render(p, 0, {320, 180}).pixel(35, 35)); k.black = .6; kept(k); QVERIFY(before > 10 && qRed(cpu.render(p, 0, {320, 180}).pixel(35, 35)) < before);
        // By the light: what is dark, what is light.
        k = plain; k.mode = 1; k.tolerance = .4; QVERIFY(kept(k) > 0); QVERIFY(qRed(cpu.render(p, 0, {320, 180}).pixel(160, 90)) < 10 && qRed(cpu.render(p, 0, {320, 180}).pixel(300, 90)) > 245);
        k.mode = 2; k.tolerance = .5; kept(k); QVERIFY(qRed(cpu.render(p, 0, {320, 180}).pixel(160, 90)) > 245 && qRed(cpu.render(p, 0, {320, 180}).pixel(300, 90)) < 10);
        // The outline in black and white never goes in the film.
        c.key = plain; cpu.setQuality(Quality::Final); const QColor f = cpu.render(p, 0, {320, 180}).pixelColor(160, 90); QVERIFY(f.red() > 180 && f.green() < 90);
        c.key.choke = .3; c.key.edge = .2; c.key.black = .1; c.key.white = .8; c.key.mode = 1; QCOMPARE(again(p), p);
    }

    void shapes()
    {
        FrameRenderer r(Compositor::createCpu()); const QSize S(320, 180);
        auto ink = [](const QImage &i) { double n = 0; for (int y = 0; y < i.height(); ++y) for (int x = 0; x < i.width(); ++x) n += qGray(i.pixel(x, y)); return n / 255; };
        for (auto &k : shapePresets()) {
            Project p = Project::createDefault(); p.width = 320; p.height = 180; const QString id = edit::addShape(p, k.id, 0, 100); QVERIFY(p.findClip(id)->shape);
            QCOMPARE(again(p), p); QVERIFY2(ink(r.render(p, 12, S)) > 20, k.id); checkSane(p);
        }
        Project p = Project::createDefault(); p.width = 320; p.height = 180; const QString id = edit::addShape(p, "", 0, 100); Clip *c = p.findClip(id);
        auto set = [&](auto f) { c->shape.edit(f); return ink(r.render(p, 5, S)); };
        // The size asked for, at any scale of the clip.
        const double a = set([](Shape &s) { s.w = .5; s.h = .5; s.colour = Qt::white; }); QVERIFY2(std::abs(a - 8100) < 20, qPrintable(QString::number(a)));
        c->scale = 1.5; QVERIFY(std::abs(ink(r.render(p, 5, S)) - 8100 * 2.25) < 60); c->scale = 1;
        QVERIFY(std::abs(set([](Shape &s) { s.kind = ShapeKind::Ellipse; }) - 8100 * 3.14159 / 4) < 40);
        // Part of the outline: proportional to its length; closed ones go round.
        const double whole = set([](Shape &s) { s.fill = ShapeFill::None; s.stroke = .02; s.strokeColour = Qt::white; }), third = set([](Shape &s) { s.to = 1 / 3.0; }); QVERIFY2(std::abs(third / whole - 1 / 3.0) < .03, qPrintable(QString::number(third / whole)));
        const double moved = set([](Shape &s) { s.shift = .85; }); QVERIFY(std::abs(moved - third) < third * .04); QVERIFY(set([](Shape &s) { s.from = .5; s.to = .5; s.shift = 0; }) < 1);
        // Every shape stays in its picture, also with an arrow head and an outline.
        for (int k = 0; k <= int(ShapeKind::Free); ++k) {
            Clip q = *c; q.shape.edit([&](Shape &s) { s = {}; s.kind = ShapeKind(k); s.stroke = .03; s.head = s.shadow = true; s.closed = false; s.round = .5; s.points = {{-1, 0}, {0, 1}, {1, -1}, {.2, .3}}; });
            const QImage im = renderShape(q, S); QVERIFY(!im.isNull()); int edge = 0; for (int x = 0; x < im.width(); ++x) edge = std::max({edge, qAlpha(im.pixel(x, 0)), qAlpha(im.pixel(x, im.height() - 1))}); for (int y = 0; y < im.height(); ++y) edge = std::max({edge, qAlpha(im.pixel(0, y)), qAlpha(im.pixel(im.width() - 1, y))}); QVERIFY2(edge < 40, qPrintable(QString("%1 %2").arg(k).arg(edge)));
        }
        // Enormous or damaged values do not bring the program down.
        { Clip q = *c; q.scale = 20; q.shape.edit([](Shape &s) { s = {}; s.w = s.h = 20; }); QVERIFY(renderShape(q, {1920, 1080}).width() < 8000); }
        const Shape bad = shapeFromJson({{"kind", 99}, {"w", -4}, {"sides", 1e9}, {"points", QJsonArray{1, 2, 3}}}); QCOMPARE(bad.kind, ShapeKind::Rectangle); QVERIFY(bad.w > 0 && bad.sides <= 60);
        c->curves["sW"] = {{0, .2}, {50, 1}}; QVERIFY(clipAt(*c, 50).shape->w > clipAt(*c, 0).shape->w + .7); QVERIFY(paramApplies(p, *c, *findParam("sW"))); QVERIFY(!paramApplies(p, *c, *findParam("tracking")));
    }

    void animatedTexts()
    {
        const QSize S(640, 360); Clip c; c.kind = ClipKind::Title; c.length = 100; c.text = QString::fromUtf8("Été, l'eau\nvive"); c.textSize = .12; c.shadow = false;
        auto ink = [](const QImage &i) { double n = 0; for (int y = 0; y < i.height(); ++y) for (int x = 0; x < i.width(); ++x) n += qAlpha(i.pixel(x, y)); return n / 255; };
        const double rest = ink(renderTitle(c, S)); QVERIFY(rest > 500);
        for (auto &m : textMoves()) for (int by = 0; by < 4; ++by) {
            Clip k = c; k.motion.by = by; k.motion.time = 1;
            if (m.loop) { k.motion.loop = m.id; QVERIFY(!titleAtRest(k, 2, 2)); const double n = ink(renderTitle(k, S, 2, 2, 2)); QVERIFY2(n > rest * .55 && n < rest * 1.7, m.id); QVERIFY(renderTitle(k, S, 2, 2, 2) != renderTitle(k, S, 2, 2, 2.21)); continue; }
            k.motion.in = k.motion.out = m.id;
            QVERIFY(!titleAtRest(k, .5, 3)); QVERIFY(titleAtRest(k, 1.5, 1.5)); QVERIFY(!titleAtRest(k, 3, .5));
            const double a = ink(renderTitle(k, S, 0, 4)), mid = ink(renderTitle(k, S, .5, 3.5)), done = ink(renderTitle(k, S, 1.5, 2.5)), z = ink(renderTitle(k, S, 3.97, .03));
            QVERIFY2(a < rest * .12, qPrintable(QString("%1 %2 %3").arg(m.id).arg(by).arg(a / rest))); QVERIFY2(std::abs(done - rest) < rest * .02, qPrintable(QString("%1 %2 %3").arg(m.id).arg(by).arg(done / rest))); QVERIFY2(z < rest * .6, qPrintable(QString("%1 %2 %3").arg(m.id).arg(by).arg(z / rest))); QVERIFY(mid > a);
            QCOMPARE(renderTitle(k, S, .5, 3.5).size(), renderTitle(k, S, 1.5, 2.5).size()); // nothing jumps
        }
        // Letter by letter or all at once, the text ends at the same place.
        { Clip a = c, b = c; a.motion.in = b.motion.in = "fade"; a.motion.by = 0; b.motion.by = 2; a.style.tracking = b.style.tracking = .1; QVERIFY2(apart(renderTitle(a, S, 3, 1), renderTitle(b, S, 3, 1)) <= 90, "place"); const double n = ink(renderTitle(a, S, 3, 1)), m = ink(renderTitle(b, S, 3, 1)); QVERIFY(std::abs(n - m) < m * .02); }
        for (auto &t : textPresets()) {
            Project p = Project::createDefault(); p.width = 640; p.height = 360; const QString id = edit::addTitle(p, "Bonjour", 0, 100); applyText(*p.findClip(id), t.id); QCOMPARE(p.findClip(id)->text, QString("Bonjour")); QCOMPARE(again(p), p);
            FrameRenderer r(Compositor::createCpu()); const QImage i = r.render(p, 50, S); double n = 0; for (int y = 0; y < 360; ++y) for (int x = 0; x < 640; ++x) n += qGray(i.pixel(x, y)); QVERIFY2(n > 60000, t.id);
        }
        // Cut in two, the letters neither leave nor come back in the middle.
        Project p = Project::createDefault(); p.width = 640; p.height = 360; const QString id = edit::addTitle(p, "Bonjour", 0, 100); p.findClip(id)->motion.in = p.findClip(id)->motion.out = "rise"; FrameRenderer r(Compositor::createCpu()); const QImage was = r.render(p, 49, S);
        QVERIFY(edit::split(p, {id}, 50)); QCOMPARE(r.render(p, 49, S), was); QCOMPARE(r.render(p, 50, S), was); QVERIFY(r.render(p, 99, S) != was);
    }

    // ---- speed inside a clip, backwards, still pictures, edits inside edits
    Project counting() { Project p = Project::createDefault(); p.width = 320; p.height = 180; p.media.push_back(probe(file("count.mp4"))); edit::addMedia(p, p.media[0].id, 0); return p; }
    static int number(FrameRenderer &r, const Project &p, int64_t f) { return int(std::lround((level(r.render(p, f, {320, 180})) * 219 / 255) / 2)); }

    void retimeMaths()
    {
        Clip c;
        for (auto &k : rampPresets()) {
            c.ramp = rampPreset(k.id, 20, 180); const Retime r(c);
            QCOMPARE(r.plain(), QString(k.id).isEmpty());
            double last = -1e9;
            for (double u = -40; u < 400; u += .5) { const double s = r.source(u); QVERIFY(s > last); last = s; QVERIFY2(std::abs(r.local(s) - u) < 1e-6, k.id); QVERIFY(std::abs(r.source(u + .01) - s - r.rate(u + .005) * .01) < 2e-3); }
            if (!r.plain()) QVERIFY(std::abs(r.source(0)) < 21); // a constant speed before the first key
        }
        c.ramp = {{0, 1, Ease::Linear}, {100, 4, Ease::Linear}}; // exact: integral of 4^(-s/100)
        QVERIFY(std::abs(Retime(c).local(100) - 100 * (1 - .25) / std::log(4.0)) < .01);
    }

    void backwards()
    {
        FrameRenderer r(Compositor::createCpu());
        Project p = counting(); const Project was = p; const QString v = track(p, "V1").clips[0].id;
        edit::reverse(p, {v}); checkSane(p); QCOMPARE(p.duration(), was.duration());
        for (int f : {0, 1, 2, 3, 38, 39, 40, 41, 97, 98, 99, 60, 59, 58, 20, 70}) QCOMPARE(number(r, p, f), 99 - f);
        for (int f = 0; f < 100; ++f) QCOMPARE(number(r, p, f), 99 - f);
        QCOMPARE(again(p), p);
        // Trimmed and cut like any other; turned again, it is what it was.
        edit::trim(p, v, edit::Edge::Left, 10); edit::trim(p, v, edit::Edge::Right, 60); QCOMPARE(number(r, p, 10), 89); QCOMPARE(number(r, p, 59), 40);
        const Project cut = p; QVERIFY(edit::split(p, {}, 30)); QCOMPARE(number(r, p, 29), 70); QCOMPARE(number(r, p, 30), 69);
        p = cut; edit::reverse(p, {v}); QCOMPARE(number(r, p, 10), 40); QCOMPARE(number(r, p, 59), 89); edit::reverse(p, {v}); QVERIFY(p.tracks == cut.tracks);
        // At half speed, each picture stays twice.
        p = was; edit::reverse(p, {v}); edit::setSpeed(p, {v}, .5); QCOMPARE(p.duration(), 200); int same = 0, prev = 200; for (int f = 0; f < 200; ++f) { const int n = number(r, p, f); QVERIFY2(n <= prev && prev - n <= (f ? 1 : 200), qPrintable(QString("%1: %2 after %3").arg(f).arg(n).arg(prev))); same += n == prev; prev = n; } QVERIFY(same > 95); QCOMPARE(prev, 0);
        // The sound, to the last sample.
        QCOMPARE(QProcess::execute("ffmpeg", {"-v", "error", "-y", "-f", "lavfi", "-i", "aevalsrc='0.5*sin(2*PI*(200+300*t)*t)|0.4*sin(2*PI*(700-100*t)*t)':s=48000:d=3", "-c:a", "pcm_s16le", file("chirp.wav")}), 0);
        Project s = Project::createDefault(); s.media.push_back(probe(file("chirp.wav"))); const auto a = edit::addMedia(s, s.media[0].id, 0);
        std::vector<double> f(144000 * 2), b(144000 * 2); AudioMixer m1, m2; m1.mix(s, 0, 144000, f.data()); edit::reverse(s, a);
        for (int i = 0; i < 144000; i += 1000) m2.mix(s, i, 1000, b.data() + i * 2);
        for (size_t i = 0; i < 144000; ++i) { QCOMPARE(b[i * 2], f[(143999 - i) * 2]); QCOMPARE(b[i * 2 + 1], f[(143999 - i) * 2 + 1]); }
    }

    void changingSpeed()
    {
        FrameRenderer r(Compositor::createCpu());
        Project p = counting(); const QString v = track(p, "V1").clips[0].id, title = edit::addTitle(p, "x", 100, 20, 1); const Project was = p;
        const Curve slow{{30, 1}, {40, .25, Ease::Linear}, {60, .25}, {70, 1}};
        edit::setRamp(p, {v}, slow); checkSane(p); QCOMPARE(again(p), p);
        const Clip c = *p.findClip(v); const int64_t extra = c.length - 100; QVERIFY2(extra > 70 && extra < 90, qPrintable(QString::number(extra))); // 20 pictures shown 80 times, and the ramps
        QCOMPARE(p.findClip(title)->start, 100 + extra); for (auto &t : p.tracks) for (auto &k : t.clips) if (!t.video) QCOMPARE(k.length, c.length);
        int prev = -1, most = 0; std::array<int, 101> times{}; for (int f = 0; f < c.length; ++f) { const int n = number(r, p, f); QVERIFY(n == prev || n == prev + 1); if (n < 101) ++times[size_t(n)]; prev = n; } for (int t : times) most = std::max(most, t);
        QCOMPARE(prev, 99); QCOMPARE(times[5], 1); QCOMPARE(times[90], 1); QCOMPARE(times[50], 4); QVERIFY(most <= 5);
        // Keys stay on their picture; without the ramp everything is back.
        Project k = was; k.findClip(v)->curves["x"] = {{0, 0}, {50, .3}, {99, 0}}; const Project plain = k; edit::setRamp(k, {v}, slow); { const Clip &q = *k.findClip(v); QVERIFY(std::abs(k.sourceSeconds(q, q.curves.at("x")[1].frame) - 2.0) < .012); } edit::setRamp(k, {v}, {}); QVERIFY(k.tracks == plain.tracks);
        // Backwards too: the slow moment stays on the same pictures.
        Project b = p; edit::reverse(b, {v}); checkSane(b); QVERIFY(std::abs(b.findClip(v)->length - c.length) <= 1); std::array<int, 101> back{}; for (int f = 0; f < b.findClip(v)->length; ++f) ++back[size_t(std::clamp(number(r, b, f), 0, 100))]; QCOMPARE(back[50], 4); QCOMPARE(back[5], 1);
        edit::reverse(b, {v}); QVERIFY(std::abs(b.findClip(v)->in - c.in) <= 1);
        // Fractions of the speed, once more, and cut in the middle of it.
        edit::setSpeed(p, {v}, 2); QVERIFY(std::abs(p.findClip(v)->length - c.length / 2.) <= 1); edit::split(p, {}, 40); checkSane(p); { const auto &cs = track(p, "V1").clips; QVERIFY(std::abs(p.sourceSeconds(cs[1], 40) - p.sourceSeconds(cs[0], 39) - .08 * Retime(cs[1]).rate(40)) < .01); }
        // The sound follows: same moments, with or without the same pitch.
        QCOMPARE(QProcess::execute("ffmpeg", {"-v", "error", "-y", "-f", "lavfi", "-i", "aevalsrc='0.6*sin(2*PI*1000*t)*lt(mod(t,0.5),0.06)':s=48000:d=4", "-c:a", "pcm_s16le", file("clicks.wav")}), 0);
        for (const bool pitch : {true, false}) {
            Project s = Project::createDefault(); s.media.push_back(probe(file("clicks.wav"))); const auto a = edit::addMedia(s, s.media[0].id, 0); s.findClip(a[0])->keepPitch = pitch; edit::setRamp(s, a, slow);
            const Clip &q = *s.findClip(a[0]); const Retime t(q); const int64_t n = s.toSamples(q.length); std::vector<double> x(size_t(n) * 2), y(size_t(n) * 2); AudioMixer m, m2; m.mix(s, 0, int(n), x.data());
            for (int64_t i = 0; i < n; i += 700) m2.mix(s, i, int(std::min<int64_t>(700, n - i)), y.data() + i * 2); QVERIFY2(x == y, "blocks");
            for (int i = 1; i < 8; ++i) { const int64_t want = int64_t(t.local(i * 12.5) * 1920); int64_t got = -1; for (int64_t k = want - 6500; k < want + 6500 && got < 0; ++k) if (k >= 0 && std::abs(x[size_t(k) * 2]) > .15) got = k; QVERIFY2(got >= 0 && std::abs(got - want) < (pitch ? 6000 : 200), qPrintable(QString("%1 %2: %3 %4").arg(pitch).arg(i).arg(got).arg(want))); }
            double top = 0; for (double k : x) top = std::max(top, std::abs(k)); QVERIFY(top < .75);
        }
    }

    void stillPicture()
    {
        FrameRenderer r(Compositor::createCpu()); Project p = counting(); const QString v = track(p, "V1").clips[0].id; p.findClip(v)->x = .1;
        const QString s = edit::freeze(p, v, 40, 25); QVERIFY(!s.isEmpty()); checkSane(p); QCOMPARE(p.duration(), 125); QCOMPARE(p.findClip(s)->x, .1); QCOMPARE(again(p), p);
        for (auto [f, n] : {std::pair{39, 39}, {40, 40}, {52, 40}, {64, 40}, {65, 40}, {66, 41}, {124, 99}}) QCOMPARE(number(r, p, f), n);
        QCOMPARE(track(p, "A1").clips.size(), size_t(2)); QCOMPARE(track(p, "A1").clips[1].start, 65); // silence meanwhile
        QVERIFY(edit::freeze(p, s, 50, 10).isEmpty()); edit::trim(p, s, edit::Edge::Right, 60); QCOMPARE(number(r, p, 59), 40);
    }

    void editsInsideEdits()
    {
        FrameRenderer r(Compositor::createCpu()); const QSize S(320, 180);
        Project p = counting(); { Clip &c = track(p, "V1").clips[0].id.isEmpty() ? *p.findClip("") : *p.findClip(track(p, "V1").clips[0].id); c.scale = .6; c.x = .15; }
        const QString shape = edit::addShape(p, "star", 20, 40, 1); p.findClip(shape)->blend = Blend::Multiply; const QString title = edit::addTitle(p, "OK", 30, 50, 2); const Project flat = p;
        QStringList all; for (auto &t : p.tracks) for (auto &c : t.clips) all << c.id;
        const QString n = edit::nestClips(p, all, "Intro"); QVERIFY(!n.isEmpty()); checkSane(p); QCOMPARE(p.media.size(), size_t(2)); const QString id = p.media[1].id; QCOMPARE(p.media[1].name(), QString("Intro")); QCOMPARE(p.duration(), 100); QCOMPARE(edit::withLinked(p, {n}).size(), 2);
        for (int f : {0, 25, 45, 70, 99}) QVERIFY2(apart(r.render(p, f, S), r.render(flat, f, S)) <= 2, qPrintable(QString("%1 %2").arg(f).arg(apart(r.render(p, f, S), r.render(flat, f, S)))));
        { std::vector<double> x(96000), y(96000); AudioMixer m1, m2; m1.mix(flat, 24000, 48000, x.data()); m2.mix(p, 24000, 48000, y.data()); QVERIFY(x == y); }
        QCOMPARE(again(p), p);
        // Opened, changed, closed: the film sees the change; the file is the film in both cases.
        Project q = p; QVERIFY(edit::openNest(q, id)); QVERIFY(!edit::openNest(q, id)); QCOMPARE(q.duration(), 100); QVERIFY(q.findClip(title)); QCOMPARE(again(q), edit::mainOf(q)); QVERIFY(edit::addMedia(q, id, 0).isEmpty()); // never inside itself
        edit::remove(q, {title}, false); edit::addTitle(q, "longer", 90, 60, 2); edit::closeNest(q); QCOMPARE(q.media[1].duration, 6.0); QVERIFY(!q.home); QVERIFY(q.inside.isEmpty()); QVERIFY(r.render(q, 45, S) != r.render(p, 45, S));
        edit::trim(q, n, edit::Edge::Right, 150); QCOMPARE(q.duration(), 150);
        // Shortened from inside: its clip stays in place, empty and silent at the end, and still handles well.
        { Project z = p; edit::openNest(z, id); QStringList late; for (auto &t : z.tracks) for (auto &c : t.clips) late << c.id; for (auto &k : late) edit::trim(z, k, edit::Edge::Right, 60); edit::closeNest(z); QCOMPARE(z.duration(), 100); QVERIFY(apart(r.render(z, 45, S), r.render(p, 45, S)) <= 2); QCOMPARE(level(r.render(z, 80, S)), 0.0);
          std::vector<double> x(9600, 1); AudioMixer m; m.mix(z, z.toSamples(80), 4800, x.data()); QVERIFY(std::all_of(x.begin(), x.end(), [](double v) { return v == 0; })); edit::trim(z, n, edit::Edge::Right, 150); QCOMPARE(z.duration(), 100); edit::trim(z, n, edit::Edge::Right, 50); QCOMPARE(z.duration(), 50); checkSane(z); }
        // An edit in an edit in an edit, with its own speed, backwards.
        Project d = p; edit::setSpeed(d, {n}, 2); QCOMPARE(d.duration(), 50); QVERIFY(apart(r.render(d, 20, S), r.render(flat, 40, S)) <= 2);
        const QString n2 = edit::nestClips(d, {n}, "Two"); edit::reverse(d, {n2}); QVERIFY(apart(r.render(d, 0, S), r.render(flat, 98, S)) <= 2); QVERIFY(apart(r.render(d, 29, S), r.render(flat, 40, S)) <= 2); checkSane(d);
        const QString two = d.media.back().id; QVERIFY(edit::contains(d, two, id)); QVERIFY(!edit::contains(d, id, two)); QVERIFY(edit::openNest(d, two)); QVERIFY(edit::openNest(d, id)); QCOMPARE(d.inside.size(), 2); QVERIFY(edit::addMedia(d, two, 0).isEmpty()); QCOMPARE(again(d), edit::mainOf(d));
        edit::setFormat(d, 640, 360, {50, 1}); QCOMPARE(d.inside.size(), 2); QCOMPARE(d.duration(), 200); edit::closeNest(d); edit::closeNest(d); checkSane(d); QCOMPARE(d.duration(), 100); QCOMPARE(d.findMedia(id)->width, 640);
        // The history goes back into the edit where the change was made.
        Document doc; doc.reset(p); doc.view([&](Project &x) { edit::openNest(x, id); }); QVERIFY(!doc.modified()); doc.apply("t", [&](Project &x) { edit::remove(x, {title}, false); }); doc.view([](Project &x) { edit::closeNest(x); }); QVERIFY(doc.project().inside.isEmpty()); doc.undoStack()->undo(); QCOMPARE(doc.project().inside.size(), 1); doc.view([](Project &x) { edit::closeNest(x); }); QVERIFY(doc.project() == p);
        // Taken apart: the same film again.
        const auto out = edit::unnest(p, n); QCOMPARE(out.size(), 4); checkSane(p); for (int f : {0, 25, 45, 70, 99}) QCOMPARE(r.render(p, f, S), r.render(flat, f, S));
        // Removing the nested edit removes its clips; a damaged file that contains itself opens all the same.
        edit::removeMedia(q, {id}); QCOMPARE(q.duration(), 0); QCOMPARE(q.media.size(), size_t(1));
        Project loop = p; loop.media[1].nest.set(loop.tracks); { Clip k; k.id = "k"; k.mediaId = id; k.start = 500; k.length = 10; auto t = *loop.media[1].nest; t[size_t(edit::ensureTrack(loop, true, 0))].clips = {k}; loop.media[1].nest.set(t); } QVERIFY(edit::contains(loop, id, id)); QVERIFY(!edit::contains(again(loop), id, id));
        // Exported.
        Project x = Project::createDefault(); x = flat; QStringList ids; for (auto &t : x.tracks) for (auto &c : t.clips) ids << c.id; edit::nestClips(x, ids, "n"); ExportSettings s; s.path = file("nest.mp4"); s.width = 320; s.height = 180; s.fps = x.fps; s.encoder = "libx264"; s.to = 40; QString e; QVERIFY2(Exporter().run(x, s, &e), qPrintable(e)); VideoDecoder dec(file("nest.mp4")); QVERIFY(apart(dec.frameAt(1.2, S), r.render(flat, 30, S)) < 90);
    }

    void pictureSequenceExport()
    {
        Project p = Project::createDefault(); p.width = 320; p.height = 180;
        p.media.push_back(probe(file("count.mp4"))); const auto ids = edit::addMedia(p, p.media[0].id, 0);
        p.findClip(ids[0])->scale = 0.5; // empty all around
        const QImage ref = [&] { FrameRenderer r(Compositor::createCpu()); return r.render(p, 7, {320, 180}); }();
        for (const QString &kind : {QString("seq_png"), QString("seq_tiff"), QString("seq_exr")}) for (bool alpha : {false, true}) for (bool hdr : {false, true}) {
            p.hdr = hdr;
            ExportSettings s; s.path = m_dir.filePath(QString("%1_%2_%3.%4").arg(kind).arg(alpha).arg(hdr).arg(sequenceSuffix(kind))); s.encoder = kind; s.width = 320; s.height = 180; s.alpha = alpha; s.to = 12;
            Exporter x; QString e; QVERIFY2(x.run(p, s, &e), qPrintable(e));
            const QDir d(sequenceFolder(s.path));
            QCOMPARE(d.entryList({"*." + sequenceSuffix(kind)}, QDir::Files).size(), 12);
            QCOMPARE(d.entryList({"*.wav"}, QDir::Files).size(), 1);
            QVERIFY(!x.run(p, s, &e)); // never over an older one
            const QString first = d.filePath(d.entryList({"*." + sequenceSuffix(kind)}, QDir::Files, QDir::Name).first());
            const QString info = tool("ffmpeg", {"-hide_banner", "-i", first});
            QVERIFY2(info.contains(kind == "seq_exr" ? (alpha ? "gbrap" : "gbrp") : alpha && !hdr ? "rgba64" : "rgb48"), qPrintable(info));
            // Read back: the same picture as on the screen.
            MediaItem m; QVERIFY2(probeSequence(first, {25, 1}, m, &e), qPrintable(e));
            QCOMPARE(m.colour, QString(kind == "seq_exr" ? "linear" : "rec709"));
            Project q = Project::createDefault(); q.width = 320; q.height = 180; q.media.push_back(m); edit::addMedia(q, m.id, 0);
            QCOMPARE(q.duration(), int64_t(12));
            FrameRenderer r(Compositor::createCpu());
            const QImage back = r.render(q, 7, {320, 180});
            const double limit = !hdr ? 1.5 : 12; // HDR rolls the highlights off
            QVERIFY2(difference(back, ref) < limit, qPrintable(QString("%1 alpha %2 hdr %3: %4").arg(kind).arg(alpha).arg(hdr).arg(difference(back, ref))));
            const QImage raw = loadStill(first, 4096);
            if (alpha && !(hdr && kind != "seq_exr")) { QCOMPARE(raw.pixelColor(5, 5).alpha(), 0); QCOMPARE(raw.pixelColor(160, 90).alpha(), 255); }
            else QCOMPARE(raw.pixelColor(5, 5).alpha(), 255);
        }
    }
};

QTEST_MAIN(Tests)
#include "tests.moc"
