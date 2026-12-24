// SPDX-License-Identifier: GPL-3.0-or-later
#include "Compositor.h"
#include "ColourSpace.h"
#include "Glsl.h"
#include <QPainter>
#include <algorithm>
#include <atomic>
#include <functional>
#include <thread>

namespace omc {
namespace fx {

#if defined(__GNUC__)
#define OMC_INLINE inline __attribute__((always_inline))
#else
#define OMC_INLINE __forceinline
#endif
struct Source { const uchar *bits = nullptr; int w = 0, h = 0; qsizetype stride = 0; bool clampEdges = true, deep = false; };
static thread_local Source t_a, t_b;
static thread_local const float *t_params = nullptr, *t_lut = nullptr, *t_in = nullptr;
static thread_local const SoftImage *t_soft[2] = {};

static OMC_INLINE vec4 texel(const Source &s, int x, int y)
{
    if (s.clampEdges) { x = std::clamp(x, 0, s.w - 1); y = std::clamp(y, 0, s.h - 1); }
    else if (x < 0 || y < 0 || x >= s.w || y >= s.h) return {};
    if (s.deep) {
        const auto *q = reinterpret_cast<const quint16 *>(s.bits + y * s.stride) + x * 4;
        constexpr float k = 1.f / 65535.f;
        return {float(q[0]) * k, float(q[1]) * k, float(q[2]) * k, float(q[3]) * k};
    }
    const uchar *p = s.bits + y * s.stride + x * 4;
    constexpr float k = 1.f / 255.f;
    vec4 v; v.x = float(p[0]) * k; v.y = float(p[1]) * k; v.z = float(p[2]) * k; v.w = float(p[3]) * k;
    return v;
}
static OMC_INLINE vec4 bilinear(const Source &s, float x, float y) // pixel centres at +0.5
{
    if (!s.bits) return {};
    x -= .5f; y -= .5f;
    if (!(x > -1e6f && x < 1e6f && y > -1e6f && y < 1e6f)) return {};
    const float fx = std::floor(x), fy = std::floor(y);
    const int i = int(fx), j = int(fy);
    if (x == fx && y == fy) return texel(s, i, j); // unscaled picture
    if (!s.clampEdges && (i < -1 || j < -1 || i >= s.w || j >= s.h)) return {};
    return mix(mix(texel(s, i, j), texel(s, i + 1, j), x - fx), mix(texel(s, i, j + 1), texel(s, i + 1, j + 1), x - fx), y - fy);
}
static OMC_INLINE vec4 S(vec2 e) { return bilinear(t_a, e.x, e.y); }
static vec4 sA(vec2 u) { return bilinear(t_a, u.x * float(t_a.w), u.y * float(t_a.h)); }
static vec4 sB(vec2 u) { return bilinear(t_b, u.x * float(t_b.w), u.y * float(t_b.h)); }
static vec2 halfPixel() { return t_a.w ? vec2(.5f / float(t_a.w), .5f / float(t_a.h)) : vec2(); }
static OMC_INLINE float P(int i) { return t_params[i]; }
static vec3 lutAt(int r, int g, int b) { const int n = int(P(23)); const float *p = t_lut + (r + n * (g + n * b)) * 3; return {p[0], p[1], p[2]}; }
static vec4 softTexel(int k, int x, int y) { const float *p = &t_soft[k]->px[size_t(y * t_soft[k]->w + x) * 4]; return {p[0], p[1], p[2], p[3]}; }
static vec3 inAt(int r, int g, int b) { const float *p = t_in + (r + 65 * (g + 65 * b)) * 3; return {p[0], p[1], p[2]}; }

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4244 4305 4100)
#else
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#endif
namespace { // seen by this file only: the compiler may then inline what is used once
#include "effects.glsl"
}
#if defined(_MSC_VER)
#pragma warning(pop)
#else
#pragma GCC diagnostic pop
#endif

template <class T> static inline void put(T *d, vec4 c, int blend)
{
    constexpr float top = float(T(~T(0)));
    c = clamp(c, 0, 1);
    if (blend) [[unlikely]] {
        constexpr float k = 1.f / top;
        c = clamp(blended(blend, c, vec4(float(d[0]) * k, float(d[1]) * k, float(d[2]) * k, float(d[3]) * k)), 0, 1);
        d[0] = T(c.x * top + .5f); d[1] = T(c.y * top + .5f); d[2] = T(c.z * top + .5f); d[3] = T(c.w * top + .5f);
        return;
    }
    const float k = 1.f - c.w;
    const float v[4] = {c.x * top + float(d[0]) * k, c.y * top + float(d[1]) * k, c.z * top + float(d[2]) * k, c.w * top + float(d[3]) * k};
    for (int i = 0; i < 4; ++i) d[i] = T(std::min(top, v[i] + .5f));
}
static Source source(const QImage &i, bool clampEdges) { return {i.constBits(), i.width(), i.height(), i.bytesPerLine(), clampEdges, i.depth() == 64}; }
} // namespace fx

// Spreads rows over every core.
static void parallelRows(int from, int to, const std::function<void(int)> &row)
{
    const int n = std::min(int(std::max(1u, std::thread::hardware_concurrency())), (to - from + 7) / 8);
    if (n <= 1) { for (int y = from; y < to; ++y) row(y); return; }
    std::atomic<int> next{from};
    auto work = [&] { for (int y; (y = next.fetch_add(8)) < to;) for (int i = y; i < std::min(to, y + 8); ++i) row(i); };
    std::vector<std::thread> t;
    for (int i = 1; i < n; ++i) t.emplace_back(work);
    work();
    for (auto &x : t) x.join();
}

class CpuCompositor : public Compositor {
public:
    QString name() const override { return "CPU"; }

    QImage compose(QSize size, const std::vector<Item> &items, const Finish &o) override
    {
        const bool deep = o.deep || o.view;
        const auto format = deep ? QImage::Format_RGBA64_Premultiplied : QImage::Format_RGBA8888_Premultiplied;
        QImage out(size, format);
        if (out.isNull()) return out;
        const bool mix = mixes(items);
        out.fill(deep || mix ? Qt::transparent : Qt::black);
        for (auto &i : items) {
            if (i.transition < 0) { draw(out, i.a, i.blend); continue; }
            QImage a(size, format), b(size, format);
            if (a.isNull() || b.isNull()) return {};
            a.fill(Qt::transparent); b.fill(Qt::transparent);
            draw(a, i.a, 0); draw(b, i.b, 0);
            const fx::Source sa = fx::source(a, false), sb = fx::source(b, false);
            uchar *bits = out.bits();
            const auto stride = out.bytesPerLine();
            const float asp = float(size.width()) / float(size.height());
            parallelRows(0, size.height(), [&](int y) {
                fx::t_a = sa; fx::t_b = sb;
                uchar *d = bits + y * stride;
                for (int x = 0; x < size.width(); ++x, d += deep ? 8 : 4) {
                    const fx::vec4 c = fx::transition(i.transition, i.progress, fx::vec2((float(x) + .5f) / float(size.width()), (float(y) + .5f) / float(size.height())), fx::vec2(i.dx, i.dy), asp);
                    if (deep) fx::put(reinterpret_cast<quint16 *>(d), c, i.blend); else fx::put(d, c, i.blend);
                }
            });
        }
        if (mix && !deep) opaque(out);
        if (o.view) out = applyLut(out, *o.view, true);
        return o.deep || !deep ? out : out.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    }

private:
    struct Baked { std::vector<float> key; std::shared_ptr<const Lut> source, lut; uint64_t used; };
    std::vector<Baked> m_baked;
    uint64_t m_tick = 0;

    // The colour part of a grade only depends on the colour: it is computed once
    // for a 65 x 65 x 65 grid, then looked up. Same picture, several times faster.
    std::shared_ptr<const Lut> baked(const Layer &l)
    {
        std::vector<float> key(l.params.begin(), l.params.begin() + 29);
        key[21] = key[22] = key[26] = key[27] = key[28] = 0; // position and time dependent parts
        for (auto &b : m_baked) if (b.key == key && b.source == l.lut) { b.used = ++m_tick; return b.lut; }
        constexpr int n = 65;
        auto t = std::make_shared<Lut>(size_t(n) * n * n * 3);
        parallelRows(0, n, [&](int z) {
            fx::t_params = key.data(); fx::t_lut = l.lut ? l.lut->data() : nullptr;
            float *d = t->data() + size_t(z) * n * n * 3;
            for (int y = 0; y < n; ++y) for (int x = 0; x < n; ++x, d += 3) {
                const fx::vec3 c = fx::grade(fx::vec3(float(x) / (n - 1), float(y) / (n - 1), float(z) / (n - 1)));
                d[0] = c.x; d[1] = c.y; d[2] = c.z;
            }
        });
        if (m_baked.size() >= 16) m_baked.erase(std::min_element(m_baked.begin(), m_baked.end(), [](auto &a, auto &b) { return a.used < b.used; }));
        m_baked.push_back({std::move(key), l.lut, t, ++m_tick});
        return t;
    }

    void draw(QImage &out, const Layer &l, int blend)
    {
        if (l.image.isNull()) return;
        if (l.params.empty() && !blend) {
            QPainter p(&out);
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            p.setTransform(l.toOutput);
            p.setOpacity(l.opacity);
            p.drawImage(0, 0, l.image);
            return;
        }
        std::vector<float> params = l.params;
        if (params.empty()) params.assign(kParams, 0.f);
        std::shared_ptr<const Lut> lut;
        if (params[0] > .5f) {
            lut = baked(l);
            const float keep[] = {params[21], params[22], params[26], params[27], params[28]};
            std::fill(params.begin() + 1, params.begin() + 29, 0.f);
            params[21] = keep[0]; params[22] = keep[1]; params[26] = keep[2]; params[27] = keep[3]; params[28] = keep[4];
            params[25] = 1; params[23] = 65; params[24] = 1;
        }
        bool ok = false;
        const QTransform inv = l.toOutput.inverted(&ok);
        if (!ok) return;
        const QRect box = l.toOutput.mapRect(QRectF(l.image.rect())).toAlignedRect().adjusted(-1, -1, 1, 1).intersected(out.rect());
        const float m11 = float(inv.m11()), m21 = float(inv.m21()), m12 = float(inv.m12()), m22 = float(inv.m22()), dx = float(inv.dx()), dy = float(inv.dy());
        const float sx = std::hypot(m11, m21), sy = std::hypot(m12, m22), w = float(l.image.width()), h = float(l.image.height());
        const fx::Source src = fx::source(l.image, true);
        const bool deep = out.depth() == 64;
        uchar *bits = out.bits();
        const auto stride = out.bytesPerLine();
        parallelRows(box.top(), box.bottom() + 1, [&](int y) {
            fx::t_a = src; fx::t_params = params.data(); fx::t_lut = lut ? lut->data() : nullptr; fx::t_in = l.input ? l.input->data() : nullptr; fx::t_soft[0] = l.soft[0].get(); fx::t_soft[1] = l.soft[1].get();
            uchar *d = bits + y * stride + box.left() * (deep ? 8 : 4);
            for (int x = box.left(); x <= box.right(); ++x, d += deep ? 8 : 4) {
                const float qx = float(x) + .5f, qy = float(y) + .5f, ex = m11 * qx + m21 * qy + dx, ey = m12 * qx + m22 * qy + dy;
                const float cover = std::clamp(std::min(ex, w - ex) / sx + .5f, 0.f, 1.f) * std::clamp(std::min(ey, h - ey) / sy + .5f, 0.f, 1.f);
                if (cover <= 0) continue;
                const fx::vec4 c = fx::shadeLayer(fx::vec2(ex, ey), fx::vec2(w, h)) * (l.opacity * cover);
                if (deep) fx::put(reinterpret_cast<quint16 *>(d), c, blend); else fx::put(d, c, blend);
            }
        });
    }
};

void Compositor::opaque(QImage &im)
{
    for (int y = 0; y < im.height(); ++y) { uchar *d = im.scanLine(y); for (int x = 0; x < im.width(); ++x) d[x * 4 + 3] = 255; }
}

std::unique_ptr<Compositor> Compositor::createCpu() { return std::make_unique<CpuCompositor>(); }

std::unique_ptr<Compositor> Compositor::create()
{
    if (!qEnvironmentVariableIsSet("OMC_NO_VULKAN"))
        if (auto v = createVulkan()) return v;
    return createCpu();
}

} // namespace omc
