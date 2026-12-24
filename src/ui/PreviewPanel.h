// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ObjectHandles.h"
#include "core/Document.h"
#include "engine/Playback.h"
#include <QImage>
#include <QPainterPath>
#include <QWidget>
class QLabel;
class QToolButton;

namespace omc {

// Picture with direct manipulation: drag the selected clip to move it, wheel to resize it.
class PreviewCanvas : public QWidget {
    Q_OBJECT
public:
    PreviewCanvas(Document *, QWidget *parent = nullptr);
    void setImage(const QImage &i) { m_image = i; update(); }
    void setClip(const QString &id) { if (id != m_clip) { m_drawing = false; m_actor = 0; } m_clip = id; placeTools(); update(); }
    void setFrame(int64_t f) { m_frame = f; if (m_tools->isVisible() != bool(object())) placeTools(); if (const Clip *c = active(); object() || (c && (c->particles || !c->curves.empty()))) update(); }
    void setTool(omc::Tool3D);
    void setActor(int);          // object of the 3D scene the tools work on
    void setPlaying(bool on) { m_playing = on; update(); }
    void drawMask();             // the next clicks place the points of a mask
    void drawShape();            // the next clicks place the points of a new shape
    bool drawing() const { return m_drawing; }
    // The next drag draws the outline of an object, in this shape. None: stop asking.
    void askRegion(MaskShape);
signals:
    // Fractions of the picture; points of a free shape in half sizes of the rectangle, from its centre.
    void regionDrawn(const QRectF &output, const std::vector<QPointF> &points);
    void shapeDrawn(const QPolygonF &fractions, bool closed); // of the picture
    void surfaceClicked(int surface, int part);
    void actorClicked(int actor);          // another object of the 3D scene
    void toolChanged(omc::Tool3D);
public:
protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    void keyPressEvent(QKeyEvent *) override;
private:
    QRectF target() const;
    const Clip *active() const; // selected, visible at the current frame
    const Clip *object() const { const Clip *c = active(); return c && c->object ? c : nullptr; }
    HandleContext context(const Clip &) const;
    void placeTools();
    QTransform sourceToView(const Clip &) const; // pixels of the source -> widget
    enum class Grip { None, Centre, Width, Height, Turn, Point };
    QPointF gripAt(const Clip &, const Mask &, Grip) const;
    Grip gripUnder(QPointF) const;
    void dragMask(QPointF);
    Grip m_grip = Grip::None;
    int pointUnder(QPointF) const;           // point of a drawn mask, or -1
    QTransform maskToView(const Clip &, const Mask &) const; // half sizes of the box -> widget
    void finishMask(bool keep, bool closed = true);
    QTransform shapeToView(const Clip &) const;              // half sizes of the shape -> widget
    void dragShape(QPointF);
    void drawHandles(QPainter &, const Clip &);
    bool m_newShape = false;                                 // the points are those of a new shape
    int m_point = -1;
    bool m_drawing = false; std::vector<QPointF> m_drawn; QPointF m_mouse; // widget coordinates
    void resizeEvent(QResizeEvent *) override { placeTools(); }
    ObjectHandles m_handles;
    QWidget *m_tools;
    QToolButton *m_toolButtons[5];
    int m_actor = 0;
    bool m_pan = false;          // the camera moves aside instead of turning
    int actorAt(const Clip &, QPointF, Touch *) const;
    bool m_playing = false;
    Document *m_doc;
    QImage m_image;
    QString m_clip;
    int64_t m_frame = 0;
    bool m_dragging = false, m_asking = false;
    MaskShape m_askShape = MaskShape::Rectangle;
    QPolygonF m_lasso;
    QPainterPath asked() const;  // what is being drawn
    QRectF m_region;
    QPointF m_press;
    Project m_base;
};

class LevelMeter : public QWidget {
    Q_OBJECT
public:
    explicit LevelMeter(QWidget *parent = nullptr) : QWidget(parent) { setFixedSize(110, 16); }
    void set(float l, float r) { m_l = l; m_r = r; update(); }
protected:
    void paintEvent(QPaintEvent *) override;
private:
    float m_l = 0, m_r = 0;
};

class PreviewPanel : public QWidget {
    Q_OBJECT
public:
    PreviewPanel(Document *, Playback *, QWidget *parent = nullptr);
    PreviewCanvas *canvas() { return m_canvas; }
signals:
    void stepRequested(int frames);
private:
    void updateTime();
    Document *m_doc;
    Playback *m_play;
    PreviewCanvas *m_canvas;
    QLabel *m_time;
    QToolButton *m_playButton;
};
} // namespace omc
