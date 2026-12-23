// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Curves.h"
#include "core/Document.h"
#include <QAbstractScrollArea>
#include <QWidget>
class QMenu;

namespace omc {

// Small diamond next to a setting: click to put or remove a key at the playhead.
class KeyButton : public QWidget {
    Q_OBJECT
public:
    enum State { Off, Animated, Key };
    explicit KeyButton(QStringList params, bool audio, QWidget *parent = nullptr);
    void setState(State);
    State state() const { return m_state; }
    const QStringList params;
    const bool audio;
signals:
    void toggled();
    void menuRequested(const QPoint &global);
protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void contextMenuEvent(QContextMenuEvent *) override;
    void enterEvent(QEnterEvent *) override { m_over = true; update(); }
    void leaveEvent(QEvent *) override { m_over = false; update(); }
private:
    State m_state = Off;
    bool m_over = false;
};

// Adds the choices of movement (straight, smooth, hold, bounce) to a menu.
void addEaseMenu(QMenu &, Ease now, const std::function<void(Ease)> &);

// The animated settings of the selected clip, as curves over its length.
class CurvesPanel : public QAbstractScrollArea {
    Q_OBJECT
public:
    explicit CurvesPanel(Document *, QWidget *parent = nullptr);
    void setSelection(const QStringList &ids);
    void setFrame(qint64);
    QPointF pointOf(const QString &param, int key) const; // on the viewport
signals:
    void seekRequested(qint64 frame);
protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *) override;
    void contextMenuEvent(QContextMenuEvent *) override;
    void keyPressEvent(QKeyEvent *) override;
    bool event(QEvent *) override;
    void resizeEvent(QResizeEvent *) override { layout(); }
private:
    struct Lane { QString clip, param; const Param *p; double lo, hi; QRectF box; };
    struct Pick { int lane = -1, key = -1; };
    void layout();
    const Curve *curve(const Lane &) const;
    QPointF at(const Lane &, const Clip &, double frame, double value) const;
    Pick pick(QPointF) const;
    void change(const Lane &, const QString &name, const std::function<void(Clip &, Curve &)> &);
    Document *m_doc;
    QStringList m_ids;
    std::vector<Lane> m_lanes;
    Pick m_sel;
    Project m_base;
    QPointF m_press;
    bool m_drag = false, m_seek = false;
    int64_t m_frame = 0;
};

} // namespace omc
