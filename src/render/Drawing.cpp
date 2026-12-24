// SPDX-License-Identifier: GPL-3.0-or-later
#include "Drawing.h"
#include <QFontMetricsF>
#include <QPainter>
#include <QTextBoundaryFinder>
#include <QTextLayout>
#include <algorithm>
#include <cmath>

namespace omc {

static constexpr double kPi = 3.14159265358979;

// ---------------------------------------------------------------- texts

namespace {
struct Unit { QPainterPath path; QPointF centre; QRectF line; double right = 0; }; // what moves in one piece

struct Move { double dx = 0, dy = 0, sx = 1, sy = 1, turn = 0, alpha = 1; bool clip = false; };

double smooth(double x) { x = std::clamp(x, 0.0, 1.0); return 1 - std::pow(1 - x, 3); }
double chance(int a, int b) { const double x = std::sin(a * 12.9898 + b * 78.233 + 1.7) * 43758.5453; return (x - std::floor(x)) * 2 - 1; }

// v: 0 not there yet, 1 in place.
Move moveIn(const QString &id, double v, int i)
{
    Move m;
    if (v >= 1) return m;
    const double e = smooth(v), away = 1 - e;
    if (id == "type") { m.alpha = v > 0; return m; }
    if (id == "reveal") { m.dy = away * 1.05; m.clip = true; m.alpha = v > 0; return m; }
    m.alpha = e;
    if (id == "rise") m.dy = away * .8;
    else if (id == "drop") { // falls and bounces
        double t = v, h;
        if (t < .5) h = 1 - 4 * t * t; else if (t < .8) { t = (t - .65) / .15; h = .16 * (1 - t * t); } else { t = (t - .9) / .1; h = .04 * (1 - t * t); }
        m.dy = -1.5 * h; m.alpha = std::min(1.0, v * 4);
    }
    else if (id == "left") m.dx = -away * 1.4;
    else if (id == "right") m.dx = away * 1.4;
    else if (id == "pop") { const double t = v - 1; m.sx = m.sy = std::max(0.0, 1 + 2.7 * t * t * t + 1.7 * t * t); m.alpha = std::min(1.0, v * 5); }
    else if (id == "zoom") m.sx = m.sy = 1 + away * 1.5;
    else if (id == "turn") { m.turn = -away * 140; m.sx = m.sy = .3 + .7 * e; }
    else if (id == "flip") m.sx = std::max(.001, std::sin(e * kPi / 2) * (1 - .0 * v));
    else if (id == "scatter") { m.dx = away * 2.4 * chance(i, 1); m.dy = away * 2.4 * chance(i, 2); m.turn = away * 200 * chance(i, 3); }
    return m;
}

void addLoop(Move &m, const QString &id, double t, double k, int i)
{
    if (id == "wave") m.dy += std::sin(t * 5 - i * .6) * .4 * k;
    else if (id == "shake") { const int n = int(std::floor(t * 14)); m.dx += chance(n, i * 3) * .16 * k; m.dy += chance(n, i * 3 + 1) * .16 * k; m.turn += chance(n, i * 3 + 2) * 14 * k; }
    else if (id == "pulse") { const double s = 1 + std::sin(t * 6) * .3 * k; m.sx *= s; m.sy *= s; }
    else if (id == "swing") m.turn += std::sin(t * 4 - i * .5) * 22 * k;
    else if (id == "float") { m.dx += std::sin(t * 1.3 + i * 1.9) * .22 * k; m.dy += std::cos(t * 1.7 + i * 2.7) * .3 * k; m.turn += std::sin(t * 1.1 + i) * 8 * k; }
}

QLinearGradient across(const QRectF &r, double angle, const QColor &a, const QColor &b)
{
    const double t = angle * kPi / 180, c = std::cos(t), s = std::sin(t), reach = (std::abs(c) * r.width() + std::abs(s) * r.height()) / 2;
    QLinearGradient g(r.center() - QPointF(c, s) * reach, r.center() + QPointF(c, s) * reach);
    g.setColorAt(0, a); g.setColorAt(1, b);
    return g;
}

// Scripts whose letters change with their neighbours are never taken apart.
bool joined(const QString &s)
{
    for (const QChar c : s) if (c.unicode() >= 0x590 && (c.direction() == QChar::DirR || c.direction() == QChar::DirAL || (c.unicode() >= 0x700 && c.unicode() < 0x1100))) return true;
    return false;
}
double span(const Clip &c, double since, double left)
{
    const double length = since + left, most = !c.motion.in.isEmpty() && !c.motion.out.isEmpty() ? length / 2 : length;
    return std::max(1e-3, std::min(c.motion.time, most));
}
}

bool titleAtRest(const Clip &c, double since, double left)
{
    if (!c.motion.any() || since < 0) return true;
    if (!c.motion.loop.isEmpty() && c.motion.strength > 0) return false;
    const double T = span(c, since, left);
    return (c.motion.in.isEmpty() || since >= T) && (c.motion.out.isEmpty() || left >= T);
}

QImage renderTitle(const Clip &c, QSize frame, double since, double left, double time)
{
    const TextStyle &st = c.style;
    const TextMotion &mo = c.motion;
    const bool moves = since >= 0 && mo.any(), still = titleAtRest(c, since, left);
    QFont f(c.font.isEmpty() ? QStringLiteral("Sans Serif") : c.font);
    const double em = std::max(4, int(std::lround(c.textSize * frame.height())));
    f.setPixelSize(int(em));
    f.setBold(c.bold); f.setItalic(st.italic);
    if (st.tracking != 0) f.setLetterSpacing(QFont::AbsoluteSpacing, st.tracking * em);
    const QFontMetricsF fm(f);
    const auto lines = c.text.split('\n');
    double w = 1;
    std::vector<double> width;
    for (auto &l : lines) { width.push_back(std::max(0.0, fm.horizontalAdvance(l) - (l.isEmpty() ? 0 : st.tracking * em))); w = std::max(w, width.back()); }
    const double lh = fm.lineSpacing() * st.leading, h = lh * double(lines.size() - 1) + fm.lineSpacing(), stroke = st.outline * em;
    // The picture keeps the same size during the whole movement.
    const double reach = !moves ? 0 : mo.in == "scatter" || mo.out == "scatter" ? 3.4 : mo.by == 3 ? 1.6 + w / em * .3 : 1.9;
    const double pad = fm.height() * .35 + stroke + (st.box ? st.boxPad * em : 0) + std::min(reach * em, frame.height() * .6);
    const QSizeF full(std::ceil(w + pad * 2), std::ceil(h + pad * 2));
    if (full.width() * full.height() > 1.5e8) return {};
    QImage im(full.toSize(), QImage::Format_RGBA8888_Premultiplied);
    if (im.isNull()) return im;
    im.fill(Qt::transparent);
    const QPointF o((im.width() - w) / 2, (im.height() - h) / 2);
    const QRectF block(o, QSizeF(w, h));

    const int by = !moves ? 3 : mo.by == 0 && joined(c.text) ? 1 : mo.by;
    std::vector<Unit> units;
    if (by == 3) units.push_back({{}, block.center(), block.adjusted(-em, 0, em, 0), block.right()});
    for (qsizetype i = 0; i < lines.size(); ++i) {
        const QString &l = lines[i];
        const double x = o.x() + (w - width[size_t(i)]) * (st.align == 0 ? 0 : st.align == 2 ? 1 : .5), top = o.y() + lh * double(i), y = top + fm.ascent();
        const QRectF row(o.x() - em, top - fm.descent() * .2, w + em * 2, fm.height() * 1.1);
        if (by == 3) { units[0].path.addText(x, y, f, l); continue; }
        if (l.isEmpty()) continue;
        if (by == 2) { Unit u; u.path.addText(x, y, f, l); u.centre = {x + width[size_t(i)] / 2, y - fm.ascent() * .36}; u.line = row; u.right = x + width[size_t(i)]; units.push_back(u); continue; }
        QTextLayout layout(l, f);
        layout.beginLayout(); QTextLine tl = layout.createLine(); tl.setLineWidth(1e7); layout.endLayout();
        QTextBoundaryFinder cut(by == 1 ? QTextBoundaryFinder::Word : QTextBoundaryFinder::Grapheme, l);
        auto piece = [&](qsizetype a, qsizetype b) {
            const QString s = l.mid(a, b - a);
            if (s.trimmed().isEmpty()) return;
            const double xa = tl.cursorToX(int(a)), xb = tl.cursorToX(int(b)), px = x + std::min(xa, xb), pw = std::abs(xb - xa) - st.tracking * em;
            Unit u; u.path.addText(px, y, f, s); u.centre = {px + pw / 2, y - fm.ascent() * .36}; u.line = row; u.right = px + pw;
            units.push_back(u);
        };
        if (by == 1) { // words are what stands between spaces: an apostrophe or a comma stays with its word
            qsizetype a = 0;
            for (qsizetype k = 0; k <= l.size(); ++k) if (k == l.size() || l[k].isSpace()) { if (k > a) piece(a, k); a = k + 1; }
        } else for (qsizetype a = 0; a < l.size();) { const qsizetype b = cut.toNextBoundary(); if (b < 0) break; piece(a, b); a = b; }
    }
    const int n = int(units.size());
    std::vector<Move> at(size_t(n), Move{});
    double boxIn = 1;
    int typed = -1; // letter after which the cursor stands
    if (moves) {
        const double T = span(c, since, left);
        // Short pieces overlap: each one takes about half of the time.
        auto progress = [&](const QString &id, double t, int i) {
            if (n == 1 && id != "type") return t / T;
            if (id == "type") return t >= T * (i + 1) / (n + 1) ? 1.0 : 0.0;
            const double d = T * std::max(.4, 1.0 / n);
            return (t - (T - d) * i / std::max(1, n - 1)) / d;
        };
        for (int i = 0; i < n; ++i) {
            Move &m = at[size_t(i)];
            if (!still) {
                if (!mo.in.isEmpty() && since < T) { m = moveIn(mo.in, std::clamp(progress(mo.in, since, i), 0.0, 1.0), i); if (mo.in == "type" && m.alpha > 0) typed = i; }
                if (!mo.out.isEmpty() && left < T) m = moveIn(mo.out, std::clamp(1 - progress(mo.out, T - left, i), 0.0, 1.0), i);
                addLoop(m, mo.loop, time, mo.strength, i);
            }
        }
        if (!mo.in.isEmpty()) boxIn = std::min(boxIn, smooth(since / (T * .5)));
        if (!mo.out.isEmpty()) boxIn = std::min(boxIn, smooth(left / (T * .5)));
    }

    QPainter p(&im);
    p.setRenderHint(QPainter::Antialiasing);
    if (st.box && boxIn > 0) {
        QRectF b = block.adjusted(-st.boxPad * em, -st.boxPad * em * .6, st.boxPad * em, st.boxPad * em * .6);
        const bool grows = mo.in == "reveal" || mo.out == "reveal";
        if (grows) { const double k = b.width() * (1 - boxIn); if (st.align == 0) b.setRight(b.right() - k); else if (st.align == 2) b.setLeft(b.left() + k); else b.adjust(k / 2, 0, -k / 2, 0); }
        else p.setOpacity(boxIn);
        const double r = st.boxRound * std::min(b.width(), b.height()) / 2;
        p.setPen(Qt::NoPen); p.setBrush(st.boxColour); p.drawRoundedRect(b, r, r);
        p.setOpacity(1);
    }
    auto each = [&](auto draw) {
        for (int i = 0; i < n; ++i) {
            const Move &m = at[size_t(i)]; const Unit &u = units[size_t(i)];
            if (m.alpha <= 0) continue;
            p.save();
            if (m.clip) p.setClipRect(u.line);
            p.setOpacity(std::min(1.0, m.alpha));
            p.translate(u.centre + QPointF(m.dx * em, m.dy * (m.clip ? u.line.height() : em))); p.rotate(m.turn); p.scale(m.sx, m.sy); p.translate(-u.centre);
            draw(u.path);
            p.restore();
        }
    };
    if (c.shadow) {
        const double s = fm.height() * .035;
        each([&](const QPainterPath &path) {
            p.setPen(QPen(QColor(0, 0, 0, 40), s * 3 + stroke * 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.setBrush(QColor(0, 0, 0, 130));
            p.drawPath(path.translated(s, s * 1.4));
        });
    }
    if (stroke > 0) each([&](const QPainterPath &path) { p.strokePath(path, QPen(st.outlineColour, stroke * 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)); });
    const QBrush brush = st.gradient ? QBrush(across(QRectF(o.x(), o.y() + fm.descent() * .5, w, h - fm.descent()), st.angle, c.color, st.colour2)) : QBrush(c.color);
    each([&](const QPainterPath &path) { p.fillPath(path, brush); });
    if (mo.in == "type" && moves && !still && n && since < span(c, since, left)) { // the cursor
        const Unit &u = units[size_t(std::max(0, typed))];
        const double x = typed < 0 ? u.path.boundingRect().left() : u.right + em * .06;
        p.fillRect(QRectF(x, u.line.top() + fm.height() * .14, std::max(1.0, em * .06), fm.height() * .8), c.color);
    }
    return im;
}

// ---------------------------------------------------------------- shapes

static QPainterPath polygon(const std::vector<QPointF> &v, const std::vector<double> &round) // round: distance cut at each corner
{
    QPainterPath p;
    const size_t n = v.size();
    for (size_t i = 0; i < n; ++i) {
        const QPointF a = v[(i + n - 1) % n] - v[i], b = v[(i + 1) % n] - v[i];
        const double la = std::hypot(a.x(), a.y()), lb = std::hypot(b.x(), b.y()), r = std::min({round[i], la / 2, lb / 2});
        if (r < 1e-3 || la < 1e-6 || lb < 1e-6) { if (i) p.lineTo(v[i]); else p.moveTo(v[i]); continue; }
        const QPointF s = v[i] + a * (r / la), e = v[i] + b * (r / lb);
        if (i) p.lineTo(s); else p.moveTo(s);
        const double k = .4477; // close to an arc of a circle for a right angle
        p.cubicTo(s + (v[i] - s) * (1 - k), e + (v[i] - e) * (1 - k), e);
    }
    p.closeSubpath();
    return p;
}

QPainterPath shapePath(const Shape &s, double H)
{
    const double w = s.w * H / 2, h = s.h * H / 2;
    QPainterPath p;
    switch (s.kind) {
    case ShapeKind::Rectangle: { const double r = s.round * std::min(w, h); return polygon({{-w, -h}, {w, -h}, {w, h}, {-w, h}}, {r, r, r, r}); }
    case ShapeKind::Ellipse: { const QRectF b(-w, -h, 2 * w, 2 * h); p.arcMoveTo(b, 90); p.arcTo(b, 90, -360); p.closeSubpath(); return p; }
    case ShapeKind::Polygon: case ShapeKind::Star: {
        const bool star = s.kind == ShapeKind::Star;
        const int n = s.sides * (star ? 2 : 1);
        std::vector<QPointF> v;
        for (int i = 0; i < n; ++i) { const double a = 2 * kPi * i / n, r = star && i % 2 ? s.inner : 1; v.push_back({std::sin(a) * r * w, -std::cos(a) * r * h}); }
        const QPointF d = v[1] - v[0];
        return polygon(v, std::vector<double>(v.size(), s.round * std::hypot(d.x(), d.y()) / 2));
    }
    case ShapeKind::Heart:
        p.moveTo(0, -.45 * h);
        p.cubicTo(.18 * w, -.95 * h, .95 * w, -1.18 * h, w, -.38 * h); p.cubicTo(1.03 * w, .2 * h, .42 * w, .55 * h, 0, h);
        p.cubicTo(-.42 * w, .55 * h, -1.03 * w, .2 * h, -w, -.38 * h); p.cubicTo(-.95 * w, -1.18 * h, -.18 * w, -.95 * h, 0, -.45 * h);
        p.closeSubpath();
        return p;
    case ShapeKind::Bubble: {
        const double b = .6 * h, r = s.round * std::min(w, (b + h) / 2);
        return polygon({{-w, -h}, {w, -h}, {w, b}, {-.3 * w, b}, {-.62 * w, h}, {-.58 * w, b}, {-w, b}}, {r, r, r, 0, 0, 0, std::min(r, .4 * w)});
    }
    case ShapeKind::Line: p.moveTo(-w, 0); p.lineTo(w, 0); return p;
    case ShapeKind::Free: break;
    }
    const int n = int(s.points.size());
    if (n < 2) return p;
    auto at = [&](int i) { i = s.closed ? (i % n + n) % n : std::clamp(i, 0, n - 1); return QPointF(s.points[size_t(i)].x() * w, s.points[size_t(i)].y() * h); };
    p.moveTo(at(0));
    for (int i = 0; i < (s.closed ? n : n - 1); ++i) {
        if (s.curved) p.cubicTo(at(i) + (at(i + 1) - at(i - 1)) / 6, at(i + 1) - (at(i + 2) - at(i)) / 6, at(i + 1));
        else p.lineTo(at(i + 1));
    }
    if (s.closed) p.closeSubpath();
    return p;
}

// Part of an outline, from and to in fractions of its length. A closed one goes round.
static QPolygonF part(const QPolygonF &line, bool closed, double from, double to, double shift)
{
    std::vector<double> at{0};
    for (int i = 1; i < line.size(); ++i) at.push_back(at.back() + QLineF(line[i - 1], line[i]).length());
    const double len = at.back();
    if (len <= 0 || to <= from) return {};
    double a = from + shift, b = to + shift;
    if (closed) { const double k = std::floor(a); a -= k; b -= k; } else { a = std::clamp(a, 0.0, 1.0); b = std::clamp(b, 0.0, 1.0); if (b <= a) return {}; }
    QPolygonF out;
    auto point = [&](double t) {
        t = std::min(t, len);
        const size_t i = std::clamp<size_t>(size_t(std::upper_bound(at.begin(), at.end(), t) - at.begin()), 1, at.size() - 1);
        const double d = at[i] - at[i - 1];
        return line[int(i) - 1] + (line[int(i)] - line[int(i) - 1]) * (d > 0 ? std::clamp((t - at[i - 1]) / d, 0.0, 1.0) : 0);
    };
    auto run = [&](double u, double v) { // inside one turn
        out << point(u * len);
        for (size_t i = 1; i < at.size(); ++i) if (at[i] > u * len + 1e-6 && at[i] < v * len - 1e-6) out << line[int(i)];
        out << point(v * len);
    };
    run(a, std::min(b, 1.0));
    if (b > 1) run(0, std::min(b - 1, 1.0));
    return out;
}

double shapeScale(const Clip &c, QSize frame)
{
    if (!c.shape) return 1;
    const double side = std::max({c.shape->w, c.shape->h, .01}) * frame.height();
    return std::max(1e-3, std::min(c.scale, std::max(2.6 * std::max(frame.width(), frame.height()), 512.0) / side));
}

QImage renderShape(const Clip &c, QSize frame)
{
    if (!c.shape) return {};
    const Shape &s = *c.shape;
    const double H = frame.height() * shapeScale(c, frame), stroke = s.stroke * H;
    const bool open = s.open(), head = open && s.head && stroke > 0;
    const QPainterPath path = shapePath(s, H);
    const QRectF b = path.boundingRect();
    const double pad = 2 + stroke * (head ? 3.4 : .8) + (s.shadow ? .05 * H : 0);
    // The picture is centred on the shape, whatever its points.
    const double hw = std::max(std::abs(b.left()), std::abs(b.right())) + pad, hh = std::max(std::abs(b.top()), std::abs(b.bottom())) + pad;
    QImage im(int(std::ceil(hw)) * 2, int(std::ceil(hh)) * 2, QImage::Format_RGBA8888_Premultiplied);
    if (im.isNull()) return im;
    im.fill(Qt::transparent);
    // What is drawn of the outline.
    QPainterPath drawn = path, tip;
    const bool whole = s.from <= 0 && s.to >= 1 && s.shift == 0;
    if (stroke > 0 && (!whole || head)) {
        drawn = {};
        const auto all = path.toSubpathPolygons();
        if (!all.isEmpty()) {
            QPolygonF line = part(all.first(), !open, s.from, s.to, s.shift);
            if (head && line.size() > 1) {
                double len = 0;
                for (int i = 1; i < line.size(); ++i) len += QLineF(line[i - 1], line[i]).length();
                const double size = std::min(4.4 * stroke, len);
                const QPointF end = line.last(), back = part(line, false, 0, 1 - size / std::max(1e-6, len) * .8, 0).value(0) == end ? line.first() : part(line, false, 0, std::max(1e-6, 1 - size / std::max(1e-6, len)), 0).last();
                const QPointF d = end - back; const double l = std::max(1e-6, std::hypot(d.x(), d.y()));
                const QPointF u = d / l, side(-u.y(), u.x());
                tip.addPolygon(QPolygonF{end, end - u * size + side * size * .56, end - u * size - side * size * .56}); tip.closeSubpath();
                line = part(line, false, 0, std::max(1e-6, 1 - size * .7 / std::max(1e-6, len)), 0);
            }
            drawn.addPolygon(line);
            if (s.to - s.from >= 1 && !open) drawn.closeSubpath();
        }
    }
    QPainter p(&im);
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(im.width() / 2.0, im.height() / 2.0);
    QPen pen(s.strokeColour, stroke, Qt::SolidLine, s.dash > 0 ? Qt::FlatCap : Qt::RoundCap, s.round > 0 || open ? Qt::RoundJoin : Qt::MiterJoin);
    if (s.dash > 0) pen.setDashPattern({s.dash, s.dash * .8});
    const bool filled = s.fill != ShapeFill::None && !open;
    auto draw = [&](bool shadow) {
        if (filled) {
            QBrush brush(s.colour);
            if (s.fill == ShapeFill::Linear) brush = across(b, s.angle, s.colour, s.colour2);
            if (s.fill == ShapeFill::Radial) { QRadialGradient g(b.center(), std::max(b.width(), b.height()) / 2); g.setColorAt(0, s.colour); g.setColorAt(1, s.colour2); brush = g; }
            p.fillPath(path, shadow ? QBrush(Qt::black) : brush);
        }
        if (stroke > 0) { QPen k = pen; if (shadow) k.setColor(Qt::black); p.strokePath(drawn, k); if (!tip.isEmpty()) p.fillPath(tip, k.color()); }
    };
    if (s.shadow) { // soft: the same drawing, many times, very light
        const double r = .016 * H;
        p.save(); p.setOpacity(.035);
        p.translate(.008 * H, .012 * H);
        for (int i = 0; i < 16; ++i) { const double a = i * 2.39996, d = std::sqrt((i + .5) / 16) * r; p.translate(std::cos(a) * d, std::sin(a) * d); draw(true); p.translate(-std::cos(a) * d, -std::sin(a) * d); }
        p.restore();
    }
    draw(false);
    return im;
}

} // namespace omc
