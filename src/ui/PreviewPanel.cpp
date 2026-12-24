// SPDX-License-Identifier: GPL-3.0-or-later
#include "PreviewPanel.h"
#include "core/Curves.h"
#include "Theme.h"
#include "render/Drawing.h"
#include "render/Layout.h"
#include "media/Mesh.h"
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSettings>
#include <QToolButton>
#include <cmath>

namespace omc {

PreviewCanvas::PreviewCanvas(Document *d, QWidget *parent) : QWidget(parent), m_doc(d)
{
    setMinimumSize(240, 135);
    setFocusPolicy(Qt::ClickFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMouseTracking(true);
    // Tools of the 3D objects, over the picture.
    m_tools = new QWidget(this);
    m_tools->setObjectName("tools3d");
    m_tools->setAttribute(Qt::WA_StyledBackground);
    m_tools->setStyleSheet(QString("#tools3d{background:%1;border:1px solid %2;border-radius:8px;}").arg(theme::panel.name(), theme::line.name()));
    auto *h = new QHBoxLayout(m_tools);
    h->setContentsMargins(4, 4, 4, 4); h->setSpacing(2);
    const struct { const char *icon; QString tip; } t[] = {
        {"move3d", tr("Move the object: pull an arrow, or the object itself. Wheel: size")},
        {"rotate3d", tr("Turn the object: pull a ring, or anywhere to turn freely")},
        {"path3d", tr("Path: click to add points, pull them (Shift: height), right-click to remove one")},
        {"paint3d", tr("Paint: click a part of the object")},
        {"camera3d", tr("Camera: drag to turn around, right button to move aside, wheel to move closer")}};
    for (int i = 0; i < 5; ++i) {
        auto *b = m_toolButtons[i] = new QToolButton;
        b->setIcon(theme::icon(t[i].icon)); b->setIconSize({20, 20}); b->setToolTip(t[i].tip); b->setCheckable(true); b->setAutoExclusive(true); b->setFocusPolicy(Qt::NoFocus);
        h->addWidget(b);
        connect(b, &QToolButton::clicked, this, [this, i] { setTool(Tool3D(i)); });
    }
    m_toolButtons[0]->setChecked(true);
    m_tools->hide();
    connect(d, &Document::changed, this, [this] { placeTools(); update(); });
}

void PreviewCanvas::placeTools()
{
    m_tools->setVisible(object() && !m_asking);
    m_tools->adjustSize();
    const QPointF p = target().topLeft();
    m_tools->move(int(p.x()) + 10, int(p.y()) + 10);
}

void PreviewCanvas::setTool(Tool3D t)
{
    m_toolButtons[int(t)]->setChecked(true);
    if (m_handles.tool == t) return;
    m_handles.tool = t;
    emit toolChanged(t);
    update();
}

HandleContext PreviewCanvas::context(const Clip &c) const
{
    const auto &p = m_doc->project();
    const QSize s(p.width, p.height);
    HandleContext x{View3D::make(p, c, s, double(m_frame), std::min(m_actor, c.object->actors() - 1)), target(), double(c.in + m_frame - c.start), c.in, c.in + c.length - 1};
    x.view.toFrame = x.view.toFrame * QTransform::fromScale(x.target.width() / s.width(), x.target.height() / s.height()) * QTransform::fromTranslate(x.target.left(), x.target.top());
    return x;
}

void PreviewCanvas::setActor(int n) { if (n != m_actor) { m_actor = n; update(); } }

int PreviewCanvas::actorAt(const Clip &c, QPointF at, Touch *hit) const
{
    const auto &p = m_doc->project();
    const QRectF r = target();
    const QSize s(p.width, p.height);
    const Touch t = touch(p, c, sceneMeshes(p, c, double(m_frame)), s, QTransform::fromScale(r.width() / s.width(), r.height() / s.height()) * QTransform::fromTranslate(r.left(), r.top()), double(m_frame), at);
    if (hit) *hit = t;
    return t ? t.actor : -1;
}

QRectF PreviewCanvas::target() const
{
    const auto &p = m_doc->project();
    const QSizeF s = QSizeF(p.width, p.height).scaled(QSizeF(size()) - QSizeF(16, 16), Qt::KeepAspectRatio);
    return {QPointF((width() - s.width()) / 2, (height() - s.height()) / 2), s};
}

const Clip *PreviewCanvas::active() const
{
    int t = -1;
    const Clip *c = m_doc->project().findClip(m_clip, &t);
    if (!c || !m_doc->project().tracks[size_t(t)].video || m_doc->project().tracks[size_t(t)].locked) return nullptr;
    return m_frame >= c->start && m_frame < c->end() ? c : nullptr;
}

QTransform PreviewCanvas::sourceToView(const Clip &c) const
{
    const auto &p = m_doc->project();
    const QRectF r = target();
    QTransform view; view.translate(r.left(), r.top()); view.scale(r.width() / p.width, r.height() / p.height);
    return placement(p, c, sourceSize(p, c), {p.width, p.height}, m_frame) * view;
}

QPointF PreviewCanvas::gripAt(const Clip &c, const Mask &m, Grip g) const
{
    if (c.shape) {
        const QTransform t = shapeToView(c);
        if (g == Grip::Width) return t.map(QPointF(1, 0));
        if (g == Grip::Height) return t.map(QPointF(0, 1));
        const QPointF centre = t.map(QPointF());
        if (g != Grip::Turn) return centre;
        QPointF up = t.map(QPointF(0, -1)) - centre;
        const double l = std::hypot(up.x(), up.y());
        return centre + up / std::max(1e-6, l) * (l + 26);
    }
    const QSizeF s = sourceSize(m_doc->project(), c);
    const QTransform t = sourceToView(c);
    QTransform box; box.translate(m.x * s.width(), m.y * s.height()); box.rotate(m.rotation);
    const double w = m.w * s.width() / 2, h = m.h * s.height() / 2;
    const QPointF centre = t.map(box.map(QPointF()));
    if (g == Grip::Width) return t.map(box.map(QPointF(w, 0)));
    if (g == Grip::Height) return t.map(box.map(QPointF(0, h)));
    if (g != Grip::Turn) return centre;
    const QPointF top = t.map(box.map(QPointF(0, -h))), d = top - centre;
    return top + d / std::max(1.0, std::hypot(d.x(), d.y())) * 26; // always at the same distance on the screen
}

QTransform PreviewCanvas::shapeToView(const Clip &k) const
{
    const auto &p = m_doc->project();
    const QRectF r = target();
    const Clip c = clipAt(k, double(m_frame));
    const double H = p.height * shapeScale(c, {p.width, p.height}) / 2;
    QTransform view; view.translate(r.left(), r.top()); view.scale(r.width() / p.width, r.height() / p.height);
    return QTransform::fromScale(c.shape->w * H, c.shape->h * H) * placement(p, k, {0, 0}, {p.width, p.height}, m_frame) * view;
}

void PreviewCanvas::drawShape()
{
    m_asking = false; m_drawing = true; m_newShape = true; m_drawn.clear();
    setCursor(Qt::CrossCursor); setFocus(); setMouseTracking(true); update();
}

void PreviewCanvas::dragShape(QPointF at)
{
    const Clip *c = m_base.findClip(m_clip);
    if (!c || !c->shape) return;
    Project p = m_base;
    const QTransform t = shapeToView(*c);
    const QPointF centre = t.map(QPointF()), d = at - centre;
    if (m_grip == Grip::Point) {
        const QPointF q = t.inverted().map(at);
        p.findClip(m_clip)->shape.edit([&](Shape &s) { if (size_t(m_point) < s.points.size()) s.points[size_t(m_point)] = q; });
    } else editAt(*p.findClip(m_clip), m_frame, [&](Clip &k) {
        if (m_grip == Grip::Turn) {
            k.rotation = std::atan2(d.x(), -d.y()) * 180 / 3.14159265358979;
            if (const double n = std::round(k.rotation / 45) * 45; std::abs(k.rotation - n) < 3) k.rotation = n;
            return;
        }
        const QPointF u = t.map(m_grip == Grip::Width ? QPointF(1, 0) : QPointF(0, 1)) - centre;
        const double len = std::max(1e-6, std::hypot(u.x(), u.y())), ratio = std::abs(d.x() * u.x() + d.y() * u.y()) / (len * len);
        k.shape.edit([&](Shape &s) { double &v = m_grip == Grip::Width ? s.w : s.h; v = std::clamp(v * ratio, .002, 20.0); });
    });
    m_doc->preview(std::move(p));
}

void PreviewCanvas::drawHandles(QPainter &p, const Clip &c)
{
    const QTransform t = shapeToView(c);
    const bool line = c.shape->kind == ShapeKind::Line;
    const Mask none;
    p.setPen(QPen(theme::accent, 1.2, Qt::DashLine)); p.setBrush(Qt::NoBrush);
    if (line) p.drawLine(t.map(QPointF(-1, 0)), t.map(QPointF(1, 0))); else p.drawPolygon(t.map(QPolygonF(QRectF(-1, -1, 2, 2))));
    const QPointF turn = gripAt(c, none, Grip::Turn), d = turn - t.map(QPointF());
    p.setPen(QPen(theme::accent, 1.2)); p.drawLine(turn, turn - d / std::max(1.0, std::hypot(d.x(), d.y())) * 26);
    p.setPen(QPen(theme::bg, 1.5)); p.setBrush(theme::accent);
    p.drawEllipse(turn, 6, 6); p.drawEllipse(gripAt(c, none, Grip::Width), 6, 6); if (!line) p.drawEllipse(gripAt(c, none, Grip::Height), 6, 6);
    p.setBrush(Qt::white);
    if (c.shape->kind == ShapeKind::Free) for (auto &q : c.shape->points) p.drawEllipse(t.map(q), 4.5, 4.5);
    p.setBrush(Qt::NoBrush);
}

QTransform PreviewCanvas::maskToView(const Clip &c, const Mask &m) const
{
    const QSizeF s = sourceSize(m_doc->project(), c);
    QTransform box; box.translate(m.x * s.width(), m.y * s.height()); box.rotate(m.rotation); box.scale(m.w * s.width() / 2, m.h * s.height() / 2);
    return box * sourceToView(c);
}

int PreviewCanvas::pointUnder(QPointF at) const
{
    const Clip *c = active();
    if (c && c->shape && c->shape->kind == ShapeKind::Free) {
        const QTransform t = shapeToView(*c);
        for (size_t i = 0; i < c->shape->points.size(); ++i) { const QPointF d = t.map(c->shape->points[i]) - at; if (std::hypot(d.x(), d.y()) < 9) return int(i); }
        return -1;
    }
    if (!c || c->mask.shape != MaskShape::Free || c->object) return -1;
    const Mask m = maskAt(m_doc->project(), *c, m_frame);
    const QTransform t = maskToView(*c, m);
    for (size_t i = 0; i < m.points.size(); ++i) { const QPointF d = t.map(m.points[i]) - at; if (std::hypot(d.x(), d.y()) < 9) return int(i); }
    return -1;
}

void PreviewCanvas::drawMask()
{
    const Clip *c = active();
    if (!c || c->object || sourceSize(m_doc->project(), *c).isEmpty()) return;
    m_drawing = true; m_newShape = false; m_drawn.clear();
    setCursor(Qt::CrossCursor); setFocus(); setMouseTracking(true); update();
}

void PreviewCanvas::finishMask(bool keep, bool closed)
{
    m_drawing = false; unsetCursor(); update();
    if (m_newShape) {
        m_newShape = false;
        const QRectF r = target();
        QPolygonF line;
        for (auto &q : m_drawn) if (const QPointF k((q.x() - r.left()) / r.width(), (q.y() - r.top()) / r.height()); line.isEmpty() || QLineF(line.last(), k).length() > .002) line << k;
        if (keep && line.size() > (closed ? 2 : 1)) emit shapeDrawn(line, closed);
        return;
    }
    const Clip *c = active();
    if (!keep || m_drawn.size() < 3 || !c) return;
    const QSizeF s = sourceSize(m_doc->project(), *c);
    const QTransform inv = sourceToView(*c).inverted();
    QPolygonF poly;
    for (auto &q : m_drawn) poly << inv.map(q);
    const QRectF b = poly.boundingRect();
    if (b.width() < 1 || b.height() < 1) return;
    Mask m = c->mask;
    m.shape = MaskShape::Free; m.rotation = 0;
    m.x = b.center().x() / s.width(); m.y = b.center().y() / s.height(); m.w = b.width() / s.width(); m.h = b.height() / s.height();
    m.points.clear();
    for (auto &q : poly) m.points.push_back({(q.x() - b.center().x()) * 2 / b.width(), (q.y() - b.center().y()) * 2 / b.height()});
    m_doc->apply(tr("Mask"), [&](Project &p) { const Mask k = maskFromFrame(m_doc->project(), *c, m_frame, m); editAt(*p.findClip(m_clip), m_frame, [&](Clip &x) { x.mask = k; }); });
}

void PreviewCanvas::mouseDoubleClickEvent(QMouseEvent *e)
{
    if (m_drawing) { if (e->button() == Qt::LeftButton) finishMask(true, !m_newShape); return; }
    const Clip *c = active();
    if (e->button() == Qt::LeftButton && c && c->shape && c->shape->kind == ShapeKind::Free && int(c->shape->points.size()) < kShapePoints && pointUnder(e->position()) < 0) {
        const QTransform t = shapeToView(*c);
        const Shape &s = *c->shape;
        double best = 14; size_t after = 0; bool hit = false;
        for (size_t i = 0; i + (s.closed ? 0 : 1) < s.points.size(); ++i) { // a curve may pass quite far from the straight line
            const size_t n = s.points.size();
            const QPointF a = t.map(s.points[i]), k = t.map(s.points[(i + 1) % n]) - a, w = e->position() - a;
            const double u = std::clamp((w.x() * k.x() + w.y() * k.y()) / std::max(1e-6, k.x() * k.x() + k.y() * k.y()), 0.0, 1.0);
            const QPointF d = w - k * u;
            if (std::hypot(d.x(), d.y()) < best + (s.curved ? .25 * std::hypot(k.x(), k.y()) : 0) && std::hypot(d.x(), d.y()) < (hit ? best : 1e9)) { best = std::hypot(d.x(), d.y()); after = i; hit = true; }
        }
        if (hit) {
            const QPointF q = t.inverted().map(e->position());
            m_dragging = false; m_grip = Grip::None; m_doc->cancelPreview();
            m_doc->apply(tr("Shape"), [&](Project &p) { p.findClip(m_clip)->shape.edit([&](Shape &s) { s.points.insert(s.points.begin() + long(after) + 1, q); }); });
            return;
        }
    }
    // On the outline of a drawn mask: one more point.
    if (e->button() == Qt::LeftButton && c && c->mask.shape == MaskShape::Free && int(c->mask.points.size()) < kMaskPoints && pointUnder(e->position()) < 0) {
        const Mask m = maskAt(m_doc->project(), *c, m_frame);
        const QTransform t = maskToView(*c, m);
        const auto line = m.outline();
        const size_t per = std::max<size_t>(1, line.size() / m.points.size());
        double best = 10; size_t after = 0; bool hit = false;
        for (size_t i = 0; i < line.size(); ++i) {
            const QPointF a = t.map(line[i]), b = t.map(line[(i + 1) % line.size()]), k = b - a, w = e->position() - a;
            const double u = std::clamp((w.x() * k.x() + w.y() * k.y()) / std::max(1e-6, k.x() * k.x() + k.y() * k.y()), 0.0, 1.0);
            const QPointF d = w - k * u;
            if (std::hypot(d.x(), d.y()) < best) { best = std::hypot(d.x(), d.y()); after = i / per; hit = true; }
        }
        if (hit) {
            const QPointF at = t.inverted().map(e->position());
            m_dragging = false; m_grip = Grip::None;
            m_doc->cancelPreview();
            m_doc->apply(tr("Mask"), [&](Project &p) { auto &v = p.findClip(m_clip)->mask.points; v.insert(v.begin() + long(std::min(after + 1, v.size())), at); });
            return;
        }
    }
    mousePressEvent(e);
}

PreviewCanvas::Grip PreviewCanvas::gripUnder(QPointF at) const
{
    if (pointUnder(at) >= 0) return Grip::Point;
    const Clip *c = active();
    if (c && c->shape) {
        for (Grip g : {Grip::Turn, Grip::Width, Grip::Height}) { if (c->shape->kind == ShapeKind::Line && g == Grip::Height) continue; const QPointF d = gripAt(*c, {}, g) - at; if (std::hypot(d.x(), d.y()) < 11) return g; }
        return Grip::None;
    }
    if (!c || c->mask.shape == MaskShape::None || c->object || sourceSize(m_doc->project(), *c).isEmpty()) return Grip::None;
    const Mask m = maskAt(m_doc->project(), *c, m_frame);
    for (Grip g : {Grip::Turn, Grip::Width, Grip::Height, Grip::Centre}) { if (m.shape == MaskShape::Free && (g == Grip::Width || g == Grip::Height)) continue; const QPointF d = gripAt(*c, m, g) - at; if (std::hypot(d.x(), d.y()) < 11) return g; }
    return Grip::None;
}

void PreviewCanvas::dragMask(QPointF at)
{
    const Clip *c = m_base.findClip(m_clip);
    if (!c) return;
    if (c->shape) { dragShape(at); return; }
    const QSizeF s = sourceSize(m_base, *c);
    const QTransform inv = sourceToView(*c).inverted();
    Mask m = maskAt(m_base, *c, m_frame);
    if (m_grip == Grip::Point) {
        Project p = m_base;
        auto &v = p.findClip(m_clip)->mask.points;
        if (size_t(m_point) < v.size()) v[size_t(m_point)] = maskToView(*c, m).inverted().map(at);
        m_doc->preview(std::move(p));
        return;
    }
    const QPointF q = inv.map(at) - QPointF(m.x * s.width(), m.y * s.height()); // from the centre, in source pixels
    const double a = m.rotation * 3.14159265358979 / 180;
    if (m_grip == Grip::Centre) { m.x += q.x() / s.width(); m.y += q.y() / s.height(); }
    else if (m_grip == Grip::Width) m.w = std::clamp(2 * std::abs(q.x() * std::cos(a) + q.y() * std::sin(a)) / s.width(), 0.004, 10.0);
    else if (m_grip == Grip::Height) m.h = std::clamp(2 * std::abs(-q.x() * std::sin(a) + q.y() * std::cos(a)) / s.height(), 0.004, 10.0);
    else {
        m.rotation = std::atan2(q.x(), -q.y()) * 180 / 3.14159265358979;
        if (const double k = std::round(m.rotation / 45) * 45; std::abs(m.rotation - k) < 3) m.rotation = k;
    }
    Project p = m_base;
    const Mask k = maskFromFrame(m_base, *c, m_frame, m);
    editAt(*p.findClip(m_clip), m_frame, [&](Clip &x) { x.mask = k; });
    m_doc->preview(std::move(p));
}

void PreviewCanvas::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), theme::bg);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r = target();
    p.fillRect(r, Qt::black);
    if (!m_image.isNull()) p.drawImage(r, m_image);
    p.setPen(theme::line);
    p.drawRect(r.adjusted(-1, -1, 1, 1));
    if (const Clip *c = active(); c && !m_asking) // outlines of the followed objects
        for (auto &t : c->trackers) {
            if (!t.motion || m_doc->project().findMedia(c->mediaId) == nullptr || !t.motion->visible(sourceSeconds(m_doc->project(), *c, m_frame))) continue;
            const QSizeF s = sourceSize(m_doc->project(), *c);
            const auto k = t.motion->at(sourceSeconds(m_doc->project(), *c, m_frame));
            QTransform box; box.translate(k.x * s.width(), k.y * s.height()); box.rotateRadians(k.rotation); box.scale(std::max(1e-6, k.w * s.width() / 2), std::max(1e-6, k.h * s.height() / 2));
            QTransform view; view.translate(r.left(), r.top()); view.scale(r.width() / m_doc->project().width, r.height() / m_doc->project().height);
            p.setPen(QPen(theme::cyan, 1.5)); p.setBrush(Qt::NoBrush);
            QPainterPath shape;
            if (t.shape == MaskShape::Free) { QPolygonF line; for (auto &q : outlineOf(t.points, t.curved, 64)) line << q; shape.addPolygon(line); shape.closeSubpath(); }
            else if (t.shape == MaskShape::Ellipse) shape.addEllipse(QRectF(-1, -1, 2, 2)); else shape.addRect(QRectF(-1, -1, 2, 2));
            const auto poly = (box * placement(m_doc->project(), *c, s, {m_doc->project().width, m_doc->project().height}, m_frame) * view).map(shape);
            p.save(); p.setClipRect(r); p.drawPath(poly); p.restore();
            p.drawText(poly.boundingRect().topLeft() + QPointF(2, -4), t.name);
        }
    if (const Clip *c = active(); c && !m_asking && !m_drawing && !m_playing && !c->object && c->mask.shape != MaskShape::None && !sourceSize(m_doc->project(), *c).isEmpty()) {
        const Mask m = maskAt(m_doc->project(), *c, m_frame);
        const QSizeF s = sourceSize(m_doc->project(), *c);
        QTransform box; box.translate(m.x * s.width(), m.y * s.height()); box.rotate(m.rotation);
        const QRectF b(-m.w * s.width() / 2, -m.h * s.height() / 2, m.w * s.width(), m.h * s.height());
        QPainterPath shape;
        if (m.shape == MaskShape::Free) {
            QPolygonF line;
            for (auto &q : m.outline()) line << q;
            shape.addPolygon(line); shape.closeSubpath();
            shape = maskToView(*c, m).map(shape);
        } else {
            if (m.shape == MaskShape::Ellipse) shape.addEllipse(b); else shape.addRect(b);
            shape = (box * sourceToView(*c)).map(shape);
        }
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(0, 0, 0, 150), 3)); p.drawPath(shape);
        p.setPen(QPen(theme::accent, 1.5)); p.drawPath(shape);
        const QPointF turn = gripAt(*c, m, Grip::Turn), d = turn - gripAt(*c, m, Grip::Centre);
        p.drawLine(turn, turn - d / std::max(1.0, std::hypot(d.x(), d.y())) * 26);
        p.setPen(QPen(theme::bg, 1.5)); p.setBrush(theme::accent);
        if (m.shape == MaskShape::Free) {
            for (Grip g : {Grip::Centre, Grip::Turn}) p.drawEllipse(gripAt(*c, m, g), 6, 6);
            p.setBrush(Qt::white);
            for (auto &q : m.points) p.drawEllipse(maskToView(*c, m).map(q), 4.5, 4.5);
        } else for (Grip g : {Grip::Centre, Grip::Width, Grip::Height, Grip::Turn}) p.drawEllipse(gripAt(*c, m, g), 6, 6);
        p.setBrush(Qt::NoBrush);
    }
    if (const Clip *c = active(); c && c->particles && !m_asking && !m_playing) { // where they come from
        const auto &pr = m_doc->project();
        const Clip k = clipAt(*c, double(m_frame));
        const QSizeF s(pr.width, pr.height);
        QTransform view; view.translate(r.left(), r.top()); view.scale(r.width() / pr.width, r.height() / pr.height);
        const QTransform t = placement(pr, *c, s, s.toSize(), m_frame) * view;
        const QPointF mid = t.map(QPointF(s.width() / 2, s.height() / 2));
        const QSizeF e(k.particles->w * s.width(), k.particles->h * s.height());
        p.save(); p.setClipRect(r.adjusted(-8, -8, 8, 8));
        p.setPen(QPen(theme::accent, 1.4, Qt::DashLine)); p.setBrush(Qt::NoBrush);
        p.drawPolygon(t.map(QPolygonF(QRectF(QPointF((s.width() - e.width()) / 2, (s.height() - e.height()) / 2), e))));
        p.setPen(QPen(theme::accent, 1.6)); p.drawEllipse(mid, 7, 7); p.drawLine(mid - QPointF(12, 0), mid + QPointF(12, 0)); p.drawLine(mid - QPointF(0, 12), mid + QPointF(0, 12));
        p.restore();
    }
    if (const Clip *c = active(); c && c->shape && !m_asking && !m_drawing && !m_playing) { p.save(); p.setClipRect(rect()); drawHandles(p, *c); p.restore(); }
    if (const Clip *c = object(); c && !m_asking && !m_playing) { p.save(); p.setClipRect(r); m_handles.draw(p, c->object->actor(m_actor), context(*c)); p.restore(); }
    if (m_drawing) {
        p.setPen(QPen(QColor(0, 0, 0, 150), 3)); QPolygonF line; for (auto &q : m_drawn) line << q;
        if (!line.isEmpty()) line << m_mouse;
        p.setBrush(Qt::NoBrush); p.drawPolyline(line); p.setPen(QPen(theme::accent, 1.5)); p.drawPolyline(line);
        p.setPen(QPen(theme::bg, 1.5));
        for (size_t i = 0; i < m_drawn.size(); ++i) { p.setBrush(i ? QColor(Qt::white) : theme::accent); p.drawEllipse(m_drawn[i], i ? 4.5 : 6.5, i ? 4.5 : 6.5); }
        p.setPen(Qt::white); QFont f = font(); f.setBold(true); p.setFont(f);
        const QRectF bar(r.left(), r.top() + 8, r.width(), 24);
        const QString help = m_newShape ? tr("Click to place the points; the first one again to close the shape, double-click to end an open line (Esc to cancel)") : tr("Click around the area; click the first point to close (Esc to cancel)");
        const double tw = p.fontMetrics().horizontalAdvance(help) + 20;
        p.setBrush(QColor(0, 0, 0, 170)); p.setPen(Qt::NoPen); p.drawRoundedRect(QRectF(bar.center().x() - tw / 2, bar.top(), tw, 24), 6, 6);
        p.setPen(Qt::white); p.drawText(bar, Qt::AlignCenter, help);
        p.setBrush(Qt::NoBrush);
    }
    if (m_asking) {
        p.setPen(Qt::NoPen); p.setBrush(QColor(0, 0, 0, 110));
        QPainterPath veil; veil.addRect(r); const QPainterPath hole = asked(); p.drawPath(veil.subtracted(hole));
        p.setPen(QPen(theme::accent, 2)); p.setBrush(Qt::NoBrush); p.drawPath(hole);
        p.setPen(Qt::white); QFont f = font(); f.setBold(true); p.setFont(f);
        if (m_region.isEmpty()) p.drawText(r, Qt::AlignCenter, m_askShape == MaskShape::Free ? tr("Hold the button and go round the object to follow\n(Esc to cancel)") : tr("Draw a frame around the object to follow\n(Esc to cancel)"));
    }
    if (const Clip *q = active(); q && m_dragging && m_grip == Grip::None && !q->object) { // centre guides while dragging
        const Clip k = clipAt(*q, double(m_frame)), *c = &k;
        p.setPen(QPen(theme::cyan, 1, Qt::DashLine));
        if (std::abs(c->x) < 1e-6) p.drawLine(QPointF(r.center().x(), r.top()), QPointF(r.center().x(), r.bottom()));
        if (std::abs(c->y) < 1e-6) p.drawLine(QPointF(r.left(), r.center().y()), QPointF(r.right(), r.center().y()));
    }
}

void PreviewCanvas::askRegion(MaskShape shape)
{
    const bool on = shape != MaskShape::None;
    m_drawing = false; m_asking = on; if (on) m_askShape = shape;
    placeTools(); m_region = {}; m_lasso.clear();
    setCursor(on ? Qt::CrossCursor : Qt::ArrowCursor);
    if (on) setFocus();
    update();
}

QPainterPath PreviewCanvas::asked() const
{
    QPainterPath p;
    if (m_askShape == MaskShape::Free) { p.addPolygon(m_lasso); p.closeSubpath(); }
    else if (m_askShape == MaskShape::Ellipse) p.addEllipse(m_region);
    else p.addRect(m_region);
    p.setFillRule(Qt::WindingFill);
    return p;
}

// Keeps the points that matter in a line drawn by hand (Douglas-Peucker).
static void thin(const QPolygonF &in, int a, int b, double limit, std::vector<QPointF> &out)
{
    const QPointF k = in[b] - in[a]; const double len = std::hypot(k.x(), k.y());
    double best = limit; int at = -1;
    for (int i = a + 1; i < b; ++i) {
        const QPointF w = in[i] - in[a];
        const double d = len < 1e-6 ? std::hypot(w.x(), w.y()) : std::abs(w.x() * k.y() - w.y() * k.x()) / len;
        if (d > best) { best = d; at = i; }
    }
    if (at < 0) { out.push_back(in[a]); return; }
    thin(in, a, at, limit, out); thin(in, at, b, limit, out);
}

void PreviewCanvas::keyPressEvent(QKeyEvent *e) { if (m_drawing && e->key() == Qt::Key_Escape) finishMask(false); else if (m_drawing && (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter)) finishMask(true, !m_newShape); else if (m_asking && e->key() == Qt::Key_Escape) askRegion(MaskShape::None); else e->ignore(); }

void PreviewCanvas::mousePressEvent(QMouseEvent *e)
{
    if (m_asking) { m_press = e->position(); m_region = {}; m_lasso.clear(); return; }
    if (m_drawing) {
        if (e->button() == Qt::RightButton) { if (!m_drawn.empty()) m_drawn.pop_back(); update(); return; }
        const QPointF d = m_drawn.empty() ? QPointF(99, 99) : m_drawn.front() - e->position();
        if (m_drawn.size() > 2 && std::hypot(d.x(), d.y()) < 11) { finishMask(true); return; }
        m_drawn.push_back(e->position()); m_mouse = e->position();
        if (int(m_drawn.size()) == (m_newShape ? kShapePoints : kMaskPoints)) finishMask(true, !m_newShape); else update();
        return;
    }
    if (const int k = pointUnder(e->position()); e->button() == Qt::RightButton && k >= 0) { // one point less
        if (active()->shape) { if (active()->shape->points.size() > 2) m_doc->apply(tr("Shape"), [&](Project &p) { p.findClip(m_clip)->shape.edit([&](Shape &s) { s.points.erase(s.points.begin() + k); }); }); }
        else if (active()->mask.points.size() > 3) m_doc->apply(tr("Mask"), [&](Project &p) { auto &v = p.findClip(m_clip)->mask.points; v.erase(v.begin() + k); });
        return;
    }
    if (const Clip *c = object()) {
        m_base = m_doc->project();
        const auto x = context(*c);
        if (m_handles.tool == Tool3D::Paint) {
            Touch t;
            if (e->button() != Qt::LeftButton || actorAt(*c, e->position(), &t) < 0) return;
            if (t.actor != m_actor) emit actorClicked(t.actor);
            emit surfaceClicked(t.surface, t.part);
            return;
        }
        if (m_handles.tool == Tool3D::Camera) {
            m_press = e->position(); m_dragging = true;
            m_pan = e->button() != Qt::LeftButton || e->modifiers() & Qt::ShiftModifier;
            return;
        }
        Object3D o = *c->object;
        const bool changed = m_handles.press(o.actor(m_actor), x, e->position(), e->button(), e->modifiers());
        // A click on another object takes it, unless a handle is under the mouse.
        if (!changed && e->button() == Qt::LeftButton && m_handles.tool != Tool3D::Path && !m_handles.holds() && o.actors() > 1)
            if (const int n = actorAt(*c, e->position(), nullptr); n >= 0 && n != m_actor) { emit actorClicked(n); m_handles.press(o.actor(m_actor), context(*c), e->position(), e->button(), e->modifiers()); }
        if (changed) { Project p = m_base; p.findClip(m_clip)->object.set(o); m_doc->commit(tr("Path of the object"), p); m_base = m_doc->project(); }
        m_dragging = e->button() == Qt::LeftButton;
        update();
        return;
    }
    if (e->button() != Qt::LeftButton || !active()) return;
    m_base = m_doc->project();
    m_press = e->position();
    m_dragging = true;
    m_grip = gripUnder(m_press);
    if (m_grip == Grip::None && active()->kind == ClipKind::Adjust) { m_dragging = false; return; } // it would move the whole film
    m_point = pointUnder(m_press);
    setCursor(m_grip == Grip::None ? Qt::SizeAllCursor : Qt::ClosedHandCursor);
}

void PreviewCanvas::mouseMoveEvent(QMouseEvent *e)
{
    if (m_drawing) { m_mouse = e->position(); update(); return; }
    if (m_asking) { if (e->buttons() & Qt::LeftButton) { 
        const QRectF r = target();
        auto in = [&](QPointF q) { return QPointF(std::clamp(q.x(), r.left(), r.right()), std::clamp(q.y(), r.top(), r.bottom())); };
        if (m_askShape == MaskShape::Free) { if (m_lasso.isEmpty()) m_lasso << in(m_press); m_lasso << in(e->position()); m_region = m_lasso.boundingRect(); }
        else m_region = QRectF(m_press, e->position()).normalized().intersected(r);
        update();
    } return; }
    if (const Clip *c = object()) {
        const auto x = context(*c);
        if (!m_dragging) { if (m_handles.hover(c->object->actor(m_actor), x, e->position())) update(); setCursor(m_handles.cursor()); return; }
        const Clip *b = m_base.findClip(m_clip);
        if (!b || !b->object) return;
        Object3D o = *b->object;
        if (m_handles.tool == Tool3D::Camera) {
            const double t = x.time;
            Camera3D k = o.cameraAt(t);
            const QPointF d = (e->position() - m_press) / x.target.height();
            if (m_pan) { // what is under the mouse stays there
                const QVector3D v = x.view.right * float(-d.x()) + x.view.up * float(d.y());
                k.x += double(v.x()); k.y += double(v.y()); k.z += double(v.z());
            } else { k.turn -= d.x() * 200; k.tilt = std::clamp(k.tilt + d.y() * 130, -89.0, 89.0); }
            o.setCamera(t, k);
        } else m_handles.drag(o.actor(m_actor), x, e->position(), e->modifiers());
        Project p = m_base;
        p.findClip(m_clip)->object.set(std::move(o));
        m_doc->preview(std::move(p));
        return;
    }
    if (!m_dragging) { setCursor(gripUnder(e->position()) != Grip::None ? Qt::PointingHandCursor : active() && active()->kind != ClipKind::Adjust ? Qt::OpenHandCursor : Qt::ArrowCursor); return; }
    if (m_grip != Grip::None) { dragMask(e->position()); return; }
    const QRectF r = target();
    Project p = m_base;
    if (Clip *c = p.findClip(m_clip)) {
        const QPointF d = e->position() - m_press;
        editAt(*c, m_frame, [&](Clip &k) {
            k.x += d.x() / r.width(); k.y += d.y() / r.height();
            if (std::abs(k.x) * r.width() < 7) k.x = 0;
            if (std::abs(k.y) * r.height() < 7) k.y = 0;
        });
        m_doc->preview(std::move(p));
    }
}

void PreviewCanvas::mouseReleaseEvent(QMouseEvent *)
{
    if (m_asking) {
        const QRectF r = target(), g = m_region;
        if (g.width() < 6 || g.height() < 6) return;
        std::vector<QPointF> points;
        if (m_askShape == MaskShape::Free) {
            QPolygonF line = m_lasso; line << m_lasso.first();
            int away = 0; double d = 0; // cut the loop in two at its farthest point
            for (int i = 0; i < line.size(); ++i) if (const QPointF w = line[i] - line[0]; std::hypot(w.x(), w.y()) > d) { d = std::hypot(w.x(), w.y()); away = i; }
            for (double limit = 1.5; points.empty() || int(points.size()) > 24; limit *= 1.4) { points.clear(); thin(line, 0, away, limit, points); thin(line, away, int(line.size()) - 1, limit, points); }
            for (auto &q : points) q = {(q.x() - g.center().x()) * 2 / g.width(), (q.y() - g.center().y()) * 2 / g.height()};
            if (points.size() < 3) return;
        }
        askRegion(MaskShape::None);
        emit regionDrawn({(g.left() - r.left()) / r.width(), (g.top() - r.top()) / r.height(), g.width() / r.width(), g.height() / r.height()}, points);
        return;
    }
    if (!m_dragging) return;
    m_dragging = false;
    unsetCursor();
    const bool model = object(), mask = m_grip != Grip::None, shape = mask && active() && active()->shape;
    m_grip = Grip::None;
    m_handles.release();
    m_doc->commit(shape ? tr("Shape") : mask ? tr("Mask") : model ? m_handles.tool == Tool3D::Camera ? tr("Move the camera") : tr("Move the object") : tr("Move picture"), m_doc->project());
    update();
}

void PreviewCanvas::wheelEvent(QWheelEvent *e)
{
    if (!active() || m_dragging || active()->kind == ClipKind::Adjust) return e->ignore();
    const double k = std::pow(1.0008, e->angleDelta().y());
    if (const Clip *o = object()) {
        const double t = double(o->in + m_frame - o->start);
        if (m_handles.tool == Tool3D::Camera) {
            m_doc->apply(tr("Move the camera"), [&](Project &p) { p.findClip(m_clip)->object.edit([&](Object3D &x) { Camera3D c = x.cameraAt(t); c.distance = std::clamp(c.distance / k, 0.02, 500.0); x.setCamera(t, c); }); }, "wheelcam" + m_clip + QString::number(t));
            return;
        }
        m_doc->apply(tr("Size of the object"), [&](Project &p) { p.findClip(m_clip)->object.edit([&](Object3D &x) { Actor &a = x.actor(m_actor); Pose q = a.poseAt(t); q.scale = std::clamp(q.scale * k, 0.01, 50.0); a.setPose(t, q); }); }, "wheel3d" + m_clip + QString::number(m_actor) + QString::number(t));
        return;
    }
    m_doc->apply(tr("Resize picture"), [&](Project &p) { editAt(*p.findClip(m_clip), m_frame, [&](Clip &c) { c.scale = std::clamp(c.scale * k, 0.01, 20.0); }); }, "wheel" + m_clip + (active()->curves.empty() ? QString() : QString::number(m_frame)));
}

void LevelMeter::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(QRect(0, 2, width(), 5), theme::raised);
    p.fillRect(QRect(0, 9, width(), 5), theme::raised);
    QLinearGradient g(0, 0, width(), 0);
    g.setColorAt(0, QColor(0x1d, 0xe9, 0xb6)); g.setColorAt(0.75, QColor(0xff, 0xd6, 0x00)); g.setColorAt(1, theme::pink);
    auto w = [&](float v) { return v <= 0 ? 0.0 : std::clamp(1 + 20 * std::log10(double(v)) / 48, 0.0, 1.0) * width(); };
    p.fillRect(QRectF(0, 2, w(m_l), 5), g);
    p.fillRect(QRectF(0, 9, w(m_r), 5), g);
}

PreviewPanel::PreviewPanel(Document *d, Playback *play, QWidget *parent) : QWidget(parent), m_doc(d), m_play(play)
{
    m_canvas = new PreviewCanvas(d);
    m_time = new QLabel;
    QFont mono("monospace"); mono.setStyleHint(QFont::Monospace); mono.setBold(true);
    m_time->setFont(mono);
    auto button = [&](const char *ic, const QString &tip, auto fn) {
        auto *b = new QToolButton;
        b->setIcon(theme::icon(ic)); b->setIconSize({20, 20}); b->setToolTip(tip); b->setFocusPolicy(Qt::NoFocus);
        connect(b, &QToolButton::clicked, this, fn);
        return b;
    };
    auto *quality = new QComboBox;
    quality->addItem(tr("Full"), 0); quality->addItem("1080p", 1080); quality->addItem("720p", 720); quality->addItem("540p", 540); quality->addItem("360p", 360);
    quality->setToolTip(tr("Preview quality (the export is always full quality)"));
    quality->setFocusPolicy(Qt::NoFocus);
    quality->setCurrentIndex(std::max(0, quality->findData(QSettings().value("previewHeight", 720))));
    connect(quality, &QComboBox::currentIndexChanged, this, [this, quality] {
        QSettings().setValue("previewHeight", quality->currentData());
        m_play->setPreviewHeight(quality->currentData().toInt());
    });
    play->setPreviewHeight(quality->currentData().toInt());
    auto *meter = new LevelMeter;
    m_playButton = button("play", tr("Play / pause (Space)"), [this] { m_play->toggle(); });
    m_playButton->setIconSize({26, 26});
    auto *bar = new QHBoxLayout;
    bar->setContentsMargins(10, 2, 10, 8);
    auto *left = new QHBoxLayout, *right = new QHBoxLayout;
    left->addWidget(m_time); left->addStretch();
    right->addStretch(); right->addWidget(meter); right->addSpacing(8); right->addWidget(quality);
    bar->addLayout(left, 1);
    bar->addWidget(button("start", tr("Go to start (Home)"), [this] { m_play->seek(0); }));
    bar->addWidget(button("prev", tr("Previous frame (Left)"), [this] { emit stepRequested(-1); }));
    bar->addWidget(m_playButton);
    bar->addWidget(button("next", tr("Next frame (Right)"), [this] { emit stepRequested(1); }));
    bar->addWidget(button("end", tr("Go to end (End)"), [this] { m_play->seek(m_doc->project().duration()); }));
    bar->addLayout(right, 1);
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->addWidget(m_canvas, 1);
    v->addLayout(bar);
    connect(play, &Playback::frameReady, m_canvas, [this](const QImage &i, qint64) { m_canvas->setImage(i); });
    connect(play, &Playback::positionChanged, this, [this](qint64 f) { m_canvas->setFrame(f); updateTime(); });
    connect(play, &Playback::playingChanged, this, [this](bool on) { m_canvas->setPlaying(on); m_playButton->setIcon(theme::icon(on ? "pause" : "play")); });
    connect(play, &Playback::levels, meter, &LevelMeter::set);
    connect(d, &Document::changed, this, &PreviewPanel::updateTime);
    updateTime();
}

void PreviewPanel::updateTime()
{
    const auto &p = m_doc->project();
    m_time->setText(QString("<span style='color:%1'>%2</span> <span style='color:%3'>/ %4</span>")
        .arg(theme::accent.name(), timecode(m_play->position(), p.fps), theme::dim.name(), timecode(p.duration(), p.fps)));
}

} // namespace omc
