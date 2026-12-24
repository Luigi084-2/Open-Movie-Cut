// SPDX-License-Identifier: GPL-3.0-or-later
#include "Gpu.h"
#include "Renderer3D.h"
#include "Layout.h"
#include "media/Rig.h"
#include "Trace.h"
#include "trace_spv.h"
#include <QHash>
#include <QtMath>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstring>
#include <thread>

namespace omc {

static constexpr int kPoses = 8, kCameras = 48, kInstances = 144, kInstance = 8 + kPoses * 12, kMaterial = 24; // see trace.glsl

// ---------------------------------------------------------------- view

static QVector3D direction(double azimuth, double height)
{
    const double a = qDegreesToRadians(azimuth), h = qDegreesToRadians(height);
    return {float(std::sin(a) * std::cos(h)), float(std::sin(h)), float(std::cos(a) * std::cos(h))};
}

struct Eye { QVector3D eye, right, up, forward; };
static Eye eyeOf(const Object3D &o, double t, double fps)
{
    const Camera3D c = o.cameraAt(t, fps);
    const float dist = float(0.5 / std::tan(qDegreesToRadians(c.fov) / 2) * c.distance);
    const QVector3D back = direction(c.turn, c.tilt);
    const double a = qDegreesToRadians(c.turn), k = qDegreesToRadians(c.roll);
    const QVector3D side(float(std::cos(a)), 0, float(-std::sin(a))), top = QVector3D::crossProduct(back, side).normalized();
    Eye e;
    // The plane of the picture is one unit high at the point looked at, times the distance.
    const float s = float(c.distance);
    e.right = (side * float(std::cos(k)) + top * float(std::sin(k))) * s;
    e.up = (top * float(std::cos(k)) - side * float(std::sin(k))) * s;
    e.forward = back * -dist;
    e.eye = QVector3D(float(c.x), float(c.y), float(c.z)) + back * dist;
    return e;
}

View3D View3D::make(const Project &p, const Clip &c, QSize out, double frame, int actor)
{
    View3D v;
    const Object3D &o = *c.object;
    const double t = double(c.in) + frame - double(c.start);
    v.object = o.actor(actor).matrixAt(t);
    const Eye e = eyeOf(o, t, p.fps.value());
    v.eye = e.eye; v.right = e.right; v.up = e.up; v.forward = e.forward;
    QTransform view; // height = 1, y up -> pixels of a picture as large as the frame
    view.translate(out.width() / 2.0, out.height() / 2.0);
    view.scale(out.height(), -out.height());
    v.toFrame = view * placement(p, c, QSizeF(out), out, int64_t(std::floor(frame)));
    return v;
}

QVector3D View3D::ray(const QPointF &px) const
{
    const QPointF q = toFrame.inverted().map(px);
    return (forward + right * float(q.x()) + up * float(q.y())).normalized();
}

std::optional<QPointF> View3D::project(const QVector3D &w) const
{
    const QVector3D d = w - eye;
    const float dist = forward.length(), z = QVector3D::dotProduct(d, forward) / dist;
    if (z < dist * 0.02f) return {};
    const float s = right.lengthSquared();
    return toFrame.map(QPointF(double(QVector3D::dotProduct(d, right) / s / z * dist), double(QVector3D::dotProduct(d, up) / s / z * dist)));
}

static void putInt(float &to, int v) { std::memcpy(&to, &v, 4); }
static void putPose(std::vector<float> &v, int instance, int k, const QMatrix4x4 &m)
{
    const QMatrix4x4 i = m.inverted();
    for (int r = 0; r < 3; ++r) for (int c = 0; c < 4; ++c) v[size_t(kInstances + instance * kInstance + 8 + k * 12 + r * 4 + c)] = i(r, c);
}

Touch touch(const View3D &v, const Mesh &m, const QPointF &px)
{
    if (!m.triangles) return {};
    std::vector<float> p(size_t(kInstances + kInstance), 0.f);
    p[17] = 1;
    putInt(p[kInstances + 1], m.triBase); putInt(p[kInstances + 2], -1);
    putPose(p, 0, 0, v.object);
    const QVector3D d = v.ray(px);
    const float o[3] = {v.eye.x(), v.eye.y(), v.eye.z()}, dir[3] = {d.x(), d.y(), d.z()};
    float t = 0;
    const int s = fx::traceRay(m.data.data(), p.data(), o, dir, t);
    if (s < 0) return {};
    return {s, m.surfaces[size_t(s)].part, 0, v.eye + d * t};
}

Touch touch(const Project &p, const Clip &c, const Meshes &all, QSize out, const QTransform &toOut, double frame, const QPointF &px)
{
    Touch best;
    float near_ = 1e30f;
    for (int i = 0; i < int(all.size()); ++i) {
        if (!all[size_t(i)]) continue;
        View3D v = View3D::make(p, c, out, frame, i);
        v.toFrame = v.toFrame * toOut;
        Touch t = touch(v, *all[size_t(i)], px);
        const float d = (t.point - v.eye).length();
        if (t && d < near_) { near_ = d; best = t; best.actor = i; }
    }
    return best;
}

// ---------------------------------------------------------------- the objects at a given time

static std::shared_ptr<const Mesh> acting(const std::shared_ptr<const Mesh> &m, const Actor &a, double t, double fps)
{
    if (!m || !m->rig) return m;
    auto playing = [&](size_t i) {
        Playing p;
        const Act &x = a.acts[i];
        if (!x.file.isEmpty()) p.from = loadMotion(x.file);
        const Mesh *from = x.file.isEmpty() ? m.get() : p.from.get();
        p.action = from && x.name != QLatin1String(kNoMove) ? int(actionsOf(*from).indexOf(x.name)) : -1;
        p.seconds = std::max(0.0, t - double(x.frame)) / fps * x.speed; p.loop = x.loop;
        return p;
    };
    std::vector<Playing> list;
    if (a.acts.empty()) {
        if (m->rig->actions.empty()) return m;
        list.push_back({nullptr, 0, std::max(0.0, t) / fps, true, 1});
    } else {
        size_t now = 0;
        while (now + 1 < a.acts.size() && double(a.acts[now + 1].frame) <= t) ++now;
        // Several short ones in a row may still be fading into each other.
        size_t from = now;
        while (from > 0 && t - double(a.acts[from].frame) < a.blend * fps) --from;
        for (size_t i = from; i <= now; ++i) {
            Playing p = playing(i);
            const double k = i == from ? 1 : std::clamp((t - double(a.acts[i].frame)) / std::max(1e-6, a.blend * fps), 0.0, 1.0);
            p.weight = k * k * (3 - 2 * k);
            list.push_back(std::move(p));
        }
        if (list.size() == 1 && list[0].action < 0) return m;
    }
    return posed(m, list, a.inPlace);
}

Meshes sceneMeshes(const Project &p, const Clip &c, double frame)
{
    Meshes l;
    if (!c.object) return l;
    const double t = double(c.in) + frame - double(c.start), fps = p.fps.value();
    for (int i = 0; i < c.object->actors(); ++i) {
        const auto *m = p.findMedia(i ? c.object->extras[size_t(i - 1)].mediaId : c.mediaId);
        l.push_back(m && m->kind == MediaKind::Model ? acting(loadMesh(m->path), c.object->actor(i), t, fps) : nullptr);
    }
    return l;
}

bool sceneMoves(const Clip &c, const Meshes &all)
{
    if (!c.object) return false;
    if (!c.object->cameraKeys.empty() || c.object->shake > 0) return true;
    for (int i = 0; i < c.object->actors(); ++i) {
        const Actor &a = c.object->actor(i);
        if (a.animated()) return true;
        if (size_t(i) < all.size() && all[size_t(i)] && all[size_t(i)]->rig && (!a.acts.empty() || !all[size_t(i)]->rig->actions.empty())) return true;
    }
    return false;
}

// Everything the rays meet, one block after the other. What moves comes last.
struct Renderer3D::Geometry {
    struct Block { std::shared_ptr<const void> owner; const void *data; size_t size, at; };
    std::vector<Block> blocks;
    size_t size = 0;
    size_t add(const std::shared_ptr<const void> &owner, const void *data, size_t n)
    {
        for (auto &b : blocks) if (b.data == data) return b.at;
        blocks.push_back({owner, data, n, size}); size += n;
        return blocks.back().at;
    }
    struct Place { size_t mesh = 0, fixed = 0; };
    std::vector<Place> places;
    static Geometry of(const Meshes &all)
    {
        Geometry g;
        g.places.resize(all.size());
        for (int pass = 0; pass < 3; ++pass) for (size_t i = 0; i < all.size(); ++i) {
            const auto &m = all[i];
            if (!m) continue;
            if (pass == 0 && m->fixed) g.places[i].fixed = g.add(m->fixed, m->fixed->data.data(), m->fixed->data.size());
            if (pass == (m->rig ? 2 : 1)) g.places[i].mesh = g.add(m, m->data.data(), m->data.size());
        }
        return g;
    }
    bool sameShape(const Geometry &o) const
    {
        return blocks.size() == o.blocks.size() && std::equal(blocks.begin(), blocks.end(), o.blocks.begin(), [](auto &a, auto &b) { return a.size == b.size; });
    }
};

// ---------------------------------------------------------------- parameters

static double linear(double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); }

static void putMaterial(std::vector<float> &v, const Material &m, const FileMaterial *file = nullptr)
{
    float r, g, b;
    m.colour.getRgbF(&r, &g, &b);
    float x[kMaterial] = {float(linear(r)), float(linear(g)), float(linear(b)), float(m.metal), float(std::clamp(m.rough, 0.02, 1.0)), float(m.coat),
        float(m.glass), float(m.glow), float(m.pattern), float(m.patternSize), 0, -1, 0, -1, -1, -1, -1};
    if (file) {
        x[10] = file->cut; x[11] = std::max(0.f, file->normal); x[12] = file->dark;
        for (int i = 0; i < 4; ++i) x[13 + i] = float(file->tex[i]);
        for (int i = 0; i < 3; ++i) x[17 + i] = file->emissive[i];
    }
    v.insert(v.end(), x, x + kMaterial);
}

std::vector<float> Renderer3D::sceneParams(const Object3D &o, const View3D &v, const Meshes &all, const Geometry &geo, Quality q, double t, double fps, double shutter)
{
    std::vector<int> cast; // those that are there
    for (int i = 0; i < int(all.size()) && i < o.actors(); ++i) if (all[size_t(i)] && all[size_t(i)]->triangles) cast.push_back(i);
    std::vector<float> p(size_t(kInstances) + cast.size() * kInstance, 0.f);
    auto set = [&](size_t i, double x) { p[i] = float(x); };
    auto put = [&](size_t i, const QVector3D &x) { p[i] = x.x(); p[i + 1] = x.y(); p[i + 2] = x.z(); };
    const Camera3D cam = o.cameraAt(t);
    const int more = cam.blur > 0 ? 2 : 1; // the blur of the lens needs more rays
    set(0, q == Quality::Draft ? 4 : q == Quality::Preview ? 24 * more : 48 * more); set(1, q == Quality::Draft ? 4 : (q == Quality::Preview ? 8 : 12) * more);
    static const struct { double r, g, b; } lamp[] = {{1.9, 1.86, 1.78}, {2.7, 2.54, 2.25}, {2.9, 1.5, 0.7}, {0.75, 0.65, 1.2}, {0.8, 0.8, 0.8}};
    const auto &l = lamp[std::clamp(o.light, 0, 4)];
    set(2, o.light); set(3, o.lightPower);
    put(4, direction(o.lightAngle, o.lightHeight));
    set(7, 0.015 + 0.4 * o.softness);
    set(8, l.r * o.lightPower); set(9, l.g * o.lightPower); set(10, l.b * o.lightPower);
    set(11, (o.shadow && o.shadowPower > 0) || o.reflection > 0 || o.backdrop); set(12, o.ground); set(13, o.shadow ? o.shadowPower : 0); set(14, o.reflection);
    set(16, q == Quality::Draft ? 0 : -1); set(17, double(cast.size()));
    const double turn = qDegreesToRadians(o.lightAngle + 40);
    set(28, std::cos(turn)); set(29, std::sin(turn));
    const double dist = double(v.forward.length());
    // Full blur: a lens as wide as a tenth of the picture.
    set(35, cam.blur * cam.blur * 0.1); set(36, std::max(0.02, (dist - cam.focus) / dist));
    set(37, o.backdrop);
    set(38, linear(o.floor.redF())); set(39, linear(o.floor.greenF())); set(46, linear(o.floor.blueF()));
    const QTransform inv = v.toFrame.inverted();
    set(40, inv.m11()); set(41, inv.m21()); set(42, inv.dx()); set(43, inv.m12()); set(44, inv.m22()); set(45, inv.dy());
    set(47, std::sqrt(std::abs(inv.determinant())) * double(v.right.length()) / dist);

    // The camera and the objects while the shutter stays open.
    bool moves = false;
    if (o.motionBlur && shutter > 0) {
        if (!(o.cameraAt(t - shutter / 2, fps) == o.cameraAt(t + shutter / 2, fps))) moves = true;
        for (int i : cast) if (const Actor &a = o.actor(i); a.animated() && !qFuzzyCompare(a.matrixAt(t - shutter / 2), a.matrixAt(t + shutter / 2))) moves = true;
    }
    const int poses = moves ? kPoses : 1;
    set(15, poses);
    for (int k = 0; k < poses; ++k) {
        const Eye e = moves ? eyeOf(o, t + shutter * ((k + 0.5) / kPoses - 0.5), fps) : Eye{v.eye, v.right, v.up, v.forward};
        const size_t c = size_t(kCameras + k * 12);
        put(c, e.eye); put(c + 3, e.right); put(c + 6, e.up); put(c + 9, e.forward);
    }
    double largest = 1e-4;
    for (size_t n = 0; n < cast.size(); ++n) {
        const Actor &a = o.actor(cast[n]);
        const Mesh &m = *all[size_t(cast[n])];
        const auto &at = geo.places[size_t(cast[n])];
        const size_t k = size_t(kInstances) + n * kInstance;
        const double scale = std::max(1e-4, a.poseAt(t).scale), size = double(m.half.length()) * 2 * scale;
        largest = std::max(largest, size);
        putInt(p[k], int(at.mesh)); putInt(p[k + 1], int(at.mesh) + m.triBase); putInt(p[k + 2], m.fixed ? int(at.fixed) : -1);
        set(k + 4, m.zUp ? 2 : 1); set(k + 5, size); set(k + 6, scale);
        const QMatrix4x4 still = a.matrixAt(t);
        for (int j = 0; j < poses; ++j) putPose(p, int(n), j, moves && a.animated() ? a.matrixAt(t + shutter * ((j + 0.5) / kPoses - 0.5)) : still);
    }
    set(34, largest);

    // Materials, then the material of each surface, then the textures.
    set(32, double(p.size()));
    putMaterial(p, Material());
    int count = 1;
    std::vector<std::vector<int>> used;
    for (int i : cast) {
        const Mesh &m = *all[size_t(i)];
        std::vector<int> of(m.surfaces.size(), 0);
        QHash<QRgb, int> known;
        QHash<int, int> looks;
        for (size_t s = 0; s < of.size(); ++s) { // materials and colours found in the file
            if (const int look = m.surfaces[s].look; look >= 0) {
                int &k = looks[look];
                if (!k) { k = count++; putMaterial(p, m.fixed->looks[size_t(look)].base, &m.fixed->looks[size_t(look)]); }
                of[s] = k; continue;
            }
            const QColor &c = m.surfaces[s].colour;
            if (!c.isValid()) continue;
            int &k = known[c.rgb()];
            if (!k) { k = count++; Material x; x.colour = c; putMaterial(p, x); }
            of[s] = k;
        }
        for (auto &x : o.actor(i).paints) {
            if (x.scope == Scope::Object) std::fill(of.begin(), of.end(), count);
            else if (x.scope == Scope::Surface) { if (size_t(x.target) >= of.size()) continue; of[size_t(x.target)] = count; }
            else for (size_t s = 0; s < of.size(); ++s) if (m.surfaces[s].part == x.target) of[s] = count;
            putMaterial(p, x.material); ++count;
        }
        used.push_back(std::move(of));
    }
    for (size_t n = 0; n < cast.size(); ++n) {
        const size_t k = size_t(kInstances) + n * kInstance;
        set(k + 3, double(p.size()));
        p.insert(p.end(), used[n].begin(), used[n].end());
        set(k + 7, double(p.size()));
        const Mesh &m = *all[size_t(cast[n])];
        if (m.fixed) for (auto &x : m.fixed->textures) {
            float e[4] = {0, float(x.w), float(x.h), float(x.levels)};
            putInt(e[0], int(geo.places[size_t(cast[n])].fixed + x.offset));
            p.insert(p.end(), e, e + 4);
        }
    }
    return p;
}

// ---------------------------------------------------------------- graphics card

struct Renderer3D::Gpu3D {
    std::shared_ptr<Gpu> g;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkDescriptorPool descPool = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    Buf params, out, read, staging;
    struct Loaded { std::vector<std::weak_ptr<const void>> owners; Geometry shape; Buf data; uint64_t used = 0; };
    std::vector<Loaded> scenes;
    uint64_t tick = 0;
    int rows = 32;
    bool broken = false;

    ~Gpu3D()
    {
        for (Buf *b : {&params, &out, &read, &staging}) b->free();
        for (auto &m : scenes) m.data.free();
        if (fence) g->vkDestroyFence(g->dev, fence, nullptr);
        if (descPool) g->vkDestroyDescriptorPool(g->dev, descPool, nullptr);
        if (pool) g->vkDestroyCommandPool(g->dev, pool, nullptr);
    }

    static std::unique_ptr<Gpu3D> create()
    {
        auto r = std::make_unique<Gpu3D>();
        r->g = sharedGpu();
        if (!r->g) return {};
        Gpu &g = *r->g;
        {
            std::lock_guard l(g.traceMutex);
            if (!g.trace) g.trace = g.makePipeline({kTraceSpv, sizeof kTraceSpv});
            if (!g.trace) return {};
        }
        VkCommandPoolCreateInfo pc{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, 0, g.family};
        if (g.vkCreateCommandPool(g.dev, &pc, nullptr, &r->pool) != VK_SUCCESS) return {};
        VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, r->pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
        VkFenceCreateInfo fc{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4};
        VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 1, 1, &ps};
        if (g.vkAllocateCommandBuffers(g.dev, &ca, &r->cmd) != VK_SUCCESS || g.vkCreateFence(g.dev, &fc, nullptr, &r->fence) != VK_SUCCESS
            || g.vkCreateDescriptorPool(g.dev, &dp, nullptr, &r->descPool) != VK_SUCCESS) return {};
        return r;
    }

    bool begin()
    {
        g->vkResetCommandPool(g->dev, pool, 0);
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr};
        return g->vkBeginCommandBuffer(cmd, &bi) == VK_SUCCESS;
    }
    bool submit()
    {
        if (g->vkEndCommandBuffer(cmd) != VK_SUCCESS) return false;
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1; si.pCommandBuffers = &cmd;
        VkResult r;
        { std::lock_guard lock(g->queueMutex); r = g->vkQueueSubmit(g->queue, 1, &si, fence); }
        if (r != VK_SUCCESS || g->vkWaitForFences(g->dev, 1, &fence, VK_TRUE, 20'000'000'000ull) != VK_SUCCESS) {
            broken = true;
            g->vkDeviceWaitIdle(g->dev);
            qWarning("Vulkan failed on a 3D object, continuing on the CPU");
            return false;
        }
        g->vkResetFences(g->dev, 1, &fence);
        return true;
    }

    const Buf *upload(const Geometry &geo)
    {
        // A scene of the same shape is there already: only what changed is sent again.
        Loaded *best = nullptr;
        size_t alike = 0;
        for (auto &s : scenes) {
            if (!s.shape.sameShape(geo)) continue;
            size_t n = 1;
            for (size_t i = 0; i < geo.blocks.size(); ++i) n += s.owners[i].lock() == geo.blocks[i].owner ? geo.blocks[i].size + 1 : 0;
            if (n > alike) { alike = n; best = &s; }
        }
        const VkDeviceSize total = geo.size * sizeof(float);
        if (total > g->props.limits.maxStorageBufferRange) return nullptr;
        // Sharing nothing: a scene of its own, as two clips may be on screen in turn.
        if (best && alike == 1 && geo.blocks.size() == 1 && scenes.size() < 6) best = nullptr;
        if (!best) {
            std::erase_if(scenes, [](Loaded &s) { if (std::any_of(s.owners.begin(), s.owners.end(), [](auto &o) { return !o.expired(); })) return false; s.data.free(); return true; });
            if (scenes.size() >= 6) {
                auto old = std::min_element(scenes.begin(), scenes.end(), [](auto &a, auto &b) { return a.used < b.used; });
                old->data.free(); scenes.erase(old);
            }
            Loaded s;
            s.owners.resize(geo.blocks.size());
            if (!s.data.ensure(g.get(), total, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0}, false)) return nullptr;
            scenes.push_back(std::move(s));
            best = &scenes.back();
        }
        best->used = ++tick;
        size_t bytes = 0;
        std::vector<VkBufferCopy> copies;
        std::vector<const Geometry::Block *> sent;
        for (size_t i = 0; i < geo.blocks.size(); ++i) {
            const auto &b = geo.blocks[i];
            if (!b.size || best->owners[i].lock() == b.owner) continue;
            copies.push_back({bytes, b.at * 4, b.size * 4}); sent.push_back(&b); bytes += b.size * 4;
        }
        best->shape = geo;
        for (auto &b : best->shape.blocks) b.owner.reset(); // the graphics card must not keep a file in memory
        if (copies.empty()) return &best->data;
        for (auto &o : best->owners) if (o.expired()) o.reset();
        const bool ok = staging.ensure(g.get(), bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, {VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT}, true) && begin();
        if (ok) {
            for (size_t i = 0; i < sent.size(); ++i) std::memcpy(static_cast<char *>(staging.map) + copies[i].srcOffset, sent[i]->data, sent[i]->size * 4);
            g->vkCmdCopyBuffer(cmd, staging.b, best->data.b, uint32_t(copies.size()), copies.data());
        }
        const bool done = ok && submit();
        if (bytes > (32u << 20)) staging.free();
        if (!done) { best->data.free(); scenes.erase(scenes.begin() + (best - scenes.data())); return nullptr; }
        for (size_t i = 0; i < geo.blocks.size(); ++i) best->owners[i] = geo.blocks[i].owner;
        return &best->data;
    }

    void barrier(VkPipelineStageFlags a, VkAccessFlags aa, VkPipelineStageFlags b, VkAccessFlags ba)
    {
        VkMemoryBarrier m{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, aa, ba};
        g->vkCmdPipelineBarrier(cmd, a, b, 0, 1, &m, 0, nullptr, 0, nullptr);
    }

    QImage render(const std::vector<float> &v, const Geometry &scene, QSize size, const std::atomic<bool> *cancel)
    {
        const VkDeviceSize bytes = VkDeviceSize(size.width()) * size.height() * 4, pn = v.size() * sizeof(float);
        const auto limit = g->props.limits.maxStorageBufferRange;
        if (broken || bytes > limit || pn > limit) return {};
        constexpr VkMemoryPropertyFlags hv = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, hc = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, cached = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
        const Buf *geo = upload(scene);
        if (!geo || !params.ensure(g.get(), pn, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, {hv | hc | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, hv | hc}, true)
            || !out.ensure(g.get(), bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0}, false)
            || !read.ensure(g.get(), bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, {hv | hc | cached, hv | cached, hv | hc}, true)) return {};
        std::memcpy(params.map, v.data(), pn);
        g->vkResetDescriptorPool(g->dev, descPool, 0);
        VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, descPool, 1, &g->setLayout};
        VkDescriptorSet set;
        if (g->vkAllocateDescriptorSets(g->dev, &da, &set) != VK_SUCCESS) return {};
        VkDescriptorBufferInfo bis[4];
        const Buf *bufs[4] = {geo, &out, &params, &params};
        for (int i = 0; i < 4; ++i) bis[i] = {bufs[i]->b, 0, std::min<VkDeviceSize>(bufs[i]->size, limit)};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 0, 0, 4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, bis, nullptr};
        g->vkUpdateDescriptorSets(g->dev, 1, &w, 0, nullptr);
        // By strips of about 40 ms: Windows resets a card that stays busy for two
        // seconds, and the desktop needs its share.
        for (int y = 0; y < size.height();) {
            if (cancel && *cancel) return {};
            const int n = std::min(rows, size.height() - y), last = y + n >= size.height();
            const auto start = std::chrono::steady_clock::now();
            if (!begin()) return {};
            g->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g->trace);
            g->vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g->layout, 0, 1, &set, 0, nullptr);
            const int32_t push[4] = {size.width(), size.height(), y, n};
            g->vkCmdPushConstants(cmd, g->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof push, push);
            g->vkCmdDispatch(cmd, uint32_t(size.width() + 7) / 8, uint32_t(n + 7) / 8, 1);
            if (last) {
                barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
                VkBufferCopy cp{0, 0, bytes};
                g->vkCmdCopyBuffer(cmd, out.b, read.b, 1, &cp);
                barrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
            }
            if (!submit()) return {};
            y += n;
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            rows = std::clamp(int(rows * std::clamp(40 / std::max(ms, 0.1), 0.25, 2.0)) & ~7, 8, 8192);
        }
        if (!read.coherent) {
            VkMappedMemoryRange mr{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, read.m, 0, VK_WHOLE_SIZE};
            g->vkInvalidateMappedMemoryRanges(g->dev, 1, &mr);
        }
        QImage im(size, QImage::Format_RGBA8888_Premultiplied);
        if (!im.isNull()) std::memcpy(im.bits(), read.map, bytes);
        return im;
    }
};

// ---------------------------------------------------------------- renderer

Renderer3D::Renderer3D(bool gpu)
{
    if (gpu) m_gpu = Gpu3D::create();
    m_pool.setMaxThreadCount(std::max(1, int(std::thread::hardware_concurrency())));
}

Renderer3D::~Renderer3D() { m_pool.waitForDone(); }

QImage Renderer3D::cpu(const std::vector<float> &v, const Geometry &geo, QSize size, const std::atomic<bool> *cancel)
{
    QImage im(size, QImage::Format_RGBA8888_Premultiplied);
    if (im.isNull()) return im;
    const float *all = geo.blocks.size() == 1 ? static_cast<const float *>(geo.blocks[0].data) : nullptr;
    if (!all) { // several blocks: put together, only those that changed are copied again
        const bool same = m_flat && m_flat->sameShape(geo) && m_flatData.size() == geo.size;
        if (!same) m_flatData.assign(geo.size, 0.f);
        for (size_t i = 0; i < geo.blocks.size(); ++i) if (const auto &b = geo.blocks[i]; b.size && (!same || m_flat->blocks[i].owner != b.owner)) std::memcpy(&m_flatData[b.at], b.data, b.size * 4);
        m_flat = std::make_unique<Geometry>(geo);
        all = m_flatData.data();
    }
    uint8_t *bits = im.bits();
    const auto stride = im.bytesPerLine();
    std::atomic<int> next{0};
    for (int k = 0; k < m_pool.maxThreadCount(); ++k)
        m_pool.start([&] {
            for (int y; (y = next.fetch_add(4)) < size.height() && !(cancel && *cancel);)
                fx::traceRows(all, v.data(), size.width(), y, std::min(y + 4, size.height()), bits, stride);
        });
    m_pool.waitForDone();
    return cancel && *cancel ? QImage() : im;
}

QImage Renderer3D::render(const Project &p, const Clip &c, const Meshes &all, int64_t frame, QSize out, Quality q, const std::atomic<bool> *cancel)
{
    if (!c.object || out.isEmpty()) return {};
    const Geometry geo = Geometry::of(all);
    if (!geo.size || geo.size > size_t(INT_MAX)) return {};
    const View3D v = View3D::make(p, c, out, double(frame));
    const auto params = sceneParams(*c.object, v, all, geo, q, double(c.in + frame - c.start), p.fps.value(), 0.5);
    if (m_gpu) {
        const QImage im = m_gpu->render(params, geo, out, cancel);
        if (!im.isNull() || (cancel && *cancel)) return im;
    }
    return cpu(params, geo, out, cancel);
}

static QImage still(const Object3D &o, const std::shared_ptr<const Mesh> &mesh, QSize s, Quality q)
{
    Project p;
    p.width = s.width(); p.height = s.height();
    Clip c;
    c.length = 1; c.object.set(o);
    return Renderer3D(false).render(p, c, Meshes{mesh}, 0, s, q);
}

QImage materialBall(const Material &m, int side)
{
    Object3D o;
    o.zUp = false; o.shadow = false; o.motionBlur = false; o.pose.scale = 0.92;
    o.paint(Scope::Object, 0, m);
    return still(o, ballMesh(), {side, side}, Quality::Preview);
}

QImage modelPicture(const QString &path, QSize s)
{
    const auto mesh = loadMesh(path);
    if (!mesh) return {};
    Object3D o;
    o.zUp = mesh->zUp; o.pose.ry = -35; o.pose.scale = 0.85; o.camera.tilt = 20; o.shadow = false;
    return still(o, mesh, s, Quality::Draft);
}

} // namespace omc
