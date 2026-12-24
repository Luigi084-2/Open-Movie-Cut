// SPDX-License-Identifier: GPL-3.0-or-later
#include "Mesh.h"
#include "Rig.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <future>
#include <mutex>
#include <numeric>
#include <unordered_map>

namespace omc {

static QString say(const char *s) { return QCoreApplication::translate("Mesh", s); }

QStringList modelExtensions()
{
    QStringList l{"stl", "obj", "ply", "glb", "gltf", "fbx"};
#ifdef OMC_STEP
    l << "step" << "stp" << "iges" << "igs" << "brep";
#endif
    return l;
}

bool isModelFile(const QString &path) { return modelExtensions().contains(QFileInfo(path).suffix().toLower()); }

// ---------------------------------------------------------------- readers

namespace {

// Fast reader for the text formats: a cursor over the whole file.
struct Text {
    const char *p, *end;
    void blanks() { while (p < end && (*p == ' ' || *p == '\t' || *p == '\r')) ++p; }
    void line() { while (p < end && *p != '\n') ++p; if (p < end) ++p; }
    bool eol() { blanks(); return p >= end || *p == '\n'; }
    QByteArrayView word() { blanks(); const char *a = p; while (p < end && *p > ' ') ++p; return {a, p - a}; }
    QString rest() { blanks(); const char *a = p; while (p < end && *p != '\n') ++p; return QString::fromUtf8(a, p - a).trimmed(); }
    bool number(double &v) // locale independent, unlike strtod
    {
        blanks();
        const char *a = p;
        bool neg = false, any = false;
        if (p < end && (*p == '-' || *p == '+')) neg = *p++ == '-';
        double m = 0; int e = 0;
        while (p < end && *p >= '0' && *p <= '9') { m = m * 10 + (*p++ - '0'); any = true; }
        if (p < end && *p == '.') { ++p; while (p < end && *p >= '0' && *p <= '9') { m = m * 10 + (*p++ - '0'); --e; any = true; } }
        if (!any) { p = a; return false; }
        if (p < end && (*p == 'e' || *p == 'E')) {
            ++p; bool en = false; int x = 0;
            if (p < end && (*p == '-' || *p == '+')) en = *p++ == '-';
            while (p < end && *p >= '0' && *p <= '9') x = std::min(9999, x * 10 + (*p++ - '0'));
            e += en ? -x : x;
        }
        v = (neg ? -m : m) * (e ? std::pow(10.0, e) : 1);
        return true;
    }
    bool vec(QVector3D &o) { double a, b, c; if (!number(a) || !number(b) || !number(c)) return false; o = {float(a), float(b), float(c)}; return true; }
};

template <class T> T rd(const char *p) { T v; std::memcpy(&v, p, sizeof v); return v; } // little endian, like every target

bool readStl(const QByteArray &d, RawMesh &m)
{
    if (d.size() >= 84) {
        const uint64_t n = rd<uint32_t>(d.constData() + 80);
        // The size settles it: some binary files start with "solid" too.
        if (n && uint64_t(d.size()) >= 84 + n * 50 && (uint64_t(d.size()) < 84 + n * 50 + 512 || !d.startsWith("solid"))) {
            m.v.resize(size_t(n) * 3);
            for (uint64_t i = 0; i < n; ++i)
                for (uint64_t k = 0; k < 3; ++k) {
                    const char *p = d.constData() + 84 + i * 50 + 12 + k * 12;
                    m.v[size_t(i * 3 + k)] = {rd<float>(p), rd<float>(p + 4), rd<float>(p + 8)};
                }
            return true;
        }
    }
    Text t{d.constData(), d.constData() + d.size()};
    while (t.p < t.end) {
        const auto w = t.word();
        QVector3D v;
        if (w.size() == 6 && w.compare("vertex", Qt::CaseInsensitive) == 0 && t.vec(v)) m.v.push_back(v);
        else if (w.isEmpty()) t.line();
    }
    m.v.resize(m.v.size() / 3 * 3);
    return !m.v.empty();
}

bool readObj(const QString &path, const QByteArray &d, RawMesh &m)
{
    m.zUp = false;
    std::vector<QVector3D> pos;
    QHash<QString, QColor> colours;
    QHash<QString, int> faces, parts;
    QString object, material;
    int current = -1;
    Text t{d.constData(), d.constData() + d.size()};
    std::vector<uint32_t> poly;
    while (t.p < t.end) {
        const auto w = t.word();
        if (w == QByteArrayView("v")) { QVector3D v; if (t.vec(v)) pos.push_back(v); }
        else if (w == QByteArrayView("f")) {
            poly.clear();
            while (!t.eol()) {
                double i;
                if (!t.number(i)) break;
                while (t.p < t.end && *t.p > ' ') ++t.p; // texture and normal numbers
                const int64_t k = i < 0 ? int64_t(pos.size()) + int64_t(i) : int64_t(i) - 1;
                if (k >= 0 && k < int64_t(pos.size())) poly.push_back(uint32_t(k));
            }
            if (current < 0) {
                const QString key = object + '\n' + material;
                current = faces.value(key, -1);
                if (current < 0) {
                    current = int(m.faces.size());
                    faces[key] = current;
                    if (!parts.contains(object)) parts[object] = int(parts.size());
                    m.faces.push_back({parts[object], colours.value(material), material});
                }
            }
            for (size_t k = 2; k < poly.size(); ++k) { m.index.insert(m.index.end(), {poly[0], poly[k - 1], poly[k]}); m.face.push_back(current); }
        }
        else if (w == QByteArrayView("o") || w == QByteArrayView("g")) { object = t.rest(); current = -1; }
        else if (w == QByteArrayView("usemtl")) { material = t.rest(); current = -1; }
        else if (w == QByteArrayView("mtllib")) {
            QFile f(QFileInfo(path).dir().filePath(t.rest()));
            if (f.open(QIODevice::ReadOnly)) {
                const QByteArray mt = f.readAll();
                Text x{mt.constData(), mt.constData() + mt.size()};
                QString name;
                while (x.p < x.end) {
                    const auto k = x.word();
                    QVector3D c;
                    if (k == QByteArrayView("newmtl")) name = x.rest();
                    else if (k == QByteArrayView("Kd") && x.vec(c)) colours[name] = QColor::fromRgbF(std::clamp(c.x(), 0.f, 1.f), std::clamp(c.y(), 0.f, 1.f), std::clamp(c.z(), 0.f, 1.f));
                    x.line();
                }
            }
        }
        t.line();
    }
    m.v = std::move(pos);
    if (m.faces.size() <= 1 && !(m.faces.size() == 1 && m.faces[0].colour.isValid())) { m.face.clear(); m.faces.clear(); } // nothing useful in the file: find the surfaces
    return !m.index.empty();
}

bool readPly(const QByteArray &d, RawMesh &m)
{
    struct Prop { QByteArray name; int size = 0; bool real = false, sign = false, list = false; int countSize = 0; };
    struct Element { QByteArray name; int64_t count = 0; std::vector<Prop> props; };
    std::vector<Element> el;
    qsizetype at = 0;
    int format = -1; // 0 ascii, 1 little, 2 big
    auto type = [](const QByteArray &t, Prop &p) {
        p.size = t == "char" || t == "uchar" || t == "int8" || t == "uint8" ? 1 : t == "short" || t == "ushort" || t == "int16" || t == "uint16" ? 2 : t == "double" || t == "float64" ? 8 : 4;
        p.real = t.startsWith("float") || t == "double"; p.sign = !t.startsWith('u');
    };
    for (;;) {
        const qsizetype e = d.indexOf('\n', at);
        if (e < 0) return false;
        const auto l = d.mid(at, e - at).simplified().split(' ');
        at = e + 1;
        if (l[0] == "end_header") break;
        if (l[0] == "format" && l.size() > 1) format = l[1] == "ascii" ? 0 : l[1] == "binary_little_endian" ? 1 : 2;
        else if (l[0] == "element" && l.size() > 2) el.push_back({l[1], l[2].toLongLong(), {}});
        else if (l[0] == "property" && !el.empty() && l.size() > 2) {
            Prop p; p.name = l.back();
            if (l[1] == "list" && l.size() > 4) { Prop c; type(l[2], c); type(l[3], p); p.list = true; p.countSize = c.size; }
            else type(l[1], p);
            el.back().props.push_back(p);
        }
    }
    if (format < 0) return false;
    Text t{d.constData() + at, d.constData() + d.size()};
    bool ok = true;
    auto scalar = [&](int size, bool real, bool sign) -> double {
        double v = 0;
        if (!format) { while (t.p < t.end && *t.p <= ' ') ++t.p; if (!t.number(v)) ok = false; return v; }
        if (t.end - t.p < size) { ok = false; return 0; }
        char b[8];
        for (int i = 0; i < size; ++i) b[i] = t.p[format == 2 ? size - 1 - i : i];
        t.p += size;
        if (real) return size == 8 ? rd<double>(b) : double(rd<float>(b));
        switch (size) {
        case 1: return sign ? double(rd<int8_t>(b)) : double(rd<uint8_t>(b));
        case 2: return sign ? double(rd<int16_t>(b)) : double(rd<uint16_t>(b));
        default: return sign ? double(rd<int32_t>(b)) : double(rd<uint32_t>(b));
        }
    };
    std::vector<uint32_t> poly;
    for (auto &e : el)
        for (int64_t i = 0; i < e.count && ok; ++i) {
            QVector3D v;
            for (auto &p : e.props) {
                if (p.list) {
                    const int n = int(scalar(p.countSize, false, false));
                    if (n < 0 || n > 100000) return false;
                    poly.clear();
                    for (int k = 0; k < n && ok; ++k) poly.push_back(uint32_t(scalar(p.size, p.real, p.sign)));
                    if (e.name == "face" && p.name.startsWith("vertex_ind"))
                        for (size_t k = 2; k < poly.size(); ++k) m.index.insert(m.index.end(), {poly[0], poly[k - 1], poly[k]});
                } else {
                    const double x = scalar(p.size, p.real, p.sign);
                    if (p.name == "x") v.setX(float(x)); else if (p.name == "y") v.setY(float(x)); else if (p.name == "z") v.setZ(float(x));
                }
            }
            if (e.name == "vertex") m.v.push_back(v);
        }
    return ok && !m.index.empty();
}

struct Key3 { int32_t x, y, z; bool operator==(const Key3 &) const = default; };
struct Key3Hash { size_t operator()(const Key3 &k) const { return size_t(uint32_t(k.x) * 73856093u) ^ (size_t(uint32_t(k.y) * 19349663u) << 13) ^ (size_t(uint32_t(k.z) * 83492791u) << 26); } };

// ---------------------------------------------------------------- hierarchy

struct Box {
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    void add(const QVector3D &p) { for (int a = 0; a < 3; ++a) { lo[a] = std::min(lo[a], p[a]); hi[a] = std::max(hi[a], p[a]); } }
    void add(const Box &b) { for (int a = 0; a < 3; ++a) { lo[a] = std::min(lo[a], b.lo[a]); hi[a] = std::max(hi[a], b.hi[a]); } }
    float area() const { const float x = hi[0] - lo[0], y = hi[1] - lo[1], z = hi[2] - lo[2]; return x < 0 ? 0 : x * y + y * z + z * x; }
};

struct Builder {
    const std::vector<Box> &boxes;
    std::vector<uint32_t> &order;
    std::vector<float> &out;            // room for 2n nodes
    std::atomic<int> used{1};

    void node(int at, int first, int count, int depth)
    {
        Box all, mid;
        for (int i = first; i < first + count; ++i) { const Box &b = boxes[order[size_t(i)]]; all.add(b); mid.add(centre(b)); }
        float *n = &out[size_t(at) * Mesh::kNode];
        for (int a = 0; a < 3; ++a) { n[a] = all.lo[a]; n[4 + a] = all.hi[a]; }
        auto leaf = [&] { std::memcpy(n + 3, &first, 4); std::memcpy(n + 7, &count, 4); };
        if (count <= 2 || depth > 58) return leaf(); // the tracer's stack holds 64
        constexpr int kBins = 16;
        float best = float(count) * all.area();
        int axis = -1, cut = 0;
        for (int a = 0; a < 3; ++a) {
            const float w = mid.hi[a] - mid.lo[a];
            if (!(w > 1e-12f)) continue;
            Box bin[kBins]; int num[kBins] = {};
            const float k = kBins / w;
            for (int i = first; i < first + count; ++i) {
                const Box &b = boxes[order[size_t(i)]];
                const int j = std::clamp(int(((b.lo[a] + b.hi[a]) / 2 - mid.lo[a]) * k), 0, kBins - 1);
                bin[j].add(b); ++num[j];
            }
            float right[kBins]; Box r; int c = 0;
            for (int j = kBins - 1; j > 0; --j) { r.add(bin[j]); c += num[j]; right[j] = r.area() * float(c); }
            Box l; c = 0;
            for (int j = 1; j < kBins; ++j) {
                l.add(bin[j - 1]); c += num[j - 1];
                const float cost = all.area() * 0.7f + l.area() * float(c) + right[j];
                if (c && c < count && cost < best) { best = cost; axis = a; cut = j; }
            }
        }
        int m;
        if (axis < 0) {
            if (count <= 8) return leaf();
            m = first + count / 2; // identical centres: any halves will do
        } else {
            const float k = kBins / (mid.hi[axis] - mid.lo[axis]), lo = mid.lo[axis];
            m = int(std::partition(order.begin() + first, order.begin() + first + count, [&](uint32_t t) {
                const Box &b = boxes[t];
                return std::clamp(int(((b.lo[axis] + b.hi[axis]) / 2 - lo) * k), 0, kBins - 1) < cut;
            }) - order.begin());
        }
        const int kid = used.fetch_add(2), zero = 0;
        std::memcpy(n + 3, &kid, 4); std::memcpy(n + 7, &zero, 4);
        if (count > 40000) {
            auto f = std::async(std::launch::async, [&] { node(kid, first, m - first, depth + 1); });
            node(kid + 1, m, first + count - m, depth + 1);
            f.get();
        } else { node(kid, first, m - first, depth + 1); node(kid + 1, m, first + count - m, depth + 1); }
    }
    static QVector3D centre(const Box &b) { return {(b.lo[0] + b.hi[0]) / 2, (b.lo[1] + b.hi[1]) / 2, (b.lo[2] + b.hi[2]) / 2}; }
};

} // namespace

std::vector<float> buildTree(const std::vector<std::array<float, 6>> &in, std::vector<uint32_t> &order)
{
    std::vector<Box> boxes(in.size());
    for (size_t i = 0; i < in.size(); ++i) for (size_t a = 0; a < 3; ++a) { boxes[i].lo[a] = in[i][a]; boxes[i].hi[a] = in[i][3 + a]; }
    std::vector<float> nodes(in.size() * 2 * Mesh::kNode);
    Builder b{boxes, order, nodes};
    b.node(0, 0, int(in.size()), 0);
    nodes.resize(size_t(b.used) * Mesh::kNode);
    return nodes;
}

std::shared_ptr<const Mesh> buildMesh(RawMesh &&raw)
{
    if (raw.index.empty()) { raw.index.resize(raw.v.size()); std::iota(raw.index.begin(), raw.index.end(), 0u); }
    // Centre and scale: the largest side becomes 1.
    Box box;
    for (uint32_t i : raw.index) {
        if (i >= raw.v.size()) return {};
        const auto &p = raw.v[i];
        if (std::isfinite(p.x()) && std::isfinite(p.y()) && std::isfinite(p.z())) box.add(p);
    }
    const QVector3D lo(box.lo[0], box.lo[1], box.lo[2]), hi(box.hi[0], box.hi[1], box.hi[2]);
    const float side = std::max({hi.x() - lo.x(), hi.y() - lo.y(), hi.z() - lo.z()});
    if (!(side > 0) || !std::isfinite(side)) return {};
    auto mesh = std::make_shared<Mesh>();
    mesh->size = hi - lo; mesh->half = (hi - lo) / (2 * side); mesh->zUp = raw.zUp;
    const QVector3D mid = (lo + hi) / 2;

    // Merge the vertices that share a place, drop flat triangles.
    std::vector<QVector3D> v;
    std::vector<uint32_t> same(raw.v.size());
    {
        std::unordered_map<Key3, uint32_t, Key3Hash> seen;
        seen.reserve(raw.v.size() / 3);
        for (size_t i = 0; i < raw.v.size(); ++i) {
            QVector3D p = (raw.v[i] - mid) / side;
            if (!(p.length() < 4)) p = {}; // not a number
            const auto [it, fresh] = seen.try_emplace(Key3{int32_t(std::lround(p.x() * 4e6f)), int32_t(std::lround(p.y() * 4e6f)), int32_t(std::lround(p.z() * 4e6f))}, uint32_t(v.size()));
            if (fresh) v.push_back(p);
            same[i] = it->second;
        }
    }
    std::vector<uint32_t> tri;
    std::vector<int> face;
    const bool given = raw.face.size() == raw.index.size() / 3 && !raw.faces.empty();
    tri.reserve(raw.index.size());
    for (size_t i = 0; i + 2 < raw.index.size(); i += 3) {
        const uint32_t a = same[raw.index[i]], b = same[raw.index[i + 1]], c = same[raw.index[i + 2]];
        if (a == b || b == c || a == c) continue;
        tri.insert(tri.end(), {a, b, c});
        if (given) face.push_back(raw.face[i / 3]);
    }
    raw.v = {}; raw.index = {};
    const int n = int(tri.size() / 3);
    if (!n) return {};
    std::vector<QVector3D> flat(static_cast<size_t>(n)); // unit normals
    std::vector<float> area(static_cast<size_t>(n));
    for (size_t i = 0; i < size_t(n); ++i) {
        const QVector3D c = QVector3D::crossProduct(v[tri[i * 3 + 1]] - v[tri[i * 3]], v[tri[i * 3 + 2]] - v[tri[i * 3]]);
        area[i] = c.length();
        flat[i] = area[i] > 0 ? c / area[i] : QVector3D(0, 0, 1);
    }
    // Triangles around each vertex.
    std::vector<uint32_t> start(v.size() + 1, 0), around(tri.size());
    for (uint32_t t : tri) ++start[t + 1];
    for (size_t i = 1; i < start.size(); ++i) start[i] += start[i - 1];
    { auto at = start; for (size_t i = 0; i < tri.size(); ++i) around[at[tri[i]]++] = uint32_t(i / 3); }

    if (!given) {
        // Parts: pieces that touch. Surfaces: neighbours meeting at less than 30 degrees.
        auto flood = [&](float minDot, std::vector<int> &id) {
            id.assign(size_t(n), -1);
            int count = 0;
            std::vector<uint32_t> todo;
            for (uint32_t s = 0; s < uint32_t(n); ++s) {
                if (id[s] >= 0) continue;
                id[s] = count; todo.push_back(s);
                while (!todo.empty()) {
                    const uint32_t t = todo.back(); todo.pop_back();
                    for (int e = 0; e < 3; ++e) {
                        const uint32_t a = tri[t * 3 + size_t(e)], b = tri[t * 3 + size_t(e + 1) % 3];
                        for (uint32_t k = start[a]; k < start[a + 1]; ++k) {
                            const uint32_t o = around[k];
                            if (id[o] >= 0 || (tri[o * 3] != b && tri[o * 3 + 1] != b && tri[o * 3 + 2] != b)) continue;
                            if (QVector3D::dotProduct(flat[t], flat[o]) < minDot) continue;
                            id[o] = count; todo.push_back(o);
                        }
                    }
                }
                ++count;
            }
            return count;
        };
        std::vector<int> part;
        mesh->parts = flood(-2, part);
        const int surfaces = flood(0.866f, face);
        mesh->surfaces.resize(size_t(surfaces));
        for (size_t i = 0; i < size_t(n); ++i) mesh->surfaces[size_t(face[i])].part = part[i];
    } else {
        for (auto &f : raw.faces) { mesh->surfaces.push_back({f.part, f.colour, -1}); mesh->parts = std::max(mesh->parts, f.part + 1); }
        for (auto &f : face) f = std::clamp(f, 0, int(raw.faces.size()) - 1);
    }

    std::vector<Box> boxes(static_cast<size_t>(n));
    for (size_t i = 0; i < tri.size(); ++i) boxes[i / 3].add(v[tri[i]]);
    std::vector<uint32_t> order(static_cast<size_t>(n));
    std::iota(order.begin(), order.end(), 0u);
    std::vector<float> nodes(size_t(n) * 2 * Mesh::kNode);
    Builder b{boxes, order, nodes};
    b.node(0, 0, n, 0);
    mesh->nodes = b.used; mesh->triangles = n; mesh->triBase = mesh->nodes * Mesh::kNode;
    nodes.resize(size_t(mesh->triBase));
    nodes.resize(size_t(mesh->triBase) + size_t(n) * Mesh::kTri);
    for (size_t i = 0; i < size_t(n); ++i) {
        const uint32_t t = order[i];
        float *d = &nodes[size_t(mesh->triBase) + i * Mesh::kTri];
        auto put = [&](int at, const QVector3D &p) { d[at] = p.x(); d[at + 1] = p.y(); d[at + 2] = p.z(); };
        const QVector3D &a = v[tri[t * 3]];
        put(0, a); put(3, v[tri[t * 3 + 1]] - a); put(6, v[tri[t * 3 + 2]] - a);
        for (size_t c = 0; c < 3; ++c) { // rounded where the angle is soft, sharp on real edges
            QVector3D s;
            const uint32_t p = tri[t * 3 + c];
            for (uint32_t k = start[p]; k < start[p + 1]; ++k) if (QVector3D::dotProduct(flat[around[k]], flat[t]) > 0.8f) s += flat[around[k]] * area[around[k]];
            const float l = s.length();
            put(9 + int(c) * 3, l > 0 ? s / l : flat[t]);
        }
        std::memcpy(d + 18, &face[t], 4);
        d[19] = 0;
    }
    mesh->data = std::move(nodes);
    return mesh;
}

bool readModel(const QString &path, RawMesh &m, QString *error)
{
    auto fail = [&](const QString &e) { if (error) *error = e; return false; };
    const QString ext = QFileInfo(path).suffix().toLower();
    if (ext != "stl" && ext != "obj" && ext != "ply") return readStep(path, m, error);
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return fail(f.errorString());
    const QByteArray d = f.readAll();
    const bool ok = ext == "stl" ? readStl(d, m) : ext == "obj" ? readObj(path, d, m) : readPly(d, m);
    return ok || fail(say(QT_TRANSLATE_NOOP("Mesh", "This 3D file is empty or damaged.")));
}

QStringList actionsOf(const Mesh &m)
{
    QStringList l;
    if (m.rig) for (auto &a : m.rig->actions) l << a.name;
    return l;
}

std::shared_ptr<const Mesh> loadMesh(const QString &path, QString *error)
{
    auto m = loadMotion(path, error);
    if (!m || m->triangles) return m;
    if (error) *error = say(QT_TRANSLATE_NOOP("Mesh", "This file only holds movements. Select a character in the timeline, then add them in its 3D page."));
    return {};
}

std::shared_ptr<const Mesh> loadMotion(const QString &path, QString *error)
{
    struct Entry { std::shared_ptr<const Mesh> mesh; QString error; uint64_t used = 0; };
    static std::mutex m;
    static QHash<QString, std::shared_future<Entry>> cache;
    static QHash<QString, uint64_t> used;
    static uint64_t tick = 0;
    const QString key = path + '|' + QString::number(QFileInfo(path).lastModified().toMSecsSinceEpoch());
    std::promise<Entry> mine;
    std::shared_future<Entry> result;
    bool work = false;
    {
        std::lock_guard l(m);
        used[key] = ++tick;
        if (auto it = cache.constFind(key); it != cache.constEnd()) result = *it;
        else {
            while (cache.size() >= 24) { // clips on screen keep theirs alive
                auto old = std::min_element(used.begin(), used.end());
                cache.remove(old.key()); used.erase(old);
            }
            cache[key] = result = mine.get_future().share();
            used[key] = tick;
            work = true;
        }
    }
    if (work) {
        Entry e;
        RawMesh raw;
        try { // the CAD library throws, and a huge file may not fit in memory
            if (isRigFile(path)) { RigFile f; if (readRig(path, f, &e.error) && !(e.mesh = buildRig(std::move(f)))) e.error = say(QT_TRANSLATE_NOOP("Mesh", "This 3D file is empty or damaged.")); }
            else if (readModel(path, raw, &e.error) && !(e.mesh = buildMesh(std::move(raw)))) e.error = say(QT_TRANSLATE_NOOP("Mesh", "This 3D file is empty or damaged."));
        } catch (const std::exception &x) { e.error = QString::fromLocal8Bit(x.what()); }
        mine.set_value(std::move(e));
    }
    const Entry &e = result.get();
    if (!e.mesh && error) *error = e.error;
    return e.mesh;
}

std::shared_ptr<const Mesh> ballMesh()
{
    static const auto mesh = [] {
        RawMesh r;
        constexpr int kU = 64, kV = 32;
        auto at = [](int i, int j) {
            const double a = 2 * M_PI * i / kU, b = M_PI * j / kV;
            return QVector3D(float(std::sin(b) * std::cos(a)), float(std::cos(b)), float(std::sin(b) * std::sin(a)));
        };
        for (int j = 0; j < kV; ++j)
            for (int i = 0; i < kU; ++i) for (auto &p : {at(i, j), at(i + 1, j), at(i + 1, j + 1), at(i, j), at(i + 1, j + 1), at(i, j + 1)}) r.v.push_back(p);
        r.zUp = false;
        return buildMesh(std::move(r));
    }();
    return mesh;
}

#ifndef OMC_STEP
bool readStep(const QString &, RawMesh &, QString *error)
{
    if (error) *error = say(QT_TRANSLATE_NOOP("Mesh", "This version was built without STEP support."));
    return false;
}
#endif

} // namespace omc
