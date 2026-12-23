// SPDX-License-Identifier: GPL-3.0-or-later
#include "ParticleRenderer.h"
#include "Layout.h"
#include "core/Curves.h"
#include "core/Parallel.h"
#include <QColor>
#include <algorithm>
#include <array>
#include <cmath>

namespace omc {
namespace {

constexpr double kPi = 3.14159265358979;
constexpr size_t kMost = 40000;

double chance(int seed, int64_t n, int k) // 0..1, the same on every computer
{
    uint64_t x = uint64_t(n) * 0x9e3779b97f4a7c15ull ^ uint64_t(uint32_t(seed)) * 0xc2b2ae3d27d4eb4full ^ uint64_t(k) * 0x165667b19e3779f9ull;
    x ^= x >> 30; x *= 0xbf58476d1ce4e5b9ull; x ^= x >> 27; x *= 0x94d049bb133111ebull; x ^= x >> 31;
    return double(x >> 11) * (1.0 / 9007199254740992.0);
}

// Sprites, drawn once, with smaller and smaller copies for the distant ones.
struct Level { int n = 0; std::vector<float> a, l; }; // cover, light
using Levels = std::vector<Level>;

float noise(double x, double y)
{
    auto at = [](int i, int j) { return chance(77, int64_t(i) * 1009 + j, 5); };
    const double fx = std::floor(x), fy = std::floor(y), u = x - fx, v = y - fy, a = u * u * (3 - 2 * u), b = v * v * (3 - 2 * v);
    const int i = int(fx), j = int(fy);
    return float((at(i, j) * (1 - a) + at(i + 1, j) * a) * (1 - b) + (at(i, j + 1) * (1 - a) + at(i + 1, j + 1) * a) * b);
}

Levels draw(Sprite s)
{
    Levels out(1);
    Level &top = out[0];
    top.n = 128; top.a.resize(128 * 128); top.l.assign(128 * 128, 1.f);
    auto edge = [](double d) { return std::clamp(.5 - d * 32, 0.0, 1.0); }; // d: distance to the outline, in half sizes
    for (int j = 0; j < 128; ++j) for (int i = 0; i < 128; ++i) {
        double a = 0, l = 1;
        for (int k = 0; k < 4; ++k) {
            const double x = (i + .25 + .5 * (k & 1)) / 64 - 1, y = (j + .25 + .5 * (k >> 1)) / 64 - 1, r = std::hypot(x, y);
            double c = 0, li = 1;
            switch (s) {
            case Sprite::Soft: c = r < 1 ? std::pow(1 - r * r, 2.5) : 0; break;
            case Sprite::Disc: c = edge(r - .94) * (.72 + .28 * std::pow(r, 6)); break;
            case Sprite::Flake: { // six branches under a soft light
                const double t = std::atan2(y, x), w = std::abs(std::remainder(t, kPi / 3)) * r, u = r * std::cos(std::remainder(t, kPi / 3));
                const double arm = std::clamp((.075 - w) * 26, 0.0, 1.0) * (u < .92), twig = std::clamp((.05 - std::abs(w - std::abs(std::fmod(u + .02, .3) - .02) * .9)) * 26, 0.0, 1.0) * (w < .2 && u > .28 && u < .88);
                c = std::max({arm, twig, r < .16 ? 1.0 : 0.0, r < 1 ? .35 * std::pow(1 - r, 1.2) : 0}); break;
            }
            case Sprite::Smoke: {
                const double n = noise(x * 2.2 + 9, y * 2.2 + 9) * .5 + noise(x * 4.7 + 31, y * 4.7 + 3) * .3 + noise(x * 9.6 + 5, y * 9.6 + 57) * .2;
                c = std::clamp((1 - r) * 1.35, 0.0, 1.0); c = c * c * (3 - 2 * c) * std::clamp((n - .22) * 1.9, 0.0, 1.0); li = .78 + .44 * n; break;
            }
            case Sprite::Square: c = edge(std::max(std::abs(x) - .62, std::abs(y) - .95)); break;
            case Sprite::Star: c = std::min(1.0, std::pow(std::max(0.0, 1 - r), 3) + .9 * std::max(0.0, 1 - std::abs(x) * 14 - std::abs(y)) + .9 * std::max(0.0, 1 - std::abs(y) * 14 - std::abs(x))); break;
            case Sprite::Bubble: {
                const double rim = edge(r - .95);
                c = rim * (.06 + .6 * std::pow(std::min(1.0, r / .95), 7)); 
                const double g = std::hypot((x + .42) * 1.1, (y + .46) * 1.6); c = std::max(c, rim * std::clamp(1.4 - g * 7, 0.0, .95)); break;
            }
            case Sprite::Leaf: {
                const double half = .52 * std::sin(std::clamp((y + 1) / 2, 0.0, 1.0) * kPi) * (1.15 - .35 * y), vein = std::min(std::abs(x), std::abs(std::remainder(y + std::abs(x) * .8, .3)) + .012);
                c = std::max(edge(std::abs(x) - half), edge(std::max(std::abs(x) - .03, std::abs(y - .9) - .1))); li = vein < .03 ? .7 : 1.05 - .25 * x; break;
            }
            case Sprite::Heart: { const double hx = x * 1.18, hy = -y * 1.18 + .12, q = hx * hx + hy * hy - .8; c = std::clamp(.5 - (q * q * q - hx * hx * hy * hy * hy) * 60, 0.0, 1.0); li = 1.12 - .22 * (y + .5); break; }
            }
            a += c / 4; l += (li - 1) / 4;
        }
        top.a[size_t(j * 128 + i)] = float(a); top.l[size_t(j * 128 + i)] = float(l);
    }
    while (out.back().n > 4) {
        const Level &b = out.back();
        Level m; m.n = b.n / 2; m.a.resize(size_t(m.n * m.n)); m.l.resize(size_t(m.n * m.n));
        for (int j = 0; j < m.n; ++j) for (int i = 0; i < m.n; ++i) {
            float a = 0, l = 0;
            for (int k = 0; k < 4; ++k) { const size_t q = size_t((j * 2 + (k >> 1)) * b.n + i * 2 + (k & 1)); a += b.a[q] / 4; l += b.l[q] / 4; }
            m.a[size_t(j * m.n + i)] = a; m.l[size_t(j * m.n + i)] = l;
        }
        out.push_back(std::move(m));
    }
    return out;
}

const Levels &sprite(Sprite s)
{
    static const auto all = [] { std::array<Levels, 9> a; for (int i = 0; i < 9; ++i) a[size_t(i)] = draw(Sprite(i)); return a; }();
    return all[size_t(s)];
}

} // namespace

std::vector<Speck> particlesAt(const Project &p, const Clip &c, int64_t frame, QSize out)
{
    std::vector<Speck> v;
    if (!c.particles) return v;
    const double dt = p.fps.den / double(p.fps.num), H = out.height();
    const bool animated = !c.curves.empty();
    const int64_t now = c.in + frame - c.start; // everything is counted from the first frame of the effect
    // Settings and place of the emitter when a particle is born: it leaves a trail when it moves.
    struct Birth { Clip c; QTransform t; double turn = 0, zoom = 1; bool on = true; };
    std::map<int64_t, Birth> births;
    auto at = [&](int64_t b) -> const Birth & {
        auto [i, fresh] = births.try_emplace(b);
        if (fresh) {
            const int64_t f = c.start + b - c.in;
            Birth &k = i->second;
            k.c = animated ? clipAt(c, double(f)) : c;
            k.t = placement(p, k.c, QSizeF(out), out, f);
            k.turn = std::atan2(k.t.m12(), k.t.m11()); k.zoom = std::hypot(k.t.m11(), k.t.m12());
            k.on = !followedOut(p, c, f);
        }
        return i->second;
    };
    const Particles &base = *c.particles;
    const bool lifeMoves = c.curves.count("pLife"), rateMoves = c.curves.count("pRate");
    double longest = base.life;
    if (lifeMoves) for (auto &k : c.curves.at("pLife")) longest = std::max(longest, k.value);
    longest *= 1 + base.lifeVar;

    auto add = [&](int64_t n, double born, int64_t group) {
        const double age = double(now) * dt - born;
        if (age < 0 || age >= longest || v.size() >= kMost) return;
        const Birth &e = at(int64_t(std::floor(born / dt + 1e-9)));
        if (!e.on) return;
        const Particles &q = *e.c.particles;
        auto r = [&](int k) { return chance(q.seed, n, k); };
        const double life = q.life * (1 + (r(0) * 2 - 1) * q.lifeVar), u = age / std::max(1e-6, life);
        if (u >= 1) return;
        // Emitter: an ellipse when it is small and round, otherwise a band across the picture.
        const double ex = group >= 0 ? chance(q.seed, group, 11) : r(1), ey = group >= 0 ? chance(q.seed, group, 12) : r(2);
        const QPointF o = e.t.map(QPointF(out.width() * (.5 + (ex - .5) * q.w), H * (.5 + (ey - .5) * q.h)));
        const double a = (q.angle + (r(3) - .5) * q.spread) * kPi / 180 - e.turn, s = q.speed * (1 + (r(4) * 2 - 1) * q.speedVar) * H * e.zoom;
        const double vx = std::cos(a) * s, vy = -std::sin(a) * s, g = q.gravity * H, wind = q.wind * H, k = q.drag;
        // Closed form of a fall slowed down by the air.
        const double z = std::exp(-k * age), m = k > 1e-3 ? (1 - z) / k : age, d = k > 1e-3 ? (age - m) / k : age * age / 2;
        double x = o.x() + vx * m + wind * (k > 1e-3 ? age - m : age), y = o.y() + vy * m + g * d;
        double sx = vx * z + wind * (k > 1e-3 ? 1 - z : 1), sy = vy * z + g * m;
        if (q.turbulence > 0) {
            const double amp = q.turbulence * H * std::min(1.0, age * 1.5) * .5;
            for (int i = 0; i < 2; ++i) {
                const double w = (1.1 + r(20 + i) * 1.3) * (i + 1), ph = r(22 + i) * 2 * kPi, ph2 = r(24 + i) * 2 * kPi, am = amp / (i + 1);
                x += am * (std::sin(w * age + ph) - std::sin(ph)); y += am * .6 * (std::sin(w * 1.3 * age + ph2) - std::sin(ph2));
                sx += am * w * std::cos(w * age + ph); sy += am * .6 * w * 1.3 * std::cos(w * 1.3 * age + ph2);
            }
        }
        Speck b;
        b.x = x; b.y = y; b.dx = sx * q.streak; b.dy = sy * q.streak;
        b.size = q.size * (1 + (r(5) * 2 - 1) * q.sizeVar) * (1 + (q.sizeEnd - 1) * u) * H * e.zoom;
        b.angle = (q.streak > 0 || q.spin == 0 ? 0 : r(6) * 2 * kPi) + q.spin * (r(7) * 2 - 1) * kPi / 180 * age * 1.5 + e.turn;
        b.flip = q.sprite == Sprite::Square || q.sprite == Sprite::Leaf ? std::cos(r(8) * 6.283 + std::abs(q.spin) * kPi / 180 * (1 + r(9)) * age) : 1;
        double fade = 1;
        if (q.fadeIn > 0) fade = std::min(fade, u / q.fadeIn);
        if (q.fadeOut > 0) fade = std::min(fade, (1 - u) / q.fadeOut);
        b.alpha = q.opacity * std::clamp(fade, 0.0, 1.0);
        const int c0 = q.colours[u < .5 ? 0 : 1], c1 = q.colours[u < .5 ? 1 : 2];
        const double t = u < .5 ? u * 2 : u * 2 - 1;
        float *to[3] = {&b.r, &b.g, &b.b};
        for (int i = 0; i < 3; ++i) { const int sh = 16 - i * 8; *to[i] = float(((c0 >> sh & 255) * (1 - t) + (c1 >> sh & 255) * t) / 255); }
        if (q.colourVar > 0) { // turned around the wheel, whites stay white
            QColor h = QColor::fromRgbF(b.r, b.g, b.b).toHsv();
            const double turn = ((group >= 0 && q.spread >= 300 ? chance(q.seed, group, 13) : r(10)) - .5) * q.colourVar;
            h = QColor::fromHsvF(float(std::fmod(std::max(0.f, h.hsvHueF()) + turn + 1, 1.0)), h.hsvSaturationF(), h.valueF()).toRgb();
            b.r = h.redF(); b.g = h.greenF(); b.b = h.blueF();
        }
        if (b.size > 0.05 && b.alpha > 0.001) v.push_back(b);
    };

    const int64_t back = now - int64_t(std::ceil(longest / dt)) - 1, first = base.warm ? back : std::max<int64_t>(0, back);
    if (base.every > 0) {
        for (int64_t j = std::max<int64_t>(base.warm ? INT64_MIN : 0, int64_t(std::floor(double(first) * dt / base.every))); double(j) * base.every <= double(now) * dt; ++j) {
            const double born = double(j) * base.every;
            const int count = int(std::lround(rateMoves ? at(int64_t(std::floor(born / dt + 1e-9))).c.particles->rate : base.rate));
            for (int i = 0; i < count; ++i) add(j * 5003 + i, born, j);
        }
        return v;
    }
    // How many were born before a frame: exact, whatever the quantity does over time.
    const Curve *rate = rateMoves ? &c.curves.at("pRate") : nullptr;
    auto perFrame = [&](int64_t f) { return std::max(0.0, rate ? curveAt(*rate, double(f)) : base.rate) * dt; };
    double total = rate ? 0 : double(first) * base.rate * dt;
    if (rate) { for (int64_t f = 0; f < first; ++f) total += perFrame(f); for (int64_t f = first; f < 0; ++f) total -= perFrame(f); }
    for (int64_t f = first; f <= now; ++f) {
        const double n = perFrame(f);
        for (int64_t i = int64_t(std::ceil(total - 1e-9)); double(i) < total + n - 1e-9; ++i) add(i, (double(f) + (double(i) - total) / n) * dt, -1);
        total += n;
    }
    return v;
}

QImage renderParticles(const Project &p, const Clip &c, int64_t frame, QSize out, bool deep)
{
    QImage im(out, deep ? QImage::Format_RGBA64_Premultiplied : QImage::Format_RGBA8888_Premultiplied);
    if (im.isNull() || !c.particles) return {};
    const auto all = particlesAt(p, c, frame, out);
    const Levels &tex = sprite(c.particles->sprite);
    const float light = float(c.particles->additive);
    // Each one becomes a small turned rectangle, longer in the direction of its movement.
    struct Quad { float x, y, ax, ay, bx, by, cover, l, t, r, b; const Level *tex; float cr, cg, cb; };
    std::vector<Quad> quads;
    quads.reserve(all.size());
    for (auto &s : all) {
        const double run = std::hypot(s.dx, s.dy), thin = std::max(s.size, 1.2), dim = s.size / thin; // below a pixel: paler, not smaller
        double w = thin / 2 * std::max(.08, std::abs(s.flip)), h = thin / 2, a = s.angle;
        if (run > .3) { w = thin / 2; h = (thin + run) / 2; a = std::atan2(s.dy, s.dx) - kPi / 2; }
        const double ca = std::cos(a), sa = std::sin(a), rx = std::abs(ca) * w + std::abs(sa) * h, ry = std::abs(sa) * w + std::abs(ca) * h;
        const double x = s.x - s.dx / 2, y = s.y - s.dy / 2;
        if (x + rx < 0 || y + ry < 0 || x - rx > out.width() || y - ry > out.height()) continue;
        size_t lv = 0;
        while (lv + 1 < tex.size() && tex[lv].n > thin * 1.5) ++lv;
        const float shade = c.particles->sprite == Sprite::Square || c.particles->sprite == Sprite::Leaf ? float(.72 + .28 * std::abs(s.flip)) : 1.f;
        quads.push_back({float(x), float(y), float(ca / w), float(sa / w), float(-sa / h), float(ca / h), float(s.alpha * std::min(1.0, dim * dim * (run > .3 ? 1 / dim : 1))),
                         float(x - rx), float(y - ry), float(x + rx), float(y + ry), &tex[lv], s.r * shade, s.g * shade, s.b * shade});
    }
    uchar *bits = im.bits();
    const auto stride = im.bytesPerLine();
    const int W = out.width(), H = out.height(), bands = (H + 31) / 32;
    parallelFor(bands, [&](int band) {
        const int y0 = band * 32, y1 = std::min(H, y0 + 32);
        std::vector<float> acc(size_t(W) * size_t(y1 - y0) * 4, 0.f);
        for (auto &q : quads) {
            const int t = std::max(y0, int(std::floor(q.t))), b = std::min(y1 - 1, int(std::ceil(q.b))), l = std::max(0, int(std::floor(q.l))), r = std::min(W - 1, int(std::ceil(q.r)));
            const int n = q.tex->n;
            for (int y = t; y <= b; ++y) {
                float *d = &acc[(size_t(y - y0) * size_t(W) + size_t(l)) * 4];
                for (int x = l; x <= r; ++x, d += 4) {
                    const float px = float(x) + .5f - q.x, py = float(y) + .5f - q.y;
                    const float u = ((px * q.ax + py * q.ay) + 1) * .5f * float(n) - .5f, v = ((px * q.bx + py * q.by) + 1) * .5f * float(n) - .5f;
                    if (u <= -1 || v <= -1 || u >= float(n) || v >= float(n)) continue;
                    const int i = int(std::floor(u)), j = int(std::floor(v)); const float fu = u - float(i), fv = v - float(j);
                    float a = 0, li = 0;
                    for (int k = 0; k < 4; ++k) {
                        const int xx = i + (k & 1), yy = j + (k >> 1);
                        if (xx < 0 || yy < 0 || xx >= n || yy >= n) continue;
                        const float w = ((k & 1) ? fu : 1 - fu) * ((k >> 1) ? fv : 1 - fv);
                        a += w * q.tex->a[size_t(yy * n + xx)]; li += w * q.tex->l[size_t(yy * n + xx)];
                    }
                    a *= q.cover;
                    if (a < .0008f) continue;
                    const float keep = 1 - a * (1 - light);
                    d[0] = d[0] * keep + q.cr * li * a; d[1] = d[1] * keep + q.cg * li * a; d[2] = d[2] * keep + q.cb * li * a; d[3] = d[3] * keep + a * (1 - light);
                }
            }
        }
        for (int y = y0; y < y1; ++y) {
            const float *s = &acc[size_t(y - y0) * size_t(W) * 4];
            auto put = [&]<class T>(T *d, float full) { for (int x = 0; x < W * 4; ++x) d[x] = T(std::clamp(s[x], 0.f, 1.f) * full + .5f); };
            if (deep) put(reinterpret_cast<quint16 *>(bits + y * stride), 65535.f); else put(bits + y * stride, 255.f);
        }
    });
    return im;
}

} // namespace omc
