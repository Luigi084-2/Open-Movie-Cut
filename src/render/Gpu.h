// SPDX-License-Identifier: GPL-3.0-or-later
// Access to the graphics card, shared by the compositor and the 3D renderer.
// Vulkan is loaded at run time, so the program still starts (and falls back to
// the CPU) on machines without a Vulkan driver.
#pragma once
#define VK_NO_PROTOTYPES
#include "MoltenVk.h"
#include <QLibrary>
#include <QtGlobal>
#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>
#include <vulkan/vulkan.h>

namespace omc {

// Defined in VulkanCompositor.cpp.
struct Shader { const uint32_t *code; size_t size; };
extern const Shader kComposeShader, kTransitionShader;

#define VK_INSTANCE_FUNCS(X) X(vkDestroyInstance) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties) \
    X(vkGetPhysicalDeviceQueueFamilyProperties) X(vkGetPhysicalDeviceMemoryProperties) X(vkEnumerateDeviceExtensionProperties) X(vkCreateDevice) X(vkGetDeviceProcAddr)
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
    VkPipeline pipeline = VK_NULL_HANDLE, transition = VK_NULL_HANDLE, trace = VK_NULL_HANDLE; // trace: made by the 3D renderer when needed
    std::mutex traceMutex;
    bool ok = false;

    Gpu() { ok = init(); }

    ~Gpu()
    {
        if (dev) {
            vkDeviceWaitIdle(dev);
            for (VkPipeline p : {pipeline, transition, trace}) if (p) vkDestroyPipeline(dev, p, nullptr);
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
#elif defined(Q_OS_MACOS)
        lib.setFileName(moltenVk());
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
        // Drivers that lack a few things, such as MoltenVK, want to hear that it is known.
        static const char *const subset = "VK_KHR_portability_subset";
        vkEnumerateDeviceExtensionProperties(phys, nullptr, &n, nullptr);
        std::vector<VkExtensionProperties> ext(n);
        vkEnumerateDeviceExtensionProperties(phys, nullptr, &n, ext.data());
        for (auto &x : ext) if (!std::strcmp(x.extensionName, subset)) { dci.enabledExtensionCount = 1; dci.ppEnabledExtensionNames = &subset; }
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
        VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, 64};
        VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pl.setLayoutCount = 1; pl.pSetLayouts = &setLayout; pl.pushConstantRangeCount = 1; pl.pPushConstantRanges = &pr;
        if (vkCreatePipelineLayout(dev, &pl, nullptr, &layout) != VK_SUCCESS) return false;
        pipeline = makePipeline(kComposeShader);
        transition = makePipeline(kTransitionShader);
        return pipeline && transition;
    }

    VkPipeline makePipeline(const Shader &s)
    {
        VkShaderModuleCreateInfo sm{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        sm.codeSize = s.size; sm.pCode = s.code;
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

inline std::shared_ptr<Gpu> sharedGpu()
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

} // namespace omc
