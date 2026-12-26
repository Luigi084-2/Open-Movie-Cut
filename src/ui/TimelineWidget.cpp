// SPDX-License-Identifier: GPL-3.0-or-later
#include "TimelineWidget.h"
#include "core/Retime.h"
#include "render/Drawing.h"
#include "core/Curves.h"
#include <set>
#include "EffectsPanel.h"
#include "Theme.h"
#include "media/AssetCache.h"
#include "media/Media.h"
#include <QApplication>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <cmath>

namespace omc {
using namespace theme;

TimelineWidget::TimelineWidget(Document *d, AssetCache *a, QWidget *parent) : QAbstractScrollArea(parent), m_doc(d), m_assets(a)
{
    setFrameShape(NoFrame);
    setAcceptDrops(true);
    viewport()->setAcceptDrops(true);
    viewport()->setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setMinimumHeight(180);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    connect(d, &Document::changed, this, [this] {
        const auto before = m_selection.size();
        m_selection.removeIf([this](const QString &id) { return !m_doc->project().findClip(id); });
        updateBars();
        viewport()->update();
        if (m_selection.size() != before || m_mode == Mode::None) emit selectionChanged();
    });
    connect(a, &AssetCache::updated, viewport(), QOverload<>::of(&QWidget::update));
    updateBars();
}

double TimelineWidget::xOf(double f) const { return kHeader + f * m_ppf - horizontalScrollBar()->value(); }
int64_t TimelineWidget::frameAt(double x) const { return std::max<int64_t>(0, std::llround((x - kHeader + horizontalScrollBar()->value()) / m_ppf)); }

int TimelineWidget::trackTop(int track) const
{
    int y = kRuler + 4 - verticalScrollBar()->value();
    const auto &ts = m_doc->project().tracks;
    for (int i = 0; i < track; ++i) y += trackHeight(ts[size_t(i)]) + kGap;
    return y;
}

int TimelineWidget::trackAt(int y) const
{
    const auto &ts = m_doc->project().tracks;
    int top = trackTop(0);
    for (size_t i = 0; i < ts.size(); ++i) {
        const int h = trackHeight(ts[i]);
        if (y >= top && y < top + h + kGap) return int(i);
        top += h + kGap;
    }
    return -1;
}

int TimelineWidget::nthTrackAt(int y, bool video) const
{
    const auto &p = m_doc->project();
    int count = 0;
    for (auto &t : p.tracks) count += t.video == video;
    const int t = trackAt(y);
    if (t < 0) return (y < trackTop(0)) == video ? count : 0; // beyond the outermost track: a new one
    return p.tracks[size_t(t)].video == video ? edit::nthOfTrack(p, t) : 0;
}

void TimelineWidget::updateBars()
{
    const auto &p = m_doc->project();
    const int w = viewport()->width() - kHeader;
    const double content = double(p.duration()) * m_ppf + w * 0.6;
    horizontalScrollBar()->setRange(0, std::max(0, int(std::min(content - w, 2e9))));
    horizontalScrollBar()->setPageStep(w); horizontalScrollBar()->setSingleStep(40);
    int h = 12;
    for (auto &t : p.tracks) h += trackHeight(t) + kGap;
    const int vh = viewport()->height() - kRuler;
    verticalScrollBar()->setRange(0, std::max(0, h - vh));
    verticalScrollBar()->setPageStep(vh);
}

void TimelineWidget::setPlayhead(qint64 f)
{
    if (f == m_playhead) return;
    m_playhead = f;
    const double x = xOf(double(f));
    if (m_mode == Mode::None && (x > viewport()->width() - 20 || x < kHeader)) // page along with playback
        horizontalScrollBar()->setValue(int(double(f) * m_ppf - (viewport()->width() - kHeader) * 0.1));
    viewport()->update();
}

void TimelineWidget::setTool(Tool t) { m_tool = t; m_razorX = -1; updateCursor(viewport()->mapFromGlobal(QCursor::pos())); viewport()->update(); }

void TimelineWidget::select(const QStringList &ids) { m_selection = ids; m_transition = {}; viewport()->update(); emit selectionChanged(); }

void TimelineWidget::zoomAt(double k, double x)
{
    const double f = (x - kHeader + horizontalScrollBar()->value()) / m_ppf;
    m_ppf = std::clamp(m_ppf * k, 0.002, 60.0);
    updateBars();
    horizontalScrollBar()->setValue(int(f * m_ppf - (x - kHeader)));
    viewport()->update();
}

void TimelineWidget::zoomToFit()
{
    const auto d = m_doc->project().duration();
    if (d <= 0) return;
    m_ppf = std::clamp((viewport()->width() - kHeader - 40.0) / double(d), 0.002, 60.0);
    updateBars();
    horizontalScrollBar()->setValue(0);
    viewport()->update();
}

QRect TimelineWidget::headerButton(int track, int n) const
{
    const int h = trackHeight(m_doc->project().tracks[size_t(track)]);
    return {kHeader - 62 + n * 27, trackTop(track) + h / 2 - 12, 24, 24};
}

TimelineWidget::Hit TimelineWidget::hitTest(const QPoint &pt) const
{
    Hit h;
    if (pt.x() < kHeader || pt.y() < kRuler) return h;
    h.track = trackAt(pt.y());
    if (h.track < 0) return h;
    const auto &t = m_doc->project().tracks[size_t(h.track)];
    for (auto &c : t.clips) {
        const double a = xOf(double(c.start)), b = xOf(double(c.end()));
        if (pt.x() < a || pt.x() >= b) continue;
        h.clip = &c;
        h.zone = Mode::Move;
        const double w = b - a;
        if (w > 34 && pt.y() - trackTop(h.track) < 13) { // fade handles along the top edge
            if (std::abs(pt.x() - xOf(double(c.start + c.fadeIn))) < 8) { h.zone = Mode::FadeL; return h; }
            if (std::abs(pt.x() - xOf(double(c.end() - c.fadeOut))) < 8) { h.zone = Mode::FadeR; return h; }
        }
        const double edge = std::min(7.0, w / 4);
        if (pt.x() - a < edge) h.zone = Mode::TrimL;
        else if (b - pt.x() < edge) h.zone = Mode::TrimR;
        break;
    }
    return h;
}

QRectF TimelineWidget::transitionRect(int track, size_t i, edit::Edge e) const
{
    const auto &t = m_doc->project().tracks[size_t(track)];
    const auto s = edit::transitionSpan(t, i, e);
    if (!s.valid()) return {};
    const double h = trackHeight(t), bh = std::min(24.0, h * 0.42), a = xOf(double(s.start)), w = std::max(10.0, double(s.length) * m_ppf);
    return {a + (double(s.length) * m_ppf - w) / 2, trackTop(track) + 17 + (h - 17 - bh) / 2, w, bh};
}

bool TimelineWidget::hitTransition(const QPoint &pt, QString &clip, edit::Edge &edge, Mode &m) const
{
    const int t = pt.x() < kHeader || pt.y() < kRuler ? -1 : trackAt(pt.y());
    if (t < 0) return false;
    const auto &cs = m_doc->project().tracks[size_t(t)].clips;
    for (size_t i = 0; i < cs.size(); ++i) for (auto e : {edit::Edge::Left, edit::Edge::Right}) {
        const QRectF r = transitionRect(t, i, e);
        if (r.isNull() || !r.adjusted(-3, 0, 3, 0).contains(pt)) continue;
        clip = cs[i].id; edge = e;
        const double g = std::min(6.0, r.width() / 4);
        m = pt.x() < r.left() + g ? Mode::TransL : pt.x() > r.right() - g ? Mode::TransR : Mode::TransBody;
        return true;
    }
    return false;
}

void TimelineWidget::updateCursor(const QPoint &pt)
{
    { QString c; edit::Edge e; Mode m; if (m_tool == Tool::Select && hitTransition(pt, c, e, m)) { viewport()->setCursor(m == Mode::TransBody ? Qt::PointingHandCursor : Qt::SizeHorCursor); return; } }
    Qt::CursorShape s = Qt::ArrowCursor;
    const Hit h = hitTest(pt);
    if (m_tool == Tool::Razor && h.clip) s = Qt::SplitHCursor;
    else if (h.zone == Mode::TrimL || h.zone == Mode::TrimR) s = Qt::SizeHorCursor;
    else if (h.zone == Mode::FadeL || h.zone == Mode::FadeR) s = Qt::PointingHandCursor;
    viewport()->setCursor(s);
}

// ------------------------------------------------------------------ mouse

void TimelineWidget::mousePressEvent(QMouseEvent *e)
{
    const QPoint pt = e->pos();
    m_press = m_last = pt;
    m_moved = m_collapseOnRelease = false;
    m_pressFrame = frameAt(pt.x());
    if (e->button() == Qt::MiddleButton) { m_mode = Mode::Pan; viewport()->setCursor(Qt::ClosedHandCursor); return; }
    if (e->button() != Qt::LeftButton) return;
    if (pt.x() < kHeader && pt.y() >= kRuler) {
        const int t = trackAt(pt.y());
        if (t >= 0) for (int n = 0; n < 2; ++n)
            if (headerButton(t, n).contains(pt))
                m_doc->apply(n ? tr("Lock track") : tr("Mute track"), [&](Project &p) { auto &tr = p.tracks[size_t(t)]; auto &v = n ? tr.locked : tr.muted; v = !v; });
        return;
    }
    if (pt.y() < kRuler) { m_mode = Mode::Scrub; emit seekRequested(m_pressFrame); return; }
    const Hit h = hitTest(pt);
    if (h.track >= 0 && m_doc->project().tracks[size_t(h.track)].locked) return;
    if (QString c; m_tool == Tool::Select && hitTransition(pt, c, m_transition.edge, m_mode)) {
        const auto edge = m_transition.edge;
        const Mode mode = m_mode;
        m_mode = Mode::None;
        select({c});
        m_transition = {c, edge};
        m_mode = mode; m_dragId = c; m_base = m_doc->project();
        return;
    }
    if (!h.clip) {
        if (!(e->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier))) select({});
        m_mode = Mode::Rubber;
        m_rubber = {};
        return;
    }
    const QString id = h.clip->id;
    if (m_tool == Tool::Razor) {
        int64_t f = m_pressFrame;
        if (m_snap) f = edit::snap(m_doc->project(), f, tolerance() / 2, {id}, m_playhead);
        m_doc->apply(tr("Cut"), [&](Project &p) { edit::split(p, {id}, f); });
        return;
    }
    // Alt picks a single clip out of a linked video + audio pair.
    const QStringList group = e->modifiers() & Qt::AltModifier ? QStringList{id} : edit::picked(m_doc->project(), id);
    if (e->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier)) {
        QStringList s = m_selection;
        const bool on = s.contains(id);
        for (auto &g : group) { s.removeAll(g); if (!on) s << g; }
        select(s);
        if (on) return;
    } else if (!m_selection.contains(id)) select(group);
    else m_collapseOnRelease = true;
    m_mode = h.zone;
    m_dragId = id;
    m_base = m_doc->project();
    m_dragVideo = m_base.tracks[size_t(h.track)].video;
    m_dragNth = edit::nthOfTrack(m_base, h.track);
}

void TimelineWidget::mouseMoveEvent(QMouseEvent *e)
{
    const QPoint pt = e->pos();
    if (m_mode == Mode::None) {
        updateCursor(pt);
        const int rx = m_tool == Tool::Razor && hitTest(pt).clip ? pt.x() : -1;
        if (rx != m_razorX) { m_razorX = rx; viewport()->update(); }
        return;
    }
    if (!m_moved && (pt - m_press).manhattanLength() < QApplication::startDragDistance() / 2 + 1) return;
    m_moved = true;
    // Dragging against an edge scrolls.
    if (m_mode != Mode::Pan) {
        if (pt.x() > viewport()->width() - 12) horizontalScrollBar()->setValue(horizontalScrollBar()->value() + 18);
        else if (pt.x() < kHeader + 6) horizontalScrollBar()->setValue(horizontalScrollBar()->value() - 18);
    }
    const int64_t f = frameAt(pt.x());
    const bool snapOn = m_snap != bool(e->modifiers() & Qt::ShiftModifier); // Shift inverts the magnet
    m_snapLine = -1;
    bool hit = false;
    switch (m_mode) {
    case Mode::Scrub: emit seekRequested(f); break;
    case Mode::Pan: {
        const QPoint d = pt - m_last;
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() - d.x());
        verticalScrollBar()->setValue(verticalScrollBar()->value() - d.y());
        break;
    }
    case Mode::Move: {
        const Clip *c = m_base.findClip(m_dragId);
        int64_t df = f - m_pressFrame;
        if (snapOn) {
            bool h1 = false, h2 = false;
            const auto ignore = edit::withLinked(m_base, m_selection);
            const int64_t a = edit::snap(m_base, c->start + df, tolerance(), ignore, m_playhead, &h1);
            const int64_t b = edit::snap(m_base, c->end() + df, tolerance(), ignore, m_playhead, &h2);
            const int64_t da = a - c->start - df, db = b - c->end() - df;
            if (h1 && (!h2 || std::abs(da) <= std::abs(db))) { df += da; m_snapLine = a; }
            else if (h2) { df += db; m_snapLine = b; }
        }
        // Only the grabbed kind changes track: moving a picture up must not make its
        // sound land on the music track.
        const int t = trackAt(pt.y());
        int dn = 0;
        if (t < 0 || m_doc->project().tracks[size_t(t)].video == m_dragVideo) dn = nthTrackAt(pt.y(), m_dragVideo) - m_dragNth;
        Project p = m_base;
        edit::move(p, m_selection, df, m_dragVideo ? dn : 0, m_dragVideo ? 0 : dn);
        m_doc->preview(std::move(p));
        break;
    }
    case Mode::TrimL: case Mode::TrimR: {
        const auto edge = m_mode == Mode::TrimL ? edit::Edge::Left : edit::Edge::Right;
        const int64_t t = snapOn ? edit::snap(m_base, f, tolerance(), edit::withLinked(m_base, {m_dragId}), m_playhead, &hit) : f;
        if (hit) m_snapLine = t;
        Project p = m_base;
        edit::trim(p, m_dragId, edge, t);
        m_doc->preview(std::move(p));
        break;
    }
    case Mode::FadeL: case Mode::FadeR: {
        Project p = m_base;
        const Clip *c = p.findClip(m_dragId);
        if (m_mode == Mode::FadeL) edit::setFade(p, m_dragId, edit::Edge::Left, f - c->start);
        else edit::setFade(p, m_dragId, edit::Edge::Right, c->end() - f);
        m_doc->preview(std::move(p));
        break;
    }
    case Mode::TransL: case Mode::TransR: {
        int t = -1;
        const Clip *c = m_base.findClip(m_dragId, &t);
        const auto &cs = m_base.tracks[size_t(t)].clips;
        const auto s = edit::transitionSpan(m_base.tracks[size_t(t)], size_t(c - cs.data()), m_transition.edge);
        const int64_t d = m_mode == Mode::TransL ? s.start - f : f - s.start - s.length; // outwards = longer
        const int64_t n = std::max<int64_t>(2, s.length + (s.cut ? 2 * d : d));
        Project p = m_base;
        edit::setTransition(p, m_dragId, m_transition.edge, m_transition.edge == edit::Edge::Left ? c->in_.type : c->out_.type, n);
        m_doc->preview(std::move(p));
        break;
    }
    case Mode::Rubber: {
        m_rubber = QRect(m_press, pt).normalized();
        QStringList ids;
        const auto &ts = m_doc->project().tracks;
        for (size_t t = 0; t < ts.size(); ++t) {
            if (ts[t].locked) continue;
            const int top = trackTop(int(t)), h = trackHeight(ts[t]);
            for (auto &c : ts[t].clips)
                if (QRectF(xOf(double(c.start)), top, double(c.length) * m_ppf, h).intersects(m_rubber)) ids << c.id;
        }
        ids = edit::withLinked(m_doc->project(), ids);
        if (ids != m_selection) select(ids);
        break;
    }
    default: break;
    }
    m_last = pt;
    viewport()->update();
}

void TimelineWidget::endDrag(bool keep)
{
    const Mode m = m_mode;
    m_mode = Mode::None;
    m_snapLine = -1;
    m_rubber = {};
    if (m == Mode::Move || m == Mode::TrimL || m == Mode::TrimR || m == Mode::FadeL || m == Mode::FadeR || m == Mode::TransL || m == Mode::TransR) {
        if (!keep || !m_moved) m_doc->cancelPreview();
        else m_doc->commit(m == Mode::Move ? tr("Move") : m == Mode::TrimL || m == Mode::TrimR ? tr("Trim") : m == Mode::FadeL || m == Mode::FadeR ? tr("Fade") : tr("Transition"), m_doc->project());
    }
    viewport()->update();
}

void TimelineWidget::mouseReleaseEvent(QMouseEvent *e)
{
    const bool collapse = m_collapseOnRelease && !m_moved;
    const QString id = m_dragId;
    endDrag(true);
    if (collapse) select(edit::withLinked(m_doc->project(), {id}));
    updateCursor(e->pos());
}

void TimelineWidget::keyPressEvent(QKeyEvent *e)
{
    if (e->key() == Qt::Key_Escape && m_mode != Mode::None) { endDrag(false); return; }
    if (e->key() == Qt::Key_Escape) { select({}); return; }
    e->ignore(); // arrows belong to the main window shortcuts
}

void TimelineWidget::leaveEvent(QEvent *) { if (m_razorX >= 0) { m_razorX = -1; viewport()->update(); } }

void TimelineWidget::wheelEvent(QWheelEvent *e)
{
    const QPoint d = e->angleDelta();
    const int v = d.y() ? d.y() : d.x();
    if (e->modifiers() & Qt::ControlModifier) zoomAt(std::pow(1.0015, v), std::max<double>(kHeader, e->position().x()));
    else if (e->modifiers() & Qt::AltModifier) { m_vscale = std::clamp(m_vscale * std::pow(1.001, v), 0.6, 2.6); updateBars(); viewport()->update(); }
    else if ((e->modifiers() & Qt::ShiftModifier) || d.x()) horizontalScrollBar()->setValue(horizontalScrollBar()->value() - v);
    else if (verticalScrollBar()->maximum() > 0 && e->position().x() < kHeader) verticalScrollBar()->setValue(verticalScrollBar()->value() - v / 2);
    else if (verticalScrollBar()->maximum() > 0) verticalScrollBar()->setValue(verticalScrollBar()->value() - v / 2);
    else horizontalScrollBar()->setValue(horizontalScrollBar()->value() - v);
    e->accept();
}

void TimelineWidget::mouseDoubleClickEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton && m_tool == Tool::Select) if (const Hit h = hitTest(e->pos()); h.clip) emit clipOpened(h.clip->id);
}

void TimelineWidget::contextMenuEvent(QContextMenuEvent *e)
{
    const Hit h = hitTest(e->pos());
    if (h.clip && !m_selection.contains(h.clip->id)) select(edit::picked(m_doc->project(), h.clip->id));
    emit contextMenuRequested(e->globalPos());
}

// ------------------------------------------------------------------ drops

void TimelineWidget::dragEnterEvent(QDragEnterEvent *e)
{
    const auto *m = e->mimeData();
    m_dropMedia.clear();
    m_dropFiles = false;
    m_dropEffect = m->hasFormat(kEffectMime) ? QString::fromUtf8(m->data(kEffectMime)) : QString();
    m_dropClip.clear();
    if (!m_dropEffect.isEmpty()) { e->acceptProposedAction(); return; }
    if (m->hasFormat(kMediaMime)) m_dropMedia = QString::fromUtf8(m->data(kMediaMime)).split('\n', Qt::SkipEmptyParts);
    else for (auto &u : m->urls()) m_dropFiles |= u.isLocalFile();
    if (m_dropMedia.isEmpty() && !m_dropFiles) return;
    m_dropActive = true;
    m_dropBase = m_doc->project();
    e->acceptProposedAction();
}

void TimelineWidget::dragMoveEvent(QDragMoveEvent *e)
{
    const QPoint pt = e->position().toPoint();
    if (!m_dropEffect.isEmpty()) { // an effect looks for a clip, a transition for its nearest end
        const Hit h = hitTest(pt);
        const bool audioFx = m_dropEffect.startsWith("sound:");
        const Clip *c = h.clip;
        // Particles are a clip of their own; an effect dropped beside the clips becomes a layer.
        const bool particles = m_dropEffect.startsWith("particles:") || m_dropEffect.startsWith("shape:") || (m_dropEffect.startsWith("text:") && !(c && c->kind == ClipKind::Title)); // a text gives its style to a title
        if (particles || (!c && m_dropEffect.startsWith("fx:"))) {
            const int t = trackAt(pt.y());
            const bool video = t < 0 ? pt.y() < trackTop(0) : m_doc->project().tracks[size_t(t)].video;
            m_dropClip.clear(); m_dropFrame = frameAt(std::max(pt.x(), kHeader)); m_dropNth = video ? nthTrackAt(pt.y(), true) : 1; m_dropFree = true;
            e->accept();
            viewport()->update();
            return;
        }
        m_dropFree = false;
        if (c && !m_dropEffect.startsWith("transition:") && m_doc->project().tracks[size_t(h.track)].video == audioFx) { // its other half
            const auto group = edit::withLinked(m_doc->project(), {c->id});
            c = nullptr;
            for (auto &id : group) { int t = -1; const Clip *k = m_doc->project().findClip(id, &t); if (m_doc->project().tracks[size_t(t)].video != audioFx) c = k; }
        }
        m_dropClip = c ? c->id : QString();
        m_dropRight = c && pt.x() > (xOf(double(c->start)) + xOf(double(c->end()))) / 2;
        e->setAccepted(c);
        viewport()->update();
        return;
    }
    int64_t f = frameAt(std::max(pt.x(), kHeader));
    m_snapLine = -1;
    bool hit = false;
    if (m_snap) f = edit::snap(m_dropBase, f, tolerance(), {}, m_playhead, &hit);
    if (hit) m_snapLine = f;
    const int t = trackAt(pt.y());
    const bool video = t < 0 ? pt.y() < trackTop(0) : m_doc->project().tracks[size_t(t)].video;
    const int nth = nthTrackAt(pt.y(), video);
    if (f != m_dropFrame || nth != m_dropNth || m_doc->project() == m_dropBase) {
        m_dropFrame = f; m_dropNth = nth;
        if (!m_dropMedia.isEmpty()) { // real clips, shown live where they would land
            Project p = m_dropBase;
            int64_t at = f;
            for (auto &id : m_dropMedia) {
                const auto ids = edit::addMedia(p, id, at, nth);
                if (!ids.isEmpty()) at = p.findClip(ids.first())->end();
            }
            m_doc->preview(std::move(p));
        }
        viewport()->update();
    }
    e->acceptProposedAction();
}

void TimelineWidget::dragLeaveEvent(QDragLeaveEvent *)
{
    m_dropEffect.clear(); m_dropClip.clear(); m_dropFree = false;
    m_dropActive = false;
    m_snapLine = -1;
    m_doc->cancelPreview();
    viewport()->update();
}

void TimelineWidget::dropEvent(QDropEvent *e)
{
    if (!m_dropEffect.isEmpty()) {
        const QString fx = m_dropEffect, c = m_dropClip;
        m_dropEffect.clear(); m_dropClip.clear();
        if (m_dropFree) { e->acceptProposedAction(); emit layerDropped(fx, m_dropFrame, m_dropNth); }
        else if (!c.isEmpty()) { e->acceptProposedAction(); emit effectDropped(fx, c, m_dropRight); }
        m_dropFree = false;
        viewport()->update();
        return;
    }
    m_dropActive = false;
    m_snapLine = -1;
    if (!m_dropMedia.isEmpty()) m_doc->commit(tr("Add to timeline"), m_doc->project());
    else {
        QStringList files;
        for (auto &u : e->mimeData()->urls()) if (u.isLocalFile()) files << u.toLocalFile();
        emit filesDropped(files, m_dropFrame, m_dropNth);
    }
    e->acceptProposedAction();
    setFocus();
    viewport()->update();
}

// ------------------------------------------------------------------ painting

void TimelineWidget::drawRuler(QPainter &p)
{
    const auto &pr = m_doc->project();
    const int w = viewport()->width();
    p.fillRect(0, 0, w, kRuler, panel);
    const double fps = pr.fps.value(), pps = m_ppf * fps;
    static const double steps[] = {1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 1800, 3600, 7200, 18000};
    double step = 36000;
    for (double s : steps) if (s * pps >= 95) { step = s; break; }
    int64_t fstep = std::llround(step * fps);
    if (step == 1 && pps > 800) fstep = std::max<int64_t>(1, std::llround(fps / 5));
    fstep = std::max<int64_t>(1, fstep);
    QFont f = font(); f.setPointSizeF(f.pointSizeF() * 0.82); p.setFont(f);
    for (int64_t t = frameAt(kHeader) / fstep * fstep; xOf(double(t)) < w; t += fstep) {
        const double x = xOf(double(t));
        p.setPen(dim);
        p.drawLine(QPointF(x, 17), QPointF(x, kRuler));
        p.drawText(QPointF(x + 5, 16), timecode(t, pr.fps));
        p.setPen(line);
        for (int i = 1; i < 5; ++i) { const double xx = x + double(fstep) * m_ppf * i / 5; p.drawLine(QPointF(xx, 24), QPointF(xx, kRuler)); }
    }
    p.setPen(line);
    p.drawLine(0, kRuler, w, kRuler);
}

static QString particleName(const Particles &p) { for (auto &k : particlePresets()) if (p.preset == QLatin1String(k.id)) return effectText(k.name); return TimelineWidget::tr("Particles"); }

void TimelineWidget::drawClip(QPainter &p, const Clip &c, const Track &t, const QRectF &r, const QRect &vis)
{
    const auto &pr = m_doc->project();
    const MediaItem *m = c.kind == ClipKind::Media ? pr.findMedia(c.mediaId) : nullptr;
    const QColor base = !t.video ? audio : c.kind == ClipKind::Title ? title : c.kind == ClipKind::Adjust ? QColor(0x3b, 0x6b, 0x8f) : c.kind == ClipKind::Particles ? QColor(0x8a, 0x6a, 0x14) : c.shape ? QColor(0x4a, 0x55, 0xb0) : c.object ? QColor(0xb0, 0x5a, 0x1e) : m && m->nest ? QColor(0x1f, 0x7a, 0x64) : m && m->kind == MediaKind::Image ? image : video;
    const bool sel = m_selection.contains(c.id);
    const Retime pace(c);
    auto second = [&](double x) { // of the source, x pixels after the start of the clip
        if (c.still >= 0) return c.still;
        const double t = pace.source(double(c.in) + x / m_ppf) / pr.fps.value() * c.speed;
        return c.mirror >= 0 ? c.mirror - t : t;
    };
    p.save();
    QPainterPath shape;
    shape.addRoundedRect(r, std::min(6.0, r.width() / 3), std::min(6.0, r.width() / 3));
    p.setClipPath(shape, Qt::IntersectClip);
    p.fillRect(r, base.darker(150));
    const double nameH = 17;
    const QRectF body = r.adjusted(0, nameH, 0, 0);
    if (m && t.video && r.width() > 6) {
        const double tw = std::max(20.0, body.height() * (c.object ? 16 : std::max(1, m->width)) / (c.object ? 9 : std::max(1, m->height)));
        const double from = std::max(0.0, std::floor((vis.left() - r.left()) / tw)) * tw;
        for (double x = from; x < r.width() && r.left() + x < vis.right(); x += tw) {
            const QImage im = m_assets->thumbnail(*m, second(x));
            if (!im.isNull()) p.drawImage(QRectF(r.left() + x, body.top(), tw, body.height()), im);
        }
    } else if (m && !t.video) {
        const double mid = body.center().y(), half = body.height() / 2 - 2;
        if (const auto *pk = m_assets->peaks(*m); pk && !pk->empty()) {
            const int x0 = std::max(int(r.left()), vis.left()), x1 = std::min(int(r.right()), vis.right());
            std::vector<QLineF> lines;
            const auto vk = c.curves.find("volume");
            const Curve *volume = vk == c.curves.end() ? nullptr : &vk->second;
            lines.reserve(size_t(std::max(0, x1 - x0 + 1)));
            for (int x = x0; x <= x1; ++x) {
                const double u = second(x - r.left()) * kPeaksPerSecond, w = second(x + 1 - r.left()) * kPeaksPerSecond;
                const size_t a = size_t(std::max(0.0, std::min(u, w))), b = std::max(a + 1, size_t(std::max(0.0, std::max(u, w))));
                float v = 0;
                for (size_t i = a; i < b && i < pk->size(); ++i) v = std::max(v, (*pk)[i]);
                const double h = std::min(1.0, v * (volume ? curveAt(*volume, double(c.in) + (x - r.left()) / m_ppf) : c.volume) * c.fadeGain(double(c.start) + (x - r.left()) / m_ppf)) * half + 0.5;
                lines.emplace_back(x, mid - h, x, mid + h);
            }
            p.setPen(QColor(0x5f, 0xf0, 0xd8));
            p.drawLines(lines.data(), int(lines.size()));
        } else { p.setPen(base.lighter(130)); p.drawLine(QPointF(r.left(), mid), QPointF(r.right(), mid)); }
    } else if (c.kind == ClipKind::Adjust) { // hatched: it has no picture of its own
        p.fillRect(body, QBrush(QColor(255, 255, 255, 34), Qt::BDiagPattern));
    } else if (c.particles) {
        p.setRenderHint(QPainter::Antialiasing); p.setPen(Qt::NoPen);
        for (int i = 0; i < int(r.width() / 9); ++i) { // always the same dots at the same place
            const double x = r.left() + (i + .5) * 9 + ((i * 37) % 11 - 5), y = body.top() + 4 + ((i * 53) % 29) / 29.0 * std::max(1.0, body.height() - 8);
            if (x < vis.left() - 4 || x > vis.right() + 4) continue;
            QColor k(QRgb(c.particles->colours[size_t(i % 3)])); k.setAlpha(120 + (i * 41) % 120); p.setBrush(k); p.drawEllipse(QPointF(x, y), 1.2 + (i * 7) % 3 * .8, 1.2 + (i * 7) % 3 * .8);
        }
        p.setRenderHint(QPainter::Antialiasing, false);
    } else if (c.shape && body.height() > 14) {
        const omc::Shape &s = *c.shape;
        const double k = std::min((body.height() - 14) / std::max(s.h, .05), 120 / std::max(s.w, .05));
        omc::Shape small = s; small.stroke = 0;
        const double x = std::max(r.left(), double(vis.left())) + 12;
        p.setRenderHint(QPainter::Antialiasing); p.save(); p.translate(x + s.w * k / 2, body.center().y());
        p.setPen(s.stroke > 0 ? QPen(s.strokeColour, 1.6) : QPen(Qt::NoPen)); p.setBrush(s.fill == ShapeFill::None || s.open() ? QBrush(Qt::NoBrush) : QBrush(s.colour)); p.drawPath(shapePath(small, k));
        p.restore(); p.setRenderHint(QPainter::Antialiasing, false);
    } else if (c.kind == ClipKind::Title && body.height() > 14) {
        p.setPen(text);
        QFont f = font(); f.setBold(true); p.setFont(f);
        p.drawText(body.adjusted(std::max(8.0, vis.left() - r.left() + 8), 0, -6, 0), Qt::AlignVCenter | Qt::AlignLeft, QString(c.text).replace('\n', ' '));
    }
    p.fillRect(QRectF(r.left(), r.top(), r.width(), nameH), base);
    if (r.width() > 24) {
        QFont f = font(); f.setPointSizeF(f.pointSizeF() * 0.85); p.setFont(f);
        const bool missing = c.kind == ClipKind::Media && !m;
        p.setPen(missing ? pink.lighter() : text);
        const double nx = std::max(r.left(), double(vis.left())) + 7;
        QString n = c.kind == ClipKind::Title ? tr("Title") : c.kind == ClipKind::Adjust ? tr("Effect layer") : c.particles ? particleName(*c.particles) : c.shape ? shapeName(c.shape->kind) : missing ? tr("Missing media") : m->name();
        if (const Multicam *cam = t.video && m ? m_doc->project().findMulticam(c.camId) : nullptr) { // number of the angle
            int k = 0;
            for (auto &a : cam->angles) { const auto *f = m_doc->project().findMedia(a.mediaId); if (f && f->kind != MediaKind::Audio) ++k; if (a.mediaId == c.mediaId) break; }
            n = QString("%1 · %2").arg(k).arg(n);
        }
        if (c.still >= 0) n.prepend(QString::fromUtf8("❚❚ "));
        if (c.mirror >= 0) n.prepend(QString::fromUtf8("◀ "));
        if (c.speed != 1) n = QString("%1 % · %2").arg(std::round(c.speed * 1000) / 10).arg(n);
        if (t.video ? !c.grade.neutral() || !c.fx.neutral() || !c.trackers.empty() || !c.followId.isEmpty() || c.blend != Blend::Normal || c.matte != Matte::None || c.motion.any() : !c.sound.neutral()) n.prepend(QString::fromUtf8("★ ")); // carries effects
        p.drawText(QRectF(nx, r.top(), r.right() - nx - 4, nameH), Qt::AlignVCenter, p.fontMetrics().elidedText(n, Qt::ElideRight, int(r.right() - nx - 6)));
    }
    p.setRenderHint(QPainter::Antialiasing);
    if (!c.ramp.empty() && t.video && body.height() > 14) { // the speed, from slow at the bottom to fast at the top
        QPolygonF line;
        const double x0 = std::max(r.left(), double(vis.left()) - 6), x1 = std::min(r.right(), double(vis.right()) + 6);
        for (double x = x0; x <= x1; x += 3) line << QPointF(x, body.center().y() - std::clamp(std::log2(pace.rate(double(c.in) + (x - r.left()) / m_ppf) * c.speed) / 4, -1.0, 1.0) * (body.height() / 2 - 4));
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(0, 0, 0, 150), 4)); p.drawPolyline(line);
        p.setPen(QPen(accent, 1.8)); p.drawPolyline(line);
    }
    auto fade = [&](double x0, double x1) { // darkened triangle, from transparent to full
        QPolygonF tri{QPointF(x0, r.top()), QPointF(x1, r.top()), QPointF(x0, r.bottom())};
        p.setPen(Qt::NoPen); p.setBrush(QColor(0, 0, 0, 120)); p.drawPolygon(tri);
        p.setPen(QPen(accent, 1.4)); p.drawLine(QPointF(x0, r.bottom()), QPointF(x1, r.top()));
    };
    if (c.fadeIn) fade(r.left(), r.left() + double(c.fadeIn) * m_ppf);
    if (c.fadeOut) fade(r.right(), r.right() - double(c.fadeOut) * m_ppf);
    if (c.object) { // keys and path of the animation
        const auto &o = *c.object;
        auto at = [&](int64_t f) { return r.left() + double(f - c.in) * m_ppf; };
        const double yy = r.bottom() - 7;
        if (o.path.points.size() > 1) { p.setPen(QPen(cyan, 2)); p.drawLine(QPointF(at(o.path.from), r.bottom() - 2), QPointF(at(o.path.to), r.bottom() - 2)); }
        p.setPen(QPen(bg, 1)); p.setBrush(QColor(0xff, 0xd6, 0x00));
        for (auto &k : o.cameraKeys) { const double xx = at(k.frame); p.setBrush(cyan); p.drawEllipse(QPointF(xx, yy), 4, 4); }
        p.setBrush(QColor(0xff, 0xd6, 0x00));
        for (int i = 1; i < o.actors(); ++i) for (auto &k : o.actor(i).keys) { const double xx = at(k.frame); p.drawPolygon(QPolygonF{{QPointF(xx, yy - 3.5), QPointF(xx + 3.5, yy), QPointF(xx, yy + 3.5), QPointF(xx - 3.5, yy)}}); }
        for (int i = 0; i < o.actors(); ++i) for (auto &a : o.actor(i).acts) if (a.frame > c.in) { p.setPen(QPen(Qt::white, 1, Qt::DotLine)); p.drawLine(QPointF(at(a.frame), r.top() + 18), QPointF(at(a.frame), r.bottom())); } // another movement
        p.setPen(QPen(bg, 1));
        for (auto &k : o.keys) { const double xx = at(k.frame); p.drawPolygon(QPolygonF{{QPointF(xx, yy - 5), QPointF(xx + 5, yy), QPointF(xx, yy + 5), QPointF(xx - 5, yy)}}); }
    }
    if (!c.curves.empty()) { // moments that hold a key, whatever the setting
        std::set<int64_t> when;
        for (auto &[id, k] : c.curves) for (auto &x : k) when.insert(x.frame);
        const double yy = r.bottom() - 7;
        p.setPen(QPen(bg, 1)); p.setBrush(QColor(0xff, 0xd6, 0x00));
        for (int64_t f : when) { const double xx = r.left() + double(f - c.in) * m_ppf; if (xx > r.left() - 6 && xx < r.right() + 6) p.drawPolygon(QPolygonF{{QPointF(xx, yy - 4.5), QPointF(xx + 4.5, yy), QPointF(xx, yy + 4.5), QPointF(xx - 4.5, yy)}}); }
    }
    if (sel && r.width() > 34) {
        p.setPen(QPen(bg, 1)); p.setBrush(accent);
        p.drawEllipse(QPointF(std::max(r.left() + 5, r.left() + double(c.fadeIn) * m_ppf), r.top() + 6), 4, 4);
        p.drawEllipse(QPointF(std::min(r.right() - 5, r.right() - double(c.fadeOut) * m_ppf), r.top() + 6), 4, 4);
    }
    if (t.muted) p.fillRect(r, QColor(bg.red(), bg.green(), bg.blue(), 150));
    p.restore();
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(sel ? accent : base.lighter(135), sel ? 2 : 1));
    p.setBrush(Qt::NoBrush);
    p.drawPath(shape);
    p.setRenderHint(QPainter::Antialiasing, false);
}

void TimelineWidget::drawHeader(QPainter &p, int i, const QRect &r)
{
    const auto &t = m_doc->project().tracks[size_t(i)];
    p.fillRect(r, raised);
    p.fillRect(QRect(r.left(), r.top(), 4, r.height()), t.video ? video.lighter(130) : audio.lighter(120));
    QFont f = font(); f.setBold(true); p.setFont(f);
    p.setPen(t.muted ? dim : text);
    const QRect label(r.left() + 16, r.top(), headerButton(i, 0).left() - r.left() - 18, r.height());
    p.drawText(label, Qt::AlignVCenter, p.fontMetrics().elidedText(t.name, Qt::ElideRight, label.width()));
    icon(t.video ? (t.muted ? "eyeoff" : "eye") : (t.muted ? "mute" : "sound")).paint(&p, headerButton(i, 0).adjusted(3, 3, -3, -3));
    icon(t.locked ? "lock" : "unlock").paint(&p, headerButton(i, 1).adjusted(3, 3, -3, -3), Qt::AlignCenter, t.locked ? QIcon::Normal : QIcon::Disabled);
}

void TimelineWidget::paintEvent(QPaintEvent *)
{
    QPainter p(viewport());
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const QRect all = viewport()->rect();
    p.fillRect(all, bg);
    const auto &pr = m_doc->project();
    const QRect lanes(kHeader, kRuler + 1, all.width() - kHeader, all.height() - kRuler - 1);
    p.setClipRect(lanes);
    for (size_t i = 0; i < pr.tracks.size(); ++i) {
        const auto &t = pr.tracks[i];
        const QRect lane(kHeader, trackTop(int(i)), all.width() - kHeader, trackHeight(t));
        if (!lane.intersects(lanes)) continue;
        p.fillRect(lane, panel);
        for (auto &c : t.clips) {
            const QRectF r(xOf(double(c.start)), lane.top(), std::max(2.0, double(c.length) * m_ppf), lane.height());
            if (r.right() >= kHeader && r.left() <= all.width()) drawClip(p, c, t, r, lanes);
        }
        for (size_t k = 0; k < t.clips.size(); ++k) for (auto e : {edit::Edge::Left, edit::Edge::Right}) {
            const QRectF r = transitionRect(int(i), k, e);
            if (r.isNull() || r.right() < kHeader || r.left() > all.width()) continue;
            const bool sel = m_transition.clip == t.clips[k].id && m_transition.edge == e;
            p.setRenderHint(QPainter::Antialiasing);
            QLinearGradient g(r.topLeft(), r.topRight()); g.setColorAt(0, QColor(255, 138, 0, 225)); g.setColorAt(1, QColor(229, 46, 113, 225));
            p.setPen(QPen(sel ? text : bg, sel ? 2 : 1)); p.setBrush(g); p.drawRoundedRect(r, 5, 5);
            p.setPen(QPen(QColor(255, 255, 255, 170), 1.2)); p.drawLine(r.bottomLeft() + QPointF(4, -4), r.topRight() + QPointF(-4, 4));
            p.setRenderHint(QPainter::Antialiasing, false);
            if (r.width() > 60) { QFont f = font(); f.setPointSizeF(f.pointSizeF() * .8); p.setFont(f); p.setPen(Qt::white); p.drawText(r.adjusted(7, 0, -5, 0), Qt::AlignCenter, p.fontMetrics().elidedText(transitionName(e == edit::Edge::Left ? t.clips[k].in_.type : t.clips[k].out_.type), Qt::ElideRight, int(r.width() - 12))); }
        }
        if (!m_dropClip.isEmpty()) for (auto &c : t.clips) if (c.id == m_dropClip) {
            QRectF r(xOf(double(c.start)), lane.top(), double(c.length) * m_ppf, lane.height());
            if (m_dropEffect.startsWith("transition:")) { const double w = std::min(r.width() / 2, 46.0); r = QRectF(m_dropRight ? r.right() - w : r.left() - w, r.top(), w * 2, r.height()); if (m_dropRight) r.moveLeft(xOf(double(c.end())) - w); }
            p.setPen(QPen(cyan, 2)); p.setBrush(QColor(0, 212, 245, 60)); p.drawRect(r);
        }
        if (t.locked) p.fillRect(lane, QBrush(QColor(255, 255, 255, 22), Qt::BDiagPattern));
        if (i + 1 < pr.tracks.size() && t.video && !pr.tracks[i + 1].video) p.fillRect(QRect(kHeader, lane.bottom() + 1, lane.width(), kGap), line);
    }
    if (pr.duration() == 0) {
        p.setPen(dim);
        QFont f = font(); f.setPointSizeF(f.pointSizeF() * 1.15); p.setFont(f);
        p.drawText(lanes, Qt::AlignCenter, tr("Drop videos, sounds or pictures here"));
    }
    if (m_dropActive && m_dropFiles) {
        const double x = xOf(double(m_dropFrame));
        p.setPen(QPen(cyan, 2)); p.setBrush(QColor(0, 212, 245, 45));
        p.drawRoundedRect(QRectF(x, trackTop(0), std::max(60.0, 5 * pr.fps.value() * m_ppf), trackTop(int(pr.tracks.size())) - trackTop(0) - kGap), 6, 6);
    }
    if (m_dropFree && !m_dropEffect.isEmpty()) {
        int t = -1;
        for (size_t i = 0; i < pr.tracks.size(); ++i) if (pr.tracks[i].video && edit::nthOfTrack(pr, int(i)) == m_dropNth) t = int(i);
        const double y = t < 0 ? trackTop(0) - 6 : trackTop(t), h = t < 0 ? 5 : trackHeight(pr.tracks[size_t(t)]);
        p.setPen(QPen(cyan, 2)); p.setBrush(QColor(0, 212, 245, 60)); p.drawRect(QRectF(xOf(double(m_dropFrame)), y, 5 * pr.fps.value() * m_ppf, h));
    }
    if (m_snapLine >= 0) { p.setPen(QPen(cyan, 1)); const double x = xOf(double(m_snapLine)); p.drawLine(QPointF(x, kRuler), QPointF(x, all.height())); }
    if (m_razorX >= 0) { p.setPen(QPen(text, 1, Qt::DashLine)); p.drawLine(m_razorX, kRuler, m_razorX, all.height()); }
    if (m_mode == Mode::Rubber && !m_rubber.isEmpty()) { p.setPen(cyan); p.setBrush(QColor(0, 212, 245, 35)); p.drawRect(m_rubber); }
    p.setClipRect(QRect(kHeader, 0, all.width() - kHeader, all.height()));
    drawRuler(p);
    const double x = xOf(double(m_playhead));
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(accent, 1.6));
    p.drawLine(QPointF(x, 12), QPointF(x, all.height()));
    p.setPen(Qt::NoPen); p.setBrush(accent);
    p.drawPolygon(QPolygonF{{x - 7, 3}, {x + 7, 3}, {x + 7, 12}, {x, 20}, {x - 7, 12}});
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setClipRect(QRect(0, kRuler + 1, kHeader, all.height()));
    p.fillRect(0, kRuler + 1, kHeader - 2, all.height(), bg);
    for (size_t i = 0; i < pr.tracks.size(); ++i) drawHeader(p, int(i), {0, trackTop(int(i)), kHeader - 3, trackHeight(pr.tracks[i])});
    p.setClipping(false);
    p.fillRect(0, 0, kHeader - 2, kRuler, panel);
    QFont f("monospace"); f.setStyleHint(QFont::Monospace); f.setBold(true); p.setFont(f);
    p.setPen(accent);
    p.drawText(QRect(0, 0, kHeader - 2, kRuler), Qt::AlignCenter, timecode(m_playhead, pr.fps));
}

} // namespace omc
