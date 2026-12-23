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
    return q.x >= 0 && q.y >= 0 && q.x < B[0].w && q.y < B[0].h && std::isfinite(q.x + q.y);
}

static constexpr int kPat = 24;

double ObjectTracker::match(const Gray &g, const Box &b) const
{
    std::vector<float> s(kPat * kPat);
    const double ca = std::cos(b.rotation), sa = std::sin(b.rotation);
    double mean = 0;
    for (int j = 0; j < kPat; ++j) for (int i = 0; i < kPat; ++i) {
        const double u = ((i + .5) / kPat - .5) * b.w, v = ((j + .5) / kPat - .5) * b.h;
        mean += s[size_t(j * kPat + i)] = g.at(b.x + u * ca - v * sa, b.y + u * sa + v * ca);
    }
    mean /= kPat * kPat;
    double ab = 0, aa = 0;
    for (size_t i = 0; i < s.size(); ++i) { const double d = s[i] - mean; aa += d * d; ab += d * (m_pattern.empty() ? 0 : m_pattern[i]); }
    return aa < 1 ? 0 : ab / std::sqrt(aa);
}

bool ObjectTracker::start(const Pyramid &p, Box b)
{
    m_box = m_first = b;
    m_prev = p;
    const Gray &g = p[0];
    m_pattern.assign(kPat * kPat, 0);
    double mean = 0, var = 0;
    for (int j = 0; j < kPat; ++j) for (int i = 0; i < kPat; ++i) mean += m_pattern[size_t(j * kPat + i)] = g.at(b.x + ((i + .5) / kPat - .5) * b.w, b.y + ((j + .5) / kPat - .5) * b.h);
    mean /= kPat * kPat;
    for (auto &v : m_pattern) { v -= float(mean); var += double(v) * v; }
    if (var < kPat * kPat * 4.0) return false; // flat area: nothing to hold on to
    for (auto &v : m_pattern) v = float(v / std::sqrt(var));
    return pick(g, b).size() >= 4;
}

bool ObjectTracker::step(const Pyramid &next)
{
    const auto pts = pick(m_prev[0], m_box);
    struct M { Point a, b; double e; };
    std::vector<M> m;
    for (auto &p : pts) {
        Point q, back;
        if (!flow(m_prev, next, p, q) || !flow(next, m_prev, q, back)) continue;
        m.push_back({p, q, std::hypot(back.x - p.x, back.y - p.y)});
    }
    std::erase_if(m, [](auto &x) { return x.e > 1.0; });
    if (m.size() < 4) return false;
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
        if (n < 4) return false;
        sx /= n; sy /= n; su /= n; sv /= n;
        double d = 0, p = 0, q = 0;
        for (auto *x : in) { const double X = x->a.x - cx - sx, Y = x->a.y - cy - sy, U = x->b.x - cx - su, V = x->b.y - cy - sv; d += X * X + Y * Y; p += X * U + Y * V; q += X * V - Y * U; }
        if (d > n * 4) { a = p / d; b = q / d; } else { a = 1; b = 0; }
        tx = su - (a * sx - b * sy); ty = sv - (b * sx + a * sy);
    }
    if (inliers < std::max<size_t>(4, m.size() / 4)) return false;
    const double scale = std::hypot(a, b);
    if (scale < .7 || scale > 1.4) return false;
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
    const bool visible = n.x > 0 && n.y > 0 && n.x < g.w && n.y < g.h && n.w > 4 && n.h > 4;
    // Lost when neither the picture nor the points agree any more.
    if (!visible || (best < .25 && inliers < 12)) return false;
    m_box = n;
    m_prev = next;
    return true;
}

TrackResult trackObject(const Project &p, const Clip &c, int64_t frame, QRectF region, const std::function<bool(double)> &progress)
{
    TrackResult res;
    auto say = [](const char *s) { return QCoreApplication::translate("Tracking", s); };
    const auto *m = p.findMedia(c.mediaId);
    if (!m || m->kind != MediaKind::Video) { res.error = say(QT_TRANSLATE_NOOP("Tracking", "Tracking needs a video clip.")); return res; }
    const int64_t first = c.in, last = c.in + c.length - 1, at = std::clamp(c.in + frame - c.start, first, last);
    // Light copies are enough: 720 lines give sub-pixel accuracy.
    const QString proxy = Proxies::find(m->path), path = proxy.isEmpty() ? m->path : proxy;
    const QSize work = m->width >= m->height ? QSize(1280, 720) : QSize(720, 1280);
    VideoDecoder dec(path);
    auto grab = [&](int64_t f) { return dec.frameAt(m->fileTime(p.toSeconds(f)), work); };
    const QImage img = grab(at);
    if (img.isNull()) { res.error = say(QT_TRANSLATE_NOOP("Tracking", "The video cannot be read.")); return res; }
    const double W = img.width(), H = img.height();
    region = region.normalized().intersected(QRectF(0, 0, 1, 1));
    const ObjectTracker::Box box{region.center().x() * W, region.center().y() * H, region.width() * W, region.height() * H, 0};
    ObjectTracker fwd, bwd;
    if (box.w < 8 || box.h < 8 || !fwd.start(ObjectTracker::pyramid(img), box)) {
        res.error = say(QT_TRANSLATE_NOOP("Tracking", "There is not enough detail in this area. Draw the frame around something with edges or texture."));
        return res;
    }
    bwd = fwd;
    auto point = [&](const ObjectTracker::Box &b) {
        auto r = [](double v) { return std::round(v * 1e6) / 1e6; };
        return TrackPoint{r(b.x / W), r(b.y / H), r(b.w / W), r(b.h / H), r(b.rotation)};
    };
    const double total = double(std::max<int64_t>(1, last - first));
    double done = 0;
    std::vector<TrackPoint> after{point(box)}, before;
    // Decoding runs one picture ahead of the search.
    auto prepare = [](QImage i) { return i.isNull() ? ObjectTracker::Pyramid() : ObjectTracker::pyramid(i); };
    std::future<ObjectTracker::Pyramid> ahead;
    for (int64_t f = at + 1; f <= last; ++f) {
        auto now = ahead.valid() ? ahead.get() : prepare(grab(f));
        if (f < last) ahead = std::async(std::launch::async, [&, f] { return prepare(grab(f + 1)); });
        if (now.empty() || !fwd.step(now)) { res.lostAfter = true; break; }
        after.push_back(point(fwd.box()));
        if (!progress(++done / total)) { if (ahead.valid()) ahead.wait(); return res; }
    }
    if (ahead.valid()) ahead.wait();
    // Backwards: small groups are decoded forwards, then used in reverse.
    for (int64_t hi = at - 1; hi >= first && !res.lostBefore; hi -= 24) {
        const int64_t lo = std::max(first, hi - 23);
        std::vector<QImage> group;
        for (int64_t f = lo; f <= hi; ++f) group.push_back(grab(f));
        for (size_t i = group.size(); i-- > 0;) {
            if (group[i].isNull() || !bwd.step(prepare(group[i]))) { res.lostBefore = true; break; }
            before.push_back(point(bwd.box()));
            if (!progress(++done / total)) return res;
        }
    }
    auto mo = std::make_shared<Motion>();
    mo->fps = p.fps.value();
    mo->first = at - int64_t(before.size());
    mo->points.assign(before.rbegin(), before.rend());
    mo->points.insert(mo->points.end(), after.begin(), after.end());
    res.motion = mo;
    return res;
}

} // namespace omc
