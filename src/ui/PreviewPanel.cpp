// SPDX-License-Identifier: GPL-3.0-or-later
#include "PreviewPanel.h"
#include "Theme.h"
#include "render/Layout.h"
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSettings>
#include <QToolButton>
#include <cmath>

namespace omc {

PreviewCanvas::PreviewCanvas(Document *d, QWidget *parent) : QWidget(parent), m_doc(d)
{
    setMinimumSize(240, 135);
    setFocusPolicy(Qt::ClickFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

QRectF PreviewCanvas::target() const
{
    const auto &p = m_doc->project();
    const QSizeF s = QSizeF(p.width, p.height).scaled(QSizeF(size()) - QSizeF(16, 16), Qt::KeepAspectRatio);
    return {QPointF((width() - s.width()) / 2, (height() - s.height()) / 2), s};
}

const Clip *PreviewCanvas::active() const
{
    int t = -1;
    const Clip *c = m_doc->project().findClip(m_clip, &t);
    if (!c || !m_doc->project().tracks[size_t(t)].video || m_doc->project().tracks[size_t(t)].locked) return nullptr;
    return m_frame >= c->start && m_frame < c->end() ? c : nullptr;
}

void PreviewCanvas::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), theme::bg);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r = target();
    p.fillRect(r, Qt::black);
    if (!m_image.isNull()) p.drawImage(r, m_image);
    p.setPen(theme::line);
    p.drawRect(r.adjusted(-1, -1, 1, 1));
    if (const Clip *c = active(); c && !m_asking) // outlines of the followed objects
        for (auto &t : c->trackers) {
            if (!t.motion || m_doc->project().findMedia(c->mediaId) == nullptr) continue;
            const QSizeF s = sourceSize(m_doc->project(), *c);
            const auto k = t.motion->at(sourceSeconds(m_doc->project(), *c, m_frame));
            QTransform box; box.translate(k.x * s.width(), k.y * s.height()); box.rotateRadians(k.rotation);
            QTransform view; view.translate(r.left(), r.top()); view.scale(r.width() / m_doc->project().width, r.height() / m_doc->project().height);
            const QSizeF b(k.w * s.width(), k.h * s.height());
            p.setPen(QPen(theme::cyan, 1.5)); p.setBrush(Qt::NoBrush);
            const auto poly = (box * placement(m_doc->project(), *c, s, {m_doc->project().width, m_doc->project().height}, m_frame) * view).map(QPolygonF(QRectF(-b.width() / 2, -b.height() / 2, b.width(), b.height())));
            p.drawPolygon(poly);
            p.drawText(poly.boundingRect().topLeft() + QPointF(2, -4), t.name);
        }
    if (m_asking) {
        p.setPen(Qt::NoPen); p.setBrush(QColor(0, 0, 0, 110));
        QPainterPath veil; veil.addRect(r); QPainterPath hole; hole.addRect(m_region); p.drawPath(veil.subtracted(hole));
        p.setPen(QPen(theme::accent, 2)); p.setBrush(Qt::NoBrush); if (!m_region.isEmpty()) p.drawRect(m_region);
        p.setPen(Qt::white); QFont f = font(); f.setBold(true); p.setFont(f);
        if (m_region.isEmpty()) p.drawText(r, Qt::AlignCenter, tr("Draw a frame around the object to follow\n(Esc to cancel)"));
    }
    if (const Clip *c = active(); c && m_dragging) { // centre guides while dragging
        p.setPen(QPen(theme::cyan, 1, Qt::DashLine));
        if (std::abs(c->x) < 1e-6) p.drawLine(QPointF(r.center().x(), r.top()), QPointF(r.center().x(), r.bottom()));
        if (std::abs(c->y) < 1e-6) p.drawLine(QPointF(r.left(), r.center().y()), QPointF(r.right(), r.center().y()));
    }
}

void PreviewCanvas::askRegion(bool on) { m_asking = on; m_region = {}; setCursor(on ? Qt::CrossCursor : Qt::ArrowCursor); if (on) setFocus(); update(); }

void PreviewCanvas::keyPressEvent(QKeyEvent *e) { if (m_asking && e->key() == Qt::Key_Escape) askRegion(false); else e->ignore(); }

void PreviewCanvas::mousePressEvent(QMouseEvent *e)
{
    if (m_asking) { m_press = e->position(); m_region = {}; return; }
    if (e->button() != Qt::LeftButton || !active()) return;
    m_base = m_doc->project();
    m_press = e->position();
    m_dragging = true;
    setCursor(Qt::SizeAllCursor);
}

void PreviewCanvas::mouseMoveEvent(QMouseEvent *e)
{
    if (m_asking) { if (e->buttons() & Qt::LeftButton) { m_region = QRectF(m_press, e->position()).normalized().intersected(target()); update(); } return; }
    if (!m_dragging) { setCursor(active() ? Qt::OpenHandCursor : Qt::ArrowCursor); return; }
    const QRectF r = target();
    Project p = m_base;
    if (Clip *c = p.findClip(m_clip)) {
        const QPointF d = e->position() - m_press;
        c->x += d.x() / r.width(); c->y += d.y() / r.height();
        if (std::abs(c->x) * r.width() < 7) c->x = 0;
        if (std::abs(c->y) * r.height() < 7) c->y = 0;
        m_doc->preview(std::move(p));
    }
}

void PreviewCanvas::mouseReleaseEvent(QMouseEvent *)
{
    if (m_asking) {
        const QRectF r = target(), g = m_region;
        if (g.width() < 6 || g.height() < 6) return;
        askRegion(false);
        emit regionDrawn({(g.left() - r.left()) / r.width(), (g.top() - r.top()) / r.height(), g.width() / r.width(), g.height() / r.height()});
        return;
    }
    if (!m_dragging) return;
    m_dragging = false;
    unsetCursor();
    m_doc->commit(tr("Move picture"), m_doc->project());
    update();
}

void PreviewCanvas::wheelEvent(QWheelEvent *e)
{
    if (!active() || m_dragging) return e->ignore();
    const double k = std::pow(1.0008, e->angleDelta().y());
    m_doc->apply(tr("Resize picture"), [&](Project &p) { auto *c = p.findClip(m_clip); c->scale = std::clamp(c->scale * k, 0.01, 20.0); }, "wheel" + m_clip);
}

void LevelMeter::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(QRect(0, 2, width(), 5), theme::raised);
    p.fillRect(QRect(0, 9, width(), 5), theme::raised);
    QLinearGradient g(0, 0, width(), 0);
    g.setColorAt(0, QColor(0x1d, 0xe9, 0xb6)); g.setColorAt(0.75, QColor(0xff, 0xd6, 0x00)); g.setColorAt(1, theme::pink);
    auto w = [&](float v) { return v <= 0 ? 0.0 : std::clamp(1 + 20 * std::log10(double(v)) / 48, 0.0, 1.0) * width(); };
    p.fillRect(QRectF(0, 2, w(m_l), 5), g);
    p.fillRect(QRectF(0, 9, w(m_r), 5), g);
}

PreviewPanel::PreviewPanel(Document *d, Playback *play, QWidget *parent) : QWidget(parent), m_doc(d), m_play(play)
{
    m_canvas = new PreviewCanvas(d);
    m_time = new QLabel;
    QFont mono("monospace"); mono.setStyleHint(QFont::Monospace); mono.setBold(true);
    m_time->setFont(mono);
    auto button = [&](const char *ic, const QString &tip, auto fn) {
        auto *b = new QToolButton;
        b->setIcon(theme::icon(ic)); b->setIconSize({20, 20}); b->setToolTip(tip); b->setFocusPolicy(Qt::NoFocus);
        connect(b, &QToolButton::clicked, this, fn);
        return b;
    };
    auto *quality = new QComboBox;
    quality->addItem(tr("Full"), 0); quality->addItem("1080p", 1080); quality->addItem("720p", 720); quality->addItem("540p", 540); quality->addItem("360p", 360);
    quality->setToolTip(tr("Preview quality (the export is always full quality)"));
    quality->setFocusPolicy(Qt::NoFocus);
    quality->setCurrentIndex(std::max(0, quality->findData(QSettings().value("previewHeight", 720))));
    connect(quality, &QComboBox::currentIndexChanged, this, [this, quality] {
        QSettings().setValue("previewHeight", quality->currentData());
        m_play->setPreviewHeight(quality->currentData().toInt());
    });
    play->setPreviewHeight(quality->currentData().toInt());
    auto *meter = new LevelMeter;
    m_playButton = button("play", tr("Play / pause (Space)"), [this] { m_play->toggle(); });
    m_playButton->setIconSize({26, 26});
    auto *bar = new QHBoxLayout;
    bar->setContentsMargins(10, 2, 10, 8);
    auto *left = new QHBoxLayout, *right = new QHBoxLayout;
    left->addWidget(m_time); left->addStretch();
    right->addStretch(); right->addWidget(meter); right->addSpacing(8); right->addWidget(quality);
    bar->addLayout(left, 1);
    bar->addWidget(button("start", tr("Go to start (Home)"), [this] { m_play->seek(0); }));
    bar->addWidget(button("prev", tr("Previous frame (Left)"), [this] { emit stepRequested(-1); }));
    bar->addWidget(m_playButton);
    bar->addWidget(button("next", tr("Next frame (Right)"), [this] { emit stepRequested(1); }));
    bar->addWidget(button("end", tr("Go to end (End)"), [this] { m_play->seek(m_doc->project().duration()); }));
    bar->addLayout(right, 1);
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->addWidget(m_canvas, 1);
    v->addLayout(bar);
    connect(play, &Playback::frameReady, m_canvas, [this](const QImage &i, qint64) { m_canvas->setImage(i); });
    connect(play, &Playback::positionChanged, this, [this](qint64 f) { m_canvas->setFrame(f); updateTime(); });
    connect(play, &Playback::playingChanged, this, [this](bool on) { m_playButton->setIcon(theme::icon(on ? "pause" : "play")); });
    connect(play, &Playback::levels, meter, &LevelMeter::set);
    connect(d, &Document::changed, this, &PreviewPanel::updateTime);
    updateTime();
}

void PreviewPanel::updateTime()
{
    const auto &p = m_doc->project();
    m_time->setText(QString("<span style='color:%1'>%2</span> <span style='color:%3'>/ %4</span>")
        .arg(theme::accent.name(), timecode(m_play->position(), p.fps), theme::dim.name(), timecode(p.duration(), p.fps)));
}

} // namespace omc
