// SPDX-License-Identifier: GPL-3.0-or-later
// Compute-shader compositor. Vulkan is loaded at run time, so the program still
// starts (and falls back to the CPU) on machines without a Vulkan driver.
#define VK_NO_PROTOTYPES
#include "Compositor.h"
#include "compose_spv.h"
#include "transition_spv.h"
#include <QLibrary>
#include <QLoggingCategory>
#include <algorithm>
#include <cstring>
#include <mutex>
#include <vulkan/vulkan.h>

namespace omc {
namespace {

#define VK_INSTANCE_FUNCS(X) X(vkDestroyInstance) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties) \
    X(vkGetPhysicalDeviceQueueFamilyProperties) X(vkGetPhysicalDeviceMemoryProperties) X(vkCreateDevice) X(vkGetDeviceProcAddr)
#define VK_DEVICE_FUNCS(X) X(vkDestroyDevice) X(vkGetDeviceQueue) X(vkCreateBuffer) X(vkDestroyBuffer) X(vkGetBufferMemoryRequirements) \
    X(vkAllocateMemory) X(vkFreeMemory) X(vkBindBufferMemory) X(vkMapMemory) X(vkInvalidateMappedMemoryRanges) \
    X(vkCreateShaderModule) X(vkDestroyShaderModule) X(vkCreateDescriptorSetLayout) X(vkDestroyDescriptorSetLayout) \
    X(vkCreatePipelineLayout) X(vkDestroyPipelineLayout) X(vkCreateComputePipelines) X(vkDestroyPipeline) \
    X(vkCreateDescriptorPool) X(vkDestroyDescriptorPool) X(vkResetDescriptorPool) X(vkAllocateDescriptorSets) X(vkUpdateDescriptorSets) \
    X(vkCreateCommandPool) X(vkDestroyCommandPool) X(vkResetCommandPool) X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) \
    X(vkCmdBindPipeline) X(vkCmdBindDescriptorSets) X(vkCmdPushConstants) X(vkCmdDispatch) X(vkCmdCopyBuffer) X(vkCmdFillBuffer) X(vkCmdPipelineBarrier) \
    X(vkCreateFence) X(vkDestroyFence) X(vkResetFences) X(vkWaitForFences) X(vkQueueSubmit) X(vkDeviceWaitIdle)

// One device for the whole process, shared by every compositor instance.
struct Gpu {
#define X(f) PFN_##f f = nullptr;
    VK_INSTANCE_FUNCS(X) VK_DEVICE_FUNCS(X)
#undef X
    QLibrary lib;
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice phys = VK_NULL_HANDLE;
    VkDevice dev = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    std::mutex queueMutex;
    uint32_t family = 0;
    VkPhysicalDeviceProperties props{};
    VkPhysicalDeviceMemoryProperties mem{};
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE, transition = VK_NULL_HANDLE;
    bool ok = false;

    Gpu() { ok = init(); }

    ~Gpu()
    {
        if (dev) {
            vkDeviceWaitIdle(dev);
            for (VkPipeline p : {pipeline, transition}) if (p) vkDestroyPipeline(dev, p, nullptr);
            if (layout) vkDestroyPipelineLayout(dev, layout, nullptr);
            if (setLayout) vkDestroyDescriptorSetLayout(dev, setLayout, nullptr);
            vkDestroyDevice(dev, nullptr);
        }
        if (instance) vkDestroyInstance(instance, nullptr);
    }

    bool init()
    {
#ifdef Q_OS_WIN
        lib.setFileName("vulkan-1");
#else
        lib.setFileNameAndVersion("vulkan", 1);
#endif
        if (!lib.load()) return false;
        auto gipa = PFN_vkGetInstanceProcAddr(lib.resolve("vkGetInstanceProcAddr"));
        if (!gipa) return false;
        auto create = PFN_vkCreateInstance(gipa(nullptr, "vkCreateInstance"));
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO, nullptr, "Open-Movie-Cut", 1, "Open-Movie-Cut", 1, VK_API_VERSION_1_0};
        VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ici.pApplicationInfo = &app;
        if (!create || create(&ici, nullptr, &instance) != VK_SUCCESS) return false;
#define X(f) if (!(f = PFN_##f(gipa(instance, #f)))) return false;
        VK_INSTANCE_FUNCS(X)
#undef X
        uint32_t n = 0;
        vkEnumeratePhysicalDevices(instance, &n, nullptr);
        std::vector<VkPhysicalDevice> devs(n);
        vkEnumeratePhysicalDevices(instance, &n, devs.data());
        int best = -1;
        for (auto d : devs) {
            VkPhysicalDeviceProperties p;
            vkGetPhysicalDeviceProperties(d, &p);
            const int score = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 3
                : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2 : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU ? 1 : 0;
            // Software drivers are slower than the CPU path; only used for tests.
            if (score <= best || (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU && !qEnvironmentVariableIsSet("OMC_VULKAN_SOFTWARE"))) continue;
            uint32_t q = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(d, &q, nullptr);
            std::vector<VkQueueFamilyProperties> fam(q);
            vkGetPhysicalDeviceQueueFamilyProperties(d, &q, fam.data());
            int pick = -1;
            for (uint32_t i = 0; i < q; ++i)
                if (fam[i].queueFlags & VK_QUEUE_COMPUTE_BIT) {
                    if (pick < 0) pick = int(i);
                    if (!(fam[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) { pick = int(i); break; } // async compute
                }
            if (pick < 0) continue;
            best = score; phys = d; props = p; family = uint32_t(pick);
        }
        if (!phys) return false;
        vkGetPhysicalDeviceMemoryProperties(phys, &mem);
        const float prio = 1;
        VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        qci.queueFamilyIndex = family; qci.queueCount = 1; qci.pQueuePriorities = &prio;
        VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        dci.queueCreateInfoCount = 1; dci.pQueueCreateInfos = &qci;
        if (vkCreateDevice(phys, &dci, nullptr, &dev) != VK_SUCCESS) return false;
#define X(f) if (!(f = PFN_##f(vkGetDeviceProcAddr(dev, #f)))) return false;
        VK_DEVICE_FUNCS(X)
#undef X
        vkGetDeviceQueue(dev, family, 0, &queue);

        VkDescriptorSetLayoutBinding b[4]{};
        for (uint32_t i = 0; i < 4; ++i) b[i] = {i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo sl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        sl.bindingCount = 4; sl.pBindings = b;
        if (vkCreateDescriptorSetLayout(dev, &sl, nullptr, &setLayout) != VK_SUCCESS) return false;
        VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, 52};
        VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pl.setLayoutCount = 1; pl.pSetLayouts = &setLayout; pl.pushConstantRangeCount = 1; pl.pPushConstantRanges = &pr;
        if (vkCreatePipelineLayout(dev, &pl, nullptr, &layout) != VK_SUCCESS) return false;
        pipeline = makePipeline(kComposeSpv, sizeof kComposeSpv);
        transition = makePipeline(kTransitionSpv, sizeof kTransitionSpv);
        return pipeline && transition;
    }

    VkPipeline makePipeline(const uint32_t *code, size_t size)
    {
        VkShaderModuleCreateInfo sm{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        sm.codeSize = size; sm.pCode = code;
        VkShaderModule mod;
        if (vkCreateShaderModule(dev, &sm, nullptr, &mod) != VK_SUCCESS) return VK_NULL_HANDLE;
        VkComputePipelineCreateInfo cp{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        cp.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, mod, "main", nullptr};
        cp.layout = layout;
        VkPipeline p = VK_NULL_HANDLE;
        if (vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cp, nullptr, &p) != VK_SUCCESS) p = VK_NULL_HANDLE;
        vkDestroyShaderModule(dev, mod, nullptr);
        return p;
    }

    int memoryType(uint32_t bits, VkMemoryPropertyFlags f) const
    {
        for (uint32_t i = 0; i < mem.memoryTypeCount; ++i)
            if ((bits >> i & 1) && (mem.memoryTypes[i].propertyFlags & f) == f) return int(i);
        return -1;
    }
};

std::shared_ptr<Gpu> sharedGpu()
{
    static std::mutex m;
    static std::weak_ptr<Gpu> weak;
    static bool failed = false;
    std::lock_guard l(m);
    if (auto g = weak.lock()) return g;
    if (failed) return {};
    auto g = std::make_shared<Gpu>();
    if (!g->ok) { failed = true; return {}; }
    weak = g;
    return g;
}

struct Buf {
    Gpu *g = nullptr;
    VkBuffer b = VK_NULL_HANDLE; VkDeviceMemory m = VK_NULL_HANDLE; VkDeviceSize size = 0; void *map = nullptr; bool coherent = true;
    void free()
    {
        if (b) g->vkDestroyBuffer(g->dev, b, nullptr);
        if (m) g->vkFreeMemory(g->dev, m, nullptr);
        b = VK_NULL_HANDLE; m = VK_NULL_HANDLE; size = 0; map = nullptr;
    }
    // Grows only: buffers are reused from one frame to the next.
    bool ensure(Gpu *gpu, VkDeviceSize n, VkBufferUsageFlags usage, std::initializer_list<VkMemoryPropertyFlags> prefs, bool host)
    {
        g = gpu;
        if (size >= n) return true;
        free();
        VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        ci.size = n; ci.usage = usage;
        if (g->vkCreateBuffer(g->dev, &ci, nullptr, &b) != VK_SUCCESS) return false;
        VkMemoryRequirements rq;
        g->vkGetBufferMemoryRequirements(g->dev, b, &rq);
        for (auto f : prefs) {
            const int t = g->memoryType(rq.memoryTypeBits, f);
            if (t < 0) continue;
            VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, rq.size, uint32_t(t)};
            if (g->vkAllocateMemory(g->dev, &ai, nullptr, &m) != VK_SUCCESS) { m = VK_NULL_HANDLE; continue; }
            if (g->vkBindBufferMemory(g->dev, b, m, 0) != VK_SUCCESS || (host && g->vkMapMemory(g->dev, m, 0, VK_WHOLE_SIZE, 0, &map) != VK_SUCCESS)) break;
            coherent = g->mem.memoryTypes[t].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
            size = n;
            return true;
        }
        free();
        return false;
    }
};

struct Push { float m[4]; float t[2]; int32_t src[2]; int32_t dst[2]; float opacity; int32_t base, lutBase; };
static_assert(sizeof(Push) == 52);
struct PushTransition { int32_t size[2]; float dir[2]; int32_t type; float p; };

class VulkanCompositor : public Compositor {
public:
    explicit VulkanCompositor(std::shared_ptr<Gpu> g) : g(std::move(g)) {}

    ~VulkanCompositor() override
    {
        for (Buf *b : {&m_staging, &m_out, &m_read, &m_sideA, &m_sideB, &m_params, &m_lut}) b->free();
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

    QImage compose(QSize size, const std::vector<Item> &items) override
    {
        if (!m_broken) {
            QImage r = run(size, items);
            if (!r.isNull()) return r;
        }
        if (!m_cpu) m_cpu = createCpu(); // device lost, out of memory, picture too large...
        return m_cpu->compose(size, items);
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

    QImage run(QSize size, const std::vector<Item> &items)
    {
        const VkDeviceSize outBytes = VkDeviceSize(size.width()) * size.height() * 4, limit = g->props.limits.maxStorageBufferRange;
        // Flat list of pictures to upload, with their parameters and tables.
        std::vector<const Layer *> layers;
        bool sides = false;
        for (auto &i : items) { layers.push_back(&i.a); if (i.transition >= 0) { layers.push_back(&i.b); sides = true; } }
        VkDeviceSize upload = 0;
        std::vector<float> params, luts;
        std::vector<int32_t> base(layers.size(), -1), lutBase(layers.size(), 0);
        std::vector<std::pair<const Lut *, int32_t>> known;
        for (size_t i = 0; i < layers.size(); ++i) {
            const VkDeviceSize n = VkDeviceSize(layers[i]->image.width()) * layers[i]->image.height() * 4;
            if (n > limit) return {};
            upload += n;
            if (layers[i]->params.empty()) continue;
            base[i] = int32_t(params.size());
            params.insert(params.end(), layers[i]->params.begin(), layers[i]->params.end());
            if (const Lut *l = layers[i]->lut.get()) {
                auto it = std::find_if(known.begin(), known.end(), [l](auto &k) { return k.first == l; });
                if (it == known.end()) { known.push_back({l, int32_t(luts.size())}); it = known.end() - 1; luts.insert(luts.end(), l->begin(), l->end()); }
                lutBase[i] = it->second;
            }
        }
        if (layers.size() + items.size() > kMaxLayers || outBytes > limit) return {};
        constexpr VkMemoryPropertyFlags hv = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, hc = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            cached = VK_MEMORY_PROPERTY_HOST_CACHED_BIT, local = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        constexpr VkBufferUsageFlags store = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        if (m_layers.size() < layers.size()) m_layers.resize(layers.size());
        if (!m_out.ensure(g.get(), outBytes, store | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, {local, 0}, false)
            || !m_read.ensure(g.get(), outBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, {hv | hc | cached, hv | cached, hv | hc}, true)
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
            const size_t row = size_t(im.width()) * 4;
            const VkDeviceSize n = row * size_t(im.height());
            if (!m_layers[i].ensure(g.get(), n, store, {local, 0}, false)) return {};
            auto *dst = static_cast<uchar *>(m_staging.map) + off;
            if (size_t(im.bytesPerLine()) == row) std::memcpy(dst, im.constBits(), n);
            else for (int y = 0; y < im.height(); ++y) std::memcpy(dst + size_t(y) * row, im.constScanLine(y), row);
            VkBufferCopy cp{off, 0, n};
            g->vkCmdCopyBuffer(m_cmd, m_staging.b, m_layers[i].b, 1, &cp);
            off += n;
        }
        g->vkCmdFillBuffer(m_cmd, m_out.b, 0, outBytes, 0xff000000u); // opaque black
        constexpr VkAccessFlags rw = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        barrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, rw);

        size_t n = 0;
        auto draw = [&](Buf &target) { // draws the next picture of the list
            const size_t i = n++;
            const Layer &l = *layers[i];
            bool inv = false;
            const QTransform t = l.toOutput.inverted(&inv);
            if (!inv || l.image.isNull()) return true;
            if (!bind(g->pipeline, m_layers[i], target, m_params, m_lut)) return false;
            const Push pc{{float(t.m11()), float(t.m21()), float(t.m12()), float(t.m22())}, {float(t.dx()), float(t.dy())},
                          {l.image.width(), l.image.height()}, {size.width(), size.height()}, l.opacity, base[i], lutBase[i]};
            dispatch(size, &pc, sizeof pc);
            return true;
        };
        for (auto &item : items) {
            if (item.transition < 0) { if (!draw(m_out)) return {}; continue; }
            g->vkCmdFillBuffer(m_cmd, m_sideA.b, 0, outBytes, 0);
            g->vkCmdFillBuffer(m_cmd, m_sideB.b, 0, outBytes, 0);
            barrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, rw);
            if (!draw(m_sideA) || !draw(m_sideB) || !bind(g->transition, m_sideA, m_out, m_sideB, m_lut)) return {};
            const PushTransition pt{{size.width(), size.height()}, {item.dx, item.dy}, item.transition, item.progress};
            dispatch(size, &pt, sizeof pt);
        }
        barrier(VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        VkBufferCopy cp{0, 0, outBytes};
        g->vkCmdCopyBuffer(m_cmd, m_out.b, m_read.b, 1, &cp);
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
        QImage out(size, QImage::Format_RGBA8888_Premultiplied);
        if (!out.isNull()) std::memcpy(out.bits(), m_read.map, outBytes);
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
    Buf m_staging, m_out, m_read, m_sideA, m_sideB, m_params, m_lut;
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
