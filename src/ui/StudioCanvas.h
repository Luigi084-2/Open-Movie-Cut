// SPDX-License-Identifier: GPL-3.0-or-later
// The live picture, where sources are moved and resized with the mouse.
#pragma once
#include "live/LiveModel.h"
#include <QImage>
#include <QWidget>
#include <functional>

namespace omc {

class StudioCanvas : public QWidget {
    Q_OBJECT
public:
    explicit StudioCanvas(QWidget *parent = nullptr);
    std::function<QSizeF(const QString &)> sizeOf;   // of the picture of a source
    void setPicture(const QImage &);
    void setScene(const Scene &, QSize frame);
    void select(const QString &id) { m_selected = id; update(); }
signals:
    void selected(const QString &id);
    void changed(const omc::LiveSource &);           // while dragging
    void released();
    void menuRequested(const QPoint &global);
    void filesDropped(const QStringList &);
protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    void keyPressEvent(QKeyEvent *) override;
    void contextMenuEvent(QContextMenuEvent *) override;
    void dragEnterEvent(QDragEnterEvent *) override;
    void dropEvent(QDropEvent *) override;
    QSize sizeHint() const override { return {960, 540}; }
private:
    QRectF target() const;
    QPolygonF outline(const LiveSource &) const;     // widget coordinates; empty without a picture
    const LiveSource *current() const;
    int handleAt(const QPointF &) const;             // 0..3 corners, 4..7 sides (crop), -1
    QPointF handle(const QPolygonF &, int) const;
    Scene m_scene;
    QSize m_frame{1920, 1080};
    QImage m_picture;
    QString m_selected;
    LiveSource m_base;
    QPointF m_press;
    int m_grab = -2;                                 // -2 nothing, -1 the whole source, else a handle
    bool m_snapX = false, m_snapY = false;
};

} // namespace omc
