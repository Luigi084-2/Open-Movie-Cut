// SPDX-License-Identifier: GPL-3.0-or-later
#include "CurvesPanel.h"
#include "Theme.h"
#include <QContextMenuEvent>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <algorithm>
#include <cmath>

namespace omc {

static const QColor kGold(0xff, 0xd6, 0x00);
static QPolygonF diamond(QPointF c, double r) { return {{QPointF(c.x(), c.y() - r), QPointF(c.x() + r, c.y()), QPointF(c.x(), c.y() + r), QPointF(c.x() - r, c.y())}}; }

KeyButton::KeyButton(QStringList p, bool a, QWidget *parent) : QWidget(parent), params(std::move(p)), audio(a)
{
    setFixedSize(16, 18);
    setCursor(Qt::PointingHandCursor);
    setToolTip(tr("Animate: puts a key at the playhead, or removes it.\nThen move the playhead and change the setting.\nRight-click: more"));
}
void KeyButton::setState(State s) { if (s != m_state) { m_state = s; update(); } }
void KeyButton::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(!isEnabled() ? theme::line : m_state == Off ? (m_over ? theme::text : theme::dim) : kGold, 1.4));
    p.setBrush(m_state == Key ? QBrush(kGold) : Qt::NoBrush);
    p.drawPolygon(diamond(QPointF(width() / 2.0, height() / 2.0), 4.6));
}
void KeyButton::mousePressEvent(QMouseEvent *e) { if (e->button() == Qt::LeftButton) emit toggled(); }
void KeyButton::contextMenuEvent(QContextMenuEvent *e) { emit menuRequested(e->globalPos()); }

void addEaseMenu(QMenu &m, Ease now, const std::function<void(Ease)> &fn)
{
    const std::pair<Ease, QString> all[] = {{Ease::Linear, CurvesPanel::tr("Straight")}, {Ease::Smooth, CurvesPanel::tr("Smooth")}, {Ease::Hold, CurvesPanel::tr("Hold until the next key")}, {Ease::Bounce, CurvesPanel::tr("Bounce")}};
    for (auto &[e, name] : all) {
        auto *a = m.addAction(name);
        a->setCheckable(true); a->setChecked(e == now);
        QObject::connect(a, &QAction::triggered, &m, [fn, e = e] { fn(e); });
    }
}

CurvesPanel::CurvesPanel(Document *d, QWidget *parent) : QAbstractScrollArea(parent), m_doc(d)
{
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::ClickFocus);
    setMinimumWidth(170);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    connect(d, &Document::changed, this, &CurvesPanel::layout);
}

void CurvesPanel::setSelection(const QStringList &ids) { if (ids != m_ids) m_sel = {}; m_ids = ids; layout(); }

void CurvesPanel::setFrame(qint64 f)
{
    m_frame = f;
    if (isVisible() && !m_lanes.empty()) viewport()->update();
}

const Curve *CurvesPanel::curve(const Lane &l) const
{
    const Clip *c = m_doc->project().findClip(l.clip);
    if (!c) return nullptr;
    const auto i = c->curves.find(l.param);
    return i == c->curves.end() ? nullptr : &i->second;
}

void CurvesPanel::layout()
{
    if (m_drag) { viewport()->update(); return; } // the scale stays put while a key moves
    m_lanes.clear();
    constexpr double height = 92;
    double y = 0;
    for (auto &id : m_ids) {
        const Clip *c = m_doc->project().findClip(id);
        if (!c) continue;
        for (auto &p : params()) {
            const auto k = c->curves.find(QLatin1String(p.id));
            if (k == c->curves.end()) continue;
            double lo = 1e300, hi = -1e300;
            for (auto &x : k->second) { lo = std::min(lo, x.value); hi = std::max(hi, x.value); }
            const double room = std::max({(hi - lo) * .25, std::abs(hi) * .1, (p.hi - p.lo) * .004});
            m_lanes.push_back({id, p.id, &p, std::max(p.lo, lo - room), std::min(p.hi, hi + room), QRectF(10, y + 24, std::max(20, viewport()->width() - 20), height - 34)});
            if (m_lanes.back().hi <= m_lanes.back().lo) m_lanes.back().hi = m_lanes.back().lo + 1e-3;
            y += height;
        }
    }
    if (m_sel.lane >= int(m_lanes.size()) || (m_sel.lane >= 0 && (!curve(m_lanes[size_t(m_sel.lane)]) || m_sel.key >= int(curve(m_lanes[size_t(m_sel.lane)])->size())))) m_sel = {};
    verticalScrollBar()->setRange(0, std::max(0, int(y) - viewport()->height()));
    verticalScrollBar()->setPageStep(viewport()->height());
    verticalScrollBar()->setSingleStep(24);
    viewport()->update();
}

QPointF CurvesPanel::at(const Lane &l, const Clip &c, double frame, double value) const
{
    const QRectF b = l.box.translated(0, -verticalScrollBar()->value());
    return {b.left() + (frame - double(c.in)) / double(std::max<int64_t>(1, c.length - 1)) * b.width(), b.bottom() - (value - l.lo) / (l.hi - l.lo) * b.height()};
}

QPointF CurvesPanel::pointOf(const QString &param, int key) const
{
    for (auto &l : m_lanes) if (l.param == param) if (const Curve *k = curve(l); k && key < int(k->size())) return at(l, *m_doc->project().findClip(l.clip), double((*k)[size_t(key)].frame), (*k)[size_t(key)].value);
    return {};
}

CurvesPanel::Pick CurvesPanel::pick(QPointF p) const
{
    Pick best; double d = 10;
    for (size_t i = 0; i < m_lanes.size(); ++i) {
        const Curve *k = curve(m_lanes[i]);
        const Clip *c = m_doc->project().findClip(m_lanes[i].clip);
        if (!k) continue;
        for (size_t n = 0; n < k->size(); ++n) { const QPointF q = at(m_lanes[i], *c, double((*k)[n].frame), (*k)[n].value) - p; if (std::hypot(q.x(), q.y()) < d) { d = std::hypot(q.x(), q.y()); best = {int(i), int(n)}; } }
    }
    if (best.lane < 0) for (size_t i = 0; i < m_lanes.size(); ++i) if (m_lanes[i].box.adjusted(-10, -24, 10, 10).translated(0, -verticalScrollBar()->value()).contains(p)) best.lane = int(i);
    return best;
}

void CurvesPanel::change(const Lane &l, const QString &name, const std::function<void(Clip &, Curve &)> &fn)
{
    m_doc->apply(name, [&](Project &p) { if (Clip *c = p.findClip(l.clip)) if (auto i = c->curves.find(l.param); i != c->curves.end()) fn(*c, i->second); });
}

void CurvesPanel::paintEvent(QPaintEvent *)
{
    QPainter p(viewport());
    p.fillRect(viewport()->rect(), theme::panel);
    p.setRenderHint(QPainter::Antialiasing);
    if (m_lanes.empty()) {
        p.setPen(theme::dim);
        p.drawText(viewport()->rect().adjusted(16, 0, -16, 0), int(Qt::AlignCenter) | Qt::TextWordWrap, m_ids.isEmpty() ? tr("Select a clip in the timeline.") : tr("Nothing is animated yet.\n\nClick the diamond next to a setting to put a first key, move the playhead, then change the setting."));
        return;
    }
    QFont tiny = font(); tiny.setPointSizeF(tiny.pointSizeF() * .88);
    for (size_t i = 0; i < m_lanes.size(); ++i) {
        const Lane &l = m_lanes[i];
        const Clip *c = m_doc->project().findClip(l.clip);
        const Curve *k = curve(l);
        const QRectF b = l.box.translated(0, -verticalScrollBar()->value());
        if (!c || !k || b.bottom() < -20 || b.top() > viewport()->height() + 30) continue;
        const double t = double(localFrame(*c, std::clamp(m_frame, c->start, c->end() - 1)));
        p.setFont(tiny);
        p.setPen(theme::text); p.drawText(QRectF(b.left(), b.top() - 22, b.width(), 18), Qt::AlignVCenter | Qt::AlignLeft, paramText(l.p->name));
        const double x = curveAt(*k, t) * l.p->shown;
        p.setPen(kGold); p.drawText(QRectF(b.left(), b.top() - 22, b.width(), 18), Qt::AlignVCenter | Qt::AlignRight, QString::number(x, 'f', std::abs(x) < 10 ? 2 : 1) + l.p->unit);
        p.setPen(Qt::NoPen); p.setBrush(theme::bg); p.drawRoundedRect(b.adjusted(-6, -3, 6, 3), 5, 5);
        QPainterPath line;
        for (double px = b.left(); px <= b.right(); px += 2) {
            const double f = double(c->in) + (px - b.left()) / b.width() * double(std::max<int64_t>(1, c->length - 1));
            const QPointF q = at(l, *c, f, curveAt(*k, f));
            if (px == b.left()) line.moveTo(q); else line.lineTo(q);
        }
        p.save();
        p.setClipRect(b.adjusted(-6, -3, 6, 3));
        p.setPen(QPen(theme::accent, 1.8)); p.setBrush(Qt::NoBrush); p.drawPath(line);
        const double hx = at(l, *c, t, l.lo).x();
        p.setPen(QPen(theme::cyan, 1)); p.drawLine(QPointF(hx, b.top() - 3), QPointF(hx, b.bottom() + 3));
        for (size_t n = 0; n < k->size(); ++n) {
            const bool sel = m_sel.lane == int(i) && m_sel.key == int(n);
            p.setPen(QPen(theme::bg, 1.2)); p.setBrush(sel ? QColor(Qt::white) : kGold);
            p.drawPolygon(diamond(at(l, *c, double((*k)[n].frame), (*k)[n].value), sel ? 6.5 : 5.5));
        }
        p.restore();
    }
}

void CurvesPanel::mousePressEvent(QMouseEvent *e)
{
    if (e->button() != Qt::LeftButton) return;
    m_sel = pick(e->position());
    m_press = e->position();
    m_base = m_doc->project();
    if (m_sel.key >= 0) m_drag = true;
    else if (m_sel.lane >= 0) { m_seek = true; mouseMoveEvent(e); }
    viewport()->update();
}

void CurvesPanel::mouseMoveEvent(QMouseEvent *e)
{
    if (!m_drag && !m_seek) { setCursor(pick(e->position()).key >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor); return; }
    if (m_sel.lane < 0) return;
    const Lane l = m_lanes[size_t(m_sel.lane)];
    const Clip *c = m_base.findClip(l.clip);
    if (!c) return;
    const QPointF d = e->position() - m_press;
    const double perPixel = double(std::max<int64_t>(1, c->length - 1)) / l.box.width();
    if (m_seek) { emit seekRequested(c->start + std::clamp<int64_t>(std::llround((e->position().x() - l.box.left()) * perPixel), 0, c->length - 1)); return; }
    Project p = m_base;
    Curve &k = p.findClip(l.clip)->curves[l.param];
    CurveKey &x = k[size_t(m_sel.key)];
    // Shift: only in time or only in value. A key never jumps over its neighbours.
    const bool lock = e->modifiers() & Qt::ShiftModifier, inTime = !lock || std::abs(d.x()) > std::abs(d.y()), inValue = !lock || !inTime;
    const int64_t lo = m_sel.key > 0 ? k[size_t(m_sel.key) - 1].frame + 1 : INT64_MIN / 4, hi = m_sel.key + 1 < int(k.size()) ? k[size_t(m_sel.key) + 1].frame - 1 : INT64_MAX / 4;
    if (inTime) x.frame = std::clamp(x.frame + std::llround(d.x() * perPixel), (long long)lo, (long long)hi);
    if (inValue && std::abs(d.y()) > 2) x.value = std::clamp(x.value - d.y() / l.box.height() * (l.hi - l.lo), l.p->lo, l.p->hi);
    m_doc->preview(std::move(p));
}

void CurvesPanel::mouseReleaseEvent(QMouseEvent *)
{
    if (m_drag) { m_drag = false; m_doc->commit(tr("Move a key"), m_doc->project()); layout(); }
    m_seek = false;
}

void CurvesPanel::mouseDoubleClickEvent(QMouseEvent *e)
{
    const Pick s = pick(e->position());
    if (s.lane < 0 || s.key >= 0) return;
    const Lane l = m_lanes[size_t(s.lane)];
    const Clip *c = m_doc->project().findClip(l.clip);
    const int64_t f = c->start + std::clamp<int64_t>(std::llround((e->position().x() - l.box.left()) / l.box.width() * double(std::max<int64_t>(1, c->length - 1))), 0, c->length - 1);
    m_seek = false;
    m_doc->apply(tr("Add a key"), [&](Project &p) { Clip *k = p.findClip(l.clip); if (!hasKey(*k, l.param, f)) toggleKey(*k, l.param, f); });
}

void CurvesPanel::contextMenuEvent(QContextMenuEvent *e)
{
    m_sel = pick(e->pos());
    viewport()->update();
    if (m_sel.lane < 0) return;
    const Lane l = m_lanes[size_t(m_sel.lane)];
    const int n = m_sel.key;
    QMenu m;
    if (n >= 0) {
        addEaseMenu(m, (*curve(l))[size_t(n)].ease, [&](Ease x) { change(l, tr("Movement of the key"), [&](Clip &, Curve &k) { k[size_t(n)].ease = x; }); });
        m.addSeparator();
        m.addAction(tr("Delete the key"), this, [&] { const Clip *c = m_doc->project().findClip(l.clip); const int64_t f = c->start + (*curve(l))[size_t(n)].frame - c->in; m_doc->apply(tr("Delete the key"), [&](Project &p) { toggleKey(*p.findClip(l.clip), l.param, f); }); });
    }
    m.addAction(tr("Stop animating this setting"), this, [&] { m_doc->apply(tr("Stop animating this setting"), [&](Project &p) { clearCurve(*p.findClip(l.clip), l.param, m_frame); }); });
    m.exec(e->globalPos());
}

// Delete is for the chosen key first, and for the clip otherwise.
bool CurvesPanel::event(QEvent *e)
{
    if (e->type() == QEvent::ShortcutOverride && m_sel.key >= 0) if (const int k = static_cast<QKeyEvent *>(e)->key(); k == Qt::Key_Delete || k == Qt::Key_Backspace) { e->accept(); return true; }
    return QAbstractScrollArea::event(e);
}

void CurvesPanel::keyPressEvent(QKeyEvent *e)
{
    if ((e->key() != Qt::Key_Delete && e->key() != Qt::Key_Backspace) || m_sel.lane < 0 || m_sel.key < 0) return e->ignore();
    const Lane l = m_lanes[size_t(m_sel.lane)];
    const Clip *c = m_doc->project().findClip(l.clip);
    const int64_t f = c->start + (*curve(l))[size_t(m_sel.key)].frame - c->in;
    m_sel = {};
    m_doc->apply(tr("Delete the key"), [&](Project &p) { toggleKey(*p.findClip(l.clip), l.param, f); });
}

} // namespace omc
