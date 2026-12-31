#include "paint/raster/vulkandevice.h"
#include "paint/raster/vulkanstrokepool.h"

#if defined(PRISMA_HAVE_VULKAN_COMPUTE)

#include <algorithm>
#include <atomic>
#include <cstring>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <vulkan/vulkan_win32.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#endif

namespace prisma {

namespace {

std::atomic<bool> gProcessTerminating{false};
std::atomic<bool> gDeviceConstructed{false};

template <typename T>
bool loadInstFn(PFN_vkGetInstanceProcAddr gipa, VkInstance inst, const char* name, T& out) {
    out = reinterpret_cast<T>(gipa(inst, name));
    return out != nullptr;
}

template <typename T>
bool loadDevFn(PFN_vkGetDeviceProcAddr gdpa, VkDevice dev, const char* name, T& out) {
    out = reinterpret_cast<T>(gdpa(dev, name));
    return out != nullptr;
}

} // namespace

bool VkApi::loadGlobal() {
    EnumerateInstanceExtensionProperties = reinterpret_cast<PFN_vkEnumerateInstanceExtensionProperties>(
        GetInstanceProcAddr(VK_NULL_HANDLE, "vkEnumerateInstanceExtensionProperties"));
    CreateInstance = reinterpret_cast<PFN_vkCreateInstance>(
        GetInstanceProcAddr(VK_NULL_HANDLE, "vkCreateInstance"));
    return CreateInstance != nullptr;
}

bool VkApi::loadInstanceFns(VkInstance inst) {
    loadInstFn(GetInstanceProcAddr, inst, "vkGetPhysicalDeviceProperties2", GetPhysicalDeviceProperties2);
    loadInstFn(GetInstanceProcAddr, inst, "vkEnumerateDeviceExtensionProperties", EnumerateDeviceExtensionProperties);
#if defined(_WIN32)
    CreatePlatformSurfaceKHR = reinterpret_cast<void*>(GetInstanceProcAddr(inst, "vkCreateWin32SurfaceKHR"));
#elif !defined(__APPLE__)
    CreatePlatformSurfaceKHR = reinterpret_cast<void*>(GetInstanceProcAddr(inst, "vkCreateXlibSurfaceKHR"));
#endif
    loadInstFn(GetInstanceProcAddr, inst, "vkDestroySurfaceKHR", DestroySurfaceKHR);
    loadInstFn(GetInstanceProcAddr, inst, "vkGetPhysicalDeviceSurfaceSupportKHR", GetPhysicalDeviceSurfaceSupportKHR);
    loadInstFn(GetInstanceProcAddr, inst, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR", GetPhysicalDeviceSurfaceCapabilitiesKHR);
    loadInstFn(GetInstanceProcAddr, inst, "vkGetPhysicalDeviceSurfaceFormatsKHR", GetPhysicalDeviceSurfaceFormatsKHR);
    loadInstFn(GetInstanceProcAddr, inst, "vkGetPhysicalDeviceSurfacePresentModesKHR", GetPhysicalDeviceSurfacePresentModesKHR);
    return loadInstFn(GetInstanceProcAddr, inst, "vkDestroyInstance", DestroyInstance) &&
           loadInstFn(GetInstanceProcAddr, inst, "vkEnumeratePhysicalDevices", EnumeratePhysicalDevices) &&
           loadInstFn(GetInstanceProcAddr, inst, "vkGetPhysicalDeviceProperties", GetPhysicalDeviceProperties) &&
           loadInstFn(GetInstanceProcAddr, inst, "vkGetPhysicalDeviceMemoryProperties", GetPhysicalDeviceMemoryProperties) &&
           loadInstFn(GetInstanceProcAddr, inst, "vkGetPhysicalDeviceQueueFamilyProperties", GetPhysicalDeviceQueueFamilyProperties) &&
           loadInstFn(GetInstanceProcAddr, inst, "vkCreateDevice", CreateDevice) &&
           loadInstFn(GetInstanceProcAddr, inst, "vkGetDeviceProcAddr", GetDeviceProcAddr);
}

bool VkApi::loadDeviceFns(VkDevice dev) {
    loadDevFn(GetDeviceProcAddr, dev, "vkGetImageMemoryRequirements2", GetImageMemoryRequirements2);
    loadDevFn(GetDeviceProcAddr, dev, "vkCreateImage", CreateImage);
    loadDevFn(GetDeviceProcAddr, dev, "vkDestroyImage", DestroyImage);
    loadDevFn(GetDeviceProcAddr, dev, "vkGetImageMemoryRequirements", GetImageMemoryRequirements);
    loadDevFn(GetDeviceProcAddr, dev, "vkBindImageMemory", BindImageMemory);
    loadDevFn(GetDeviceProcAddr, dev, "vkCreateImageView", CreateImageView);
    loadDevFn(GetDeviceProcAddr, dev, "vkDestroyImageView", DestroyImageView);
    loadDevFn(GetDeviceProcAddr, dev, "vkCreateSampler", CreateSampler);
    loadDevFn(GetDeviceProcAddr, dev, "vkDestroySampler", DestroySampler);
    loadDevFn(GetDeviceProcAddr, dev, "vkCreateRenderPass", CreateRenderPass);
    loadDevFn(GetDeviceProcAddr, dev, "vkDestroyRenderPass", DestroyRenderPass);
    loadDevFn(GetDeviceProcAddr, dev, "vkCreateFramebuffer", CreateFramebuffer);
    loadDevFn(GetDeviceProcAddr, dev, "vkDestroyFramebuffer", DestroyFramebuffer);
    loadDevFn(GetDeviceProcAddr, dev, "vkCreateGraphicsPipelines", CreateGraphicsPipelines);
    loadDevFn(GetDeviceProcAddr, dev, "vkFreeCommandBuffers", FreeCommandBuffers);
    loadDevFn(GetDeviceProcAddr, dev, "vkCmdBeginRenderPass", CmdBeginRenderPass);
    loadDevFn(GetDeviceProcAddr, dev, "vkCmdEndRenderPass", CmdEndRenderPass);
    loadDevFn(GetDeviceProcAddr, dev, "vkCmdSetViewport", CmdSetViewport);
    loadDevFn(GetDeviceProcAddr, dev, "vkCmdSetScissor", CmdSetScissor);
    loadDevFn(GetDeviceProcAddr, dev, "vkCmdDraw", CmdDraw);
    loadDevFn(GetDeviceProcAddr, dev, "vkCreateSwapchainKHR", CreateSwapchainKHR);
    loadDevFn(GetDeviceProcAddr, dev, "vkDestroySwapchainKHR", DestroySwapchainKHR);
    loadDevFn(GetDeviceProcAddr, dev, "vkGetSwapchainImagesKHR", GetSwapchainImagesKHR);
    loadDevFn(GetDeviceProcAddr, dev, "vkAcquireNextImageKHR", AcquireNextImageKHR);
    loadDevFn(GetDeviceProcAddr, dev, "vkQueuePresentKHR", QueuePresentKHR);
    loadDevFn(GetDeviceProcAddr, dev, "vkCmdCopyBufferToImage", CmdCopyBufferToImage);
    loadDevFn(GetDeviceProcAddr, dev, "vkCmdClearColorImage", CmdClearColorImage);
    loadDevFn(GetDeviceProcAddr, dev, "vkCreateSemaphore", CreateVkSemaphore);
    loadDevFn(GetDeviceProcAddr, dev, "vkDestroySemaphore", DestroyVkSemaphore);
#if defined(_WIN32)
    GetMemoryHandleExt = reinterpret_cast<void*>(GetDeviceProcAddr(dev, "vkGetMemoryWin32HandleKHR"));
    GetSemaphoreHandleExt = reinterpret_cast<void*>(GetDeviceProcAddr(dev, "vkGetSemaphoreWin32HandleKHR"));
#elif !defined(__APPLE__)
    GetMemoryHandleExt = reinterpret_cast<void*>(GetDeviceProcAddr(dev, "vkGetMemoryFdKHR"));
    GetSemaphoreHandleExt = reinterpret_cast<void*>(GetDeviceProcAddr(dev, "vkGetSemaphoreFdKHR"));
#endif
    return loadDevFn(GetDeviceProcAddr, dev, "vkDestroyDevice", DestroyDevice) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkGetDeviceQueue", GetDeviceQueue) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkDeviceWaitIdle", DeviceWaitIdle) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkCreateShaderModule", CreateShaderModule) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkDestroyShaderModule", DestroyShaderModule) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkCreateDescriptorSetLayout", CreateDescriptorSetLayout) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkDestroyDescriptorSetLayout", DestroyDescriptorSetLayout) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkCreatePipelineLayout", CreatePipelineLayout) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkDestroyPipelineLayout", DestroyPipelineLayout) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkCreateComputePipelines", CreateComputePipelines) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkDestroyPipeline", DestroyPipeline) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkCreateDescriptorPool", CreateDescriptorPool) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkDestroyDescriptorPool", DestroyDescriptorPool) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkAllocateDescriptorSets", AllocateDescriptorSets) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkUpdateDescriptorSets", UpdateDescriptorSets) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkCreateCommandPool", CreateCommandPool) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkDestroyCommandPool", DestroyCommandPool) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkAllocateCommandBuffers", AllocateCommandBuffers) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkResetCommandBuffer", ResetCommandBuffer) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkBeginCommandBuffer", BeginCommandBuffer) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkEndCommandBuffer", EndCommandBuffer) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkCmdBindPipeline", CmdBindPipeline) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkCmdBindDescriptorSets", CmdBindDescriptorSets) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkCmdPushConstants", CmdPushConstants) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkCmdDispatch", CmdDispatch) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkCmdPipelineBarrier", CmdPipelineBarrier) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkCmdCopyBuffer", CmdCopyBuffer) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkCmdFillBuffer", CmdFillBuffer) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkCreateFence", CreateFence) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkDestroyFence", DestroyFence) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkResetFences", ResetFences) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkWaitForFences", WaitForFences) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkQueueSubmit", QueueSubmit) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkCreateBuffer", CreateBuffer) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkDestroyBuffer", DestroyBuffer) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkGetBufferMemoryRequirements", GetBufferMemoryRequirements) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkAllocateMemory", AllocateMemory) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkFreeMemory", FreeMemory) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkBindBufferMemory", BindBufferMemory) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkMapMemory", MapMemory) &&
           loadDevFn(GetDeviceProcAddr, dev, "vkUnmapMemory", UnmapMemory);
}

VulkanComputeDevice& VulkanComputeDevice::instance() {
    static VulkanComputeDevice dev;
    gDeviceConstructed.store(true, std::memory_order_release);
    return dev;
}

bool VulkanComputeDevice::isInitialized() {
    return gDeviceConstructed.load(std::memory_order_acquire);
}

void VulkanComputeDevice::shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    shutdownLocked();
}

void VulkanComputeDevice::markProcessTerminating() {
    gProcessTerminating.store(true, std::memory_order_release);
}

bool VulkanComputeDevice::isProcessTerminating() {
    return gProcessTerminating.load(std::memory_order_acquire);
}

VulkanComputeDevice::~VulkanComputeDevice() {
    if (isProcessTerminating()) {
        // Host process is exiting under Windows DLL_PROCESS_DETACH loader lock:
        // OS reclaims Vulkan device memory, handles, and loaded ICD DLLs cleanly.
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    shutdownLocked();
}

bool VulkanComputeDevice::ensureInitialized() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (initAttempted_) return ready_;
    initAttempted_ = true;
    ownsDevice_ = true;
    ready_ = initLocked();
    if (!ready_) shutdownLocked();
    else ++deviceGeneration_;
    return ready_;
}

void VulkanComputeDevice::registerResetHookLocked(void* owner, ResetHookFn fn) {
    if (!owner || !fn) return;
    for (const auto& h : resetHooks_) {
        if (h.owner == owner) return;
    }
    resetHooks_.push_back({owner, fn});
}

void VulkanComputeDevice::unregisterResetHookLocked(void* owner) {
    if (!owner) return;
    resetHooks_.erase(
        std::remove_if(resetHooks_.begin(), resetHooks_.end(),
                       [owner](const ResetHook& h) { return h.owner == owner; }),
        resetHooks_.end());
}

bool VulkanComputeDevice::adoptExternalDevice(const ExternalVulkanDeviceDesc& desc) {
    if (!desc.instance || !desc.physicalDevice || !desc.device || !desc.queue) return false;
    std::lock_guard<std::mutex> lock(mutex_);

    const auto extInst = reinterpret_cast<VkInstance>(desc.instance);
    const auto extPhys = reinterpret_cast<VkPhysicalDevice>(desc.physicalDevice);
    const auto extDev = reinterpret_cast<VkDevice>(desc.device);
    const auto extQueue = reinterpret_cast<VkQueue>(desc.queue);

    if (ready_ && device_ == extDev && queue_ == extQueue && queueFamily_ == desc.queueFamily) {
        return true;
    }
    if (ready_ || device_ != VK_NULL_HANDLE || instance_ != VK_NULL_HANDLE) {
        shutdownLocked();
    }

    initAttempted_ = true;
    ownsDevice_ = false;
    vk_ = {};
    if (desc.getInstanceProcAddr) {
        vk_.GetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(desc.getInstanceProcAddr);
        if (!vk_.loadGlobal()) {
            shutdownLocked();
            return false;
        }
    } else if (!loadLibrary()) {
        shutdownLocked();
        return false;
    }

    if (!vk_.loadInstanceFns(extInst) || !vk_.loadDeviceFns(extDev)) {
        shutdownLocked();
        return false;
    }

    uint32_t qCount = 0;
    vk_.GetPhysicalDeviceQueueFamilyProperties(extPhys, &qCount, nullptr);
    if (desc.queueFamily >= qCount) {
        shutdownLocked();
        return false;
    }
    std::vector<VkQueueFamilyProperties> qProps(qCount);
    vk_.GetPhysicalDeviceQueueFamilyProperties(extPhys, &qCount, qProps.data());
    if ((qProps[desc.queueFamily].queueFlags & VK_QUEUE_COMPUTE_BIT) == 0u) {
        shutdownLocked();
        return false;
    }

    VkPhysicalDeviceProperties props{};
    vk_.GetPhysicalDeviceProperties(extPhys, &props);
    if (props.apiVersion < VK_API_VERSION_1_1) {
        shutdownLocked();
        return false;
    }
    maxImageDim2D_ = props.limits.maxImageDimension2D;
    adapterDesc_ = std::string(props.deviceName) + " (Shared Vulkan 1.1 Compute)";

    std::memset(deviceUuid_, 0, sizeof(deviceUuid_));
    if (vk_.GetPhysicalDeviceProperties2) {
        VkPhysicalDeviceIDProperties idProps{};
        idProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES;
        VkPhysicalDeviceProperties2 props2{};
        props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        props2.pNext = &idProps;
        vk_.GetPhysicalDeviceProperties2(extPhys, &props2);
        std::memcpy(deviceUuid_, idProps.deviceUUID, sizeof(deviceUuid_));
    }

    vk_.GetPhysicalDeviceMemoryProperties(extPhys, &memProps_);
    instance_ = extInst;
    physDevice_ = extPhys;
    device_ = extDev;
    queue_ = extQueue;
    queueFamily_ = desc.queueFamily;
    externalInteropSupported_ = false;
    swapchainSupported_ = false;

    VkCommandPoolCreateInfo cpInfo{};
    cpInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    cpInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpInfo.queueFamilyIndex = queueFamily_;
    if (vk_.CreateCommandPool(device_, &cpInfo, nullptr, &cmdPool_) != VK_SUCCESS) {
        shutdownLocked();
        return false;
    }

    VkCommandBufferAllocateInfo cbAlloc{};
    cbAlloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cbAlloc.commandPool = cmdPool_;
    cbAlloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbAlloc.commandBufferCount = 1;
    if (vk_.AllocateCommandBuffers(device_, &cbAlloc, &cmdBuf_) != VK_SUCCESS) {
        shutdownLocked();
        return false;
    }

    VkFenceCreateInfo fInfo{};
    fInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    if (vk_.CreateFence(device_, &fInfo, nullptr, &fence_) != VK_SUCCESS) {
        shutdownLocked();
        return false;
    }

    ++deviceGeneration_;
    ready_ = true;
    return true;
}

void VulkanComputeDevice::detachExternalDevice(void* externalDevice) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (ownsDevice_) return;
    if (externalDevice && device_ != reinterpret_cast<VkDevice>(externalDevice)) return;
    shutdownLocked();
}

bool VulkanComputeDevice::isExternalDeviceAdopted(void* externalDevice) const {
    if (!externalDevice) return false;
    return ready_ && !ownsDevice_ && device_ == reinterpret_cast<VkDevice>(externalDevice);
}

std::string VulkanComputeDevice::adapterDescription() {
    ensureInitialized();
    std::lock_guard<std::mutex> lock(mutex_);
    return adapterDesc_;
}

uint32_t VulkanComputeDevice::findMemoryType(uint32_t typeBits, VkMemoryPropertyFlags required) const {
    for (uint32_t i = 0; i < memProps_.memoryTypeCount; ++i) {
        if ((typeBits & (1u << i)) != 0u &&
            (memProps_.memoryTypes[i].propertyFlags & required) == required) {
            return i;
        }
    }
    return UINT32_MAX;
}

void VulkanComputeDevice::destroyBuffer(VkBuf& b) {
    if (device_ == VK_NULL_HANDLE) return;
    if (b.mapped && b.memory != VK_NULL_HANDLE) {
        vk_.UnmapMemory(device_, b.memory);
        b.mapped = nullptr;
    }
    if (b.buffer != VK_NULL_HANDLE) {
        vk_.DestroyBuffer(device_, b.buffer, nullptr);
        b.buffer = VK_NULL_HANDLE;
    }
    if (b.memory != VK_NULL_HANDLE) {
        vk_.FreeMemory(device_, b.memory, nullptr);
        b.memory = VK_NULL_HANDLE;
    }
    b.capacity = 0;
}

bool VulkanComputeDevice::allocateBuffer(VkBuf& out, VkDeviceSize size, VkBufferUsageFlags usage,
                                         VkMemoryPropertyFlags preferred,
                                         VkMemoryPropertyFlags fallback, bool mapIt) {
    VkBufferCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = size;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vk_.CreateBuffer(device_, &info, nullptr, &out.buffer) != VK_SUCCESS)
        return false;

    VkMemoryRequirements req{};
    vk_.GetBufferMemoryRequirements(device_, out.buffer, &req);

    uint32_t memIdx = findMemoryType(req.memoryTypeBits, preferred);
    if (memIdx == UINT32_MAX)
        memIdx = findMemoryType(req.memoryTypeBits, fallback);
    if (memIdx == UINT32_MAX) {
        destroyBuffer(out);
        return false;
    }

    VkMemoryAllocateInfo alloc{};
    alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = memIdx;
    if (vk_.AllocateMemory(device_, &alloc, nullptr, &out.memory) != VK_SUCCESS) {
        destroyBuffer(out);
        return false;
    }
    if (vk_.BindBufferMemory(device_, out.buffer, out.memory, 0) != VK_SUCCESS) {
        destroyBuffer(out);
        return false;
    }
    if (mapIt && vk_.MapMemory(device_, out.memory, 0, size, 0, &out.mapped) != VK_SUCCESS) {
        destroyBuffer(out);
        return false;
    }
    out.capacity = size;
    return true;
}

bool VulkanComputeDevice::ensureHostBuffer(VkBuf& b, VkDeviceSize needed, VkBufferUsageFlags usage,
                                           bool preferCached, bool& grew) {
    if (needed <= b.capacity && b.buffer != VK_NULL_HANDLE) return true;
    waitSharedAsyncFencesLocked();
    destroyBuffer(b);
    const VkDeviceSize allocSize = std::max<VkDeviceSize>(
        needed, std::max<VkDeviceSize>(b.capacity * 2, 16384));
    const VkMemoryPropertyFlags base =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    const VkMemoryPropertyFlags pref =
        preferCached ? (base | VK_MEMORY_PROPERTY_HOST_CACHED_BIT) : base;
    if (!allocateBuffer(b, allocSize, usage, pref, base, /*mapIt=*/true))
        return false;
    grew = true;
    return true;
}

bool VulkanComputeDevice::ensureDeviceBuffer(VkBuf& b, VkDeviceSize needed, VkDeviceSize minInitial,
                                             VkDeviceSize preserveBytes, bool& grew) {
    if (needed <= b.capacity && b.buffer != VK_NULL_HANDLE) return true;
    waitSharedAsyncFencesLocked();

    const VkDeviceSize allocSize = std::max<VkDeviceSize>(
        needed, std::max<VkDeviceSize>(b.capacity * 2, minInitial));
    const VkBufferUsageFlags usage =
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
        VK_BUFFER_USAGE_TRANSFER_DST_BIT;

    VkBuf fresh{};
    if (!allocateBuffer(fresh, allocSize, usage,
                        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                        /*mapIt=*/false)) {
        return false;
    }

    if (preserveBytes > 0 && b.buffer != VK_NULL_HANDLE) {
        if (vk_.ResetCommandBuffer(cmdBuf_, 0) == VK_SUCCESS) {
            VkCommandBufferBeginInfo bi{};
            bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            if (vk_.BeginCommandBuffer(cmdBuf_, &bi) == VK_SUCCESS) {
                VkBufferCopy cp{0, 0, preserveBytes};
                vk_.CmdCopyBuffer(cmdBuf_, b.buffer, fresh.buffer, 1, &cp);
                vk_.EndCommandBuffer(cmdBuf_);
                submitAndWait();
            }
        }
    }

    destroyBuffer(b);
    b = fresh;
    grew = true;
    return true;
}

bool VulkanComputeDevice::submitAndWait() {
    if (vk_.ResetFences(device_, 1, &fence_) != VK_SUCCESS) return false;
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmdBuf_;
    if (vk_.QueueSubmit(queue_, 1, &submit, fence_) != VK_SUCCESS) return false;
    return vk_.WaitForFences(device_, 1, &fence_, VK_TRUE, 5000000000ull) == VK_SUCCESS;
}

void VulkanComputeDevice::trackSharedAsyncFenceLocked(VkFence fence) {
    if (fence == VK_NULL_HANDLE) return;
    if (std::find(sharedAsyncFences_.begin(), sharedAsyncFences_.end(), fence) == sharedAsyncFences_.end()) {
        sharedAsyncFences_.push_back(fence);
    }
}

void VulkanComputeDevice::untrackSharedAsyncFenceLocked(VkFence fence) {
    if (fence == VK_NULL_HANDLE) return;
    sharedAsyncFences_.erase(
        std::remove(sharedAsyncFences_.begin(), sharedAsyncFences_.end(), fence),
        sharedAsyncFences_.end());
}

void VulkanComputeDevice::waitSharedAsyncFencesLocked() {
    if (sharedAsyncFences_.empty() || device_ == VK_NULL_HANDLE || !vk_.WaitForFences) {
        sharedAsyncFences_.clear();
        return;
    }
    vk_.WaitForFences(device_, static_cast<uint32_t>(sharedAsyncFences_.size()),
                      sharedAsyncFences_.data(), VK_TRUE, 2000000000ull);
    sharedAsyncFences_.clear();
}

bool VulkanComputeDevice::submitWithSemaphores(VkSemaphore waitSem,
                                               VkPipelineStageFlags waitStage,
                                               VkSemaphore signalSem) {
    if (vk_.ResetFences(device_, 1, &fence_) != VK_SUCCESS) return false;
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmdBuf_;
    if (waitSem != VK_NULL_HANDLE) {
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &waitSem;
        submit.pWaitDstStageMask = &waitStage;
    }
    if (signalSem != VK_NULL_HANDLE) {
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &signalSem;
    }
    if (vk_.QueueSubmit(queue_, 1, &submit, fence_) != VK_SUCCESS) return false;
    return vk_.WaitForFences(device_, 1, &fence_, VK_TRUE, 5000000000ull) == VK_SUCCESS;
}

bool VulkanComputeDevice::exportMemoryHandleLocked(VkDeviceMemory mem, int64_t& outHandle) const {
    outHandle = 0;
    if (!externalInteropSupported_ || mem == VK_NULL_HANDLE || !vk_.GetMemoryHandleExt)
        return false;
#if defined(_WIN32)
    auto fn = reinterpret_cast<PFN_vkGetMemoryWin32HandleKHR>(vk_.GetMemoryHandleExt);
    VkMemoryGetWin32HandleInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_MEMORY_GET_WIN32_HANDLE_INFO_KHR;
    info.memory = mem;
    info.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
    HANDLE h = nullptr;
    if (fn(device_, &info, &h) != VK_SUCCESS || !h) return false;
    outHandle = static_cast<int64_t>(reinterpret_cast<intptr_t>(h));
    return true;
#elif !defined(__APPLE__)
    auto fn = reinterpret_cast<PFN_vkGetMemoryFdKHR>(vk_.GetMemoryHandleExt);
    VkMemoryGetFdInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR;
    info.memory = mem;
    info.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
    int fd = -1;
    if (fn(device_, &info, &fd) != VK_SUCCESS || fd < 0) return false;
    outHandle = static_cast<int64_t>(fd);
    return true;
#else
    return false;
#endif
}

bool VulkanComputeDevice::exportSemaphoreHandleLocked(VkSemaphore sem, int64_t& outHandle) const {
    outHandle = 0;
    if (!externalInteropSupported_ || sem == VK_NULL_HANDLE || !vk_.GetSemaphoreHandleExt)
        return false;
#if defined(_WIN32)
    auto fn = reinterpret_cast<PFN_vkGetSemaphoreWin32HandleKHR>(vk_.GetSemaphoreHandleExt);
    VkSemaphoreGetWin32HandleInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_WIN32_HANDLE_INFO_KHR;
    info.semaphore = sem;
    info.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT;
    HANDLE h = nullptr;
    if (fn(device_, &info, &h) != VK_SUCCESS || !h) return false;
    outHandle = static_cast<int64_t>(reinterpret_cast<intptr_t>(h));
    return true;
#elif !defined(__APPLE__)
    auto fn = reinterpret_cast<PFN_vkGetSemaphoreFdKHR>(vk_.GetSemaphoreHandleExt);
    VkSemaphoreGetFdInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR;
    info.semaphore = sem;
    info.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT;
    int fd = -1;
    if (fn(device_, &info, &fd) != VK_SUCCESS || fd < 0) return false;
    outHandle = static_cast<int64_t>(fd);
    return true;
#else
    return false;
#endif
}

void VulkanComputeDevice::closeExportedHandle(int64_t handle) {
    if (handle == 0) return;
#if defined(_WIN32)
    CloseHandle(reinterpret_cast<HANDLE>(static_cast<intptr_t>(handle)));
#elif !defined(__APPLE__)
    if (handle >= 0) close(static_cast<int>(handle));
#endif
}

bool VulkanComputeDevice::loadLibrary() {
#if defined(_WIN32)
    lib_ = LoadLibraryW(L"vulkan-1.dll");
    if (!lib_) return false;
    vk_.GetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
        GetProcAddress(static_cast<HMODULE>(lib_), "vkGetInstanceProcAddr"));
#elif defined(__APPLE__)
    lib_ = dlopen("libvulkan.1.dylib", RTLD_NOW | RTLD_LOCAL);
    if (!lib_) lib_ = dlopen("libMoltenVK.dylib", RTLD_NOW | RTLD_LOCAL);
    if (!lib_) return false;
    vk_.GetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
        dlsym(lib_, "vkGetInstanceProcAddr"));
#else
    lib_ = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!lib_) return false;
    vk_.GetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
        dlsym(lib_, "vkGetInstanceProcAddr"));
#endif
    return vk_.GetInstanceProcAddr != nullptr && vk_.loadGlobal();
}

bool VulkanComputeDevice::initLocked() {
    if (!loadLibrary()) return false;

    VkApplicationInfo appInfo{};
    appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    appInfo.pApplicationName = "Prisma";
    appInfo.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
    appInfo.pEngineName = "PrismaEngine";
    appInfo.engineVersion = VK_MAKE_VERSION(0, 1, 0);
    appInfo.apiVersion = VK_API_VERSION_1_1;

    std::vector<const char*> instExtensions;
    bool hasSurfaceExt = false;
    bool hasPlatformSurfaceExt = false;
#if defined(_WIN32)
    constexpr const char* kPlatformSurfaceExt = VK_KHR_WIN32_SURFACE_EXTENSION_NAME;
#elif !defined(__APPLE__)
    constexpr const char* kPlatformSurfaceExt = "VK_KHR_xlib_surface";
#else
    constexpr const char* kPlatformSurfaceExt = nullptr;
#endif
    if (kPlatformSurfaceExt && vk_.EnumerateInstanceExtensionProperties) {
        uint32_t ieCount = 0;
        if (vk_.EnumerateInstanceExtensionProperties(nullptr, &ieCount, nullptr) == VK_SUCCESS && ieCount > 0) {
            std::vector<VkExtensionProperties> ie(ieCount);
            if (vk_.EnumerateInstanceExtensionProperties(nullptr, &ieCount, ie.data()) == VK_SUCCESS) {
                for (const auto& ep : ie) {
                    if (std::strcmp(ep.extensionName, VK_KHR_SURFACE_EXTENSION_NAME) == 0) hasSurfaceExt = true;
                    if (std::strcmp(ep.extensionName, kPlatformSurfaceExt) == 0) hasPlatformSurfaceExt = true;
                }
            }
        }
        if (hasSurfaceExt && hasPlatformSurfaceExt) {
            instExtensions.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
            instExtensions.push_back(kPlatformSurfaceExt);
        }
    }

    VkInstanceCreateInfo instInfo{};
    instInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    instInfo.pApplicationInfo = &appInfo;
    instInfo.enabledExtensionCount = static_cast<uint32_t>(instExtensions.size());
    instInfo.ppEnabledExtensionNames = instExtensions.empty() ? nullptr : instExtensions.data();

    if (vk_.CreateInstance(&instInfo, nullptr, &instance_) != VK_SUCCESS)
        return false;
    if (!vk_.loadInstanceFns(instance_))
        return false;

    uint32_t devCount = 0;
    if (vk_.EnumeratePhysicalDevices(instance_, &devCount, nullptr) != VK_SUCCESS || devCount == 0)
        return false;

    std::vector<VkPhysicalDevice> devices(devCount);
    if (vk_.EnumeratePhysicalDevices(instance_, &devCount, devices.data()) != VK_SUCCESS)
        return false;

    int bestScore = -1;
    for (VkPhysicalDevice pd : devices) {
        VkPhysicalDeviceProperties props{};
        vk_.GetPhysicalDeviceProperties(pd, &props);
        if (props.apiVersion < VK_API_VERSION_1_1) continue;

        uint32_t qCount = 0;
        vk_.GetPhysicalDeviceQueueFamilyProperties(pd, &qCount, nullptr);
        std::vector<VkQueueFamilyProperties> qProps(qCount);
        vk_.GetPhysicalDeviceQueueFamilyProperties(pd, &qCount, qProps.data());

        uint32_t chosenQ = UINT32_MAX;
        // Prefer a combined GRAPHICS|COMPUTE queue family so shared Vulkan images match
        // Avalonia's Vulkan presentation queue family with zero ownership transfer stalls.
        for (uint32_t q = 0; q < qCount; ++q) {
            if ((qProps[q].queueFlags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) ==
                (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) {
                chosenQ = q;
                break;
            }
        }
        if (chosenQ == UINT32_MAX) {
            for (uint32_t q = 0; q < qCount; ++q) {
                if ((qProps[q].queueFlags & VK_QUEUE_COMPUTE_BIT) != 0u) {
                    chosenQ = q;
                    break;
                }
            }
        }
        if (chosenQ == UINT32_MAX) continue;

        int score = 10;
        if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) score = 100;
        else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) score = 50;

        if (score > bestScore) {
            bestScore = score;
            physDevice_ = pd;
            queueFamily_ = chosenQ;
            maxImageDim2D_ = props.limits.maxImageDimension2D;
            adapterDesc_ = std::string(props.deviceName) + " (Vulkan 1.1 VRAM Compute)";
        }
    }
    if (physDevice_ == VK_NULL_HANDLE) return false;

    std::memset(deviceUuid_, 0, sizeof(deviceUuid_));
    if (vk_.GetPhysicalDeviceProperties2) {
        VkPhysicalDeviceIDProperties idProps{};
        idProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES;
        VkPhysicalDeviceProperties2 props2{};
        props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        props2.pNext = &idProps;
        vk_.GetPhysicalDeviceProperties2(physDevice_, &props2);
        std::memcpy(deviceUuid_, idProps.deviceUUID, sizeof(deviceUuid_));
    }

    vk_.GetPhysicalDeviceMemoryProperties(physDevice_, &memProps_);

    // Probe platform external memory & semaphore extensions for zero-copy GPU presentation.
    std::vector<const char*> enabledExtensions;
    bool hasExtMem = false;
    bool hasExtSem = false;
    bool hasSwapchain = false;
#if defined(_WIN32)
    constexpr const char* kExtMemName = VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME;
    constexpr const char* kExtSemName = VK_KHR_EXTERNAL_SEMAPHORE_WIN32_EXTENSION_NAME;
#elif !defined(__APPLE__)
    constexpr const char* kExtMemName = VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME;
    constexpr const char* kExtSemName = VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME;
#else
    constexpr const char* kExtMemName = nullptr;
    constexpr const char* kExtSemName = nullptr;
#endif
    if (vk_.EnumerateDeviceExtensionProperties) {
        uint32_t extCount = 0;
        if (vk_.EnumerateDeviceExtensionProperties(physDevice_, nullptr, &extCount, nullptr) == VK_SUCCESS && extCount > 0) {
            std::vector<VkExtensionProperties> exts(extCount);
            if (vk_.EnumerateDeviceExtensionProperties(physDevice_, nullptr, &extCount, exts.data()) == VK_SUCCESS) {
                for (const auto& ep : exts) {
                    if (kExtMemName && std::strcmp(ep.extensionName, kExtMemName) == 0) hasExtMem = true;
                    if (kExtSemName && std::strcmp(ep.extensionName, kExtSemName) == 0) hasExtSem = true;
                    if (std::strcmp(ep.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0) hasSwapchain = true;
                }
            }
        }
        if (hasExtMem && hasExtSem) {
            enabledExtensions.push_back(kExtMemName);
            enabledExtensions.push_back(kExtSemName);
        }
        if (hasSurfaceExt && hasPlatformSurfaceExt && hasSwapchain) {
            enabledExtensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
        }
    }

    const float priority = 1.0f;
    VkDeviceQueueCreateInfo qInfo{};
    qInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    qInfo.queueFamilyIndex = queueFamily_;
    qInfo.queueCount = 1;
    qInfo.pQueuePriorities = &priority;

    VkDeviceCreateInfo devInfo{};
    devInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    devInfo.queueCreateInfoCount = 1;
    devInfo.pQueueCreateInfos = &qInfo;
    devInfo.enabledExtensionCount = static_cast<uint32_t>(enabledExtensions.size());
    devInfo.ppEnabledExtensionNames = enabledExtensions.empty() ? nullptr : enabledExtensions.data();

    if (vk_.CreateDevice(physDevice_, &devInfo, nullptr, &device_) != VK_SUCCESS)
        return false;
    if (!vk_.loadDeviceFns(device_))
        return false;

    externalInteropSupported_ =
        hasExtMem && hasExtSem &&
        vk_.CreateImage && vk_.DestroyImage &&
        vk_.GetImageMemoryRequirements && vk_.BindImageMemory &&
        vk_.CmdCopyBufferToImage && vk_.CmdClearColorImage &&
        vk_.CreateVkSemaphore && vk_.DestroyVkSemaphore &&
        vk_.GetMemoryHandleExt && vk_.GetSemaphoreHandleExt;

    swapchainSupported_ =
        hasSurfaceExt && hasPlatformSurfaceExt && hasSwapchain &&
        vk_.CreatePlatformSurfaceKHR && vk_.DestroySurfaceKHR &&
        vk_.GetPhysicalDeviceSurfaceSupportKHR &&
        vk_.GetPhysicalDeviceSurfaceCapabilitiesKHR &&
        vk_.GetPhysicalDeviceSurfaceFormatsKHR &&
        vk_.GetPhysicalDeviceSurfacePresentModesKHR &&
        vk_.CreateSwapchainKHR && vk_.DestroySwapchainKHR &&
        vk_.GetSwapchainImagesKHR && vk_.AcquireNextImageKHR &&
        vk_.QueuePresentKHR &&
        vk_.CreateImageView && vk_.DestroyImageView &&
        vk_.CreateSampler && vk_.DestroySampler &&
        vk_.CreateRenderPass && vk_.DestroyRenderPass &&
        vk_.CreateFramebuffer && vk_.DestroyFramebuffer &&
        vk_.CreateGraphicsPipelines &&
        vk_.CmdBeginRenderPass && vk_.CmdEndRenderPass &&
        vk_.CmdSetViewport && vk_.CmdSetScissor && vk_.CmdDraw;

    vk_.GetDeviceQueue(device_, queueFamily_, 0, &queue_);

    VkCommandPoolCreateInfo cpInfo{};
    cpInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    cpInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpInfo.queueFamilyIndex = queueFamily_;
    if (vk_.CreateCommandPool(device_, &cpInfo, nullptr, &cmdPool_) != VK_SUCCESS)
        return false;

    VkCommandBufferAllocateInfo cbAlloc{};
    cbAlloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cbAlloc.commandPool = cmdPool_;
    cbAlloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbAlloc.commandBufferCount = 1;
    if (vk_.AllocateCommandBuffers(device_, &cbAlloc, &cmdBuf_) != VK_SUCCESS)
        return false;

    VkFenceCreateInfo fInfo{};
    fInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    if (vk_.CreateFence(device_, &fInfo, nullptr, &fence_) != VK_SUCCESS)
        return false;

    return true;
}

void VulkanComputeDevice::shutdownLocked() {
    if (device_ != VK_NULL_HANDLE) {
        if (vk_.DeviceWaitIdle) vk_.DeviceWaitIdle(device_);
        auto hooks = resetHooks_;
        resetHooks_.clear();
        for (const auto& h : hooks) {
            if (h.fn) h.fn(h.owner, *this);
        }
        vulkanStrokePipelineShutdownLocked(*this);
        sharedAsyncFences_.clear();
        if (fence_ != VK_NULL_HANDLE) { vk_.DestroyFence(device_, fence_, nullptr); fence_ = VK_NULL_HANDLE; }
        if (cmdPool_ != VK_NULL_HANDLE) { vk_.DestroyCommandPool(device_, cmdPool_, nullptr); cmdPool_ = VK_NULL_HANDLE; }
        cmdBuf_ = VK_NULL_HANDLE;
        if (ownsDevice_ && vk_.DestroyDevice) {
            vk_.DestroyDevice(device_, nullptr);
        }
        device_ = VK_NULL_HANDLE;
    } else {
        resetHooks_.clear();
        sharedAsyncFences_.clear();
    }
    if (instance_ != VK_NULL_HANDLE) {
        if (ownsDevice_ && vk_.DestroyInstance) {
            vk_.DestroyInstance(instance_, nullptr);
        }
        instance_ = VK_NULL_HANDLE;
    }
    if (lib_) {
#if defined(_WIN32)
        // Intentionally keep vulkan-1.dll mapped until process exit: on Windows,
        // Vulkan ICDs (e.g. nvoglv64.dll) and implicit layers register hooks/TLS
        // that crash on ExitProcess if vulkan-1.dll is unloaded early via FreeLibrary.
        lib_ = nullptr;
#else
        dlclose(lib_);
        lib_ = nullptr;
#endif
    }
    physDevice_ = VK_NULL_HANDLE;
    queue_ = VK_NULL_HANDLE;
    queueFamily_ = UINT32_MAX;
    externalInteropSupported_ = false;
    swapchainSupported_ = false;
    ownsDevice_ = true;
    ready_ = false;
    initAttempted_ = false;
    ++deviceGeneration_;
}

bool adoptExternalVulkanDevice(const ExternalVulkanDeviceDesc& desc) {
    return VulkanComputeDevice::instance().adoptExternalDevice(desc);
}

void detachExternalVulkanDevice(void* device) {
    if (!VulkanComputeDevice::isInitialized()) return;
    VulkanComputeDevice::instance().detachExternalDevice(device);
}

bool isExternalVulkanDeviceAdopted(void* device) {
    if (!VulkanComputeDevice::isInitialized()) return false;
    auto& dev = VulkanComputeDevice::instance();
    std::lock_guard<std::mutex> lock(dev.mutex());
    return dev.isExternalDeviceAdopted(device);
}

void shutdownVulkanComputeEngine() {
    if (!VulkanComputeDevice::isInitialized()) return;
    auto& dev = VulkanComputeDevice::instance();
    dev.shutdown();
}

void markVulkanProcessTerminating() {
    VulkanComputeDevice::markProcessTerminating();
}

} // namespace prisma

#else

namespace prisma {

bool adoptExternalVulkanDevice(const ExternalVulkanDeviceDesc&) { return false; }
void detachExternalVulkanDevice(void*) {}
bool isExternalVulkanDeviceAdopted(void*) { return false; }
void shutdownVulkanComputeEngine() {}
void markVulkanProcessTerminating() {}

} // namespace prisma

#endif // PRISMA_HAVE_VULKAN_COMPUTE
