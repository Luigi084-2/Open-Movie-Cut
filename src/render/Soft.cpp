// SPDX-License-Identifier: GPL-3.0-or-later
#include "Soft.h"
#include "core/Parallel.h"
#include <algorithm>
#include <cmath>
#include <list>
#include <mutex>

namespace omc {

static void boxRows(std::vector<float> &v, int w, int h, int r)
{
    parallelFor(h, [&](int y) {
        float *p = &v[size_t(y) * size_t(w) * 4];
        std::vector<float> s(p, p + w * 4);
        const float k = 1.f / float(2 * r + 1);
        for (int c = 0; c < 4; ++c) {
            auto at = [&](int x) { return s[size_t(std::clamp(x, 0, w - 1) * 4 + c)]; };
            double sum = 0;
            for (int x = -r; x <= r; ++x) sum += double(at(x));
            for (int x = 0; x < w; ++x) { p[x * 4 + c] = float(sum) * k; sum += double(at(x + r + 1)) - double(at(x - r)); }
        }
    });
}

static std::vector<float> turned(const std::vector<float> &v, int w, int h)
{
    std::vector<float> o(v.size());
    parallelFor(w, [&](int x) { for (int y = 0; y < h; ++y) std::copy_n(&v[(size_t(y) * size_t(w) + size_t(x)) * 4], 4, &o[(size_t(x) * size_t(h) + size_t(y)) * 4]); });
    return o;
}

static std::shared_ptr<const SoftImage> make(const QImage &im, double radius, float bright)
{
    // Reduced as long as the blur still covers a few pixels.
    const double k = std::clamp(5.0 / radius, 0.02, 1.0), most = std::min(1.0, 640.0 / std::max(im.width(), im.height()));
    const int w = std::max(2, int(std::lround(im.width() * std::min(k, most)))), h = std::max(2, int(std::lround(im.height() * std::min(k, most))));
    auto o = std::make_shared<SoftImage>();
    o->w = w; o->h = h; o->px.assign(size_t(w) * size_t(h) * 4, 0.f);
    const bool deep = im.depth() == 64;
    const float full = deep ? 1 / 65535.f : 1 / 255.f;
    parallelFor(h, [&](int y) { // average of the pixels under each new one
        const int t = int(int64_t(y) * im.height() / h), b = std::max(t + 1, int(int64_t(y + 1) * im.height() / h));
        for (int x = 0; x < w; ++x) {
            const int l = int(int64_t(x) * im.width() / w), r = std::max(l + 1, int(int64_t(x + 1) * im.width() / w));
            const int sy = std::max(1, (b - t) / 6), sx = std::max(1, (r - l) / 6);
            float s[4] = {0, 0, 0, 0}; int n = 0;
            for (int j = t; j < b; j += sy) for (int i = l; i < r; i += sx, ++n) {
                float c[4];
                if (deep) { const auto *q = reinterpret_cast<const quint16 *>(im.constScanLine(j)) + i * 4; for (int a = 0; a < 4; ++a) c[a] = float(q[a]) * full; }
                else { const uchar *q = im.constScanLine(j) + i * 4; for (int a = 0; a < 4; ++a) c[a] = float(q[a]) * full; }
                if (bright > 0) {
                    const float m = std::max({c[0], c[1], c[2]}), g = std::clamp((m - bright) / (1 - bright), 0.f, 1.f);
                    for (int a = 0; a < 3; ++a) c[a] *= g;
                }
                for (int a = 0; a < 4; ++a) s[a] += c[a];
            }
            for (int a = 0; a < 4; ++a) o->px[(size_t(y) * size_t(w) + size_t(x)) * 4 + size_t(a)] = s[a] / float(n);
        }
    });
    // Three box blurs are very close to a Gaussian one.
    const double sigma = radius * w / im.width();
    const int r = std::max(1, int(std::lround((std::sqrt(4 * sigma * sigma + 1) - 1) / 2)));
    for (int i = 0; i < 3; ++i) boxRows(o->px, w, h, r);
    auto t = turned(o->px, w, h);
    for (int i = 0; i < 3; ++i) boxRows(t, h, w, r);
    o->px = turned(t, h, w);
    return o;
}

std::shared_ptr<const SoftImage> softImage(const QImage &im, double radius, float bright)
{
    if (im.isNull() || radius <= 0) return {};
    struct Known { qint64 key; double radius; float bright; std::shared_ptr<const SoftImage> soft; };
    static std::mutex m;
    static std::list<Known> known;
    {
        std::lock_guard l(m);
        for (auto i = known.begin(); i != known.end(); ++i) if (i->key == im.cacheKey() && i->radius == radius && i->bright == bright) { known.splice(known.begin(), known, i); return known.front().soft; }
    }
    auto s = make(im, radius, bright);
    std::lock_guard l(m);
    known.push_front({im.cacheKey(), radius, bright, s});
    if (known.size() > 8) known.pop_back();
    return s;
}

} // namespace omc
