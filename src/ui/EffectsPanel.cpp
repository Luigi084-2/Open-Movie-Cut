// SPDX-License-Identifier: GPL-3.0-or-later
#include "EffectsPanel.h"
#include "Theme.h"
#include "core/Edit.h"
#include "render/FrameRenderer.h"
#include "render/Layout.h"
#include "render/ParticleRenderer.h"
#include <QButtonGroup>
#include <QEvent>
#include <QGridLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QMimeData>
#include <QPainter>
#include <QPushButton>
#include <QStackedWidget>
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

// A text or a shape in a film of its own, larger than life.
QPixmap drawnTile(const char *text, const char *shape, double seconds)
{
    static FrameRenderer draw(Compositor::createCpu());
    Project p = Project::createDefault();
    p.width = kTile.width() * 2; p.height = kTile.height() * 2; p.fps = {30, 1};
    const QString back = edit::addShape(p, "back", 0, 78, 0);
    p.findClip(back)->shape.edit([](Shape &s) { s.colour = QColor(0x20, 0x24, 0x42); s.colour2 = QColor(0x4a, 0x35, 0x52); });
    if (text) {
        Clip &c = *p.findClip(edit::addTitle(p, EffectsPanel::tr("Text"), 0, 78, 1));
        applyText(c, text);
        c.x = c.y = 0; c.textSize = std::min(.36, c.textSize * 3.6);
    } else {
        Clip &c = *p.findClip(edit::addShape(p, shape, 0, 78, 1));
        c.y = 0;
        if (c.shape->w < 2) c.shape.edit([&](Shape &s) { const double k = std::min(1.35 / s.w, .74 / s.h); s.w *= k; s.h *= k; s.stroke *= std::min(k, 1.8) * 1.5; });
    }
    QPixmap px = QPixmap::fromImage(draw.render(p, int64_t(seconds * 30) % 78, kTile * 2)); px.setDevicePixelRatio(2);
    return px;
}

} // namespace

int EffectsPanel::currentIndex() const { return m_pages->currentIndex(); }
void EffectsPanel::setCurrentIndex(int i) { m_buttons[i]->setChecked(true); m_pages->setCurrentIndex(i); }

void EffectsPanel::moving(QListWidget *l, double rest, std::function<QPixmap(int, double)> tile)
{
    auto *timer = new QTimer(l);
    auto now = std::make_shared<std::pair<QListWidgetItem *, double>>(nullptr, 0.0);
    connect(l, &QListWidget::itemEntered, timer, [=](QListWidgetItem *i) {
        if (now->first && now->first != i) now->first->setIcon(tile(l->row(now->first), rest));
        *now = {i, i->data(Qt::UserRole + 2).toDouble()}; timer->start(40);
    });
    connect(timer, &QTimer::timeout, l, [=] {
        const bool on = now->first && l->viewport()->underMouse();
        if (on) now->second += .04; else timer->stop();
        if (now->first) now->first->setIcon(tile(l->row(now->first), on ? now->second : rest));
        if (!on) now->first = nullptr;
    });
}

QListWidget *EffectsPanel::makeList(int n, const QString &title)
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
    m_pages->addWidget(page);
    auto *b = m_buttons[n] = new QPushButton(title);
    b->setCheckable(true); b->setAutoExclusive(true); b->setFocusPolicy(Qt::NoFocus);
    connect(b, &QPushButton::clicked, this, [this, n] { setCurrentIndex(n); });
    connect(search, &QLineEdit::textChanged, l, [l](const QString &t) {
        for (int i = 0; i < l->count(); ++i) l->item(i)->setHidden(!(l->item(i)->text() + ' ' + l->item(i)->data(Qt::UserRole + 1).toString()).contains(t, Qt::CaseInsensitive));
    });
    connect(l, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *i) { emit applyRequested(i->data(Qt::UserRole).toString()); });
    return l;
}

EffectsPanel::EffectsPanel(QWidget *parent) : QWidget(parent), m_a(scene(false)), m_b(scene(true)), m_picture(scene(false))
{
    setMinimumWidth(170);
    m_pages = new QStackedWidget;
    m_transitions = makeList(Transitions, tr("Transitions"));
    m_looks = makeList(Looks, tr("Colours"));
    m_sounds = makeList(Sounds, tr("Sounds"));
    m_fx = makeList(Effects, tr("Effects"));
    m_particles = makeList(Particles, tr("Particles"));
    m_texts = makeList(Texts, tr("Texts"));
    m_shapes = makeList(Shapes, tr("Shapes"));
    auto *bar = new QWidget; // seven kinds do not fit in tabs
    bar->setStyleSheet(QString("QPushButton{padding:5px 2px;border:0;border-radius:5px;background:transparent;color:%1;} QPushButton:hover{color:%2;} QPushButton:checked{background:%3;color:%4;font-weight:600;}").arg(theme::dim.name(), theme::text.name(), theme::raised.name(), theme::accent.name()));
    auto *g = new QGridLayout(bar); g->setContentsMargins(6, 6, 6, 0); g->setSpacing(2);
    int at = 0;
    for (int n : {Transitions, Effects, Texts, Shapes, Particles, Looks, Sounds}) { g->addWidget(m_buttons[n], at / 4, at % 4); ++at; }
    auto *box = new QVBoxLayout(this); box->setContentsMargins(0, 0, 0, 0); box->setSpacing(0);
    box->addWidget(bar); box->addWidget(m_pages, 1);
    m_buttons[0]->setChecked(true);
    const QString own = tr("Drag onto the timeline, or double-click to put it at the playhead");
    for (auto &d : textPresets()) { auto *i = new QListWidgetItem(drawnTile(d.id, nullptr, 1.4), styleText(d.name), m_texts); i->setData(Qt::UserRole, QString("text:") + d.id); i->setToolTip(own + "\n" + tr("On a title: gives it this style")); }
    for (auto &d : shapePresets()) { auto *i = new QListWidgetItem(drawnTile(nullptr, d.id, QLatin1String(d.id) == QLatin1String("radar") ? .45 : 1.4), styleText(d.name), m_shapes); i->setData(Qt::UserRole, QString("shape:") + d.id); i->setToolTip(own); }
    moving(m_texts, 1.4, [](int n, double t) { return drawnTile(textPresets()[size_t(n)].id, nullptr, t); });
    moving(m_shapes, 1.4, [](int n, double t) { return drawnTile(nullptr, shapePresets()[size_t(n)].id, t); });
    for (auto &d : fxPresets()) { auto *i = new QListWidgetItem(effectText(d.name), m_fx); i->setData(Qt::UserRole, QString("fx:") + d.id); i->setToolTip(tr("Drag onto a clip, or onto an empty place to make a layer over the whole film")); }
    for (auto &d : particlePresets()) { auto *i = new QListWidgetItem(particleTile(d, 2.2), effectText(d.name), m_particles); i->setData(Qt::UserRole, QString("particles:") + d.id); i->setData(Qt::UserRole + 2, QLatin1String(d.id) == QLatin1String("burst") ? 0 : 2.2); i->setToolTip(own); }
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
    connect(m_pages, &QStackedWidget::currentChanged, this, [this](int i) { if (i == 1 || i == 3) m_redraw.start(); });
    connect(m_transitions, &QListWidget::itemEntered, this, [this](QListWidgetItem *i) {
        if (m_hover && m_hover != i) if (auto *d = findTransition(m_hover->data(Qt::UserRole).toString().mid(11))) m_hover->setIcon(transitionTile(m_a, m_b, *d, 0.45));
        m_hover = i; m_phase = 0; m_timer.start(33);
    });
    moving(m_particles, 2.2, [](int n, double t) { return particleTile(particlePresets()[size_t(n)], t); });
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
