// SPDX-License-Identifier: GPL-3.0-or-later
#include "StudioCanvas.h"
#include "Theme.h"
#include <QContextMenuEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QUrl>
#include <cmath>

namespace omc {

StudioCanvas::StudioCanvas(QWidget *parent) : QWidget(parent)
{
    setMinimumSize(320, 180);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMouseTracking(true); setFocusPolicy(Qt::StrongFocus); setAcceptDrops(true);
}

void StudioCanvas::setPicture(const QImage &i) { m_picture = i; update(); }
void StudioCanvas::setScene(const Scene &s, QSize f) { m_scene = s; m_frame = f; if (!current()) m_selected.clear(); update(); }

QRectF StudioCanvas::target() const
{
    const QSizeF s = QSizeF(m_frame).scaled(QSizeF(size()) - QSizeF(16, 16), Qt::KeepAspectRatio);
    return {QPointF((width() - s.width()) / 2, (height() - s.height()) / 2), s};
}

const LiveSource *StudioCanvas::current() const
{
    for (auto &s : m_scene.sources) if (s.id == m_selected) return &s;
    return nullptr;
}

QPolygonF StudioCanvas::outline(const LiveSource &s) const
{
    const QSizeF z = sizeOf ? sizeOf(s.id) : QSizeF();
    if (z.isEmpty()) return {};
    const QRectF t = target();
    const QTransform w = QTransform::fromScale(t.width() / m_frame.width(), t.height() / m_frame.height()) * QTransform::fromTranslate(t.left(), t.top());
    const QRectF r = liveCrop(s, z);
    return (livePlacement(s, z, m_frame) * w).map(QPolygonF{{r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft()}});
}

QPointF StudioCanvas::handle(const QPolygonF &p, int i) const { return i < 4 ? p[i] : (p[i - 4] + p[(i - 3) % 4]) / 2; }

int StudioCanvas::handleAt(const QPointF &m) const
{
    const LiveSource *s = current();
    if (!s || s->locked) return -1;
    const auto p = outline(*s);
    if (p.isEmpty()) return -1;
    for (int i = 0; i < 8; ++i) { const QPointF h = handle(p, i); if (std::hypot(h.x() - m.x(), h.y() - m.y()) < 9) return i; }
    return -1;
}

void StudioCanvas::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), theme::bg);
    const QRectF t = target();
    p.setRenderHint(QPainter::SmoothPixmapTransform); p.setRenderHint(QPainter::Antialiasing);
    if (m_picture.isNull()) p.fillRect(t, Qt::black); else p.drawImage(t, m_picture);
    if (m_scene.sources.empty()) {
        p.setPen(theme::dim);
        p.drawText(t, Qt::AlignCenter, tr("Empty scene: add a screen, a camera, a picture…\nor drop files here"));
    }
    if (m_grab >= -1) { // guides
        p.setPen(QPen(theme::cyan, 1));
        if (m_snapX) p.drawLine(QPointF(t.center().x(), t.top()), QPointF(t.center().x(), t.bottom()));
        if (m_snapY) p.drawLine(QPointF(t.left(), t.center().y()), QPointF(t.right(), t.center().y()));
    }
    if (const LiveSource *s = current(); s && s->visible) {
        const auto o = outline(*s);
        if (!o.isEmpty()) {
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(theme::accent, 2, s->locked ? Qt::DashLine : Qt::SolidLine)); p.drawPolygon(o);
            if (!s->locked) {
                p.setPen(QPen(theme::bg, 1));
                for (int i = 0; i < 8; ++i) {
                    p.setBrush(i < 4 ? theme::accent : theme::text);
                    const QPointF h = handle(o, i);
                    if (i < 4) p.drawRect(QRectF(h.x() - 5, h.y() - 5, 10, 10)); else p.drawEllipse(h, 4.5, 4.5);
                }
            }
        }
    }
    p.setPen(QPen(theme::line, 1)); p.setBrush(Qt::NoBrush); p.drawRect(t.adjusted(-1, -1, 1, 1));
}

void StudioCanvas::mousePressEvent(QMouseEvent *e)
{
    if (e->button() != Qt::LeftButton && e->button() != Qt::RightButton) return;
    const int h = e->button() == Qt::LeftButton ? handleAt(e->position()) : -1;
    if (h < 0) { // the topmost source under the mouse, the selected one first
        QString hit;
        for (auto it = m_scene.sources.rbegin(); it != m_scene.sources.rend(); ++it) {
            if (!it->visible || it->locked) continue;
            const auto o = outline(*it);
            if (o.isEmpty() || !o.containsPoint(e->position(), Qt::OddEvenFill)) continue;
            if (hit.isEmpty() || it->id == m_selected) hit = it->id;
        }
        if (hit != m_selected) { m_selected = hit; emit selected(hit); update(); }
    }
    const LiveSource *s = current();
    if (e->button() != Qt::LeftButton || !s || s->locked) return;
    m_base = *s; m_press = e->position(); m_grab = h;
}

void StudioCanvas::mouseMoveEvent(QMouseEvent *e)
{
    if (m_grab == -2) {
        const int h = handleAt(e->position());
        setCursor(h < 0 ? Qt::ArrowCursor : h < 4 ? (h % 2 ? Qt::SizeBDiagCursor : Qt::SizeFDiagCursor) : h % 2 ? Qt::SizeHorCursor : Qt::SizeVerCursor);
        return;
    }
    const QRectF t = target();
    LiveSource s = m_base;
    m_snapX = m_snapY = false;
    if (m_grab == -1) {
        s.x += (e->position().x() - m_press.x()) / t.width(); s.y += (e->position().y() - m_press.y()) / t.height();
        if (!(e->modifiers() & Qt::ControlModifier)) { // sticks to the middle and to the edges; Ctrl frees it
            const QRectF b = outline(s).boundingRect();
            const double k = 8;
            auto stick = [&](double a, double b2, double m, double lo, double hi, double mid, bool &centre) {
                if (std::abs(m - mid) < k) { centre = true; return mid - m; }
                if (std::abs(a - lo) < k) return lo - a;
                if (std::abs(b2 - hi) < k) return hi - b2;
                return 0.0;
            };
            s.x += stick(b.left(), b.right(), b.center().x(), t.left(), t.right(), t.center().x(), m_snapX) / t.width();
            s.y += stick(b.top(), b.bottom(), b.center().y(), t.top(), t.bottom(), t.center().y(), m_snapY) / t.height();
        }
    } else {
        const QSizeF z = sizeOf(s.id);
        const QTransform w = QTransform::fromScale(t.width() / m_frame.width(), t.height() / m_frame.height()) * QTransform::fromTranslate(t.left(), t.top());
        const auto o = outline(m_base);
        if (m_grab < 4) { // size, the opposite corner stays where it is
            const QPointF fixed = o[(m_grab + 2) % 4], from = o[m_grab] - fixed, to = e->position() - fixed;
            const double l = QPointF::dotProduct(from, from);
            if (l < 1) return;
            s.scale = std::clamp(m_base.scale * std::max(0.02, QPointF::dotProduct(from, to) / l), 0.01, 50.0);
            const auto n = outline(s);
            const QPointF d = fixed - n[(m_grab + 2) % 4];
            s.x += d.x() / t.width(); s.y += d.y() / t.height();
        } else { // crop
            const QPointF q = (livePlacement(m_base, z, m_frame) * w).inverted().map(e->position());
            const double fx = std::clamp(q.x() / z.width(), 0.0, 1.0), fy = std::clamp(q.y() / z.height(), 0.0, 1.0);
            switch (m_grab) {
            case 4: s.cropTop = std::min(fy, 0.98 - s.cropBottom); break;
            case 5: s.cropRight = std::min(1 - fx, 0.98 - s.cropLeft); break;
            case 6: s.cropBottom = std::min(1 - fy, 0.98 - s.cropTop); break;
            case 7: s.cropLeft = std::min(fx, 0.98 - s.cropRight); break;
            }
        }
    }
    emit changed(s);
}

void StudioCanvas::mouseReleaseEvent(QMouseEvent *) { if (m_grab == -2) return; m_grab = -2; emit released(); update(); }

void StudioCanvas::wheelEvent(QWheelEvent *e)
{
    const LiveSource *c = current();
    if (!c || c->locked) return;
    LiveSource s = *c;
    s.scale = std::clamp(s.scale * std::pow(1.0008, e->angleDelta().y()), 0.01, 50.0);
    emit changed(s);
}

void StudioCanvas::keyPressEvent(QKeyEvent *e)
{
    const LiveSource *c = current();
    const double step = e->modifiers() & Qt::ShiftModifier ? 10 : 1;
    LiveSource s = c ? *c : LiveSource();
    switch (e->key()) {
    case Qt::Key_Left: s.x -= step / m_frame.width(); break;
    case Qt::Key_Right: s.x += step / m_frame.width(); break;
    case Qt::Key_Up: s.y -= step / m_frame.height(); break;
    case Qt::Key_Down: s.y += step / m_frame.height(); break;
    default: QWidget::keyPressEvent(e); return;
    }
    if (c && !c->locked) emit changed(s);
}

void StudioCanvas::contextMenuEvent(QContextMenuEvent *e) { emit menuRequested(e->globalPos()); }
void StudioCanvas::dragEnterEvent(QDragEnterEvent *e) { if (e->mimeData()->hasUrls()) e->acceptProposedAction(); }
void StudioCanvas::dropEvent(QDropEvent *e)
{
    QStringList l;
    for (auto &u : e->mimeData()->urls()) if (u.isLocalFile()) l << u.toLocalFile();
    if (!l.isEmpty()) emit filesDropped(l);
}

} // namespace omc
