// SPDX-License-Identifier: GPL-3.0-or-later
#include "EffectsPanel.h"
#include "Theme.h"
#include "core/Edit.h"
#include "render/Layout.h"
#include "render/ParticleRenderer.h"
#include <QEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QMimeData>
#include <QPainter>
#include <QVBoxLayout>

namespace omc {
namespace {

constexpr QSize kTile{112, 63};

class EffectList : public QListWidget {
public:
    using QListWidget::QListWidget;
protected:
    QStringList mimeTypes() const override { return {kEffectMime}; }
    QMimeData *mimeData(const QList<QListWidgetItem *> &i) const override
    {
        if (i.isEmpty()) return nullptr;
        auto *m = new QMimeData;
        m->setData(kEffectMime, i.first()->data(Qt::UserRole).toString().toUtf8());
        return m;
    }
};

QImage scene(bool second)
{
    QImage i(kTile * 2, QImage::Format_RGBA8888_Premultiplied);
    QPainter p(&i);
    p.setRenderHint(QPainter::Antialiasing);
    QLinearGradient g(0, 0, i.width(), i.height());
    g.setColorAt(0, second ? QColor(0x00, 0xb8, 0xe6) : QColor(0xff, 0x9a, 0x1f)); g.setColorAt(1, second ? QColor(0x3a, 0x1f, 0x86) : QColor(0xd8, 0x2a, 0x6e));
    p.fillRect(i.rect(), g);
    p.setPen(Qt::NoPen); p.setBrush(QColor(255, 255, 255, 60));
    if (second) p.drawEllipse(QPointF(i.width() * .5, i.height() * .5), 44, 44); else p.drawPolygon(QPolygonF{{i.width() * .5, 18}, {i.width() * .5 + 52, 106}, {i.width() * .5 - 52, 106}});
    p.setPen(Qt::white);
    QFont f; f.setPixelSize(64); f.setBold(true); p.setFont(f);
    p.drawText(i.rect(), Qt::AlignCenter, second ? "2" : "1");
    return i;
}

QPixmap transitionTile(const QImage &a, const QImage &b, const TransitionDef &d, double progress)
{
    static const auto cpu = Compositor::createCpu();
    std::vector<Item> l(1);
    const QTransform t = QTransform::fromScale(double(kTile.width()) / a.width(), double(kTile.height()) / a.height());
    l[0].a.image = a; l[0].b.image = b; l[0].a.toOutput = l[0].b.toOutput = t;
    l[0].transition = d.shader; l[0].dx = float(d.dx); l[0].dy = float(d.dy); l[0].progress = float(progress);
    return QPixmap::fromImage(cpu->compose(kTile, l));
}

// Seen a little closer than on a real screen, or nothing would show at this size.
QPixmap particleTile(const ParticlePreset &d, double seconds)
{
    static Project p = [] { Project q = Project::createDefault(); q.width = kTile.width() * 2; q.height = kTile.height() * 2; q.fps = {30, 1}; return q; }();
    Clip c; c.kind = ClipKind::Particles; c.length = 10000; c.x = d.x; c.y = d.y;
    Particles k = d.p; k.size *= 1.7; k.rate *= .7;
    if (QLatin1String(d.id) == QLatin1String("burst")) k.every = 4;
    c.particles.set(k);
    QImage im(kTile * 2, QImage::Format_RGBA8888_Premultiplied);
    { QPainter q(&im); QLinearGradient g(0, 0, 0, im.height()); g.setColorAt(0, QColor(0x16, 0x1c, 0x38)); g.setColorAt(1, QColor(0x4a, 0x35, 0x52)); q.fillRect(im.rect(), g); }
    static const auto cpu = Compositor::createCpu();
    std::vector<Item> l(2);
    l[0].a.image = im; l[1].a.image = renderParticles(p, c, int64_t(seconds * 30), kTile * 2, false);
    l[1].a.params.assign(kParams, 0.f);
    QPixmap px = QPixmap::fromImage(cpu->compose(kTile * 2, l)); px.setDevicePixelRatio(2);
    return px;
}

} // namespace

QListWidget *EffectsPanel::makeList(const QString &title)
{
    auto *page = new QWidget;
    auto *v = new QVBoxLayout(page);
    v->setContentsMargins(6, 6, 6, 0); v->setSpacing(6);
    auto *search = new QLineEdit;
    search->setPlaceholderText(tr("Search…")); search->setClearButtonEnabled(true);
    auto *l = new EffectList;
    l->setViewMode(QListView::IconMode); l->setIconSize(kTile); l->setGridSize({126, 108});
    l->setResizeMode(QListView::Adjust); l->setMovement(QListView::Static); l->setDragEnabled(true); l->setDragDropMode(QAbstractItemView::DragOnly);
    l->setWordWrap(true); l->setMouseTracking(true); l->setTextElideMode(Qt::ElideRight);
    v->addWidget(search); v->addWidget(l, 1);
    addTab(page, title);
    connect(search, &QLineEdit::textChanged, l, [l](const QString &t) {
        for (int i = 0; i < l->count(); ++i) l->item(i)->setHidden(!(l->item(i)->text() + ' ' + l->item(i)->data(Qt::UserRole + 1).toString()).contains(t, Qt::CaseInsensitive));
    });
    connect(l, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *i) { emit applyRequested(i->data(Qt::UserRole).toString()); });
    return l;
}

EffectsPanel::EffectsPanel(QWidget *parent) : QTabWidget(parent), m_a(scene(false)), m_b(scene(true)), m_picture(scene(false))
{
    setDocumentMode(true);
    setMinimumWidth(170);
    m_transitions = makeList(tr("Transitions"));
    m_looks = makeList(tr("Colours"));
    m_sounds = makeList(tr("Sounds"));
    m_fx = makeList(tr("Effects"));
    m_particles = makeList(tr("Particles"));
    setStyleSheet("QTabBar::tab{padding:7px 6px;}");
    for (auto &d : fxPresets()) { auto *i = new QListWidgetItem(effectText(d.name), m_fx); i->setData(Qt::UserRole, QString("fx:") + d.id); i->setToolTip(tr("Drag onto a clip, or onto an empty place to make a layer over the whole film")); }
    for (auto &d : particlePresets()) { auto *i = new QListWidgetItem(particleTile(d, 2.2), effectText(d.name), m_particles); i->setData(Qt::UserRole, QString("particles:") + d.id); i->setToolTip(tr("Drag onto the timeline, or double-click to put it at the playhead")); }
    for (auto &d : transitionDefs()) {
        auto *i = new QListWidgetItem(transitionTile(m_a, m_b, d, 0.45), effectText(d.name), m_transitions);
        i->setData(Qt::UserRole, QString("transition:") + d.id); i->setData(Qt::UserRole + 1, effectText(d.group));
        i->setToolTip(QString("%1\n%2").arg(effectText(d.name), effectText(d.group)) + "\n" + tr("Drag onto a cut, or double-click"));
    }
    for (auto &d : looks()) { auto *i = new QListWidgetItem(effectText(d.name), m_looks); i->setData(Qt::UserRole, QString("look:") + d.id); i->setToolTip(tr("Drag onto a clip, or double-click")); }
    for (auto &d : soundPresets()) {
        auto *i = new QListWidgetItem(effectText(d.name), m_sounds);
        i->setData(Qt::UserRole, QString("sound:") + d.id); i->setToolTip(tr("Drag onto a clip, or double-click"));
        QPixmap px(kTile * 2); px.setDevicePixelRatio(2); px.fill(theme::raised); // small equaliser picture
        QPainter p(&px); p.setRenderHint(QPainter::Antialiasing);
        QPolygonF line;
        for (int k = 0; k < 5; ++k) line << QPointF(12 + k * 22, 32 - d.sound.eq[size_t(k)] * 2.4);
        if (d.sound.lowCut > 0) line[0].setY(56);
        if (d.sound.highCut > 0) { line[4].setY(56); if (d.sound.highCut < 4000) line[3].setY(48); }
        p.setPen(QPen(theme::line, 1)); p.drawLine(6, 32, 106, 32);
        for (int k = 0; k < int(d.sound.reverb * 6); ++k) { p.setPen(QPen(QColor(0, 212, 245, 130 - k * 20), 1.5)); p.drawArc(QRectF(70 - k * 6, 20 - k * 5, 24 + k * 12, 24 + k * 10), -60 * 16, 120 * 16); }
        p.setPen(QPen(QColor(0x5f, 0xf0, 0xd8), 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)); p.drawPolyline(line);
        p.setBrush(theme::accent); p.setPen(Qt::NoPen); for (auto &q : line) p.drawEllipse(q, 3, 3);
        p.end();
        i->setIcon(QIcon(px));
    }
    drawLooks();
    connect(this, &QTabWidget::currentChanged, this, [this](int i) { if (i == 1 || i == 3) m_redraw.start(); });
    connect(m_transitions, &QListWidget::itemEntered, this, [this](QListWidgetItem *i) {
        if (m_hover && m_hover != i) if (auto *d = findTransition(m_hover->data(Qt::UserRole).toString().mid(11))) m_hover->setIcon(transitionTile(m_a, m_b, *d, 0.45));
        m_hover = i; m_phase = 0; m_timer.start(33);
    });
    connect(m_particles, &QListWidget::itemEntered, this, [this](QListWidgetItem *i) { m_dots = i; m_dotsTime = QLatin1String("particles:burst") == i->data(Qt::UserRole).toString() ? 0 : 2.2; m_dotsTimer.start(40); });
    connect(&m_dotsTimer, &QTimer::timeout, this, [this] {
        const int n = m_dots ? m_particles->row(m_dots) : -1;
        const bool on = n >= 0 && m_particles->viewport()->underMouse();
        if (on) m_dotsTime += .04; else m_dotsTimer.stop();
        if (n >= 0) m_dots->setIcon(particleTile(particlePresets()[size_t(n)], on ? m_dotsTime : 2.2));
        if (!on) m_dots = nullptr;
    });
    connect(&m_timer, &QTimer::timeout, this, &EffectsPanel::animate);
    m_redraw.setSingleShot(true); m_redraw.setInterval(350);
    connect(&m_redraw, &QTimer::timeout, this, &EffectsPanel::drawLooks);
}

void EffectsPanel::animate()
{
    if (!m_hover || !m_transitions->viewport()->underMouse()) {
        m_timer.stop();
        if (m_hover) if (auto *d = findTransition(m_hover->data(Qt::UserRole).toString().mid(11))) m_hover->setIcon(transitionTile(m_a, m_b, *d, 0.45));
        m_hover = nullptr;
        return;
    }
    m_phase += 0.028;
    if (m_phase > 1.35) m_phase = -0.2; // short rest on both pictures
    if (auto *d = findTransition(m_hover->data(Qt::UserRole).toString().mid(11))) m_hover->setIcon(transitionTile(m_a, m_b, *d, std::clamp(m_phase, 0.0, 1.0)));
}

void EffectsPanel::setPicture(const QImage &i)
{
    if (i.isNull()) return;
    m_picture = i;
    if ((currentIndex() != 1 && currentIndex() != 3) || !isVisible()) return;
    if (!m_redraw.isActive()) m_redraw.start();
}

void EffectsPanel::drawLooks()
{
    static const auto cpu = Compositor::createCpu();
    const QImage small = m_picture.scaled(kTile * 2, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    for (int n = 0; n < m_looks->count(); ++n) {
        Clip c; c.grade = looks()[size_t(n)].grade;
        std::vector<Item> l(1);
        l[0].a.image = small; l[0].a.params = effectParams(c, small.size(), 0, 0);
        l[0].a.toOutput = QTransform::fromTranslate((kTile.width() * 2 - small.width()) / 2.0, (kTile.height() * 2 - small.height()) / 2.0);
        QPixmap px = QPixmap::fromImage(cpu->compose(kTile * 2, l)); px.setDevicePixelRatio(2);
        m_looks->item(n)->setIcon(QIcon(px));
    }
    for (int n = 0; n < m_fx->count(); ++n) {
        Clip c; c.fx = fxPresets()[size_t(n)].fx;
        std::vector<Item> l(1);
        l[0].a.image = small; l[0].a.fx = c.fx; l[0].a.params = effectParams(c, small.size(), 6, 0);
        addSoft(l[0].a);
        l[0].a.toOutput = QTransform::fromTranslate((kTile.width() * 2 - small.width()) / 2.0, (kTile.height() * 2 - small.height()) / 2.0);
        QPixmap px = QPixmap::fromImage(cpu->compose(kTile * 2, l)); px.setDevicePixelRatio(2);
        m_fx->item(n)->setIcon(QIcon(px));
    }
}

} // namespace omc
