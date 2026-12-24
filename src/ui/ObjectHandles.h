// SPDX-License-Identifier: GPL-3.0-or-later
// Arrows, rings and path points drawn over a 3D object, and what the mouse does with them.
#pragma once
#include "core/Object3D.h"
#include "render/Renderer3D.h"
#include <QRectF>
class QPainter;

namespace omc {

enum class Tool3D { Move, Rotate, Path, Paint, Camera };

struct HandleContext {
    View3D view;                               // to widget pixels
    QRectF target;                             // the picture in the widget
    double time = 0;                           // source frame shown
    int64_t first = 0, last = 0;               // source frames of the clip
};

class ObjectHandles {
public:
    Tool3D tool = Tool3D::Move;
    void draw(QPainter &, const Actor &, const HandleContext &) const;
    bool hover(const Actor &, const HandleContext &, const QPointF &); // true when something lights up or off
    Qt::CursorShape cursor() const;
    // True when the object was changed at once (a point added or removed).
    bool press(Actor &, const HandleContext &, const QPointF &, Qt::MouseButton, Qt::KeyboardModifiers);
    void drag(Actor &base, const HandleContext &, const QPointF &, Qt::KeyboardModifiers) const; // base: as it was at the press
    bool holds() const { return m_grab >= 0; }
    void release() { m_grab = -1; m_point = -1; }
private:
    int pick(const Actor &, const HandleContext &, const QPointF &) const;
    int pickPoint(const Actor &, const HandleContext &, const QPointF &) const;
    int m_hot = -1, m_grab = -1, m_point = -1;  // 0..2 = X, Y, Z
    QPointF m_press;
};

} // namespace omc
