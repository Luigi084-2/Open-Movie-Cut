// SPDX-License-Identifier: GPL-3.0-or-later
#include "ObjectHandles.h"
#include "Theme.h"
#include <QCoreApplication>
#include <QPainter>
#include <QPainterPath>
#include <QtMath>
#include <cmath>

namespace omc {

static const QColor kAxis[3] = {QColor(0xff, 0x4d, 0x5e), QColor(0x5f, 0xe0, 0x6a), QColor(0x4f, 0x9c, 0xff)};
static constexpr float kArrow = 0.24f, kRing = 0.27f;

static QVector3D centre(const HandleContext &x) { return x.view.object.map(QVector3D()); }
static QVector3D unit(int a) { return {a == 0 ? 1.f : 0.f, a == 1 ? 1.f : 0.f, a == 2 ? 1.f : 0.f}; }
static double toSegment(QPointF p, QPointF a, QPointF b)
{
    const QPointF d = b - a;
    const double l = QPointF::dotProduct(d, d), t = l > 0 ? std::clamp(QPointF::dotProduct(p - a, d) / l, 0.0, 1.0) : 0;
    const QPointF q = p - a - d * t;
    return std::hypot(q.x(), q.y());
}
// The object turns around Y, then X, then Z: each ring follows the turns before it.
static QVector3D ringAxis(const Actor &o, double t, int a)
{
    const Pose p = o.poseAt(t);
    QMatrix4x4 m;
    if (a != 1) m.rotate(float(p.ry), 0, 1, 0);
    if (a == 2) m.rotate(float(p.rx), 1, 0, 0);
    return m.mapVector(unit(a)).normalized();
}
static QPolygonF ring(const HandleContext &x, const QVector3D &axis, bool front)
{
    const QVector3D c = centre(x), u = QVector3D::crossProduct(axis, std::abs(axis.y()) < 0.9f ? QVector3D(0, 1, 0) : QVector3D(1, 0, 0)).normalized(), v = QVector3D::crossProduct(axis, u);
    QPolygonF p;
    for (int i = 0; i <= 72; ++i) {
        const float a = float(2 * M_PI * i / 72);
        const QVector3D d = (u * std::cos(a) + v * std::sin(a)) * kRing;
        if (front && QVector3D::dotProduct(d, x.view.eye - c) < -0.02f) { if (!p.isEmpty()) p << QPointF(qQNaN(), 0); continue; }
        if (const auto s = x.view.project(c + d)) p << *s;
    }
    return p;
}
static void strokeRing(QPainter &p, const QPolygonF &l)
{
    for (int i = 1; i < l.size(); ++i) if (!qIsNaN(l[i].x()) && !qIsNaN(l[i - 1].x())) p.drawLine(l[i - 1], l[i]);
}
static QVector3D pathOrigin(const Actor &o, const HandleContext &)
{
    const Pose p = o.poseAt(double(o.path.from));
    return {float(p.x), float(p.y), float(p.z)};
}
// Where the mouse points: on the horizontal plane at that height, or facing the
// camera when the plane is seen almost edge-on.
static QVector3D onPlane(const HandleContext &x, const QPointF &px, const QVector3D &through)
{
    const QVector3D d = x.view.ray(px), f = x.view.forward.normalized();
    if (std::abs(f.y()) > 0.12f && std::abs(d.y()) > 0.02f) {
        const float t = (through.y() - x.view.eye.y()) / d.y();
        if (t > 0 && t < 60) return x.view.eye + d * t;
    }
    const float t = QVector3D::dotProduct(through - x.view.eye, f) / QVector3D::dotProduct(d, f);
    return x.view.eye + d * t;
}

void ObjectHandles::draw(QPainter &p, const Actor &o, const HandleContext &x) const
{
    if (tool == Tool3D::Camera) return;
    const QVector3D c = centre(x);
    const auto s = x.view.project(c);
    // The path is always shown: it explains where the object goes.
    if (o.path.points.size() > 1) {
        const QVector3D at = pathOrigin(o, x);
        QPainterPath line;
        bool pen = false;
        const int n = 120;
        for (int i = 0; i <= n; ++i) {
            const auto q = x.view.project(at + o.path.at(double(i) / n));
            if (!q) { pen = false; continue; }
            if (pen) line.lineTo(*q); else line.moveTo(*q);
            pen = true;
        }
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(0, 0, 0, 120), 4)); p.drawPath(line);
        p.setPen(QPen(theme::cyan, 2, tool == Tool3D::Path ? Qt::SolidLine : Qt::DashLine)); p.drawPath(line);
    }
    if (tool == Tool3D::Path) {
        const QVector3D at = pathOrigin(o, x);
        for (size_t i = 0; i < o.path.points.size(); ++i) {
            const auto q = x.view.project(at + o.path.points[i]);
            if (!q) continue;
            p.setPen(QPen(theme::bg, 1.5)); p.setBrush(int(i) == m_point || int(i) == m_hot ? theme::accent : i == 0 ? QColor(0x5f, 0xe0, 0x6a) : theme::cyan);
            p.drawEllipse(*q, 6, 6);
        }
        if (o.path.points.empty()) {
            p.setPen(Qt::white); QFont f = p.font(); f.setBold(true); p.setFont(f);
            p.drawText(x.target.adjusted(0, 0, 0, -16), Qt::AlignHCenter | Qt::AlignBottom, QCoreApplication::translate("ObjectHandles", "Click where the object should go"));
        }
    }
    if (!s) return;
    if (tool == Tool3D::Move) {
        for (int a : {2, 0, 1}) {
            const auto e = x.view.project(c + unit(a) * kArrow);
            if (!e) continue;
            const QColor k = m_hot == a || m_grab == a ? theme::accent : kAxis[a];
            const QPointF d = *e - *s;
            const double l = std::hypot(d.x(), d.y());
            p.setPen(QPen(QColor(0, 0, 0, 120), 5, Qt::SolidLine, Qt::RoundCap)); p.drawLine(*s, *e);
            p.setPen(QPen(k, 3, Qt::SolidLine, Qt::RoundCap)); p.drawLine(*s, *e);
            p.setPen(Qt::NoPen); p.setBrush(k);
            if (l < 14) { p.drawEllipse(*e, 6, 6); continue; } // the arrow points at the eye
            const QPointF u = d / l, v(-u.y(), u.x());
            p.drawPolygon(QPolygonF{{*e + u * 11, *e + v * 6, *e - v * 6}});
        }
        p.setPen(QPen(theme::bg, 1.5)); p.setBrush(Qt::white); p.drawEllipse(*s, 5, 5);
    } else if (tool == Tool3D::Rotate) {
        for (int a : {2, 0, 1}) {
            const QVector3D axis = ringAxis(o, x.time, a);
            const QColor k = m_hot == a || m_grab == a ? theme::accent : kAxis[a];
            p.setPen(QPen(QColor(k.red(), k.green(), k.blue(), 70), 2)); strokeRing(p, ring(x, axis, false));
            p.setPen(QPen(k, 3, Qt::SolidLine, Qt::RoundCap)); strokeRing(p, ring(x, axis, true));
        }
    }
}

int ObjectHandles::pickPoint(const Actor &o, const HandleContext &x, const QPointF &m) const
{
    const QVector3D at = pathOrigin(o, x);
    int best = -1;
    double dist = 11;
    for (size_t i = 0; i < o.path.points.size(); ++i)
        if (const auto q = x.view.project(at + o.path.points[i])) { const double d = std::hypot(q->x() - m.x(), q->y() - m.y()); if (d < dist) { dist = d; best = int(i); } }
    return best;
}

int ObjectHandles::pick(const Actor &o, const HandleContext &x, const QPointF &m) const
{
    if (tool == Tool3D::Path) return pickPoint(o, x, m);
    if (tool == Tool3D::Paint || tool == Tool3D::Camera) return -1;
    const QVector3D c = centre(x);
    const auto s = x.view.project(c);
    if (!s) return -1;
    int best = -1;
    double dist = 9;
    if (tool == Tool3D::Move && std::hypot(m.x() - s->x(), m.y() - s->y()) < 9) return -1; // the middle moves freely
    for (int a = 0; a < 3; ++a) {
        double d = 1e9;
        if (tool == Tool3D::Move) {
            if (const auto e = x.view.project(c + unit(a) * (kArrow * 1.12f))) d = toSegment(m, *s, *e);
        } else {
            const auto l = ring(x, ringAxis(o, x.time, a), true);
            for (int i = 1; i < l.size(); ++i) if (!qIsNaN(l[i].x()) && !qIsNaN(l[i - 1].x())) d = std::min(d, toSegment(m, l[i - 1], l[i]));
        }
        if (d < dist) { dist = d; best = a; }
    }
    return best;
}

bool ObjectHandles::hover(const Actor &o, const HandleContext &x, const QPointF &m)
{
    const int h = pick(o, x, m);
    if (h == m_hot) return false;
    m_hot = h;
    return true;
}

Qt::CursorShape ObjectHandles::cursor() const
{
    switch (tool) {
    case Tool3D::Path: return m_hot >= 0 ? Qt::SizeAllCursor : Qt::CrossCursor;
    case Tool3D::Paint: return Qt::PointingHandCursor;
    case Tool3D::Camera: return Qt::OpenHandCursor;
    default: return m_hot >= 0 ? Qt::PointingHandCursor : Qt::OpenHandCursor;
    }
}

bool ObjectHandles::press(Actor &o, const HandleContext &x, const QPointF &m, Qt::MouseButton b, Qt::KeyboardModifiers)
{
    m_press = m;
    m_grab = m_point = -1;
    if (tool != Tool3D::Path) { if (b == Qt::LeftButton) m_grab = pick(o, x, m); return false; }
    const int p = pickPoint(o, x, m);
    if (b == Qt::RightButton) {
        if (p < 0) return false;
        o.path.points.erase(o.path.points.begin() + p);
        if (o.path.points.size() < 2) o.path.points.clear();
        m_hot = -1;
        return true;
    }
    if (b != Qt::LeftButton) return false;
    m_point = p;
    if (p >= 0) return false;
    if (o.path.points.empty()) { // starts where the object is, for the length of the clip
        o.path.from = x.first; o.path.to = std::max(x.first + 1, x.last);
        o.path.points.push_back({});
    }
    const QVector3D at = pathOrigin(o, x);
    o.path.points.push_back(onPlane(x, m, at + o.path.points.back()) - at);
    m_point = int(o.path.points.size()) - 1;
    return true;
}

void ObjectHandles::drag(Actor &o, const HandleContext &x, const QPointF &m, Qt::KeyboardModifiers mod) const
{
    const QPointF d = m - m_press;
    if (tool == Tool3D::Path) {
        if (m_point < 0 || size_t(m_point) >= o.path.points.size()) return;
        const QVector3D at = pathOrigin(o, x);
        QVector3D &p = o.path.points[size_t(m_point)];
        const QVector3D w = at + p;
        if (mod & Qt::ShiftModifier) {
            const auto a = x.view.project(w), b = x.view.project(w + QVector3D(0, 0.1f, 0));
            if (a && b && std::abs(b->y() - a->y()) > 0.5) p.setY(p.y() + float(0.1 * d.y() / (b->y() - a->y())));
        } else p += onPlane(x, m, w) - onPlane(x, m_press, w);
        return;
    }
    Pose p = o.poseAt(x.time);
    // Position without what the drag itself changed: the context follows the object.
    const QVector3D c = o.matrixAt(x.time).map(QVector3D());
    const auto s = x.view.project(c);
    if (!s) return;
    if (tool == Tool3D::Move) {
        if (m_grab >= 0) {
            const auto e = x.view.project(c + unit(m_grab) * 0.1f);
            if (!e) return;
            const QPointF u = *e - *s;
            const double l = QPointF::dotProduct(u, u);
            if (l < 0.25) return;
            const double k = std::clamp(0.1 * QPointF::dotProduct(d, u) / l, -50.0, 50.0);
            (m_grab == 0 ? p.x : m_grab == 1 ? p.y : p.z) += k;
        } else { // in the plane that faces the camera
            const float depth = QVector3D::dotProduct(c - x.view.eye, x.view.forward.normalized());
            const QVector3D a = x.view.ray(m_press), b = x.view.ray(m), f = x.view.forward.normalized();
            const QVector3D w = b * (depth / QVector3D::dotProduct(b, f)) - a * (depth / QVector3D::dotProduct(a, f));
            p.x += double(w.x()); p.y += double(w.y()); p.z += double(w.z());
        }
    } else if (tool == Tool3D::Rotate) {
        if (m_grab >= 0) {
            const QVector3D axis = ringAxis(o, x.time, m_grab);
            const QPointF a = m_press - *s, b = m - *s;
            const float facing = QVector3D::dotProduct(axis, (x.view.eye - c).normalized());
            double turn;
            if (std::abs(facing) > 0.35f) { // seen from the front: follow the mouse around
                turn = qRadiansToDegrees(std::atan2(a.x() * b.y() - a.y() * b.x(), QPointF::dotProduct(a, b)));
                turn = facing > 0 ? -turn : turn; // screen y points down
            } else { // seen from the side: slide along the ring
                const auto e = x.view.project(c + axis * 0.1f);
                QPointF u = e ? *e - *s : QPointF(0, -1);
                u /= std::max(1e-6, std::hypot(u.x(), u.y()));
                turn = QPointF::dotProduct(d, QPointF(-u.y(), u.x())) / x.target.height() * 220;
            }
            if (mod & Qt::ShiftModifier) turn = std::round(turn / 15) * 15;
            (m_grab == 0 ? p.rx : m_grab == 1 ? p.ry : p.rz) += turn;
        } else { p.ry += d.x() / x.target.height() * 220; p.rx += d.y() / x.target.height() * 220; }
    }
    o.setPose(x.time, p);
}

} // namespace omc
