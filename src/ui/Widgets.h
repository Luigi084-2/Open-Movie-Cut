// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Effects.h"
#include <QImage>
#include <QWidget>
class QDoubleSpinBox;
class QSlider;

namespace omc {

// Slider and number together. Double-click on the slider restores the default.
class ValueSlider : public QWidget {
    Q_OBJECT
public:
    ValueSlider(double lo, double hi, double def, int decimals, const QString &suffix, QWidget *parent = nullptr);
    double value() const;
    void setValue(double); // silent
signals:
    void changed(double);
protected:
    bool eventFilter(QObject *, QEvent *) override;
private:
    double m_def, m_scale;
    QSlider *m_slider;
    QDoubleSpinBox *m_spin;
};

// Colour wheel with a brightness ring: the classic lift / gamma / gain control.
class ColourWheel : public QWidget {
    Q_OBJECT
public:
    explicit ColourWheel(const QString &title, QWidget *parent = nullptr);
    void set(double x, double y, double level); // colour offset -1..1, level -1..1; silent
    static void toOffset(double x, double y, Rgb &out);          // wheel -> three channels
    static void fromOffset(const Rgb &, double &x, double &y);
signals:
    void changed(double x, double y, double level);
protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    QSize sizeHint() const override { return {92, 124}; }
private:
    QRectF disc() const;
    void drag(const QPointF &, bool fine);
    QString m_title;
    double m_x = 0, m_y = 0, m_level = 0;
    int m_grab = 0; // 1 disc, 2 bar
    QPointF m_last;
    QImage m_image;
};

// Red, green, blue histogram and waveform of the current picture.
class Scopes : public QWidget {
    Q_OBJECT
public:
    explicit Scopes(QWidget *parent = nullptr);
    void setPicture(const QImage &);
protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
private:
    QImage m_picture;
    bool m_waveform = false;
};

} // namespace omc
