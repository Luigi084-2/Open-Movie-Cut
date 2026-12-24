// SPDX-License-Identifier: GPL-3.0-or-later
// Compute-shader compositor.
#include "Compositor.h"
#include "Gpu.h"
#include "compose_spv.h"
#include "transition_spv.h"
#include <QLoggingCategory>
#include <algorithm>
#include <cstring>
#include <mutex>

namespace omc {

const Shader kComposeShader{kComposeSpv, sizeof kComposeSpv}, kTransitionShader{kTransitionSpv, sizeof kTransitionSpv};

namespace {

struct Push { float m[4]; float t[2]; int32_t src[2]; int32_t dst[2]; float opacity; int32_t base, lutBase, inBase, deep; };
static_assert(sizeof(Push) == 60);
struct PushTransition { int32_t size[2]; float dir[2]; int32_t type; float p; int32_t deep; };

class VulkanCompositor : public Compositor {
public:
    explicit VulkanCompositor(std::shared_ptr<Gpu> g) : g(std::move(g)) {}

    ~VulkanCompositor() override
    {
        for (Buf *b : {&m_staging, &m_out, &m_read, &m_sideA, &m_sideB, &m_params, &m_lut, &m_view}) b->free();
        for (auto &b : m_layers) b.free();
        if (m_fence) g->vkDestroyFence(g->dev, m_fence, nullptr);
        if (m_descPool) g->vkDestroyDescriptorPool(g->dev, m_descPool, nullptr);
        if (m_pool) g->vkDestroyCommandPool(g->dev, m_pool, nullptr);
    }

    bool init()
    {
        VkCommandPoolCreateInfo pc{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, 0, g->family};
        if (g->vkCreateCommandPool(g->dev, &pc, nullptr, &m_pool) != VK_SUCCESS) return false;
        VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, m_pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
        VkFenceCreateInfo fc{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kMaxLayers * 4};
        VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, kMaxLayers, 1, &ps};
        return g->vkAllocateCommandBuffers(g->dev, &ca, &m_cmd) == VK_SUCCESS && g->vkCreateFence(g->dev, &fc, nullptr, &m_fence) == VK_SUCCESS
            && g->vkCreateDescriptorPool(g->dev, &dp, nullptr, &m_descPool) == VK_SUCCESS;
    }

    QString name() const override { return QStringLiteral("Vulkan (%1)").arg(QString::fromUtf8(g->props.deviceName)); }

    QImage compose(QSize size, const std::vector<Item> &items, const Finish &o) override
    {
        if (!m_broken) {
            QImage r = run(size, items, o);
            if (!r.isNull()) return r;
        }
        if (!m_cpu) m_cpu = createCpu(); // device lost, out of memory, picture too large...
        return m_cpu->compose(size, items, o);
    }

private:
    static constexpr uint32_t kMaxLayers = 96;

    // Copies data into a host-visible buffer read by the shaders.
    bool fill(Buf &b, const std::vector<float> &v)
    {
        const VkDeviceSize n = std::max<size_t>(v.size(), 4) * sizeof(float);
        if (!b.ensure(g.get(), n, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, {VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT}, true)) return false;
        if (!v.empty()) std::memcpy(b.map, v.data(), v.size() * sizeof(float));
        return true;
    }

    bool bind(VkPipeline p, const Buf &b0, const Buf &b1, const Buf &b2, const Buf &b3)
    {
        VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, m_descPool, 1, &g->setLayout};
        VkDescriptorSet set;
        if (g->vkAllocateDescriptorSets(g->dev, &da, &set) != VK_SUCCESS) return false;
        VkDescriptorBufferInfo bis[4];
        const Buf *bufs[4] = {&b0, &b1, &b2, &b3};
        for (int i = 0; i < 4; ++i) bis[i] = {bufs[i]->b, 0, std::min<VkDeviceSize>(bufs[i]->size, g->props.limits.maxStorageBufferRange)};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 0, 0, 4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, bis, nullptr};
        g->vkUpdateDescriptorSets(g->dev, 1, &w, 0, nullptr);
        g->vkCmdBindPipeline(m_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p);
        g->vkCmdBindDescriptorSets(m_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g->layout, 0, 1, &set, 0, nullptr);
        return true;
    }

    void dispatch(QSize size, const void *push, uint32_t bytes)
    {
        g->vkCmdPushConstants(m_cmd, g->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, bytes, push);
        g->vkCmdDispatch(m_cmd, uint32_t(size.width() + 7) / 8, uint32_t(size.height() + 7) / 8, 1);
        barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
    }

    QImage run(QSize size, const std::vector<Item> &items, const Finish &o)
    {
        const bool deep = o.deep || o.view; // while blending; the final conversion comes last
        const bool mix = mixes(items);
        const VkDeviceSize pixels = VkDeviceSize(size.width()) * size.height(), outBytes = pixels * (deep ? 8 : 4), lastBytes = pixels * (o.deep ? 8 : 4), limit = g->props.limits.maxStorageBufferRange;
        // Flat list of pictures to upload, with their parameters and tables.
        std::vector<const Layer *> layers;
        bool sides = false;
        for (auto &i : items) { layers.push_back(&i.a); if (i.transition >= 0) { layers.push_back(&i.b); sides = true; } }
        VkDeviceSize upload = 0;
        std::vector<float> params, luts;
        std::vector<int32_t> base(layers.size(), -1), lutBase(layers.size(), 0), inBase(layers.size(), 0);
        std::vector<std::pair<const Lut *, int32_t>> known;
        auto tableAt = [&](const Lut *l) -> int32_t { // each table is sent once
            if (!l) return 0;
            for (auto &k : known) if (k.first == l) return k.second;
            known.push_back({l, int32_t(luts.size())});
            luts.insert(luts.end(), l->begin(), l->end());
            return known.back().second;
        };
        for (size_t i = 0; i < layers.size(); ++i) {
            const VkDeviceSize n = VkDeviceSize(layers[i]->image.width()) * layers[i]->image.height() * (layers[i]->image.depth() / 8);
            if (n > limit) return {};
            upload += n;
            if (layers[i]->params.empty()) continue;
            base[i] = int32_t(params.size());
            params.insert(params.end(), layers[i]->params.begin(), layers[i]->params.end());
            for (size_t k = 0; k < 2; ++k) if (layers[i]->soft[k]) params[size_t(base[i]) + 478 + k * 3] = float(tableAt(&layers[i]->soft[k]->px));
            lutBase[i] = tableAt(layers[i]->lut.get()); inBase[i] = tableAt(layers[i]->input.get());
        }
        const int32_t viewParams = int32_t(params.size()), viewBase = tableAt(o.view.get());
        if (o.view) { params.resize(params.size() + kParams, 0.f); params[size_t(viewParams) + 64] = 1; }
        if (layers.size() + items.size() + 1 > kMaxLayers || outBytes > limit) return {};
        constexpr VkMemoryPropertyFlags hv = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, hc = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            cached = VK_MEMORY_PROPERTY_HOST_CACHED_BIT, local = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        constexpr VkBufferUsageFlags store = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        if (m_layers.size() < layers.size()) m_layers.resize(layers.size());
        if (!m_out.ensure(g.get(), outBytes, store, {local, 0}, false)
            || !m_read.ensure(g.get(), outBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, {hv | hc | cached, hv | cached, hv | hc}, true)
            || (o.view && !m_view.ensure(g.get(), lastBytes, store, {local, 0}, false))
            || (sides && (!m_sideA.ensure(g.get(), outBytes, store, {local, 0}, false) || !m_sideB.ensure(g.get(), outBytes, store, {local, 0}, false)))
            || !fill(m_params, params) || !fill(m_lut, luts)
            || (upload && !m_staging.ensure(g.get(), upload, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, {hv | hc}, true))) return {};

        g->vkResetCommandPool(g->dev, m_pool, 0);
        g->vkResetDescriptorPool(g->dev, m_descPool, 0);
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr};
        if (g->vkBeginCommandBuffer(m_cmd, &bi) != VK_SUCCESS) return {};
        VkDeviceSize off = 0;
        for (size_t i = 0; i < layers.size(); ++i) {
            const QImage &im = layers[i]->image;
            if (im.isNull()) continue;
            const size_t row = size_t(im.width()) * size_t(im.depth() / 8);
            const VkDeviceSize n = row * size_t(im.height());
            if (!m_layers[i].ensure(g.get(), n, store, {local, 0}, false)) return {};
            auto *dst = static_cast<uchar *>(m_staging.map) + off;
            if (size_t(im.bytesPerLine()) == row) std::memcpy(dst, im.constBits(), n);
            else for (int y = 0; y < im.height(); ++y) std::memcpy(dst + size_t(y) * row, im.constScanLine(y), row);
            VkBufferCopy cp{off, 0, n};
            g->vkCmdCopyBuffer(m_cmd, m_staging.b, m_layers[i].b, 1, &cp);
            off += n;
        }
        g->vkCmdFillBuffer(m_cmd, m_out.b, 0, outBytes, deep || mix ? 0u : 0xff000000u); // black; in 16 bits the alpha is kept for the formats that have one
        constexpr VkAccessFlags rw = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        barrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, rw);

        size_t n = 0;
        auto draw = [&](Buf &target, int blend) { // draws the next picture of the list
            const size_t i = n++;
            const Layer &l = *layers[i];
            bool inv = false;
            const QTransform t = l.toOutput.inverted(&inv);
            if (!inv || l.image.isNull()) return true;
            if (!bind(g->pipeline, m_layers[i], target, m_params, m_lut)) return false;
            const Push pc{{float(t.m11()), float(t.m21()), float(t.m12()), float(t.m22())}, {float(t.dx()), float(t.dy())},
                          {l.image.width(), l.image.height()}, {size.width(), size.height()}, l.opacity, base[i], lutBase[i], inBase[i], (l.image.depth() == 64 ? 1 : 0) | (deep ? 2 : 0) | blend << 8};
            dispatch(size, &pc, sizeof pc);
            return true;
        };
        for (auto &item : items) {
            if (item.transition < 0) { if (!draw(m_out, item.blend)) return {}; continue; }
            g->vkCmdFillBuffer(m_cmd, m_sideA.b, 0, outBytes, 0);
            g->vkCmdFillBuffer(m_cmd, m_sideB.b, 0, outBytes, 0);
            barrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, rw);
            if (!draw(m_sideA, 0) || !draw(m_sideB, 0) || !bind(g->transition, m_sideA, m_out, m_sideB, m_lut)) return {};
            const PushTransition pt{{size.width(), size.height()}, {item.dx, item.dy}, item.transition, item.progress, int32_t(deep) | item.blend << 8};
            dispatch(size, &pt, sizeof pt);
        }
        if (o.view) {
            if (!bind(g->pipeline, m_out, m_view, m_params, m_lut)) return {};
            const Push pc{{1, 0, 0, 1}, {0, 0}, {size.width(), size.height()}, {size.width(), size.height()}, 1, viewParams, 0, viewBase, 5 | (o.deep ? 2 : 0)};
            dispatch(size, &pc, sizeof pc);
        }
        barrier(VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        VkBufferCopy cp{0, 0, lastBytes};
        g->vkCmdCopyBuffer(m_cmd, o.view ? m_view.b : m_out.b, m_read.b, 1, &cp);
        barrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
        if (g->vkEndCommandBuffer(m_cmd) != VK_SUCCESS) return {};
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1; si.pCommandBuffers = &m_cmd;
        VkResult r;
        { std::lock_guard lock(g->queueMutex); r = g->vkQueueSubmit(g->queue, 1, &si, m_fence); }
        if (r != VK_SUCCESS || g->vkWaitForFences(g->dev, 1, &m_fence, VK_TRUE, 10'000'000'000ull) != VK_SUCCESS) {
            m_broken = true;
            g->vkDeviceWaitIdle(g->dev);
            qWarning("Vulkan failed, continuing on the CPU");
            return {};
        }
        g->vkResetFences(g->dev, 1, &m_fence);
        if (!m_read.coherent) {
            VkMappedMemoryRange mr{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, m_read.m, 0, VK_WHOLE_SIZE};
            g->vkInvalidateMappedMemoryRanges(g->dev, 1, &mr);
        }
        QImage out(size, o.deep ? QImage::Format_RGBA64_Premultiplied : QImage::Format_RGBA8888_Premultiplied);
        if (!out.isNull()) std::memcpy(out.bits(), m_read.map, lastBytes);
        if (mix && !deep && !out.isNull()) opaque(out);
        return out;
    }

    void barrier(VkPipelineStageFlags a, VkAccessFlags aa, VkPipelineStageFlags b, VkAccessFlags ba)
    {
        VkMemoryBarrier m{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, aa, ba};
        g->vkCmdPipelineBarrier(m_cmd, a, b, 0, 1, &m, 0, nullptr, 0, nullptr);
    }

    std::shared_ptr<Gpu> g;
    VkCommandPool m_pool = VK_NULL_HANDLE;
    VkCommandBuffer m_cmd = VK_NULL_HANDLE;
    VkDescriptorPool m_descPool = VK_NULL_HANDLE;
    VkFence m_fence = VK_NULL_HANDLE;
    Buf m_staging, m_out, m_read, m_sideA, m_sideB, m_params, m_lut, m_view;
    std::vector<Buf> m_layers;
    std::unique_ptr<Compositor> m_cpu;
    bool m_broken = false;
};

} // namespace

std::unique_ptr<Compositor> Compositor::createVulkan()
{
    auto g = sharedGpu();
    if (!g) return {};
    auto c = std::make_unique<VulkanCompositor>(g);
    if (!c->init()) return {};
    return c;
}

} // namespace omc
