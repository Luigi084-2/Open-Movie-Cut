// SPDX-License-Identifier: GPL-3.0-or-later
#include "Rig.h"
#include "core/Parallel.h"
#include <QHash>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <list>
#include <mutex>
#include <numeric>

namespace omc {

namespace {
struct Local { QVector3D t, s; QQuaternion r; };
struct State { std::vector<Local> nodes; std::vector<std::vector<float>> shapes; QVector3D travel; };

float at(const std::vector<float> &v, size_t i) { return i < v.size() ? v[i] : 0; }

// Value of a channel, w numbers.
void sample(const Rig::Channel &c, double time, float *o)
{
    const size_t w = size_t(c.width), n = c.times.size(), per = c.mode == 2 ? 3 : 1;
    auto key = [&](size_t k, size_t part) { return c.values.data() + (k * per + part) * w; };
    const size_t mid = per == 3 ? 1 : 0;
    const float t = float(time);
    const size_t hi = size_t(std::upper_bound(c.times.begin(), c.times.end(), t) - c.times.begin());
    if (hi == 0) { std::copy_n(key(0, mid), w, o); return; }
    if (hi >= n || c.mode == 0) { std::copy_n(key(hi - 1, mid), w, o); return; }
    const float a = c.times[hi - 1], d = c.times[hi] - a, u = d > 0 ? (t - a) / d : 0;
    const float *p = key(hi - 1, mid), *q = key(hi, mid);
    if (c.mode == 2) {
        const float *m = key(hi - 1, 2), *e = key(hi, 0), u2 = u * u, u3 = u2 * u;
        for (size_t i = 0; i < w; ++i) o[i] = (2 * u3 - 3 * u2 + 1) * p[i] + d * (u3 - 2 * u2 + u) * m[i] + (3 * u2 - 2 * u3) * q[i] + d * (u3 - u2) * e[i];
    } else if (c.what == Rig::Channel::Turn) {
        const QQuaternion r = QQuaternion::slerp({p[3], p[0], p[1], p[2]}, {q[3], q[0], q[1], q[2]}, u);
        o[0] = r.x(); o[1] = r.y(); o[2] = r.z(); o[3] = r.scalar();
    } else for (size_t i = 0; i < w; ++i) o[i] = p[i] + (q[i] - p[i]) * u;
}

State restOf(const Rig &r)
{
    State s;
    for (auto &n : r.nodes) s.nodes.push_back({n.t, n.s, n.r});
    for (auto &x : r.shapes) s.shapes.push_back(x.weights);
    return s;
}

std::vector<QMatrix4x4> worlds(const Rig &r, const State &s)
{
    std::vector<QMatrix4x4> w(r.nodes.size());
    for (size_t i = 0; i < w.size(); ++i) {
        QMatrix4x4 m;
        m.translate(s.nodes[i].t); m.rotate(s.nodes[i].r); m.scale(s.nodes[i].s);
        w[i] = r.nodes[i].parent >= 0 ? w[size_t(r.nodes[i].parent)] * m : m;
    }
    return w;
}

QString plainName(const QString &n) { return n.section(':', -1).section('|', -1).toLower(); }

void play(const Rig &to, const Rig &from, const Rig::Action &a, double t, State &s)
{
    // Another file: the same bones are found by their name. Lengths stay those
    // of the character, only the way it travels is taken, at its own size.
    const bool other = &to != &from;
    QHash<QString, int> named;
    if (other) for (size_t i = to.nodes.size(); i-- > 0;) if (!to.nodes[i].name.isEmpty()) named[plainName(to.nodes[i].name)] = int(i);
    float v[4];
    std::vector<float> many;
    for (auto &c : a.channels) {
        if (c.what == Rig::Channel::Shape) {
            if (other) continue;
            for (size_t k = 0; k < to.shapes.size(); ++k) if (to.shapes[k].node == c.node && c.width == int(to.shapes[k].weights.size())) {
                many.resize(size_t(c.width));
                sample(c, t, many.data());
                s.shapes[k] = many;
            }
            continue;
        }
        int node = c.node;
        if (node < 0) continue;
        if (other) { node = named.value(plainName(from.nodes[size_t(node)].name), -1); if (node < 0 || c.what == Rig::Channel::Scale || (c.what == Rig::Channel::Move && node != to.root)) continue; }
        sample(c, t, v);
        Local &l = s.nodes[size_t(node)];
        if (c.what == Rig::Channel::Turn) l.r = QQuaternion(v[3], v[0], v[1], v[2]).normalized();
        else if (c.what == Rig::Channel::Scale) l.s = {v[0], v[1], v[2]};
        else {
            QVector3D p(v[0], v[1], v[2]);
            if (other) { const float mine = to.nodes[size_t(node)].t.length(), theirs = from.nodes[size_t(c.node)].t.length(); if (mine > 0 && theirs > 0) p *= mine / theirs; }
            l.t = p;
        }
    }
}

QVector3D flat(QVector3D v) { v.setY(0); return v; }

// Where the character stands at a time of the action.
QVector3D standing(const Rig &to, const Rig &from, const Rig::Action &a, double t)
{
    if (to.root < 0) return {};
    State s = restOf(to);
    play(to, from, a, t, s);
    QMatrix4x4 w;
    std::vector<int> chain;
    for (int n = to.root; n >= 0; n = to.nodes[size_t(n)].parent) chain.push_back(n);
    for (size_t i = chain.size(); i-- > 0;) { const Local &l = s.nodes[size_t(chain[i])]; w.translate(l.t); w.rotate(l.r); w.scale(l.s); }
    return w.map(QVector3D());
}

struct Placed { std::vector<QVector3D> v, n; };

Placed place(const Rig &r, const State &s)
{
    const auto w = worlds(r, s);
    struct Fast { float m[12]; float n[9]; };
    std::vector<Fast> bones(r.bones.size());
    for (size_t i = 0; i < bones.size(); ++i) {
        const QMatrix4x4 m = w[size_t(r.bones[i].node)] * r.bones[i].inverse;
        for (int a = 0; a < 3; ++a) for (int b = 0; b < 4; ++b) bones[i].m[a * 4 + b] = m(a, b) + (b == 3 ? s.travel[a] : 0);
        // Cofactors: normals stay right with uneven scales, and need no inverse.
        for (int a = 0; a < 3; ++a) for (int b = 0; b < 3; ++b)
            bones[i].n[a * 3 + b] = m((a + 1) % 3, (b + 1) % 3) * m((a + 2) % 3, (b + 2) % 3) - m((a + 1) % 3, (b + 2) % 3) * m((a + 2) % 3, (b + 1) % 3);
    }
    std::vector<QVector3D> mv, mn;
    const std::vector<QVector3D> *v = &r.v, *n = &r.n;
    for (size_t k = 0; k < r.shapes.size(); ++k) {
        const auto &x = r.shapes[k];
        for (size_t t = 0; t < x.move.size(); ++t) {
            const float g = at(s.shapes[k], t);
            if (std::abs(g) < 1e-5f) continue;
            if (mv.empty()) { mv = r.v; mn = r.n; v = &mv; n = &mn; }
            for (int i = 0; i < x.count; ++i) mv[size_t(x.first + i)] += x.move[t][size_t(i)] * g;
            if (!x.normal[t].empty()) for (int i = 0; i < x.count; ++i) mn[size_t(x.first + i)] += x.normal[t][size_t(i)] * g;
        }
    }
    Placed o;
    o.v.resize(v->size()); o.n.resize(v->size());
    constexpr int kRun = 4096;
    const float k = 1 / r.side;
    parallelFor(int((v->size() + kRun - 1) / kRun), [&](int run) {
        for (size_t i = size_t(run) * kRun; i < std::min(v->size(), size_t(run + 1) * kRun); ++i) {
            const QVector3D p = (*v)[i], q = (*n)[i];
            float a[3] = {}, b[3] = {};
            for (size_t j = 0; j < 4; ++j) {
                const float g = r.weights[i][j];
                if (g <= 0) continue;
                const Fast &f = bones[r.joints[i][j]];
                for (int c = 0; c < 3; ++c) {
                    a[c] += g * (f.m[c * 4] * p.x() + f.m[c * 4 + 1] * p.y() + f.m[c * 4 + 2] * p.z() + f.m[c * 4 + 3]);
                    b[c] += g * (f.n[c * 3] * q.x() + f.n[c * 3 + 1] * q.y() + f.n[c * 3 + 2] * q.z());
                }
            }
            QVector3D x((a[0] - r.mid.x()) * k, (a[1] - r.mid.y()) * k, (a[2] - r.mid.z()) * k);
            if (!std::isfinite(x.x() + x.y() + x.z())) x = {};
            o.v[i] = x;
            const float l = std::sqrt(b[0] * b[0] + b[1] * b[1] + b[2] * b[2]);
            o.n[i] = l > 0 && std::isfinite(l) ? QVector3D(b[0] / l, b[1] / l, b[2] / l) : QVector3D();
        }
    });
    return o;
}

void putTriangles(const Rig &r, const Placed &x, const std::vector<char> &holes, float *to)
{
    const size_t n = r.tri.size() / 3;
    constexpr size_t kRun = 4096;
    parallelFor(int((n + kRun - 1) / kRun), [&](int run) {
        for (size_t t = size_t(run) * kRun; t < std::min(n, size_t(run + 1) * kRun); ++t) {
            float *d = to + t * Mesh::kTri;
            const QVector3D &a = x.v[r.tri[t * 3]], e1 = x.v[r.tri[t * 3 + 1]] - a, e2 = x.v[r.tri[t * 3 + 2]] - a, g = QVector3D::crossProduct(e1, e2).normalized();
            auto put = [&](int at, const QVector3D &p) { d[at] = p.x(); d[at + 1] = p.y(); d[at + 2] = p.z(); };
            put(0, a); put(3, e1); put(6, e2);
            for (size_t c = 0; c < 3; ++c) { const QVector3D &m = x.n[r.tri[t * 3 + c]]; put(9 + int(c) * 3, m.isNull() ? g : m); }
            std::memcpy(d + 18, &r.face[t], 4);
            d[19] = holes[size_t(r.face[t])] ? 1 : 0;
        }
    });
}

// The boxes around the new places of the triangles. Children always come after their parent.
void refit(Mesh &m)
{
    float *nodes = m.data.data();
    const float *tris = nodes + m.triBase;
    for (int i = m.nodes; i-- > 0;) {
        float *n = nodes + i * Mesh::kNode;
        int first, count;
        std::memcpy(&first, n + 3, 4); std::memcpy(&count, n + 7, 4);
        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
        if (count) for (int t = first; t < first + count; ++t) {
            const float *d = tris + t * Mesh::kTri;
            for (int a = 0; a < 3; ++a) {
                const float p = d[a], q = p + d[3 + a], r = p + d[6 + a];
                lo[a] = std::min({lo[a], p, q, r}); hi[a] = std::max({hi[a], p, q, r});
            }
        } else for (int k = first; k < first + 2; ++k) {
            const float *c = nodes + k * Mesh::kNode;
            for (int a = 0; a < 3; ++a) { lo[a] = std::min(lo[a], c[a]); hi[a] = std::max(hi[a], c[4 + a]); }
        }
        for (int a = 0; a < 3; ++a) { n[a] = lo[a]; n[4 + a] = hi[a]; }
    }
}

std::vector<char> holesOf(const Mesh &m)
{
    std::vector<char> h;
    for (auto &s : m.surfaces) h.push_back(s.look >= 0 && m.fixed && m.fixed->looks[size_t(s.look)].cut > 0 && m.fixed->looks[size_t(s.look)].tex[0] >= 0);
    return h;
}

// Pictures as numbers, each followed by its smaller copies.
void packTextures(std::vector<QImage> &images, Fixed &f)
{
    auto texels = [&](int side) {
        qint64 n = 0;
        for (auto &i : images) { const QSize s = std::max(i.width(), i.height()) > side ? i.size().scaled(side, side, Qt::KeepAspectRatio) : i.size(); n += qint64(s.width()) * s.height() * 4 / 3; }
        return n;
    };
    int side = 4096;
    while (side > 256 && texels(side) > 48'000'000) side /= 2; // about 200 MB on the graphics card
    size_t at = f.data.size();
    for (auto &i : images) {
        Fixed::Texture t;
        if (!i.isNull()) {
            QSize s = std::max(i.width(), i.height()) > side ? i.size().scaled(side, side, Qt::KeepAspectRatio) : i.size();
            s = s.expandedTo({1, 1});
            t.offset = at; t.w = s.width(); t.h = s.height(); t.levels = 1;
            for (int w = t.w, h = t.h;; w = std::max(1, w / 2), h = std::max(1, h / 2)) { at += size_t(w) * size_t(h); if (w == 1 && h == 1) break; ++t.levels; }
        }
        f.textures.push_back(t);
    }
    f.data.resize(at);
    parallelFor(int(images.size()), [&](int k) {
        QImage i = std::move(images[size_t(k)]);
        const auto &t = f.textures[size_t(k)];
        if (i.isNull()) return;
        if (i.size() != QSize(t.w, t.h)) i = i.scaled(t.w, t.h, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        i = i.convertToFormat(QImage::Format_RGBA8888);
        uint32_t *d = f.data.data() + t.offset;
        for (int y = 0; y < t.h; ++y) std::memcpy(d + size_t(y) * size_t(t.w), i.constScanLine(y), size_t(t.w) * 4);
        int w = t.w, h = t.h;
        for (int l = 1; l < t.levels; ++l) {
            uint32_t *n = d + size_t(w) * size_t(h);
            const int nw = std::max(1, w / 2), nh = std::max(1, h / 2);
            for (int y = 0; y < nh; ++y) for (int x = 0; x < nw; ++x) {
                const int x0 = std::min(w - 1, x * 2), x1 = std::min(w - 1, x * 2 + 1), y0 = std::min(h - 1, y * 2), y1 = std::min(h - 1, y * 2 + 1);
                const uint32_t q[4] = {d[y0 * w + x0], d[y0 * w + x1], d[y1 * w + x0], d[y1 * w + x1]};
                uint32_t o = 0;
                for (int c = 0; c < 32; c += 8) o |= (((q[0] >> c & 255) + (q[1] >> c & 255) + (q[2] >> c & 255) + (q[3] >> c & 255) + 2) / 4) << c;
                n[y * nw + x] = o;
            }
            d = n; w = nw; h = nh;
        }
    });
}
} // namespace

std::shared_ptr<const Mesh> buildRig(RigFile &&file)
{
    auto rig = std::make_shared<Rig>(std::move(file.rig));
    Rig &r = *rig;
    auto mesh = std::make_shared<Mesh>();
    mesh->zUp = false;

    // The node that carries the character: the first one, from the top, that the actions move among those above a bone.
    std::vector<char> above(r.nodes.size(), 0);
    if (r.bones.size() > 1) for (auto &b : r.bones) for (int n = b.node; n >= 0 && !above[size_t(n)]; n = r.nodes[size_t(n)].parent) above[size_t(n)] = 1;
    bool skeleton = false;
    for (auto &w : r.weights) if (w[1] > 0) { skeleton = true; break; }
    if (r.tri.empty()) { skeleton = true; std::fill(above.begin(), above.end(), 1); } // a file of movements only
    r.skeleton = skeleton;
    if (skeleton) {
        std::vector<char> moved(r.nodes.size(), 0);
        for (auto &a : r.actions) for (auto &c : a.channels) if (c.what == Rig::Channel::Move && c.node >= 0) {
            float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
            const size_t per = c.mode == 2 ? 3 : 1;
            for (size_t k = 0; k < c.times.size(); ++k) for (size_t x = 0; x < 3; ++x) { const float v = c.values[(k * per + (per == 3)) * 3 + x]; lo[x] = std::min(lo[x], v); hi[x] = std::max(hi[x], v); }
            if (hi[0] - lo[0] + hi[1] - lo[1] + hi[2] - lo[2] > 1e-5f) moved[size_t(c.node)] = 1;
        }
        for (size_t i = 0; i < r.nodes.size() && r.root < 0; ++i) if (above[i] && moved[i]) r.root = int(i);
        // Nothing moves yet, but another file may: the hips are where the skeleton first divides.
        if (r.root < 0) for (size_t i = 0; i < r.nodes.size() && r.root < 0; ++i) if (above[i] && plainName(r.nodes[i].name).contains("hips")) r.root = int(i);
    }
    if (r.tri.empty()) { mesh->rig = rig; return mesh; } // movements for another character

    // Unit object, from the pose it was modelled in.
    const Placed raw = place(r, restOf(r));
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    for (uint32_t i : r.tri) for (int a = 0; a < 3; ++a) { lo[a] = std::min(lo[a], raw.v[i][a]); hi[a] = std::max(hi[a], raw.v[i][a]); }
    const QVector3D l(lo[0], lo[1], lo[2]), h(hi[0], hi[1], hi[2]);
    const float side = std::max({h.x() - l.x(), h.y() - l.y(), h.z() - l.z()});
    if (!(side > 0) || !std::isfinite(side)) return {};
    r.side = side; r.mid = (l + h) / 2;
    mesh->size = h - l; mesh->half = (h - l) / (2 * side);

    auto fixed = std::make_shared<Fixed>();
    fixed->looks = std::move(file.looks);
    for (size_t i = 0; i < file.faces.size(); ++i) {
        const int look = file.lookOf[i];
        mesh->surfaces.push_back({file.faces[i].part, file.faces[i].colour, look});
        mesh->parts = std::max(mesh->parts, file.faces[i].part + 1);
    }

    // Hierarchy, then the triangles in its order.
    const Placed x = place(r, restOf(r));
    const size_t n = r.tri.size() / 3;
    std::vector<uint32_t> order(n);
    std::iota(order.begin(), order.end(), 0u);
    std::vector<std::array<float, 6>> boxes(n);
    for (size_t t = 0; t < n; ++t) {
        auto &b = boxes[t];
        b = {1e30f, 1e30f, 1e30f, -1e30f, -1e30f, -1e30f};
        for (size_t c = 0; c < 3; ++c) for (size_t a = 0; a < 3; ++a) { const float v = x.v[r.tri[t * 3 + c]][int(a)]; b[a] = std::min(b[a], v); b[3 + a] = std::max(b[3 + a], v); }
    }
    mesh->data = buildTree(boxes, order);
    mesh->triangles = int(n); mesh->triBase = int(mesh->data.size()); mesh->nodes = mesh->triBase / Mesh::kNode;
    {
        std::vector<uint32_t> tri(n * 3); std::vector<int> face(n);
        for (size_t t = 0; t < n; ++t) { for (size_t c = 0; c < 3; ++c) tri[t * 3 + c] = r.tri[order[t] * 3 + c]; face[t] = r.face[order[t]]; }
        r.tri = std::move(tri); r.face = std::move(face);
    }
    fixed->data.resize(n * Fixed::kExtra);
    for (size_t t = 0; t < n; ++t) {
        uint32_t *d = &fixed->data[t * Fixed::kExtra];
        const uint32_t *v = &r.tri[t * 3];
        float f[7];
        for (size_t c = 0; c < 3; ++c) { f[c * 2] = r.uv[v[c]][0]; f[c * 2 + 1] = r.uv[v[c]][1]; d[6 + c] = r.colour.empty() ? 0xffffffffu : r.colour[v[c]]; }
        // How many texels a length covers, for the choice of the smaller copies.
        const float area = QVector3D::crossProduct(x.v[v[1]] - x.v[v[0]], x.v[v[2]] - x.v[v[0]]).length();
        const float flat = std::abs((f[2] - f[0]) * (f[5] - f[1]) - (f[4] - f[0]) * (f[3] - f[1]));
        f[6] = area > 0 ? std::sqrt(flat / area) : 0;
        std::memcpy(d, f, 24); std::memcpy(d + 9, f + 6, 4);
        d[10] = d[11] = 0;
    }
    packTextures(file.textures, *fixed);
    for (auto &k : fixed->looks) for (int &t : k.tex) if (t >= 0 && !fixed->textures[size_t(t)].w) t = -1; // a picture that was not found
    mesh->fixed = fixed;
    mesh->data.resize(size_t(mesh->triBase) + n * Mesh::kTri);
    putTriangles(r, x, holesOf(*mesh), mesh->data.data() + mesh->triBase);
    mesh->rig = rig;
    return mesh;
}

std::shared_ptr<const Mesh> posed(const std::shared_ptr<const Mesh> &mesh, const std::vector<Playing> &list, bool inPlace)
{
    if (!mesh || !mesh->rig || !mesh->triangles || list.empty()) return mesh;
    const Rig &r = *mesh->rig;

    // The last few poses are kept: a still picture is asked for more than once.
    struct Kept { std::weak_ptr<const Mesh> mesh; QByteArray key; std::shared_ptr<const Mesh> pose; };
    static std::mutex mutex;
    static std::list<Kept> kept;
    QByteArray key;
    auto add = [&](const void *d, size_t n) { key.append(static_cast<const char *>(d), qsizetype(n)); };
    for (auto &p : list) { const void *f = p.from.get(); add(&f, sizeof f); add(&p.action, sizeof p.action); add(&p.seconds, sizeof p.seconds); add(&p.loop, sizeof p.loop); add(&p.weight, sizeof p.weight); }
    add(&inPlace, sizeof inPlace);
    {
        std::lock_guard l(mutex);
        for (auto it = kept.begin(); it != kept.end();) {
            if (it->mesh.expired()) { it = kept.erase(it); continue; }
            if (it->key == key && it->mesh.lock() == mesh) { kept.splice(kept.begin(), kept, it); return kept.front().pose; }
            ++it;
        }
    }

    State s = restOf(r);
    bool first = true;
    for (auto &p : list) {
        const Rig *from = p.from ? p.from->rig.get() : &r;
        if (!from || p.action < 0 || size_t(p.action) >= from->actions.size()) { if (!first) { // back to the pose it was modelled in
                const State rest = restOf(r); const float g = float(p.weight);
                for (size_t i = 0; i < s.nodes.size(); ++i) { auto &a = s.nodes[i]; auto &b = rest.nodes[i]; a.t += (b.t - a.t) * g; a.s += (b.s - a.s) * g; a.r = QQuaternion::slerp(a.r, b.r, g); }
                s.travel *= 1 - g;
            } first = false; continue; }
        const auto &a = from->actions[size_t(p.action)];
        double t = std::max(0.0, p.seconds), laps = 0;
        if (p.loop && a.length > 0) { laps = std::floor(t / a.length); t -= laps * a.length; } else t = std::min(t, a.length);
        State now = restOf(r);
        play(r, *from, a, t, now);
        // A walk goes on from where the last step ended, or stays on the spot.
        if (r.root >= 0) {
            const QVector3D start = standing(r, *from, a, 0);
            if (inPlace) now.travel = flat(start - standing(r, *from, a, t));
            else if (laps > 0) now.travel = flat(standing(r, *from, a, a.length) - start) * float(laps);
        }
        if (first) { s = std::move(now); first = false; continue; }
        const float g = float(std::clamp(p.weight, 0.0, 1.0));
        for (size_t i = 0; i < s.nodes.size(); ++i) { auto &x = s.nodes[i]; auto &y = now.nodes[i]; x.t += (y.t - x.t) * g; x.s += (y.s - x.s) * g; x.r = QQuaternion::slerp(x.r, y.r, g); }
        for (size_t i = 0; i < s.shapes.size(); ++i) for (size_t k = 0; k < s.shapes[i].size(); ++k) s.shapes[i][k] += (at(now.shapes[i], k) - s.shapes[i][k]) * g;
        s.travel += (now.travel - s.travel) * g;
    }

    auto out = std::make_shared<Mesh>();
    out->nodes = mesh->nodes; out->triangles = mesh->triangles; out->triBase = mesh->triBase;
    out->surfaces = mesh->surfaces; out->parts = mesh->parts; out->zUp = mesh->zUp; out->size = mesh->size; out->half = mesh->half;
    out->fixed = mesh->fixed; out->rig = mesh->rig;
    out->data.resize(mesh->data.size());
    std::memcpy(out->data.data(), mesh->data.data(), size_t(mesh->triBase) * 4);
    putTriangles(r, place(r, s), holesOf(*mesh), out->data.data() + out->triBase);
    refit(*out);
    std::lock_guard l(mutex);
    kept.push_front({mesh, key, out});
    if (kept.size() > 12) kept.pop_back();
    return out;
}

} // namespace omc
