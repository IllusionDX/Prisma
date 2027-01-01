#include "paint/raster/vulkancompositor.h"
#include "paint/document.h"

#if defined(PRISMA_HAVE_VULKAN_COMPUTE)

#include "paint/raster/vulkandevice.h"
#include "paint/raster/vulkanstrokepool.h"
#include "composite_tiles_spv.h"
#include "commit_stroke_spv.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <unordered_map>
#include <variant>

namespace prisma {

namespace {

constexpr VkDeviceSize kRgbaTileBytes = static_cast<VkDeviceSize>(kTileSize) * kTileSize * 4;
constexpr VkDeviceSize kMaskTileBytes = static_cast<VkDeviceSize>(kTileSize) * kTileSize * sizeof(float);
constexpr uint32_t kInvalidSlot = 0xFFFFFFFFu;

struct alignas(16) GpuLayerDesc {
    float opacity = 1.0f;
    uint32_t blendMode = 0;
    uint32_t clipped = 0;
    uint32_t visible = 1;
    uint32_t hasPreview = 0;
    uint32_t previewErase = 0;
    uint32_t previewColorRgba = 0;
    uint32_t pad0 = 0;
};
static_assert(sizeof(GpuLayerDesc) == 32, "GpuLayerDesc must match GLSL std430 32-byte layout");

struct alignas(16) GpuCompositeJob {
    uint32_t layerSlotOffset = 0;
    uint32_t previewMaskSlot = kInvalidSlot;
    uint32_t outTileSlot = 0;
    uint32_t validSizePacked = 0;
};
static_assert(sizeof(GpuCompositeJob) == 16, "GpuCompositeJob must match GLSL std430 16-byte layout");

struct GpuPushConstants {
    uint32_t jobCount = 0;
    uint32_t layerCount = 0;
    uint32_t premultiplyOut = 0;
};

struct alignas(16) GpuCommitJob {
    uint32_t layerTileSlot = 0;
    uint32_t strokeMaskSlot = 0;
    uint32_t pad0 = 0;
    uint32_t pad1 = 0;
};
static_assert(sizeof(GpuCommitJob) == 16, "GpuCommitJob must match GLSL std430 16-byte layout");

struct GpuCommitPushConstants {
    uint32_t jobCount = 0;
    uint32_t colorRgba = 0;
    uint32_t erase = 0;
    uint32_t pad0 = 0;
};

struct LayerTileKey {
    uint64_t layerId = 0;
    uint64_t tileKeyVal = 0;
    bool operator==(const LayerTileKey& o) const {
        return layerId == o.layerId && tileKeyVal == o.tileKeyVal;
    }
};

struct LayerTileKeyHash {
    size_t operator()(const LayerTileKey& k) const {
        const size_t h1 = std::hash<uint64_t>{}(k.layerId);
        const size_t h2 = std::hash<uint64_t>{}(k.tileKeyVal);
        return h1 ^ (h2 + 0x9e3779b97f4a7c15ull + (h1 << 6) + (h1 >> 2));
    }
};

struct CachedTileEntry {
    uint32_t vramSlot = kInvalidSlot;
    bool dirty = true;      // CPU is newer than VRAM -> upload before next GPU read
    bool gpuAhead = false;  // VRAM is newer than CPU -> sync lazily before CPU reads layer
};

} // namespace

struct VulkanLayerCompositor::Impl {
    bool initAttempted = false;
    bool ready = false;
    uint64_t deviceGen = 0;

    VkShaderModule shaderModule = VK_NULL_HANDLE;
    VkDescriptorSetLayout descSetLayout = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkDescriptorPool descPool = VK_NULL_HANDLE;
    VkDescriptorSet descSet = VK_NULL_HANDLE;

    // GPU->GPU stroke commit pipeline (commit_stroke.comp)
    VkShaderModule commitShaderModule = VK_NULL_HANDLE;
    VkDescriptorSetLayout commitDescSetLayout = VK_NULL_HANDLE;
    VkPipelineLayout commitPipelineLayout = VK_NULL_HANDLE;
    VkPipeline commitPipeline = VK_NULL_HANDLE;
    VkDescriptorSet commitDescSet = VK_NULL_HANDLE;

    VkBuf bufLayers{};          // HOST_VISIBLE GpuLayerDesc[]
    VkBuf bufJobs{};            // HOST_VISIBLE GpuCompositeJob[]
    VkBuf bufTileLayerSlots{};  // HOST_VISIBLE uint32_t[]
    VkBuf bufOps{};             // HOST_VISIBLE Document::CompositeOp[]
    VkBuf bufCommitJobs{};      // HOST_VISIBLE GpuCommitJob[]
    VkBuf bufLayerPoolDevice{}; // DEVICE_LOCAL VRAM pool of RGBA8 layer tiles (16 KB each)
    VkBuf bufFallbackMask{};    // DEVICE_LOCAL dummy/host-uploaded mask when preview isn't VRAM-resident
    VkBuf bufOutTilesDevice{};  // DEVICE_LOCAL VRAM pool of composited RGBA8 tiles (16 KB each)
    VkBuf bufStaging{};         // HOST_CACHED staging for incremental layer uploads & lazy readbacks
    VkBuffer boundStrokeMaskBuf = VK_NULL_HANDLE;
    VkBuffer commitBoundJobsBuf = VK_NULL_HANDLE;
    VkBuffer commitBoundMaskBuf = VK_NULL_HANDLE;
    VkBuffer commitBoundLayerBuf = VK_NULL_HANDLE;

    // Persistent VRAM cache mapping (layerId, tileKey) -> DEVICE_LOCAL slot.
    std::unordered_map<LayerTileKey, CachedTileEntry, LayerTileKeyHash> layerCache;
    uint32_t nextLayerSlot = 0;
    uint64_t gpuAheadCount = 0;

    // Shared direct GPU presentation surfaces (2 ping-pong external VkImages + binary semaphores)
    // so Avalonia can display slot A while the paint engine composites the next frame into slot B.
    struct PresentSlot {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkDeviceSize memorySize = 0;
        int32_t width = 0;
        int32_t height = 0;
        bool dedicated = true;
        bool needsFullPopulate = true;
        VkSemaphore renderCompleteSem = VK_NULL_HANDLE;
        VkSemaphore presentDoneSem = VK_NULL_HANDLE;
        std::unordered_map<uint64_t, TileCoord> carriedDirty;
    };
    PresentSlot presentSlots[VulkanLayerCompositor::kMaxPresentSlots];
    std::vector<VkBufferImageCopy> presentCopies;
    std::vector<TileCoord> mergedPresentDirty;

    // Reusable per-dispatch host scratch arrays.
    std::vector<GpuLayerDesc> hostLayers;
    std::vector<GpuCompositeJob> hostJobs;
    std::vector<uint32_t> hostLayerSlots;
    std::vector<Document::CompositeOp> hostOps;
    std::vector<TileCoord> lastJobCoords;
    std::vector<GpuCommitJob> hostCommitJobs;
    std::vector<StrokeMaskSlotInfo> scratchStrokeSlots;
    std::vector<uint32_t> pendingZeroSlots;

    struct PendingTileUpload {
        uint32_t vramSlot = 0;
        const uint8_t* pixels = nullptr;
    };
    std::vector<PendingTileUpload> pendingUploads;
    std::vector<VkBufferCopy> uploadCopies;
    std::vector<VkBufferCopy> readbackCopies;

    ~Impl() {
        if (VulkanComputeDevice::isProcessTerminating() || !VulkanComputeDevice::isInitialized()) {
            return;
        }
        auto& dev = VulkanComputeDevice::instance();
        std::lock_guard<std::mutex> lock(dev.mutex());
        dev.unregisterResetHookLocked(this);
        if (ready && dev.isReadyLocked() && deviceGen == dev.deviceGeneration()) {
            shutdownLocked(dev);
        }
    }

    static void onDeviceReset(void* owner, VulkanComputeDevice& dev) {
        static_cast<Impl*>(owner)->shutdownLocked(dev);
    }

    bool ensureReadyLocked(VulkanComputeDevice& dev) {
        if (initAttempted && deviceGen == dev.deviceGeneration()) return ready;
        if (deviceGen != 0 && deviceGen != dev.deviceGeneration()) {
            initAttempted = false;
            ready = false;
            deviceGen = 0;
            layerCache.clear();
            nextLayerSlot = 0;
            gpuAheadCount = 0;
        }
        initAttempted = true;
        deviceGen = dev.deviceGeneration();
        ready = initLocked(dev);
        if (ready) {
            dev.registerResetHookLocked(this, &Impl::onDeviceReset);
        } else {
            shutdownLocked(dev);
        }
        return ready;
    }

    bool initLocked(VulkanComputeDevice& dev) {
        const VkApi& vk = dev.vk();
        VkDevice device = dev.device();

        VkShaderModuleCreateInfo smInfo{};
        smInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        smInfo.codeSize = sizeof(kCompositeTilesSpv);
        smInfo.pCode = kCompositeTilesSpv;
        if (vk.CreateShaderModule(device, &smInfo, nullptr, &shaderModule) != VK_SUCCESS)
            return false;

        VkDescriptorSetLayoutBinding bindings[7]{};
        for (uint32_t i = 0; i < 7; ++i) {
            bindings[i].binding = i;
            bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            bindings[i].descriptorCount = 1;
            bindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        }
        VkDescriptorSetLayoutCreateInfo dslInfo{};
        dslInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        dslInfo.bindingCount = 7;
        dslInfo.pBindings = bindings;
        if (vk.CreateDescriptorSetLayout(device, &dslInfo, nullptr, &descSetLayout) != VK_SUCCESS)
            return false;

        VkPushConstantRange pcRange{};
        pcRange.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        pcRange.offset = 0;
        pcRange.size = sizeof(GpuPushConstants);

        VkPipelineLayoutCreateInfo plInfo{};
        plInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        plInfo.setLayoutCount = 1;
        plInfo.pSetLayouts = &descSetLayout;
        plInfo.pushConstantRangeCount = 1;
        plInfo.pPushConstantRanges = &pcRange;
        if (vk.CreatePipelineLayout(device, &plInfo, nullptr, &pipelineLayout) != VK_SUCCESS)
            return false;

        VkComputePipelineCreateInfo pipeInfo{};
        pipeInfo.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        pipeInfo.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        pipeInfo.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        pipeInfo.stage.module = shaderModule;
        pipeInfo.stage.pName = "main";
        pipeInfo.layout = pipelineLayout;
        if (vk.CreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipeInfo, nullptr, &pipeline) != VK_SUCCESS)
            return false;

        VkDescriptorPoolSize poolSize{};
        poolSize.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        poolSize.descriptorCount = 10; // 7 for composite + 3 for commit
        VkDescriptorPoolCreateInfo dpInfo{};
        dpInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        dpInfo.maxSets = 2;
        dpInfo.poolSizeCount = 1;
        dpInfo.pPoolSizes = &poolSize;
        if (vk.CreateDescriptorPool(device, &dpInfo, nullptr, &descPool) != VK_SUCCESS)
            return false;

        VkDescriptorSetAllocateInfo dsAlloc{};
        dsAlloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        dsAlloc.descriptorPool = descPool;
        dsAlloc.descriptorSetCount = 1;
        dsAlloc.pSetLayouts = &descSetLayout;
        if (vk.AllocateDescriptorSets(device, &dsAlloc, &descSet) != VK_SUCCESS)
            return false;

        // Build GPU->GPU stroke commit pipeline (commit_stroke.comp).
        VkShaderModuleCreateInfo csmInfo{};
        csmInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        csmInfo.codeSize = sizeof(kCommitStrokeSpv);
        csmInfo.pCode = kCommitStrokeSpv;
        if (vk.CreateShaderModule(device, &csmInfo, nullptr, &commitShaderModule) != VK_SUCCESS)
            return false;

        VkDescriptorSetLayoutBinding cBindings[3]{};
        for (uint32_t i = 0; i < 3; ++i) {
            cBindings[i].binding = i;
            cBindings[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            cBindings[i].descriptorCount = 1;
            cBindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        }
        VkDescriptorSetLayoutCreateInfo cdslInfo{};
        cdslInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        cdslInfo.bindingCount = 3;
        cdslInfo.pBindings = cBindings;
        if (vk.CreateDescriptorSetLayout(device, &cdslInfo, nullptr, &commitDescSetLayout) != VK_SUCCESS)
            return false;

        VkPushConstantRange cpcRange{};
        cpcRange.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        cpcRange.offset = 0;
        cpcRange.size = sizeof(GpuCommitPushConstants);

        VkPipelineLayoutCreateInfo cplInfo{};
        cplInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        cplInfo.setLayoutCount = 1;
        cplInfo.pSetLayouts = &commitDescSetLayout;
        cplInfo.pushConstantRangeCount = 1;
        cplInfo.pPushConstantRanges = &cpcRange;
        if (vk.CreatePipelineLayout(device, &cplInfo, nullptr, &commitPipelineLayout) != VK_SUCCESS)
            return false;

        VkComputePipelineCreateInfo cpipeInfo{};
        cpipeInfo.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        cpipeInfo.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        cpipeInfo.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        cpipeInfo.stage.module = commitShaderModule;
        cpipeInfo.stage.pName = "main";
        cpipeInfo.layout = commitPipelineLayout;
        if (vk.CreateComputePipelines(device, VK_NULL_HANDLE, 1, &cpipeInfo, nullptr, &commitPipeline) != VK_SUCCESS)
            return false;

        VkDescriptorSetAllocateInfo cdsAlloc{};
        cdsAlloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        cdsAlloc.descriptorPool = descPool;
        cdsAlloc.descriptorSetCount = 1;
        cdsAlloc.pSetLayouts = &commitDescSetLayout;
        if (vk.AllocateDescriptorSets(device, &cdsAlloc, &commitDescSet) != VK_SUCCESS)
            return false;

        // Ensure fallback mask buffer exists so binding 4 is always valid.
        bool dummy = false;
        if (!dev.ensureDeviceBuffer(bufFallbackMask, kMaskTileBytes, kMaskTileBytes, 0, dummy))
            return false;

        return true;
    }

    void updateCommitDescriptors(VulkanComputeDevice& dev, VkBuffer maskBuf) {
        if (commitBoundJobsBuf == bufCommitJobs.buffer &&
            commitBoundMaskBuf == maskBuf &&
            commitBoundLayerBuf == bufLayerPoolDevice.buffer) {
            return;
        }
        VkDescriptorBufferInfo infos[3] = {
            {bufCommitJobs.buffer, 0, VK_WHOLE_SIZE},
            {maskBuf, 0, VK_WHOLE_SIZE},
            {bufLayerPoolDevice.buffer, 0, VK_WHOLE_SIZE},
        };
        VkWriteDescriptorSet writes[3]{};
        for (uint32_t i = 0; i < 3; ++i) {
            writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[i].dstSet = commitDescSet;
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            writes[i].pBufferInfo = &infos[i];
        }
        dev.vk().UpdateDescriptorSets(dev.device(), 3, writes, 0, nullptr);
        commitBoundJobsBuf = bufCommitJobs.buffer;
        commitBoundMaskBuf = maskBuf;
        commitBoundLayerBuf = bufLayerPoolDevice.buffer;
    }

    void updateDescriptors(VulkanComputeDevice& dev, VkBuffer maskBuf) {
        VkDescriptorBufferInfo infos[7] = {
            {bufLayers.buffer, 0, VK_WHOLE_SIZE},
            {bufJobs.buffer, 0, VK_WHOLE_SIZE},
            {bufTileLayerSlots.buffer, 0, VK_WHOLE_SIZE},
            {bufLayerPoolDevice.buffer, 0, VK_WHOLE_SIZE},
            {maskBuf, 0, VK_WHOLE_SIZE},
            {bufOutTilesDevice.buffer, 0, VK_WHOLE_SIZE},
            {bufOps.buffer, 0, VK_WHOLE_SIZE},
        };
        VkWriteDescriptorSet writes[7]{};
        for (uint32_t i = 0; i < 7; ++i) {
            writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[i].dstSet = descSet;
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            writes[i].pBufferInfo = &infos[i];
        }
        dev.vk().UpdateDescriptorSets(dev.device(), 7, writes, 0, nullptr);
        boundStrokeMaskBuf = maskBuf;
    }

    void destroyPresentSlotLocked(VulkanComputeDevice& dev, PresentSlot& slot) {
        VkDevice device = dev.device();
        if (device == VK_NULL_HANDLE) return;
        const VkApi& vk = dev.vk();
        if (slot.renderCompleteSem != VK_NULL_HANDLE) {
            vk.DestroyVkSemaphore(device, slot.renderCompleteSem, nullptr);
            slot.renderCompleteSem = VK_NULL_HANDLE;
        }
        if (slot.presentDoneSem != VK_NULL_HANDLE) {
            vk.DestroyVkSemaphore(device, slot.presentDoneSem, nullptr);
            slot.presentDoneSem = VK_NULL_HANDLE;
        }
        if (slot.image != VK_NULL_HANDLE) {
            vk.DestroyImage(device, slot.image, nullptr);
            slot.image = VK_NULL_HANDLE;
        }
        if (slot.memory != VK_NULL_HANDLE) {
            vk.FreeMemory(device, slot.memory, nullptr);
            slot.memory = VK_NULL_HANDLE;
        }
        slot.memorySize = 0;
        slot.width = 0;
        slot.height = 0;
        slot.needsFullPopulate = true;
        slot.carriedDirty.clear();
    }

    void destroyPresentSurfaceLocked(VulkanComputeDevice& dev) {
        VkDevice device = dev.device();
        if (device == VK_NULL_HANDLE) return;
        const VkApi& vk = dev.vk();
        if (vk.DeviceWaitIdle) vk.DeviceWaitIdle(device);
        for (auto& slot : presentSlots) {
            destroyPresentSlotLocked(dev, slot);
        }
    }

    void shutdownLocked(VulkanComputeDevice& dev) {
        VkDevice device = dev.device();
        if (device == VK_NULL_HANDLE) return;
        const VkApi& vk = dev.vk();
        if (vk.DeviceWaitIdle) vk.DeviceWaitIdle(device);
        destroyPresentSurfaceLocked(dev);
        dev.destroyBuffer(bufLayers);
        dev.destroyBuffer(bufJobs);
        dev.destroyBuffer(bufTileLayerSlots);
        dev.destroyBuffer(bufOps);
        dev.destroyBuffer(bufCommitJobs);
        dev.destroyBuffer(bufLayerPoolDevice);
        dev.destroyBuffer(bufFallbackMask);
        dev.destroyBuffer(bufOutTilesDevice);
        dev.destroyBuffer(bufStaging);
        if (descPool != VK_NULL_HANDLE) { vk.DestroyDescriptorPool(device, descPool, nullptr); descPool = VK_NULL_HANDLE; }
        if (commitPipeline != VK_NULL_HANDLE) { vk.DestroyPipeline(device, commitPipeline, nullptr); commitPipeline = VK_NULL_HANDLE; }
        if (commitPipelineLayout != VK_NULL_HANDLE) { vk.DestroyPipelineLayout(device, commitPipelineLayout, nullptr); commitPipelineLayout = VK_NULL_HANDLE; }
        if (commitDescSetLayout != VK_NULL_HANDLE) { vk.DestroyDescriptorSetLayout(device, commitDescSetLayout, nullptr); commitDescSetLayout = VK_NULL_HANDLE; }
        if (commitShaderModule != VK_NULL_HANDLE) { vk.DestroyShaderModule(device, commitShaderModule, nullptr); commitShaderModule = VK_NULL_HANDLE; }
        if (pipeline != VK_NULL_HANDLE) { vk.DestroyPipeline(device, pipeline, nullptr); pipeline = VK_NULL_HANDLE; }
        if (pipelineLayout != VK_NULL_HANDLE) { vk.DestroyPipelineLayout(device, pipelineLayout, nullptr); pipelineLayout = VK_NULL_HANDLE; }
        if (descSetLayout != VK_NULL_HANDLE) { vk.DestroyDescriptorSetLayout(device, descSetLayout, nullptr); descSetLayout = VK_NULL_HANDLE; }
        if (shaderModule != VK_NULL_HANDLE) { vk.DestroyShaderModule(device, shaderModule, nullptr); shaderModule = VK_NULL_HANDLE; }
        boundStrokeMaskBuf = VK_NULL_HANDLE;
        commitBoundJobsBuf = VK_NULL_HANDLE;
        commitBoundMaskBuf = VK_NULL_HANDLE;
        commitBoundLayerBuf = VK_NULL_HANDLE;
        layerCache.clear();
        nextLayerSlot = 0;
        gpuAheadCount = 0;
        deviceGen = 0;
        initAttempted = false;
        ready = false;
    }
};

VulkanLayerCompositor::VulkanLayerCompositor() : impl_(std::make_unique<Impl>()) {}
VulkanLayerCompositor::~VulkanLayerCompositor() = default;

bool VulkanLayerCompositor::isAvailable() {
    return VulkanComputeDevice::instance().isReady();
}

void VulkanLayerCompositor::invalidateAll() {
    auto& dev = VulkanComputeDevice::instance();
    std::lock_guard<std::mutex> lock(dev.mutex());
    impl_->layerCache.clear();
    impl_->nextLayerSlot = 0;
    impl_->gpuAheadCount = 0;
}

void VulkanLayerCompositor::invalidateLayerTiles(uint64_t layerId,
                                                 const std::vector<uint64_t>& tileKeys) {
    if (layerId == 0 || tileKeys.empty()) return;
    auto& dev = VulkanComputeDevice::instance();
    std::lock_guard<std::mutex> lock(dev.mutex());
    for (uint64_t key : tileKeys) {
        auto it = impl_->layerCache.find(LayerTileKey{layerId, key});
        if (it != impl_->layerCache.end()) {
            it->second.dirty = true;
            if (it->second.gpuAhead) {
                it->second.gpuAhead = false;
                if (impl_->gpuAheadCount > 0) --impl_->gpuAheadCount;
            }
        }
    }
}

void VulkanLayerCompositor::invalidateLayer(uint64_t layerId) {
    if (layerId == 0) return;
    auto& dev = VulkanComputeDevice::instance();
    std::lock_guard<std::mutex> lock(dev.mutex());
    for (auto& [k, entry] : impl_->layerCache) {
        if (k.layerId == layerId) {
            entry.dirty = true;
            if (entry.gpuAhead) {
                entry.gpuAhead = false;
                if (impl_->gpuAheadCount > 0) --impl_->gpuAheadCount;
            }
        }
    }
}

bool VulkanLayerCompositor::hasGpuAheadTiles() const {
    auto& dev = VulkanComputeDevice::instance();
    std::lock_guard<std::mutex> lock(dev.mutex());
    return impl_->gpuAheadCount > 0;
}

bool VulkanLayerCompositor::hasGpuAheadTiles(uint64_t layerId) const {
    if (layerId == 0) return false;
    auto& dev = VulkanComputeDevice::instance();
    std::lock_guard<std::mutex> lock(dev.mutex());
    if (impl_->gpuAheadCount == 0) return false;
    for (const auto& [k, entry] : impl_->layerCache) {
        if (k.layerId == layerId && entry.gpuAhead) return true;
    }
    return false;
}

void VulkanLayerCompositor::collectGpuAheadTileKeys(uint64_t layerId,
                                                    std::vector<uint64_t>& outKeys) const {
    outKeys.clear();
    if (layerId == 0) return;
    auto& dev = VulkanComputeDevice::instance();
    std::lock_guard<std::mutex> lock(dev.mutex());
    if (impl_->gpuAheadCount == 0) return;
    for (const auto& [k, entry] : impl_->layerCache) {
        if (k.layerId == layerId && entry.gpuAhead) {
            outKeys.push_back(k.tileKeyVal);
        }
    }
}

bool VulkanLayerCompositor::collectResidentStrokeTiles(const VulkanStrokePool* strokePool,
                                                       std::vector<TileCoord>& outCoords) const {
    outCoords.clear();
    if (!strokePool) return false;
    auto& dev = VulkanComputeDevice::instance();
    std::lock_guard<std::mutex> lock(dev.mutex());
    if (!strokePool->isActiveLocked()) return false;
    impl_->scratchStrokeSlots.clear();
    strokePool->collectSlotsLocked(impl_->scratchStrokeSlots);
    if (impl_->scratchStrokeSlots.empty()) return false;
    outCoords.reserve(impl_->scratchStrokeSlots.size());
    for (const auto& info : impl_->scratchStrokeSlots) {
        outCoords.push_back(info.coord);
    }
    return true;
}

bool VulkanLayerCompositor::commitResidentStroke(const VulkanStrokePool* strokePool,
                                                 uint64_t layerId,
                                                 const TileGrid<4, uint8_t>& hostGrid,
                                                 uint32_t colorRgba,
                                                 bool erase,
                                                 std::vector<TileCoord>& outCommittedCoords) {
    outCommittedCoords.clear();
    if (!strokePool || layerId == 0) return false;

    auto& dev = VulkanComputeDevice::instance();
    if (!dev.ensureInitialized()) return false;

    const auto t0 = std::chrono::steady_clock::now();
    std::lock_guard<std::mutex> lock(dev.mutex());
    dev.waitSharedAsyncFencesLocked();
    if (!impl_->ensureReadyLocked(dev)) return false;
    if (!strokePool->isActiveLocked()) return false;

    VkBuffer maskBuf = strokePool->deviceBufferLocked();
    if (maskBuf == VK_NULL_HANDLE) return false;

    impl_->scratchStrokeSlots.clear();
    strokePool->collectSlotsLocked(impl_->scratchStrokeSlots);
    if (impl_->scratchStrokeSlots.empty()) return false;

    impl_->hostCommitJobs.clear();
    impl_->pendingUploads.clear();
    impl_->pendingZeroSlots.clear();
    impl_->hostCommitJobs.reserve(impl_->scratchStrokeSlots.size());
    outCommittedCoords.reserve(impl_->scratchStrokeSlots.size());

    const uint32_t prevLayerSlots = impl_->nextLayerSlot;
    uint64_t uploads = 0;

    for (const StrokeMaskSlotInfo& info : impl_->scratchStrokeSlots) {
        const TileCoord tc = info.coord;
        const uint64_t tkey = tileKey(tc.x, tc.y);
        const LayerTileKey cacheKey{layerId, tkey};

        auto it = impl_->layerCache.find(cacheKey);
        const auto* hostTile = hostGrid.tile(tc.x, tc.y);

        if (erase) {
            // Erasing an empty tile that doesn't exist in VRAM or host RAM is a no-op.
            if (it == impl_->layerCache.end() && !hostTile) continue;
            if (it != impl_->layerCache.end() && it->second.dirty && !hostTile) continue;
        }

        uint32_t vramSlot = kInvalidSlot;
        if (it == impl_->layerCache.end()) {
            vramSlot = impl_->nextLayerSlot++;
            CachedTileEntry entry{};
            entry.vramSlot = vramSlot;
            entry.dirty = false;
            entry.gpuAhead = true;
            impl_->layerCache.emplace(cacheKey, entry);
            ++impl_->gpuAheadCount;

            if (hostTile) {
                impl_->pendingUploads.push_back({vramSlot, hostTile->data()});
                ++uploads;
            } else {
                impl_->pendingZeroSlots.push_back(vramSlot);
            }
        } else {
            vramSlot = it->second.vramSlot;
            if (it->second.dirty) {
                if (hostTile) {
                    impl_->pendingUploads.push_back({vramSlot, hostTile->data()});
                    ++uploads;
                } else {
                    impl_->pendingZeroSlots.push_back(vramSlot);
                }
                it->second.dirty = false;
            }
            if (!it->second.gpuAhead) {
                it->second.gpuAhead = true;
                ++impl_->gpuAheadCount;
            }
        }

        impl_->hostCommitJobs.push_back(GpuCommitJob{vramSlot, info.slot, 0u, 0u});
        outCommittedCoords.push_back(tc);
    }

    if (impl_->hostCommitJobs.empty()) {
        return true; // e.g., eraser over completely empty tiles
    }

    const uint32_t jobCount = static_cast<uint32_t>(impl_->hostCommitJobs.size());
    const VkDeviceSize jobBytes = static_cast<VkDeviceSize>(jobCount) * sizeof(GpuCommitJob);
    const VkDeviceSize neededLayerPoolBytes = std::max<VkDeviceSize>(1, impl_->nextLayerSlot) * kRgbaTileBytes;

    bool compositeDescDirty = false;
    bool commitJobsGrew = false;
    if (!dev.ensureHostBuffer(impl_->bufCommitJobs, jobBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                              false, commitJobsGrew) ||
        !dev.ensureDeviceBuffer(impl_->bufLayerPoolDevice, neededLayerPoolBytes, 1024 * kRgbaTileBytes,
                                static_cast<VkDeviceSize>(prevLayerSlots) * kRgbaTileBytes,
                                compositeDescDirty)) {
        return false;
    }
    if (compositeDescDirty) {
        // Force composite descriptors to rebind next time compositeTiles runs.
        impl_->boundStrokeMaskBuf = VK_NULL_HANDLE;
    }

    impl_->updateCommitDescriptors(dev, maskBuf);
    std::memcpy(impl_->bufCommitJobs.mapped, impl_->hostCommitJobs.data(), static_cast<size_t>(jobBytes));

    impl_->uploadCopies.clear();
    if (!impl_->pendingUploads.empty()) {
        const VkDeviceSize uploadBytes = static_cast<VkDeviceSize>(impl_->pendingUploads.size()) * kRgbaTileBytes;
        bool ignored = false;
        if (!dev.ensureHostBuffer(impl_->bufStaging, uploadBytes,
                                  VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                  /*preferCached=*/true, ignored)) {
            return false;
        }
        auto* stage = static_cast<uint8_t*>(impl_->bufStaging.mapped);
        impl_->uploadCopies.reserve(impl_->pendingUploads.size());
        for (size_t i = 0; i < impl_->pendingUploads.size(); ++i) {
            std::memcpy(stage + i * kRgbaTileBytes, impl_->pendingUploads[i].pixels, kRgbaTileBytes);
            impl_->uploadCopies.push_back(VkBufferCopy{
                static_cast<VkDeviceSize>(i) * kRgbaTileBytes,
                static_cast<VkDeviceSize>(impl_->pendingUploads[i].vramSlot) * kRgbaTileBytes,
                kRgbaTileBytes
            });
        }
    }

    const VkApi& vk = dev.vk();
    VkCommandBuffer cmd = dev.cmdBuf();
    if (vk.ResetCommandBuffer(cmd, 0) != VK_SUCCESS) return false;
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vk.BeginCommandBuffer(cmd, &bi) != VK_SUCCESS) return false;

    if (!impl_->pendingZeroSlots.empty()) {
        std::sort(impl_->pendingZeroSlots.begin(), impl_->pendingZeroSlots.end());
        uint32_t runStart = impl_->pendingZeroSlots[0];
        uint32_t runLen = 1u;
        for (size_t i = 1; i < impl_->pendingZeroSlots.size(); ++i) {
            if (impl_->pendingZeroSlots[i] == runStart + runLen) {
                ++runLen;
            } else {
                vk.CmdFillBuffer(cmd, impl_->bufLayerPoolDevice.buffer,
                                 static_cast<VkDeviceSize>(runStart) * kRgbaTileBytes,
                                 static_cast<VkDeviceSize>(runLen) * kRgbaTileBytes, 0u);
                runStart = impl_->pendingZeroSlots[i];
                runLen = 1u;
            }
        }
        vk.CmdFillBuffer(cmd, impl_->bufLayerPoolDevice.buffer,
                         static_cast<VkDeviceSize>(runStart) * kRgbaTileBytes,
                         static_cast<VkDeviceSize>(runLen) * kRgbaTileBytes, 0u);
    }
    if (!impl_->uploadCopies.empty()) {
        vk.CmdCopyBuffer(cmd, impl_->bufStaging.buffer, impl_->bufLayerPoolDevice.buffer,
                         static_cast<uint32_t>(impl_->uploadCopies.size()), impl_->uploadCopies.data());
    }
    if (!impl_->pendingZeroSlots.empty() || !impl_->uploadCopies.empty()) {
        VkMemoryBarrier b{};
        b.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        vk.CmdPipelineBarrier(cmd,
                              VK_PIPELINE_STAGE_TRANSFER_BIT,
                              VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                              0, 1, &b, 0, nullptr, 0, nullptr);
    }

    vk.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, impl_->commitPipeline);
    vk.CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, impl_->commitPipelineLayout,
                             0, 1, &impl_->commitDescSet, 0, nullptr);
    const GpuCommitPushConstants pc{jobCount, colorRgba, erase ? 1u : 0u, 0u};
    vk.CmdPushConstants(cmd, impl_->commitPipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT,
                        0, sizeof(GpuCommitPushConstants), &pc);
    vk.CmdDispatch(cmd, 8u, 8u, jobCount);

    if (vk.EndCommandBuffer(cmd) != VK_SUCCESS) return false;
    if (!dev.submitAndWait()) return false;

    const auto t1 = std::chrono::steady_clock::now();
    stats_.gpuCommits += 1;
    stats_.tilesCommitted += jobCount;
    stats_.tilesUploaded += uploads;
    stats_.lastCommitMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return true;
}

bool VulkanLayerCompositor::syncLayerTilesToHost(uint64_t layerId,
                                                 const std::vector<uint64_t>& onlyTileKeys,
                                                 TileGrid<4, uint8_t>& hostGrid) {
    if (layerId == 0) return true;
    auto& dev = VulkanComputeDevice::instance();
    std::lock_guard<std::mutex> lock(dev.mutex());
    if (!impl_->ready || impl_->gpuAheadCount == 0) return true;
    dev.waitSharedAsyncFencesLocked();

    struct SyncItem {
        uint64_t tileKeyVal = 0;
        uint32_t vramSlot = 0;
        CachedTileEntry* entry = nullptr;
    };
    std::vector<SyncItem> items;

    if (onlyTileKeys.empty()) {
        for (auto& [k, entry] : impl_->layerCache) {
            if (k.layerId == layerId && entry.gpuAhead) {
                items.push_back(SyncItem{k.tileKeyVal, entry.vramSlot, &entry});
            }
        }
    } else {
        items.reserve(onlyTileKeys.size());
        for (uint64_t tk : onlyTileKeys) {
            auto it = impl_->layerCache.find(LayerTileKey{layerId, tk});
            if (it != impl_->layerCache.end() && it->second.gpuAhead) {
                items.push_back(SyncItem{tk, it->second.vramSlot, &it->second});
            }
        }
    }

    if (items.empty()) return true;

    const VkDeviceSize readBytes = static_cast<VkDeviceSize>(items.size()) * kRgbaTileBytes;
    bool ignored = false;
    if (!dev.ensureHostBuffer(impl_->bufStaging, readBytes,
                              VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                              /*preferCached=*/true, ignored)) {
        return false;
    }

    impl_->readbackCopies.clear();
    impl_->readbackCopies.reserve(items.size());
    for (size_t i = 0; i < items.size(); ++i) {
        impl_->readbackCopies.push_back(VkBufferCopy{
            static_cast<VkDeviceSize>(items[i].vramSlot) * kRgbaTileBytes,
            static_cast<VkDeviceSize>(i) * kRgbaTileBytes,
            kRgbaTileBytes
        });
    }

    const VkApi& vk = dev.vk();
    VkCommandBuffer cmd = dev.cmdBuf();
    if (vk.ResetCommandBuffer(cmd, 0) != VK_SUCCESS) return false;
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vk.BeginCommandBuffer(cmd, &bi) != VK_SUCCESS) return false;

    VkMemoryBarrier b1{};
    b1.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    b1.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    b1.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    vk.CmdPipelineBarrier(cmd,
                          VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                          VK_PIPELINE_STAGE_TRANSFER_BIT,
                          0, 1, &b1, 0, nullptr, 0, nullptr);

    vk.CmdCopyBuffer(cmd, impl_->bufLayerPoolDevice.buffer, impl_->bufStaging.buffer,
                     static_cast<uint32_t>(impl_->readbackCopies.size()), impl_->readbackCopies.data());

    VkMemoryBarrier b2{};
    b2.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    b2.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b2.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vk.CmdPipelineBarrier(cmd,
                          VK_PIPELINE_STAGE_TRANSFER_BIT,
                          VK_PIPELINE_STAGE_HOST_BIT,
                          0, 1, &b2, 0, nullptr, 0, nullptr);

    if (vk.EndCommandBuffer(cmd) != VK_SUCCESS) return false;
    if (!dev.submitAndWait()) return false;

    const auto* stageBase = static_cast<const uint8_t*>(impl_->bufStaging.mapped);
    for (size_t i = 0; i < items.size(); ++i) {
        const int tx = keyTileX(items[i].tileKeyVal);
        const int ty = keyTileY(items[i].tileKeyVal);
        const uint8_t* src = stageBase + i * kRgbaTileBytes;
        const auto* words = reinterpret_cast<const uint32_t*>(src);
        bool any = false;
        for (size_t w = 0; w < 4096u; ++w) {
            if (words[w] != 0u) {
                any = true;
                break;
            }
        }
        if (any) {
            hostGrid.include(tx * kTileSize, ty * kTileSize);
            hostGrid.include((tx + 1) * kTileSize - 1, (ty + 1) * kTileSize - 1);
            auto& dst = hostGrid.ensureTile(tx, ty);
            std::memcpy(dst.data(), src, kRgbaTileBytes);
        } else {
            hostGrid.dropTile(tx, ty);
        }
        items[i].entry->gpuAhead = false;
        if (impl_->gpuAheadCount > 0) --impl_->gpuAheadCount;
    }

    stats_.lazyLayerSyncs += 1;
    stats_.lazyLayerTilesSynced += items.size();
    return true;
}

bool VulkanLayerCompositor::compositeTiles(const std::vector<Layer>& layers,
                                           const std::vector<TileCoord>& dirtyTiles,
                                           const StrokePreview* activePreview,
                                           TileGrid<4, uint8_t>& outComposite,
                                           bool readbackToHost) {
    if (dirtyTiles.empty() || layers.empty()) return true;

    auto& dev = VulkanComputeDevice::instance();
    if (!dev.ensureInitialized()) return false;

    const auto t0 = std::chrono::steady_clock::now();
    std::lock_guard<std::mutex> lock(dev.mutex());
    dev.waitSharedAsyncFencesLocked();
    if (!impl_->ensureReadyLocked(dev)) return false;

    const uint32_t layerCount = static_cast<uint32_t>(layers.size());
    const uint32_t jobCount = static_cast<uint32_t>(dirtyTiles.size());

    // Build per-layer metadata (tiny 32B/layer).
    impl_->hostLayers.resize(layerCount);
    for (uint32_t li = 0; li < layerCount; ++li) {
        const Layer& l = layers[li];
        GpuLayerDesc& d = impl_->hostLayers[li];
        d.opacity = (l.visible && l.opacity > 0.0f) ? l.opacity : 0.0f;
        d.blendMode = static_cast<uint32_t>(l.blend);
        d.clipped = (li > 0 && l.clipped) ? 1u : 0u;
        d.visible = l.visible ? 1u : 0u;
        d.hasPreview = (activePreview && activePreview->mask && activePreview->layer == int(li)) ? 1u : 0u;
        d.previewErase = (d.hasPreview && activePreview->erase) ? 1u : 0u;
        d.previewColorRgba = d.hasPreview ? activePreview->color : 0u;
        d.pad0 = 0u;
    }

    // Check if the live stroke preview is already resident in DEVICE_LOCAL VRAM!
    const VulkanStrokePool* strokePool =
        (activePreview && activePreview->mask && activePreview->gpuResidentMask)
            ? activePreview->gpuStrokePool
            : nullptr;
    const bool useResidentStrokeMask = strokePool && strokePool->isActiveLocked();
    VkBuffer activeMaskBuf = useResidentStrokeMask
                                 ? strokePool->deviceBufferLocked()
                                 : impl_->bufFallbackMask.buffer;

    // Resolve every dirty tile's resident layer VRAM slots (uploading ONLY dirty/new tiles!).
    impl_->hostJobs.resize(jobCount);
    impl_->hostLayerSlots.assign(static_cast<size_t>(jobCount) * layerCount, kInvalidSlot);
    impl_->pendingUploads.clear();
    impl_->lastJobCoords = dirtyTiles;

    const uint32_t prevLayerSlots = impl_->nextLayerSlot;
    uint64_t cacheHits = 0;
    uint64_t uploads = 0;

    // If preview is CPU-only (e.g. AVX2/Scalar backend with GPU compositor), upload touched mask tiles.
    std::vector<const float*> cpuPreviewUploads;
    if (activePreview && activePreview->mask && !useResidentStrokeMask) {
        cpuPreviewUploads.reserve(jobCount);
    }

    for (uint32_t ji = 0; ji < jobCount; ++ji) {
        const TileCoord tc = dirtyTiles[ji];
        const uint64_t tkey = tileKey(tc.x, tc.y);

        GpuCompositeJob& job = impl_->hostJobs[ji];
        job.layerSlotOffset = ji * layerCount;
        job.outTileSlot = ji;
        const int validCols = std::clamp(outComposite.width() - tc.x * kTileSize, 0, kTileSize);
        const int validRows = std::clamp(outComposite.height() - tc.y * kTileSize, 0, kTileSize);
        job.validSizePacked = static_cast<uint32_t>(validCols) | (static_cast<uint32_t>(validRows) << 16u);

        if (useResidentStrokeMask) {
            job.previewMaskSlot = strokePool->findSlotLocked(tc.x, tc.y);
        } else if (activePreview && activePreview->mask) {
            if (const TileGrid<1, float>::Tile* mt = activePreview->mask->tiles().tile(tc.x, tc.y)) {
                job.previewMaskSlot = static_cast<uint32_t>(cpuPreviewUploads.size());
                cpuPreviewUploads.push_back(mt->data());
            } else {
                job.previewMaskSlot = kInvalidSlot;
            }
        } else {
            job.previewMaskSlot = kInvalidSlot;
        }

        for (uint32_t li = 0; li < layerCount; ++li) {
            const Layer& l = layers[li];
            if (!l.visible || l.opacity <= 0.0f) continue;

            const uint64_t lid = l.id != 0 ? l.id : static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&l));
            const LayerTileKey cacheKey{lid, tkey};

            // If this tile was committed GPU->GPU directly into DEVICE_LOCAL VRAM,
            // VRAM already holds the authoritative pixels (even if hostGrid hasn't synced yet!).
            auto existingIt = impl_->layerCache.find(cacheKey);
            if (existingIt != impl_->layerCache.end() && existingIt->second.gpuAhead) {
                ++cacheHits;
                impl_->hostLayerSlots[job.layerSlotOffset + li] = existingIt->second.vramSlot;
                continue;
            }

            const auto* grid = std::get_if<TileGrid<4, uint8_t>>(&l.pixels.data());
            if (!grid) return false; // non-RGBA8 falls back cleanly to CPU
            const auto* tile = grid->tile(tc.x, tc.y);
            if (!tile) continue;

            auto [it, inserted] = impl_->layerCache.emplace(cacheKey, CachedTileEntry{});
            if (inserted) {
                it->second.vramSlot = impl_->nextLayerSlot++;
                it->second.dirty = true;
            }

            if (it->second.dirty) {
                impl_->pendingUploads.push_back({it->second.vramSlot, tile->data()});
                it->second.dirty = false;
                ++uploads;
            } else {
                ++cacheHits;
            }
            impl_->hostLayerSlots[job.layerSlotOffset + li] = it->second.vramSlot;
        }
    }

    const VkDeviceSize layerDescBytes = static_cast<VkDeviceSize>(layerCount) * sizeof(GpuLayerDesc);
    const VkDeviceSize jobBytes = static_cast<VkDeviceSize>(jobCount) * sizeof(GpuCompositeJob);
    const VkDeviceSize slotTableBytes = static_cast<VkDeviceSize>(impl_->hostLayerSlots.size()) * sizeof(uint32_t);
    const VkDeviceSize neededLayerPoolBytes = std::max<VkDeviceSize>(1, impl_->nextLayerSlot) * kRgbaTileBytes;
    const VkDeviceSize neededOutBytes = static_cast<VkDeviceSize>(jobCount) * kRgbaTileBytes;

    const int opMaxDepth = Document::buildCompositeProgram(layers, impl_->hostOps);
    if (opMaxDepth > 8) return false;
    const uint32_t opCount = static_cast<uint32_t>(impl_->hostOps.size());
    const VkDeviceSize opsBytes = std::max<VkDeviceSize>(1, opCount) * sizeof(Document::CompositeOp);

    bool descriptorsDirty = (activeMaskBuf != impl_->boundStrokeMaskBuf);
    if (!dev.ensureHostBuffer(impl_->bufLayers, layerDescBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, descriptorsDirty) ||
        !dev.ensureHostBuffer(impl_->bufJobs, jobBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, descriptorsDirty) ||
        !dev.ensureHostBuffer(impl_->bufTileLayerSlots, slotTableBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, descriptorsDirty) ||
        !dev.ensureHostBuffer(impl_->bufOps, opsBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, descriptorsDirty) ||
        !dev.ensureDeviceBuffer(impl_->bufLayerPoolDevice, neededLayerPoolBytes, 1024 * kRgbaTileBytes,
                                static_cast<VkDeviceSize>(prevLayerSlots) * kRgbaTileBytes, descriptorsDirty) ||
        !dev.ensureDeviceBuffer(impl_->bufOutTilesDevice, neededOutBytes, 512 * kRgbaTileBytes,
                                0, descriptorsDirty)) {
        return false;
    }

    if (!cpuPreviewUploads.empty()) {
        const VkDeviceSize maskNeeded = static_cast<VkDeviceSize>(cpuPreviewUploads.size()) * kMaskTileBytes;
        if (!dev.ensureDeviceBuffer(impl_->bufFallbackMask, maskNeeded, 64 * kMaskTileBytes, 0, descriptorsDirty))
            return false;
        activeMaskBuf = impl_->bufFallbackMask.buffer;
        if (activeMaskBuf != impl_->boundStrokeMaskBuf) descriptorsDirty = true;
    }

    if (descriptorsDirty) {
        impl_->updateDescriptors(dev, activeMaskBuf);
    }

    std::memcpy(impl_->bufLayers.mapped, impl_->hostLayers.data(), static_cast<size_t>(layerDescBytes));
    std::memcpy(impl_->bufJobs.mapped, impl_->hostJobs.data(), static_cast<size_t>(jobBytes));
    std::memcpy(impl_->bufTileLayerSlots.mapped, impl_->hostLayerSlots.data(), static_cast<size_t>(slotTableBytes));
    if (opCount > 0) {
        std::memcpy(impl_->bufOps.mapped, impl_->hostOps.data(), static_cast<size_t>(opCount) * sizeof(Document::CompositeOp));
    }

    // Size HOST_CACHED staging buffer to cover layer uploads + optional mask uploads + optional readback.
    const VkDeviceSize layerUploadBytes = static_cast<VkDeviceSize>(impl_->pendingUploads.size()) * kRgbaTileBytes;
    const VkDeviceSize maskUploadBytes = static_cast<VkDeviceSize>(cpuPreviewUploads.size()) * kMaskTileBytes;
    const VkDeviceSize readbackBytes = readbackToHost ? neededOutBytes : 0;
    const VkDeviceSize stagingNeeded = std::max(layerUploadBytes + maskUploadBytes, readbackBytes);
    if (stagingNeeded > 0) {
        bool ignored = false;
        if (!dev.ensureHostBuffer(impl_->bufStaging, stagingNeeded,
                                  VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                  /*preferCached=*/true, ignored)) {
            return false;
        }
    }

    impl_->uploadCopies.clear();
    if (!impl_->pendingUploads.empty()) {
        auto* stage = static_cast<uint8_t*>(impl_->bufStaging.mapped);
        impl_->uploadCopies.reserve(impl_->pendingUploads.size());
        for (size_t i = 0; i < impl_->pendingUploads.size(); ++i) {
            std::memcpy(stage + i * kRgbaTileBytes, impl_->pendingUploads[i].pixels, kRgbaTileBytes);
            impl_->uploadCopies.push_back(VkBufferCopy{
                static_cast<VkDeviceSize>(i) * kRgbaTileBytes,
                static_cast<VkDeviceSize>(impl_->pendingUploads[i].vramSlot) * kRgbaTileBytes,
                kRgbaTileBytes
            });
        }
    }
    if (!cpuPreviewUploads.empty()) {
        auto* stage = static_cast<uint8_t*>(impl_->bufStaging.mapped) + layerUploadBytes;
        for (size_t i = 0; i < cpuPreviewUploads.size(); ++i) {
            std::memcpy(stage + i * kMaskTileBytes, cpuPreviewUploads[i], kMaskTileBytes);
        }
    }

    const VkApi& vk = dev.vk();
    VkCommandBuffer cmd = dev.cmdBuf();
    if (vk.ResetCommandBuffer(cmd, 0) != VK_SUCCESS) return false;
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vk.BeginCommandBuffer(cmd, &bi) != VK_SUCCESS) return false;

    const bool hadUploads = !impl_->uploadCopies.empty() || !cpuPreviewUploads.empty();
    if (!impl_->uploadCopies.empty()) {
        vk.CmdCopyBuffer(cmd, impl_->bufStaging.buffer, impl_->bufLayerPoolDevice.buffer,
                         static_cast<uint32_t>(impl_->uploadCopies.size()), impl_->uploadCopies.data());
    }
    if (!cpuPreviewUploads.empty()) {
        VkBufferCopy mc{layerUploadBytes, 0, maskUploadBytes};
        vk.CmdCopyBuffer(cmd, impl_->bufStaging.buffer, impl_->bufFallbackMask.buffer, 1, &mc);
    }
    if (hadUploads) {
        VkMemoryBarrier b{};
        b.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vk.CmdPipelineBarrier(cmd,
                              VK_PIPELINE_STAGE_TRANSFER_BIT,
                              VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                              0, 1, &b, 0, nullptr, 0, nullptr);
    }

    // Dispatch Vulkan 1.1 Compute Layer Compositor: 8x8 threads/workgroup, (8, 8, jobCount) = 64x64/tile!
    vk.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, impl_->pipeline);
    vk.CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, impl_->pipelineLayout,
                             0, 1, &impl_->descSet, 0, nullptr);
    const GpuPushConstants pc{jobCount, opCount, 0u};
    vk.CmdPushConstants(cmd, impl_->pipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT,
                        0, sizeof(GpuPushConstants), &pc);
    vk.CmdDispatch(cmd, 8u, 8u, jobCount);

    if (readbackToHost) {
        VkMemoryBarrier b1{};
        b1.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        b1.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        b1.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        vk.CmdPipelineBarrier(cmd,
                              VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                              VK_PIPELINE_STAGE_TRANSFER_BIT,
                              0, 1, &b1, 0, nullptr, 0, nullptr);

        VkBufferCopy rc{0, 0, neededOutBytes};
        vk.CmdCopyBuffer(cmd, impl_->bufOutTilesDevice.buffer, impl_->bufStaging.buffer, 1, &rc);

        VkMemoryBarrier b2{};
        b2.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        b2.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b2.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vk.CmdPipelineBarrier(cmd,
                              VK_PIPELINE_STAGE_TRANSFER_BIT,
                              VK_PIPELINE_STAGE_HOST_BIT,
                              0, 1, &b2, 0, nullptr, 0, nullptr);
    }

    if (vk.EndCommandBuffer(cmd) != VK_SUCCESS) return false;
    if (!dev.submitAndWait()) return false;

    if (readbackToHost) {
        const auto* outBase = static_cast<const uint8_t*>(impl_->bufStaging.mapped);
        for (uint32_t ji = 0; ji < jobCount; ++ji) {
            const TileCoord tc = dirtyTiles[ji];
            const uint8_t* src = outBase + static_cast<size_t>(ji) * kRgbaTileBytes;
            bool any = false;
            const auto* words = reinterpret_cast<const uint32_t*>(src);
            for (size_t w = 0; w < 4096u; ++w) {
                if (words[w] != 0u) {
                    any = true;
                    break;
                }
            }
            if (any) {
                auto& dst = outComposite.ensureTile(tc.x, tc.y);
                std::memcpy(dst.data(), src, kRgbaTileBytes);
            } else {
                outComposite.dropTile(tc.x, tc.y);
            }
        }
        stats_.tilesReadback += jobCount;
    }

    const auto t1 = std::chrono::steady_clock::now();
    stats_.dispatches += 1;
    stats_.tilesComposited += jobCount;
    stats_.tilesUploaded += uploads;
    stats_.tilesCacheHit += cacheHits;
    stats_.lastDispatchMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return true;
}

bool VulkanLayerCompositor::readbackLastComposite(TileGrid<4, uint8_t>& outComposite) {
    auto& dev = VulkanComputeDevice::instance();
    std::lock_guard<std::mutex> lock(dev.mutex());
    if (!impl_->ready || impl_->lastJobCoords.empty()) return false;

    const uint32_t jobCount = static_cast<uint32_t>(impl_->lastJobCoords.size());
    const VkDeviceSize readBytes = static_cast<VkDeviceSize>(jobCount) * kRgbaTileBytes;
    bool ignored = false;
    if (!dev.ensureHostBuffer(impl_->bufStaging, readBytes,
                              VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                              /*preferCached=*/true, ignored)) {
        return false;
    }

    const VkApi& vk = dev.vk();
    VkCommandBuffer cmd = dev.cmdBuf();
    if (vk.ResetCommandBuffer(cmd, 0) != VK_SUCCESS) return false;
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vk.BeginCommandBuffer(cmd, &bi) != VK_SUCCESS) return false;

    VkMemoryBarrier b1{};
    b1.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    b1.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    b1.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    vk.CmdPipelineBarrier(cmd,
                          VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                          VK_PIPELINE_STAGE_TRANSFER_BIT,
                          0, 1, &b1, 0, nullptr, 0, nullptr);

    VkBufferCopy rc{0, 0, readBytes};
    vk.CmdCopyBuffer(cmd, impl_->bufOutTilesDevice.buffer, impl_->bufStaging.buffer, 1, &rc);

    VkMemoryBarrier b2{};
    b2.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    b2.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b2.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vk.CmdPipelineBarrier(cmd,
                          VK_PIPELINE_STAGE_TRANSFER_BIT,
                          VK_PIPELINE_STAGE_HOST_BIT,
                          0, 1, &b2, 0, nullptr, 0, nullptr);

    if (vk.EndCommandBuffer(cmd) != VK_SUCCESS) return false;
    if (!dev.submitAndWait()) return false;

    const auto* outBase = static_cast<const uint8_t*>(impl_->bufStaging.mapped);
    for (uint32_t ji = 0; ji < jobCount; ++ji) {
        const TileCoord tc = impl_->lastJobCoords[ji];
        const uint8_t* src = outBase + static_cast<size_t>(ji) * kRgbaTileBytes;
        bool any = false;
        const auto* words = reinterpret_cast<const uint32_t*>(src);
        for (size_t w = 0; w < 4096u; ++w) {
            if (words[w] != 0u) {
                any = true;
                break;
            }
        }
        if (any) {
            auto& dst = outComposite.ensureTile(tc.x, tc.y);
            std::memcpy(dst.data(), src, kRgbaTileBytes);
        } else {
            outComposite.dropTile(tc.x, tc.y);
        }
    }
    stats_.tilesReadback += jobCount;
    return true;
}

bool VulkanLayerCompositor::supportsDirectPresent() {
    auto& dev = VulkanComputeDevice::instance();
    if (!dev.ensureInitialized()) return false;
    return dev.supportsExternalInterop();
}

bool VulkanLayerCompositor::hasPresentSurface(int slotIndex) const {
    if (slotIndex < 0 || slotIndex >= kMaxPresentSlots) return false;
    auto& dev = VulkanComputeDevice::instance();
    std::lock_guard<std::mutex> lock(dev.mutex());
    return impl_->presentSlots[slotIndex].image != VK_NULL_HANDLE;
}

bool VulkanLayerCompositor::presentSurfaceNeedsFullPopulate(int slotIndex) const {
    if (slotIndex < 0 || slotIndex >= kMaxPresentSlots) return false;
    auto& dev = VulkanComputeDevice::instance();
    std::lock_guard<std::mutex> lock(dev.mutex());
    const auto& s = impl_->presentSlots[slotIndex];
    return s.image != VK_NULL_HANDLE && s.needsFullPopulate;
}

bool VulkanLayerCompositor::presentSurfaceHasCarriedDirty(int slotIndex) const {
    if (slotIndex < 0 || slotIndex >= kMaxPresentSlots) return false;
    auto& dev = VulkanComputeDevice::instance();
    std::lock_guard<std::mutex> lock(dev.mutex());
    return !impl_->presentSlots[slotIndex].carriedDirty.empty();
}

void VulkanLayerCompositor::markPresentSurfaceNeedsFullPopulate() {
    auto& dev = VulkanComputeDevice::instance();
    std::lock_guard<std::mutex> lock(dev.mutex());
    for (auto& s : impl_->presentSlots) {
        s.needsFullPopulate = true;
        s.carriedDirty.clear();
    }
}

void VulkanLayerCompositor::releasePresentSurface() {
    auto& dev = VulkanComputeDevice::instance();
    std::lock_guard<std::mutex> lock(dev.mutex());
    impl_->destroyPresentSurfaceLocked(dev);
}

bool VulkanLayerCompositor::ensurePresentSurface(int width, int height,
                                                 GpuPresentSurfaceInfo& outInfo,
                                                 int slotIndex) {
    outInfo = {};
    if (width <= 0 || height <= 0 || slotIndex < 0 || slotIndex >= kMaxPresentSlots) return false;

    auto& dev = VulkanComputeDevice::instance();
    if (!dev.ensureInitialized() || !dev.supportsExternalInterop()) return false;
    if (static_cast<uint32_t>(width) > dev.maxImageDimension2D() ||
        static_cast<uint32_t>(height) > dev.maxImageDimension2D()) {
        return false;
    }

    std::lock_guard<std::mutex> lock(dev.mutex());
    if (!impl_->ensureReadyLocked(dev)) return false;

    const VkApi& vk = dev.vk();
    VkDevice device = dev.device();

#if defined(_WIN32)
    constexpr VkExternalMemoryHandleTypeFlagBits kMemHandleType =
        VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
    constexpr VkExternalSemaphoreHandleTypeFlagBits kSemHandleType =
        VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT;
    constexpr GpuExternalHandleKind kKind = GpuExternalHandleKind::VulkanOpaqueWin32Nt;
#elif !defined(__APPLE__)
    constexpr VkExternalMemoryHandleTypeFlagBits kMemHandleType =
        VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
    constexpr VkExternalSemaphoreHandleTypeFlagBits kSemHandleType =
        VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT;
    constexpr GpuExternalHandleKind kKind = GpuExternalHandleKind::VulkanOpaquePosixFd;
#else
    return false;
#endif

    auto& slot = impl_->presentSlots[slotIndex];
    if (slot.image == VK_NULL_HANDLE || slot.width != width || slot.height != height) {
        if (vk.DeviceWaitIdle) vk.DeviceWaitIdle(device);
        impl_->destroyPresentSlotLocked(dev, slot);

        VkExternalMemoryImageCreateInfo extImgInfo{};
        extImgInfo.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO;
        extImgInfo.handleTypes = kMemHandleType;

        VkImageCreateInfo imgInfo{};
        imgInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        imgInfo.pNext = &extImgInfo;
        imgInfo.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
        imgInfo.imageType = VK_IMAGE_TYPE_2D;
        imgInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
        imgInfo.extent = {static_cast<uint32_t>(width), static_cast<uint32_t>(height), 1u};
        imgInfo.mipLevels = 1u;
        imgInfo.arrayLayers = 1u;
        imgInfo.samples = VK_SAMPLE_COUNT_1_BIT;
        imgInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        imgInfo.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                        VK_IMAGE_USAGE_SAMPLED_BIT |
                        VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                        VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        imgInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        imgInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

        if (vk.CreateImage(device, &imgInfo, nullptr, &slot.image) != VK_SUCCESS) {
            impl_->destroyPresentSlotLocked(dev, slot);
            return false;
        }

        VkMemoryRequirements memReq{};
        bool useDedicated = true;
        if (vk.GetImageMemoryRequirements2) {
            VkMemoryDedicatedRequirements dedReq{};
            dedReq.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS;
            VkMemoryRequirements2 req2{};
            req2.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2;
            req2.pNext = &dedReq;
            VkImageMemoryRequirementsInfo2 reqInfo{};
            reqInfo.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2;
            reqInfo.image = slot.image;
            vk.GetImageMemoryRequirements2(device, &reqInfo, &req2);
            memReq = req2.memoryRequirements;
            useDedicated = true;
        } else {
            vk.GetImageMemoryRequirements(device, slot.image, &memReq);
        }

        const uint32_t memIdx = dev.findMemoryType(memReq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (memIdx == UINT32_MAX) {
            impl_->destroyPresentSlotLocked(dev, slot);
            return false;
        }

        VkMemoryDedicatedAllocateInfo dedAlloc{};
        dedAlloc.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
        dedAlloc.image = slot.image;

        VkExportMemoryAllocateInfo exportAlloc{};
        exportAlloc.sType = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO;
        exportAlloc.pNext = useDedicated ? &dedAlloc : nullptr;
        exportAlloc.handleTypes = kMemHandleType;

        VkMemoryAllocateInfo allocInfo{};
        allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        allocInfo.pNext = &exportAlloc;
        allocInfo.allocationSize = memReq.size;
        allocInfo.memoryTypeIndex = memIdx;

        if (vk.AllocateMemory(device, &allocInfo, nullptr, &slot.memory) != VK_SUCCESS ||
            vk.BindImageMemory(device, slot.image, slot.memory, 0) != VK_SUCCESS) {
            impl_->destroyPresentSlotLocked(dev, slot);
            return false;
        }

        VkExportSemaphoreCreateInfo exportSem{};
        exportSem.sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO;
        exportSem.handleTypes = kSemHandleType;
        VkSemaphoreCreateInfo semInfo{};
        semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        semInfo.pNext = &exportSem;

        if (vk.CreateVkSemaphore(device, &semInfo, nullptr, &slot.renderCompleteSem) != VK_SUCCESS ||
            vk.CreateVkSemaphore(device, &semInfo, nullptr, &slot.presentDoneSem) != VK_SUCCESS) {
            impl_->destroyPresentSlotLocked(dev, slot);
            return false;
        }

        VkCommandBuffer cmd = dev.cmdBuf();
        if (vk.ResetCommandBuffer(cmd, 0) != VK_SUCCESS) {
            impl_->destroyPresentSlotLocked(dev, slot);
            return false;
        }
        VkCommandBufferBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (vk.BeginCommandBuffer(cmd, &bi) != VK_SUCCESS) {
            impl_->destroyPresentSlotLocked(dev, slot);
            return false;
        }

        VkImageSubresourceRange range{};
        range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        range.levelCount = 1u;
        range.layerCount = 1u;

        VkImageMemoryBarrier toDst{};
        toDst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        toDst.srcAccessMask = 0;
        toDst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        toDst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        toDst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        toDst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toDst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toDst.image = slot.image;
        toDst.subresourceRange = range;
        vk.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                              0, 0, nullptr, 0, nullptr, 1, &toDst);

        VkClearColorValue clearZero{};
        vk.CmdClearColorImage(cmd, slot.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                              &clearZero, 1, &range);

        VkImageMemoryBarrier toRead{};
        toRead.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        toRead.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        toRead.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        toRead.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        toRead.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        toRead.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toRead.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toRead.image = slot.image;
        toRead.subresourceRange = range;
        vk.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                              0, 0, nullptr, 0, nullptr, 1, &toRead);

        if (vk.EndCommandBuffer(cmd) != VK_SUCCESS || !dev.submitAndWait()) {
            impl_->destroyPresentSlotLocked(dev, slot);
            return false;
        }

        slot.memorySize = memReq.size;
        slot.width = width;
        slot.height = height;
        slot.dedicated = useDedicated;
        slot.needsFullPopulate = true;
        slot.carriedDirty.clear();
    }

    int64_t hImg = 0, hRenderSem = 0, hDoneSem = 0;
    if (!dev.exportMemoryHandleLocked(slot.memory, hImg) ||
        !dev.exportSemaphoreHandleLocked(slot.renderCompleteSem, hRenderSem) ||
        !dev.exportSemaphoreHandleLocked(slot.presentDoneSem, hDoneSem)) {
        VulkanComputeDevice::closeExportedHandle(hImg);
        VulkanComputeDevice::closeExportedHandle(hRenderSem);
        VulkanComputeDevice::closeExportedHandle(hDoneSem);
        return false;
    }

    outInfo.handleKind = kKind;
    outInfo.width = slot.width;
    outInfo.height = slot.height;
    outInfo.memorySize = static_cast<uint64_t>(slot.memorySize);
    outInfo.imageHandle = hImg;
    outInfo.renderCompleteSem = hRenderSem;
    outInfo.presentDoneSem = hDoneSem;
    outInfo.vkImageLayout = static_cast<int32_t>(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    outInfo.isDedicatedAllocation = slot.dedicated;
    std::memcpy(outInfo.deviceUuid, dev.deviceUuid(), sizeof(outInfo.deviceUuid));
    return true;
}

bool VulkanLayerCompositor::compositeToPresentSurface(const std::vector<Layer>& layers,
                                                      const std::vector<TileCoord>& dirtyTiles,
                                                      const StrokePreview* activePreview,
                                                      bool waitForPresentDone,
                                                      int slotIndex) {
    if (layers.empty() || slotIndex < 0 || slotIndex >= kMaxPresentSlots) return true;

    auto& dev = VulkanComputeDevice::instance();
    if (!dev.ensureInitialized()) return false;

    const auto t0 = std::chrono::steady_clock::now();
    std::lock_guard<std::mutex> lock(dev.mutex());
    if (!impl_->ensureReadyLocked(dev)) return false;

    auto& slot = impl_->presentSlots[slotIndex];
    if (slot.image == VK_NULL_HANDLE ||
        slot.renderCompleteSem == VK_NULL_HANDLE ||
        slot.presentDoneSem == VK_NULL_HANDLE) {
        return false;
    }

    // Merge current dirty tiles with any tiles carried over from the peer ping-pong slot.
    impl_->mergedPresentDirty.clear();
    if (slot.carriedDirty.empty()) {
        impl_->mergedPresentDirty.assign(dirtyTiles.begin(), dirtyTiles.end());
    } else {
        impl_->mergedPresentDirty.reserve(dirtyTiles.size() + slot.carriedDirty.size());
        for (const TileCoord& tc : dirtyTiles) {
            slot.carriedDirty.erase(tileKey(tc.x, tc.y));
            impl_->mergedPresentDirty.push_back(tc);
        }
        for (const auto& kv : slot.carriedDirty) {
            impl_->mergedPresentDirty.push_back(kv.second);
        }
        slot.carriedDirty.clear();
    }

    if (impl_->mergedPresentDirty.empty()) return true;

    // Record newly dirty tiles onto peer slots so they stay coherent on their next present.
    for (int peer = 0; peer < kMaxPresentSlots; ++peer) {
        if (peer == slotIndex) continue;
        auto& peerSlot = impl_->presentSlots[peer];
        if (peerSlot.image != VK_NULL_HANDLE && !peerSlot.needsFullPopulate) {
            for (const TileCoord& tc : dirtyTiles) {
                peerSlot.carriedDirty[tileKey(tc.x, tc.y)] = tc;
            }
        }
    }

    const uint32_t layerCount = static_cast<uint32_t>(layers.size());
    const uint32_t jobCount = static_cast<uint32_t>(impl_->mergedPresentDirty.size());

    impl_->hostLayers.resize(layerCount);
    for (uint32_t li = 0; li < layerCount; ++li) {
        const Layer& l = layers[li];
        GpuLayerDesc& d = impl_->hostLayers[li];
        d.opacity = (l.visible && l.opacity > 0.0f) ? l.opacity : 0.0f;
        d.blendMode = static_cast<uint32_t>(l.blend);
        d.clipped = (li > 0 && l.clipped) ? 1u : 0u;
        d.visible = l.visible ? 1u : 0u;
        d.hasPreview = (activePreview && activePreview->mask && activePreview->layer == int(li)) ? 1u : 0u;
        d.previewErase = (d.hasPreview && activePreview->erase) ? 1u : 0u;
        d.previewColorRgba = d.hasPreview ? activePreview->color : 0u;
        d.pad0 = 0u;
    }

    const VulkanStrokePool* strokePool =
        (activePreview && activePreview->mask && activePreview->gpuResidentMask)
            ? activePreview->gpuStrokePool
            : nullptr;
    const bool useResidentStrokeMask = strokePool && strokePool->isActiveLocked();
    VkBuffer activeMaskBuf = useResidentStrokeMask
                                 ? strokePool->deviceBufferLocked()
                                 : impl_->bufFallbackMask.buffer;

    impl_->hostJobs.resize(jobCount);
    impl_->hostLayerSlots.assign(static_cast<size_t>(jobCount) * layerCount, kInvalidSlot);
    impl_->pendingUploads.clear();
    impl_->presentCopies.clear();
    impl_->presentCopies.reserve(jobCount);

    const uint32_t prevLayerSlots = impl_->nextLayerSlot;
    uint64_t cacheHits = 0;
    uint64_t uploads = 0;

    std::vector<const float*> cpuPreviewUploads;
    if (activePreview && activePreview->mask && !useResidentStrokeMask) {
        cpuPreviewUploads.reserve(jobCount);
    }

    for (uint32_t ji = 0; ji < jobCount; ++ji) {
        const TileCoord tc = impl_->mergedPresentDirty[ji];
        const uint64_t tkey = tileKey(tc.x, tc.y);

        GpuCompositeJob& job = impl_->hostJobs[ji];
        job.layerSlotOffset = ji * layerCount;
        job.outTileSlot = ji;
        const int validCols = std::clamp(slot.width - tc.x * kTileSize, 0, kTileSize);
        const int validRows = std::clamp(slot.height - tc.y * kTileSize, 0, kTileSize);
        job.validSizePacked = static_cast<uint32_t>(validCols) | (static_cast<uint32_t>(validRows) << 16u);

        if (validCols > 0 && validRows > 0 && tc.x >= 0 && tc.y >= 0) {
            VkBufferImageCopy bic{};
            bic.bufferOffset = static_cast<VkDeviceSize>(ji) * kRgbaTileBytes;
            bic.bufferRowLength = static_cast<uint32_t>(kTileSize);
            bic.bufferImageHeight = static_cast<uint32_t>(kTileSize);
            bic.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            bic.imageSubresource.mipLevel = 0u;
            bic.imageSubresource.baseArrayLayer = 0u;
            bic.imageSubresource.layerCount = 1u;
            bic.imageOffset = {tc.x * kTileSize, tc.y * kTileSize, 0};
            bic.imageExtent = {static_cast<uint32_t>(validCols), static_cast<uint32_t>(validRows), 1u};
            impl_->presentCopies.push_back(bic);
        }

        if (useResidentStrokeMask) {
            job.previewMaskSlot = strokePool->findSlotLocked(tc.x, tc.y);
        } else if (activePreview && activePreview->mask) {
            if (const TileGrid<1, float>::Tile* mt = activePreview->mask->tiles().tile(tc.x, tc.y)) {
                job.previewMaskSlot = static_cast<uint32_t>(cpuPreviewUploads.size());
                cpuPreviewUploads.push_back(mt->data());
            } else {
                job.previewMaskSlot = kInvalidSlot;
            }
        } else {
            job.previewMaskSlot = kInvalidSlot;
        }

        for (uint32_t li = 0; li < layerCount; ++li) {
            const Layer& l = layers[li];
            if (!l.visible || l.opacity <= 0.0f) continue;

            const uint64_t lid = l.id != 0 ? l.id : static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&l));
            const LayerTileKey cacheKey{lid, tkey};

            auto existingIt = impl_->layerCache.find(cacheKey);
            if (existingIt != impl_->layerCache.end() && existingIt->second.gpuAhead) {
                ++cacheHits;
                impl_->hostLayerSlots[job.layerSlotOffset + li] = existingIt->second.vramSlot;
                continue;
            }

            const auto* grid = std::get_if<TileGrid<4, uint8_t>>(&l.pixels.data());
            if (!grid) return false;
            const auto* tile = grid->tile(tc.x, tc.y);
            if (!tile) continue;

            auto [it, inserted] = impl_->layerCache.emplace(cacheKey, CachedTileEntry{});
            if (inserted) {
                it->second.vramSlot = impl_->nextLayerSlot++;
                it->second.dirty = true;
            }
            if (it->second.dirty) {
                impl_->pendingUploads.push_back({it->second.vramSlot, tile->data()});
                it->second.dirty = false;
                ++uploads;
            } else {
                ++cacheHits;
            }
            impl_->hostLayerSlots[job.layerSlotOffset + li] = it->second.vramSlot;
        }
    }

    const VkDeviceSize layerDescBytes = static_cast<VkDeviceSize>(layerCount) * sizeof(GpuLayerDesc);
    const VkDeviceSize jobBytes = static_cast<VkDeviceSize>(jobCount) * sizeof(GpuCompositeJob);
    const VkDeviceSize slotTableBytes = static_cast<VkDeviceSize>(impl_->hostLayerSlots.size()) * sizeof(uint32_t);
    const VkDeviceSize neededLayerPoolBytes = std::max<VkDeviceSize>(1, impl_->nextLayerSlot) * kRgbaTileBytes;
    const VkDeviceSize neededOutBytes = static_cast<VkDeviceSize>(jobCount) * kRgbaTileBytes;

    const int opMaxDepth = Document::buildCompositeProgram(layers, impl_->hostOps);
    if (opMaxDepth > 8) return false;
    const uint32_t opCount = static_cast<uint32_t>(impl_->hostOps.size());
    const VkDeviceSize opsBytes = std::max<VkDeviceSize>(1, opCount) * sizeof(Document::CompositeOp);

    bool descriptorsDirty = (activeMaskBuf != impl_->boundStrokeMaskBuf);
    if (!dev.ensureHostBuffer(impl_->bufLayers, layerDescBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, descriptorsDirty) ||
        !dev.ensureHostBuffer(impl_->bufJobs, jobBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, descriptorsDirty) ||
        !dev.ensureHostBuffer(impl_->bufTileLayerSlots, slotTableBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, descriptorsDirty) ||
        !dev.ensureHostBuffer(impl_->bufOps, opsBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, descriptorsDirty) ||
        !dev.ensureDeviceBuffer(impl_->bufLayerPoolDevice, neededLayerPoolBytes, 1024 * kRgbaTileBytes,
                                static_cast<VkDeviceSize>(prevLayerSlots) * kRgbaTileBytes, descriptorsDirty) ||
        !dev.ensureDeviceBuffer(impl_->bufOutTilesDevice, neededOutBytes, 512 * kRgbaTileBytes,
                                0, descriptorsDirty)) {
        return false;
    }

    if (!cpuPreviewUploads.empty()) {
        const VkDeviceSize maskNeeded = static_cast<VkDeviceSize>(cpuPreviewUploads.size()) * kMaskTileBytes;
        if (!dev.ensureDeviceBuffer(impl_->bufFallbackMask, maskNeeded, 64 * kMaskTileBytes, 0, descriptorsDirty))
            return false;
        activeMaskBuf = impl_->bufFallbackMask.buffer;
        if (activeMaskBuf != impl_->boundStrokeMaskBuf) descriptorsDirty = true;
    }

    if (descriptorsDirty) {
        impl_->updateDescriptors(dev, activeMaskBuf);
    }

    std::memcpy(impl_->bufLayers.mapped, impl_->hostLayers.data(), static_cast<size_t>(layerDescBytes));
    std::memcpy(impl_->bufJobs.mapped, impl_->hostJobs.data(), static_cast<size_t>(jobBytes));
    std::memcpy(impl_->bufTileLayerSlots.mapped, impl_->hostLayerSlots.data(), static_cast<size_t>(slotTableBytes));
    if (opCount > 0) {
        std::memcpy(impl_->bufOps.mapped, impl_->hostOps.data(), static_cast<size_t>(opCount) * sizeof(Document::CompositeOp));
    }

    const VkDeviceSize layerUploadBytes = static_cast<VkDeviceSize>(impl_->pendingUploads.size()) * kRgbaTileBytes;
    const VkDeviceSize maskUploadBytes = static_cast<VkDeviceSize>(cpuPreviewUploads.size()) * kMaskTileBytes;
    const VkDeviceSize stagingNeeded = layerUploadBytes + maskUploadBytes;
    if (stagingNeeded > 0) {
        bool ignored = false;
        if (!dev.ensureHostBuffer(impl_->bufStaging, stagingNeeded,
                                  VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                  /*preferCached=*/true, ignored)) {
            return false;
        }
    }

    impl_->uploadCopies.clear();
    if (!impl_->pendingUploads.empty()) {
        auto* stage = static_cast<uint8_t*>(impl_->bufStaging.mapped);
        impl_->uploadCopies.reserve(impl_->pendingUploads.size());
        for (size_t i = 0; i < impl_->pendingUploads.size(); ++i) {
            std::memcpy(stage + i * kRgbaTileBytes, impl_->pendingUploads[i].pixels, kRgbaTileBytes);
            impl_->uploadCopies.push_back(VkBufferCopy{
                static_cast<VkDeviceSize>(i) * kRgbaTileBytes,
                static_cast<VkDeviceSize>(impl_->pendingUploads[i].vramSlot) * kRgbaTileBytes,
                kRgbaTileBytes
            });
        }
    }
    if (!cpuPreviewUploads.empty()) {
        auto* stage = static_cast<uint8_t*>(impl_->bufStaging.mapped) + layerUploadBytes;
        for (size_t i = 0; i < cpuPreviewUploads.size(); ++i) {
            std::memcpy(stage + i * kMaskTileBytes, cpuPreviewUploads[i], kMaskTileBytes);
        }
    }

    const VkApi& vk = dev.vk();
    VkCommandBuffer cmd = dev.cmdBuf();
    if (vk.ResetCommandBuffer(cmd, 0) != VK_SUCCESS) return false;
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vk.BeginCommandBuffer(cmd, &bi) != VK_SUCCESS) return false;

    const bool hadUploads = !impl_->uploadCopies.empty() || !cpuPreviewUploads.empty();
    if (!impl_->uploadCopies.empty()) {
        vk.CmdCopyBuffer(cmd, impl_->bufStaging.buffer, impl_->bufLayerPoolDevice.buffer,
                         static_cast<uint32_t>(impl_->uploadCopies.size()), impl_->uploadCopies.data());
    }
    if (!cpuPreviewUploads.empty()) {
        VkBufferCopy mc{layerUploadBytes, 0, maskUploadBytes};
        vk.CmdCopyBuffer(cmd, impl_->bufStaging.buffer, impl_->bufFallbackMask.buffer, 1, &mc);
    }
    if (hadUploads) {
        VkMemoryBarrier b{};
        b.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vk.CmdPipelineBarrier(cmd,
                              VK_PIPELINE_STAGE_TRANSFER_BIT,
                              VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                              0, 1, &b, 0, nullptr, 0, nullptr);
    }

    // 1) Composite dirty tiles into premultiplied RGBA8 in DEVICE_LOCAL bufOutTilesDevice.
    vk.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, impl_->pipeline);
    vk.CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, impl_->pipelineLayout,
                             0, 1, &impl_->descSet, 0, nullptr);
    const GpuPushConstants pc{jobCount, opCount, /*premultiplyOut=*/1u};
    vk.CmdPushConstants(cmd, impl_->pipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT,
                        0, sizeof(GpuPushConstants), &pc);
    vk.CmdDispatch(cmd, 8u, 8u, jobCount);

    // 2) Copy dirty tiles VRAM->VRAM directly into the shared external VkImage!
    VkMemoryBarrier bufBarrier{};
    bufBarrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    bufBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    bufBarrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

    VkImageSubresourceRange range{};
    range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    range.levelCount = 1u;
    range.layerCount = 1u;

    VkImageMemoryBarrier toDst{};
    toDst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toDst.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    toDst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toDst.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    toDst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toDst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toDst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toDst.image = slot.image;
    toDst.subresourceRange = range;

    vk.CmdPipelineBarrier(cmd,
                          VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                          VK_PIPELINE_STAGE_TRANSFER_BIT,
                          0, 1, &bufBarrier, 0, nullptr, 1, &toDst);

    if (!impl_->presentCopies.empty()) {
        vk.CmdCopyBufferToImage(cmd,
                                impl_->bufOutTilesDevice.buffer,
                                slot.image,
                                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                static_cast<uint32_t>(impl_->presentCopies.size()),
                                impl_->presentCopies.data());
    }

    VkImageMemoryBarrier toRead{};
    toRead.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toRead.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toRead.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    toRead.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toRead.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    toRead.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toRead.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toRead.image = slot.image;
    toRead.subresourceRange = range;

    vk.CmdPipelineBarrier(cmd,
                          VK_PIPELINE_STAGE_TRANSFER_BIT,
                          VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                          0, 0, nullptr, 0, nullptr, 1, &toRead);

    if (vk.EndCommandBuffer(cmd) != VK_SUCCESS) return false;
    if (!dev.submitWithSemaphores(waitForPresentDone ? slot.presentDoneSem : VK_NULL_HANDLE,
                                  VK_PIPELINE_STAGE_TRANSFER_BIT,
                                  slot.renderCompleteSem)) {
        return false;
    }

    slot.needsFullPopulate = false;

    const auto t1 = std::chrono::steady_clock::now();
    stats_.dispatches += 1;
    stats_.gpuPresents += 1;
    stats_.tilesComposited += jobCount;
    stats_.tilesPresented += impl_->presentCopies.size();
    stats_.tilesUploaded += uploads;
    stats_.tilesCacheHit += cacheHits;
    stats_.lastPresentMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return true;
}

bool VulkanLayerCompositor::recordUploadTilesIntoImageLocked(void* vkCmdBuf,
                                                             void* vkTargetImage,
                                                             int targetWidth,
                                                             int targetHeight,
                                                             int targetInitialLayout,
                                                             const TileGrid<4, uint8_t>& premulTiles,
                                                             const std::vector<TileCoord>& dirtyTiles) {
    if (!vkCmdBuf || !vkTargetImage || targetWidth <= 0 || targetHeight <= 0 || dirtyTiles.empty())
        return false;

    auto& dev = VulkanComputeDevice::instance();
    if (!dev.isReadyLocked()) return false;
    dev.waitSharedAsyncFencesLocked();

    const auto t0 = std::chrono::steady_clock::now();
    impl_->presentCopies.clear();
    impl_->presentCopies.reserve(dirtyTiles.size());
    uint32_t copyCount = 0;
    const VkDeviceSize uploadBytes = static_cast<VkDeviceSize>(dirtyTiles.size()) * kRgbaTileBytes;
    bool ignored = false;
    if (!dev.ensureHostBuffer(impl_->bufStaging, uploadBytes,
                              VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                              /*preferCached=*/false, ignored)) {
        return false;
    }
    auto* stage = static_cast<uint8_t*>(impl_->bufStaging.mapped);

    for (const TileCoord& tc : dirtyTiles) {
        const int validCols = std::clamp(targetWidth - tc.x * kTileSize, 0, kTileSize);
        const int validRows = std::clamp(targetHeight - tc.y * kTileSize, 0, kTileSize);
        if (validCols <= 0 || validRows <= 0 || tc.x < 0 || tc.y < 0) continue;

        uint8_t* dst = stage + static_cast<size_t>(copyCount) * kRgbaTileBytes;
        const TileGrid<4, uint8_t>::Tile* tile = premulTiles.tile(tc.x, tc.y);
        if (tile)
            std::memcpy(dst, tile->data(), static_cast<size_t>(kRgbaTileBytes));
        else
            std::memset(dst, 0, static_cast<size_t>(kRgbaTileBytes));

        VkBufferImageCopy bic{};
        bic.bufferOffset = static_cast<VkDeviceSize>(copyCount) * kRgbaTileBytes;
        bic.bufferRowLength = static_cast<uint32_t>(kTileSize);
        bic.bufferImageHeight = static_cast<uint32_t>(kTileSize);
        bic.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        bic.imageSubresource.mipLevel = 0u;
        bic.imageSubresource.baseArrayLayer = 0u;
        bic.imageSubresource.layerCount = 1u;
        bic.imageOffset = {tc.x * kTileSize, tc.y * kTileSize, 0};
        bic.imageExtent = {static_cast<uint32_t>(validCols), static_cast<uint32_t>(validRows), 1u};
        impl_->presentCopies.push_back(bic);
        ++copyCount;
    }
    if (impl_->presentCopies.empty()) return true;

    const VkApi& vk = dev.vk();
    VkCommandBuffer cmd = static_cast<VkCommandBuffer>(vkCmdBuf);
    VkImage targetImg = reinterpret_cast<VkImage>(vkTargetImage);

    VkImageSubresourceRange range{};
    range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    range.levelCount = 1u;
    range.layerCount = 1u;

    const VkImageLayout oldLayout = static_cast<VkImageLayout>(targetInitialLayout);
    VkImageMemoryBarrier toDst{};
    toDst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toDst.srcAccessMask = (oldLayout == VK_IMAGE_LAYOUT_UNDEFINED) ? 0u : VK_ACCESS_SHADER_READ_BIT;
    toDst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toDst.oldLayout = oldLayout;
    toDst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toDst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toDst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toDst.image = targetImg;
    toDst.subresourceRange = range;

    VkMemoryBarrier hostBarrier{};
    hostBarrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    hostBarrier.srcAccessMask = VK_ACCESS_HOST_WRITE_BIT;
    hostBarrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

    vk.CmdPipelineBarrier(cmd,
                          VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                              VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                          VK_PIPELINE_STAGE_TRANSFER_BIT,
                          0, 1, &hostBarrier, 0, nullptr, 1, &toDst);

    vk.CmdCopyBufferToImage(cmd, impl_->bufStaging.buffer, targetImg,
                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                            static_cast<uint32_t>(impl_->presentCopies.size()),
                            impl_->presentCopies.data());

    VkImageMemoryBarrier toFrag{};
    toFrag.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toFrag.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toFrag.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    toFrag.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toFrag.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    toFrag.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toFrag.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toFrag.image = targetImg;
    toFrag.subresourceRange = range;

    vk.CmdPipelineBarrier(cmd,
                          VK_PIPELINE_STAGE_TRANSFER_BIT,
                          VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                          0, 0, nullptr, 0, nullptr, 1, &toFrag);

    const auto t1 = std::chrono::steady_clock::now();
    stats_.dispatches += 1;
    stats_.gpuPresents += 1;
    stats_.tilesPresented += copyCount;
    stats_.lastPresentMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return true;
}

bool VulkanLayerCompositor::recordCompositeIntoImageLocked(void* vkCmdBuf,
                                                           void* vkTargetImage,
                                                           int targetWidth,
                                                           int targetHeight,
                                                           int targetInitialLayout,
                                                           const std::vector<Layer>& layers,
                                                           const std::vector<TileCoord>& dirtyTiles,
                                                           const StrokePreview* activePreview) {
    if (!vkCmdBuf || !vkTargetImage || targetWidth <= 0 || targetHeight <= 0 ||
        dirtyTiles.empty() || layers.empty()) {
        return false;
    }

    auto& dev = VulkanComputeDevice::instance();
    if (!dev.isReadyLocked()) return false;
    dev.waitSharedAsyncFencesLocked();
    if (!impl_->ensureReadyLocked(dev)) return false;

    const auto t0 = std::chrono::steady_clock::now();
    const uint32_t layerCount = static_cast<uint32_t>(layers.size());
    const uint32_t jobCount = static_cast<uint32_t>(dirtyTiles.size());

    impl_->hostLayers.resize(layerCount);
    for (uint32_t li = 0; li < layerCount; ++li) {
        const Layer& l = layers[li];
        GpuLayerDesc& d = impl_->hostLayers[li];
        d.opacity = (l.visible && l.opacity > 0.0f) ? l.opacity : 0.0f;
        d.blendMode = static_cast<uint32_t>(l.blend);
        d.clipped = (li > 0 && l.clipped) ? 1u : 0u;
        d.visible = l.visible ? 1u : 0u;
        d.hasPreview = (activePreview && activePreview->mask && activePreview->layer == int(li)) ? 1u : 0u;
        d.previewErase = (d.hasPreview && activePreview->erase) ? 1u : 0u;
        d.previewColorRgba = d.hasPreview ? activePreview->color : 0u;
        d.pad0 = 0u;
    }

    const VulkanStrokePool* strokePool =
        (activePreview && activePreview->mask && activePreview->gpuResidentMask)
            ? activePreview->gpuStrokePool
            : nullptr;
    const bool useResidentStrokeMask = strokePool && strokePool->isActiveLocked();
    VkBuffer activeMaskBuf = useResidentStrokeMask
                                 ? strokePool->deviceBufferLocked()
                                 : impl_->bufFallbackMask.buffer;

    impl_->hostJobs.resize(jobCount);
    impl_->hostLayerSlots.assign(static_cast<size_t>(jobCount) * layerCount, kInvalidSlot);
    impl_->pendingUploads.clear();
    impl_->presentCopies.clear();
    impl_->presentCopies.reserve(jobCount);

    const uint32_t prevLayerSlots = impl_->nextLayerSlot;
    uint64_t cacheHits = 0;
    uint64_t uploads = 0;

    std::vector<const float*> cpuPreviewUploads;
    if (activePreview && activePreview->mask && !useResidentStrokeMask) {
        cpuPreviewUploads.reserve(jobCount);
    }

    for (uint32_t ji = 0; ji < jobCount; ++ji) {
        const TileCoord tc = dirtyTiles[ji];
        const uint64_t tkey = tileKey(tc.x, tc.y);

        GpuCompositeJob& job = impl_->hostJobs[ji];
        job.layerSlotOffset = ji * layerCount;
        job.outTileSlot = ji;
        const int validCols = std::clamp(targetWidth - tc.x * kTileSize, 0, kTileSize);
        const int validRows = std::clamp(targetHeight - tc.y * kTileSize, 0, kTileSize);
        job.validSizePacked = static_cast<uint32_t>(validCols) | (static_cast<uint32_t>(validRows) << 16u);

        if (validCols > 0 && validRows > 0 && tc.x >= 0 && tc.y >= 0) {
            VkBufferImageCopy bic{};
            bic.bufferOffset = static_cast<VkDeviceSize>(ji) * kRgbaTileBytes;
            bic.bufferRowLength = static_cast<uint32_t>(kTileSize);
            bic.bufferImageHeight = static_cast<uint32_t>(kTileSize);
            bic.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            bic.imageSubresource.mipLevel = 0u;
            bic.imageSubresource.baseArrayLayer = 0u;
            bic.imageSubresource.layerCount = 1u;
            bic.imageOffset = {tc.x * kTileSize, tc.y * kTileSize, 0};
            bic.imageExtent = {static_cast<uint32_t>(validCols), static_cast<uint32_t>(validRows), 1u};
            impl_->presentCopies.push_back(bic);
        }

        if (useResidentStrokeMask) {
            job.previewMaskSlot = strokePool->findSlotLocked(tc.x, tc.y);
        } else if (activePreview && activePreview->mask) {
            if (const TileGrid<1, float>::Tile* mt = activePreview->mask->tiles().tile(tc.x, tc.y)) {
                job.previewMaskSlot = static_cast<uint32_t>(cpuPreviewUploads.size());
                cpuPreviewUploads.push_back(mt->data());
            } else {
                job.previewMaskSlot = kInvalidSlot;
            }
        } else {
            job.previewMaskSlot = kInvalidSlot;
        }

        for (uint32_t li = 0; li < layerCount; ++li) {
            const Layer& l = layers[li];
            if (!l.visible || l.opacity <= 0.0f) continue;

            const uint64_t lid = l.id != 0 ? l.id : static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&l));
            const LayerTileKey cacheKey{lid, tkey};

            auto existingIt = impl_->layerCache.find(cacheKey);
            if (existingIt != impl_->layerCache.end() && existingIt->second.gpuAhead) {
                ++cacheHits;
                impl_->hostLayerSlots[job.layerSlotOffset + li] = existingIt->second.vramSlot;
                continue;
            }

            const auto* grid = std::get_if<TileGrid<4, uint8_t>>(&l.pixels.data());
            if (!grid) return false;
            const auto* tile = grid->tile(tc.x, tc.y);
            if (!tile) continue;

            auto [it, inserted] = impl_->layerCache.emplace(cacheKey, CachedTileEntry{});
            if (inserted) {
                it->second.vramSlot = impl_->nextLayerSlot++;
                it->second.dirty = true;
            }
            if (it->second.dirty) {
                impl_->pendingUploads.push_back({it->second.vramSlot, tile->data()});
                it->second.dirty = false;
                ++uploads;
            } else {
                ++cacheHits;
            }
            impl_->hostLayerSlots[job.layerSlotOffset + li] = it->second.vramSlot;
        }
    }

    const VkDeviceSize layerDescBytes = static_cast<VkDeviceSize>(layerCount) * sizeof(GpuLayerDesc);
    const VkDeviceSize jobBytes = static_cast<VkDeviceSize>(jobCount) * sizeof(GpuCompositeJob);
    const VkDeviceSize slotTableBytes = static_cast<VkDeviceSize>(impl_->hostLayerSlots.size()) * sizeof(uint32_t);
    const VkDeviceSize neededLayerPoolBytes = std::max<VkDeviceSize>(1, impl_->nextLayerSlot) * kRgbaTileBytes;
    const VkDeviceSize neededOutBytes = static_cast<VkDeviceSize>(jobCount) * kRgbaTileBytes;

    const int opMaxDepth = Document::buildCompositeProgram(layers, impl_->hostOps);
    if (opMaxDepth > 8) return false;
    const uint32_t opCount = static_cast<uint32_t>(impl_->hostOps.size());
    const VkDeviceSize opsBytes = std::max<VkDeviceSize>(1, opCount) * sizeof(Document::CompositeOp);

    bool descriptorsDirty = (activeMaskBuf != impl_->boundStrokeMaskBuf);
    if (!dev.ensureHostBuffer(impl_->bufLayers, layerDescBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, descriptorsDirty) ||
        !dev.ensureHostBuffer(impl_->bufJobs, jobBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, descriptorsDirty) ||
        !dev.ensureHostBuffer(impl_->bufTileLayerSlots, slotTableBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, descriptorsDirty) ||
        !dev.ensureHostBuffer(impl_->bufOps, opsBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, descriptorsDirty) ||
        !dev.ensureDeviceBuffer(impl_->bufLayerPoolDevice, neededLayerPoolBytes, 1024 * kRgbaTileBytes,
                                static_cast<VkDeviceSize>(prevLayerSlots) * kRgbaTileBytes, descriptorsDirty) ||
        !dev.ensureDeviceBuffer(impl_->bufOutTilesDevice, neededOutBytes, 512 * kRgbaTileBytes,
                                0, descriptorsDirty)) {
        return false;
    }

    if (!cpuPreviewUploads.empty()) {
        const VkDeviceSize maskNeeded = static_cast<VkDeviceSize>(cpuPreviewUploads.size()) * kMaskTileBytes;
        if (!dev.ensureDeviceBuffer(impl_->bufFallbackMask, maskNeeded, 64 * kMaskTileBytes, 0, descriptorsDirty))
            return false;
        activeMaskBuf = impl_->bufFallbackMask.buffer;
        if (activeMaskBuf != impl_->boundStrokeMaskBuf) descriptorsDirty = true;
    }

    if (descriptorsDirty) {
        impl_->updateDescriptors(dev, activeMaskBuf);
    }

    std::memcpy(impl_->bufLayers.mapped, impl_->hostLayers.data(), static_cast<size_t>(layerDescBytes));
    std::memcpy(impl_->bufJobs.mapped, impl_->hostJobs.data(), static_cast<size_t>(jobBytes));
    std::memcpy(impl_->bufTileLayerSlots.mapped, impl_->hostLayerSlots.data(), static_cast<size_t>(slotTableBytes));
    if (opCount > 0) {
        std::memcpy(impl_->bufOps.mapped, impl_->hostOps.data(), static_cast<size_t>(opCount) * sizeof(Document::CompositeOp));
    }

    const VkDeviceSize layerUploadBytes = static_cast<VkDeviceSize>(impl_->pendingUploads.size()) * kRgbaTileBytes;
    const VkDeviceSize maskUploadBytes = static_cast<VkDeviceSize>(cpuPreviewUploads.size()) * kMaskTileBytes;
    const VkDeviceSize stagingNeeded = layerUploadBytes + maskUploadBytes;
    if (stagingNeeded > 0) {
        bool ignored = false;
        if (!dev.ensureHostBuffer(impl_->bufStaging, stagingNeeded,
                                  VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                  /*preferCached=*/true, ignored)) {
            return false;
        }
    }

    impl_->uploadCopies.clear();
    if (!impl_->pendingUploads.empty()) {
        auto* stage = static_cast<uint8_t*>(impl_->bufStaging.mapped);
        impl_->uploadCopies.reserve(impl_->pendingUploads.size());
        for (size_t i = 0; i < impl_->pendingUploads.size(); ++i) {
            std::memcpy(stage + i * kRgbaTileBytes, impl_->pendingUploads[i].pixels, kRgbaTileBytes);
            impl_->uploadCopies.push_back(VkBufferCopy{
                static_cast<VkDeviceSize>(i) * kRgbaTileBytes,
                static_cast<VkDeviceSize>(impl_->pendingUploads[i].vramSlot) * kRgbaTileBytes,
                kRgbaTileBytes
            });
        }
    }
    if (!cpuPreviewUploads.empty()) {
        auto* stage = static_cast<uint8_t*>(impl_->bufStaging.mapped) + layerUploadBytes;
        for (size_t i = 0; i < cpuPreviewUploads.size(); ++i) {
            std::memcpy(stage + i * kMaskTileBytes, cpuPreviewUploads[i], kMaskTileBytes);
        }
    }

    const VkApi& vk = dev.vk();
    VkCommandBuffer cmd = static_cast<VkCommandBuffer>(vkCmdBuf);
    VkImage targetImg = reinterpret_cast<VkImage>(vkTargetImage);

    const bool hadUploads = !impl_->uploadCopies.empty() || !cpuPreviewUploads.empty();
    if (!impl_->uploadCopies.empty()) {
        vk.CmdCopyBuffer(cmd, impl_->bufStaging.buffer, impl_->bufLayerPoolDevice.buffer,
                         static_cast<uint32_t>(impl_->uploadCopies.size()), impl_->uploadCopies.data());
    }
    if (!cpuPreviewUploads.empty()) {
        VkBufferCopy mc{layerUploadBytes, 0, maskUploadBytes};
        vk.CmdCopyBuffer(cmd, impl_->bufStaging.buffer, impl_->bufFallbackMask.buffer, 1, &mc);
    }
    if (hadUploads) {
        VkMemoryBarrier b{};
        b.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vk.CmdPipelineBarrier(cmd,
                              VK_PIPELINE_STAGE_TRANSFER_BIT,
                              VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                              0, 1, &b, 0, nullptr, 0, nullptr);
    }

    // 1) Composite dirty tiles into premultiplied RGBA8 in DEVICE_LOCAL bufOutTilesDevice.
    vk.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, impl_->pipeline);
    vk.CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, impl_->pipelineLayout,
                             0, 1, &impl_->descSet, 0, nullptr);
    const GpuPushConstants pc{jobCount, opCount, /*premultiplyOut=*/1u};
    vk.CmdPushConstants(cmd, impl_->pipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT,
                        0, sizeof(GpuPushConstants), &pc);
    vk.CmdDispatch(cmd, 8u, 8u, jobCount);

    // 2) Copy dirty tiles VRAM->VRAM into persistent viewport VkImage.
    VkMemoryBarrier bufBarrier{};
    bufBarrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    bufBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    bufBarrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

    VkImageSubresourceRange range{};
    range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    range.levelCount = 1u;
    range.layerCount = 1u;

    const VkImageLayout oldLayout = static_cast<VkImageLayout>(targetInitialLayout);
    VkImageMemoryBarrier toDst{};
    toDst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toDst.srcAccessMask = (oldLayout == VK_IMAGE_LAYOUT_UNDEFINED) ? 0u : VK_ACCESS_SHADER_READ_BIT;
    toDst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toDst.oldLayout = oldLayout;
    toDst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toDst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toDst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toDst.image = targetImg;
    toDst.subresourceRange = range;

    vk.CmdPipelineBarrier(cmd,
                          VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                          VK_PIPELINE_STAGE_TRANSFER_BIT,
                          0, 1, &bufBarrier, 0, nullptr, 1, &toDst);

    if (!impl_->presentCopies.empty()) {
        vk.CmdCopyBufferToImage(cmd,
                                impl_->bufOutTilesDevice.buffer,
                                targetImg,
                                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                static_cast<uint32_t>(impl_->presentCopies.size()),
                                impl_->presentCopies.data());
    }

    VkImageMemoryBarrier toFrag{};
    toFrag.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toFrag.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toFrag.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    toFrag.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toFrag.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    toFrag.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toFrag.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toFrag.image = targetImg;
    toFrag.subresourceRange = range;

    vk.CmdPipelineBarrier(cmd,
                          VK_PIPELINE_STAGE_TRANSFER_BIT,
                          VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                          0, 0, nullptr, 0, nullptr, 1, &toFrag);

    const auto t1 = std::chrono::steady_clock::now();
    stats_.dispatches += 1;
    stats_.gpuPresents += 1;
    stats_.tilesComposited += jobCount;
    stats_.tilesPresented += impl_->presentCopies.size();
    stats_.tilesUploaded += uploads;
    stats_.tilesCacheHit += cacheHits;
    stats_.lastPresentMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return true;
}

} // namespace prisma

#else

namespace prisma {

struct VulkanLayerCompositor::Impl {};

VulkanLayerCompositor::VulkanLayerCompositor() : impl_(std::make_unique<Impl>()) {}
VulkanLayerCompositor::~VulkanLayerCompositor() = default;
bool VulkanLayerCompositor::isAvailable() { return false; }
void VulkanLayerCompositor::invalidateAll() {}
void VulkanLayerCompositor::invalidateLayerTiles(uint64_t, const std::vector<uint64_t>&) {}
void VulkanLayerCompositor::invalidateLayer(uint64_t) {}
bool VulkanLayerCompositor::hasGpuAheadTiles() const { return false; }
bool VulkanLayerCompositor::hasGpuAheadTiles(uint64_t) const { return false; }
void VulkanLayerCompositor::collectGpuAheadTileKeys(uint64_t, std::vector<uint64_t>& outKeys) const { outKeys.clear(); }
bool VulkanLayerCompositor::collectResidentStrokeTiles(const VulkanStrokePool*, std::vector<TileCoord>& outCoords) const { outCoords.clear(); return false; }
bool VulkanLayerCompositor::commitResidentStroke(const VulkanStrokePool*, uint64_t, const TileGrid<4, uint8_t>&, uint32_t, bool,
                                                 std::vector<TileCoord>& outCoords) { outCoords.clear(); return false; }
bool VulkanLayerCompositor::syncLayerTilesToHost(uint64_t, const std::vector<uint64_t>&, TileGrid<4, uint8_t>&) { return false; }
bool VulkanLayerCompositor::compositeTiles(const std::vector<Layer>&, const std::vector<TileCoord>&,
                                           const StrokePreview*, TileGrid<4, uint8_t>&, bool) {
    return false;
}
bool VulkanLayerCompositor::readbackLastComposite(TileGrid<4, uint8_t>&) { return false; }
bool VulkanLayerCompositor::supportsDirectPresent() { return false; }
bool VulkanLayerCompositor::ensurePresentSurface(int, int, GpuPresentSurfaceInfo&, int) { return false; }
void VulkanLayerCompositor::releasePresentSurface() {}
bool VulkanLayerCompositor::hasPresentSurface(int) const { return false; }
bool VulkanLayerCompositor::presentSurfaceNeedsFullPopulate(int) const { return false; }
bool VulkanLayerCompositor::presentSurfaceHasCarriedDirty(int) const { return false; }
void VulkanLayerCompositor::markPresentSurfaceNeedsFullPopulate() {}
bool VulkanLayerCompositor::compositeToPresentSurface(const std::vector<Layer>&, const std::vector<TileCoord>&,
                                                      const StrokePreview*, bool, int) {
    return false;
}
bool VulkanLayerCompositor::recordCompositeIntoImageLocked(void*, void*, int, int, int,
                                                           const std::vector<Layer>&,
                                                           const std::vector<TileCoord>&,
                                                           const StrokePreview*) {
    return false;
}
bool VulkanLayerCompositor::recordUploadTilesIntoImageLocked(void*, void*, int, int, int,
                                                             const TileGrid<4, uint8_t>&,
                                                             const std::vector<TileCoord>&) {
    return false;
}

} // namespace prisma

#endif // PRISMA_HAVE_VULKAN_COMPUTE
