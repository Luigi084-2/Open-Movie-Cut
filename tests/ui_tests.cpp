// SPDX-License-Identifier: GPL-3.0-or-later
// Drives the real main window with simulated mouse, keyboard and drops.
// OMC_SHOTS=folder also saves screenshots (used for the README).
#include "ui/ExportDialog.h"
#include "ui/MainWindow.h"
#include "ui/MediaBin.h"
#include "ui/PreviewPanel.h"
#include "ui/Theme.h"
#include <QComboBox>
#include <QDir>
#include <QLineEdit>
#include <QMimeData>
#include <QMouseEvent>
#include <QProcess>
#include <QPushButton>
#include <QScrollBar>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTranslator>
#include <QtTest>

using namespace omc;

class UiTests : public QObject {
    Q_OBJECT
    QTemporaryDir m_dir;
    std::unique_ptr<MainWindow> w;
    Document *doc = nullptr;
    TimelineWidget *tl = nullptr;
    QWidget *vp = nullptr;
    QTranslator m_tr;

    const Track &track(const char *n) { for (auto &t : doc->project().tracks) if (t.name == n) return t; qFatal("no track"); static const Track none; return none; }
    int x(int64_t f) const { return 138 + int(std::lround(double(f) * tl->zoom())) - tl->horizontalScrollBar()->value(); }
    int y(const char *n) { int yy = 34; for (auto &t : doc->project().tracks) { if (t.name == n) return yy + 36; yy += (t.video ? 62 : 52) + 3; } return -1; }
    void drag(QPoint a, QPoint b, Qt::KeyboardModifiers m = {})
    {
        QTest::mousePress(vp, Qt::LeftButton, m, a);
        for (int i = 1; i <= 8; ++i) {
            const QPoint p = a + (b - a) * i / 8;
            QMouseEvent e(QEvent::MouseMove, p, vp->mapToGlobal(p), Qt::NoButton, Qt::LeftButton, m);
            QApplication::sendEvent(vp, &e);
        }
        QTest::mouseRelease(vp, Qt::LeftButton, m, b);
    }
    void drop(QWidget *target, QMimeData *m, QPoint p)
    {
        QDragEnterEvent in(p, Qt::CopyAction, m, Qt::LeftButton, {}); QApplication::sendEvent(target, &in);
        QVERIFY(in.isAccepted());
        QDragMoveEvent mv(p, Qt::CopyAction, m, Qt::LeftButton, {}); QApplication::sendEvent(target, &mv);
        QDropEvent d(p, Qt::CopyAction, m, Qt::LeftButton, {}); QApplication::sendEvent(target, &d);
    }
    void shot(const char *n, QWidget *o = nullptr) { const auto d = qEnvironmentVariable("OMC_SHOTS"); if (!d.isEmpty()) (o ? o : w.get())->grab().save(d + "/" + n + ".png"); }

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        qputenv("OMC_NO_UPDATE", "1");
        QCoreApplication::setOrganizationName("omc-test"); QCoreApplication::setApplicationName("omc-test");
        QSettings().clear();
        if (m_tr.load(qEnvironmentVariable("OMC_QM"))) qApp->installTranslator(&m_tr);
        theme::apply(*qApp);
        auto gen = [&](const char *src, const char *tone, const char *out) {
            QCOMPARE(QProcess::execute("ffmpeg", {"-v", "error", "-y", "-f", "lavfi", "-i", src, "-f", "lavfi", "-i", tone, "-shortest", "-c:v", "libx264", "-preset", "ultrafast", "-pix_fmt", "yuv420p", "-c:a", "aac", m_dir.filePath(out)}), 0);
        };
        gen("gradients=s=1280x720:r=25:d=8:c0=0x2b1055:c1=0xff8a00:c2=0xe52e71:c3=0x00d4f5:n=4:speed=0.02", "aevalsrc='0.6*sin(2*PI*220*t)*abs(sin(2*t))':d=8", "Sunset.mp4");
        gen("mandelbrot=s=1280x720:r=25:end_pts=200:maxiter=300", "aevalsrc='0.7*sin(2*PI*330*t)*exp(-3*mod(t,0.5))':d=6", "Fractal.mp4");
        QCOMPARE(QProcess::execute("ffmpeg", {"-v", "error", "-y", "-f", "lavfi", "-i", "aevalsrc='0.5*sin(2*PI*110*t)*exp(-4*mod(t,0.6))+0.2*sin(2*PI*440*t)*abs(sin(t/3))':d=14", "-ar", "192000", "-c:a", "pcm_s24le", m_dir.filePath("Music.wav")}), 0);
        QImage im(800, 600, QImage::Format_RGB32); im.fill(QColor(0, 160, 190)); im.save(m_dir.filePath("Logo.png"));
        w = std::make_unique<MainWindow>();
        w->resize(1500, 900);
        w->show();
        doc = w->document();
        tl = w->findChild<TimelineWidget *>();
        vp = tl->viewport();
        w->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(w.get()));
    }

    void dropFilesInLibrary()
    {
        shot("empty");
        auto *m = new QMimeData;
        m->setUrls({QUrl::fromLocalFile(m_dir.filePath("Sunset.mp4")), QUrl::fromLocalFile(m_dir.filePath("Fractal.mp4")), QUrl::fromLocalFile(m_dir.filePath("Music.wav")), QUrl::fromLocalFile(m_dir.filePath("Logo.png"))});
        drop(w->findChild<MediaBin *>()->viewport(), m, {40, 40});
        delete m;
        QTRY_COMPARE(doc->project().media.size(), size_t(4));
        QCOMPARE(doc->project().width, 1280); // format taken from the first video
        QCOMPARE(doc->project().duration(), 0);
    }

    void dragFromLibraryToTimeline()
    {
        auto put = [&](size_t i, int64_t f, const char *t) {
            QMimeData m; m.setData(kMediaMime, doc->project().media[i].id.toUtf8());
            drop(vp, &m, {x(f), y(t)});
        };
        put(0, 0, "V1");
        QCOMPARE(track("V1").clips.size(), size_t(1)); QCOMPARE(track("A1").clips.size(), size_t(1));
        QCOMPARE(track("V1").clips[0].start, 0); QCOMPARE(track("V1").clips[0].length, 200);
        put(1, 198, "V1"); // magnet: sticks to the end of the first clip
        QCOMPARE(track("V1").clips.size(), size_t(2)); QCOMPARE(track("V1").clips[1].start, 200);
        put(2, 0, "A2");
        QCOMPARE(track("A2").clips.size(), size_t(1));
        doc->undoStack()->undo();
        QCOMPARE(track("A2").clips.size(), size_t(0));
        doc->undoStack()->redo();
        tl->zoomToFit();
    }

    void cutMoveTrim()
    {
        QTest::keyClick(w.get(), Qt::Key_C); // razor
        QTest::mouseClick(vp, Qt::LeftButton, {}, {x(100), y("V1")});
        QCOMPARE(track("V1").clips.size(), size_t(3)); QCOMPARE(track("A1").clips.size(), size_t(3));
        const int64_t cut = track("V1").clips[0].length;
        QVERIFY(std::abs(cut - 100) <= 1);
        QTest::keyClick(w.get(), Qt::Key_V);
        // Trim the end of the first clip, then move it onto V2.
        drag({x(cut) - 3, y("V1")}, {x(60), y("V1")});
        QVERIFY2(std::abs(track("V1").clips[0].length - 60) <= 2, qPrintable(QString::number(track("V1").clips[0].length)));
        QCOMPARE(track("A1").clips[0].length, track("V1").clips[0].length);
        const QString last = track("V1").clips[2].id;
        drag({x(260), y("V1")}, {x(230), y("V2")});
        QCOMPARE(track("V2").clips.size(), size_t(1)); QCOMPARE(track("V2").clips[0].id, last);
        QVERIFY(std::abs(track("V2").clips[0].start - 170) <= 2);
        QCOMPARE(track("A2").clips.size(), size_t(1)); // the music is left alone
        doc->undoStack()->undo();
        QCOMPARE(track("V2").clips.size(), size_t(0));
        // Fade handle at the top corner.
        QTest::mouseClick(vp, Qt::LeftButton, {}, {x(300), y("V1")});
        const Clip c = *doc->project().findClip(last);
        drag({x(c.start) + 3, y("V1") - 30}, {x(c.start + 25), y("V1") - 30});
        QVERIFY2(std::abs(doc->project().findClip(last)->fadeIn - 25) <= 2, qPrintable(QString::number(doc->project().findClip(last)->fadeIn)));
        // Escape cancels a drag.
        const Project before = doc->project();
        QTest::mousePress(vp, Qt::LeftButton, {}, {x(300), y("V1")});
        QMouseEvent e(QEvent::MouseMove, QPoint(x(340), y("V1")), QPoint(), Qt::NoButton, Qt::LeftButton, {}); QApplication::sendEvent(vp, &e);
        QVERIFY(!(doc->project() == before));
        QTest::keyClick(tl, Qt::Key_Escape);
        QTest::mouseRelease(vp, Qt::LeftButton, {}, {x(340), y("V1")});
        QVERIFY(doc->project() == before);
    }

    void deleteAndClipboard()
    {
        const Project before = doc->project();
        QTest::mouseClick(vp, Qt::LeftButton, {}, {x(150), y("V1")});
        QCOMPARE(tl->selection().size(), 2);
        QTest::keyClick(w.get(), Qt::Key_Delete, Qt::ShiftModifier);
        QCOMPARE(track("V1").clips.size(), size_t(2));
        QTest::keyClick(w.get(), Qt::Key_Z, Qt::ControlModifier);
        QVERIFY(doc->project() == before);
        QTest::mouseClick(vp, Qt::LeftButton, {}, {x(30), y("V1")});
        QTest::keyClick(w.get(), Qt::Key_C, Qt::ControlModifier);
        QTest::mouseClick(vp, Qt::LeftButton, {}, {x(450), 10}); // playhead
        QTest::keyClick(w.get(), Qt::Key_V, Qt::ControlModifier);
        QCOMPARE(track("V1").clips.size(), size_t(4));
        QTest::keyClick(w.get(), Qt::Key_Z, Qt::ControlModifier);
        QVERIFY(doc->project() == before);
    }

    void titlePreviewAndScreenshots()
    {
        // Close the hole left by the trim, then add a title.
        doc->apply("x", [&](Project &p) { for (auto *n : {"V1", "A1"}) for (auto &t : p.tracks) if (t.name == n) for (size_t i = 1; i < t.clips.size(); ++i) t.clips[i].start = t.clips[i - 1].end(); });
        QTest::mouseClick(vp, Qt::LeftButton, {}, {x(20), 10});
        QTest::keyClick(w.get(), Qt::Key_T);
        QCOMPARE(track("V2").clips.size(), size_t(1));
        const QString id = track("V2").clips[0].id;
        doc->apply("t", [&](Project &p) { auto *c = p.findClip(id); c->text = "Open-Movie-Cut"; c->textSize = 0.13; c->fadeIn = 12; c->fadeOut = 12; });
        QTest::mouseClick(vp, Qt::LeftButton, {}, {x(70), 10});
        tl->select({id});
        tl->zoomToFit();
        QCOMPARE(QApplication::focusWidget() != nullptr, true);
        auto *canvas = w->findChild<PreviewCanvas *>();
        QTest::qWait(2500); // thumbnails, waveforms, preview
        shot("main");
        // Drag the title in the picture: it follows the mouse and snaps to the centre.
        const QPoint c = canvas->rect().center();
        QTest::mousePress(canvas, Qt::LeftButton, {}, c);
        QMouseEvent e(QEvent::MouseMove, c + QPoint(3, 90), canvas->mapToGlobal(c), Qt::NoButton, Qt::LeftButton, {}); QApplication::sendEvent(canvas, &e);
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, c + QPoint(3, 90));
        QCOMPARE(doc->project().findClip(id)->x, 0.0);
        QVERIFY(doc->project().findClip(id)->y > 0.1);
        QTest::qWait(300);
        const QString big = qEnvironmentVariable("OMC_SHOTS");
        if (!big.isEmpty()) { tl->zoomBy(3); QTest::qWait(1200); tl->select({track("A1").clips[1].id, track("V1").clips[1].id}); QTest::qWait(400); shot("sound"); tl->zoomToFit(); }
    }

    void playAndExport()
    {
        QTest::mouseClick(vp, Qt::LeftButton, {}, {x(0), 10});
        QTest::keyClick(w.get(), Qt::Key_Space);
        QTest::qWait(1500);
        QVERIFY2(tl->playhead() > 20 && tl->playhead() < 50, qPrintable(QString::number(tl->playhead())));
        QTest::keyClick(w.get(), Qt::Key_Space);
        ExportDialog d(doc->snapshot(), m_dir.filePath("film.mp4"), w.get());
        d.show();
        QPushButton *go = nullptr;
        for (auto *b : d.findChildren<QPushButton *>()) if (b->isDefault()) go = b;
        QTRY_VERIFY_WITH_TIMEOUT(go->isEnabled(), 20000);
        QComboBox *sound = nullptr, *kind = nullptr;
        for (auto *c : d.findChildren<QComboBox *>()) { if (c->findData("flac") >= 0) sound = c; if (c->findData(false) >= 0 && c->count() == 2) kind = c; }
        QVERIFY(sound && kind);
        auto *path = d.findChild<QLineEdit *>();
        QCOMPARE(sound->currentData().toString(), QString("aac")); // compressed by default
        const QString real = path->text();
        path->setText(QString::fromUtf8("Vidéos/Mon film.mp4"));
        shot("export", &d);
        sound->setCurrentIndex(sound->findData("pcm"));
        QVERIFY(path->text().endsWith("/Mon film.mkv")); // MP4 cannot hold it
        kind->setCurrentIndex(1);
        sound->setCurrentIndex(sound->findData("flac"));
        QVERIFY(path->text().endsWith("/Mon film.flac"));
        for (auto *c : d.findChildren<QComboBox *>()) { if (c->findData(384000) >= 0) c->setCurrentIndex(c->findData(384000)); if (c->count() == 3 && c->findData(32) >= 0) c->setCurrentIndex(c->findData(32)); }
        shot("export-flac", &d);
        for (auto *c : d.findChildren<QComboBox *>()) if (c->findData(384000) >= 0) c->setCurrentIndex(c->findData(48000));
        kind->setCurrentIndex(0);
        sound->setCurrentIndex(sound->findData("aac"));
        path->setText(real);
        go->click();
        QTRY_VERIFY_WITH_TIMEOUT(go->isEnabled(), 120000);
        QVERIFY(QFileInfo(m_dir.filePath("film.mp4")).size() > 10000);
        d.close();
        if (const auto s = qEnvironmentVariable("OMC_SHOTS"); !s.isEmpty()) { QFile::remove(s + "/film.mp4"); QFile::copy(m_dir.filePath("film.mp4"), s + "/film.mp4"); }
    }

    void cleanupTestCase() { doc->undoStack()->setClean(); w.reset(); }
};

QTEST_MAIN(UiTests)
#include "ui_tests.moc"
