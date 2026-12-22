// SPDX-License-Identifier: GPL-3.0-or-later
#include "Widgets.h"
#include "Theme.h"
#include <QDoubleSpinBox>
#include <QEvent>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSettings>
#include <QSlider>
#include <cmath>

namespace omc {

ValueSlider::ValueSlider(double lo, double hi, double def, int dec, const QString &suffix, QWidget *parent) : QWidget(parent), m_def(def), m_scale(std::pow(10, dec))
{
    m_slider = new QSlider(Qt::Horizontal);
    m_slider->setRange(int(std::lround(lo * m_scale)), int(std::lround(hi * m_scale)));
    m_slider->setPageStep(std::max(1, (m_slider->maximum() - m_slider->minimum()) / 20));
    m_slider->setMinimumWidth(40);
    m_slider->installEventFilter(this);
    m_slider->setToolTip(tr("Double-click to reset"));
    m_spin = new QDoubleSpinBox;
    m_spin->setRange(lo, hi); m_spin->setDecimals(dec); m_spin->setSuffix(suffix); m_spin->setKeyboardTracking(false);
    m_spin->setSingleStep(std::max(1 / m_scale, (hi - lo) / 100)); m_spin->setButtonSymbols(QAbstractSpinBox::NoButtons); m_spin->setFixedWidth(62); m_spin->setAlignment(Qt::AlignRight);
    auto *h = new QHBoxLayout(this);
    h->setContentsMargins(0, 0, 0, 0); h->setSpacing(6);
    h->addWidget(m_slider, 1); h->addWidget(m_spin);
    setValue(def);
    connect(m_slider, &QSlider::valueChanged, this, [this](int v) { { QSignalBlocker b(m_spin); m_spin->setValue(v / m_scale); } emit changed(v / m_scale); });
    connect(m_spin, &QDoubleSpinBox::valueChanged, this, [this](double v) { { QSignalBlocker b(m_slider); m_slider->setValue(int(std::lround(v * m_scale))); } emit changed(v); });
}

double ValueSlider::value() const { return m_spin->value(); }
void ValueSlider::setValue(double v) { QSignalBlocker a(m_slider), b(m_spin); m_slider->setValue(int(std::lround(v * m_scale))); m_spin->setValue(v); }

bool ValueSlider::eventFilter(QObject *o, QEvent *e)
{
    if (e->type() == QEvent::MouseButtonDblClick) { m_spin->setValue(m_def); return true; }
    if (e->type() == QEvent::Wheel) { e->ignore(); return true; } // scrolling the panel must not change values
    return QWidget::eventFilter(o, e);
}

// ------------------------------------------------------------------ wheel

ColourWheel::ColourWheel(const QString &title, QWidget *parent) : QWidget(parent), m_title(title)
{
    setMinimumSize(78, 116); setMaximumHeight(128);
    setToolTip(tr("Drag the dot to tint, the bar for brightness. Double-click to reset."));
}

// Red at 0°, green at 120°, blue at 240°, as on a vectorscope-like disc.
void ColourWheel::toOffset(double x, double y, Rgb &o)
{
    for (int i = 0; i < 3; ++i) { const double a = i * 2.0943951023932; o[size_t(i)] = (x * std::cos(a) + y * std::sin(a)); }
}
void ColourWheel::fromOffset(const Rgb &o, double &x, double &y)
{
    const double m = (o[0] + o[1] + o[2]) / 3;
    x = y = 0;
    for (int i = 0; i < 3; ++i) { const double a = i * 2.0943951023932; x += (o[size_t(i)] - m) * std::cos(a) * 2 / 3; y += (o[size_t(i)] - m) * std::sin(a) * 2 / 3; }
}

void ColourWheel::set(double x, double y, double l) { m_x = x; m_y = y; m_level = l; update(); }

QRectF ColourWheel::disc() const { const double d = std::min(width() - 6.0, height() - 38.0); return {(width() - d) / 2, 18, d, d}; }

void ColourWheel::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF d = disc();
    const int n = std::max(8, int(d.width()));
    if (m_image.width() != n) {
        m_image = QImage(n, n, QImage::Format_ARGB32_Premultiplied); m_image.fill(Qt::transparent);
        for (int y = 0; y < n; ++y) for (int x = 0; x < n; ++x) {
            const double u = (x + .5) / n * 2 - 1, v = 1 - (y + .5) / n * 2, r = std::hypot(u, v);
            if (r > 1) continue;
            double h = std::atan2(v, u) / 6.283185307; if (h < 0) h += 1;
            m_image.setPixelColor(x, y, QColor::fromHsvF(float(h), float(r * .8), float(.30 + .42 * r)));
        }
    }
    p.drawImage(d, m_image);
    p.setPen(QPen(theme::line, 1.5)); p.setBrush(Qt::NoBrush); p.drawEllipse(d);
    p.setPen(QPen(QColor(255, 255, 255, 40), 1));
    p.drawLine(QPointF(d.center().x(), d.top()), QPointF(d.center().x(), d.bottom())); p.drawLine(QPointF(d.left(), d.center().y()), QPointF(d.right(), d.center().y()));
    const QPointF dot(d.center().x() + m_x * d.width() / 2, d.center().y() - m_y * d.height() / 2);
    p.setPen(QPen(theme::bg, 2)); p.setBrush(theme::text); p.drawEllipse(dot, 5, 5);
    const QRectF bar(d.left(), d.bottom() + 9, d.width(), 5);
    QLinearGradient g(bar.topLeft(), bar.topRight()); g.setColorAt(0, Qt::black); g.setColorAt(1, QColor(0xdd, 0xdd, 0xdd));
    p.setPen(QPen(theme::line, 1)); p.setBrush(g); p.drawRoundedRect(bar, 2.5, 2.5);
    p.setPen(QPen(theme::bg, 1.5)); p.setBrush(theme::accent); p.drawEllipse(QPointF(bar.center().x() + m_level * bar.width() / 2, bar.center().y()), 5.5, 5.5);
    p.setPen(theme::text); QFont f = font(); f.setPointSizeF(f.pointSizeF() * .9); p.setFont(f);
    p.drawText(QRectF(0, 0, width(), 16), Qt::AlignCenter, m_title);
}

void ColourWheel::drag(const QPointF &pt, bool fine)
{
    const QPointF d = (pt - m_last) * (fine ? 0.2 : 0.6); // relative: small moves stay precise
    m_last = pt;
    const double r = disc().width() / 2;
    if (m_grab == 1) { m_x += d.x() / r; m_y -= d.y() / r; if (const double k = std::hypot(m_x, m_y); k > 1) { m_x /= k; m_y /= k; } }
    else if (m_grab == 2) m_level = std::clamp(m_level + d.x() / r, -1.0, 1.0);
    update();
    emit changed(m_x, m_y, m_level);
}

void ColourWheel::mousePressEvent(QMouseEvent *e) { if (e->button() == Qt::LeftButton) { m_last = e->position(); m_grab = e->position().y() > disc().bottom() + 2 ? 2 : 1; } }
void ColourWheel::mouseMoveEvent(QMouseEvent *e) { if (e->buttons() & Qt::LeftButton) drag(e->position(), e->modifiers() & Qt::ShiftModifier); }
void ColourWheel::mouseDoubleClickEvent(QMouseEvent *e) { if (e->position().y() > disc().bottom() + 2) m_level = 0; else m_x = m_y = 0; m_grab = 0; update(); emit changed(m_x, m_y, m_level); }
void ColourWheel::wheelEvent(QWheelEvent *e) { e->ignore(); }

// ------------------------------------------------------------------ scopes

Scopes::Scopes(QWidget *parent) : QWidget(parent)
{
    setFixedHeight(96);
    m_waveform = QSettings().value("waveform", false).toBool();
    setToolTip(tr("Click to switch between histogram and waveform"));
}

void Scopes::setPicture(const QImage &i)
{
    if (!isVisible()) return;
    m_picture = i.width() > 256 ? i.scaledToWidth(256, Qt::FastTransformation) : i;
    update();
}

void Scopes::mousePressEvent(QMouseEvent *) { m_waveform = !m_waveform; QSettings().setValue("waveform", m_waveform); update(); }

void Scopes::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), theme::bg);
    p.setPen(theme::line);
    if (m_waveform) for (int k = 1; k < 4; ++k) p.drawLine(0, height() * k / 4, width(), height() * k / 4);
    else for (int k = 1; k < 4; ++k) p.drawLine(width() * k / 4, 0, width() * k / 4, height());
    p.drawRect(rect().adjusted(0, 0, -1, -1));
    if (m_picture.isNull()) return;
    const QImage im = m_picture.convertToFormat(QImage::Format_RGBA8888);
    if (m_waveform) {
        std::vector<int> n(size_t(im.width()) * 64 * 3);
        for (int y = 0; y < im.height(); ++y) { const uchar *s = im.constScanLine(y); for (int x = 0; x < im.width(); ++x, s += 4) for (int c = 0; c < 3; ++c) ++n[(size_t(x) * 64 + size_t(s[c] >> 2)) * 3 + size_t(c)]; }
        QImage w(im.width(), 64, QImage::Format_RGB32);
        const double k = 900.0 / im.height();
        for (int x = 0; x < w.width(); ++x) for (int v = 0; v < 64; ++v) { const int *q = &n[(size_t(x) * 64 + size_t(v)) * 3]; auto l = [&](int c) { return std::min(255, int(std::sqrt(q[c] * k) * 14)); }; w.setPixel(x, 63 - v, qRgb(l(0), l(1), l(2))); }
        p.setCompositionMode(QPainter::CompositionMode_Plus);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(QRectF(rect()).adjusted(1, 2, -1, -2), w);
        return;
    }
    std::array<std::array<double, 128>, 3> h{};
    for (int y = 0; y < im.height(); ++y) { const uchar *s = im.constScanLine(y); for (int x = 0; x < im.width(); ++x, s += 4) for (int c = 0; c < 3; ++c) h[size_t(c)][s[c] >> 1] += 1; }
    double top = 1;
    for (auto &c : h) for (int i = 2; i < 126; ++i) top = std::max(top, std::sqrt(c[size_t(i)]));
    p.setRenderHint(QPainter::Antialiasing);
    p.setCompositionMode(QPainter::CompositionMode_Screen);
    const QColor col[3] = {QColor(230, 60, 60, 190), QColor(50, 200, 90, 190), QColor(70, 110, 255, 190)};
    for (int c = 0; c < 3; ++c) {
        QPainterPath a(QPointF(0, height()));
        for (int i = 0; i < 128; ++i) a.lineTo(i / 127.0 * width(), height() - std::min(1.0, std::sqrt(h[size_t(c)][size_t(i)]) / top) * (height() - 4));
        a.lineTo(width(), height());
        p.fillPath(a, col[c]);
    }
}

} // namespace omc
