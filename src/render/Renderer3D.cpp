// SPDX-License-Identifier: GPL-3.0-or-later
#include "Gpu.h"
#include "Renderer3D.h"
#include "Layout.h"
#include "Trace.h"
#include "trace_spv.h"
#include <QHash>
#include <QtMath>
#include <chrono>
#include <cmath>
#include <thread>

namespace omc {

static constexpr int kPoses = 8, kHeader = 48 + kPoses * 12;

// ---------------------------------------------------------------- view

static QVector3D direction(double azimuth, double height)
{
    const double a = qDegreesToRadians(azimuth), h = qDegreesToRadians(height);
    return {float(std::sin(a) * std::cos(h)), float(std::sin(h)), float(std::cos(a) * std::cos(h))};
}

View3D View3D::make(const Project &p, const Clip &c, QSize out, double frame)
{
    View3D v;
    const Object3D &o = *c.object;
    const double t = double(c.in) + frame - double(c.start);
    v.object = o.matrixAt(t);
    const float dist = float(0.5 / std::tan(qDegreesToRadians(o.fov) / 2));
    const QVector3D back = direction(0, o.tilt);
    v.right = {1, 0, 0};
    v.up = QVector3D::crossProduct(back, v.right).normalized();
    v.forward = back * -dist;
    v.eye = back * dist;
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
    return toFrame.map(QPointF(double(QVector3D::dotProduct(d, right) / z * dist), double(QVector3D::dotProduct(d, up) / z * dist)));
}

static void putPose(std::vector<float> &v, int k, const QMatrix4x4 &m)
{
    const QMatrix4x4 i = m.inverted();
    for (int r = 0; r < 3; ++r) for (int c = 0; c < 4; ++c) v[size_t(48 + k * 12 + r * 4 + c)] = i(r, c);
}

Touch touch(const View3D &v, const Mesh &m, const QPointF &px)
{
    std::vector<float> p(size_t(kHeader), 0.f);
    p[30] = float(m.triBase);
    putPose(p, 0, v.object);
    const QVector3D d = v.ray(px);
    const float o[3] = {v.eye.x(), v.eye.y(), v.eye.z()}, dir[3] = {d.x(), d.y(), d.z()};
    float t = 0;
    const int s = fx::traceRay(m.data.data(), p.data(), o, dir, t);
    if (s < 0) return {};
    return {s, m.surfaces[size_t(s)].part, v.eye + d * t};
}

// ---------------------------------------------------------------- parameters

static double linear(double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); }

static void putMaterial(std::vector<float> &v, const Material &m)
{
    float r, g, b;
    m.colour.getRgbF(&r, &g, &b);
    const float x[16] = {float(linear(r)), float(linear(g)), float(linear(b)), float(m.metal), float(std::clamp(m.rough, 0.02, 1.0)), float(m.coat),
        float(m.glass), float(m.glow), float(m.pattern), float(m.patternSize)};
    v.insert(v.end(), x, x + 16);
}

static std::vector<float> sceneParams(const Object3D &o, const View3D &v, const Mesh &mesh, Quality q, double t, double shutter)
{
    std::vector<float> p(size_t(kHeader), 0.f);
    auto set = [&](size_t i, double x) { p[i] = float(x); };
    auto put = [&](size_t i, const QVector3D &x) { p[i] = x.x(); p[i + 1] = x.y(); p[i + 2] = x.z(); };
    set(0, q == Quality::Draft ? 4 : q == Quality::Preview ? 24 : 48); set(1, q == Quality::Draft ? 4 : q == Quality::Preview ? 8 : 12);
    static const struct { double r, g, b; } lamp[] = {{1.9, 1.86, 1.78}, {2.7, 2.54, 2.25}, {2.9, 1.5, 0.7}, {0.75, 0.65, 1.2}, {0.8, 0.8, 0.8}};
    const auto &l = lamp[std::clamp(o.light, 0, 4)];
    set(2, o.light); set(3, o.lightPower);
    put(4, direction(o.lightAngle, o.lightHeight));
    set(7, 0.015 + 0.4 * o.softness);
    set(8, l.r * o.lightPower); set(9, l.g * o.lightPower); set(10, l.b * o.lightPower);
    set(11, (o.shadow && o.shadowPower > 0) || o.reflection > 0); set(12, o.ground); set(13, o.shadow ? o.shadowPower : 0); set(14, o.reflection);
    put(16, v.eye); put(19, v.right); put(22, v.up); put(25, v.forward);
    const double turn = qDegreesToRadians(o.lightAngle + 40);
    set(28, std::cos(turn)); set(29, std::sin(turn));
    set(30, mesh.triBase); set(33, mesh.zUp ? 2 : 1);
    const QTransform inv = v.toFrame.inverted();
    set(40, inv.m11()); set(41, inv.m21()); set(42, inv.dx()); set(43, inv.m12()); set(44, inv.m22()); set(45, inv.dy());
    // The object during the time the shutter stays open.
    int poses = 1;
    putPose(p, 0, v.object);
    if (o.motionBlur && o.animated() && shutter > 0) {
        QMatrix4x4 a = o.matrixAt(t - shutter / 2), b = o.matrixAt(t + shutter / 2);
        if (!qFuzzyCompare(a, b)) {
            poses = kPoses;
            for (int k = 0; k < kPoses; ++k) putPose(p, k, o.matrixAt(t + shutter * ((k + 0.5) / kPoses - 0.5)));
        }
    }
    set(15, poses);
    set(34, double(mesh.half.length()) * 2 * std::max(1e-4, o.poseAt(t).scale));

    // Materials, then the material of each surface.
    std::vector<int> of(mesh.surfaces.size(), 0);
    std::vector<Material> list(1);
    QHash<QRgb, int> known;
    for (size_t i = 0; i < of.size(); ++i) { // colours found in the file
        const QColor &c = mesh.surfaces[i].colour;
        if (!c.isValid()) continue;
        int &k = known[c.rgb()];
        if (!k) { k = int(list.size()); Material m; m.colour = c; list.push_back(m); }
        of[i] = k;
    }
    for (auto &x : o.paints) {
        const int k = int(list.size());
        if (x.scope == Scope::Object) std::fill(of.begin(), of.end(), k);
        else if (x.scope == Scope::Surface) { if (size_t(x.target) >= of.size()) continue; of[size_t(x.target)] = k; }
        else for (size_t i = 0; i < of.size(); ++i) if (mesh.surfaces[i].part == x.target) of[i] = k;
        list.push_back(x.material);
    }
    set(32, double(p.size()));
    for (auto &m : list) putMaterial(p, m);
    set(31, double(p.size()));
    p.insert(p.end(), of.begin(), of.end());
    return p;
}

// ---------------------------------------------------------------- graphics card

struct Renderer3D::Gpu3D {
    std::shared_ptr<Gpu> g;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkDescriptorPool descPool = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    Buf params, out, read;
    struct Loaded { std::weak_ptr<const Mesh> mesh; Buf data; uint64_t used = 0; };
    QHash<const Mesh *, Loaded> meshes;
    uint64_t tick = 0;
    int rows = 32;
    bool broken = false;

    ~Gpu3D()
    {
        for (Buf *b : {&params, &out, &read}) b->free();
        for (auto &m : meshes) m.data.free();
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

    const Buf *upload(const std::shared_ptr<const Mesh> &m)
    {
        for (auto it = meshes.begin(); it != meshes.end();) if (it->mesh.expired()) { it->data.free(); it = meshes.erase(it); } else ++it;
        if (auto it = meshes.find(m.get()); it != meshes.end()) { it->used = ++tick; return &it->data; }
        while (meshes.size() >= 8) {
            auto old = meshes.begin();
            for (auto it = meshes.begin(); it != meshes.end(); ++it) if (it->used < old->used) old = it;
            old->data.free(); meshes.erase(old);
        }
        const VkDeviceSize n = m->data.size() * sizeof(float);
        if (n > g->props.limits.maxStorageBufferRange) return nullptr;
        Buf staging, data;
        const bool ok = staging.ensure(g.get(), n, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, {VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT}, true)
            && data.ensure(g.get(), n, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0}, false) && begin();
        if (ok) {
            std::memcpy(staging.map, m->data.data(), n);
            VkBufferCopy cp{0, 0, n};
            g->vkCmdCopyBuffer(cmd, staging.b, data.b, 1, &cp);
        }
        const bool done = ok && submit();
        staging.free();
        if (!done) { data.free(); return nullptr; }
        return &meshes.insert(m.get(), {m, data, ++tick})->data;
    }

    void barrier(VkPipelineStageFlags a, VkAccessFlags aa, VkPipelineStageFlags b, VkAccessFlags ba)
    {
        VkMemoryBarrier m{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, aa, ba};
        g->vkCmdPipelineBarrier(cmd, a, b, 0, 1, &m, 0, nullptr, 0, nullptr);
    }

    QImage render(const std::vector<float> &v, const std::shared_ptr<const Mesh> &mesh, QSize size, const std::atomic<bool> *cancel)
    {
        const VkDeviceSize bytes = VkDeviceSize(size.width()) * size.height() * 4, pn = v.size() * sizeof(float);
        const auto limit = g->props.limits.maxStorageBufferRange;
        if (broken || bytes > limit || pn > limit) return {};
        constexpr VkMemoryPropertyFlags hv = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, hc = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, cached = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
        const Buf *geo = upload(mesh);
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

QImage Renderer3D::cpu(const std::vector<float> &v, const Mesh &mesh, QSize size, const std::atomic<bool> *cancel)
{
    QImage im(size, QImage::Format_RGBA8888_Premultiplied);
    if (im.isNull()) return im;
    uint8_t *bits = im.bits();
    const auto stride = im.bytesPerLine();
    std::atomic<int> next{0};
    for (int k = 0; k < m_pool.maxThreadCount(); ++k)
        m_pool.start([&] {
            for (int y; (y = next.fetch_add(4)) < size.height() && !(cancel && *cancel);)
                fx::traceRows(mesh.data.data(), v.data(), size.width(), y, std::min(y + 4, size.height()), bits, stride);
        });
    m_pool.waitForDone();
    return cancel && *cancel ? QImage() : im;
}

QImage Renderer3D::render(const Project &p, const Clip &c, const std::shared_ptr<const Mesh> &mesh, int64_t frame, QSize out, Quality q, const std::atomic<bool> *cancel)
{
    if (!mesh || !c.object || out.isEmpty()) return {};
    const View3D v = View3D::make(p, c, out, double(frame));
    const auto params = sceneParams(*c.object, v, *mesh, q, double(c.in + frame - c.start), 0.5);
    if (m_gpu) {
        const QImage im = m_gpu->render(params, mesh, out, cancel);
        if (!im.isNull() || (cancel && *cancel)) return im;
    }
    return cpu(params, *mesh, out, cancel);
}

static QImage still(const Object3D &o, const std::shared_ptr<const Mesh> &mesh, QSize s, Quality q)
{
    Project p;
    p.width = s.width(); p.height = s.height();
    Clip c;
    c.length = 1; c.object.set(o);
    return Renderer3D(false).render(p, c, mesh, 0, s, q);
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
    o.zUp = mesh->zUp; o.pose.ry = -35; o.pose.scale = 0.85; o.tilt = 20; o.shadow = false;
    return still(o, mesh, s, Quality::Draft);
}

} // namespace omc
