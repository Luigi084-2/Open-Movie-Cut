// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Document.h"
#include "engine/Playback.h"
#include <QImage>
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
    void setClip(const QString &id) { m_clip = id; update(); }
    void setFrame(int64_t f) { m_frame = f; }
    void askRegion(bool on);     // the next drag draws a frame around an object
signals:
    void regionDrawn(const QRectF &output); // fractions of the picture
public:
protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    void keyPressEvent(QKeyEvent *) override;
private:
    QRectF target() const;
    const Clip *active() const; // selected, visible at the current frame
    Document *m_doc;
    QImage m_image;
    QString m_clip;
    int64_t m_frame = 0;
    bool m_dragging = false, m_asking = false;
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
