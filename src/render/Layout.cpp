// SPDX-License-Identifier: GPL-3.0-or-later
#include "Layout.h"
#include "Drawing.h"
#include "Soft.h"
#include "core/Curves.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <algorithm>
#include <cmath>
#include <mutex>

namespace omc {

QSizeF sourceSize(const Project &p, const Clip &c)
{
    if (c.kind == ClipKind::Adjust) return QSizeF(p.width, p.height);
    const auto *m = c.kind == ClipKind::Media ? p.findMedia(c.mediaId) : nullptr;
    return m && m->kind != MediaKind::Model && m->width > 0 ? QSizeF(m->width, m->height) : QSizeF();
}

const Clip *clipOfTracker(const Project &p, const QString &id, int64_t f, const Tracker **out)
{
    const Clip *best = nullptr;
    int64_t dist = INT64_MAX;
    for (auto &t : p.tracks)
        for (auto &c : t.clips)
            for (auto &k : c.trackers) {
                if (k.id != id || !k.motion) continue;
                const int64_t d = f < c.start ? c.start - f : f >= c.end() ? f - c.end() + 1 : 0;
                if (d < dist) { dist = d; best = &c; if (out) *out = &k; }
            }
    return best;
}

static double largest(const Clip &c, const char *id, double now)
{
    const auto k = c.curves.find(QLatin1String(id));
    if (k != c.curves.end()) { now = 0; for (auto &x : k->second) now = std::max(now, x.value); }
    return now;
}
double largestScale(const Clip &c) { return std::clamp(largest(c, "scale", c.scale), 0.05, 4.0); }
double titleSize(const Clip &c) { return std::max(0.001, largestScale(c) * largest(c, "textSize", c.textSize)); }

static QTransform basic(const Project &p, const Clip &c, QSizeF im, QSize out, const Clip &moving)
{
    double kx, ky;
    if (const QSizeF s = sourceSize(p, c); !s.isEmpty()) { // fit inside the frame, then apply the clip scale
        const QSizeF fit = s.scaled(QSizeF(out), Qt::KeepAspectRatio) * c.scale;
        kx = fit.width() / im.width(); ky = fit.height() / im.height();
    } else if (c.object || c.kind == ClipKind::Particles) kx = ky = c.scale; // drawn straight at its place
    else if (c.kind == ClipKind::Shape) kx = ky = c.scale / shapeScale(c, out);
    else kx = ky = c.scale * c.textSize / titleSize(moving); // titles are drawn at their final size
    QTransform t;
    t.translate(out.width() * (0.5 + c.x), out.height() * (0.5 + c.y));
    t.rotate(c.rotation);
    t.scale(kx, ky);
    t.translate(-im.width() / 2, -im.height() / 2);
    // A title drawn at its final size stays sharp only on whole pixels.
    if (c.kind == ClipKind::Title && moving.curves.empty() && c.rotation == 0 && c.followId.isEmpty() && std::abs(kx - 1) < 1e-9) t = QTransform::fromTranslate(std::round(t.dx()), std::round(t.dy()));
    return t;
}

QTransform placement(const Project &p, const Clip &cc, QSizeF im, QSize out, int64_t f)
{
    Clip live;
    if (!cc.curves.empty()) live = clipAt(cc, double(f));
    const Clip &c = cc.curves.empty() ? cc : live;
    QTransform t = basic(p, c, im, out, cc);
    if (!c.lockId.isEmpty())
        for (auto &k : c.trackers)
            if (k.id == c.lockId && k.motion) { // cancel the motion since the start of the clip
                const auto a = k.motion->at(sourceSeconds(p, c, c.start)), b = k.motion->at(sourceSeconds(p, c, f));
                const QPointF d = t.map(QPointF(a.x * im.width(), a.y * im.height())) - t.map(QPointF(b.x * im.width(), b.y * im.height()));
                t = t * QTransform::fromTranslate(d.x(), d.y());
            }
    if (c.followId.isEmpty()) return t;
    const Tracker *k = nullptr;
    const Clip *target = clipOfTracker(p, c.followId, f, &k);
    if (!target || target == &cc || !target->followId.isEmpty()) return t; // no chains, no loops
    const int64_t g = std::clamp(f, target->start, target->end() - 1);
    const QSizeF s = sourceSize(p, *target);
    const auto now = k->motion->at(sourceSeconds(p, *target, g));
    const auto ref = k->motion->at(sourceSeconds(p, *target, std::clamp(c.start, target->start, target->end() - 1)));
    const QPointF at = placement(p, *target, s, out, g).map(QPointF(now.x * s.width(), now.y * s.height()));
    const double zoom = c.followScale && ref.w * ref.h > 0 ? std::sqrt(now.w * now.h / (ref.w * ref.h)) : 1;
    const QPointF centre(out.width() / 2.0, out.height() / 2.0);
    QTransform m; // the offset chosen by the user grows and turns with the object
    m.translate(at.x(), at.y());
    if (c.followRotation) m.rotate((now.rotation - ref.rotation) * 180 / 3.14159265358979);
    m.scale(zoom, zoom);
    m.translate(-centre.x(), -centre.y());
    return t * m;
}

bool followedOut(const Project &p, const Clip &c, int64_t f)
{
    if (c.followId.isEmpty()) return false;
    const Tracker *k = nullptr;
    const Clip *t = clipOfTracker(p, c.followId, f, &k);
    return t && t != &c && t->followId.isEmpty() && !k->motion->visible(sourceSeconds(p, *t, std::clamp(f, t->start, t->end() - 1)));
}

static Mask moveMask(const Project &p, const Clip &c, int64_t f, Mask m, bool back)
{
    for (auto &k : c.trackers) {
        if (k.id != m.followId || !k.motion || k.motion->points.empty()) continue;
        const auto a = k.motion->at(sourceSeconds(p, c, back ? f : c.start)), b = k.motion->at(sourceSeconds(p, c, back ? c.start : f));
        const double kx = a.w > 0 ? b.w / a.w : 1, ky = a.h > 0 ? b.h / a.h : 1;
        m.x = b.x + (m.x - a.x) * kx; m.y = b.y + (m.y - a.y) * ky; m.w *= kx; m.h *= ky;
        m.rotation += (b.rotation - a.rotation) * 180 / 3.14159265358979;
    }
    return m;
}
Mask maskAt(const Project &p, const Clip &c, int64_t f) { return moveMask(p, c, f, c.curves.empty() ? c.mask : clipAt(c, double(f)).mask, false); }
Mask maskFromFrame(const Project &p, const Clip &c, int64_t f, Mask m) { return moveMask(p, c, f, std::move(m), true); }

static double blurSigma(const Fx &x, double height) { return x.blur * x.blur * height * .11; }

void addSoft(Layer &l, double height)
{
    if (l.fx.neutral() || l.image.isNull() || l.params.empty()) return;
    const double H = height > 0 ? height : l.image.height();
    auto put = [&](size_t k, std::shared_ptr<const SoftImage> s) {
        if (!s) return false;
        l.params[479 + k * 3] = float(s->w); l.params[480 + k * 3] = float(s->h);
        l.soft[k] = std::move(s);
        return true;
    };
    if (const double r = blurSigma(l.fx, H); r >= 3 && put(0, softImage(l.image, r))) l.params[473] = 1;
    if (l.fx.glow > 0 && put(1, softImage(l.image, H * .028, .5f))) l.params[484] = float(l.fx.glow);
}

static bool hides(const Tracker &t, double sec) { return t.hide != Hide::None && t.motion && !t.motion->points.empty() && t.motion->visible(sec); }

std::vector<float> effectParams(const Project &p, const Clip &c, QSizeF im, int64_t frame, int lutN, bool convert, double height)
{
    if (!c.curves.empty()) return effectParams(p, clipAt(c, double(frame)), im, frame, lutN, convert, height);
    const double sec = sourceSeconds(p, c, frame);
    int masks = 0;
    for (auto &t : c.trackers) masks += hides(t, sec);
    const Grade &g = c.grade;
    if (!masks && g.neutral() && !c.key.on && !convert && c.mask.shape == MaskShape::None && c.fx.neutral() && c.kind != ClipKind::Particles) return {};
    std::vector<float> v(kParams, 0.f);
    auto set = [&](int i, double x) { v[size_t(i)] = float(x); };
    Grade colour = g; colour.sharpen = colour.denoise = 0;
    set(0, !colour.neutral());
    set(1, g.exposure); set(2, g.contrast); set(3, g.highlights); set(4, g.shadows); set(5, g.whites); set(6, g.blacks);
    set(7, g.temperature); set(8, g.tint); set(9, g.saturation); set(10, g.vibrance); set(11, g.hue * 3.14159265358979 / 180);
    for (int i = 0; i < 3; ++i) { set(12 + i, g.lift[size_t(i)]); set(15 + i, std::max(0.05, g.gamma[size_t(i)])); set(18 + i, g.gain[size_t(i)]); }
    set(21, g.vignette); set(22, g.sharpen); set(23, lutN); set(24, g.lutMix); set(26, g.grain); set(27, double(frame % 997));
    int n = 0;
    for (auto &t : c.trackers) {
        if (!hides(t, sec) || n >= 4) continue;
        const auto q = t.motion->at(sec);
        const int slot = n++, b = 29 + slot * 8;
        set(b, int(t.hide)); set(b + 1, q.x * im.width()); set(b + 2, q.y * im.height());
        set(b + 3, std::max(1.0, q.w * im.width() * t.grow / 2)); set(b + 4, std::max(1.0, q.h * im.height() * t.grow / 2));
        set(b + 5, q.rotation); set(b + 6, t.amount); set(b + 7, t.shape == MaskShape::Ellipse);
        if (t.shape == MaskShape::Free && t.points.size() > 2) {
            const double w = v[size_t(b + 3)], h = v[size_t(b + 4)];
            const auto o = outlineOf(t.points, t.curved, 32);
            double reach[2] = {0, 0};
            int k = 0;
            for (auto &q : o) {
                if (k == 32) break;
                set(208 + slot * 64 + k * 2, q.x() * w); set(209 + slot * 64 + k * 2, q.y() * h); ++k;
                reach[0] = std::max(reach[0], std::abs(q.x() * w)); reach[1] = std::max(reach[1], std::abs(q.y() * h));
            }
            const double edge = 0.05 * std::min(w, h);
            set(b + 7, k); set(464 + slot * 2, reach[0] + edge); set(465 + slot * 2, reach[1] + edge);
        }
    }
    set(28, n);
    if (c.key.on) {
        const double H = height > 0 ? height : im.height(), choke = std::abs(c.key.choke), edge = c.key.edge;
        set(488, c.key.mode); set(492, c.key.black); set(493, 1 / std::max(.02, c.key.white - c.key.black)); set(494, c.key.show);
        if (choke > 0 || edge > 0) { set(489, std::max(1.2, std::max(choke, edge) * H * .02)); set(490, .5 + .44 * c.key.choke); set(491, .05 + .45 * std::max(edge, .25 * (1 - choke))); }
        // The colour to remove, in chroma whatever its light.
        const double kr = (c.key.colour >> 16 & 255) / 255.0, kg = (c.key.colour >> 8 & 255) / 255.0, kb = (c.key.colour & 255) / 255.0, lk = kr * 0.2126 + kg * 0.7152 + kb * 0.0722, f = std::max(lk + 0.12, 0.2);
        const double qx = (kb - lk) / f, qy = (kr - lk) / f;
        set(495, qx); set(496, qy); set(497, std::max(std::hypot(qx, qy), 0.001)); set(498, c.key.softness * 0.6 + 0.004); set(499, c.key.spill);
        set(62, 0.001 + c.key.tolerance * (c.key.mode ? 1 : 0.6));
    }
    if (const Fx &x = c.fx; !x.neutral()) {
        const double H = height > 0 ? height : im.height(), sigma = blurSigma(x, H);
        if (sigma < 3) set(472, sigma * 2);
        set(474, x.aberration * x.aberration * H * .09); set(475, x.pixels > 0 ? std::max(2.0, x.pixels * x.pixels * H * .16) : 0); set(476, x.glitch); set(477, x.wave * x.wave * H * .05);
        set(485, 1); set(486, x.blur > 0 || x.pixels > 0 || x.aberration > 0); set(487, std::fmod(p.toSeconds(frame), 2 * 3.14159265358979));
    }
    set(64, convert); set(74, g.denoise);
    if (c.mask.shape != MaskShape::None) {
        const Mask m = maskAt(p, c, frame);
        const double w = std::max(1.0, m.w * im.width() / 2), h = std::max(1.0, m.h * im.height() / 2);
        set(65, int(m.shape)); set(66, m.x * im.width()); set(67, m.y * im.height()); set(68, w); set(69, h);
        set(70, m.rotation * 3.14159265358979 / 180); set(71, m.feather * 2 * std::min(w, h)); set(72, m.invert); set(73, m.colourOnly);
        if (m.shape == MaskShape::Free) {
            const auto o = m.outline();
            double box[4] = {1e9, 1e9, -1e9, -1e9};
            int n = 0;
            for (auto &q : o) {
                if (n == 64) break;
                const double x = q.x() * w, y = q.y() * h;
                set(80 + n * 2, x); set(81 + n * 2, y); ++n;
                box[0] = std::min(box[0], x); box[1] = std::min(box[1], y); box[2] = std::max(box[2], x); box[3] = std::max(box[3], y);
            }
            set(75, n);
            for (int i = 0; i < 4; ++i) set(76 + i, box[i]);
        }
    }
    return v;
}

std::vector<float> effectParams(const Clip &c, QSizeF im, int64_t frame, int lutN) { static const Project none; return effectParams(none, c, im, frame, lutN, false); }

static std::shared_ptr<const Lut> parseCube(const QString &path, QString *error)
{
    auto fail = [&](const char *m) { if (error) *error = QCoreApplication::translate("Lut", m); return std::shared_ptr<const Lut>(); };
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) { if (error) *error = f.errorString(); return {}; }
    if (f.size() > 64 << 20) return fail(QT_TRANSLATE_NOOP("Lut", "This is not a valid .cube file."));
    int n = 0; bool oneD = false;
    double lo[3] = {0, 0, 0}, hi[3] = {1, 1, 1};
    std::vector<float> v;
    static const QRegularExpression ws("\\s+");
    while (!f.atEnd()) {
        const QString line = QString::fromLatin1(f.readLine()).trimmed();
        if (line.isEmpty() || line.startsWith('#')) continue;
        const auto w = line.split(ws);
        if (w[0] == "LUT_3D_SIZE" || w[0] == "LUT_1D_SIZE") { n = w.value(1).toInt(); oneD = w[0] == "LUT_1D_SIZE"; continue; }
        if (w[0] == "DOMAIN_MIN" || w[0] == "DOMAIN_MAX") { for (int i = 0; i < 3; ++i) (w[0] == "DOMAIN_MIN" ? lo : hi)[i] = w.value(i + 1).toDouble(); continue; }
        bool ok = w.size() >= 3; float x[3] = {};
        for (int i = 0; ok && i < 3; ++i) { x[i] = w[i].toFloat(&ok); ok = ok && std::isfinite(x[i]); }
        if (ok) v.insert(v.end(), x, x + 3); // titles and unknown keywords are skipped
    }
    if (n < 2 || (oneD ? n > 65536 : n > 129) || v.size() != size_t(oneD ? n : n * n * n) * 3) return fail(QT_TRANSLATE_NOOP("Lut", "This is not a valid .cube file."));
    const int N = oneD ? 33 : std::min(n, 65); // larger tables are resampled
    const bool plain = lo[0] == 0 && lo[1] == 0 && lo[2] == 0 && hi[0] == 1 && hi[1] == 1 && hi[2] == 1;
    if (!oneD && plain && N == n) return std::make_shared<const Lut>(std::move(v));
    auto out = std::make_shared<Lut>(size_t(N) * N * N * 3);
    auto coord = [&](double c, int ch) { return std::clamp((c - lo[ch]) / std::max(1e-9, hi[ch] - lo[ch]), 0.0, 1.0) * (n - 1); };
    for (int b = 0; b < N; ++b) for (int g = 0; g < N; ++g) for (int r = 0; r < N; ++r) {
        const double p[3] = {coord(double(r) / (N - 1), 0), coord(double(g) / (N - 1), 1), coord(double(b) / (N - 1), 2)};
        float *d = &(*out)[(size_t(r) + size_t(N) * (size_t(g) + size_t(N) * size_t(b))) * 3];
        for (int ch = 0; ch < 3; ++ch) {
            if (oneD) { const int i = std::min(n - 2, int(p[ch])); d[ch] = float(v[size_t(i) * 3 + size_t(ch)] + (v[size_t(i + 1) * 3 + size_t(ch)] - v[size_t(i) * 3 + size_t(ch)]) * (p[ch] - i)); continue; }
            double s = 0;
            for (int k = 0; k < 8; ++k) {
                size_t idx = 0; double w = 1; size_t mul = 1;
                for (int a = 0; a < 3; ++a) { const int i = std::min(n - 2, int(p[a])); const double t = p[a] - i; const int up = k >> a & 1; idx += size_t(i + up) * mul; mul *= size_t(n); w *= up ? t : 1 - t; }
                s += w * v[idx * 3 + size_t(ch)];
            }
            d[ch] = float(s);
        }
    }
    return out;
}

std::shared_ptr<const Lut> loadLut(const QString &path, QString *error)
{
    static std::mutex m;
    static QHash<QString, std::shared_ptr<const Lut>> cache;
    if (path.isEmpty()) return {};
    const QString key = path + '|' + QString::number(QFileInfo(path).lastModified().toMSecsSinceEpoch());
    std::lock_guard l(m);
    if (auto it = cache.constFind(key); it != cache.constEnd() && (*it || !error)) return *it;
    return cache[key] = parseCube(path, error);
}

} // namespace omc
