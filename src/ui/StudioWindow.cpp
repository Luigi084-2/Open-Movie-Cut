// SPDX-License-Identifier: GPL-3.0-or-later
#include "StudioWindow.h"
#include "StudioCanvas.h"
#include "Theme.h"
#include "Widgets.h"
#include "engine/Exporter.h"
#include "media/Media.h"
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QColorDialog>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QShortcut>
#include <QSpinBox>
#include <QStorageInfo>
#include <QThreadPool>
#include <QToolButton>
#include <QVBoxLayout>
#include <cmath>

namespace omc {

// ---------------------------------------------------------------- level

LevelBar::LevelBar(QWidget *p) : QWidget(p) { setFixedHeight(12); setMinimumWidth(80); }

void LevelBar::set(float l, float r)
{
    const float v[2] = {l, r};
    for (int i = 0; i < 2; ++i) {
        const double db = v[i] > 1e-5f ? 20 * std::log10(double(v[i])) : -90;
        m_level[i] = std::max(db, m_level[i] - 1.6); // falls slowly, so that it can be read
        if (db >= m_peak[i]) { m_peak[i] = db; m_hold[i] = 25; } else if (--m_hold[i] < 0) m_peak[i] -= 1.2;
    }
    update();
}

void LevelBar::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    const double w = width();
    auto x = [w](double db) { return std::clamp((db + 60) / 60, 0.0, 1.0) * w; };
    for (int i = 0; i < 2; ++i) {
        const QRectF r(0, i * 6.5, w, 5);
        p.fillRect(r, theme::line);
        const struct { double from, to; QColor c; } part[3] = {{-60, -18, QColor(0x35, 0xc7, 0x7a)}, {-18, -6, QColor(0xf2, 0xc0, 0x37)}, {-6, 0, QColor(0xf0, 0x45, 0x4b)}};
        for (auto &k : part) { const double a = x(k.from), b = x(std::min(k.to, m_level[i])); if (b > a) p.fillRect(QRectF(a, r.top(), b - a, r.height()), k.c); }
        if (m_peak[i] > -59) p.fillRect(QRectF(x(m_peak[i]) - 1, r.top(), 2, r.height()), theme::text);
    }
}

// ---------------------------------------------------------------- window

QString StudioWindow::kindName(SourceKind k)
{
    switch (k) {
    case SourceKind::Screen: return tr("Screen");
    case SourceKind::Window: return tr("Window");
    case SourceKind::Camera: return tr("Camera");
    case SourceKind::Image: return tr("Picture");
    case SourceKind::Movie: return tr("Video");
    case SourceKind::Text: return tr("Text");
    case SourceKind::Colour: return tr("Background colour");
    case SourceKind::Project: return tr("Montage");
    }
    return {};
}
static const char *kindIcon(SourceKind k)
{
    switch (k) {
    case SourceKind::Screen: return "screen"; case SourceKind::Window: return "window"; case SourceKind::Camera: return "camera"; case SourceKind::Image: return "picture";
    case SourceKind::Movie: return "movie"; case SourceKind::Text: return "title"; case SourceKind::Colour: return "paint3d"; case SourceKind::Project: return "razor";
    }
    return "movie";
}

static QToolButton *smallButton(const char *icon, const QString &tip)
{
    auto *b = new QToolButton;
    b->setIcon(theme::icon(icon)); b->setIconSize({17, 17}); b->setToolTip(tip); b->setFocusPolicy(Qt::NoFocus);
    return b;
}

StudioWindow::StudioWindow(std::function<Snapshot()> timeline, bool devices, QWidget *parent)
    : QMainWindow(parent, Qt::Window), m_setup(LiveSetup::load()), m_timeline(std::move(timeline)), m_devices(devices)
{
    setWindowTitle(tr("Live studio") + " · Open-Movie-Cut");
    setAttribute(Qt::WA_DeleteOnClose);
    for (size_t i = 0; i < m_setup.scenes.size(); ++i) if (m_setup.scenes[i].name.isEmpty()) m_setup.scenes[i].name = tr("Scene %1").arg(i + 1);
    for (auto &a : m_setup.audio) if (a.name.isEmpty()) a.name = a.desktop ? tr("Computer sound") : tr("Microphone");
    m_engine = new LiveEngine(this, devices);

    m_canvas = new StudioCanvas;
    m_canvas->sizeOf = [this](const QString &id) { return m_engine->size(id); };
    auto *centre = new QWidget;
    auto *v = new QVBoxLayout(centre);
    v->setContentsMargins(8, 8, 8, 8); v->setSpacing(8);
    auto *top = new QHBoxLayout; top->setSpacing(8);
    top->addWidget(m_canvas, 1);
    m_props = new QWidget;
    m_propsBox = new QVBoxLayout(m_props); m_propsBox->setContentsMargins(10, 6, 10, 10);
    auto *scroll = new QScrollArea; scroll->setWidgetResizable(true); scroll->setWidget(m_props); scroll->setFixedWidth(330); scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    top->addWidget(scroll);
    v->addLayout(top, 1);

    auto panel = [](const QString &title, QHBoxLayout *&head) {
        auto *w = new QWidget;
        w->setObjectName("studioPanel"); w->setAttribute(Qt::WA_StyledBackground);
        w->setStyleSheet(QString("#studioPanel{background:%1;border-radius:8px;}").arg(theme::panel.name()));
        auto *b = new QVBoxLayout(w); b->setContentsMargins(10, 8, 10, 10); b->setSpacing(6);
        head = new QHBoxLayout;
        auto *l = new QLabel(title); l->setStyleSheet("font-weight:600;");
        head->addWidget(l, 1);
        b->addLayout(head);
        return w;
    };
    auto *bottom = new QHBoxLayout; bottom->setSpacing(8);
    QHBoxLayout *h;

    // Scenes
    auto *w = panel(tr("Scenes"), h);
    auto *addScene = smallButton("plus", tr("New scene")), *copyScene = smallButton("copy", tr("Duplicate this scene")), *delScene = smallButton("delete", tr("Delete this scene"));
    for (auto *b : {addScene, copyScene, delScene}) h->addWidget(b);
    m_scenes = new QListWidget; m_scenes->setDragDropMode(QAbstractItemView::InternalMove); m_scenes->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    static_cast<QVBoxLayout *>(w->layout())->addWidget(m_scenes);
    w->setFixedWidth(200); bottom->addWidget(w);
    auto newScene = [this](bool copy) {
        Scene s{newId(), tr("Scene %1").arg(m_setup.scenes.size() + 1), {}};
        if (copy) if (auto *o = m_setup.scene(m_engine->scene())) { s.sources = o->sources; for (auto &x : s.sources) x.id = newId(); }
        edit([&](LiveSetup &l) { l.scenes.push_back(s); });
        m_engine->show(s.id); refresh();
    };
    connect(addScene, &QToolButton::clicked, this, [newScene] { newScene(false); });
    connect(copyScene, &QToolButton::clicked, this, [newScene] { newScene(true); });
    connect(delScene, &QToolButton::clicked, this, [this] {
        if (m_setup.scenes.size() < 2) return;
        const QString id = m_engine->scene();
        edit([&](LiveSetup &l) { std::erase_if(l.scenes, [&](auto &s) { return s.id == id; }); });
    });
    connect(m_scenes, &QListWidget::currentItemChanged, this, [this](QListWidgetItem *i) {
        if (m_loading || !i) return;
        m_engine->show(i->data(Qt::UserRole).toString());
        m_source.clear();
        refresh();
    });
    connect(m_scenes, &QListWidget::itemChanged, this, [this](QListWidgetItem *i) {
        if (m_loading) return;
        const QString id = i->data(Qt::UserRole).toString(), n = i->text().trimmed();
        if (!n.isEmpty()) edit([&](LiveSetup &l) { if (auto *s = l.scene(id)) s->name = n; });
    });
    connect(m_scenes->model(), &QAbstractItemModel::rowsMoved, this, [this] {
        if (m_loading) return;
        QStringList o; for (int i = 0; i < m_scenes->count(); ++i) o << m_scenes->item(i)->data(Qt::UserRole).toString();
        QTimer::singleShot(0, this, [this, o] { edit([&](LiveSetup &l) { std::stable_sort(l.scenes.begin(), l.scenes.end(), [&](auto &a, auto &b) { return o.indexOf(a.id) < o.indexOf(b.id); }); }); });
    });

    // Sources
    w = panel(tr("Sources"), h);
    m_add = new QMenu(this);
    auto *addSource = smallButton("plus", tr("Add a source")); addSource->setMenu(m_add); addSource->setPopupMode(QToolButton::InstantPopup); addSource->setObjectName("addSource");
    addSource->setStyleSheet("QToolButton::menu-indicator{image:none;}");
    connect(m_add, &QMenu::aboutToShow, this, &StudioWindow::fillAddMenu);
    auto *up = smallButton("up", tr("Bring forward")), *down = smallButton("down", tr("Send backward")), *del = smallButton("delete", tr("Remove this source"));
    for (auto *b : {addSource, up, down, del}) h->addWidget(b);
    m_sources = new QListWidget; m_sources->setContextMenuPolicy(Qt::CustomContextMenu); m_sources->setIconSize({17, 17}); m_sources->setObjectName("sources");
    static_cast<QVBoxLayout *>(w->layout())->addWidget(m_sources);
    w->setFixedWidth(260); bottom->addWidget(w);
    connect(m_sources, &QListWidget::currentItemChanged, this, [this](QListWidgetItem *i) {
        if (m_loading) return;
        m_source = i ? i->data(Qt::UserRole).toString() : QString();
        m_canvas->select(m_source); buildProperties();
    });
    connect(m_sources, &QListWidget::customContextMenuRequested, this, [this](const QPoint &p) { sourceMenu(m_sources->mapToGlobal(p)); });
    connect(m_canvas, &StudioCanvas::menuRequested, this, &StudioWindow::sourceMenu);
    auto move = [this](int way) {
        edit([&](LiveSetup &l) {
            Scene *s = l.scene(m_engine->scene());
            if (!s) return;
            for (size_t i = 0; i < s->sources.size(); ++i) if (s->sources[i].id == m_source) {
                const size_t j = i + size_t(way);
                if (j < s->sources.size()) std::swap(s->sources[i], s->sources[j]);
                break;
            }
        });
    };
    auto remove = [this] {
        if (m_source.isEmpty()) return;
        const QString id = m_source; m_source.clear();
        edit([&](LiveSetup &l) { if (Scene *s = l.scene(m_engine->scene())) std::erase_if(s->sources, [&](auto &x) { return x.id == id; }); });
    };
    connect(up, &QToolButton::clicked, this, [move] { move(1); });
    connect(down, &QToolButton::clicked, this, [move] { move(-1); });
    connect(del, &QToolButton::clicked, this, remove);

    // Mixer
    w = panel(tr("Sound"), h);
    auto *addMic = smallButton("plus", tr("Add a sound input"));
    h->addWidget(addMic);
    connect(addMic, &QToolButton::clicked, this, [this, addMic] {
        QMenu m;
        const auto d = SoundDevices::list();
        auto entry = [&](const QString &text, const QString &dev, bool desktop) {
            m.addAction(text, this, [=, this] { edit([&](LiveSetup &l) { l.audio.push_back({newId(), dev.isEmpty() ? (desktop ? tr("Computer sound") : tr("Microphone")) : dev, dev, desktop}); }); });
        };
        m.addSection(tr("Microphones and inputs"));
        entry(tr("Default microphone"), {}, false); for (auto &n : d.microphones) entry(n, n, false);
        m.addSection(tr("What the computer plays"));
        entry(tr("Default output"), {}, true); for (auto &n : d.outputs) entry(n, n, true);
        m.exec(addMic->mapToGlobal(QPoint(0, addMic->height())));
    });
    m_mixer = new QWidget; m_mixerBox = new QVBoxLayout(m_mixer); m_mixerBox->setContentsMargins(0, 0, 6, 0); m_mixerBox->setSpacing(10);
    auto *ms = new QScrollArea; ms->setWidgetResizable(true); ms->setWidget(m_mixer);
    static_cast<QVBoxLayout *>(w->layout())->addWidget(ms, 1);
    auto *mr = new QHBoxLayout; m_master = new LevelBar; mr->addWidget(new QLabel(tr("Mix"))); mr->addWidget(m_master, 1);
    static_cast<QVBoxLayout *>(w->layout())->addLayout(mr);
    bottom->addWidget(w, 1);

    // Controls
    w = panel(tr("Broadcast"), h);
    auto *settings = smallButton("gear", tr("Settings: destinations, quality, recording")); settings->setObjectName("settings");
    h->addWidget(settings);
    connect(settings, &QToolButton::clicked, this, &StudioWindow::showSettings);
    auto *b = static_cast<QVBoxLayout *>(w->layout());
    m_live = new QPushButton; m_live->setObjectName("live"); m_live->setMinimumHeight(38);
    m_liveInfo = new QLabel; m_liveInfo->setWordWrap(true);
    m_record = new QPushButton; m_record->setObjectName("record"); m_record->setMinimumHeight(38);
    m_recordInfo = new QLabel; m_recordInfo->setWordWrap(true);
    for (auto *l : {m_liveInfo, m_recordInfo}) l->setStyleSheet(QString("color:%1;").arg(theme::dim.name()));
    b->addWidget(m_live); b->addWidget(m_liveInfo); b->addWidget(m_record); b->addWidget(m_recordInfo); b->addStretch();
    m_transition = new QComboBox; m_transition->setMinimumContentsLength(10); m_transition->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_transition->addItem(tr("Cut"), "");
    for (auto &t : transitionDefs()) m_transition->addItem(transitionName(t.id), t.id);
    m_transitionMs = new QSpinBox; m_transitionMs->setRange(50, 5000); m_transitionMs->setSingleStep(50); m_transitionMs->setSuffix(" ms");
    auto *tr1 = new QHBoxLayout; tr1->addWidget(m_transition, 1); tr1->addWidget(m_transitionMs);
    b->addWidget(new QLabel(tr("Between two scenes"))); b->addLayout(tr1);
    w->setFixedWidth(300); bottom->addWidget(w);
    connect(m_live, &QPushButton::clicked, this, &StudioWindow::toggleLive);
    connect(m_record, &QPushButton::clicked, this, &StudioWindow::toggleRecord);
    connect(m_transition, &QComboBox::activated, this, [this](int i) { edit([&](LiveSetup &l) { l.transition = m_transition->itemData(i).toString(); }); });
    connect(m_transitionMs, &QSpinBox::valueChanged, this, [this](int x) { if (!m_loading) edit([&](LiveSetup &l) { l.transitionMs = x; }, "tms"); });

    auto *bw = new QWidget; bw->setLayout(bottom); bottom->setContentsMargins(0, 0, 0, 0); bw->setFixedHeight(276);
    v->addWidget(bw);
    m_status = new QLabel; m_status->setStyleSheet(QString("color:%1;").arg(theme::dim.name()));
    v->addWidget(m_status);
    setCentralWidget(centre);

    connect(m_engine, &LiveEngine::picture, m_canvas, &StudioCanvas::setPicture);
    connect(m_engine, &LiveEngine::recorded, this, [this](const QString &p, const QString &e) {
        if (!e.isEmpty()) QMessageBox::warning(this, tr("Recording"), tr("The recording stopped: %1").arg(e));
        if (QFileInfo(p).size() > 0) { m_recordInfo->setText(tr("Saved, and placed in the library: %1").arg(QFileInfo(p).fileName())); emit recorded(p); }
    });
    connect(m_canvas, &StudioCanvas::selected, this, [this](const QString &id) {
        m_source = id;
        m_loading = true;
        for (int i = 0; i < m_sources->count(); ++i) if (m_sources->item(i)->data(Qt::UserRole).toString() == id) m_sources->setCurrentRow(i);
        if (id.isEmpty()) m_sources->setCurrentRow(-1);
        m_loading = false;
        buildProperties();
    });
    connect(m_canvas, &StudioCanvas::changed, this, [this](const LiveSource &n) { change([&](LiveSource &s) { s = n; }, "drag"); });
    connect(m_canvas, &StudioCanvas::released, this, [this] { m_merge.clear(); });
    connect(m_canvas, &StudioCanvas::filesDropped, this, &StudioWindow::addFiles);

    auto key = [this](const QKeySequence &k, auto f) { auto *s = new QShortcut(k, this); connect(s, &QShortcut::activated, this, f); };
    key(QKeySequence::Undo, [this] { undo(false); }); key(QKeySequence::Redo, [this] { undo(true); });
    key(QKeySequence::Delete, remove);
#ifdef Q_OS_MACOS
    key(QKeySequence(Qt::Key_Backspace), remove);
#endif
    key(QKeySequence::Copy, [this] { if (auto *s = current()) m_copied = *s; });
    key(QKeySequence::Paste, [this] { if (m_copied) { LiveSource s = *m_copied; s.id = newId(); this->addSource(s); } });
    for (int i = 0; i < 12; ++i) key(QKeySequence(Qt::Key_F1 + i), [this, i] { if (i < m_scenes->count()) m_scenes->setCurrentRow(i); });

    m_timer.setInterval(40); connect(&m_timer, &QTimer::timeout, this, &StudioWindow::tick); m_timer.start();
    m_save.setSingleShot(true); m_save.setInterval(800); connect(&m_save, &QTimer::timeout, this, [this] { m_setup.save(); });
    QSettings s;
    if (!s.contains("studioGeometry")) resize(1360, 860);
    restoreGeometry(s.value("studioGeometry").toByteArray());
    m_engine->setSetup(std::make_shared<LiveSetup>(m_setup), m_timeline ? m_timeline() : Snapshot());
    refresh();
    buildProperties();
}

StudioWindow::~StudioWindow()
{
    m_timer.stop();
    m_engine->disconnect(this);
    if (m_save.isActive()) m_setup.save();
    delete m_engine; // before the widgets it draws on
}

void StudioWindow::closeEvent(QCloseEvent *e)
{
    if (m_engine->live() || m_engine->recording()) {
        if (QMessageBox::question(this, tr("Live studio"), m_engine->live() ? tr("You are live. Stop everything and close?") : tr("A recording is in progress. Stop it and close?")) != QMessageBox::Yes) return e->ignore();
        m_engine->endLive(); m_engine->endRecord();
    }
    QSettings().setValue("studioGeometry", saveGeometry());
}

// ---------------------------------------------------------------- changes

void StudioWindow::edit(const std::function<void(LiveSetup &)> &f, const QString &merge)
{
    LiveSetup n = m_setup;
    f(n);
    if (n == m_setup) return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (merge.isEmpty() || merge != m_merge || now - m_mergeAt > 1500) { m_undo.push_back(m_setup); if (m_undo.size() > 200) m_undo.erase(m_undo.begin()); }
    m_merge = merge; m_mergeAt = now;
    m_redo.clear();
    m_setup = std::move(n);
    m_engine->setSetup(std::make_shared<LiveSetup>(m_setup), m_timeline ? m_timeline() : Snapshot());
    m_save.start();
    refresh();
}

void StudioWindow::undo(bool redo)
{
    auto &from = redo ? m_redo : m_undo; auto &to = redo ? m_undo : m_redo;
    if (from.empty()) return;
    to.push_back(m_setup); m_setup = from.back(); from.pop_back(); m_merge.clear();
    m_engine->setSetup(std::make_shared<LiveSetup>(m_setup));
    m_save.start();
    refresh(); buildProperties();
}

LiveSource *StudioWindow::current() { return m_setup.source(m_engine->scene(), m_source); }

void StudioWindow::change(const std::function<void(LiveSource &)> &f, const QString &merge)
{
    if (m_loading || m_source.isEmpty()) return;
    const QString sc = m_engine->scene(), id = m_source;
    edit([&](LiveSetup &l) { if (auto *s = l.source(sc, id)) f(*s); }, merge.isEmpty() ? merge : merge + id);
}

void StudioWindow::refresh()
{
    m_loading = true;
    const QString now = m_engine->scene();
    if (m_scenes->count() != int(m_setup.scenes.size())) { m_scenes->clear(); for (size_t i = 0; i < m_setup.scenes.size(); ++i) m_scenes->addItem(new QListWidgetItem); }
    for (size_t i = 0; i < m_setup.scenes.size(); ++i) {
        auto *it = m_scenes->item(int(i));
        it->setText(m_setup.scenes[i].name); it->setData(Qt::UserRole, m_setup.scenes[i].id);
        it->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable | Qt::ItemIsDragEnabled);
        if (i < 12) it->setToolTip(tr("Key F%1").arg(i + 1));
        if (m_setup.scenes[i].id == now) m_scenes->setCurrentRow(int(i));
    }
    m_transition->setCurrentIndex(std::max(0, m_transition->findData(m_setup.transition)));
    m_transitionMs->setValue(m_setup.transitionMs); m_transitionMs->setEnabled(!m_setup.transition.isEmpty());
    m_loading = false;
    if (!current() && !m_source.isEmpty()) m_source.clear();
    refreshSources(); refreshMixer();
    if (auto *s = m_setup.scene(now)) m_canvas->setScene(*s, {m_setup.width, m_setup.height});
    m_canvas->select(m_source);
    if (m_built != m_source) buildProperties(); else loadProperties();
}

void StudioWindow::refreshSources()
{
    const Scene *sc = std::as_const(m_setup).scene(m_engine->scene());
    if (!sc) return;
    m_loading = true;
    // Kept as it is when only a position changed: the list must not flicker while dragging.
    QStringList shape;
    for (auto it = sc->sources.rbegin(); it != sc->sources.rend(); ++it) shape << it->id + it->name + QString::number(it->visible) + QString::number(it->locked);
    if (m_sources->property("shape").toStringList() != shape || m_sources->count() != int(sc->sources.size())) {
        m_sources->setProperty("shape", shape);
        m_sources->clear();
        for (auto it = sc->sources.rbegin(); it != sc->sources.rend(); ++it) { // top of the list = in front
            auto *i = new QListWidgetItem(m_sources);
            i->setData(Qt::UserRole, it->id); i->setSizeHint({10, 34});
            auto *row = new QWidget; auto *h = new QHBoxLayout(row); h->setContentsMargins(4, 0, 2, 0); h->setSpacing(4);
            auto *ic = new QLabel; ic->setPixmap(theme::icon(kindIcon(it->kind)).pixmap(17, 17));
            auto *n = new QLabel(it->name); n->setAttribute(Qt::WA_TransparentForMouseEvents); ic->setAttribute(Qt::WA_TransparentForMouseEvents);
            n->setMinimumWidth(10); n->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            if (!it->visible) n->setStyleSheet(QString("color:%1;").arg(theme::dim.name()));
            auto *eye = smallButton(it->visible ? "eye" : "eyeoff", tr("Show or hide")), *lock = smallButton(it->locked ? "lock" : "unlock", tr("Lock the position"));
            h->addWidget(ic); h->addWidget(n, 1); h->addWidget(eye); h->addWidget(lock);
            m_sources->setItemWidget(i, row);
            const QString id = it->id;
            connect(eye, &QToolButton::clicked, this, [this, id] { edit([&](LiveSetup &l) { if (auto *s = l.source(m_engine->scene(), id)) s->visible = !s->visible; }); });
            connect(lock, &QToolButton::clicked, this, [this, id] { edit([&](LiveSetup &l) { if (auto *s = l.source(m_engine->scene(), id)) s->locked = !s->locked; }); });
        }
    }
    int row = -1;
    for (int i = 0; i < m_sources->count(); ++i) if (m_sources->item(i)->data(Qt::UserRole).toString() == m_source) row = i;
    m_sources->setCurrentRow(row);
    m_loading = false;
}

void StudioWindow::refreshMixer()
{
    const Scene *sc = std::as_const(m_setup).scene(m_engine->scene());
    QString shape;
    for (auto &a : m_setup.audio) shape += a.id + a.name + QString::number(a.muted) + ';';
    if (sc) for (auto &s : sc->sources) if (s.kind == SourceKind::Movie || s.kind == SourceKind::Project) shape += s.id + s.name + QString::number(s.muted) + ';';
    if (shape == m_mixerShape) return;
    m_mixerShape = shape;
    m_strips.clear();
    while (auto *i = m_mixerBox->takeAt(0)) { if (i->widget()) i->widget()->deleteLater(); delete i; }
    auto strip = [this](const QString &id, const QString &name, double gain, bool muted, auto setGain, auto setMute, auto more) {
        auto *w = new QWidget; auto *v = new QVBoxLayout(w); v->setContentsMargins(0, 0, 0, 0); v->setSpacing(3);
        auto *h = new QHBoxLayout; h->setSpacing(4);
        auto *n = new QLabel(name); n->setMinimumWidth(10); n->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred); n->setToolTip(name);
        auto *mute = smallButton(muted ? "mute" : "sound", tr("Mute")), *gear = smallButton("gear", tr("Device, sound retouching, delay…"));
        h->addWidget(n, 1); h->addWidget(mute); h->addWidget(gear);
        auto *bar = new LevelBar;
        auto *g = new ValueSlider(-60, 20, 0, 1, " dB"); g->setValue(gain);
        v->addLayout(h); v->addWidget(bar); v->addWidget(g);
        m_mixerBox->addWidget(w); m_strips.push_back({id, bar});
        connect(g, &ValueSlider::changed, this, setGain); connect(mute, &QToolButton::clicked, this, setMute);
        connect(gear, &QToolButton::clicked, this, [gear, more] { more(gear->mapToGlobal(QPoint(0, gear->height()))); });
    };
    for (auto &a : m_setup.audio) {
        const QString id = a.id;
        auto set = [this, id](auto f, const QString &merge = {}) { edit([&](LiveSetup &l) { for (auto &x : l.audio) if (x.id == id) f(x); }, merge.isEmpty() ? merge : merge + id); };
        strip(id, a.name, a.gain, a.muted, [set](double db) { set([&](LiveAudio &x) { x.gain = db; }, "gain"); }, [set] { set([](LiveAudio &x) { x.muted = !x.muted; }); }, [this, id, set](QPoint at) {
            LiveAudio a;
            for (auto &x : m_setup.audio) if (x.id == id) a = x;
            QMenu m;
            auto *dev = m.addMenu(tr("Device"));
            const auto list = SoundDevices::list();
            auto entry = [&](const QString &text, const QString &d) { auto *k = dev->addAction(text, this, [set, d] { set([&](LiveAudio &x) { x.device = d; }); }); k->setCheckable(true); k->setChecked(a.device == d); };
            entry(tr("Default"), {}); for (auto &n : a.desktop ? list.outputs : list.microphones) entry(n, n);
            auto *fx = m.addMenu(tr("Sound retouching"));
            for (auto &p : soundPresets()) { auto *k = fx->addAction(effectText(p.name), this, [set, s = p.sound] { set([&](LiveAudio &x) { x.sound = s; }); }); k->setCheckable(true); k->setChecked(a.sound == p.sound); }
            m.addAction(tr("Delay: %1 ms…").arg(a.delay), this, [this, set, a] {
                bool ok; const int d = QInputDialog::getInt(this, tr("Delay"), tr("Delays the sound, when the camera is late (ms):"), a.delay, 0, 2000, 10, &ok);
                if (ok) set([&](LiveAudio &x) { x.delay = d; });
            });
            m.addAction(tr("Rename…"), this, [this, set, a] { bool ok; const QString n = QInputDialog::getText(this, tr("Rename"), tr("Name:"), QLineEdit::Normal, a.name, &ok).trimmed(); if (ok && !n.isEmpty()) set([&](LiveAudio &x) { x.name = n; }); });
            m.addSeparator();
            m.addAction(tr("Remove"), this, [this, id] { edit([&](LiveSetup &l) { std::erase_if(l.audio, [&](auto &x) { return x.id == id; }); }); });
            m.exec(at);
        });
    }
    if (sc) for (auto &s : sc->sources) {
        if (s.kind != SourceKind::Movie && s.kind != SourceKind::Project) continue;
        const QString id = s.id, scene = sc->id;
        auto set = [this, id, scene](auto f, const QString &merge = {}) { edit([&](LiveSetup &l) { if (auto *x = l.source(scene, id)) f(*x); }, merge.isEmpty() ? merge : merge + id); };
        strip(id, s.name, s.gain, s.muted, [set](double db) { set([&](LiveSource &x) { x.gain = db; }, "gain"); }, [set] { set([](LiveSource &x) { x.muted = !x.muted; }); }, [this, id](QPoint at) {
            QMenu m; m.addAction(tr("Play again from the start"), this, [this, id] { m_engine->restart(id); }); m.exec(at);
        });
    }
    m_mixerBox->addStretch();
}

// ---------------------------------------------------------------- sources

void StudioWindow::addSource(LiveSource s)
{
    if (s.id.isEmpty()) s.id = newId();
    if (s.name.isEmpty()) s.name = kindName(s.kind);
    m_source = s.id;
    edit([&](LiveSetup &l) { if (Scene *k = l.scene(m_engine->scene())) k->sources.push_back(s); });
}

void StudioWindow::addFiles(const QStringList &files)
{
    for (auto &f : files) {
        const QString e = QFileInfo(f).suffix().toLower();
        LiveSource s; s.target = f; s.name = QFileInfo(f).completeBaseName();
        if (e == "omc") s.kind = SourceKind::Project;
        else if (QStringList{"png", "jpg", "jpeg", "webp", "bmp", "gif", "svg", "tif", "tiff"}.contains(e)) s.kind = SourceKind::Image;
        else if (looksLikeMedia(f)) s.kind = SourceKind::Movie;
        else continue;
        addSource(s);
    }
}

void StudioWindow::fillAddMenu()
{
    m_add->clear();
    auto choices = [this](SourceKind k, const QString &title, const QList<CaptureChoice> &l) {
        auto *m = m_add->addMenu(theme::icon(kindIcon(k)), title);
        for (auto &c : l) m->addAction(c.label.size() > 70 ? c.label.left(68) + "…" : c.label, this, [this, k, c] {
            LiveSource s; s.kind = k; s.target = c.target; s.name = k == SourceKind::Window ? c.label.section("  ·  ", 0, 0).left(40) : c.label.section(" · ", 0, 0);
            addSource(s);
        });
        if (l.isEmpty()) m->addAction(tr("None found"))->setEnabled(false);
    };
    choices(SourceKind::Screen, tr("Screen"), screenChoices());
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    choices(SourceKind::Window, tr("Window"), windowChoices());
#endif
    choices(SourceKind::Camera, tr("Camera"), cameraChoices());
    m_add->addSeparator();
    m_add->addAction(theme::icon("picture"), tr("Picture or video…"), this, [this] {
        const auto f = QFileDialog::getOpenFileNames(this, tr("Add pictures or videos"), QSettings().value("importDir").toString(), mediaFileFilter());
        if (!f.isEmpty()) { QSettings().setValue("importDir", QFileInfo(f.first()).absolutePath()); addFiles(f); }
    });
    m_add->addAction(theme::icon("title"), tr("Text"), this, [this] { LiveSource s; s.kind = SourceKind::Text; s.target = tr("Live"); s.colour = Qt::white; addSource(s); });
    m_add->addAction(theme::icon("paint3d"), tr("Background colour"), this, [this] { LiveSource s; s.kind = SourceKind::Colour; addSource(s); });
    m_add->addSeparator();
    m_add->addAction(theme::icon("razor"), tr("The montage in progress"), this, [this] { LiveSource s; s.kind = SourceKind::Project; s.name = tr("Montage"); addSource(s); });
}

void StudioWindow::sourceMenu(const QPoint &at)
{
    LiveSource *s = current();
    if (!s) { fillAddMenu(); m_add->exec(at); return; }
    QMenu m;
    m.addAction(tr("Fit in the picture"), this, [this] { change([](LiveSource &x) { x.x = x.y = x.rotation = 0; x.scale = 1; }, {}); });
    m.addAction(tr("Fill the picture"), this, [this] {
        const QSizeF z = m_engine->size(m_source);
        if (z.isEmpty()) return;
        const double a = m_setup.width / z.width(), b = m_setup.height / z.height();
        change([&](LiveSource &x) { x.x = x.y = x.rotation = 0; x.scale = std::max(a, b) / std::min(a, b); }, {});
    });
    auto *corner = m.addMenu(tr("Small, in a corner"));
    const struct { QString n; int x, y; } c[] = {{tr("Top left"), -1, -1}, {tr("Top right"), 1, -1}, {tr("Bottom left"), -1, 1}, {tr("Bottom right"), 1, 1}};
    for (auto &k : c) corner->addAction(k.n, this, [this, k] {
        const QSizeF z = m_engine->size(m_source);
        if (z.isEmpty()) return;
        change([&](LiveSource &x) {
            x.scale = 0.28; x.rotation = 0; x.x = x.y = 0;
            const QRectF r = livePlacement(x, z, {m_setup.width, m_setup.height}).mapRect(liveCrop(x, z));
            const double margin = 0.02 * m_setup.width; // same distance from both edges
            const QPointF to(k.x < 0 ? margin : m_setup.width - margin - r.width(), k.y < 0 ? margin : m_setup.height - margin - r.height());
            x.x = (to.x() - r.left()) / m_setup.width; x.y = (to.y() - r.top()) / m_setup.height;
        }, {});
    });
    m.addAction(tr("Remove the crop"), this, [this] { change([](LiveSource &x) { x.cropLeft = x.cropTop = x.cropRight = x.cropBottom = 0; }, {}); });
    auto *mi = m.addAction(tr("Mirror"), this, [this] { change([](LiveSource &x) { x.mirror = !x.mirror; }, {}); }); mi->setCheckable(true); mi->setChecked(s->mirror);
    m.addSeparator();
    m.addAction(tr("Rename…"), this, [this] {
        LiveSource *x = current(); if (!x) return;
        bool ok; const QString n = QInputDialog::getText(this, tr("Rename"), tr("Name:"), QLineEdit::Normal, x->name, &ok).trimmed();
        if (ok && !n.isEmpty()) change([&](LiveSource &y) { y.name = n; }, {});
    });
    m.addAction(tr("Copy"), this, [this] { if (auto *x = current()) m_copied = *x; });
    if (s->kind != SourceKind::Colour && s->kind != SourceKind::Text) m.addAction(s->kind == SourceKind::Movie || s->kind == SourceKind::Project ? tr("Play again from the start") : tr("Start the capture again"), this, [this] { m_engine->restart(m_source); });
    m.exec(at);
}

// ---------------------------------------------------------------- properties

void StudioWindow::buildProperties()
{
    m_loaders.clear();
    m_built = m_source;
    while (auto *i = m_propsBox->takeAt(0)) { if (i->widget()) { i->widget()->hide(); i->widget()->deleteLater(); } delete i; }
    const LiveSource *s = current();
    if (!s) {
        auto *l = new QLabel(theme::keys(tr("Choose a source to change it.\n\nIn the picture: pull it to move it, its corners to resize it, its sides to crop it. The wheel zooms, Ctrl frees it from the guides.\n\nF1, F2, F3… change scene.")));
        l->setWordWrap(true); l->setStyleSheet(QString("color:%1;padding-top:8px;").arg(theme::dim.name()));
        m_propsBox->addWidget(l); m_propsBox->addStretch();
        return;
    }
    auto group = [this](const QString &title) {
        auto *w = new QWidget; auto *f = new QFormLayout(w);
        f->setContentsMargins(0, 4, 0, 8); f->setVerticalSpacing(5); f->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        auto *l = new QLabel(title); l->setStyleSheet(QString("color:%1;font-weight:600;").arg(theme::accent.name()));
        f->addRow(l); m_propsBox->addWidget(w);
        return f;
    };
    auto slider = [this](QFormLayout *f, const QString &name, double lo, double hi, double def, int dec, const QString &suffix, auto get, auto set) {
        auto *w = new ValueSlider(lo, hi, def, dec, suffix);
        f->addRow(name, w);
        connect(w, &ValueSlider::changed, this, [this, name, set](double v) { change([&](LiveSource &x) { set(x, v); }, name); });
        m_loaders.push_back([w, get](const LiveSource &x) { w->setValue(get(x)); });
    };
    auto check = [this](QFormLayout *f, const QString &name, auto field) {
        auto *w = new QCheckBox(name);
        f->addRow(w);
        connect(w, &QCheckBox::toggled, this, [this, field](bool b) { change([&](LiveSource &x) { field(x) = b; }, {}); });
        m_loaders.push_back([w, field](const LiveSource &x) { LiveSource y = x; w->setChecked(field(y)); });
    };
    auto colour = [this](QFormLayout *f, const QString &name, auto get, auto set) {
        auto *w = new QPushButton;
        f->addRow(name, w);
        connect(w, &QPushButton::clicked, this, [this, get, set, name] {
            const LiveSource *x = current(); if (!x) return;
            const QColor c = QColorDialog::getColor(get(*x), this, name);
            if (c.isValid()) change([&](LiveSource &y) { set(y, c); }, {});
        });
        m_loaders.push_back([w, get](const LiveSource &x) { QPixmap p(48, 14); p.fill(get(x)); w->setIcon(p); w->setIconSize(p.size()); });
    };
    auto *head = new QLabel(QString("<b>%1</b> · %2").arg(s->name.toHtmlEscaped(), kindName(s->kind))); head->setWordWrap(true);
    m_propsBox->addWidget(head);
    auto *err = new QLabel; err->setObjectName("sourceError"); err->setWordWrap(true); err->setStyleSheet("color:#ff8f8f;"); err->hide();
    m_propsBox->addWidget(err);
#define FIELD(x) [](LiveSource &q) -> auto & { return q.x; }
#define PC(x) [](const LiveSource &q) { return q.x * 100; }, [](LiveSource &q, double v) { q.x = v / 100; }
    if (s->kind == SourceKind::Text) {
        auto *f = group(tr("Text"));
        auto *t = new QPlainTextEdit; t->setFixedHeight(84);
        f->addRow(t);
        connect(t, &QPlainTextEdit::textChanged, this, [this, t] { change([&](LiveSource &x) { x.target = t->toPlainText(); }, "text"); });
        m_loaders.push_back([t](const LiveSource &x) { if (t->toPlainText() != x.target) t->setPlainText(x.target); });
        slider(f, tr("Text size"), 2, 50, 10, 1, " %", PC(textSize));
    }
    if (s->kind == SourceKind::Text || s->kind == SourceKind::Colour) colour(group(tr("Colour")), tr("Colour"), [](const LiveSource &q) { return q.colour; }, [](LiveSource &q, QColor c) { q.colour = c; });
    if (s->kind == SourceKind::Screen || s->kind == SourceKind::Window || s->kind == SourceKind::Camera) {
        auto *f = group(tr("Capture"));
        auto *c = new QComboBox; c->setMinimumContentsLength(10); c->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        for (auto &x : s->kind == SourceKind::Screen ? screenChoices() : s->kind == SourceKind::Window ? windowChoices() : cameraChoices()) c->addItem(x.label, x.target);
        if (c->findData(s->target) < 0) c->addItem(s->name, s->target);
        f->addRow(c);
        connect(c, &QComboBox::activated, this, [this, c](int i) { change([&](LiveSource &x) { x.target = c->itemData(i).toString(); }, {}); });
        m_loaders.push_back([c](const LiveSource &x) { c->setCurrentIndex(c->findData(x.target)); });
        if (s->kind == SourceKind::Camera) {
            auto *m = new QComboBox; m->addItem(tr("Best available"), "");
            for (const char *x : {"3840x2160@30", "2560x1440@30", "1920x1080@60", "1920x1080@30", "1280x720@60", "1280x720@30", "640x480@30"}) m->addItem(QString(x).replace('x', " × ").replace('@', " · ") + tr(" fps"), x);
            f->addRow(tr("Format"), m);
            connect(m, &QComboBox::activated, this, [this, m](int i) { change([&](LiveSource &x) { x.mode = m->itemData(i).toString(); }, {}); });
            m_loaders.push_back([m](const LiveSource &x) { m->setCurrentIndex(std::max(0, m->findData(x.mode))); });
        } else check(f, tr("Show the mouse pointer"), FIELD(cursor));
    }
    if (s->kind != SourceKind::Colour && s->kind != SourceKind::Text) {
        auto *f = group(tr("Green screen"));
        check(f, tr("Remove the background"), [](LiveSource &q) -> bool & { return q.key.on; });
        colour(f, tr("Background colour"), [](const LiveSource &q) { return QColor(QRgb(q.key.colour)); }, [](LiveSource &q, QColor c) { q.key.colour = int(c.rgb() & 0xffffff); });
        slider(f, tr("Strength"), 0, 100, 18, 0, " %", PC(key.tolerance));
        slider(f, tr("Soft edge"), 0, 100, 8, 0, " %", PC(key.softness));
        slider(f, tr("Colour cast"), 0, 100, 70, 0, " %", PC(key.spill));
        slider(f, tr("Tighten"), -100, 100, 0, 0, "", PC(key.choke));
        slider(f, tr("Soften"), 0, 100, 0, 0, " %", PC(key.edge));
        slider(f, tr("Clean the background"), 0, 95, 0, 0, " %", PC(key.black));
        f = group(tr("Colours"));
        slider(f, tr("Exposure"), -3, 3, 0, 2, "", [](const LiveSource &q) { return q.grade.exposure; }, [](LiveSource &q, double v) { q.grade.exposure = v; });
        slider(f, tr("Contrast"), -100, 100, 0, 0, "", PC(grade.contrast));
        slider(f, tr("Saturation"), 0, 200, 100, 0, " %", PC(grade.saturation));
        slider(f, tr("Temperature"), -100, 100, 0, 0, "", PC(grade.temperature));
        auto *look = new QComboBox; look->addItem(tr("Style…"), ""); for (auto &k : looks()) look->addItem(effectText(k.name), k.id);
        f->addRow(look);
        connect(look, &QComboBox::activated, this, [this, look](int i) { const QString id = look->itemData(i).toString(); look->setCurrentIndex(0); for (auto &k : looks()) if (id == k.id) change([&](LiveSource &x) { x.grade = k.grade; }, {}); });
    }
    auto *f = group(tr("Position"));
    slider(f, tr("Left / right"), -100, 100, 0, 1, " %", PC(x));
    slider(f, tr("Up / down"), -100, 100, 0, 1, " %", PC(y));
    slider(f, tr("Size"), 1, 400, 100, 1, " %", PC(scale));
    slider(f, tr("Rotation"), -180, 180, 0, 1, " °", [](const LiveSource &q) { return q.rotation; }, [](LiveSource &q, double v) { q.rotation = v; });
    slider(f, tr("Opacity"), 0, 100, 100, 0, " %", PC(opacity));
    check(f, tr("Mirror"), FIELD(mirror));
    f = group(tr("Crop"));
    slider(f, tr("Left"), 0, 95, 0, 1, " %", PC(cropLeft)); slider(f, tr("Right"), 0, 95, 0, 1, " %", PC(cropRight));
    slider(f, tr("Top"), 0, 95, 0, 1, " %", PC(cropTop)); slider(f, tr("Bottom"), 0, 95, 0, 1, " %", PC(cropBottom));
#undef PC
#undef FIELD
    m_propsBox->addStretch();
    loadProperties();
}

void StudioWindow::loadProperties()
{
    const LiveSource *s = current();
    if (!s || m_loading) return;
    const LiveSource copy = *s;
    m_loading = true;
    for (auto &l : m_loaders) l(copy);
    m_loading = false;
}

// ---------------------------------------------------------------- broadcast

static QString clockText(double s) { const int t = int(s); return QString("%1:%2:%3").arg(t / 3600).arg(t / 60 % 60, 2, 10, QChar('0')).arg(t % 60, 2, 10, QChar('0')); }

void StudioWindow::tick()
{
    const LiveLevels l = m_engine->levels();
    for (auto &s : m_strips) { const auto p = l.channels.value(s.id); s.bar->set(p.first, p.second); }
    m_master->set(l.left, l.right);
    static int n = 0;
    if (++n % 5) return;
    const LiveStats s = m_engine->stats();
    const bool live = m_engine->live(), rec = m_engine->recording();
    if (rec && s.record && s.record->state == Sink::State::Failed) { m_engine->endRecord(); return; } // disk full, drive removed…
    m_live->setText(live ? tr("End the live stream") : tr("Go live"));
    m_record->setText(rec ? tr("Stop recording") : tr("Record"));
    const QString on = "background:#d92c3a;border-color:#d92c3a;color:white;font-weight:600;";
    if (m_live->property("on").toBool() != live || m_live->styleSheet().isEmpty()) { m_live->setProperty("on", live); m_live->setStyleSheet(live ? on : "font-weight:600;"); }
    if (m_record->property("on").toBool() != rec || m_record->styleSheet().isEmpty()) { m_record->setProperty("on", rec); m_record->setStyleSheet(rec ? on : "font-weight:600;"); }
    QStringList t;
    for (auto &o : s.live) {
        const QString name = o.name.isEmpty() ? tr("Other") : o.name;
        switch (o.s.state) {
        case Sink::State::Connecting: t << tr("%1: connecting…").arg(name); break;
        case Sink::State::Running: t << QString("<span style='color:#35c77a'>●</span> %1 · %2 · %3 kb/s").arg(name, clockText(o.s.seconds)).arg(int(o.s.kbps)) + (o.s.lost ? " · " + tr("%1 pictures lost").arg(o.s.lost) : QString()); break;
        default: t << QString("<span style='color:#f0454b'>●</span> ") + tr("%1: no answer, trying again (%2)").arg(name, o.s.error.toHtmlEscaped()); break;
        }
    }
    QStringList chosen; for (auto &d : m_setup.destinations) if (d.on) chosen << (d.service.isEmpty() ? tr("Other") : d.service);
    m_liveInfo->setText(live ? t.join("<br>") : chosen.isEmpty() ? tr("Choose where to stream in the settings.") : chosen.join(", "));
    if (rec && s.record) m_recordInfo->setText(QString("%1 · %2 MB").arg(clockText(s.record->seconds)).arg(s.record->bytes / 1000000));
    else if (m_recordInfo->text().isEmpty()) m_recordInfo->setText(QDir::toNativeSeparators(m_setup.folder));
    QString st = QString("%1 × %2 · %3 / %4 %5 · %6 ms · %7").arg(m_setup.width).arg(m_setup.height).arg(s.fps, 0, 'f', 0).arg(m_setup.fps).arg(tr("fps")).arg(s.renderMs, 0, 'f', 1).arg(m_engine->backend());
    if ((live || rec) && s.dropped) st += " · <span style='color:#f2c037'>" + tr("%1 pictures not encoded: choose a graphics card encoder or a smaller size").arg(s.dropped) + "</span>";
    m_status->setText(st);
    if (auto *e = m_props->findChild<QLabel *>("sourceError")) { const QString x = m_engine->error(m_source); e->setVisible(!x.isEmpty()); e->setText(x); }
}

void StudioWindow::toggleLive()
{
    if (m_engine->live()) { m_engine->endLive(); return; }
    std::vector<LiveEngine::Target> t;
    for (auto &d : m_setup.destinations) {
        if (!d.on) continue;
        const QString key = KeyStore::load(d.service).trimmed();
        if (d.url.isEmpty() || (key.isEmpty() && !d.service.isEmpty())) { QMessageBox::information(this, tr("Go live"), tr("The address or the key of %1 is missing.").arg(d.service.isEmpty() ? tr("Other") : d.service)); showSettings(); return; }
        QString url = d.url.trimmed();
        if (!key.isEmpty()) url += url.startsWith("srt") ? (url.contains('?') ? "&" : "?") + QString("streamid=") + key : (url.endsWith('/') ? "" : "/") + key;
        t.push_back({d.service, url});
    }
    if (t.empty()) { showSettings(); return; }
    QString e;
    if (!m_engine->goLive(t, &e) && !e.isEmpty()) QMessageBox::warning(this, tr("Go live"), e);
}

void StudioWindow::toggleRecord()
{
    if (m_engine->recording()) { m_engine->endRecord(); return; }
    QDir().mkpath(m_setup.folder);
    const QString f = m_setup.folder + "/" + QDateTime::currentDateTime().toString("yyyy-MM-dd HH-mm-ss") + "." + m_setup.container;
    QString e;
    if (!QFileInfo(m_setup.folder).isWritable()) e = tr("Cannot write in this folder: %1").arg(QDir::toNativeSeparators(m_setup.folder));
    if (!e.isEmpty() || !m_engine->record(f, &e)) QMessageBox::warning(this, tr("Recording"), e);
}

void StudioWindow::showSettings()
{
    QDialog d(this);
    d.setWindowTitle(tr("Settings of the studio"));
    d.setMinimumWidth(620);
    auto *v = new QVBoxLayout(&d);
    const bool busy = m_engine->live() || m_engine->recording();
    if (busy) { auto *l = new QLabel(tr("Size and quality can be changed once the broadcast and the recording are stopped.")); l->setWordWrap(true); l->setStyleSheet("color:#f2c037;"); v->addWidget(l); }

    auto *g = new QGroupBox(tr("Where to stream (several at once if your connection allows it)"));
    auto *gr = new QGridLayout(g);
    struct Row { QCheckBox *on; QLineEdit *url, *key; };
    std::vector<Row> rows;
    for (size_t i = 0; i < m_setup.destinations.size(); ++i) {
        const auto &x = m_setup.destinations[i];
        Row r{new QCheckBox(x.service.isEmpty() ? tr("Other") : x.service), new QLineEdit(x.url), new QLineEdit(KeyStore::load(x.service))};
        r.on->setChecked(x.on);
        r.url->setPlaceholderText(x.service.isEmpty() ? "rtmp://…  srt://…" : tr("Address given with the key"));
        r.key->setEchoMode(QLineEdit::Password); r.key->setPlaceholderText(tr("Stream key"));
        r.on->setEnabled(!m_engine->live());
        gr->addWidget(r.on, int(i), 0); gr->addWidget(r.url, int(i), 1); gr->addWidget(r.key, int(i), 2);
        connect(r.key, &QLineEdit::textEdited, r.on, [r](const QString &t) { if (!t.isEmpty() && r.on->isEnabled()) r.on->setChecked(true); });
        rows.push_back(r);
    }
    auto *hint = new QLabel(tr("The key is found on the page of the service. Never show it: whoever has it can stream in your place. It stays on this computer."));
    hint->setWordWrap(true); hint->setStyleSheet(QString("color:%1;").arg(theme::dim.name()));
    gr->addWidget(hint, int(rows.size()), 0, 1, 3);
    v->addWidget(g);

    g = new QGroupBox(tr("Picture and sound"));
    auto *f = new QFormLayout(g);
    auto *size = new QComboBox;
    for (auto [w, h] : std::initializer_list<std::pair<int, int>>{{1280, 720}, {1920, 1080}, {2560, 1440}, {3840, 2160}, {1080, 1920}, {720, 1280}}) size->addItem(QString("%1 × %2").arg(w).arg(h) + (h > w ? "  (" + tr("vertical") + ")" : ""), QSize(w, h));
    if (size->findData(QSize(m_setup.width, m_setup.height)) < 0) size->addItem(QString("%1 × %2").arg(m_setup.width).arg(m_setup.height), QSize(m_setup.width, m_setup.height));
    size->setCurrentIndex(size->findData(QSize(m_setup.width, m_setup.height)));
    auto *fps = new QComboBox; for (int x : {24, 25, 30, 50, 60, 120}) fps->addItem(QString::number(x), x); fps->setCurrentIndex(std::max(0, fps->findData(m_setup.fps)));
    auto *enc = new QComboBox; enc->addItem(m_setup.encoder, m_setup.encoder);
    auto *rate = new QSpinBox; rate->setRange(500, 100000); rate->setSingleStep(500); rate->setSuffix(" kb/s"); rate->setValue(m_setup.videoKbps);
    auto *sound = new QComboBox; for (int x : {96, 128, 160, 192, 256, 320}) sound->addItem(QString("AAC %1 kb/s").arg(x), x); sound->setCurrentIndex(std::max(0, sound->findData(m_setup.audioKbps)));
    f->addRow(tr("Size"), size); f->addRow(tr("Pictures per second"), fps); f->addRow(tr("Encoder"), enc); f->addRow(tr("Picture rate"), rate);
    auto *advice = new QLabel; advice->setWordWrap(true); advice->setStyleSheet(QString("color:%1;").arg(theme::dim.name()));
    f->addRow(advice); f->addRow(tr("Sound"), sound);
    auto advise = [&rows, rate, advice, this] {
        int most = 100000; QString who;
        for (size_t i = 0; i < rows.size(); ++i) if (rows[i].on->isChecked()) for (auto &s : services()) if (m_setup.destinations[i].service == s.name && s.maxKbps < most) { most = s.maxKbps; who = s.name; }
        const int count = int(std::count_if(rows.begin(), rows.end(), [](auto &r) { return r.on->isChecked(); }));
        QString t = tr("Your connection must be able to send about %1 Mb/s.").arg(rate->value() * 1.3 * std::max(1, count) / 1000, 0, 'f', 0);
        if (rate->value() > most && !who.isEmpty()) t = "<span style='color:#f2c037'>" + tr("%1 recommends %2 kb/s at most.").arg(who).arg(most) + "</span> " + t;
        advice->setText(t);
    };
    advise();
    connect(rate, &QSpinBox::valueChanged, &d, advise); for (auto &r : rows) connect(r.on, &QCheckBox::toggled, &d, advise);
    for (QWidget *x : std::initializer_list<QWidget *>{size, fps, enc, rate, sound}) x->setEnabled(!busy);
    v->addWidget(g);
    QPointer<QComboBox> pe(enc);
    QThreadPool::globalInstance()->start([pe, now = m_setup.encoder] {
        const auto l = availableEncoders();
        QMetaObject::invokeMethod(qApp, [pe, l, now] {
            if (!pe) return;
            pe->clear();
            for (auto &e : l) if (!masterCodec(e.id) && !sequenceCodec(e.id)) pe->addItem(e.label, e.id);
            pe->setCurrentIndex(std::max(0, pe->findData(now)));
        });
    });

    g = new QGroupBox(tr("Recording"));
    f = new QFormLayout(g);
    auto *folder = new QLineEdit(QDir::toNativeSeparators(m_setup.folder)); auto *browse = new QPushButton("…");
    auto *fr = new QHBoxLayout; fr->addWidget(folder, 1); fr->addWidget(browse);
    connect(browse, &QPushButton::clicked, &d, [&] { const QString x = QFileDialog::getExistingDirectory(&d, tr("Folder of the recordings"), folder->text()); if (!x.isEmpty()) folder->setText(QDir::toNativeSeparators(x)); });
    auto *container = new QComboBox; container->addItem("MKV", "mkv"); container->addItem("MP4", "mp4"); container->setCurrentIndex(container->findData(m_setup.container));
    auto *lossless = new QCheckBox(tr("Lossless sound (FLAC 24 bit) in the recording")); lossless->setChecked(m_setup.losslessSound);
    f->addRow(tr("Folder"), fr); f->addRow(tr("File"), container); f->addRow(lossless);
    for (QWidget *x : std::initializer_list<QWidget *>{folder, browse, container, lossless}) x->setEnabled(!busy);
    v->addWidget(g);
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(bb, &QDialogButtonBox::accepted, &d, &QDialog::accept); connect(bb, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    v->addWidget(bb);
    if (d.exec() != QDialog::Accepted) return;
    bool kept = true;
    for (size_t i = 0; i < rows.size(); ++i) if (const QString s = m_setup.destinations[i].service; rows[i].key->text().trimmed() != KeyStore::load(s)) kept = KeyStore::save(s, rows[i].key->text().trimmed()) && kept;
    if (!kept) QMessageBox::warning(this, tr("Settings of the studio"), tr("The stream key could not be saved."));
    edit([&](LiveSetup &l) {
        for (size_t i = 0; i < rows.size(); ++i) { l.destinations[i].on = rows[i].on->isChecked(); l.destinations[i].url = rows[i].url->text().trimmed(); }
        const QSize z = size->currentData().toSize();
        l.width = z.width(); l.height = z.height(); l.fps = fps->currentData().toInt(); if (enc->currentIndex() >= 0) l.encoder = enc->currentData().toString();
        l.videoKbps = rate->value(); l.audioKbps = sound->currentData().toInt();
        l.folder = QDir::fromNativeSeparators(folder->text()); l.container = container->currentData().toString(); l.losslessSound = lossless->isChecked();
    });
    m_recordInfo->clear();
}

} // namespace omc
