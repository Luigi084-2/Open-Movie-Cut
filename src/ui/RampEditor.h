// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Document.h"
#include <QWidget>

namespace omc {

// The speed along a clip, as a curve over its pictures. Double-click for a point,
// drag it, right-click to remove it.
class RampEditor : public QWidget {
    Q_OBJECT
public:
    explicit RampEditor(Document *, QWidget *parent = nullptr);
    void setClip(const QString &id);
    void setFrame(qint64 f) { m_frame = f; update(); }
    QPointF pointOf(int key) const;
    // A clip that becomes slower than its file asks for smooth pictures, unless something else was chosen.
    static void smoothen(Project &, const QStringList &ids);
signals:
    void seekRequested(qint64 frame);
protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *) override;
private:
    struct View { QRectF area; double from = 0, to = 1, speed = 1; };
    const Clip *clip() const;
    View view(const Clip &) const;
    QPointF place(const View &, double s, double value) const;
    int keyAt(QPointF) const;
    Project with(const Project &, const Curve &) const;
    Document *m_doc;
    QString m_id;
    qint64 m_frame = 0;
    int m_drag = -1; Project m_base; View m_view;
};

} // namespace omc
