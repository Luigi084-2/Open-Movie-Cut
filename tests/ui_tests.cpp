// SPDX-License-Identifier: GPL-3.0-or-later
// Drives the real main window with simulated mouse, keyboard and drops.
// OMC_SHOTS=folder also saves screenshots (used for the README).
#include "core/Edit.h"
#include "ui/RampEditor.h"
#include "media/Media.h"
#include "render/Layout.h"
#include "ui/EffectsPanel.h"
#include "ui/AnglesPanel.h"
#include "ui/CurvesPanel.h"
#include "ui/EffectsPanel.h"
#include "ui/ExportDialog.h"
#include "ui/Inspector.h"
#include "ui/MainWindow.h"
#include "ui/MediaBin.h"
#include "ui/ObjectPanel.h"
#include "ui/StudioCanvas.h"
#include "ui/StudioWindow.h"
#include "ui/UpdateDialog.h"
#include "update/Updater.h"
#include "ui/PreviewPanel.h"
#include "ui/Theme.h"
#include <QComboBox>
#include <QDir>
#include <QDockWidget>
#include <QLineEdit>
#include <QListWidget>
#include <QMimeData>
#include <QMouseEvent>
#include <QProcess>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QStackedWidget>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QWindow>
#include <QCheckBox>
#include <QMessageBox>
#include <QTextBrowser>
#include <QTimer>
#include <QPainter>
#include <QToolButton>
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
        // A road sign crossing a landscape-like picture.
        QCOMPARE(QProcess::execute("ffmpeg", {"-v", "error", "-y", "-f", "lavfi", "-i", "gradients=s=1280x720:r=25:d=8:c0=0x1c3a6e:c1=0xff9a3c:c2=0x7a3b2e:x0=0:y0=0:x1=0:y1=720:n=3:speed=0.00001",
            "-f", "lavfi", "-i", "color=0xf4c400:s=200x120:r=25:d=8,drawbox=6:6:188:108:0x111111:6,drawbox=30:36:40:48:0xc01818:fill,drawbox=84:30:30:60:0x111111:fill,drawbox=128:46:44:26:0x1840c0:fill",
            "-f", "lavfi", "-i", "aevalsrc='0.6*sin(2*PI*220*t)*abs(sin(2*t))':d=8", "-filter_complex", "[0]drawgrid=w=160:h=120:t=2:c=white@0.12,drawbox=0:520:1280:200:0x26301c:fill,drawbox=900:300:120:220:0x3b2a22:fill,drawbox=1060:240:90:280:0x4a332a:fill,noise=alls=6[b];[b][1]overlay=x=200+4*n:y=260[v]",
            "-map", "[v]", "-map", "2:a", "-c:v", "libx264", "-preset", "ultrafast", "-crf", "16", "-pix_fmt", "yuv420p", "-c:a", "aac", "-shortest", m_dir.filePath("Sunset.mp4")}), 0);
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

    void dropTransitionOnACut()
    {
        const auto &t = track("V1");
        const int64_t cut = t.clips[1].start; const QString right = t.clips[1].id;
        QCOMPARE(t.clips[0].end(), cut);
        QMimeData m; m.setData(kEffectMime, "transition:cube-left");
        drop(vp, &m, {x(cut) - 12, y("V1")}); // on the end of the left-hand clip
        QCOMPARE(doc->project().findClip(right)->in_.type, QString("cube-left"));
        QCOMPARE(track("A1").clips[1].in_.type, QString("dissolve")); // the sound follows
        const auto len = doc->project().findClip(right)->in_.length;
        QCOMPARE(len, 25);
        // Pull one end: longer on both sides. Then select it and delete it.
        const double half = double(edit::transitionSpan(track("V1"), 1, edit::Edge::Left).length) / 2;
        const QPoint edge{x(cut + int64_t(half)) - 1, y("V1") + 7};
        drag(edge, edge + QPoint(int(10 * tl->zoom()), 0));
        QVERIFY2(doc->project().findClip(right)->in_.length > len + 10, qPrintable(QString::number(doc->project().findClip(right)->in_.length)));
        QTest::mouseClick(vp, Qt::LeftButton, {}, {x(cut), y("V1") + 7});
        QCOMPARE(tl->selectedTransition().clip, right);
        QTest::keyClick(w.get(), Qt::Key_Delete);
        QVERIFY(doc->project().findClip(right)->in_.type.isEmpty());
        QCOMPARE(track("V1").clips.size(), size_t(3));
        // Select everything, one double-click: a transition on every cut.
        QTest::keyClick(w.get(), Qt::Key_A, Qt::ControlModifier);
        emit w->findChild<EffectsPanel *>()->applyRequested("transition:page-corner");
        QCOMPARE(track("V1").clips[1].in_.type, QString("page-corner")); QCOMPARE(track("V1").clips[2].in_.type, QString("page-corner"));
        QTest::mouseClick(vp, Qt::LeftButton, {}, {x(track("V1").clips[2].start), 10});
        w->findChild<EffectsPanel *>()->window(); for (auto *d : w->findChildren<QDockWidget *>()) if (d->objectName() == "effects") d->raise();
        QTest::qWait(900);
        shot("transitions");
    }

    void coloursAndSounds()
    {
        const QString v = track("V1").clips[2].id, a = track("A1").clips[2].id;
        QMimeData m; m.setData(kEffectMime, "look:cinema");
        drop(vp, &m, {x(track("V1").clips[2].start + 60), y("A1")}); // dropped on the sound: goes to its picture
        QVERIFY(!doc->project().findClip(v)->grade.neutral());
        tl->select({v, a});
        auto *in = w->findChild<Inspector *>();
        in->setCurrentIndex(Inspector::Colour);
        const Grade before = doc->project().findClip(v)->grade;
        emit in->autoColourRequested(v);
        QTRY_VERIFY(!(doc->project().findClip(v)->grade == before));
        QTest::keyClick(w.get(), Qt::Key_Z, Qt::ControlModifier);
        QVERIFY(doc->project().findClip(v)->grade == before);
        auto *panel = w->findChild<EffectsPanel *>(); panel->setCurrentIndex(1);
        QTest::mouseClick(vp, Qt::LeftButton, {}, {x(track("V1").clips[2].start + 50), 10});
        QTest::qWait(1500);
        shot("colours");
        emit panel->applyRequested("sound:voice");
        QCOMPARE(doc->project().findClip(a)->sound.lowCut, 90.0);
        in->setCurrentIndex(Inspector::SoundPage); panel->setCurrentIndex(2);
        emit in->loudnessRequested({a}, -14);
        QTRY_VERIFY(doc->project().findClip(a)->sound.gain != 0);
        QTest::qWait(300);
        shot("sounds");
    }

    void followAnObject()
    {
        const Clip c = track("V1").clips[1];
        tl->select({c.id});
        QTest::mouseClick(vp, Qt::LeftButton, {}, {x(c.start + 30), 10});
        QTest::keyClick(w.get(), Qt::Key_K);
        auto *canvas = w->findChild<PreviewCanvas *>();
        const QSizeF s = QSizeF(1280, 720).scaled(QSizeF(canvas->size()) - QSizeF(16, 16), Qt::KeepAspectRatio);
        const QPointF o((canvas->width() - s.width()) / 2, (canvas->height() - s.height()) / 2);
        // The sign of the test video: 200 x 120 around (300 + 4 n, 320), n = source frame.
        const int64_t n = tl->playhead() - c.start + c.in;
        auto at = [&](double px, double py) { return QPoint(int(o.x() + px * s.width() / 1280), int(o.y() + py * s.height() / 720)); };
        const QPoint a = at(300 + 4.0 * double(n) - 104, 256), b = at(300 + 4.0 * double(n) + 104, 384);
        QTest::mousePress(canvas, Qt::LeftButton, {}, a);
        QMouseEvent e(QEvent::MouseMove, b, canvas->mapToGlobal(b), Qt::NoButton, Qt::LeftButton, {}); QApplication::sendEvent(canvas, &e);
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, b);
        QTRY_COMPARE_WITH_TIMEOUT(doc->project().findClip(c.id)->trackers.size(), size_t(1), 60000);
        const auto k = doc->project().findClip(c.id)->trackers[0];
        QCOMPARE(int64_t(k.motion->points.size()), c.length);
        const double off = k.motion->points.back().x * 1280 - (300 + 4.0 * double(c.in + c.length - 1));
        QVERIFY2(std::abs(off) < 8, qPrintable(QString::number(off)));
        emit w->findChild<Inspector *>()->titleOnTrackerRequested(c.id, k.id);
        { bool on = false; for (auto &t : doc->project().tracks) for (auto &q : t.clips) on |= q.followId == k.id; QVERIFY(on); }
        doc->apply("x", [&](Project &p) { for (auto &t : p.tracks) for (auto &q : t.clips) if (q.followId == k.id) q.text = "Suivi !"; });
        tl->select({c.id});
        QTest::qWait(700);
        shot("tracking");
        doc->undoStack()->undo(); doc->undoStack()->undo();
        // A 3D object on it, then another shape drawn by hand.
        auto *in = w->findChild<Inspector *>();
        MediaItem cube; QString err; QVERIFY2(probeMedia(OMC_TEST_DATA "/speaker.step", cube, &err), qPrintable(err));
        const int steps = doc->undoStack()->index();
        doc->apply("cube", [&](Project &p) { p.media.push_back(cube); });
        emit in->objectOnTrackerRequested(c.id, k.id, cube.id);
        const Clip *o3 = nullptr;
        for (auto &t : doc->project().tracks) for (auto &q : t.clips) if (q.object) o3 = &q;
        QVERIFY(o3); QCOMPARE(o3->followId, k.id); QCOMPARE(o3->start, c.start); QCOMPARE(o3->length, c.length);
        const auto &pr = doc->project();
        const QPointF centre = placement(pr, *o3, {1280, 720}, {1280, 720}, c.start + 20).map(QPointF(640, 360));
        QVERIFY2(std::abs(centre.x() - (300 + 4.0 * double(c.in + 20))) < 8 && std::abs(centre.y() - 320) < 8, qPrintable(QString("%1 %2").arg(centre.x()).arg(centre.y())));
        QTest::qWait(1500);
        shot("tracking-3d");
        tl->select({c.id}); in->setCurrentIndex(Inspector::Tracking);
        emit in->trackerShapeRequested(c.id, k.id);
        const double cx = 300 + 4.0 * double(tl->playhead() - c.start + c.in), cy = 320;
        auto drag = [&](QPoint q) { QMouseEvent m(QEvent::MouseMove, q, canvas->mapToGlobal(q), Qt::NoButton, Qt::LeftButton, {}); QApplication::sendEvent(canvas, &m); };
        QTest::mousePress(canvas, Qt::LeftButton, {}, at(cx + 110, cy));
        for (int i = 1; i <= 90; ++i) drag(at(cx + 110 * std::cos(i * .0698), cy + 75 * std::sin(i * .0698)));
        shot("lasso");
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, at(cx + 110, cy));
        QCOMPARE(int(doc->project().findClip(c.id)->trackers[0].shape), int(MaskShape::Free));
        const auto line = doc->project().findClip(c.id)->trackers[0].points;
        QVERIFY(line.size() >= 6 && line.size() <= 24);
        double reach = 0; for (auto &q : line) reach = std::max(reach, std::abs(q.x())); QVERIFY2(reach > .9 && reach < 1.3, qPrintable(QString::number(reach)));
        doc->apply("blur", [&](Project &p) { p.findClip(c.id)->trackers[0].hide = Hide::Blur; });
        QTest::qWait(800);
        shot("tracking-shape");
        while (doc->undoStack()->index() > steps) doc->undoStack()->undo();
        // Followed from the start inside an outline drawn by hand.
        emit in->trackRequested(c.id, MaskShape::Free);
        QTest::mousePress(canvas, Qt::LeftButton, {}, at(cx + 100, cy));
        for (int i = 1; i <= 90; ++i) drag(at(cx + 100 * std::cos(i * .0698), cy + 60 * std::sin(i * .0698)));
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, at(cx + 100, cy));
        QTRY_COMPARE_WITH_TIMEOUT(doc->project().findClip(c.id)->trackers.size(), size_t(2), 60000);
        QCOMPARE(int(doc->project().findClip(c.id)->trackers[1].shape), int(MaskShape::Free));
        QCOMPARE(int64_t(doc->project().findClip(c.id)->trackers[1].motion->points.size()), c.length);
        while (doc->undoStack()->index() > steps) doc->undoStack()->undo();
    }

    void keysLayersAndParticles()
    {
        auto *in = w->findChild<Inspector *>();
        auto *curves = w->findChild<CurvesPanel *>();
        QVERIFY(curves);
        const int steps = doc->undoStack()->index();
        auto *canvas = w->findChild<PreviewCanvas *>();
        auto at = [&](double px, double py) { // project pixels -> widget
            const QSizeF s = QSizeF(1280, 720).scaled(QSizeF(canvas->size()) - QSizeF(16, 16), Qt::KeepAspectRatio);
            return QPoint(int((canvas->width() - s.width()) / 2 + px / 1280 * s.width()), int((canvas->height() - s.height()) / 2 + py / 720 * s.height()));
        };
        const Clip c = track("V1").clips[0];
        auto go = [&](int64_t f) { QTest::mouseClick(vp, Qt::LeftButton, {}, {x(f), 10}); QCOMPARE(tl->playhead(), f); };
        auto button = [&](const char *param) { for (auto *b : in->findChildren<KeyButton *>()) if (b->params.contains(param)) return b; return static_cast<KeyButton *>(nullptr); };
        tl->select({c.id}); in->setCurrentIndex(Inspector::Picture);
        go(c.start + 5);
        QCOMPARE(int(button("scale")->state()), int(KeyButton::Off));
        QTest::mouseClick(button("scale"), Qt::LeftButton);
        QTest::mouseClick(button("x"), Qt::LeftButton);
        QCOMPARE(int(button("scale")->state()), int(KeyButton::Key));
        go(c.start + 40);
        QTRY_COMPARE(int(button("scale")->state()), int(KeyButton::Animated));
        // Turning the wheel and pulling the picture now writes keys.
        QWheelEvent wheel(QPointF(at(640, 360)), canvas->mapToGlobal(QPointF(at(640, 360))), {}, {0, 480}, Qt::NoButton, {}, Qt::NoScrollPhase, false);
        QApplication::sendEvent(canvas, &wheel);
        auto drag = [&](QPoint q) { QMouseEvent m(QEvent::MouseMove, q, canvas->mapToGlobal(q), Qt::NoButton, Qt::LeftButton, {}); QApplication::sendEvent(canvas, &m); };
        QTest::mousePress(canvas, Qt::LeftButton, {}, at(640, 360)); drag(at(700, 380)); drag(at(840, 420)); QTest::mouseRelease(canvas, Qt::LeftButton, {}, at(840, 420));
        const Clip *k = doc->project().findClip(c.id);
        QCOMPARE(k->curves.size(), size_t(2)); QCOMPARE(k->curves.at("scale").size(), size_t(2)); QCOMPARE(k->curves.at("x").size(), size_t(2));
        QVERIFY(std::abs(k->curves.at("x").back().value - 200 / 1280.) < .01); QCOMPARE(k->x, c.x); QVERIFY(std::abs(k->y - 60 / 720.) < .01);
        QVERIFY(clipAt(*k, double(c.start + 20)).scale > c.scale && clipAt(*k, double(c.start + 20)).scale < k->curves.at("scale").back().value);
        // The curves: a key is pulled, one is added, and removed with the keyboard.
        auto *dock = qobject_cast<QDockWidget *>(curves->parentWidget()); dock->raise(); QTest::qWait(300);
        const QPointF from = curves->pointOf("x", 1); QVERIFY(!from.isNull());
        auto *area = curves->viewport();
        QTest::mousePress(area, Qt::LeftButton, {}, from.toPoint());
        { QMouseEvent m(QEvent::MouseMove, from + QPointF(-30, 12), area->mapToGlobal(from + QPointF(-30, 12)), Qt::NoButton, Qt::LeftButton, {}); QApplication::sendEvent(area, &m); }
        QTest::mouseRelease(area, Qt::LeftButton, {}, (from + QPointF(-30, 12)).toPoint());
        k = doc->project().findClip(c.id);
        QVERIFY(k->curves.at("x").back().frame < c.in + 40); QVERIFY(k->curves.at("x").back().value < 200 / 1280. - .005);
        const QPointF a = curves->pointOf("x", 0), b = curves->pointOf("x", 1);
        QTest::mouseDClick(area, Qt::LeftButton, {}, QPoint(int((a.x() + b.x()) / 2), int(a.y()) - 18));
        QCOMPARE(doc->project().findClip(c.id)->curves.at("x").size(), size_t(3));
        QTest::mouseClick(area, Qt::LeftButton, {}, curves->pointOf("x", 1).toPoint()); QTest::keyClick(curves, Qt::Key_Delete);
        QCOMPARE(doc->project().findClip(c.id)->curves.at("x").size(), size_t(2));
        go(c.start + 25); tl->select({c.id});
        QTest::qWait(800);
        shot("keys");
        while (doc->undoStack()->index() > steps) doc->undoStack()->undo();
        // An effect without any clip selected becomes a layer above the film; with one, it goes on it.
        auto *fx = w->findChild<EffectsPanel *>();
        qobject_cast<QDockWidget *>(fx->parentWidget())->raise(); fx->setCurrentIndex(3);
        tl->select({}); go(30);
        emit fx->applyRequested("fx:dream");
        const Clip *layer = nullptr; for (auto &t : doc->project().tracks) for (auto &q : t.clips) if (q.kind == ClipKind::Adjust) layer = &q;
        QVERIFY(layer); QCOMPARE(layer->start, 30); QVERIFY(layer->fx.glow > .5); QCOMPARE(tl->selection(), QStringList{layer->id});
        QTest::qWait(5000);
        shot("layer");
        tl->select({c.id}); emit fx->applyRequested("fx:glitch"); QVERIFY(doc->project().findClip(c.id)->fx.glitch > 0);
        while (doc->undoStack()->index() > steps) doc->undoStack()->undo();
        fx->setCurrentIndex(4); go(40);
        emit fx->applyRequested("particles:fireworks");
        const Clip *dots = nullptr; for (auto &t : doc->project().tracks) for (auto &q : t.clips) if (q.particles) dots = &q;
        QVERIFY(dots); QCOMPARE(dots->start, 40); QCOMPARE(int(track("V2").clips.size()), 1); // the title is still there
        go(65); tl->select({dots->id});
        const QString id = dots->id;
        QTest::mousePress(canvas, Qt::LeftButton, {}, at(640, 360)); drag(at(600, 380)); drag(at(440, 330)); QTest::mouseRelease(canvas, Qt::LeftButton, {}, at(440, 330)); // the emitter is placed by hand
        QVERIFY(doc->project().findClip(id)->x < -.1);
        QTest::qWait(3500);
        shot("particles");
        while (doc->undoStack()->index() > steps) doc->undoStack()->undo();
    }

    void compositing()
    {
        auto *in = w->findChild<Inspector *>(); auto *fx = w->findChild<EffectsPanel *>(); auto *canvas = w->findChild<PreviewCanvas *>();
        const int steps = doc->undoStack()->index();
        auto at = [&](double px, double py) {
            const QSizeF s = QSizeF(1280, 720).scaled(QSizeF(canvas->size()) - QSizeF(16, 16), Qt::KeepAspectRatio);
            return QPoint(int(std::lround((canvas->width() - s.width()) / 2 + px / 1280 * s.width())), int(std::lround((canvas->height() - s.height()) / 2 + py / 720 * s.height())));
        };
        auto pull = [&](QPoint a, QPoint b) { QTest::mousePress(canvas, Qt::LeftButton, {}, a); for (int i = 1; i <= 4; ++i) { const QPoint q = a + (b - a) * i / 4; QMouseEvent m(QEvent::MouseMove, q, canvas->mapToGlobal(q), Qt::NoButton, Qt::LeftButton, {}); QApplication::sendEvent(canvas, &m); } QTest::mouseRelease(canvas, Qt::LeftButton, {}, b); };
        auto go = [&](int64_t f) { QTest::mouseClick(vp, Qt::LeftButton, {}, {x(f), 10}); QCOMPARE(tl->playhead(), f); };
        auto chosen = [&] { return doc->project().findClip(tl->selection().value(0)); };
        auto combo = [&](const QString &with, int data) { for (auto *b : in->findChildren<QComboBox *>()) if (const int i = b->findText(with); i >= 0 && b->isVisibleTo(in)) { b->setCurrentIndex(data < 0 ? i : data); emit b->activated(b->currentIndex()); return true; } return false; };
        for (auto *d : w->findChildren<QDockWidget *>()) if (d->objectName() == "effects") d->raise();
        // A shape: pulled by its handles, turned.
        go(30); tl->select({}); fx->setCurrentIndex(EffectsPanel::Shapes);
        emit fx->applyRequested("shape:rect");
        QVERIFY(chosen() && chosen()->shape); QCOMPARE(chosen()->start, 30);
        const double was = chosen()->shape->w, half = was * 360; // .6 of the height: 432 pixels wide
        QTest::qWait(300);
        pull(at(640 + half, 360), at(640 + half + 100, 360)); QVERIFY2(std::abs(chosen()->shape->w - (half + 100) / 360) < .02, qPrintable(QString::number(chosen()->shape->w))); QCOMPARE(chosen()->x, 0.0);
        pull(at(640, 360 + .17 * 720), at(640, 360 + .25 * 720)); QVERIFY(std::abs(chosen()->shape->h - .5) < .02);
        pull(at(640, 300), at(740, 330)); QVERIFY(std::abs(chosen()->x - 100 / 1280.) < .01); // the shape itself moves
        doc->undoStack()->undo();
        { const QSizeF s = QSizeF(1280, 720).scaled(QSizeF(canvas->size()) - QSizeF(16, 16), Qt::KeepAspectRatio); const QPoint top = at(640, 180) - QPoint(0, 26); pull(top, at(640, 360) + QPoint(int(s.height() / 3), 0)); QVERIFY2(std::abs(chosen()->rotation - 90) < 1, qPrintable(QString::number(chosen()->rotation))); }
        QVERIFY(combo(styleText("Multiply"), -1)); QCOMPARE(int(chosen()->blend), int(Blend::Multiply));
        // Drawn by hand: closed by its first point, then one point pulled.
        go(30); tl->select({}); canvas->drawShape(); QVERIFY(canvas->drawing());
        for (QPoint q : {at(300, 200), at(500, 180), at(520, 400), at(280, 420), at(300, 200)}) QTest::mouseClick(canvas, Qt::LeftButton, {}, q);
        QVERIFY(!canvas->drawing()); QVERIFY(chosen() && chosen()->shape && chosen()->shape->kind == ShapeKind::Free); QCOMPARE(int(chosen()->shape->points.size()), 4); QVERIFY(chosen()->shape->closed);
        const QPointF p2 = chosen()->shape->points[2]; pull(at(520, 400), at(600, 450)); QVERIFY(chosen()->shape->points[2].x() > p2.x() + .5); QTest::mouseClick(canvas, Qt::RightButton, {}, at(600, 450)); QCOMPARE(int(chosen()->shape->points.size()), 3);
        // An open line, ended by a double-click.
        go(30); tl->select({}); canvas->drawShape(); QTest::mouseClick(canvas, Qt::LeftButton, {}, at(200, 600)); QTest::mouseClick(canvas, Qt::LeftButton, {}, at(600, 500)); QTest::mouseClick(canvas, Qt::LeftButton, {}, at(1000, 600)); QTest::mouseDClick(canvas, Qt::LeftButton, {}, at(1000, 600));
        QVERIFY(chosen() && chosen()->shape && !chosen()->shape->closed); QCOMPARE(int(chosen()->shape->points.size()), 3); QVERIFY(chosen()->shape->stroke > 0);
        while (doc->undoStack()->index() > steps) doc->undoStack()->undo();
        // The film inside the letters of a title, which itself comes from the panel.
        const Clip film = track("V1").clips[0];
        go(film.start + 40); tl->select({}); fx->setCurrentIndex(EffectsPanel::Texts);
        emit fx->applyRequested("text:pop"); const QString title = tl->selection().value(0); QCOMPARE(chosen()->motion.in, QString("pop"));
        emit fx->applyRequested("text:gold"); QCOMPARE(tl->selection().value(0), title); QCOMPARE(chosen()->motion.in, QString("zoom")); QVERIFY(chosen()->style.gradient); // same title, another style
        doc->apply("test", [&](Project &p) { Clip *c = p.findClip(title); c->text = "OPEN MOVIE\nCUT"; c->textSize = .27; });
        for (auto *s : in->findChildren<QScrollArea *>()) s->verticalScrollBar()->setValue(0);
        QCOMPARE(int(edit::nthOfTrack(doc->project(), [&] { int t; doc->project().findClip(title, &t); return t; }())), 2); // above the title that is already there
        // Every kind of page exists in the panel, each with its tiles.
        for (int i = 0; i < 7; ++i) { fx->setCurrentIndex(i); QVERIFY(fx->findChild<QStackedWidget *>()->currentWidget()->findChild<QListWidget *>()->count() > 5); }
        // Dropped from the panel onto an empty place, and onto a title.
        { fx->setCurrentIndex(EffectsPanel::Shapes); auto *m = new QMimeData; m->setData(kEffectMime, "shape:star"); drop(vp, m, {x(film.start + 10), y("V1") - 62 * 3}); QVERIFY(chosen()->shape); QCOMPARE(int(chosen()->shape->kind), int(ShapeKind::Star)); doc->undoStack()->undo(); }
        while (doc->undoStack()->index() > steps) doc->undoStack()->undo();
        // A film of its own, with everything: the video seen through the letters, over a gradient.
        QString cut, ring;
        doc->apply("demo", [&](Project &p) {
            const Clip seen = film;
            for (auto &t : p.tracks) t.clips.clear();
            const int64_t n = 150;
            edit::addShape(p, "back", 0, n, 0);
            Clip v = seen; v.id = cut = newId(); v.linkId.clear(); v.start = 0; v.in = 0; v.length = std::min(n, v.length); v.in_ = v.out_ = {}; v.fadeIn = v.fadeOut = 0; v.trackers.clear(); v.curves.clear(); v.matte = Matte::Alpha; v.scale = 1.05;
            while (edit::nthOfTrack(p, 0) < 4) edit::addTrack(p, true);
            for (size_t t = 0; t < p.tracks.size(); ++t) if (p.tracks[t].video && edit::nthOfTrack(p, int(t)) == 1) p.tracks[t].clips = {v};
            Clip &c = *p.findClip(edit::addTitle(p, "OPEN MOVIE\nCUT", 0, v.length, 2)); c.textSize = .27; c.shadow = false; c.style.leading = .82; c.y = -.06; c.motion.in = "rise";
            Clip &u = *p.findClip(edit::addShape(p, "underline", 12, n - 12, 3)); u.y = .3;
            Clip &k = *p.findClip(edit::addTitle(p, QString::fromUtf8("La vidéo dans les lettres"), 12, n - 12, 4)); applyText(k, "cinema"); k.y = .4; k.motion.time = .7;
        });
        tl->select({cut}); go(40); fx->setCurrentIndex(EffectsPanel::Texts); QTest::qWait(2500); shot("texts");
        doc->undoStack()->undo();
        doc->apply("demo", [&](Project &p) {
            for (auto &t : p.tracks) if (t.video) std::erase_if(t.clips, [&](auto &c) { return c.kind == ClipKind::Title; });
            const int64_t n = 90, s = film.start;
            { Clip &c = *p.findClip(edit::addShape(p, "circle", s, n, 1)); ring = c.id; c.x = -.188; c.y = -.058; c.shape.edit([](Shape &k) { k.w = .42; k.h = .3; }); }
            { Clip &c = *p.findClip(edit::addShape(p, "arrow", s + 8, n, 2)); c.x = .16; c.y = -.2; c.rotation = 160; c.shape.edit([](Shape &k) { k.w = .5; }); }
            { Clip &c = *p.findClip(edit::addTitle(p, QString::fromUtf8("Regardez ici !"), s + 12, n, 3)); applyText(c, "viral"); c.textSize = .085; c.x = .3; c.y = -.34; }
            { Clip &c = *p.findClip(edit::addTitle(p, QString::fromUtf8("Luigi Laplace\nOpen-Movie-Cut"), s, n, 4)); applyText(c, "lower"); }
        });
        tl->select({ring}); go(film.start + 24); fx->setCurrentIndex(EffectsPanel::Shapes); QTest::qWait(2500); shot("shapes");
        while (doc->undoStack()->index() > steps) doc->undoStack()->undo();
        QTest::qWait(200);
    }

    void timeAndNests()
    {
        auto *in = w->findChild<Inspector *>(); auto *ramp = w->findChild<RampEditor *>(); auto *bin = w->findChild<MediaBin *>(); auto *crumbs = w->findChild<QWidget *>("crumbs");
        auto press = [&](const char *key) { for (auto *a : w->findChildren<QAction *>()) if (a->shortcut() == QKeySequence(key)) { QVERIFY2(a->isEnabled(), key); a->trigger(); return; } QFAIL(key); }; // without depending on the focus
        const int steps = doc->undoStack()->index();
        const Clip film = track("V1").clips[0]; const auto now = [&] { return *doc->project().findClip(film.id); };
        tl->select(edit::withLinked(doc->project(), {film.id})); in->setCurrentIndex(Inspector::Picture);
        QTest::mouseClick(vp, Qt::LeftButton, {}, {x(film.start + 30), 10});
        QVERIFY(ramp->isVisibleTo(in)); QVERIFY(crumbs->isHidden());
        for (auto *s : in->findChildren<QScrollArea *>()) s->ensureWidgetVisible(ramp);
        // Double-click: a slow moment. Its point is then pulled, and removed.
        QTest::mouseDClick(ramp, Qt::LeftButton, {}, QPoint(ramp->width() / 2, ramp->height() - 30));
        QCOMPARE(int(now().ramp.size()), 3); QVERIFY(now().ramp[1].value < .3); QVERIFY(now().length > film.length + 5); QCOMPARE(int(now().fill), int(Fill::Generate));
        const QPoint a = ramp->pointOf(1).toPoint(), b = a - QPoint(20, 40); const double before = now().ramp[1].value;
        QTest::mousePress(ramp, Qt::LeftButton, {}, a); for (int i = 1; i <= 4; ++i) { const QPoint q = a + (b - a) * i / 4; QMouseEvent m(QEvent::MouseMove, q, ramp->mapToGlobal(q), Qt::NoButton, Qt::LeftButton, {}); QApplication::sendEvent(ramp, &m); } QTest::mouseRelease(ramp, Qt::LeftButton, {}, b);
        QVERIFY(now().ramp[1].value > before * 2); QCOMPARE(int(now().ramp.size()), 3);
        doc->undoStack()->undo(); QVERIFY(std::abs(now().ramp[1].value - before) < 1e-9);
        QTest::mouseClick(ramp, Qt::RightButton, {}, ramp->pointOf(1).toPoint()); QCOMPARE(int(now().ramp.size()), 2);
        for (auto *c : in->findChildren<QComboBox *>()) if (const int i = c->findData("moment"); i >= 0) { c->setCurrentIndex(i); emit c->activated(i); }
        QCOMPARE(int(now().ramp.size()), 4);
        if (const auto &t = track("A1"); !t.clips.empty()) for (auto &c : t.clips) if (c.linkId == film.linkId && !film.linkId.isEmpty()) QCOMPARE(c.length, now().length);
        press("R"); QVERIFY(now().mirror >= 0); press("R"); QVERIFY(now().mirror < 0);
        press("R");
        QTest::mouseClick(vp, Qt::LeftButton, {}, {x(now().start + now().length / 2), 10}); tl->select({film.id});
        QTest::qWait(3000);
        for (auto *s : in->findChildren<QScrollArea *>()) s->ensureWidgetVisible(ramp, 0, 120);
        QTest::qWait(200); shot("speed");
        while (doc->undoStack()->index() > steps) doc->undoStack()->undo();
        // F: a still picture, what follows waits.
        QTest::mouseClick(vp, Qt::LeftButton, {}, {x(film.start + 20), 10}); tl->select({film.id}); const int64_t whole = doc->project().duration(); const Clip follower = track("V1").clips[1];
        press("F"); QVERIFY(doc->project().findClip(tl->selection().value(0))->still >= 0); QCOMPARE(doc->project().findClip(follower.id)->start, follower.start + doc->project().toFrames(2)); doc->undoStack()->undo();
        // Nested, opened by a double-click, changed inside, and back.
        QStringList ids; for (auto &t : doc->project().tracks) for (auto &c : t.clips) if (c.start < film.end()) ids << c.id;
        tl->select(ids); press("Ctrl+G");
        const QString nest = tl->selection().value(0); const Clip n = *doc->project().findClip(nest); const auto *m = doc->project().findMedia(n.mediaId); QVERIFY(m && m->nest); const QString id = m->id;
        QCOMPARE(doc->project().duration(), whole); QCOMPARE(bin->count(), int(doc->project().media.size() + doc->project().multicams.size()));
        QTest::mouseClick(vp, Qt::LeftButton, {}, {x(n.start + 25), 10}); const int row = [&] { int t = 0; doc->project().findClip(nest, &t); return t; }();
        QTest::mouseDClick(vp, Qt::LeftButton, {}, {x(n.start + n.length / 2), y(qPrintable(doc->project().tracks[size_t(row)].name))});
        QCOMPARE(doc->project().inside, QStringList{id}); QVERIFY(crumbs->isVisible()); QCOMPARE(tl->playhead(), 25); QVERIFY(doc->project().findClip(film.id));
        press("T"); QCOMPARE(doc->project().inside.size(), 1);
        { auto *play = w->findChild<PreviewCanvas *>(); play->setFocus(); }
        for (auto *d : w->findChildren<QDockWidget *>()) if (d->objectName() == "library") d->raise();
        QTest::qWait(2500); shot("nested");
        w->findChild<QPushButton *>("nestBack")->click(); QVERIFY(doc->project().inside.isEmpty()); QVERIFY(crumbs->isHidden()); QCOMPARE(tl->playhead(), n.start + 25);
        doc->undoStack()->undo(); QCOMPARE(doc->project().inside.size(), 1); QVERIFY(crumbs->isVisible()); // undone where it was done
        w->findChild<QPushButton *>("nestBack")->click(); tl->select({nest}); press("Ctrl+Shift+G"); QCOMPARE(tl->selection().size(), ids.size()); QCOMPARE(doc->project().duration(), whole);
        while (doc->undoStack()->index() > steps) doc->undoStack()->undo();
        QVERIFY(doc->project().inside.isEmpty()); QTest::qWait(300);
    }

    void slowMotion()
    {
        auto *in = w->findChild<Inspector *>();
        const int steps = doc->undoStack()->index();
        const Clip c = track("V1").clips[1], next = track("V1").clips[2];
        tl->select({c.id}); in->setCurrentIndex(Inspector::Picture);
        in->setSpeed(0.4);
        const Clip s = *doc->project().findClip(c.id);
        QCOMPARE(s.speed, 0.4); QCOMPARE(s.length, std::llround(double(c.length) / 0.4)); QCOMPARE(int(s.fill), int(Fill::Generate));
        QCOMPARE(doc->project().findClip(next.id)->start, s.end());
        QTest::mouseClick(vp, Qt::LeftButton, {}, {x(s.start + 61), 10});
        tl->select({c.id});
        QTest::qWait(2500);
        shot("slow-motion");
        in->setSpeed(1); QCOMPARE(doc->project().findClip(c.id)->length, c.length); QCOMPARE(doc->project().findClip(next.id)->start, next.start);
        while (doc->undoStack()->index() > steps) doc->undoStack()->undo();
        ExportDialog d(doc->snapshot(), "/tmp/x.mp4", w.get()); d.show();
        for (auto *b : d.findChildren<QComboBox *>()) if (const int i = b->findText("60 fps"); i >= 0) b->setCurrentIndex(i);
        QTest::qWait(1500);
        if (const auto dir = qEnvironmentVariable("OMC_SHOTS"); !dir.isEmpty()) d.grab().save(dir + "/export-60.png");
    }

    void playAndExport()
    {
        // The offscreen platform does not give the focus back when a dialog closes.
        w->windowHandle()->requestActivate();
        if (!QTest::qWaitForWindowActive(w.get(), 1000)) { w->hide(); w->show(); w->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(w.get())); }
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
        for (auto *c : d.findChildren<QComboBox *>()) { if (c->findData("flac") >= 0) sound = c; if (c->itemData(0).typeId() == QMetaType::Bool && c->itemData(0).toBool()) kind = c; }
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

    // A 3D file: dropped, placed with the mouse, painted, animated, sent along a path.
    void object3D()
    {
        w->activateWindow(); // the export window had the keyboard
        QVERIFY(QTest::qWaitForWindowActive(w.get()));
        auto *bin = w->findChild<MediaBin *>();
        auto *canvas = w->findChild<PreviewCanvas *>();
        auto *panel = w->findChild<ObjectPanel *>();
        auto *mime = new QMimeData;
        const QString model = QStringLiteral(OMC_TEST_DATA "/speaker.step");
        mime->setUrls({QUrl::fromLocalFile(model)});
        tl->select({});
        QTest::keyClick(w.get(), Qt::Key_Home);
        const int had = int(doc->project().media.size());
        drop(bin, mime, {20, 20});
        QTRY_COMPARE_WITH_TIMEOUT(int(doc->project().media.size()), had + 1, 60000);
        const QString media = doc->project().media.back().id;
        QCOMPARE(doc->project().media.back().kind, MediaKind::Model);
        emit bin->addRequested(media);
        QString id;
        for (auto &t : doc->project().tracks) for (auto &c : t.clips) if (c.mediaId == media) id = c.id;
        QVERIFY(!id.isEmpty());
        tl->select({id});
        QTest::keyClick(w.get(), Qt::Key_Right);
        auto obj = [&]() -> const Object3D & { return *doc->project().findClip(id)->object; };
        QTRY_VERIFY(panel->isVisible());
        auto mouse = [&](QPointF a, QPointF b, Qt::KeyboardModifiers m = {}) {
            QTest::mousePress(canvas, Qt::LeftButton, m, a.toPoint());
            for (int i = 1; i <= 5; ++i) { const QPointF p = a + (b - a) * i / 5; QMouseEvent e(QEvent::MouseMove, p, canvas->mapToGlobal(p), Qt::NoButton, Qt::LeftButton, m); QApplication::sendEvent(canvas, &e); }
            QTest::mouseRelease(canvas, Qt::LeftButton, m, b.toPoint());
        };
        auto at = [&](QVector3D v) { // world to widget
            const Clip &c = *doc->project().findClip(id);
            const QSize s(doc->project().width, doc->project().height);
            const QSizeF f = QSizeF(s).scaled(QSizeF(canvas->size()) - QSizeF(16, 16), Qt::KeepAspectRatio);
            const QPointF q = *View3D::make(doc->project(), c, s, double(tl->playhead())).project(v);
            return QPointF((canvas->width() - f.width()) / 2 + q.x() * f.width() / s.width(), (canvas->height() - f.height()) / 2 + q.y() * f.height() / s.height());
        };
        // The red arrow moves along X only.
        QVERIFY(tl->playhead() < doc->project().findClip(id)->end()); // still in view
        const Pose p0 = obj().pose;
        QPointF tip = at({0.2f, 0, 0});
        mouse(tip, tip + (at({0.3f, 0, 0}) - at({0, 0, 0})));
        QVERIFY2(std::abs(obj().pose.x - p0.x - 0.3) < 0.03, qPrintable(QString::number(obj().pose.x)));
        QCOMPARE(obj().pose.y, p0.y); QCOMPARE(obj().pose.z, p0.z);
        // The object follows the mouse, at the same place under it.
        const QPointF mid = at({float(obj().pose.x), 0, 0});
        mouse(mid, at({0, 0, 0}));
        QVERIFY(std::hypot(at({float(obj().pose.x), float(obj().pose.y), float(obj().pose.z)}).x() - at({0, 0, 0}).x(), 0) < 3);
        // Turning: the green ring, seen almost from the side, turns around Y only.
        canvas->setTool(Tool3D::Rotate);
        const Pose p1 = obj().pose;
        const QPointF front = at({float(p1.x), float(p1.y), float(p1.z) + 0.27f});
        mouse(front, front + QPointF(60, 0));
        QVERIFY2(obj().pose.ry > p1.ry + 5, qPrintable(QString("%1 %2").arg(p1.ry).arg(obj().pose.ry))); QCOMPARE(obj().pose.rx, p1.rx); QCOMPARE(obj().pose.rz, p1.rz);
        doc->undoStack()->undo();
        QCOMPARE(obj().pose.ry, p1.ry);
        if (qEnvironmentVariableIsSet("OMC_SHOTS")) QTest::qWait(12000);
        shot("3d-rotate");
        // Painting: the cabinet in varnished walnut, the rest keeps the colours of the file.
        canvas->setTool(Tool3D::Paint);
        QComboBox *scope = nullptr;
        for (auto *c : panel->findChildren<QComboBox *>()) if (c->count() == 3) scope = c;
        QVERIFY(scope);
        scope->setCurrentIndex(1); emit scope->activated(1);
        QListWidget *materials = nullptr; for (auto *l : panel->findChildren<QListWidget *>()) if (l->objectName() != "scene") materials = l;
        for (int i = 0; i < int(materialPresets().size()); ++i) if (QString(materialPresets()[size_t(i)].id) == "walnut") { materials->setCurrentRow(i); emit materials->itemClicked(materials->item(i)); }
        QVERIFY(obj().paints.empty());
        const auto mesh = loadMesh(model);
        QPointF cabinet; // a point of the picture where the cabinet is seen
        for (float y = -0.25f; y < 0.25f && cabinet.isNull(); y += 0.02f)
            for (float x = -0.2f; x < 0.2f; x += 0.02f) {
                const QPointF q = at({x, y, 0});
                const QSize s(doc->project().width, doc->project().height);
                const auto v = View3D::make(doc->project(), *doc->project().findClip(id), s, double(tl->playhead()));
                if (const auto t = touch(v, *mesh, *v.project({x, y, 0})); t && t.part == 0) { cabinet = q; break; }
            }
        QVERIFY(!cabinet.isNull());
        QTest::mouseClick(canvas, Qt::LeftButton, {}, cabinet.toPoint());
        QCOMPARE(int(obj().paints.size()), 1); QCOMPARE(obj().paints[0].scope, Scope::Part); QCOMPARE(obj().paints[0].target, 0); QCOMPARE(obj().paints[0].material.pattern, 3);
        QTest::qWait(qEnvironmentVariableIsSet("OMC_SHOTS") ? 30000 : 300);
        shot("3d-paint");
        // A path, drawn by clicking on the floor.
        canvas->setTool(Tool3D::Path);
        for (QVector3D v : {QVector3D(0.45f, 0, 0.3f), QVector3D(0.75f, 0, -0.6f), QVector3D(-0.6f, 0, -1.2f)}) QTest::mouseClick(canvas, Qt::LeftButton, {}, at(v + QVector3D(float(p1.x), float(p1.y), float(p1.z))).toPoint());
        QCOMPARE(int(obj().path.points.size()), 4);
        QVERIFY2((obj().path.points[2] - QVector3D(0.75f, 0, -0.6f)).length() < 0.08f, qPrintable(QString("%1 %2").arg(obj().path.points[2].x()).arg(obj().path.points[2].z())));
        QCOMPARE(obj().path.to - obj().path.from, doc->project().findClip(id)->length - 1);
        const float high = obj().path.points[2].y();
        const QPointF third = at(obj().path.points[2] + QVector3D(float(p1.x), float(p1.y), float(p1.z)));
        mouse(third, third - QPointF(0, 30), Qt::ShiftModifier); // Shift: height
        QVERIFY(obj().path.points[2].y() > high + 0.05f);
        for (int i = 0; i < 20; ++i) QTest::keyClick(w.get(), Qt::Key_Right);
        QTest::qWait(qEnvironmentVariableIsSet("OMC_SHOTS") ? 20000 : 300);
        shot("3d-path");
        QTest::mouseClick(canvas, Qt::RightButton, {}, at(obj().path.points[3] + QVector3D(float(p1.x), float(p1.y), float(p1.z))).toPoint());
        QCOMPARE(int(obj().path.points.size()), 3);
        // Keys: start, go further, move. The object is then between the two.
        canvas->setTool(Tool3D::Move);
        doc->apply("clean", [&](Project &p) { p.findClip(id)->object.edit([](Object3D &o) { o.path = {}; }); });
        while (tl->playhead() > doc->project().findClip(id)->start) QTest::keyClick(w.get(), Qt::Key_Left);
        QToolButton *key = nullptr;
        key = panel->findChild<QToolButton *>("key");
        QVERIFY(key); key->click();
        QCOMPARE(int(obj().keys.size()), 1);
        for (int i = 0; i < 20; ++i) QTest::keyClick(w.get(), Qt::Key_Right);
        const QPointF body = at(QVector3D(float(p1.x), float(p1.y), float(p1.z)));
        mouse(body, body + QPointF(80, 0));
        QCOMPARE(int(obj().keys.size()), 2);
        QCOMPARE(obj().keys[0].pose.x, p1.x); QVERIFY(obj().keys[1].pose.x > p1.x + 0.1);
        const double mean = obj().poseAt(double(obj().keys[0].frame + obj().keys[1].frame) / 2).x;
        QVERIFY(mean > p1.x + 0.04 && mean < obj().keys[1].pose.x - 0.04);
        QTest::keyClick(w.get(), Qt::Key_Delete);
        QVERIFY(!doc->project().findClip(id));
    }

    // A character, a second object, a second movement, the camera.
    void animatedScene()
    {
        const bool shots = qEnvironmentVariableIsSet("OMC_SHOTS");
        const QStringList own = qEnvironmentVariable("OMC_DEMO").split(';', Qt::SkipEmptyParts); // finer models for the pictures of the documentation
        const QString a = own.value(0, OMC_TEST_DATA "/post.glb"), b = own.value(1, OMC_TEST_DATA "/mover.fbx");
        const int steps = doc->undoStack()->index();
        MediaItem ma, mb; QString e; QVERIFY2(probeMedia(a, ma, &e), qPrintable(e)); QVERIFY2(probeMedia(b, mb, &e), qPrintable(e));
        QString id;
        doc->apply("models", [&](Project &p) { p.media.push_back(ma); p.media.push_back(mb); id = edit::addMedia(p, ma.id, 0, 6)[0]; });
        auto obj = [&]() -> const Object3D & { return *doc->project().findClip(id)->object; };
        emit tl->seekRequested(10); QTRY_COMPARE(tl->playhead(), int64_t(10));
        tl->select({id});
        auto *in = w->findChild<Inspector *>(); auto *panel = in->objectPanel(); auto *canvas = w->findChild<PreviewCanvas *>();
        for (int i = 0; i < in->count(); ++i) if (in->widget(i)->isAncestorOf(panel)) in->setCurrentIndex(i);
        auto *scene = panel->findChild<QListWidget *>("scene"); auto *act = panel->findChild<QComboBox *>("movement"); auto *here = panel->findChild<QPushButton *>("here"); auto *cam = panel->findChild<QComboBox *>("cameraMovement");
        QVERIFY(scene && act && here && cam);
        QCOMPARE(scene->count(), 1); QVERIFY(!act->isHidden()); QCOMPARE(act->currentIndex(), 0); QVERIFY(act->count() >= 4);
        // Another movement from a later moment.
        emit tl->seekRequested(50); QTRY_COMPARE(tl->playhead(), int64_t(50));
        here->click();
        QCOMPARE(obj().acts.size(), size_t(2)); QCOMPARE(obj().acts[1].frame, int64_t(50)); QCOMPARE(act->currentIndex(), 1);
        emit tl->seekRequested(20); QTRY_COMPARE(tl->playhead(), int64_t(20)); QCOMPARE(act->currentIndex(), 0);
        // One from another file.
        panel->addMovements({OMC_TEST_DATA "/moves.glb"});
        QCOMPARE(obj().acts[0].name, QString("mixamo.com")); QVERIFY(act->currentText().contains("moves"));
        act->setCurrentIndex(0); emit act->activated(0); QCOMPARE(obj().acts[0].file, QString());
        // A second object, taken by a click in the picture.
        emit panel->addRequested(id, mb.id);
        QCOMPARE(obj().actors(), 2); QCOMPARE(scene->count(), 2); QCOMPARE(panel->actor(), 1);
        QCOMPARE(act->parentWidget()->isHidden(), actionsOf(*loadMesh(b)).isEmpty()); // nothing to play: nothing to choose
        if (!own.isEmpty()) doc->apply("look", [&](Project &p) { p.findClip(id)->object.edit([](Object3D &o) {
            o.pose.scale = .95; o.pose.ry = -50; o.pose.x = -.28; o.pose.y = o.ground + .5 * .95 * .51; o.actor(1).pose.x = .42; o.actor(1).pose.z = -.25; o.actor(1).pose.scale = .55; o.actor(1).pose.ry = -40;
            o.backdrop = true; o.light = 1; o.floor = QColor(92, 116, 78); o.camera.blur = .45; o.acts[0].name = "Walk"; o.inPlace = true; }); });
        canvas->setTool(Tool3D::Move);
        auto at = [&](int actor) {
            const auto &p = doc->project(); const QSize s(p.width, p.height);
            const QSizeF t = QSizeF(s).scaled(QSizeF(canvas->size()) - QSizeF(16, 16), Qt::KeepAspectRatio);
            const auto v = View3D::make(p, *p.findClip(id), s, double(tl->playhead()), actor); const QPointF q = *v.project(v.object.map(QVector3D()));
            return QPointF((canvas->width() - t.width()) / 2 + q.x() * t.width() / s.width(), (canvas->height() - t.height()) / 2 + q.y() * t.height() / s.height()).toPoint();
        };
        if (own.isEmpty()) { emit tl->seekRequested(0); QTRY_COMPARE(tl->playhead(), int64_t(0)); } // the post still stands straight
        const Pose p1 = obj().actor(1).pose, p0 = obj().pose;
        QTest::mouseClick(canvas, Qt::LeftButton, {}, at(0)); QCOMPARE(panel->actor(), 0); QCOMPARE(scene->currentRow(), 0);
        QTest::mouseClick(canvas, Qt::LeftButton, {}, at(1)); QCOMPARE(panel->actor(), 1);
        auto pull = [&](QPoint from, QPoint to, Qt::MouseButton button) { QTest::mousePress(canvas, button, {}, from); QMouseEvent m(QEvent::MouseMove, to, canvas->mapToGlobal(to), Qt::NoButton, button, {}); QApplication::sendEvent(canvas, &m); QTest::mouseRelease(canvas, button, {}, to); };
        pull(at(1), at(1) + QPoint(20, 0), Qt::LeftButton);
        QVERIFY(obj().actor(1).pose.x > p1.x + .01); QCOMPARE(obj().pose == p0, true);
        doc->undoStack()->undo();
        QTest::qWait(shots ? 9000 : 200);
        shot("scene");
        // The camera: turn, move aside, come closer.
        canvas->setTool(Tool3D::Camera);
        const Camera3D c0 = obj().camera;
        pull({200, 200}, {260, 210}, Qt::LeftButton); QVERIFY(obj().camera.turn < c0.turn - 5 && obj().camera.tilt > c0.tilt + 1); QCOMPARE(obj().camera.x, c0.x);
        const Camera3D c1 = obj().camera;
        pull({200, 200}, {240, 200}, Qt::RightButton); QCOMPARE(obj().camera.turn, c1.turn); QVERIFY(obj().camera.x < c1.x - .02);
        QWheelEvent wheel(QPointF(200, 200), canvas->mapToGlobal(QPointF(200, 200)), {}, {0, 240}, Qt::NoButton, {}, Qt::NoScrollPhase, false); QApplication::sendEvent(canvas, &wheel);
        QVERIFY(obj().camera.distance < c1.distance * .9); QCOMPARE(obj().pose == p0, true);
        for (int i = 0; i < cam->count(); ++i) if (cam->itemData(i).toString() == "orbit") { cam->setCurrentIndex(i); emit cam->activated(i); }
        QCOMPARE(obj().cameraKeys.size(), size_t(2)); QCOMPARE(cam->currentIndex(), 0);
        QTest::qWait(shots ? 9000 : 200);
        shot("camera");
        while (doc->undoStack()->index() > steps) doc->undoStack()->undo();
        canvas->setTool(Tool3D::Move);
    }

    // One click on "Install": download, save, install, leave.
    void updateWindow()
    {
#ifdef Q_OS_WIN
        QSKIP("tried for real, with the installer, by the build on GitHub");
#else
        Updater u;
        u.setSource(QUrl("http://127.0.0.1:1/"), QByteArray(64, 'a'), Updater::Package::Deb);
        QString notes = "## 99.0 beta\n\n- Une nouveauté très attendue\n- Une autre, **encore mieux**\n\n## 0.0.1\n\n- vieux";
        QTemporaryDir tmp;
        QDir().mkpath(tmp.path() + "/bin");
        QFile fake(tmp.path() + "/bin/pkexec"); // stands for the system's password window
        QVERIFY(fake.open(QIODevice::WriteOnly)); fake.write("#!/bin/sh\necho \"$@\" >> \"$0.log\"\n[ -e \"$0.ok\" ]\n"); fake.close();
        fake.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        const QByteArray path = qgetenv("PATH");
        qputenv("PATH", (tmp.path() + "/bin:").toLocal8Bit() + path);
        int asked = 0; bool agree = false, left = false;
        UpdateDialog d(u, "99.0", notes, QUrl(), [&] { ++asked; return agree; }, w.get());
        connect(&d, &UpdateDialog::restarting, this, [&] { left = true; });
        d.show();
        auto *go = d.findChild<QPushButton *>("primary");
        auto *skip = d.findChild<QCheckBox *>();
        skip->setChecked(true); QVERIFY(!go->isEnabled()); QCOMPARE(QSettings().value("skippedUpdate").toString(), QString("99.0"));
        skip->setChecked(false); QVERIFY(go->isEnabled()); QVERIFY(!QSettings().contains("skippedUpdate"));
        QVERIFY(!d.findChild<QTextBrowser *>()->toPlainText().contains("vieux"));
        if (qEnvironmentVariableIsSet("OMC_SHOTS")) { QTest::qWait(300); d.grab().save(qEnvironmentVariable("OMC_SHOTS") + "/update.png"); }
        emit u.ready();          // the download is over: asks to save, the user says no
        QCOMPARE(asked, 1); QVERIFY(!left); QVERIFY(go->isVisible());
        agree = true;            // then yes, but the password is refused
        QTimer::singleShot(1500, this, [] { if (auto *b = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) b->accept(); });
        go->click(); QTest::qWait(2500);
        QVERIFY(!left); QVERIFY(go->isVisible());
        QFile ok(fake.fileName() + ".ok"); QVERIFY(ok.open(QIODevice::WriteOnly)); ok.close();
        go->click();
        QTRY_VERIFY(left); QVERIFY(!d.isVisible());
        qputenv("PATH", path);
#endif
    }

    // After the restart: same project, same place, and only once.
    void resumesAfterUpdate()
    {
        const QString path = QDir(m_dir.path()).filePath("resume.omc");
        QVERIFY(doc->save(path, nullptr));
        const int64_t length = doc->project().duration();
        doc->reset(Project::createDefault());
        QSettings s;
        s.setValue("updatedFrom", "0.0.1"); s.setValue("reopen", path); s.setValue("reopenFrame", 30);
        w->resumeAfterUpdate(true);
        QCOMPARE(doc->project().duration(), length); QCOMPARE(doc->path(), path);
        QTRY_COMPARE(int(tl->playhead()), 30);
        QVERIFY(!QSettings().contains("reopen"));
    }

    // The studio, from an empty scene to a recording placed in the library.
    void studio()
    {
        QFile::remove(LiveSetup::file());
        StudioWindow *st = nullptr;
        {
            auto *k = new StudioWindow([this] { return doc->snapshot(); }, false);
            st = k;
        }
        connect(st, &StudioWindow::recorded, w.get(), [this](const QString &f) { w->importFiles({f}); });
        st->edit([&](LiveSetup &l) { l.width = 1280; l.height = 720; l.fps = 30; l.folder = m_dir.path(); l.audio = {{"mic", "Voix", {}, false}}; });
        st->resize(1400, 880); st->show(); st->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(st));
        auto *canvas = st->findChild<StudioCanvas *>();
        const auto videos = QDir(m_dir.path()).entryList({"*.mp4"}, QDir::Files);
        QVERIFY(!videos.isEmpty());
        st->addFiles({QDir(m_dir.path()).filePath(videos.contains("Sunset.mp4") ? "Sunset.mp4" : videos.first())});
        // A "camera" in front of a green sheet.
        QImage cam(640, 360, QImage::Format_RGB32); cam.fill(QColor(0, 177, 64));
        { QPainter p(&cam); p.setRenderHint(QPainter::Antialiasing); p.setBrush(QColor(224, 172, 140)); p.setPen(Qt::NoPen); p.drawEllipse(QPoint(320, 150), 80, 100); p.setBrush(QColor(60, 80, 160)); p.drawEllipse(QPoint(320, 370), 170, 130); }
        QVERIFY(cam.save(m_dir.filePath("cam.png")));
        st->addFiles({m_dir.filePath("cam.png")});
        auto scene = [&]() -> const Scene & { return *st->setup().scene(st->engine()->scene()); };
        QCOMPARE(int(scene().sources.size()), 2); QCOMPARE(scene().sources[0].kind, SourceKind::Movie); QCOMPARE(scene().sources[1].kind, SourceKind::Image);
        QTRY_VERIFY_WITH_TIMEOUT(!st->engine()->size(scene().sources[0].id).isEmpty(), 10000);
        // Mouse: the corner resizes, the opposite one does not move; then the source goes to the right.
        auto at = [&](double x, double y) { // fractions of the picture
            const QSizeF f = QSizeF(1280, 720).scaled(QSizeF(canvas->size()) - QSizeF(16, 16), Qt::KeepAspectRatio);
            return QPointF((canvas->width() - f.width()) / 2 + x * f.width(), (canvas->height() - f.height()) / 2 + y * f.height());
        };
        auto mouse = [&](QPointF a, QPointF b, Qt::KeyboardModifiers m = {}) {
            QTest::mousePress(canvas, Qt::LeftButton, m, a.toPoint());
            for (int i = 1; i <= 5; ++i) { const QPointF p = a + (b - a) * i / 5; QMouseEvent e(QEvent::MouseMove, p, canvas->mapToGlobal(p), Qt::NoButton, Qt::LeftButton, m); QApplication::sendEvent(canvas, &e); }
            QTest::mouseRelease(canvas, Qt::LeftButton, m, b.toPoint());
        };
        mouse(at(0, 0), at(0.4, 0.4));
        QVERIFY2(qAbs(scene().sources[1].scale - 0.6) < 0.02, qPrintable(QString::number(scene().sources[1].scale)));
        QVERIFY(qAbs(scene().sources[1].x - 0.2) < 0.02 && qAbs(scene().sources[1].y - 0.2) < 0.02);
        mouse(at(0.7, 0.8), at(0.75, 0.74), Qt::ControlModifier);
        QVERIFY(qAbs(scene().sources[1].x - 0.25) < 0.02 && qAbs(scene().sources[1].y - 0.14) < 0.02);
        mouse(at(0.72, 0.8), at(0.695, 0.855)); // sticks to the bottom
        QVERIFY2(qAbs(scene().sources[1].y - 0.2) < 0.006, qPrintable(QString::number(scene().sources[1].y)));
        const auto before = scene().sources[1];
        mouse(at(0.5 + before.x, 0.4), at(0.5 + before.x, 0.46)); // upper side: crop
        QVERIFY(scene().sources[1].cropTop > 0.05); QCOMPARE(scene().sources[1].y, before.y);
        QTest::keyClick(st, Qt::Key_Z, Qt::ControlModifier); QCOMPARE(scene().sources[1] == before, true);
        // Green screen from the panel.
        for (auto *c : st->findChildren<QCheckBox *>()) if (c->text().contains("fond") || c->text().contains("background")) { c->click(); break; }
        QVERIFY(scene().sources[1].key.on);
        LiveSource t; t.kind = SourceKind::Text; t.target = "Open-Movie-Cut en direct"; t.colour = Qt::white; t.y = -0.38; t.textSize = 0.08; st->addSource(t);
        QCOMPARE(int(scene().sources.size()), 3);
        // A second scene, and back, with the function keys.
        const QString first = scene().id;
        for (auto *b : st->findChildren<QToolButton *>()) if (b->toolTip() == StudioWindow::tr("Duplicate this scene")) b->click();
        QCOMPARE(int(st->setup().scenes.size()), 2); QVERIFY(scene().id != first); QCOMPARE(int(scene().sources.size()), 3); QVERIFY(scene().sources[0].id != st->setup().scenes[0].sources[0].id);
        st->activateWindow(); QTest::qWait(50);
        QTest::keyClick(st, Qt::Key_F1); QTRY_COMPARE(scene().id, first);
        // Recording.
        const int had = int(doc->project().media.size());
        auto *rec = st->findChild<QPushButton *>("record");
        rec->click(); QVERIFY(st->engine()->recording());
        AudioInput *mic = st->engine()->input("mic"); QVERIFY(mic);
        double phase = 0; QElapsedTimer clock; clock.start(); int64_t sent = 0;
        while (clock.elapsed() < 2500) {
            const int64_t due = clock.elapsed() * 48; std::vector<float> b(size_t(due - sent) * 2);
            for (int64_t i = sent; i < due; ++i) { b[size_t(i - sent) * 2] = float(0.5 * std::sin(phase)); b[size_t(i - sent) * 2 + 1] = float(0.2 * std::sin(phase)); phase += 0.06; }
            mic->push(b.data(), int(due - sent)); sent = due; QTest::qWait(8);
            if (clock.elapsed() > 1500) { static bool once = [&] { shot("studio", st); return true; }(); Q_UNUSED(once); }
        }
        rec->click(); QVERIFY(!st->engine()->recording());
        QTRY_COMPARE_WITH_TIMEOUT(int(doc->project().media.size()), had + 1, 15000);
        const auto &m = doc->project().media.back();
        QCOMPARE(m.kind, MediaKind::Video); QCOMPARE(m.width, 1280); QVERIFY(m.hasAudio); QVERIFY2(m.duration > 1.8, qPrintable(QString::number(m.duration)));
        // Closed and opened again: everything is still there.
        const LiveSetup kept = st->setup();
        delete st;
        QCOMPARE(LiveSetup::load() == kept, true);
        QFile::remove(LiveSetup::file());
    }

    void cinema()
    {
        w->windowHandle()->requestActivate();
        if (!QTest::qWaitForWindowActive(w.get(), 1000)) { w->hide(); w->show(); w->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(w.get())); }
        const Clip c = track("V1").clips[2];
        tl->select({c.id});
        QTest::mouseClick(vp, Qt::LeftButton, {}, {x(c.start + 50), 10});
        auto *in = w->findChild<Inspector *>(); in->setCurrentIndex(Inspector::Colour);
        auto combo = [&](const QString &data) { for (auto *k : in->findChildren<QComboBox *>()) if (k->findData(data) >= 0) return k; return static_cast<QComboBox *>(nullptr); };
        auto pick = [](QComboBox *k, int i) { k->setCurrentIndex(i); emit k->activated(i); };
        // Profile of the camera: kept on the file, so every clip of it changes.
        auto *source = combo("slog3cine"); QVERIFY(source);
        pick(source, source->findData("slog3cine"));
        QCOMPARE(doc->project().findMedia(c.mediaId)->colour, QString("slog3cine"));
        QTest::keyClick(w.get(), Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(doc->project().findMedia(c.mediaId)->colour, QString("rec709")); QCOMPARE(source->currentData().toString(), QString("rec709"));
        // A mask, pulled by its handles.
        doc->apply("mask", [&](Project &p) { auto *k = p.findClip(c.id); k->grade = {}; k->x = k->y = k->rotation = 0; k->scale = 1; k->mask.shape = MaskShape::Ellipse; k->grade.exposure = -1.6; k->grade.saturation = .2; k->mask.invert = true; });
        auto *canvas = w->findChild<PreviewCanvas *>();
        const auto &p = doc->project();
        const QSizeF s = QSizeF(p.width, p.height).scaled(QSizeF(canvas->size()) - QSizeF(16, 16), Qt::KeepAspectRatio);
        const QPointF o((canvas->width() - s.width()) / 2, (canvas->height() - s.height()) / 2);
        const auto *m = p.findMedia(c.mediaId); QCOMPARE(m->width * p.height, m->height * p.width); // the clip fills the picture
        auto at = [&](double fx, double fy) { return QPointF(o.x() + fx * s.width(), o.y() + fy * s.height()).toPoint(); };
        auto pull = [&](QPoint a, QPoint b) {
            QTest::mousePress(canvas, Qt::LeftButton, {}, a);
            QMouseEvent e(QEvent::MouseMove, b, canvas->mapToGlobal(b), Qt::NoButton, Qt::LeftButton, {}); QApplication::sendEvent(canvas, &e);
            QTest::mouseRelease(canvas, Qt::LeftButton, {}, b);
        };
        const Mask before = p.findClip(c.id)->mask;
        pull(at(.5, .5), at(.4, .45));
        Mask k = doc->project().findClip(c.id)->mask;
        QVERIFY2(std::abs(k.x - .4) < .01 && std::abs(k.y - .45) < .01, qPrintable(QString("%1 %2").arg(k.x).arg(k.y)));
        pull(at(.4 + before.w / 2, .45), at(.55, .45));
        k = doc->project().findClip(c.id)->mask;
        QVERIFY2(std::abs(k.w - .3) < .01, qPrintable(QString::number(k.w))); QCOMPARE(k.h, before.h);
        QCOMPARE(doc->project().findClip(c.id)->x, 0.0); // the picture itself did not move
        QTest::keyClick(w.get(), Qt::Key_Z, Qt::ControlModifier); QCOMPARE(doc->project().findClip(c.id)->mask.w, before.w); // one undo for one gesture
        QTest::keyClick(w.get(), Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
        // Subtitles dropped on the window.
        QFile f(m_dir.filePath("film.srt")); QVERIFY(f.open(QIODevice::WriteOnly)); f.write(QString("1\n00:00:00,000 --> 00:10:00,000\nLa lumière change, l’histoire aussi.\n").toUtf8()); f.close();
        w->importFiles({f.fileName()});
        QCOMPARE(doc->project().tracks[0].subtitles, true); QCOMPARE(doc->project().tracks[0].clips.size(), size_t(1));
        tl->select({c.id}); in->setCurrentIndex(Inspector::Colour);
        doc->apply("hdr", [](Project &q) { q.hdr = true; });
        QTest::qWait(1800);
        shot("mask");
        ExportDialog d(doc->snapshot(), m_dir.filePath("x.mp4"), w.get());
        QComboBox *enc = nullptr, *depth = nullptr;
        for (auto *q : d.findChildren<QComboBox *>()) if (q->findData("hlg") >= 0) depth = q;
        QVERIFY(depth);
        QTRY_VERIFY_WITH_TIMEOUT([&] { for (auto *q : d.findChildren<QComboBox *>()) if (q->findData("prores_hq") >= 0) enc = q; return enc != nullptr; }(), 20000);
        pick(enc, enc->findData("libx264")); QCOMPARE(depth->currentData().toString(), QString("8")); // H.264: no HDR
        pick(enc, enc->findData("prores_hq")); QVERIFY(depth->currentData().toString() != "8");
        bool mov = false; for (auto *q : d.findChildren<QLineEdit *>()) mov |= q->text().endsWith("x.mov"); QVERIFY(mov);
        pick(enc, enc->findData("libx265")); depth->setCurrentIndex(depth->findData("hlg")); QCOMPARE(depth->currentData().toString(), QString("hlg"));
        d.show(); QTest::qWait(200);
        shot("export-hdr", &d);
        doc->apply("back", [](Project &q) { q.hdr = false; });
    }

    void multicam()
    {
        if (!QTest::qWaitForWindowActive(w.get(), 1000)) { w->hide(); w->show(); w->activateWindow(); QVERIFY(QTest::qWaitForWindowActive(w.get())); }
        doc->reset(Project::createDefault());
        // Three cameras on one conversation, started at different moments.
        const char *sound = "0.7*gt(mod(sin(floor((t+%1)*7)*12.9898)*43758.5+50000\\,1)\\,0.45)*sin(2*PI*(200+300*mod(sin(floor((t+%1)*7)*78.233)*43758.5+50000\\,1))*t)";
        const std::pair<const char *, double> cams[] = {{"mandelbrot=s=640x360:r=25:start_scale=0.4:end_scale=0.05", 0}, {"testsrc2=s=640x360:r=25", 2.32}, {"life=s=160x90:r=25:mold=10:ratio=0.1:death_color=#C83232:life_color=#00ff00,scale=640:360:flags=neighbor", 5.0}};
        QStringList files;
        for (auto &[picture, from] : cams) {
            files << m_dir.filePath(QString("Camera %1.mp4").arg(files.size() + 1));
            QCOMPARE(QProcess::execute("ffmpeg", {"-v", "error", "-y", "-f", "lavfi", "-i", picture, "-f", "lavfi", "-i", "aevalsrc=" + QString(sound).replace("%1", QString::number(from)).replace("\\\\", "\\"), "-t", QString::number(18 - from), "-pix_fmt", "yuv420p", "-c:a", "aac", files.last()}), 0);
        }
        w->importFiles(files);
        QTRY_COMPARE_WITH_TIMEOUT(doc->project().media.size(), size_t(3), 20000);
        auto *bin = w->findChild<MediaBin *>(); bin->selectAll();
        QTest::keyClick(w.get(), Qt::Key_M, Qt::ControlModifier);
        QTRY_COMPARE_WITH_TIMEOUT(doc->project().multicams.size(), size_t(1), 30000);
        const auto cam = doc->project().multicams[0];
        QVERIFY2(std::abs(cam.angles[1].offset - cam.angles[0].offset - 2.32) < .05 && std::abs(cam.angles[2].offset - cam.angles[0].offset - 5.0) < .05, qPrintable(QString("%1 %2").arg(cam.angles[1].offset).arg(cam.angles[2].offset)));
        QCOMPARE(bin->count(), 4);
        auto *angles = w->findChild<AnglesPanel *>();
        QTRY_VERIFY(angles->isVisible());
        tl->setPlayhead(200); emit tl->seekRequested(200);
        QTRY_COMPARE_WITH_TIMEOUT(angles->pictures(), 3, 10000);
        // Click on the second camera, key 3 a little further, and once more while playing.
        QTest::mouseClick(angles, Qt::LeftButton, {}, angles->tile(1).center());
        QCOMPARE(edit::multicamAt(doc->project(), 200)->mediaId, cam.angles[1].mediaId); QCOMPARE(edit::multicamAt(doc->project(), 199)->mediaId, cam.angles[0].mediaId);
        emit tl->seekRequested(280); QTRY_COMPARE(tl->playhead(), int64_t(280));
        QTest::keyClick(w.get(), Qt::Key_3);
        QCOMPARE(edit::multicamAt(doc->project(), 280)->mediaId, cam.angles[2].mediaId);
        QTest::keyClick(w.get(), Qt::Key_Space); QTRY_VERIFY(tl->playhead() > 300);
        QTest::keyClick(w.get(), Qt::Key_1);
        const int64_t now = tl->playhead();
        QTest::qWait(300);
        QTest::keyClick(w.get(), Qt::Key_Space);
        QVERIFY(tl->playhead() > now); // it kept playing
        QCOMPARE(edit::multicamAt(doc->project(), now + 5)->mediaId, cam.angles[0].mediaId);
        QCOMPARE(track("A1").clips.size(), size_t(1)); QCOMPARE(track("V1").clips.size(), size_t(4));
        // A click takes one piece, not the whole edit.
        QTest::mouseClick(vp, Qt::LeftButton, {}, {x(240), 45 + 65});
        QCOMPARE(tl->selection().size(), 1);
        emit tl->seekRequested(240); QTRY_COMPARE(tl->playhead(), int64_t(240)); QTest::qWait(600);
        shot("multicam");
        // A mask drawn point by point.
        const QString id = edit::multicamAt(doc->project(), 240)->id;
        tl->select({id});
        auto *in = w->findChild<Inspector *>(); in->setCurrentIndex(Inspector::Colour);
        auto *canvas = w->findChild<PreviewCanvas *>();
        emit in->drawMaskRequested(); QVERIFY(canvas->drawing());
        const QSizeF s = QSizeF(640, 360).scaled(QSizeF(canvas->size()) - QSizeF(16, 16), Qt::KeepAspectRatio);
        auto at = [&](double fx, double fy) { return QPointF((canvas->width() - s.width()) / 2 + fx * s.width(), (canvas->height() - s.height()) / 2 + fy * s.height()).toPoint(); };
        const QPoint pts[] = {at(.3, .3), at(.55, .2), at(.7, .5), at(.55, .8), at(.35, .7)};
        for (auto &q : pts) QTest::mouseClick(canvas, Qt::LeftButton, {}, q, 600);
        QTest::mouseClick(canvas, Qt::LeftButton, {}, pts[0], 600);
        QVERIFY(!canvas->drawing());
        const Mask m = doc->project().findClip(id)->mask;
        QCOMPARE(int(m.shape), int(MaskShape::Free)); QCOMPARE(m.points.size(), size_t(5)); QVERIFY(std::abs(m.x - .5) < .01 && std::abs(m.y - .5) < .01 && std::abs(m.w - .4) < .01);
        QTest::mousePress(canvas, Qt::LeftButton, {}, pts[2], 600);
        const QPoint to = at(.8, .5);
        QMouseEvent e(QEvent::MouseMove, to, canvas->mapToGlobal(to), Qt::NoButton, Qt::LeftButton, {}); QApplication::sendEvent(canvas, &e);
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, to);
        QVERIFY(doc->project().findClip(id)->mask.points[2].x() > 1.3); QCOMPARE(doc->project().findClip(id)->x, 0.0);
        QTest::mouseClick(canvas, Qt::RightButton, {}, pts[4], 600); QCOMPARE(doc->project().findClip(id)->mask.points.size(), size_t(4));
        QTest::keyClick(w.get(), Qt::Key_Z, Qt::ControlModifier); QCOMPARE(doc->project().findClip(id)->mask.points.size(), size_t(5));
        doc->apply("look", [&](Project &p) { auto *k = p.findClip(id); k->grade.exposure = -1.5; k->grade.saturation = -.8; k->mask.invert = true; k->mask.feather = .1; });
        QTest::qWait(900);
        shot("free-mask");
    }

    void cleanupTestCase() { doc->undoStack()->setClean(); w.reset(); }
};

QTEST_MAIN(UiTests)
#include "ui_tests.moc"
