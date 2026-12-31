#ifndef PRISMA_PAINT_RASTER_VULKANDEVICE_H
#define PRISMA_PAINT_RASTER_VULKANDEVICE_H

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace prisma {

// Non-owning Vulkan 1.1 handles lent by the UI renderer (e.g. PrismaUI's VulkanBackend)
// so the paint engine's Vulkan compute compositor and brush rasterizer share the exact
// same VkDevice and VkQueue with zero cross-device copies or external-memory interop.
struct ExternalVulkanDeviceDesc {
    void* instance = nullptr;            // VkInstance
    void* physicalDevice = nullptr;      // VkPhysicalDevice
    void* device = nullptr;              // VkDevice
    void* queue = nullptr;               // VkQueue (must support VK_QUEUE_COMPUTE_BIT)
    uint32_t queueFamily = 0;
    void* getInstanceProcAddr = nullptr; // optional PFN_vkGetInstanceProcAddr
};

} // namespace prisma

#if defined(PRISMA_HAVE_VULKAN_COMPUTE)

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

namespace prisma {

struct VkBuf {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    void* mapped = nullptr;
    VkDeviceSize capacity = 0;
};

struct VkApi {
    PFN_vkGetInstanceProcAddr GetInstanceProcAddr = nullptr;
    PFN_vkEnumerateInstanceExtensionProperties EnumerateInstanceExtensionProperties = nullptr;
    PFN_vkCreateInstance CreateInstance = nullptr;
    PFN_vkDestroyInstance DestroyInstance = nullptr;
    PFN_vkEnumeratePhysicalDevices EnumeratePhysicalDevices = nullptr;
    PFN_vkGetPhysicalDeviceProperties GetPhysicalDeviceProperties = nullptr;
    PFN_vkGetPhysicalDeviceProperties2 GetPhysicalDeviceProperties2 = nullptr;
    PFN_vkGetPhysicalDeviceMemoryProperties GetPhysicalDeviceMemoryProperties = nullptr;
    PFN_vkGetPhysicalDeviceQueueFamilyProperties GetPhysicalDeviceQueueFamilyProperties = nullptr;
    PFN_vkEnumerateDeviceExtensionProperties EnumerateDeviceExtensionProperties = nullptr;
    PFN_vkCreateDevice CreateDevice = nullptr;
    PFN_vkGetDeviceProcAddr GetDeviceProcAddr = nullptr;

    // WSI / Surface instance functions (optional, loaded when surface extension is enabled)
    void* CreatePlatformSurfaceKHR = nullptr; // PFN_vkCreateWin32SurfaceKHR or PFN_vkCreateXlibSurfaceKHR
    PFN_vkDestroySurfaceKHR DestroySurfaceKHR = nullptr;
    PFN_vkGetPhysicalDeviceSurfaceSupportKHR GetPhysicalDeviceSurfaceSupportKHR = nullptr;
    PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR GetPhysicalDeviceSurfaceCapabilitiesKHR = nullptr;
    PFN_vkGetPhysicalDeviceSurfaceFormatsKHR GetPhysicalDeviceSurfaceFormatsKHR = nullptr;
    PFN_vkGetPhysicalDeviceSurfacePresentModesKHR GetPhysicalDeviceSurfacePresentModesKHR = nullptr;

    PFN_vkDestroyDevice DestroyDevice = nullptr;
    PFN_vkGetDeviceQueue GetDeviceQueue = nullptr;
    PFN_vkDeviceWaitIdle DeviceWaitIdle = nullptr;
    PFN_vkCreateShaderModule CreateShaderModule = nullptr;
    PFN_vkDestroyShaderModule DestroyShaderModule = nullptr;
    PFN_vkCreateDescriptorSetLayout CreateDescriptorSetLayout = nullptr;
    PFN_vkDestroyDescriptorSetLayout DestroyDescriptorSetLayout = nullptr;
    PFN_vkCreatePipelineLayout CreatePipelineLayout = nullptr;
    PFN_vkDestroyPipelineLayout DestroyPipelineLayout = nullptr;
    PFN_vkCreateComputePipelines CreateComputePipelines = nullptr;
    PFN_vkCreateGraphicsPipelines CreateGraphicsPipelines = nullptr;
    PFN_vkDestroyPipeline DestroyPipeline = nullptr;
    PFN_vkCreateDescriptorPool CreateDescriptorPool = nullptr;
    PFN_vkDestroyDescriptorPool DestroyDescriptorPool = nullptr;
    PFN_vkAllocateDescriptorSets AllocateDescriptorSets = nullptr;
    PFN_vkUpdateDescriptorSets UpdateDescriptorSets = nullptr;
    PFN_vkCreateCommandPool CreateCommandPool = nullptr;
    PFN_vkDestroyCommandPool DestroyCommandPool = nullptr;
    PFN_vkAllocateCommandBuffers AllocateCommandBuffers = nullptr;
    PFN_vkFreeCommandBuffers FreeCommandBuffers = nullptr;
    PFN_vkResetCommandBuffer ResetCommandBuffer = nullptr;
    PFN_vkBeginCommandBuffer BeginCommandBuffer = nullptr;
    PFN_vkEndCommandBuffer EndCommandBuffer = nullptr;
    PFN_vkCmdBindPipeline CmdBindPipeline = nullptr;
    PFN_vkCmdBindDescriptorSets CmdBindDescriptorSets = nullptr;
    PFN_vkCmdPushConstants CmdPushConstants = nullptr;
    PFN_vkCmdDispatch CmdDispatch = nullptr;
    PFN_vkCmdPipelineBarrier CmdPipelineBarrier = nullptr;
    PFN_vkCmdCopyBuffer CmdCopyBuffer = nullptr;
    PFN_vkCmdCopyBufferToImage CmdCopyBufferToImage = nullptr;
    PFN_vkCmdClearColorImage CmdClearColorImage = nullptr;
    PFN_vkCmdFillBuffer CmdFillBuffer = nullptr;
    PFN_vkCmdBeginRenderPass CmdBeginRenderPass = nullptr;
    PFN_vkCmdEndRenderPass CmdEndRenderPass = nullptr;
    PFN_vkCmdSetViewport CmdSetViewport = nullptr;
    PFN_vkCmdSetScissor CmdSetScissor = nullptr;
    PFN_vkCmdDraw CmdDraw = nullptr;
    PFN_vkCreateFence CreateFence = nullptr;
    PFN_vkDestroyFence DestroyFence = nullptr;
    PFN_vkResetFences ResetFences = nullptr;
    PFN_vkWaitForFences WaitForFences = nullptr;
    PFN_vkCreateSemaphore CreateVkSemaphore = nullptr;
    PFN_vkDestroySemaphore DestroyVkSemaphore = nullptr;
    PFN_vkQueueSubmit QueueSubmit = nullptr;
    PFN_vkCreateBuffer CreateBuffer = nullptr;
    PFN_vkDestroyBuffer DestroyBuffer = nullptr;
    PFN_vkGetBufferMemoryRequirements GetBufferMemoryRequirements = nullptr;
    PFN_vkCreateImage CreateImage = nullptr;
    PFN_vkDestroyImage DestroyImage = nullptr;
    PFN_vkGetImageMemoryRequirements GetImageMemoryRequirements = nullptr;
    PFN_vkGetImageMemoryRequirements2 GetImageMemoryRequirements2 = nullptr;
    PFN_vkBindImageMemory BindImageMemory = nullptr;
    PFN_vkCreateImageView CreateImageView = nullptr;
    PFN_vkDestroyImageView DestroyImageView = nullptr;
    PFN_vkCreateSampler CreateSampler = nullptr;
    PFN_vkDestroySampler DestroySampler = nullptr;
    PFN_vkCreateRenderPass CreateRenderPass = nullptr;
    PFN_vkDestroyRenderPass DestroyRenderPass = nullptr;
    PFN_vkCreateFramebuffer CreateFramebuffer = nullptr;
    PFN_vkDestroyFramebuffer DestroyFramebuffer = nullptr;
    PFN_vkAllocateMemory AllocateMemory = nullptr;
    PFN_vkFreeMemory FreeMemory = nullptr;
    PFN_vkBindBufferMemory BindBufferMemory = nullptr;
    PFN_vkMapMemory MapMemory = nullptr;
    PFN_vkUnmapMemory UnmapMemory = nullptr;

    // Swapchain device functions (optional, loaded when VK_KHR_swapchain is enabled)
    PFN_vkCreateSwapchainKHR CreateSwapchainKHR = nullptr;
    PFN_vkDestroySwapchainKHR DestroySwapchainKHR = nullptr;
    PFN_vkGetSwapchainImagesKHR GetSwapchainImagesKHR = nullptr;
    PFN_vkAcquireNextImageKHR AcquireNextImageKHR = nullptr;
    PFN_vkQueuePresentKHR QueuePresentKHR = nullptr;

    // Platform external handle export functions (loaded optionally when supported).
    void* GetMemoryHandleExt = nullptr;
    void* GetSemaphoreHandleExt = nullptr;

    bool loadGlobal();
    bool loadInstanceFns(VkInstance inst);
    bool loadDeviceFns(VkDevice dev);
};

// Shared headless Vulkan 1.1 Compute device (process-wide singleton) used by both
// the brush dab rasterizer and the DEVICE_LOCAL VRAM layer compositor so both pipelines
// share the exact same VkDevice, compute queue, and DEVICE_LOCAL VRAM buffers.
class VulkanComputeDevice {
public:
    static VulkanComputeDevice& instance();

    bool ensureInitialized();
    bool isReady() { return ensureInitialized(); }
    bool isReadyLocked() const { return ready_; }
    bool adoptExternalDevice(const ExternalVulkanDeviceDesc& desc);
    void detachExternalDevice(void* externalDevice);
    bool isExternalDeviceAdopted(void* externalDevice) const;
    uint64_t deviceGeneration() const { return deviceGeneration_; }
    std::string adapterDescription();

    using ResetHookFn = void (*)(void* owner, VulkanComputeDevice& dev);
    void registerResetHookLocked(void* owner, ResetHookFn fn);
    void unregisterResetHookLocked(void* owner);

    // Queue/device lock: callers acquire this mutex while recording & submitting work.
    std::mutex& mutex() { return mutex_; }
    const VkApi& vk() const { return vk_; }
    VkInstance instanceHandle() const { return instance_; }
    VkPhysicalDevice physicalDevice() const { return physDevice_; }
    uint32_t queueFamily() const { return queueFamily_; }
    VkDevice device() const { return device_; }
    VkQueue queue() const { return queue_; }
    VkCommandPool commandPool() const { return cmdPool_; }
    VkCommandBuffer cmdBuf() const { return cmdBuf_; }
    VkFence fence() const { return fence_; }
    bool supportsSwapchain() const { return swapchainSupported_; }

    uint32_t findMemoryType(uint32_t typeBits, VkMemoryPropertyFlags required) const;
    void destroyBuffer(VkBuf& b);
    bool allocateBuffer(VkBuf& out, VkDeviceSize size, VkBufferUsageFlags usage,
                        VkMemoryPropertyFlags preferred, VkMemoryPropertyFlags fallback,
                        bool mapIt);
    bool ensureHostBuffer(VkBuf& b, VkDeviceSize needed, VkBufferUsageFlags usage,
                          bool preferCached, bool& grew);
    bool ensureDeviceBuffer(VkBuf& b, VkDeviceSize needed, VkDeviceSize minInitial,
                            VkDeviceSize preserveBytes, bool& grew);
    bool submitAndWait();
    bool submitWithSemaphores(VkSemaphore waitSem, VkPipelineStageFlags waitStage,
                              VkSemaphore signalSem);

    // Tracks in-flight async fences (e.g. VulkanViewport swapchain frames) that read/write
    // shared compositor or stroke-mask SSBOs so any subsequent CPU mutation or buffer
    // reallocation waits for those reads to complete before overwriting/destroying memory.
    void trackSharedAsyncFenceLocked(VkFence fence);
    void untrackSharedAsyncFenceLocked(VkFence fence);
    void waitSharedAsyncFencesLocked();

    // Cross-platform external GPU interop (VK_KHR_external_memory/semaphore_win32 or _fd).
    bool supportsExternalInterop() const { return externalInteropSupported_; }
    const uint8_t* deviceUuid() const { return deviceUuid_; }
    uint32_t maxImageDimension2D() const { return maxImageDim2D_; }
    bool exportMemoryHandleLocked(VkDeviceMemory mem, int64_t& outHandle) const;
    bool exportSemaphoreHandleLocked(VkSemaphore sem, int64_t& outHandle) const;
    static void closeExportedHandle(int64_t handle);

    // Explicit deterministic teardown called by host before ExitProcess (outside DllMain).
    void shutdown();
    static bool isInitialized();

    // Called from Windows DllMain(DLL_PROCESS_DETACH) when the host process is terminating
    // so static Vulkan singletons skip vkDeviceWaitIdle/vkDestroyDevice/FreeLibrary under
    // the OS loader lock (where driver worker threads have already been terminated).
    static void markProcessTerminating();
    static bool isProcessTerminating();

private:
    VulkanComputeDevice() = default;
    ~VulkanComputeDevice();

    bool loadLibrary();
    bool initLocked();
    void shutdownLocked();

    std::mutex mutex_;
    bool initAttempted_ = false;
    bool ready_ = false;
    bool ownsDevice_ = true;
    uint64_t deviceGeneration_ = 1;
    bool externalInteropSupported_ = false;
    bool swapchainSupported_ = false;
    uint32_t maxImageDim2D_ = 0;
    uint8_t deviceUuid_[16] = {};
    void* lib_ = nullptr;
    VkApi vk_{};
    VkInstance instance_ = VK_NULL_HANDLE;
    VkPhysicalDevice physDevice_ = VK_NULL_HANDLE;
    VkPhysicalDeviceMemoryProperties memProps_{};
    uint32_t queueFamily_ = UINT32_MAX;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    VkCommandPool cmdPool_ = VK_NULL_HANDLE;
    VkCommandBuffer cmdBuf_ = VK_NULL_HANDLE;
    VkFence fence_ = VK_NULL_HANDLE;
    std::vector<VkFence> sharedAsyncFences_;
    struct ResetHook {
        void* owner = nullptr;
        ResetHookFn fn = nullptr;
    };
    std::vector<ResetHook> resetHooks_;
    std::string adapterDesc_;
};

} // namespace prisma

#endif // PRISMA_HAVE_VULKAN_COMPUTE

namespace prisma {

// Unconditional lifecycle hooks callable from prisma_native / desktop without needing
// PRISMA_HAVE_VULKAN_COMPUTE in public/consumer compile definitions.
bool adoptExternalVulkanDevice(const ExternalVulkanDeviceDesc& desc);
void detachExternalVulkanDevice(void* device);
bool isExternalVulkanDeviceAdopted(void* device);
void shutdownVulkanComputeEngine();
void markVulkanProcessTerminating();

} // namespace prisma

#endif // PRISMA_PAINT_RASTER_VULKANDEVICE_H
