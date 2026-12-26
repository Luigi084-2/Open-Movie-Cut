// SPDX-License-Identifier: GPL-3.0-or-later
#include "ObjectTracker.h"
#include "media/Media.h"
#include "media/Proxies.h"
#include <QCoreApplication>
#include <algorithm>
#include <cmath>
#include <future>
#include <thread>

namespace omc {

float ObjectTracker::Gray::at(double x, double y) const
{
    x = std::clamp(x, 0.0, double(w - 1)); y = std::clamp(y, 0.0, double(h - 1));
    const int i = std::min(int(x), w - 2), j = std::min(int(y), h - 2);
    const float fx = float(x - i), fy = float(y - j);
    const float *p = &v[size_t(j) * size_t(w) + size_t(i)];
    return (p[0] * (1 - fx) + p[1] * fx) * (1 - fy) + (p[w] * (1 - fx) + p[w + 1] * fx) * fy;
}

ObjectTracker::Pyramid ObjectTracker::pyramid(const QImage &im)
{
    Pyramid out(1);
    Gray &g = out[0];
    g.w = im.width(); g.h = im.height();
    g.v.resize(size_t(g.w) * size_t(g.h));
    for (int y = 0; y < g.h; ++y) {
        const uchar *s = im.constScanLine(y);
        float *d = &g.v[size_t(y) * size_t(g.w)];
        for (int x = 0; x < g.w; ++x, s += 4) d[x] = float(s[0]) * .299f + float(s[1]) * .587f + float(s[2]) * .114f;
    }
    while (out.size() < 5 && std::min(out.back().w, out.back().h) >= 48) {
        const Gray &a = out.back();
        Gray b; b.w = a.w / 2; b.h = a.h / 2; b.v.resize(size_t(b.w) * size_t(b.h));
        auto px = [&](int x, int y) { return a.v[size_t(std::clamp(y, 0, a.h - 1)) * size_t(a.w) + size_t(std::clamp(x, 0, a.w - 1))]; };
        for (int y = 0; y < b.h; ++y) for (int x = 0; x < b.w; ++x) {
            const int X = x * 2, Y = y * 2; float s = 0;
            for (int j = -1; j <= 2; ++j) for (int i = -1; i <= 2; ++i) s += px(X + i, Y + j) * ((i == 0 || i == 1) ? 3.f : 1.f) * ((j == 0 || j == 1) ? 3.f : 1.f);
            b.v[size_t(y) * size_t(b.w) + size_t(x)] = s / 64.f;
        }
        out.push_back(std::move(b));
    }
    return out;
}

bool ObjectTracker::inside(double x, double y) const
{
    if (m_outline.empty()) return true;
    bool in = false;
    for (size_t i = 0, j = m_outline.size() - 1; i < m_outline.size(); j = i++) {
        const QPointF a = m_outline[i], b = m_outline[j];
        if ((a.y() > y) != (b.y() > y) && x < (b.x() - a.x()) * (y - a.y()) / (b.y() - a.y()) + a.x()) in = !in;
    }
    return in;
}

double ObjectTracker::visible(const Gray &g, const Box &b) const
{
    const double ca = std::cos(b.rotation), sa = std::sin(b.rotation);
    const double rx = (std::abs(b.w * ca) + std::abs(b.h * sa)) / 2, ry = (std::abs(b.w * sa) + std::abs(b.h * ca)) / 2;
    if (b.x >= rx && b.y >= ry && b.x + rx <= g.w && b.y + ry <= g.h) return 1;
    int in = 0, all = 0;
    for (int j = 0; j < 40; ++j) for (int i = 0; i < 40; ++i) {
        const double u = (i + .5) / 40 - .5, v = (j + .5) / 40 - .5;
        if (!inside(u * 2, v * 2)) continue;
        const double x = b.x + u * b.w * ca - v * b.h * sa, y = b.y + u * b.w * sa + v * b.h * ca;
        ++all; in += x >= 0 && y >= 0 && x < g.w && y < g.h;
    }
    return all ? double(in) / all : 0;
}

std::vector<ObjectTracker::Point> ObjectTracker::pick(const Gray &g, const Box &b) const
{
    // Best corner (Shi-Tomasi) of each cell of a 12 x 12 grid inside the box.
    struct C { Point p; double s; };
    std::vector<C> c;
    const double ca = std::cos(b.rotation), sa = std::sin(b.rotation);
    constexpr int n = 12;
    for (int gy = 0; gy < n; ++gy) for (int gx = 0; gx < n; ++gx) {
        C best{{0, 0}, 0};
        for (int k = 0; k < 9; ++k) {
            const double u = ((gx + (k % 3 + .5) / 3) / n - .5) * b.w * .94, v = ((gy + (k / 3 + .5) / 3) / n - .5) * b.h * .94;
            const double x = b.x + u * ca - v * sa, y = b.y + u * sa + v * ca;
            if (!inside(u / b.w * 2, v / b.h * 2)) continue;
            if (x < 6 || y < 6 || x > g.w - 7 || y > g.h - 7) continue;
            double xx = 0, yy = 0, xy = 0;
            for (int j = -3; j <= 3; ++j) for (int i = -3; i <= 3; ++i) {
                const double dx = g.at(x + i + 1, y + j) - g.at(x + i - 1, y + j), dy = g.at(x + i, y + j + 1) - g.at(x + i, y + j - 1);
                xx += dx * dx; yy += dy * dy; xy += dx * dy;
            }
            const double s = (xx + yy) / 2 - std::sqrt((xx - yy) * (xx - yy) / 4 + xy * xy);
            if (s > best.s) best = {{x, y}, s};
        }
        if (best.s > 60) c.push_back(best);
    }
    std::sort(c.begin(), c.end(), [](auto &a, auto &b) { return a.s > b.s; });
    if (c.size() > 80) c.resize(80);
    std::vector<Point> out;
    for (auto &x : c) out.push_back(x.p);
    return out;
}

bool ObjectTracker::flow(const Pyramid &A, const Pyramid &B, Point p, Point &q)
{
    constexpr int R = 7;
    double dx = 0, dy = 0;
    for (int l = int(std::min(A.size(), B.size())) - 1; l >= 0; --l) {
        const Gray &a = A[size_t(l)], &b = B[size_t(l)];
        const double k = 1.0 / (1 << l), x = (p.x + .5) * k - .5, y = (p.y + .5) * k - .5;
        dx *= 2; dy *= 2;
        double xx = 0, yy = 0, xy = 0;
        float gx[(2 * R + 1) * (2 * R + 1)], gy[(2 * R + 1) * (2 * R + 1)], t[(2 * R + 1) * (2 * R + 1)];
        int n = 0;
        for (int j = -R; j <= R; ++j) for (int i = -R; i <= R; ++i, ++n) {
            t[n] = a.at(x + i, y + j);
            gx[n] = (a.at(x + i + 1, y + j) - a.at(x + i - 1, y + j)) / 2; gy[n] = (a.at(x + i, y + j + 1) - a.at(x + i, y + j - 1)) / 2;
            xx += gx[n] * gx[n]; yy += gy[n] * gy[n]; xy += gx[n] * gy[n];
        }
        const double det = xx * yy - xy * xy;
        if (det < 1e-3 * (xx + yy) * (xx + yy) || det < 1) { if (l) continue; return false; }
        for (int it = 0; it < 16; ++it) {
            double ex = 0, ey = 0; n = 0;
            for (int j = -R; j <= R; ++j) for (int i = -R; i <= R; ++i, ++n) { const double d = t[n] - b.at(x + dx + i, y + dy + j); ex += d * gx[n]; ey += d * gy[n]; }
            const double ux = (yy * ex - xy * ey) / det, uy = (xx * ey - xy * ex) / det;
            dx += ux; dy += uy;
            if (ux * ux + uy * uy < 1e-4) break;
        }
    }
    q = {p.x + dx, p.y + dy};
    // Closer to the edge, the window holds nothing of the object any more.
    return q.x >= 4 && q.y >= 4 && q.x < B[0].w - 4 && q.y < B[0].h - 4 && std::isfinite(q.x + q.y);
}

static constexpr int kPat = 24;

double ObjectTracker::match(const Gray &g, const Box &b) const
{
    // Only what belongs to the object and is still in the picture counts.
    const double ca = std::cos(b.rotation), sa = std::sin(b.rotation);
    double n = 0, s = 0, t = 0, ss = 0, tt = 0, st = 0; int all = 0;
    for (int j = 0; j < kPat; ++j) for (int i = 0; i < kPat; ++i) {
        const size_t k = size_t(j * kPat + i);
        if (!m_inside[k]) continue;
        ++all;
        const double u = ((i + .5) / kPat - .5) * b.w, v = ((j + .5) / kPat - .5) * b.h, x = b.x + u * ca - v * sa, y = b.y + u * sa + v * ca;
        if (x < 0 || y < 0 || x > g.w - 1 || y > g.h - 1) continue;
        const double c = g.at(x, y), d = m_pattern[k];
        ++n; s += c; t += d; ss += c * c; tt += d * d; st += c * d;
    }
    if (n < 24 || n < all * .2) return 0;
    const double a = ss - s * s / n, e = tt - t * t / n;
    return a < 1 || e < 1 ? 0 : (st - s * t / n) / std::sqrt(a * e);
}

bool ObjectTracker::start(const Pyramid &p, Box b, const std::vector<QPointF> &outline)
{
    m_box = m_first = b;
    m_prev = p;
    m_outline = outline;
    m_moving = m_out = false;
    const Gray &g = p[0];
    m_pattern.assign(kPat * kPat, 0); m_inside.assign(kPat * kPat, 0);
    double mean = 0, var = 0, n = 0;
    for (int j = 0; j < kPat; ++j) for (int i = 0; i < kPat; ++i) {
        const size_t k = size_t(j * kPat + i);
        const double u = (i + .5) / kPat - .5, v = (j + .5) / kPat - .5;
        if (!inside(u * 2, v * 2)) continue;
        m_inside[k] = 1; ++n;
        mean += m_pattern[k] = g.at(b.x + u * b.w, b.y + v * b.h);
    }
    if (n < 24) return false; // too thin
    mean /= n;
    for (size_t k = 0; k < m_pattern.size(); ++k) if (m_inside[k]) var += (m_pattern[k] - mean) * (m_pattern[k] - mean);
    if (var < n * 4.0) return false; // flat area: nothing to hold on to
    return pick(g, b).size() >= 4;
}

bool ObjectTracker::coast(const Pyramid &next)
{
    const Gray &g = next[0];
    const double seen = visible(g, m_box);
    if (!m_moving || seen > .85) return false; // simply lost
    Box n{m_box.x + m_speed.x, m_box.y + m_speed.y, m_box.w * m_speed.w, m_box.h * m_speed.w, m_box.rotation + m_speed.rotation};
    const double left = visible(g, n);
    Box later = m_box; later.x += m_speed.x * 10; later.y += m_speed.y * 10;
    if (visible(g, later) >= seen) return false; // not on its way out
    m_box = n; m_prev = next;
    m_out = left <= .01;
    return !m_out;
}

bool ObjectTracker::step(const Pyramid &next)
{
    if (m_out) return false;
    const auto pts = pick(m_prev[0], m_box);
    struct M { Point a, b; double e; };
    std::vector<M> m;
    for (auto &p : pts) {
        Point q, back;
        if (!flow(m_prev, next, p, q) || !flow(next, m_prev, q, back)) continue;
        m.push_back({p, q, std::hypot(back.x - p.x, back.y - p.y)});
    }
    std::erase_if(m, [](auto &x) { return x.e > 1.0; });
    if (m.size() < 4) return coast(next);
    // Similarity transform by trimmed least squares, starting from the median shift.
    auto median = [](std::vector<double> v) { std::nth_element(v.begin(), v.begin() + long(v.size() / 2), v.end()); return v[v.size() / 2]; };
    std::vector<double> vx, vy;
    for (auto &x : m) { vx.push_back(x.b.x - x.a.x); vy.push_back(x.b.y - x.a.y); }
    double a = 1, b = 0, tx = median(vx), ty = median(vy); // about the box centre
    const double cx = m_box.x, cy = m_box.y, spread = std::max(m_box.w, m_box.h);
    size_t inliers = 0;
    for (int it = 0; it < 6; ++it) {
        const double tol = it == 0 ? std::max(3.0, spread * .08) : it < 3 ? 2.5 : 1.5;
        double n = 0, sx = 0, sy = 0, su = 0, sv = 0;
        std::vector<const M *> in;
        for (auto &x : m) {
            const double X = x.a.x - cx, Y = x.a.y - cy;
            if (std::hypot(a * X - b * Y + cx + tx - x.b.x, b * X + a * Y + cy + ty - x.b.y) < tol) { in.push_back(&x); ++n; sx += X; sy += Y; su += x.b.x - cx; sv += x.b.y - cy; }
        }
        inliers = in.size();
        if (n < 4) return coast(next);
        sx /= n; sy /= n; su /= n; sv /= n;
        double d = 0, p = 0, q = 0;
        for (auto *x : in) { const double X = x->a.x - cx - sx, Y = x->a.y - cy - sy, U = x->b.x - cx - su, V = x->b.y - cy - sv; d += X * X + Y * Y; p += X * U + Y * V; q += X * V - Y * U; }
        if (d > n * 4) { a = p / d; b = q / d; } else { a = 1; b = 0; }
        tx = su - (a * sx - b * sy); ty = sv - (b * sx + a * sy);
    }
    if (inliers < std::max<size_t>(4, m.size() / 4)) return coast(next);
    const double scale = std::hypot(a, b);
    if (scale < .7 || scale > 1.4) return coast(next);
    Box n{m_box.x + tx, m_box.y + ty, m_box.w * scale, m_box.h * scale, m_box.rotation + std::atan2(b, a)};
    const Gray &g = next[0];
    // Pull back towards the very first pattern: small search around the prediction.
    double best = match(g, n);
    if (best > .5) {
        double r = std::max(1.0, std::min(n.w, n.h) * .02), s = .015, t = .015;
        for (int pass = 0; pass < 5; ++pass, r /= 2, s /= 2, t /= 2)
            for (int axis = 0; axis < 4; ++axis) for (int dir : {-1, 1}) {
                Box c = n;
                if (axis == 0) c.x += dir * r; else if (axis == 1) c.y += dir * r; else if (axis == 2) { c.w *= 1 + dir * s; c.h *= 1 + dir * s; } else c.rotation += dir * t;
                if (const double k = match(g, c); k > best + 1e-4) { best = k; n = c; }
            }
    }
    // Lost when neither the picture nor the points agree any more.
    if (n.w <= 4 || n.h <= 4 || (best < .25 && inliers < 12)) return coast(next);
    const double seen = visible(g, n);
    if (seen < .5 && m_moving) { // mostly out: what stays in the box is soon the background, which must not hold it back
        const double was = std::hypot(m_speed.x, m_speed.y), now = std::hypot(n.x - m_box.x, n.y - m_box.y);
        if (best < .6 && now < was * .5 && visible(g, m_box) < .85) return coast(next);
    }
    const double k = m_moving ? .35 : 1;
    const Box v{n.x - m_box.x, n.y - m_box.y, n.w / m_box.w, 0, n.rotation - m_box.rotation};
    m_speed = {m_speed.x + (v.x - m_speed.x) * k, m_speed.y + (v.y - m_speed.y) * k, m_moving ? m_speed.w + (v.w - m_speed.w) * k : v.w, 0, m_speed.rotation + (v.rotation - m_speed.rotation) * k};
    m_moving = true;
    m_out = seen <= .01;
    if (m_out) return false;
    m_box = n;
    m_prev = next;
    return true;
}

TrackResult trackObject(const Project &p, const Clip &clip, int64_t frame, QRectF region, const std::function<bool(double)> &progress,
                        MaskShape shape, const std::vector<QPointF> &points, bool curved)
{
    TrackResult res;
    auto say = [](const char *s) { return QCoreApplication::translate("Tracking", s); };
    const auto *m = p.findMedia(clip.mediaId);
    if (!m || m->kind != MediaKind::Video) { res.error = say(QT_TRANSLATE_NOOP("Tracking", "Tracking needs a video clip.")); return res; }
    // Backwards, or at changing speeds: the film itself is followed, picture after picture.
    Clip c = clip;
    if (clip.still >= 0) { res.error = say(QT_TRANSLATE_NOOP("Tracking", "A still picture has nothing to follow.")); return res; }
    if (clip.mirror >= 0 || !clip.ramp.empty()) {
        const double a = p.sourceSeconds(clip, clip.start), b = p.sourceSeconds(clip, clip.end() - 1), lo = std::max(0.0, std::min(a, b)), hi = std::max(a, b);
        auto at = [&](double s) { return int64_t(std::llround(s * p.fps.value())); };
        const int64_t now = at(std::clamp(p.sourceSeconds(clip, std::clamp(frame, clip.start, clip.end() - 1)), lo, hi));
        c.mirror = -1; c.ramp.clear(); c.speed = 1; c.start = 0; c.in = at(lo); c.length = std::max<int64_t>(1, at(hi) - at(lo) + 1);
        frame = now - c.in;
    }
    const int64_t first = c.in, last = c.in + c.length - 1, at = std::clamp(c.in + frame - c.start, first, last);
    // Light copies are enough: 720 lines give sub-pixel accuracy.
    const QString proxy = Proxies::find(m->path), path = proxy.isEmpty() ? m->path : proxy;
    const QSize work = m->width >= m->height ? QSize(1280, 720) : QSize(720, 1280);
    VideoDecoder dec(path);
    auto grab = [&](int64_t f) { return dec.frameAt(m->fileTime(p.toSeconds(f) * c.speed), work); };
    const QImage img = grab(at);
    if (img.isNull()) { res.error = say(QT_TRANSLATE_NOOP("Tracking", "The video cannot be read.")); return res; }
    const double W = img.width(), H = img.height();
    region = region.normalized().intersected(QRectF(0, 0, 1, 1));
    const ObjectTracker::Box box{region.center().x() * W, region.center().y() * H, region.width() * W, region.height() * H, 0};
    std::vector<QPointF> outline;
    if (shape == MaskShape::Ellipse) for (int i = 0; i < 32; ++i) outline.push_back({std::cos(i * 6.283185307 / 32), std::sin(i * 6.283185307 / 32)});
    if (shape == MaskShape::Free) outline = outlineOf(points, curved, 64);
    ObjectTracker fwd, bwd;
    if (box.w < 8 || box.h < 8 || !fwd.start(ObjectTracker::pyramid(img), box, outline)) {
        res.error = say(QT_TRANSLATE_NOOP("Tracking", "There is not enough detail in this area. Draw the frame around something with edges or texture."));
        return res;
    }
    bwd = fwd;
    auto point = [&](const ObjectTracker::Box &b) {
        auto r = [](double v) { return std::round(v * 1e6) / 1e6; };
        return TrackPoint{r(b.x / W), r(b.y / H), r(b.w / W), r(b.h / H), r(b.rotation)};
    };
    auto mo = std::make_shared<Motion>();
    const double total = double(std::max<int64_t>(1, last - first));
    double done = 0;
    std::vector<TrackPoint> after{point(box)}, before;
    // Decoding runs one picture ahead of the search.
    auto prepare = [](QImage i) { return i.isNull() ? ObjectTracker::Pyramid() : ObjectTracker::pyramid(i); };
    std::future<ObjectTracker::Pyramid> ahead;
    for (int64_t f = at + 1; f <= last; ++f) {
        auto now = ahead.valid() ? ahead.get() : prepare(grab(f));
        if (f < last) ahead = std::async(std::launch::async, [&, f] { return prepare(grab(f + 1)); });
        if (now.empty() || !fwd.step(now)) { (fwd.out() ? mo->outAfter : res.lostAfter) = true; break; }
        after.push_back(point(fwd.box()));
        if (!progress(++done / total)) { if (ahead.valid()) ahead.wait(); return res; }
    }
    if (ahead.valid()) ahead.wait();
    // Backwards: small groups are decoded forwards, then used in reverse.
    for (int64_t hi = at - 1; hi >= first && !res.lostBefore && !mo->outBefore; hi -= 24) {
        const int64_t lo = std::max(first, hi - 23);
        std::vector<QImage> group;
        for (int64_t f = lo; f <= hi; ++f) group.push_back(grab(f));
        for (size_t i = group.size(); i-- > 0;) {
            if (group[i].isNull() || !bwd.step(prepare(group[i]))) { (bwd.out() ? mo->outBefore : res.lostBefore) = true; break; }
            before.push_back(point(bwd.box()));
            if (!progress(++done / total)) return res;
        }
    }
    mo->fps = p.fps.value() / c.speed;
    mo->first = at - int64_t(before.size());
    mo->points.assign(before.rbegin(), before.rend());
    mo->points.insert(mo->points.end(), after.begin(), after.end());
    res.motion = mo;
    return res;
}

} // namespace omc
