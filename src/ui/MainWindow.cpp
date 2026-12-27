// SPDX-License-Identifier: GPL-3.0-or-later
#include "MainWindow.h"
#include "AnglesPanel.h"
#include "EffectsPanel.h"
#include "ExportDialog.h"
#include "Inspector.h"
#include "ObjectPanel.h"
#include "MediaBin.h"
#include "PreviewPanel.h"
#include "ProjectDialog.h"
#include "CurvesPanel.h"
#include "core/Curves.h"
#include "core/Retime.h"
#include "Theme.h"
#include "StudioWindow.h"
#include "UpdateDialog.h"
#include "core/Subtitles.h"
#include "media/Media.h"
#include "media/SoundFx.h"
#include "media/SoundSync.h"
#include "render/ColourSpace.h"
#include "render/Layout.h"
#include "track/ObjectTracker.h"
#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QDockWidget>
#include <QFileDialog>
#include <QLabel>
#include <QInputDialog>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QFrame>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QProgressDialog>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QStatusBar>
#include <QThread>
#include <QThreadPool>
#include <QToolBar>
#include <QVBoxLayout>
#include <atomic>

namespace omc {

#ifdef Q_OS_MACOS
static const QKeySequence kFullScreen("Ctrl+Meta+F"); // F11 clears the desk there
#else
static const QKeySequence kFullScreen("F11");
#endif

static constexpr const char *kFilter = "Open-Movie-Cut (*.omc)";

MainWindow::MainWindow() : m_play([this] { return m_doc.snapshot(); })
{
    setAcceptDrops(true);
    setDockOptions(AnimatedDocks | AllowNestedDocks | AllowTabbedDocks);
    setCorner(Qt::BottomLeftCorner, Qt::BottomDockWidgetArea);
    setCorner(Qt::BottomRightCorner, Qt::BottomDockWidgetArea);
    connect(&m_doc, &Document::changed, this, [this] { m_assets.setProject(m_doc.snapshot()); }); // before those who ask for pictures
    m_assets.setProject(m_doc.snapshot());
    m_timeline = new TimelineWidget(&m_doc, &m_assets);
    m_bin = new MediaBin(&m_doc, &m_assets, &m_proxies);
    m_inspector = new Inspector(&m_doc);
    m_effects = new EffectsPanel;
    m_preview = new PreviewPanel(&m_doc, &m_play);
    setCentralWidget(m_preview);
    auto dock = [&](const QString &title, const char *name, QWidget *w, Qt::DockWidgetArea a) {
        auto *d = new QDockWidget(title);
        d->setObjectName(name);
        d->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable | QDockWidget::DockWidgetClosable);
        d->setWidget(w);
        addDockWidget(a, d);
        return d;
    };
    auto *timelineBox = new QMainWindow; // hosts the editing toolbar right above the tracks
    timelineBox->setWindowFlags(Qt::Widget);
    auto *film = new QWidget;
    auto *stack = new QVBoxLayout(film); stack->setContentsMargins(0, 0, 0, 0); stack->setSpacing(0);
    m_crumbs = new QFrame; m_crumbs->setObjectName("crumbs");
    m_crumbs->setStyleSheet(QString("#crumbs{background:%1;border-left:4px solid %2;}").arg(QColor(0x1f, 0x5c, 0x4e).name(), theme::accent.name()));
    auto *crumbs = new QHBoxLayout(m_crumbs); crumbs->setContentsMargins(8, 3, 8, 3);
    auto *back = new QPushButton(theme::icon("up"), tr("Back")); back->setObjectName("nestBack"); back->setToolTip(theme::keys(tr("Back to the film (Ctrl+Up)")));
    connect(back, &QPushButton::clicked, this, [this] { leaveNests(int(m_doc.project().inside.size()) - 1); });
    m_path = new QLabel; m_path->setTextFormat(Qt::RichText);
    connect(m_path, &QLabel::linkActivated, this, [this](const QString &n) { leaveNests(n.toInt()); });
    crumbs->addWidget(back); crumbs->addWidget(m_path, 1);
    m_crumbs->hide();
    stack->addWidget(m_crumbs); stack->addWidget(m_timeline, 1);
    timelineBox->setCentralWidget(film);
    auto *d1 = dock(tr("Library"), "library", m_bin, Qt::LeftDockWidgetArea);
    auto *d4 = dock(tr("Effects"), "effects", m_effects, Qt::LeftDockWidgetArea);
    m_angles = new AnglesPanel(&m_doc);
    m_anglesDock = dock(tr("Angles"), "angles", m_angles, Qt::LeftDockWidgetArea);
    tabifyDockWidget(d1, d4);
    tabifyDockWidget(d4, m_anglesDock);
    m_curves = new CurvesPanel(&m_doc);
    m_curvesDock = dock(tr("Curves"), "curves", m_curves, Qt::LeftDockWidgetArea);
    tabifyDockWidget(m_anglesDock, m_curvesDock);
    d1->raise();
    setTabPosition(Qt::LeftDockWidgetArea, QTabWidget::North);
    auto *d2 = dock(tr("Settings of the clip"), "inspector", m_inspector, Qt::RightDockWidgetArea);
    auto *d3 = dock(tr("Timeline"), "timeline", timelineBox, Qt::BottomDockWidgetArea);
    resizeDocks({d1, d2}, {330, 330}, Qt::Horizontal);
    resizeDocks({d3}, {360}, Qt::Vertical);
    m_info = new QLabel; m_backend = new QLabel; m_output = new QLabel;
    statusBar()->addWidget(m_info, 1);
    statusBar()->addPermanentWidget(m_output);
    statusBar()->addPermanentWidget(m_backend);

    buildActions();
    auto *view = menuBar()->actions().at(3)->menu();
    view->addSeparator();
    for (auto *d : {d1, d4, m_anglesDock, m_curvesDock, d2, d3}) view->addAction(d->toggleViewAction());
    auto *bar = new QToolBar; // timeline toolbar
    bar->setMovable(false); bar->setIconSize({20, 20});
    for (auto *a : findChildren<QAction *>()) if (a->property("bar").isValid()) a->setIconVisibleInMenu(true);
    QList<QAction *> tools;
    for (auto *a : findChildren<QAction *>()) if (a->property("bar").isValid()) tools << a;
    std::sort(tools.begin(), tools.end(), [](auto *a, auto *b) { return a->property("bar").toInt() < b->property("bar").toInt(); });
    int last = -1;
    for (auto *a : tools) {
        const int n = a->property("bar").toInt();
        if (last >= 0 && n / 10 != last / 10) bar->addSeparator();
        bar->addAction(a);
        last = n;
    }
    timelineBox->addToolBar(bar);

    connect(&m_play, &Playback::positionChanged, m_timeline, &TimelineWidget::setPlayhead);
    connect(&m_play, &Playback::backendReady, this, [this](const QString &b) { m_backend->setText(tr("Rendering: %1").arg(b)); });
    connect(&m_play, &Playback::outputReady, this, [this](const QString &r) { m_output->setText(r.isEmpty() ? tr("No sound card") : tr("Sound output: %1").arg(r)); });
    connect(&m_proxies, &Proxies::ready, this, [this] { m_play.refresh(); m_timeline->viewport()->update(); });
    connect(m_timeline, &TimelineWidget::seekRequested, &m_play, &Playback::seek);
    connect(m_timeline, &TimelineWidget::selectionChanged, this, [this] {
        const auto s = m_timeline->selection();
        m_inspector->setSelection(s);
        m_curves->setSelection(s);
        QString v;
        for (auto &id : s) { int t = -1; if (m_doc.project().findClip(id, &t) && m_doc.project().tracks[size_t(t)].video) { v = id; break; } }
        m_preview->canvas()->setClip(v);
        updateActions();
    });
    connect(m_timeline, &TimelineWidget::filesDropped, this, [this](const QStringList &f, qint64 at, int nth) { importFiles(f, Placement{at, nth}); });
    connect(m_timeline, &TimelineWidget::contextMenuRequested, this, [this](const QPoint &p) { m_clipMenu->exec(p); });
    connect(m_bin, &MediaBin::filesDropped, this, [this](const QStringList &f) { importFiles(f); });
    connect(m_bin, &MediaBin::importRequested, this, [this] {
        const auto f = QFileDialog::getOpenFileNames(this, tr("Import media"), QSettings().value("importDir").toString(), mediaFileFilter());
        if (!f.isEmpty()) { QSettings().setValue("importDir", QFileInfo(f.first()).absolutePath()); importFiles(f); }
    });
    connect(m_bin, &MediaBin::addRequested, this, [this](const QString &id) {
        QStringList ids;
        const int64_t at = m_timeline->playhead();
        m_doc.apply(tr("Add to timeline"), [&](Project &p) { ids = edit::addMedia(p, id, at); });
        m_timeline->select(ids);
        if (const Clip *c = m_doc.project().findClip(ids.value(0)); c && !c->object) m_play.seek(c->end()); // an object stays in view, ready to be placed
    });
    connect(m_bin, &MediaBin::openRequested, this, [this](const QString &id) { openNest(id); });
    connect(m_bin, &MediaBin::renameRequested, this, [this](const QString &id) {
        const auto *m = m_doc.project().findMedia(id);
        bool ok = false;
        const QString name = m ? QInputDialog::getText(this, tr("Rename"), tr("Name"), QLineEdit::Normal, m->title, &ok).trimmed() : QString();
        if (ok && !name.isEmpty()) m_doc.apply(tr("Rename"), [&](Project &p) { for (auto &k : p.media) if (k.id == id) k.title = name; });
    });
    connect(m_bin, &MediaBin::duplicateRequested, this, [this](const QString &id) {
        m_doc.apply(tr("Duplicate"), [&](Project &p) { if (const auto *m = p.findMedia(id)) { MediaItem k = *m; k.id = newId(); if (!p.inside.isEmpty() && p.inside.last() == id) k.nest.set(p.tracks); k.title = tr("%1 (copy)").arg(m->title); p.media.push_back(k); edit::refreshNests(p); } });
    });
    connect(m_timeline, &TimelineWidget::clipOpened, this, [this](const QString &id) {
        const Clip *c = m_doc.project().findClip(id);
        if (!c) return;
        if (const auto *m = m_doc.project().findMedia(c->mediaId); c->kind == ClipKind::Media && m && m->nest) openNest(m->id, id);
        else if (c->kind == ClipKind::Title) m_inspector->focusText();
    });
    connect(m_bin, &MediaBin::removeRequested, this, &MainWindow::removeMedia);
    connect(m_bin, &MediaBin::multicamRequested, this, &MainWindow::createMulticam);
    connect(&m_play, &Playback::positionChanged, m_angles, &AnglesPanel::setFrame);
    connect(&m_play, &Playback::positionChanged, this, [this](qint64 f) { const bool on = edit::multicamAt(m_doc.project(), f); if (on != m_angleKeys.first()->isEnabled()) for (auto *a : m_angleKeys) a->setEnabled(on); });
    connect(m_angles, &AnglesPanel::chosen, this, &MainWindow::showAngle);
    connect(m_angles, &AnglesPanel::soundChosen, this, [this](int n) { editMulticam(tr("Sound of the multicam"), n, [](Project &p, const Clip &c, const QString &m) { edit::setMulticamSound(p, c.id, m); }); });
    connect(m_angles, &AnglesPanel::nudged, this, [this](int n, double s) { editMulticam(tr("Position of the angle"), n, [s](Project &p, const Clip &c, const QString &m) { edit::shiftAngle(p, c.camId, m, s); }); });
    connect(m_angles, &AnglesPanel::lookSpread, this, [this] {
        int n = 0;
        editMulticam(tr("Same colours for all its clips"), 0, [&n](Project &p, const Clip &c, const QString &) { n = edit::spreadLook(p, c.id); });
        statusBar()->showMessage(tr("%n other clip(s) changed.", nullptr, n), 4000);
    });
    connect(m_preview, &PreviewPanel::stepRequested, this, [this](int n) { m_play.pause(); m_play.seek(m_play.position() + n); });
    connect(m_effects, &EffectsPanel::applyRequested, this, [this](const QString &e) { applyEffect(e); });
    connect(m_timeline, &TimelineWidget::effectDropped, this, &MainWindow::applyEffect);
    connect(m_timeline, &TimelineWidget::layerDropped, this, &MainWindow::addLayer);
    connect(&m_play, &Playback::positionChanged, m_inspector, &Inspector::setFrame);
    connect(&m_play, &Playback::positionChanged, m_curves, &CurvesPanel::setFrame);
    connect(m_inspector, &Inspector::seekRequested, this, [this](qint64 f) { m_play.pause(); m_play.seek(f); });
    connect(m_curves, &CurvesPanel::seekRequested, this, [this](qint64 f) { m_play.pause(); m_play.seek(f); });
    connect(&m_play, &Playback::frameReady, this, [this](const QImage &i, qint64) { m_inspector->setPicture(i); if (!m_play.playing()) m_effects->setPicture(i); });
    auto *object = m_inspector->objectPanel();
    connect(&m_play, &Playback::positionChanged, object, &ObjectPanel::setFrame);
    connect(object, &ObjectPanel::seekRequested, this, [this](qint64 f) { m_play.pause(); m_play.seek(f); });
    connect(object, &ObjectPanel::toolRequested, m_preview->canvas(), &PreviewCanvas::setTool);
    connect(m_preview->canvas(), &PreviewCanvas::toolChanged, object, &ObjectPanel::setTool);
    connect(m_preview->canvas(), &PreviewCanvas::surfaceClicked, object, &ObjectPanel::surfaceClicked);
    connect(m_preview->canvas(), &PreviewCanvas::actorClicked, object, &ObjectPanel::setActor);
    connect(object, &ObjectPanel::actorChanged, m_preview->canvas(), &PreviewCanvas::setActor);
    connect(object, &ObjectPanel::addRequested, this, &MainWindow::addToScene);
    connect(m_inspector, &Inspector::autoColourRequested, this, &MainWindow::autoColour);
    connect(m_inspector, &Inspector::loudnessRequested, this, &MainWindow::matchLoudness);
    connect(m_inspector, &Inspector::trackRequested, this, [this](const QString &id, MaskShape shape) {
        const Clip *c = m_doc.project().findClip(id);
        if (!c) return;
        m_play.pause();
        if (m_play.position() < c->start || m_play.position() >= c->end()) m_play.seek(c->start);
        m_trackClip = id; m_trackShape = shape; m_reshape.clear();
        m_preview->canvas()->askRegion(shape);
    });
    connect(m_inspector, &Inspector::trackerShapeRequested, this, [this](const QString &id, const QString &tracker) {
        const auto &p = m_doc.project();
        const Clip *c = p.findClip(id);
        if (!c) return;
        m_play.pause();
        auto seen = [&](int64_t f) { for (auto &k : c->trackers) if (k.id == tracker && k.motion) return f >= c->start && f < c->end() && k.motion->visible(sourceSeconds(p, *c, f)); return false; };
        if (!seen(m_play.position())) { int64_t f = c->start; while (f < c->end() && !seen(f)) ++f; if (f == c->end()) return; m_play.seek(f); }
        m_trackClip = id; m_reshape = tracker;
        m_preview->canvas()->askRegion(MaskShape::Free);
    });
    connect(m_inspector, &Inspector::objectOnTrackerRequested, this, &MainWindow::objectOnTracker);
    connect(m_inspector, &Inspector::drawMaskRequested, this, [this] { m_play.pause(); m_preview->canvas()->drawMask(); });
    connect(m_preview->canvas(), &PreviewCanvas::regionDrawn, this, &MainWindow::startTracking);
    connect(m_preview->canvas(), &PreviewCanvas::shapeDrawn, this, &MainWindow::addDrawnShape);
    connect(m_inspector, &Inspector::titleOnTrackerRequested, this, [this](const QString &clip, const QString &tracker) {
        QString id;
        m_doc.apply(tr("Add a title that follows it"), [&](Project &p) {
            int t = -1; const Clip *c = p.findClip(clip, &t);
            if (!c) return;
            const int64_t start = c->start, length = c->length; const Tracker *k = nullptr;
            for (auto &x : c->trackers) if (x.id == tracker) k = &x;
            const double up = k && k->motion ? k->motion->at(sourceSeconds(p, *c, start)).h : 0.2;
            id = edit::addTitle(p, tr("My title"), start, length, edit::nthOfTrack(p, t) + 1);
            Clip *n = p.findClip(id);
            n->followId = tracker; n->textSize = 0.06; n->y = -up / 2 - 0.06; // just above the object
        });
        if (!id.isEmpty()) { m_timeline->select({id}); m_inspector->focusText(); }
    });
    connect(&m_doc, &Document::changed, this, [this] { showPath(); m_play.refresh(); updateActions(); m_proxies.update(m_doc.project()); });
    connect(&m_doc, &Document::stateChanged, this, &MainWindow::updateTitle);
    connect(&m_updater, &Updater::available, this, &MainWindow::onUpdate);
    connect(&m_updater, &Updater::checkFailed, this, [this](const QString &e) { QMessageBox::warning(this, tr("Updates"), e); });
    connect(&m_updater, &Updater::upToDate, this, [this] { QMessageBox::information(this, tr("Updates"), tr("You have the latest version.")); });

    // A crash or a power cut costs at most half a minute of work.
    m_autosave.setInterval(30000);
    connect(&m_autosave, &QTimer::timeout, this, [this] {
        if (!m_doc.modified()) return;
        QDir().mkpath(QFileInfo(autosavePath()).absolutePath());
        m_doc.writeTo(autosavePath(), nullptr);
        QSettings().setValue("autosaveOf", m_doc.path());
    });
    m_autosave.start();

    QSettings s;
    if (!s.contains("geometry")) resize(1500, 900);
    restoreGeometry(s.value("geometry").toByteArray());
    restoreState(s.value("windowState").toByteArray());
    updateTitle();
    updateActions();
    if (s.value("checkUpdates", true).toBool() && !qEnvironmentVariableIsSet("OMC_NO_UPDATE"))
        QTimer::singleShot(4000, this, [this] { m_quietCheck = true; m_updater.check(true); });
}

MainWindow::~MainWindow()
{
    if (m_trackStop) *m_trackStop = true;
    if (m_trackThread) m_trackThread->wait();
    m_play.pause(); m_doc.disconnect(this); m_doc.undoStack()->disconnect(); }

QString MainWindow::autosavePath() { return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/autosave.omc"; }

void MainWindow::buildActions()
{
    auto add = [this](QMenu *m, const char *ic, const QString &text, const QKeySequence &key, auto fn, int bar = -1) {
        auto *a = new QAction(ic ? theme::icon(ic) : QIcon(), text, this);
        a->setShortcut(key);
        if (!key.isEmpty()) a->setToolTip(QString("%1 (%2)").arg(QString(text).remove('&').remove("…"), key.toString(QKeySequence::NativeText)));
        connect(a, &QAction::triggered, this, fn);
        if (bar >= 0) a->setProperty("bar", bar);
        if (m) m->addAction(a);
        return a;
    };
    auto *file = menuBar()->addMenu(tr("&File"));
    add(file, nullptr, tr("&New project"), QKeySequence::New, [this] { if (confirmClose()) { m_play.pause(); m_doc.reset(Project::createDefault()); m_play.seek(0); } });
    add(file, nullptr, tr("&Open…"), QKeySequence::Open, [this] {
        const QString f = QFileDialog::getOpenFileName(this, tr("Open a project"), QSettings().value("projectDir").toString(), kFilter);
        if (!f.isEmpty() && confirmClose()) openProject(f);
    });
    m_recent = file->addMenu(tr("Open &recent"));
    file->addSeparator();
    add(file, nullptr, tr("&Save"), QKeySequence::Save, [this] { save(); });
    add(file, nullptr, tr("Save &as…"), QKeySequence("Ctrl+Shift+S"), [this] { saveAs(); });
    file->addSeparator();
    add(file, "import", tr("&Import media…"), QKeySequence("Ctrl+I"), [this] { emit m_bin->importRequested(); }, 0);
    add(file, nullptr, tr("Import an image se&quence…"), {}, [this] { importSequence(); });
    add(file, nullptr, tr("Import su&btitles…"), {}, [this] { importSubtitles(); });
    add(file, "export", tr("&Export the movie…"), QKeySequence("Ctrl+E"), [this] { showExport(); }, 60);
    add(file, nullptr, tr("Save the subtitles (.srt)…"), {}, [this] { exportSubtitles(); });
    add(file, "live", tr("&Live studio…"), QKeySequence("Ctrl+Shift+D"), [this] { openStudio(); }, 61);
    file->addSeparator();
    add(file, nullptr, tr("&Project settings…"), {}, [this] { showProjectSettings(); });
    file->addSeparator();
    add(file, nullptr, tr("&Quit"), QKeySequence("Ctrl+Q"), [this] { close(); });

    auto *ed = menuBar()->addMenu(tr("&Edit"));
    auto *undo = m_doc.undoStack()->createUndoAction(this, tr("Undo")), *redo = m_doc.undoStack()->createRedoAction(this, tr("Redo"));
    undo->setIcon(theme::icon("undo")); redo->setIcon(theme::icon("redo"));
    undo->setShortcut(QKeySequence("Ctrl+Z")); redo->setShortcuts({QKeySequence("Ctrl+Shift+Z"), QKeySequence("Ctrl+Y")});
    undo->setProperty("bar", 10); redo->setProperty("bar", 11);
    ed->addAction(undo); ed->addAction(redo);
    ed->addSeparator();
    auto *cut = add(ed, nullptr, tr("Cut to clipboard"), QKeySequence::Cut, [this] { copy(true); });
    auto *cp = add(ed, nullptr, tr("Copy"), QKeySequence::Copy, [this] { copy(false); });
    auto *ps = add(ed, nullptr, tr("Paste at the playhead"), QKeySequence::Paste, [this] { paste(); });
    ed->addSeparator();
    auto *del = add(ed, "delete", tr("Delete"), QKeySequence(Qt::Key_Delete), [this] { deleteSelection(false); }, 31);
    auto *rip = add(ed, "ripple", tr("Delete and close the gap"), QKeySequence("Shift+Del"), [this] { deleteSelection(true); }, 32);
#ifdef Q_OS_MACOS // its delete key is the one that erases backwards
    del->setShortcuts({QKeySequence(Qt::Key_Backspace), QKeySequence(Qt::Key_Delete)});
    rip->setShortcuts({QKeySequence("Shift+Backspace"), QKeySequence("Shift+Del")});
#endif
    ed->addSeparator();
    add(ed, nullptr, tr("Select all"), QKeySequence::SelectAll, [this] { QStringList l; for (auto &t : m_doc.project().tracks) if (!t.locked) for (auto &c : t.clips) l << c.id; m_timeline->select(l); });

    auto *tl = menuBar()->addMenu(tr("&Timeline"));
    auto *group = new QActionGroup(this);
    auto *sel = add(tl, "select", tr("Selection tool"), QKeySequence("V"), [this] { m_timeline->setTool(TimelineWidget::Tool::Select); }, 20);
    auto *raz = add(tl, "razor", tr("Cutting tool"), QKeySequence("C"), [this] { m_timeline->setTool(TimelineWidget::Tool::Razor); }, 21);
    for (auto *a : {sel, raz}) { a->setCheckable(true); group->addAction(a); }
    sel->setChecked(true);
    tl->addSeparator();
    auto *split = add(tl, "split", tr("Cut at the playhead"), QKeySequence("S"), [this] {
        const auto s = m_timeline->selection();
        const int64_t f = m_timeline->playhead();
        m_doc.apply(tr("Cut"), [&](Project &p) { if (s.isEmpty() || !edit::split(p, s, f)) edit::split(p, {}, f); });
    }, 30);
    auto *title = add(tl, "title", tr("Add a title"), QKeySequence("T"), [this] { addTitle(); }, 1);
    Q_UNUSED(title);
    add(tl, "layer", tr("Add an effect layer"), QKeySequence("L"), [this] { addLayer("fx:", m_timeline->playhead(), -1); }, 2);
    auto *shapes = tl->addMenu(theme::icon("shapes"), tr("Add a shape"));
    add(shapes, "pen", tr("Draw it…"), QKeySequence("D"), [this] { m_play.pause(); m_preview->canvas()->drawShape(); });
    shapes->addSeparator();
    for (auto &k : shapePresets()) add(shapes, nullptr, styleText(k.name), {}, [this, id = QString("shape:") + k.id] { addLayer(id, m_timeline->playhead(), -1); });
    auto *dots = tl->addMenu(theme::icon("particles"), tr("Add particles"));
    for (auto &k : particlePresets()) add(dots, nullptr, effectText(k.name), {}, [this, id = QString("particles:") + k.id] { addLayer(id, m_timeline->playhead(), -1); });
    add(tl, nullptr, tr("Cross dissolve at the nearest cut"), QKeySequence("Ctrl+T"), [this] { applyEffect("transition:dissolve"); });
    add(tl, nullptr, tr("Follow an object…"), QKeySequence("K"), [this] { if (!m_inspector->videoClip().isEmpty()) emit m_inspector->trackRequested(m_inspector->videoClip(), m_inspector->trackShape()); else statusBar()->showMessage(tr("Select a video clip first."), 4000); });
    auto *unl = add(tl, nullptr, tr("Separate picture and sound"), QKeySequence("Ctrl+L"), [this] { const auto s = m_timeline->selection(); m_doc.apply(tr("Separate picture and sound"), [&](Project &p) { edit::unlink(p, s); }); });
    auto *speeds = tl->addMenu(tr("Speed"));
    for (int k : {10, 25, 50, 75, 100, 150, 200, 400, 1000}) {
        QKeySequence key; if (k == 50) key = QKeySequence("Ctrl+Shift+R"); if (k == 100) key = QKeySequence("Ctrl+R");
        add(speeds, nullptr, k == 100 ? tr("Normal speed") : QString("%1 %").arg(k), key, [this, k] { m_inspector->setSpeed(k / 100.0); });
    }
    speeds->addSeparator();
    for (auto &k : rampPresets()) if (*k.id) add(speeds, nullptr, rampText(k.name), {}, [this, id = QString(k.id)] { m_inspector->setRamp(id); });
    m_backwards = add(tl, "backwards", tr("Play backwards"), QKeySequence("R"), [this] {
        const auto s = m_timeline->selection();
        if (std::none_of(s.begin(), s.end(), [&](auto &id) { const Clip *c = m_doc.project().findClip(id); return c && edit::canRetime(m_doc.project(), *c); })) { statusBar()->showMessage(tr("Select a video or sound clip first (not an angle of a multicam)."), 5000); return; }
        m_doc.apply(tr("Play backwards"), [&](Project &p) { edit::reverse(p, s); });
    });
    m_freeze = add(tl, "freeze", tr("Freeze the picture for 2 seconds"), QKeySequence("F"), [this] {
        QString id, made;
        const int64_t f = m_timeline->playhead();
        for (auto &t : m_doc.project().tracks) if (t.video && !t.locked) for (auto &c : t.clips) if (f >= c.start && f < c.end() && c.kind == ClipKind::Media && !c.object && (id.isEmpty() || m_timeline->selection().contains(c.id))) id = c.id;
        m_doc.apply(tr("Freeze the picture"), [&](Project &p) { made = edit::freeze(p, id, f, p.toFrames(2)); });
        if (made.isEmpty()) statusBar()->showMessage(tr("Put the playhead on a video first."), 5000); else m_timeline->select({made});
    });
    tl->addSeparator();
    auto *nest = add(tl, "nest", tr("Nest the selected clips"), QKeySequence("Ctrl+G"), [this] { nestSelection(); }, 33);
    m_openNest = add(tl, nullptr, tr("Open the nested edit"), QKeySequence("Ctrl+Down"), [this] { for (auto &id : m_timeline->selection()) if (const Clip *c = m_doc.project().findClip(id)) if (const auto *m = m_doc.project().findMedia(c->mediaId); m && m->nest) { openNest(m->id, id); return; } });
    add(tl, nullptr, tr("Back to the film"), QKeySequence("Ctrl+Up"), [this] { leaveNests(int(m_doc.project().inside.size()) - 1); });
    m_unnest = add(tl, nullptr, tr("Take the nested edit apart"), QKeySequence("Ctrl+Shift+G"), [this] {
        QStringList out;
        m_doc.apply(tr("Take the nested edit apart"), [&](Project &p) { QStringList done; for (auto &id : m_timeline->selection()) if (!done.contains(id)) { done << edit::withLinked(p, {id}); out << edit::unnest(p, id); } });
        if (out.isEmpty()) statusBar()->showMessage(tr("Only a nested edit at normal speed can be taken apart."), 5000); else m_timeline->select(out);
    });
    tl->addSeparator();
    add(tl, "angles", tr("Create a multicam from the selected files…"), QKeySequence("Ctrl+M"), [this] { createMulticam(); });
    auto *cams = tl->addMenu(tr("Cut to angle"));
    for (int i = 0; i < 9; ++i) { // also while it plays, like a live director
        auto *a = add(cams, nullptr, tr("Angle %1").arg(i + 1), QKeySequence(Qt::Key_1 + i), [this, i] { showAngle(i, false); });
        a->setEnabled(false);
        m_angleKeys << a;
    }
    tl->addSeparator();
    add(tl, nullptr, tr("Add a video track"), {}, [this] { m_doc.apply(tr("Add a video track"), [](Project &p) { edit::addTrack(p, true); }); });
    add(tl, nullptr, tr("Add an audio track"), {}, [this] { m_doc.apply(tr("Add an audio track"), [](Project &p) { edit::addTrack(p, false); }); });
    add(tl, nullptr, tr("Remove empty tracks"), {}, [this] {
        m_doc.apply(tr("Remove empty tracks"), [](Project &p) { for (int i = int(p.tracks.size()) - 1; i >= 0; --i) if (p.tracks[size_t(i)].clips.empty()) edit::removeTrack(p, i); });
    });
    tl->addSeparator();
    add(tl, nullptr, tr("Play / pause"), QKeySequence(Qt::Key_Space), [this] { m_play.toggle(); });
    add(tl, nullptr, tr("Previous frame"), QKeySequence(Qt::Key_Left), [this] { m_play.pause(); m_play.seek(m_play.position() - 1); })->setAutoRepeat(true);
    add(tl, nullptr, tr("Next frame"), QKeySequence(Qt::Key_Right), [this] { m_play.pause(); m_play.seek(m_play.position() + 1); })->setAutoRepeat(true);
    add(tl, nullptr, tr("Previous key"), QKeySequence("Alt+Left"), [this] { jumpToKey(false); });
    add(tl, nullptr, tr("Next key"), QKeySequence("Alt+Right"), [this] { jumpToKey(true); });
    add(tl, nullptr, tr("Back one second"), QKeySequence("Shift+Left"), [this] { m_play.seek(m_play.position() - m_doc.project().toFrames(1)); });
    add(tl, nullptr, tr("Forward one second"), QKeySequence("Shift+Right"), [this] { m_play.seek(m_play.position() + m_doc.project().toFrames(1)); });
    add(tl, nullptr, tr("Previous cut"), QKeySequence(Qt::Key_Up), [this] { jumpToCut(-1); });
    add(tl, nullptr, tr("Next cut"), QKeySequence(Qt::Key_Down), [this] { jumpToCut(1); });
    add(tl, nullptr, tr("Go to start"), QKeySequence(Qt::Key_Home), [this] { m_play.seek(0); });
    add(tl, nullptr, tr("Go to end"), QKeySequence(Qt::Key_End), [this] { m_play.seek(m_doc.project().duration()); });

    auto *view = menuBar()->addMenu(tr("&View"));
    auto *snap = add(view, "snap", tr("Magnet"), QKeySequence("N"), [this](bool on) { m_timeline->setSnapping(on); }, 40);
    snap->setCheckable(true); snap->setChecked(true);
    add(view, "zoomin", tr("Zoom in"), QKeySequence("+"), [this] { m_timeline->zoomBy(1.4); }, 51);
    add(view, "zoomout", tr("Zoom out"), QKeySequence("-"), [this] { m_timeline->zoomBy(1 / 1.4); }, 50);
    add(view, "fit", tr("See the whole movie"), QKeySequence("Shift+Z"), [this] { m_timeline->zoomToFit(); }, 52);
    add(view, nullptr, tr("Full screen"), kFullScreen, [this] { setWindowState(windowState() ^ Qt::WindowFullScreen); });
    view->addSeparator();
    auto *px = view->addAction(tr("Light copies of heavy videos (4K60, 8K…)"));
    px->setCheckable(true); px->setChecked(QSettings().value("proxies", true).toBool());
    px->setToolTip(tr("Smooth preview; exports always use the original files."));
    m_proxies.setEnabled(px->isChecked());
    connect(px, &QAction::toggled, this, [this](bool on) { QSettings().setValue("proxies", on); m_proxies.setEnabled(on); m_proxies.update(m_doc.project()); });
    auto *gd = view->addAction(tr("Read the videos with the graphics card"));
    gd->setCheckable(true); gd->setChecked(QSettings().value("gpuDecoding", false).toBool());
    gd->setToolTip(tr("Frees the processor with 4K H.264, H.265 and AV1. Files the card cannot read still use the processor."));
    setGpuDecoding(gd->isChecked());
    connect(gd, &QAction::toggled, this, [this](bool on) { QSettings().setValue("gpuDecoding", on); setGpuDecoding(on); statusBar()->showMessage(tr("Used from the next start for the videos already open."), 6000); });
    add(view, nullptr, tr("Delete the light copies"), {}, [this] { m_proxies.clear(); m_proxies.update(m_doc.project()); });
#ifdef Q_OS_WIN
    auto *exl = view->addAction(tr("Exclusive sound output (bypasses the Windows mixer)"));
    exl->setCheckable(true); exl->setChecked(QSettings().value("exclusive", false).toBool());
    m_play.setExclusive(exl->isChecked());
    connect(exl, &QAction::toggled, this, [this](bool on) { QSettings().setValue("exclusive", on); m_play.setExclusive(on); });
#endif
    view->addSeparator();
    auto *lang = view->addMenu(tr("Language"));
    auto *lg = new QActionGroup(this);
    const QString cur = QSettings().value("language").toString();
    const std::pair<QString, QString> languages[] = {{QString(), tr("System language")}, {"fr", "Français"}, {"en", "English"}};
    for (const auto &[code, name] : languages) {
        auto *a = lang->addAction(name, this, [this, code = code] { setLanguage(code); });
        a->setCheckable(true); a->setChecked(code == cur); lg->addAction(a);
    }

    auto *help = menuBar()->addMenu(tr("&Help"));
    add(help, nullptr, tr("Check for updates…"), {}, [this] {
        m_quietCheck = false;
        m_updater.check(false);
    });
    auto *autoUp = help->addAction(tr("Check at start-up"));
    autoUp->setCheckable(true); autoUp->setChecked(QSettings().value("checkUpdates", true).toBool());
    connect(autoUp, &QAction::toggled, this, [](bool on) { QSettings().setValue("checkUpdates", on); });
    add(help, nullptr, tr("Website"), {}, [] { QDesktopServices::openUrl(QUrl("https://github.com/" OMC_REPO)); });
    help->addSeparator();
    add(help, nullptr, tr("About Open-Movie-Cut"), {}, [this] {
        QMessageBox b(this);
        b.setWindowTitle(tr("About Open-Movie-Cut"));
        b.setIconPixmap(QIcon(":/open-movie-cut.svg").pixmap(96, 96));
        b.setText(QString("<h2>Open-Movie-Cut " OMC_VERSION " " OMC_CHANNEL "</h2><p>© 2026 Luigi Laplace</p><p>%1</p><p>%2</p>")
            .arg(tr("Free software under the GNU GPL version 3 or later. It comes with no warranty."),
                 tr("Built with Qt, FFmpeg, Vulkan, OpenCASCADE, miniaudio and Monocypher.")));
        b.exec();
    });

    m_clipMenu = new QMenu(this);
    m_clipMenu->addActions({split, del, rip});
    m_clipMenu->addSeparator();
    m_clipMenu->addActions({cut, cp, ps});
    m_clipMenu->addSeparator();
    m_clipMenu->addMenu(speeds);
    m_clipMenu->addActions({m_backwards, m_freeze});
    m_clipMenu->addSeparator();
    m_clipMenu->addActions({nest, m_openNest, m_unnest});
    m_clipMenu->addSeparator();
    m_clipMenu->addAction(unl);
    m_needSelection = {cut, cp, del, rip, unl, nest, m_backwards};
    rebuildRecent();
}

void MainWindow::nestSelection()
{
    const auto s = m_timeline->selection();
    if (s.isEmpty()) return;
    int n = 1;
    for (auto &m : m_doc.project().media) n += bool(m.nest);
    QString id;
    m_doc.apply(tr("Nest the clips"), [&](Project &p) { id = edit::nestClips(p, s, tr("Edit %1").arg(n)); });
    if (id.isEmpty()) return;
    m_timeline->select(edit::withLinked(m_doc.project(), {id}));
    statusBar()->showMessage(tr("Double-click the clip to open it. It is in the library too."), 6000);
}

void MainWindow::openNest(const QString &media, const QString &from)
{
    const auto &p = m_doc.project();
    const auto *m = p.findMedia(media);
    if (!m || !m->nest || p.inside.contains(media)) return;
    m_play.pause();
    int64_t at = 0;
    if (const Clip *c = p.findClip(from); c && m_play.position() >= c->start && m_play.position() < c->end()) at = p.toFrames(std::max(0.0, p.sourceSeconds(*c, m_play.position())));
    m_from.push_back(m_play.position());
    statusBar()->clearMessage();
    m_doc.view([&](Project &q) { edit::openNest(q, media); });
    m_play.seek(std::min(at, std::max<int64_t>(0, m_doc.project().duration() - 1)));
}

void MainWindow::leaveNests(int keep)
{
    const int now = int(m_doc.project().inside.size());
    if (keep < 0 || keep >= now) return;
    m_play.pause();
    int64_t at = 0;
    for (int i = now; i > keep && !m_from.empty(); --i) { at = m_from.back(); m_from.pop_back(); }
    m_doc.view([&](Project &q) { while (q.inside.size() > keep) edit::closeNest(q); });
    m_play.seek(at);
}

void MainWindow::showPath()
{
    const auto &p = m_doc.project();
    QString text = QString("<a href='0' style='color:white'>%1</a>").arg(tr("Film"));
    for (qsizetype i = 0; i < p.inside.size(); ++i) {
        const auto *m = p.findMedia(p.inside[i]);
        const QString name = (m ? m->title : QString()).toHtmlEscaped();
        text += QString::fromUtf8(" &nbsp;▸&nbsp; ") + (i + 1 == p.inside.size() ? "<b>" + name + "</b>" : QString("<a href='%1' style='color:white'>%2</a>").arg(i + 1).arg(name));
    }
    m_path->setText(text);
    if (p.inside == m_inside) return;
    m_inside = p.inside;
    while (m_from.size() > size_t(m_inside.size())) m_from.pop_back(); // came back through the history
    while (m_from.size() < size_t(m_inside.size())) m_from.push_back(0);
    m_crumbs->setVisible(!m_inside.isEmpty());
    if (m_play.position() > p.duration()) m_play.seek(0);
    QTimer::singleShot(0, m_timeline, &TimelineWidget::zoomToFit);
}

void MainWindow::updateActions()
{
    for (auto *a : m_needSelection) a->setEnabled(!m_timeline->selection().isEmpty());
    const auto &p = m_doc.project();
    bool nested = false;
    for (auto &id : m_timeline->selection()) if (const Clip *c = p.findClip(id)) if (const auto *m = p.findMedia(c->mediaId)) nested |= bool(m->nest);
    m_openNest->setEnabled(nested); m_unnest->setEnabled(nested);
    const bool cam = edit::multicamAt(p, m_play.position());
    for (auto *a : m_angleKeys) a->setEnabled(cam);
    m_info->setText(QString("%1 × %2 · %3 fps · %4 kHz · %5").arg(p.width).arg(p.height).arg(p.fps.value(), 0, 'g', 5).arg(p.sampleRate / 1000.0).arg(timecode(p.duration(), p.fps)));
}

void MainWindow::updateTitle()
{
    setWindowTitle(QString("%1[*] — Open-Movie-Cut " OMC_VERSION " " OMC_CHANNEL).arg(m_doc.path().isEmpty() ? tr("Untitled") : QFileInfo(m_doc.path()).completeBaseName()));
    setWindowModified(m_doc.modified());
}

void MainWindow::rebuildRecent()
{
    m_recent->clear();
    for (auto &f : QSettings().value("recent").toStringList())
        m_recent->addAction(QFileInfo(f).fileName(), this, [this, f] { if (confirmClose()) openProject(f); })->setToolTip(f);
    m_recent->setEnabled(!m_recent->isEmpty());
}

static void remember(const QString &f)
{
    QSettings s;
    auto l = s.value("recent").toStringList();
    l.removeAll(f); l.prepend(f);
    s.setValue("recent", l.mid(0, 10));
    s.setValue("projectDir", QFileInfo(f).absolutePath());
}

bool MainWindow::openProject(const QString &path)
{
    Project p; QString e;
    if (!Document::read(path, p, &e)) { QMessageBox::warning(this, tr("Open a project"), tr("Cannot open %1:\n%2").arg(path, e)); return false; }
    m_play.pause();
    m_doc.reset(std::move(p), path);
    m_play.seek(0);
    remember(path);
    rebuildRecent();
    QTimer::singleShot(0, m_timeline, &TimelineWidget::zoomToFit);
    QStringList missing;
    for (auto &m : m_doc.project().media) if (!m.nest && !QFileInfo::exists(m.path)) missing << m.path;
    if (!missing.isEmpty()) QMessageBox::warning(this, tr("Missing files"), tr("These files cannot be found:\n%1").arg(missing.join('\n')));
    return true;
}

bool MainWindow::save()
{
    if (m_doc.path().isEmpty()) return saveAs();
    QString e;
    if (!m_doc.save(m_doc.path(), &e)) { QMessageBox::warning(this, tr("Save"), e); return false; }
    QFile::remove(autosavePath());
    return true;
}

bool MainWindow::saveAs()
{
    const QString dir = QSettings().value("projectDir", QStandardPaths::writableLocation(QStandardPaths::MoviesLocation)).toString();
    QString f = QFileDialog::getSaveFileName(this, tr("Save the project"), m_doc.path().isEmpty() ? dir + "/" + tr("My movie") + ".omc" : m_doc.path(), kFilter);
    if (f.isEmpty()) return false;
    if (!f.endsWith(".omc", Qt::CaseInsensitive)) f += ".omc";
    m_doc.setPath(f);
    if (!save()) return false;
    remember(f);
    rebuildRecent();
    return true;
}

bool MainWindow::confirmClose()
{
    if (!m_doc.modified()) return true;
    const auto r = QMessageBox::question(this, "Open-Movie-Cut", tr("Save the changes to this project?"), QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
    if (r == QMessageBox::Save) return save();
    if (r == QMessageBox::Discard) { QFile::remove(autosavePath()); return true; }
    return false;
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    if (!confirmClose()) return e->ignore();
    QSettings s;
    s.setValue("geometry", saveGeometry());
    s.setValue("windowState", saveState());
}

void MainWindow::offerRecovery()
{
    if (!QFileInfo::exists(autosavePath())) return;
    Project p;
    if (Document::read(autosavePath(), p, nullptr)
        && QMessageBox::question(this, tr("Recovery"), tr("Open-Movie-Cut did not close properly. Restore your last work?")) == QMessageBox::Yes) {
        const QString path = QSettings().value("autosaveOf").toString();
        m_doc.reset(Project::createDefault(), path);
        m_doc.apply(tr("Recovery"), [&](Project &q) { q = p; }); // stays "modified" until saved
        QTimer::singleShot(0, m_timeline, &TimelineWidget::zoomToFit);
    }
    QFile::remove(autosavePath());
}

void MainWindow::importFiles(const QStringList &in, std::optional<Placement> at, const std::function<void(const QString &)> &then)
{
    QStringList files;
    for (auto &f : in) {
        if (isSubtitleFile(f)) { importSubtitles(f); continue; }
        if (f.endsWith(".omc", Qt::CaseInsensitive)) { if (confirmClose()) openProject(f); return; }
        if (!QFileInfo(f).isDir()) { files << f; continue; }
        QDirIterator it(f, QDir::Files, QDirIterator::Subdirectories);
        QStringList inside;
        while (it.hasNext()) if (const QString n = it.next(); looksLikeMedia(n)) inside << n;
        inside.sort();
        files << inside;
    }
    // Rendered pictures (EXR, DPX) come by the hundred: one clip for each numbered series.
    QStringList kept;
    for (auto &f : files) {
        const QString first = f.endsWith(".exr", Qt::CaseInsensitive) || f.endsWith(".dpx", Qt::CaseInsensitive) ? sequenceStart(f) : QString();
        if (first.isEmpty()) kept << f; else if (!kept.contains(first)) kept << first;
    }
    files = kept;
    if (files.isEmpty()) return;
    // Every file is analysed on its own thread; results come back together, in order.
    struct Batch { std::vector<MediaItem> items; std::vector<QString> errors; std::atomic<int> left; };
    auto b = std::make_shared<Batch>();
    b->items.resize(size_t(files.size())); b->errors.resize(size_t(files.size())); b->left = int(files.size());
    statusBar()->showMessage(tr("Analysing %n file(s)…", nullptr, int(files.size())));
    auto done = [this, b, at, files, then] {
        statusBar()->clearMessage();
        QStringList bad, placed;
        QString one;
        int64_t end = -1;
        m_doc.apply(at ? tr("Add to timeline") : tr("Import"), [&](Project &p) {
            int64_t pos = at ? at->frame : 0;
            for (size_t i = 0; i < b->items.size(); ++i) {
                auto &m = b->items[i];
                if (!b->errors[i].isEmpty()) { bad << QFileInfo(files[int(i)]).fileName() + " — " + b->errors[i]; continue; }
                QString id;
                for (auto &k : p.media) if (!k.nest && k.path == m.path) id = k.id;
                if (id.isEmpty()) {
                    // The first video decides the format of a brand new project.
                    bool firstVideo = m.kind == MediaKind::Video && p.duration() == 0;
                    for (auto &k : p.media) firstVideo &= k.kind != MediaKind::Video;
                    if (firstVideo && m.fps.value() <= 1000 && m.width <= kMaxSide && m.height <= kMaxSide) {
                        Rational r = m.fps; // 240 fps slow motion opens as 120
                        while (r.value() > kMaxFps + 0.5) r.den *= 2;
                        const double k = r.value() / p.fps.value();
                        edit::setFormat(p, m.width, m.height, r);
                        pos = std::llround(double(pos) * k);
                    }
                    p.media.push_back(m);
                    id = m.id;
                }
                if (one.isEmpty()) one = id;
                if (at) {
                    const auto ids = edit::addMedia(p, id, pos, at->nth);
                    if (!ids.isEmpty()) pos = end = p.findClip(ids.first())->end();
                    placed << ids;
                }
            }
        });
        if (then && !one.isEmpty()) then(one);
        if (!placed.isEmpty()) {
            m_timeline->select(placed); if (end * m_timeline->zoom() > m_timeline->width()) m_timeline->zoomToFit();
            for (auto &id : placed) if (const Clip *c = m_doc.project().findClip(id); c && c->object) { if (m_play.position() < c->start || m_play.position() >= c->end()) m_play.seek(c->start); break; }
        }
        if (!m_doc.project().hdr && std::any_of(b->items.begin(), b->items.end(), [](auto &m) { return m.colour == "hlg" || m.colour == "pq"; }))
            statusBar()->showMessage(tr("HDR video: converted to standard colours. To keep the HDR, choose it in File > Project settings."), 12000);
        if (!bad.isEmpty()) QMessageBox::warning(this, tr("Import"), tr("Some files could not be imported:\n%1").arg(bad.join('\n')));
    };
    for (int i = 0; i < files.size(); ++i)
        QThreadPool::globalInstance()->start([this, b, i, f = files[i], done, fps = m_doc.project().fps] {
            QString e;
            const bool series = (f.endsWith(".exr", Qt::CaseInsensitive) || f.endsWith(".dpx", Qt::CaseInsensitive)) && !sequenceStart(f).isEmpty();
            if (!(series ? probeSequence(f, fps, b->items[size_t(i)], &e) : probeMedia(f, b->items[size_t(i)], &e))) b->errors[size_t(i)] = e.isEmpty() ? QStringLiteral("?") : e;
            if (--b->left == 0) QMetaObject::invokeMethod(this, done, Qt::QueuedConnection);
        });
}

void MainWindow::createMulticam()
{
    const auto &pr = m_doc.project();
    struct Job { std::vector<QString> ids, paths, names; std::vector<Placed> placed; std::atomic<bool> stop{false}; std::atomic<int> done{0}; };
    auto j = std::make_shared<Job>();
    int pictures = 0;
    const auto chosen = m_bin->selectedMedia();
    for (auto &m : pr.media) if (chosen.contains(m.id) && (m.kind == MediaKind::Video || m.kind == MediaKind::Audio)) {
        j->ids.push_back(m.id); j->paths.push_back(m.path); j->names.push_back(m.name()); pictures += m.kind == MediaKind::Video;
    }
    if (j->ids.size() < 2 || !pictures) {
        QMessageBox::information(this, tr("Multicam"), tr("Select at least two recordings of the same moment in the library, one of them a video. A separate sound recording can be added too."));
        return;
    }
    auto *box = new QProgressDialog(tr("Listening to the recordings…"), tr("Cancel"), 0, int(j->ids.size()), this);
    box->setWindowTitle(tr("Multicam")); box->setWindowModality(Qt::WindowModal); box->setMinimumDuration(300); box->setAttribute(Qt::WA_DeleteOnClose);
    box->setAutoReset(false); box->setAutoClose(false);
    connect(box, &QProgressDialog::canceled, this, [j] { j->stop = true; });
    QPointer<QProgressDialog> guard(box);
    QThreadPool::globalInstance()->start([this, j, guard] {
        j->placed = alignAll(j->paths, [j] { return j->stop.load(); }, [this, guard](int n) { QMetaObject::invokeMethod(this, [guard, n] { if (guard) guard->setValue(n); }, Qt::QueuedConnection); });
        QMetaObject::invokeMethod(this, [this, j, guard] {
            if (guard) { guard->disconnect(this); guard->close(); }
            if (j->stop) return;
            std::vector<Angle> angles; QStringList lost, ids;
            for (size_t i = 0; i < j->ids.size(); ++i) { angles.push_back({j->ids[i], j->placed[i].offset}); if (!j->placed[i].found) lost << j->names[i]; }
            const int64_t at = m_doc.project().duration();
            m_doc.apply(tr("Create a multicam"), [&](Project &p) {
                const QString id = edit::addMulticam(p, tr("Multicam %1").arg(p.multicams.size() + 1), angles);
                ids = edit::addMedia(p, id, at);
            });
            m_timeline->select(ids.mid(0, 1));
            m_timeline->zoomToFit();
            m_play.seek(at);
            m_anglesDock->show(); m_anglesDock->raise();
            if (lost.isEmpty()) statusBar()->showMessage(tr("Lined up. Play, and press 1 to 9 to change the angle."), 10000);
            else QMessageBox::warning(this, tr("Multicam"), tr("No common sound was found for:\n%1\n\nThey were placed at the start. Right-click their picture in the Angles panel to correct their position.").arg(lost.join('\n')));
        }, Qt::QueuedConnection);
    });
}

void MainWindow::editMulticam(const QString &name, int n, const std::function<void(Project &, const Clip &, const QString &)> &fn)
{
    const auto &p = m_doc.project();
    const Clip *c = edit::multicamAt(p, m_play.position());
    if (!c) return;
    int i = 0;
    for (auto &a : p.findMulticam(c->camId)->angles) {
        const auto *m = p.findMedia(a.mediaId);
        if (!m || m->kind == MediaKind::Audio || i++ != n) continue;
        const Clip clip = *c; const QString media = a.mediaId;
        m_doc.apply(name, [&](Project &q) { fn(q, clip, media); });
        return;
    }
}

void MainWindow::showAngle(int n, bool whole)
{
    const int64_t f = m_play.position();
    const Clip *c = edit::multicamAt(m_doc.project(), f);
    if (!c) return;
    bool ok = true;
    editMulticam(tr("Angle %1").arg(n + 1), n, [&](Project &p, const Clip &k, const QString &m) { ok = k.mediaId == m || edit::setAngle(p, k.id, m, whole ? k.start : f); });
    if (!ok) statusBar()->showMessage(tr("This camera was not filming at this moment."), 4000);
    if (const Clip *now = edit::multicamAt(m_doc.project(), f); now && !m_play.playing()) m_timeline->select({now->id});
}

void MainWindow::importSequence()
{
    const QString f = QFileDialog::getOpenFileName(this, tr("Choose any picture of the sequence"), QSettings().value("importDir").toString(), tr("Pictures") + " (*.exr *.dpx *.png *.tif *.tiff *.tga *.jpg *.jpeg *.webp *.hdr)");
    if (f.isEmpty()) return;
    QSettings().setValue("importDir", QFileInfo(f).absolutePath());
    MediaItem m; QString e;
    if (!probeSequence(f, m_doc.project().fps, m, &e)) { QMessageBox::warning(this, tr("Import"), e); return; }
    for (auto &k : m_doc.project().media) if (k.path == m.path && k.sequence) { statusBar()->showMessage(tr("This sequence is already in the library."), 5000); return; }
    m_doc.apply(tr("Import"), [&](Project &p) {
        bool first = p.duration() == 0;
        for (auto &k : p.media) first &= k.kind != MediaKind::Video;
        if (first && m.width <= kMaxSide && m.height <= kMaxSide) edit::setFormat(p, m.width, m.height, p.fps);
        p.media.push_back(m);
    });
}

void MainWindow::importSubtitles(QString f)
{
    if (f.isEmpty()) f = QFileDialog::getOpenFileName(this, tr("Import subtitles"), QSettings().value("importDir").toString(), tr("Subtitles") + " (*.srt *.vtt)");
    if (f.isEmpty()) return;
    QFile in(f);
    if (!in.open(QIODevice::ReadOnly)) { QMessageBox::warning(this, tr("Import subtitles"), in.errorString()); return; }
    const auto cues = parseSubtitles(in.read(32 << 20));
    if (cues.empty()) { QMessageBox::warning(this, tr("Import subtitles"), tr("No subtitle was found in %1.").arg(QFileInfo(f).fileName())); return; }
    m_doc.apply(tr("Import subtitles"), [&](Project &p) { addSubtitles(p, cues, tr("Subtitles")); });
    statusBar()->showMessage(tr("%n subtitle(s) added on their own track.", nullptr, int(cues.size())), 6000);
}

void MainWindow::exportSubtitles()
{
    const auto cues = subtitlesOf(m_doc.project());
    if (cues.empty()) { QMessageBox::information(this, tr("Save the subtitles"), tr("There is no subtitle track in the project. Import a .srt file first.")); return; }
    const QString name = m_doc.path().isEmpty() ? tr("My movie") : QFileInfo(m_doc.path()).completeBaseName();
    QString f = QFileDialog::getSaveFileName(this, tr("Save the subtitles"), QDir(QSettings().value("exportDir").toString()).filePath(name + ".srt"), "SubRip (*.srt)");
    if (f.isEmpty()) return;
    if (!f.endsWith(".srt", Qt::CaseInsensitive)) f += ".srt";
    QFile out(f);
    if (!out.open(QIODevice::WriteOnly) || out.write(toSrt(cues)) < 0) QMessageBox::warning(this, tr("Save the subtitles"), out.errorString());
}

void MainWindow::addTitle()
{
    QString id;
    const int64_t at = m_timeline->playhead();
    m_doc.apply(tr("Add a title"), [&](Project &p) { id = edit::addTitle(p, tr("My title"), at, p.toFrames(4)); });
    m_timeline->select({id});
    m_inspector->focusText();
}

void MainWindow::addDrawnShape(const QPolygonF &line, bool closed)
{
    // The timeline may be under the playhead or not: the shape is a clip of its own, above the rest.
    QRectF b = line.boundingRect();
    const double ratio = double(m_doc.project().width) / m_doc.project().height;
    if (b.width() * ratio < .002) b.adjust(-.001, 0, .001, 0);
    if (b.height() < .002) b.adjust(0, -.001, 0, .001);
    QString id;
    const int64_t at = m_timeline->playhead(), length = m_doc.project().toFrames(5);
    m_doc.apply(tr("Draw a shape"), [&](Project &p) {
        int nth = 1;
        for (size_t i = 0; i < p.tracks.size(); ++i) if (p.tracks[i].video) for (auto &c : p.tracks[i].clips) if (c.start < at + length && c.end() > at) nth = std::max(nth, edit::nthOfTrack(p, int(i)) + 1);
        id = edit::addShape(p, {}, at, length, nth);
        Clip &c = *p.findClip(id);
        c.x = b.center().x() - .5; c.y = b.center().y() - .5;
        c.shape.edit([&](Shape &s) {
            s.kind = ShapeKind::Free; s.closed = closed; s.w = b.width() * ratio; s.h = b.height();
            if (!closed) { s.fill = ShapeFill::None; s.stroke = .012; s.strokeColour = QColor(0xff, 0x8a, 0x00); }
            for (auto &q : line) s.points.push_back({(q.x() - b.center().x()) * 2 / b.width(), (q.y() - b.center().y()) * 2 / b.height()});
        });
    });
    m_timeline->select({id});
    m_inspector->setCurrentIndex(Inspector::Picture);
}

void MainWindow::addLayer(const QString &effect, qint64 at, int nth)
{
    const QString kind = effect.section(':', 0, 0), id = effect.section(':', 1);
    QString made;
    const bool dots = kind == "particles";
    const bool text = kind == "text", shape = kind == "shape";
    m_doc.apply(dots ? tr("Add particles") : text ? tr("Add a title") : shape ? tr("Add a shape") : tr("Add an effect layer"), [&](Project &p) {
        const int64_t length = p.toFrames(5);
        if (nth < 0) { // over everything that is there
            nth = 1;
            for (size_t i = 0; i < p.tracks.size(); ++i) if (p.tracks[i].video) for (auto &c : p.tracks[i].clips) if (c.start < at + length && c.end() > at) nth = std::max(nth, edit::nthOfTrack(p, int(i)) + 1);
        }
        if (text) { made = edit::addTitle(p, tr("My title"), at, length, nth); applyText(*p.findClip(made), id); return; }
        if (shape) { made = edit::addShape(p, id, at, length, nth); return; }
        if (dots) { made = edit::addParticles(p, id, at, length, nth); return; }
        // As long as what is under it, when that says something.
        int64_t end = at + length;
        for (auto &t : p.tracks) if (t.video) for (auto &c : t.clips) if (c.start <= at && c.end() > at) end = std::max(end, c.end());
        made = edit::addAdjust(p, at, end - at, nth);
        if (Clip *c = p.findClip(made)) for (auto &x : fxPresets()) if (id == x.id) c->fx = x.fx;
    });
    if (made.isEmpty()) return;
    m_timeline->select({made});
    m_inspector->setCurrentIndex(Inspector::Picture);
    if (const Clip *c = m_doc.project().findClip(made); c && !m_play.playing() && (m_play.position() < c->start || m_play.position() >= c->end())) m_play.seek(c->start);
    if (text) m_inspector->focusText();
}

void MainWindow::jumpToKey(bool forward)
{
    int64_t best = -1;
    const int64_t f = m_play.position();
    for (auto &id : m_timeline->selection()) if (const Clip *c = m_doc.project().findClip(id)) if (const int64_t k = neighbourKey(*c, f, forward); k >= 0 && (best < 0 || (forward ? k < best : k > best))) best = k;
    if (best < 0) return;
    m_play.pause(); m_play.seek(best);
}

void MainWindow::deleteSelection(bool ripple)
{
    if (const auto t = m_timeline->selectedTransition(); !t.clip.isEmpty()) {
        m_doc.apply(tr("Remove the transition"), [&](Project &p) { edit::setTransition(p, t.clip, t.edge, {}, 0); });
        m_timeline->selectTransition({}, edit::Edge::Left);
        return;
    }
    const auto s = m_timeline->selection();
    m_doc.apply(ripple ? tr("Delete and close the gap") : tr("Delete"), [&](Project &p) { edit::remove(p, s, ripple); });
}

void MainWindow::applyEffect(const QString &effect, QString clip, bool right)
{
    const QString kind = effect.section(':', 0, 0), id = effect.section(':', 1);
    const auto sel = m_timeline->selection();
    if (kind == "particles" || kind == "shape") { addLayer(effect, m_timeline->playhead(), -1); return; }
    if (kind == "text") { // the style of the chosen titles, or a new one
        QStringList ids;
        for (auto &i : clip.isEmpty() ? sel : sel.contains(clip) ? sel : QStringList{clip}) if (const Clip *c = m_doc.project().findClip(i); c && c->kind == ClipKind::Title) ids << i;
        if (ids.isEmpty()) { addLayer(effect, m_timeline->playhead(), -1); return; }
        m_doc.apply(tr("Text style"), [&](Project &p) { for (auto &i : ids) { Clip &c = *p.findClip(i); const double x = c.x, y = c.y; applyText(c, id); if (c.x != x || c.y != y) { c.curves.erase("x"); c.curves.erase("y"); } } });
        return;
    }
    if (kind == "fx") {
        const QStringList ids = clip.isEmpty() ? sel : sel.contains(clip) ? sel : QStringList{clip};
        const bool any = std::any_of(ids.begin(), ids.end(), [&](auto &i) { int t = -1; return m_doc.project().findClip(i, &t) && m_doc.project().tracks[size_t(t)].video; });
        if (!any) { addLayer(effect, m_timeline->playhead(), -1); return; } // no clip: over the whole picture
        const int64_t f = m_play.position();
        m_doc.apply(tr("Effect"), [&](Project &p) {
            for (auto &i : ids) { int t = -1; Clip *c = p.findClip(i, &t); if (c && p.tracks[size_t(t)].video && !p.tracks[size_t(t)].locked) for (auto &x : fxPresets()) if (id == x.id) editAt(*c, std::clamp(f, c->start, c->end() - 1), [&](Clip &k) { k.fx = x.fx; }); }
        });
        if (sel.isEmpty()) m_timeline->select(ids);
        return;
    }
    if (kind != "transition") {
        const bool audio = kind == "sound";
        const QStringList ids = edit::withLinked(m_doc.project(), clip.isEmpty() ? sel : sel.contains(clip) ? sel : QStringList{clip});
        if (ids.isEmpty()) { statusBar()->showMessage(tr("Select a clip first, or drag the effect onto it."), 5000); return; }
        m_doc.apply(audio ? tr("Sound style") : tr("Colour style"), [&](Project &p) {
            for (auto &i : ids) {
                int t = -1; Clip *c = p.findClip(i, &t);
                if (!c || p.tracks[size_t(t)].video == audio || p.tracks[size_t(t)].locked) continue;
                editAt(*c, std::clamp(m_play.position(), c->start, c->end() - 1), [&](Clip &now) { Clip *c = &now;
                if (audio) { for (auto &s : soundPresets()) if (id == s.id) { const double g = c->sound.gain, pan = c->sound.pan; c->sound = s.sound; c->sound.gain = g; c->sound.pan = pan; } }
                else for (auto &l : looks()) if (id == l.id) { const auto lut = c->grade.lut; const double mix = c->grade.lutMix, clean = c->grade.denoise; c->grade = l.grade; c->grade.lut = lut; c->grade.lutMix = mix; c->grade.denoise = clean; }
                });
            }
        });
        if (sel.isEmpty()) m_timeline->select(ids);
        return;
    }
    // Where: the given end; or every cut inside the selection; or the end nearest to the playhead.
    struct Spot { QString clip; edit::Edge edge; };
    std::vector<Spot> spots;
    const auto &p0 = m_doc.project();
    if (!clip.isEmpty()) spots.push_back({clip, right ? edit::Edge::Right : edit::Edge::Left});
    else {
        for (auto &t : p0.tracks) if (t.video && !t.locked) for (size_t i = 1; i < t.clips.size(); ++i)
            if (t.clips[i - 1].end() == t.clips[i].start && sel.contains(t.clips[i].id) && sel.contains(t.clips[i - 1].id)) spots.push_back({t.clips[i].id, edit::Edge::Left});
        if (spots.empty()) {
            int64_t best = INT64_MAX;
            Spot s;
            for (auto &t : p0.tracks) if (t.video && !t.locked) for (auto &c : t.clips) {
                if (!sel.isEmpty() && !sel.contains(c.id)) continue;
                for (auto e : {edit::Edge::Left, edit::Edge::Right}) if (const int64_t d = std::abs((e == edit::Edge::Left ? c.start : c.end()) - m_timeline->playhead()); d < best) { best = d; s = {c.id, e}; }
            }
            if (!s.clip.isEmpty()) spots.push_back(s);
        }
    }
    if (spots.empty()) { statusBar()->showMessage(tr("Add a clip to the timeline first."), 5000); return; }
    const double seconds = QSettings().value("transitionSeconds", 1.0).toDouble();
    m_doc.apply(tr("Transition"), [&](Project &p) {
        for (auto &s : spots) {
            const Clip *c = p.findClip(s.clip);
            const int64_t n = std::max<int64_t>(2, std::llround(seconds * p.fps.value())), at = s.edge == edit::Edge::Left ? c->start : c->end();
            QStringList group = edit::withLinked(p, {s.clip});
            edit::setTransition(p, s.clip, s.edge, id, n);
            for (auto &g : group) { // the sound of the same shot crossfades too, if it is cut at the same place
                int t = -1; const Clip *a = p.findClip(g, &t);
                if (g != s.clip && !p.tracks[size_t(t)].video && (s.edge == edit::Edge::Left ? a->start : a->end()) == at) edit::setTransition(p, g, s.edge, "dissolve", n);
            }
        }
    });
    // Play it back at once: the playhead goes just before the transition.
    for (auto &t : m_doc.project().tracks) for (auto &c : t.clips) if (c.id == spots[0].clip) {
        const int64_t at = spots[0].edge == edit::Edge::Left ? c.start : c.end();
        if (!m_play.playing()) m_play.seek(std::clamp<int64_t>(at, 0, std::max<int64_t>(0, m_doc.project().duration() - 1)));
    }
}

static Grade automaticGrade(const QImage &im, Grade g)
{
    // Grey world for the white balance, percentiles for the light.
    std::array<int, 256> h{};
    double r = 0, gr = 0, b = 0; int n = 0, all = 0;
    for (int y = 0; y < im.height(); y += 2) {
        const uchar *s = im.constScanLine(y);
        for (int x = 0; x < im.width(); x += 2, s += 8) {
            const int l = (s[0] * 54 + s[1] * 183 + s[2] * 19) >> 8; ++h[size_t(l)]; ++all;
            if (l > 25 && l < 235 && std::max({s[0], s[1], s[2]}) - std::min({s[0], s[1], s[2]}) < 90) { r += s[0]; gr += s[1]; b += s[2]; ++n; }
        }
    }
    auto pct = [&](double q) { int c = 0; for (int i = 0; i < 256; ++i) if ((c += h[size_t(i)]) >= all * q) return i / 255.0; return 1.0; };
    if (n > all / 50) {
        r /= n; gr /= n; b /= n;
        g.temperature = std::clamp((b - r) / (0.35 * (b + r)) * 0.75, -0.6, 0.6);
        const double grey = (r * (1 + .35 * g.temperature) + b * (1 - .35 * g.temperature)) / 2;
        g.tint = std::clamp((1 - grey / std::max(1.0, gr)) / 0.22 * 0.75, -0.6, 0.6);
    }
    const double lo = pct(.005), hi = std::max(.1, pct(.995)), mid = pct(.5);
    g.exposure = hi < .8 ? std::min(1.5, 2.2 * std::log2(.8 / hi) * .8) : 0;
    g.whites = std::clamp((1 - std::max(hi, .8)) / .2, 0.0, 1.0) * .8;
    g.blacks = -std::clamp(lo / .15, 0.0, 1.0) * .8;
    g.shadows = mid < .32 ? std::min(.5, (.38 - mid) * 1.4) : 0;
    g.highlights = mid > .65 ? -std::min(.4, (mid - .6) * 1.2) : 0;
    g.vibrance = .12;
    return g;
}

void MainWindow::autoColour(const QString &id)
{
    const auto p = m_doc.snapshot();
    const Clip *c = p->findClip(id);
    const auto *m = c ? p->findMedia(c->mediaId) : nullptr;
    if (m && m->nest) { statusBar()->showMessage(tr("Open the nested edit to correct the colours of its clips."), 6000); return; }
    if (!m) return;
    const int64_t f = std::clamp(m_play.position(), c->start, c->end() - 1);
    QThreadPool::globalInstance()->start([this, id, path = m->path, still = m->kind == MediaKind::Image, t = m->fileTime(sourceSeconds(*p, *c, f)), table = inputLut(m->colour, p->hdr)] {
        QImage im = still ? loadStill(path, 960) : VideoDecoder(path).frameAt(t, {960, 540}, true);
        if (im.isNull()) return;
        if (table) im = applyLut(im, *table);
        const QImage rgba = im.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
        QMetaObject::invokeMethod(this, [this, id, rgba] {
            m_doc.apply(tr("Automatic colours"), [&](Project &q) { if (auto *k = q.findClip(id)) editAt(*k, std::clamp(m_play.position(), k->start, k->end() - 1), [&](Clip &x) { x.grade = automaticGrade(rgba, x.grade); }); });
        }, Qt::QueuedConnection);
    });
}

void MainWindow::matchLoudness(const QStringList &ids, double target)
{
    const auto p = m_doc.snapshot();
    struct Job { QString id, path; double from, length; };
    std::vector<Job> jobs;
    for (auto &id : ids) if (const Clip *c = p->findClip(id)) if (const auto *m = p->findMedia(c->mediaId); m && !m->nest && c->still < 0) { const double a = p->sourceSeconds(*c, c->start), b = p->sourceSeconds(*c, c->end()); jobs.push_back({id, m->path, std::max(0.0, std::min(a, b)), std::abs(b - a)}); }
    if (jobs.empty()) { statusBar()->showMessage(tr("Open the nested edit to measure the loudness of its clips."), 6000); return; }
    statusBar()->showMessage(tr("Measuring the loudness…"));
    QThreadPool::globalInstance()->start([this, jobs, target] {
        std::vector<Loudness> l;
        for (auto &j : jobs) l.push_back(measureLoudness(j.path, j.from, j.length, [] { return false; }));
        QMetaObject::invokeMethod(this, [this, jobs, l, target] {
            QString text;
            m_doc.apply(tr("Match the loudness"), [&](Project &q) {
                for (size_t i = 0; i < jobs.size(); ++i) if (auto *c = q.findClip(jobs[i].id); c && l[i].ok && l[i].lufs > -70) {
                    c->sound.gain = std::clamp(target - l[i].lufs, -40.0, 40.0);
                    text = tr("Loudness: %1 LUFS, gain %2 dB").arg(l[i].lufs, 0, 'f', 1).arg(c->sound.gain, 0, 'f', 1);
                }
            });
            statusBar()->showMessage(text.isEmpty() ? tr("This clip is silent.") : text, 8000);
        }, Qt::QueuedConnection);
    });
}

void MainWindow::addToScene(const QString &clip, const QString &media)
{
    if (media.isEmpty()) {
        const QStringList f = QFileDialog::getOpenFileNames(this, tr("Add an object to the scene"), QSettings().value("importDir").toString(), tr("3D objects") + " (*." + modelExtensions().join(" *.") + ")");
        if (f.isEmpty()) return;
        QSettings().setValue("importDir", QFileInfo(f[0]).absolutePath());
        for (auto &x : f) importFiles({x}, {}, [this, clip](const QString &id) { addToScene(clip, id); });
        return;
    }
    int n = -1;
    m_doc.apply(tr("Add an object to the scene"), [&](Project &p) { n = edit::addActor(p, clip, media); });
    if (n >= 0) m_inspector->objectPanel()->setActor(n);
}

void MainWindow::objectOnTracker(const QString &clip, const QString &tracker, const QString &media)
{
    if (media.isEmpty()) {
        const QString f = QFileDialog::getOpenFileName(this, tr("Add a 3D object that follows it"), QSettings().value("importDir").toString(), tr("3D objects") + " (*." + modelExtensions().join(" *.") + ")");
        if (f.isEmpty()) return;
        QSettings().setValue("importDir", QFileInfo(f).absolutePath());
        importFiles({f}, {}, [this, clip, tracker](const QString &id) { objectOnTracker(clip, tracker, id); });
        return;
    }
    QString id;
    m_doc.apply(tr("Add a 3D object that follows it"), [&](Project &p) { id = edit::addObjectOn(p, clip, tracker, media); });
    if (id.isEmpty()) return;
    m_timeline->select({id});
    if (const Clip *c = m_doc.project().findClip(id); c && (m_play.position() < c->start || m_play.position() >= c->end())) m_play.seek(c->start);
}

void MainWindow::startTracking(const QRectF &out, const std::vector<QPointF> &points)
{
    const auto p = m_doc.snapshot();
    const Clip *c = p->findClip(m_trackClip);
    if (!c) return;
    const int64_t f = std::clamp(m_play.position(), c->start, c->end() - 1);
    // From the preview to the source picture, whatever the clip's own position and scale.
    const QSizeF s = sourceSize(*p, *c);
    const QTransform inv = placement(*p, *c, s, {p->width, p->height}, f).inverted();
    const QRectF src = inv.mapRect(QRectF(out.x() * p->width, out.y() * p->height, out.width() * p->width, out.height() * p->height));
    const QRectF region(src.x() / s.width(), src.y() / s.height(), src.width() / s.width(), src.height() / s.height());
    if (!m_reshape.isEmpty()) { // the shape alone: kept relative to the followed box
        const QString tracker = std::exchange(m_reshape, {});
        m_doc.apply(tr("Area"), [&](Project &q) {
            const Clip *k = q.findClip(m_trackClip);
            const Tracker *t = nullptr;
            for (auto &x : k->trackers) if (x.id == tracker && x.motion) t = &x;
            if (!t) return;
            const auto at = t->motion->at(sourceSeconds(q, *k, f));
            std::vector<QPointF> rel;
            for (auto &v : points) {
                const double x = (region.center().x() + v.x() * region.width() / 2 - at.x) * s.width(), y = (region.center().y() + v.y() * region.height() / 2 - at.y) * s.height();
                const double ca = std::cos(at.rotation), sa = std::sin(at.rotation);
                rel.push_back({(x * ca + y * sa) * 2 / std::max(1.0, at.w * s.width()), (y * ca - x * sa) * 2 / std::max(1.0, at.h * s.height())});
            }
            for (auto &tr : q.tracks) for (auto &c : tr.clips) for (auto &x : c.trackers) if (x.id == tracker) { x.shape = MaskShape::Free; x.points = rel; x.grow = 1; }
        });
        return;
    }
    auto *pd = new QProgressDialog(tr("Following the object…"), tr("Cancel"), 0, 1000, this);
    pd->setWindowModality(Qt::WindowModal); pd->setMinimumDuration(300); pd->setAutoClose(false); pd->setAutoReset(false);
    auto stop = std::make_shared<std::atomic<bool>>(false);
    connect(pd, &QProgressDialog::canceled, this, [stop] { *stop = true; });
    auto *worker = QThread::create([this, p, id = m_trackClip, f, region, stop, pd, shape = m_trackShape, points] {
        int last = -1;
        const auto r = trackObject(*p, *p->findClip(id), f, region, [&](double x) {
            if (const int v = int(x * 999); v / 10 != last / 10) { last = v; QMetaObject::invokeMethod(pd, [pd, v] { pd->setValue(v); }, Qt::QueuedConnection); }
            return !*stop;
        }, shape, points);
        QMetaObject::invokeMethod(this, [this, r, id, stop, pd, shape, points] {
            pd->deleteLater();
            if (*stop) return;
            if (!r.motion) { QMessageBox::information(this, tr("Tracking"), r.error); return; }
            m_doc.apply(tr("Follow an object"), [&](Project &q) {
                int n = 1; for (auto &t : q.tracks) for (auto &k : t.clips) n += int(k.trackers.size());
                if (auto *k = q.findClip(id)) {
                    Tracker t{newId(), tr("Object %1").arg(n), r.motion};
                    t.shape = shape; t.points = points;
                    k->trackers.push_back(t);
                }
            });
            m_inspector->setCurrentIndex(Inspector::Tracking);
            if (r.motion->outBefore || r.motion->outAfter) statusBar()->showMessage(tr("The object goes out of the picture: whatever hides it or follows it goes with it."), 10000);
            if (r.lostBefore || r.lostAfter)
                QMessageBox::information(this, tr("Tracking"), tr("The object was lost before the end of the clip (hidden or blurred). It is followed over %1 of %2 frames.").arg(r.motion->points.size()).arg(m_doc.project().findClip(id) ? m_doc.project().findClip(id)->length : 0));
        }, Qt::QueuedConnection);
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    m_trackThread = worker;
    m_trackStop = stop;
    worker->start();
}

void MainWindow::copy(bool cut)
{
    const auto s = m_timeline->selection();
    if (s.isEmpty()) return;
    m_clipboard.clear();
    const auto &p = m_doc.project();
    for (auto &id : s) {
        int t = -1;
        if (const Clip *c = p.findClip(id, &t)) m_clipboard.push_back({*c, {p.tracks[size_t(t)].video, edit::nthOfTrack(p, t)}});
    }
    if (cut) m_doc.apply(tr("Cut to clipboard"), [&](Project &q) { edit::remove(q, s, false); });
}

void MainWindow::paste()
{
    if (m_clipboard.empty()) return;
    int64_t first = INT64_MAX, end = 0;
    for (auto &c : m_clipboard) first = std::min(first, c.first.start);
    const int64_t at = m_timeline->playhead();
    QStringList ids;
    m_doc.apply(tr("Paste"), [&](Project &p) {
        QHash<QString, QString> links;
        for (auto &[c0, where] : m_clipboard) {
            Clip c = c0;
            if (c.kind == ClipKind::Media && (!p.findMedia(c.mediaId) || !edit::fits(p, c.mediaId))) continue; // copied from another project, or into itself
            if (c.object) c.object.edit([&](Object3D &o) { std::erase_if(o.extras, [&](auto &x) { return !p.findMedia(x.mediaId); }); });
            c.id = newId();
            if (!c.linkId.isEmpty()) { auto &l = links[c.linkId]; if (l.isEmpty()) l = newId(); c.linkId = l; }
            c.start += at - first;
            end = std::max(end, c.end());
            ids << c.id;
            edit::place(p, edit::ensureTrack(p, where.first, where.second), c);
        }
    });
    m_timeline->select(ids);
    if (end) m_play.seek(end);
}

void MainWindow::jumpToCut(int dir)
{
    const int64_t now = m_timeline->playhead();
    int64_t best = dir < 0 ? 0 : m_doc.project().duration();
    for (auto &t : m_doc.project().tracks)
        for (auto &c : t.clips)
            for (int64_t f : {c.start, c.end()}) {
                if (dir < 0 && f < now) best = std::max(best, f);
                if (dir > 0 && f > now) best = std::min(best, f);
            }
    m_play.seek(best);
}

void MainWindow::showExport()
{
    const auto whole = std::make_shared<const Project>(edit::mainOf(m_doc.project())); // the film, even from inside a nested edit
    if (whole->duration() == 0) { QMessageBox::information(this, tr("Export the movie"), tr("The timeline is empty.")); return; }
    m_play.pause();
    const QString dir = QSettings().value("exportDir", QStandardPaths::writableLocation(QStandardPaths::MoviesLocation)).toString();
    const QString name = m_doc.path().isEmpty() ? tr("My movie") : QFileInfo(m_doc.path()).completeBaseName();
    ExportDialog(whole, QDir(dir).filePath(name + ".mp4"), this).exec();
}

void MainWindow::showProjectSettings()
{
    ProjectDialog d(m_doc.project(), this);
    if (d.exec() != QDialog::Accepted) return;
    m_play.pause();
    const double k = d.fps().value() / m_doc.project().fps.value();
    const auto pos = int64_t(double(m_play.position()) * k);
    m_doc.apply(tr("Project settings"), [&](Project &p) { edit::setFormat(p, d.size().width(), d.size().height(), d.fps()); if (d.fill()) for (auto &t : p.tracks) for (auto &c : t.clips) if (t.video && c.kind == ClipKind::Media) c.fill = *d.fill(); p.sampleRate = d.sampleRate(); p.hdr = d.hdr(); });
    m_play.seek(pos);
}

void MainWindow::removeMedia()
{
    const auto ids = m_bin->selectedMedia();
    if (ids.isEmpty()) return;
    const int used = edit::usesOf(m_doc.project(), ids);
    if (used && QMessageBox::question(this, tr("Remove from project"), tr("These media are used in the timeline. Remove their clips too?")) != QMessageBox::Yes) return;
    m_doc.apply(tr("Remove from project"), [&](Project &p) { edit::removeMedia(p, ids); });
}

void MainWindow::setLanguage(const QString &code)
{
    QSettings().setValue("language", code);
    QMessageBox::information(this, tr("Language"), tr("The language will change the next time you start Open-Movie-Cut."));
}

void MainWindow::openStudio()
{
    if (!m_studio) {
        m_play.pause();
        m_studio = new StudioWindow([this] { return m_doc.snapshot(); });
        connect(m_studio, &StudioWindow::recorded, this, [this](const QString &f) { importFiles({f}); }); // ready to be edited
    }
    m_studio->show(); m_studio->raise(); m_studio->activateWindow();
}

void MainWindow::onUpdate(const QString &version, const QString &notes, const QUrl &page)
{
    if (m_quietCheck && QSettings().value("skippedUpdate").toString() == version) return;
    UpdateDialog d(m_updater, version, notes, page, [this] { return confirmClose(); }, this);
    connect(&d, &UpdateDialog::restarting, this, [this] {
        QSettings s; // where to start again
        s.setValue("updatedFrom", OMC_VERSION);
        s.setValue("reopen", m_doc.path());
        s.setValue("reopenFrame", qlonglong(m_play.position()));
        s.sync();
        m_doc.undoStack()->setClean(); // saved or given up just before
        QTimer::singleShot(0, qApp, &QCoreApplication::quit);
    });
    d.exec();
}

void MainWindow::resumeAfterUpdate(bool openProjectToo)
{
    QSettings s;
    const QString from = s.value("updatedFrom").toString(), path = s.value("reopen").toString();
    const qint64 frame = s.value("reopenFrame").toLongLong();
    for (const char *k : {"updatedFrom", "reopen", "reopenFrame"}) s.remove(k);
    if (from.isEmpty()) return;
    if (from != OMC_VERSION) statusBar()->showMessage(tr("Open-Movie-Cut is now up to date: version %1.").arg(OMC_VERSION), 15000);
    if (openProjectToo && !path.isEmpty() && QFileInfo::exists(path) && openProject(path)) m_play.seek(frame);
}

void MainWindow::dragEnterEvent(QDragEnterEvent *e) { if (e->mimeData()->hasUrls()) e->acceptProposedAction(); }

void MainWindow::dropEvent(QDropEvent *e)
{
    QStringList f;
    for (auto &u : e->mimeData()->urls()) if (u.isLocalFile()) f << u.toLocalFile();
    e->acceptProposedAction();
    importFiles(f);
}

} // namespace omc
