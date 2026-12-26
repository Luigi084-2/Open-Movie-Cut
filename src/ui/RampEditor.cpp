// SPDX-License-Identifier: GPL-3.0-or-later
#include "RampEditor.h"
#include "Theme.h"
#include "core/Edit.h"
#include "core/Retime.h"
#include "render/FrameGen.h"
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <cmath>

namespace omc {

static constexpr double kLow = 0.05, kHigh = 10; // speeds shown

RampEditor::RampEditor(Document *d, QWidget *parent) : QWidget(parent), m_doc(d)
{
    setFixedHeight(128);
    setMouseTracking(true);
    setToolTip(tr("Speed along the clip. Double-click: add a point. Drag it: up is faster. Right-click: remove it."));
}

void RampEditor::setClip(const QString &id) { if (id != m_id) { m_id = id; m_drag = -1; } update(); }

const Clip *RampEditor::clip() const { const Clip *c = m_doc->project().findClip(m_id); return c && edit::canRetime(m_doc->project(), *c) ? c : nullptr; }

RampEditor::View RampEditor::view(const Clip &c) const
{
    const Retime r(c);
    return {QRectF(rect()).adjusted(34, 6, -6, -6), r.source(double(c.in)), std::max(r.source(double(c.in)) + 1, r.source(double(c.in + c.length))), c.speed};
}

QPointF RampEditor::place(const View &v, double s, double value) const
{
    const double y = std::log(std::clamp(value * v.speed, kLow, kHigh) / kLow) / std::log(kHigh / kLow);
    return {v.area.left() + (s - v.from) / (v.to - v.from) * v.area.width(), v.area.bottom() - y * v.area.height()};
}

QPointF RampEditor::pointOf(int key) const
{
    const Clip *c = clip();
    return c && key < int(c->ramp.size()) ? place(m_drag >= 0 ? m_view : view(*c), double(c->ramp[size_t(key)].frame), c->ramp[size_t(key)].value) : QPointF();
}

int RampEditor::keyAt(QPointF at) const
{
    const Clip *c = clip();
    for (int i = 0; c && i < int(c->ramp.size()); ++i) { const QPointF d = pointOf(i) - at; if (std::hypot(d.x(), d.y()) < 9) return i; }
    return -1;
}

void RampEditor::smoothen(Project &p, const QStringList &ids)
{
    if (!FrameGen::available()) return;
    for (auto &id : edit::withLinked(p, ids)) {
        Clip *c = p.findClip(id);
        const auto *m = c ? p.findMedia(c->mediaId) : nullptr;
        if (!m || m->kind != MediaKind::Video || c->fill != Fill::Repeat) continue;
        double slow = c->speed;
        for (auto &k : c->ramp) slow = std::min(slow, c->speed * k.value);
        if (slow < 1) c->fill = Fill::Generate;
    }
}

Project RampEditor::with(const Project &base, const Curve &ramp) const
{
    Project p = base;
    edit::setRamp(p, {m_id}, ramp);
    if (const Clip *was = base.findClip(m_id); was && was->ramp.empty()) smoothen(p, {m_id});
    return p;
}

void RampEditor::mousePressEvent(QMouseEvent *e)
{
    const Clip *c = clip();
    if (!c) return;
    const int k = keyAt(e->position());
    if (e->button() == Qt::RightButton) {
        if (k < 0) return;
        Curve r = c->ramp;
        r.erase(r.begin() + k);
        m_doc->commit(tr("Variable speed"), with(m_doc->project(), r));
        return;
    }
    if (e->button() != Qt::LeftButton) return;
    if (k >= 0) { m_drag = k; m_base = m_doc->project(); m_view = view(*c); return; }
    const View v = view(*c); // elsewhere: shows that moment
    const double s = v.from + std::clamp((e->position().x() - v.area.left()) / v.area.width(), 0.0, 1.0) * (v.to - v.from);
    emit seekRequested(std::clamp<int64_t>(std::llround(Retime(*c).local(s)) - c->in + c->start, c->start, c->end() - 1));
}

void RampEditor::mouseMoveEvent(QMouseEvent *e)
{
    if (m_drag < 0) { setCursor(keyAt(e->position()) >= 0 ? Qt::SizeAllCursor : Qt::ArrowCursor); return; }
    const Clip *c = m_base.findClip(m_id);
    if (!c || m_drag >= int(c->ramp.size())) return;
    Curve r = c->ramp;
    const size_t i = size_t(m_drag);
    const double x = std::clamp((e->position().x() - m_view.area.left()) / m_view.area.width(), 0.0, 1.0), y = std::clamp((m_view.area.bottom() - e->position().y()) / m_view.area.height(), 0.0, 1.0);
    int64_t s = std::llround(m_view.from + x * (m_view.to - m_view.from));
    if (i) s = std::max(s, r[i - 1].frame + 1);
    if (i + 1 < r.size()) s = std::min(s, r[i + 1].frame - 1);
    double v = kLow * std::pow(kHigh / kLow, y);
    for (double snap : {.1, .25, .5, 1.0, 2.0, 4.0}) if (std::abs(std::log(v / snap)) < .05) v = snap;
    r[i].frame = s; r[i].value = v / m_view.speed;
    m_doc->preview(with(m_base, r));
}

void RampEditor::mouseReleaseEvent(QMouseEvent *)
{
    if (m_drag < 0) return;
    m_drag = -1;
    m_doc->commit(tr("Variable speed"), m_doc->project());
    m_base = {};
}

void RampEditor::mouseDoubleClickEvent(QMouseEvent *e)
{
    const Clip *c = clip();
    if (!c || e->button() != Qt::LeftButton || keyAt(e->position()) >= 0) return;
    m_drag = -1;
    const View v = view(*c);
    const double w = v.to - v.from, s = v.from + std::clamp((e->position().x() - v.area.left()) / v.area.width(), 0.0, 1.0) * w;
    const double value = kLow * std::pow(kHigh / kLow, std::clamp((v.area.bottom() - e->position().y()) / v.area.height(), 0.0, 1.0)) / v.speed;
    Curve r = c->ramp;
    const int64_t at = std::llround(s);
    if (r.empty()) { // the first one: a moment at that speed, the rest as before
        const int64_t by = std::max<int64_t>(2, std::llround(w * .12));
        r = {{at - by, 1}, {at, value}, {at + by, 1}};
    } else { std::erase_if(r, [&](auto &k) { return k.frame == at; }); r.push_back({at, value}); }
    m_doc->commit(tr("Variable speed"), with(m_doc->project(), r));
}

void RampEditor::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen); p.setBrush(theme::bg); p.drawRoundedRect(rect(), 5, 5);
    const Clip *c = clip();
    if (!c) return;
    const View v = m_drag >= 0 ? m_view : view(*c);
    QFont f = font(); f.setPixelSize(9); p.setFont(f);
    for (double k : {.1, .25, .5, 1.0, 2.0, 4.0}) {
        const double y = place(v, v.from, k / v.speed).y();
        p.setPen(QPen(theme::line, 1, k == 1 ? Qt::SolidLine : Qt::DotLine)); p.drawLine(QPointF(v.area.left(), y), QPointF(v.area.right(), y));
        p.setPen(theme::dim); p.drawText(QRectF(0, y - 7, 31, 14), Qt::AlignRight | Qt::AlignVCenter, QString("%1%").arg(k * 100));
    }
    QPainterPath line;
    for (int i = 0; i <= 120; ++i) { const double s = v.from + (v.to - v.from) * i / 120; const QPointF q = place(v, s, rampAt(c->ramp, s)); if (i) line.lineTo(q); else line.moveTo(q); }
    QPainterPath under = line; under.lineTo(v.area.bottomRight()); under.lineTo(v.area.bottomLeft()); under.closeSubpath();
    QColor soft = theme::accent; soft.setAlpha(38);
    p.fillPath(under, soft);
    p.setPen(QPen(theme::accent, 2)); p.setBrush(Qt::NoBrush); p.drawPath(line);
    if (m_frame >= c->start && m_frame < c->end()) { const double x = place(v, Retime(*c).source(double(c->in + m_frame - c->start)), 1).x(); p.setPen(QPen(Qt::white, 1)); p.drawLine(QPointF(x, v.area.top()), QPointF(x, v.area.bottom())); }
    p.setPen(QPen(theme::bg, 1.5)); p.setBrush(Qt::white);
    for (size_t i = 0; i < c->ramp.size(); ++i) { const QPointF q = place(v, double(c->ramp[i].frame), c->ramp[i].value); if (q.x() > v.area.left() - 5 && q.x() < v.area.right() + 5) p.drawEllipse(q, 5, 5); }
}

} // namespace omc
