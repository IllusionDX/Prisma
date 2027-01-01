#include "paint/raster/rasterbackend.h"
#include "paint/raster/tilebinning.h"
#include "paint/raster/vulkandevice.h"
#include "paint/raster/vulkanstrokepool.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#if defined(PRISMA_HAVE_VULKAN_COMPUTE)

#include "round_dab_spv.h"

namespace prisma {

namespace {

std::atomic<bool> gStrokeShaderConstructed{false};

// Immutable process-wide compiled Vulkan 1.1 Compute shader/pipeline for round dabs.
// Shared read-only across all open documents and parallel threads; holds ZERO mutable
// stroke buffers or slot maps.
class VulkanStrokeShader {
public:
    static VulkanStrokeShader& instance() {
        static VulkanStrokeShader shader;
        gStrokeShaderConstructed.store(true, std::memory_order_release);
        return shader;
    }

    static bool isConstructed() {
        return gStrokeShaderConstructed.load(std::memory_order_acquire);
    }

    void shutdownExternalLocked(VulkanComputeDevice& dev) {
        shutdownLocked(dev);
    }

    bool ensureReady() {
        auto& dev = VulkanComputeDevice::instance();
        if (!dev.ensureInitialized()) return false;
        std::lock_guard<std::mutex> lock(dev.mutex());
        return ensureReadyLocked(dev);
    }

    bool ensureReadyLocked(VulkanComputeDevice& dev) {
        if (initAttempted_) return ready_;
        initAttempted_ = true;
        ready_ = initLocked(dev);
        if (!ready_) shutdownLocked(dev);
        return ready_;
    }

    bool isReady() { return ensureReady(); }
    bool isReadyLocked() const { return ready_; }
    VkDescriptorSetLayout descSetLayout() const { return descSetLayout_; }
    VkPipelineLayout pipelineLayout() const { return pipelineLayout_; }
    VkPipeline pipeline() const { return pipeline_; }

private:
    VulkanStrokeShader() {
        // Ensure VulkanComputeDevice singleton is constructed first so C++ atexit
        // always destroys VulkanStrokeShader before VulkanComputeDevice.
        (void)VulkanComputeDevice::instance();
    }

    ~VulkanStrokeShader() {
        if (VulkanComputeDevice::isProcessTerminating()) {
            return;
        }
        auto& dev = VulkanComputeDevice::instance();
        std::lock_guard<std::mutex> lock(dev.mutex());
        shutdownLocked(dev);
    }

    bool initLocked(VulkanComputeDevice& dev) {
        const VkApi& vk = dev.vk();
        VkDevice device = dev.device();

        VkShaderModuleCreateInfo smInfo{};
        smInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        smInfo.codeSize = sizeof(kRoundDabSpv);
        smInfo.pCode = kRoundDabSpv;
        if (vk.CreateShaderModule(device, &smInfo, nullptr, &shaderModule_) != VK_SUCCESS)
            return false;

        VkDescriptorSetLayoutBinding bindings[4]{};
        for (uint32_t i = 0; i < 4; ++i) {
            bindings[i].binding = i;
            bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            bindings[i].descriptorCount = 1;
            bindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        }
        VkDescriptorSetLayoutCreateInfo dslInfo{};
        dslInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        dslInfo.bindingCount = 4;
        dslInfo.pBindings = bindings;
        if (vk.CreateDescriptorSetLayout(device, &dslInfo, nullptr, &descSetLayout_) != VK_SUCCESS)
            return false;

        VkPushConstantRange pcRange{};
        pcRange.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        pcRange.offset = 0;
        pcRange.size = sizeof(uint32_t);

        VkPipelineLayoutCreateInfo plInfo{};
        plInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        plInfo.setLayoutCount = 1;
        plInfo.pSetLayouts = &descSetLayout_;
        plInfo.pushConstantRangeCount = 1;
        plInfo.pPushConstantRanges = &pcRange;
        if (vk.CreatePipelineLayout(device, &plInfo, nullptr, &pipelineLayout_) != VK_SUCCESS)
            return false;

        VkComputePipelineCreateInfo pipeInfo{};
        pipeInfo.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        pipeInfo.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        pipeInfo.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        pipeInfo.stage.module = shaderModule_;
        pipeInfo.stage.pName = "main";
        pipeInfo.layout = pipelineLayout_;
        if (vk.CreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipeInfo, nullptr, &pipeline_) != VK_SUCCESS)
            return false;

        return true;
    }

    void shutdownLocked(VulkanComputeDevice& dev) {
        VkDevice device = dev.device();
        if (device == VK_NULL_HANDLE) return;
        const VkApi& vk = dev.vk();
        if (vk.DeviceWaitIdle) vk.DeviceWaitIdle(device);
        if (pipeline_ != VK_NULL_HANDLE) { vk.DestroyPipeline(device, pipeline_, nullptr); pipeline_ = VK_NULL_HANDLE; }
        if (pipelineLayout_ != VK_NULL_HANDLE) { vk.DestroyPipelineLayout(device, pipelineLayout_, nullptr); pipelineLayout_ = VK_NULL_HANDLE; }
        if (descSetLayout_ != VK_NULL_HANDLE) { vk.DestroyDescriptorSetLayout(device, descSetLayout_, nullptr); descSetLayout_ = VK_NULL_HANDLE; }
        if (shaderModule_ != VK_NULL_HANDLE) { vk.DestroyShaderModule(device, shaderModule_, nullptr); shaderModule_ = VK_NULL_HANDLE; }
        ready_ = false;
    }

    bool initAttempted_ = false;
    bool ready_ = false;
    VkShaderModule shaderModule_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout descSetLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
};

// Per-engine / per-document GPU stroke pool.
// Owns its own VkDescriptorPool/Set, VRAM tile pool, staging buffers, and slot map so
// any number of open documents or parallel threads can paint on the GPU concurrently
// without colliding. Buffers are allocated lazily on first GPU dispatch and freed cleanly
// when the owning backend/document is destroyed.
class VulkanStrokePoolImpl final : public VulkanStrokePool {
public:
    static constexpr VkDeviceSize kTileBytes = kTileSize * kTileSize * sizeof(float);

    VulkanStrokePoolImpl() = default;

    ~VulkanStrokePoolImpl() override {
        if (VulkanComputeDevice::isProcessTerminating() || !VulkanComputeDevice::isInitialized()) {
            return;
        }
        auto& dev = VulkanComputeDevice::instance();
        std::lock_guard<std::mutex> lock(dev.mutex());
        destroyResourcesLocked(dev);
    }

    VulkanStrokePoolImpl(const VulkanStrokePoolImpl&) = delete;
    VulkanStrokePoolImpl& operator=(const VulkanStrokePoolImpl&) = delete;

    void beginStroke() {
        auto& dev = VulkanComputeDevice::instance();
        std::lock_guard<std::mutex> lock(dev.mutex());
        if (strokeActive_) {
            dev.waitSharedAsyncFencesLocked();
        }
        strokeActive_ = true;
        slotByTileKey_.clear();
        slotCoords_.clear();
        slotDirtyFlag_.clear();
        dirtySlots_.clear();
    }

    bool dispatchRoundDabs(const PreparedDab* dabs, size_t dabCount,
                           std::vector<TileJob>& jobs,
                           const std::vector<uint32_t>& dabIndices,
                           TileGrid<1, float>& grid,
                           bool residentMode,
                           bool& didReadback) {
        didReadback = false;
        auto& shader = VulkanStrokeShader::instance();
        if (!shader.ensureReady()) return false;

        auto& dev = VulkanComputeDevice::instance();
        std::lock_guard<std::mutex> lock(dev.mutex());
        if (!shader.isReadyLocked() || jobs.empty() || dabCount == 0 || dabIndices.empty())
            return false;
        if (!ensureDescriptorSetLocked(dev, shader))
            return false;

        dev.waitSharedAsyncFencesLocked();

        if (!residentMode) {
            slotByTileKey_.clear();
            slotCoords_.clear();
            slotDirtyFlag_.clear();
            dirtySlots_.clear();
        }

        newZeroSlots_.clear();
        newUploadSlots_.clear();
        const uint32_t prevSlotCount = static_cast<uint32_t>(slotCoords_.size());

        // Hybrid Auto CPU->GPU mid-stroke transition: if earlier small batches of this stroke
        // already painted tiles into CPU `grid`, seed ALL of those tiles into VRAM slots now
        // so both live GPU preview and GPU-resident stroke commit include 100% of the stroke.
        if (residentMode && prevSlotCount == 0 && !grid.empty()) {
            for (const auto& entry : grid.tiles()) {
                if (TileGrid<1, float>::tileIsZero(entry.second)) continue;
                const uint64_t key = entry.first;
                const uint32_t slot = static_cast<uint32_t>(slotCoords_.size());
                slotByTileKey_.emplace(key, slot);
                slotCoords_.push_back(TileCoord{keyTileX(key), keyTileY(key)});
                slotDirtyFlag_.push_back(1u);
                dirtySlots_.push_back(slot);
                newUploadSlots_.push_back({slot, entry.second.data()});
            }
        }

        for (TileJob& job : jobs) {
            const uint64_t key = tileKey(job.tx, job.ty);
            auto [it, inserted] = slotByTileKey_.emplace(key, static_cast<uint32_t>(slotCoords_.size()));
            const uint32_t slot = it->second;
            job.tileSlot = slot;

            if (inserted) {
                slotCoords_.push_back(TileCoord{job.tx, job.ty});
                slotDirtyFlag_.push_back(0u);
                if (const TileGrid<1, float>::Tile* existing = grid.tile(job.tx, job.ty)) {
                    newUploadSlots_.push_back({slot, existing->data()});
                } else {
                    newZeroSlots_.push_back(slot);
                }
            }

            if (slotDirtyFlag_[slot] == 0u) {
                slotDirtyFlag_[slot] = 1u;
                dirtySlots_.push_back(slot);
            }
        }

        const VkDeviceSize dabBytes = static_cast<VkDeviceSize>(dabCount * sizeof(PreparedDab));
        const VkDeviceSize jobBytes = static_cast<VkDeviceSize>(jobs.size() * sizeof(TileJob));
        const VkDeviceSize idxBytes = static_cast<VkDeviceSize>(dabIndices.size() * sizeof(uint32_t));
        const VkDeviceSize neededTileBytes = static_cast<VkDeviceSize>(slotCoords_.size()) * kTileBytes;

        bool descriptorsDirty = !descriptorsBound_;
        if (!dev.ensureHostBuffer(bufDabs_, dabBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, descriptorsDirty) ||
            !dev.ensureHostBuffer(bufJobs_, jobBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, descriptorsDirty) ||
            !dev.ensureHostBuffer(bufIndices_, idxBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, descriptorsDirty) ||
            !dev.ensureDeviceBuffer(bufTilesDevice_, neededTileBytes, 1024 * kTileBytes,
                                    static_cast<VkDeviceSize>(prevSlotCount) * kTileBytes, descriptorsDirty)) {
            return false;
        }
        if (descriptorsDirty) {
            updateDescriptorsLocked(dev);
        }

        std::memcpy(bufDabs_.mapped, dabs, static_cast<size_t>(dabBytes));
        std::memcpy(bufJobs_.mapped, jobs.data(), static_cast<size_t>(jobBytes));
        std::memcpy(bufIndices_.mapped, dabIndices.data(), static_cast<size_t>(idxBytes));

        const VkDeviceSize uploadBytes = static_cast<VkDeviceSize>(newUploadSlots_.size()) * kTileBytes;
        const VkDeviceSize readbackBytes = residentMode ? 0 : (static_cast<VkDeviceSize>(dirtySlots_.size()) * kTileBytes);
        const VkDeviceSize stagingNeeded = std::max(uploadBytes, readbackBytes);
        if (stagingNeeded > 0) {
            bool ignored = false;
            if (!dev.ensureHostBuffer(bufTileStaging_, stagingNeeded,
                                      VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                      /*preferCached=*/true, ignored)) {
                return false;
            }
        }

        uploadCopies_.clear();
        if (!newUploadSlots_.empty()) {
            auto* stagePtr = static_cast<uint8_t*>(bufTileStaging_.mapped);
            uploadCopies_.reserve(newUploadSlots_.size());
            for (size_t i = 0; i < newUploadSlots_.size(); ++i) {
                std::memcpy(stagePtr + i * kTileBytes, newUploadSlots_[i].hostPtr, kTileBytes);
                uploadCopies_.push_back(VkBufferCopy{
                    static_cast<VkDeviceSize>(i) * kTileBytes,
                    static_cast<VkDeviceSize>(newUploadSlots_[i].slot) * kTileBytes,
                    kTileBytes
                });
            }
        }

        const VkApi& vk = dev.vk();
        VkCommandBuffer cmd = dev.cmdBuf();
        if (vk.ResetCommandBuffer(cmd, 0) != VK_SUCCESS) return false;
        VkCommandBufferBeginInfo beginInfo{};
        beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (vk.BeginCommandBuffer(cmd, &beginInfo) != VK_SUCCESS) return false;

        const bool hadInitTransfers = !newZeroSlots_.empty() || !uploadCopies_.empty();
        if (!newZeroSlots_.empty()) {
            uint32_t runStart = newZeroSlots_[0];
            uint32_t runLen = 1;
            for (size_t i = 1; i < newZeroSlots_.size(); ++i) {
                if (newZeroSlots_[i] == runStart + runLen) {
                    ++runLen;
                } else {
                    vk.CmdFillBuffer(cmd, bufTilesDevice_.buffer,
                                     static_cast<VkDeviceSize>(runStart) * kTileBytes,
                                     static_cast<VkDeviceSize>(runLen) * kTileBytes, 0u);
                    runStart = newZeroSlots_[i];
                    runLen = 1;
                }
            }
            vk.CmdFillBuffer(cmd, bufTilesDevice_.buffer,
                             static_cast<VkDeviceSize>(runStart) * kTileBytes,
                             static_cast<VkDeviceSize>(runLen) * kTileBytes, 0u);
        }
        if (!uploadCopies_.empty()) {
            vk.CmdCopyBuffer(cmd, bufTileStaging_.buffer, bufTilesDevice_.buffer,
                             static_cast<uint32_t>(uploadCopies_.size()), uploadCopies_.data());
        }
        if (hadInitTransfers) {
            VkMemoryBarrier b{};
            b.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
            b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            vk.CmdPipelineBarrier(cmd,
                                  VK_PIPELINE_STAGE_TRANSFER_BIT,
                                  VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                  0, 1, &b, 0, nullptr, 0, nullptr);
        }

        vk.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, shader.pipeline());
        vk.CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, shader.pipelineLayout(),
                                 0, 1, &descSet_, 0, nullptr);

        const uint32_t jobCount = static_cast<uint32_t>(jobs.size());
        vk.CmdPushConstants(cmd, shader.pipelineLayout(), VK_SHADER_STAGE_COMPUTE_BIT,
                            0, sizeof(uint32_t), &jobCount);
        vk.CmdDispatch(cmd, 1u, 8u, jobCount);

        readbackCopies_.clear();
        if (!residentMode && !dirtySlots_.empty()) {
            VkMemoryBarrier b1{};
            b1.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
            b1.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            b1.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            vk.CmdPipelineBarrier(cmd,
                                  VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                  VK_PIPELINE_STAGE_TRANSFER_BIT,
                                  0, 1, &b1, 0, nullptr, 0, nullptr);

            readbackCopies_.reserve(dirtySlots_.size());
            for (size_t i = 0; i < dirtySlots_.size(); ++i) {
                readbackCopies_.push_back(VkBufferCopy{
                    static_cast<VkDeviceSize>(dirtySlots_[i]) * kTileBytes,
                    static_cast<VkDeviceSize>(i) * kTileBytes,
                    kTileBytes
                });
            }
            vk.CmdCopyBuffer(cmd, bufTilesDevice_.buffer, bufTileStaging_.buffer,
                             static_cast<uint32_t>(readbackCopies_.size()), readbackCopies_.data());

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

        if (!residentMode && !dirtySlots_.empty()) {
            copyStagingToGridLocked(grid);
            didReadback = true;
        }
        return true;
    }

    bool syncDirtySlotsToHost(TileGrid<1, float>& grid) {
        auto& dev = VulkanComputeDevice::instance();
        std::lock_guard<std::mutex> lock(dev.mutex());
        if (bufTilesDevice_.buffer == VK_NULL_HANDLE || dirtySlots_.empty()) return false;
        dev.waitSharedAsyncFencesLocked();

        const VkDeviceSize needed = static_cast<VkDeviceSize>(dirtySlots_.size()) * kTileBytes;
        bool ignored = false;
        if (!dev.ensureHostBuffer(bufTileStaging_, needed,
                                  VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                  /*preferCached=*/true, ignored)) {
            return false;
        }

        const VkApi& vk = dev.vk();
        VkCommandBuffer cmd = dev.cmdBuf();
        if (vk.ResetCommandBuffer(cmd, 0) != VK_SUCCESS) return false;
        VkCommandBufferBeginInfo beginInfo{};
        beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (vk.BeginCommandBuffer(cmd, &beginInfo) != VK_SUCCESS) return false;

        VkMemoryBarrier b1{};
        b1.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        b1.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        b1.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        vk.CmdPipelineBarrier(cmd,
                              VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                              VK_PIPELINE_STAGE_TRANSFER_BIT,
                              0, 1, &b1, 0, nullptr, 0, nullptr);

        readbackCopies_.clear();
        readbackCopies_.reserve(dirtySlots_.size());
        for (size_t i = 0; i < dirtySlots_.size(); ++i) {
            readbackCopies_.push_back(VkBufferCopy{
                static_cast<VkDeviceSize>(dirtySlots_[i]) * kTileBytes,
                static_cast<VkDeviceSize>(i) * kTileBytes,
                kTileBytes
            });
        }
        vk.CmdCopyBuffer(cmd, bufTilesDevice_.buffer, bufTileStaging_.buffer,
                         static_cast<uint32_t>(readbackCopies_.size()), readbackCopies_.data());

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

        copyStagingToGridLocked(grid);
        return true;
    }

    bool endStroke(TileGrid<1, float>& grid) {
        const bool synced = syncDirtySlotsToHost(grid);
        discardStroke();
        return synced;
    }

    void discardStroke() {
        auto& dev = VulkanComputeDevice::instance();
        std::lock_guard<std::mutex> lock(dev.mutex());
        if (strokeActive_) {
            dev.waitSharedAsyncFencesLocked();
        }
        strokeActive_ = false;
        slotByTileKey_.clear();
        slotCoords_.clear();
        slotDirtyFlag_.clear();
        dirtySlots_.clear();
    }

    // ---- VulkanStrokePool read-only VRAM view (caller holds VulkanComputeDevice::mutex()) ----
    VkBuffer deviceBufferLocked() const override { return bufTilesDevice_.buffer; }
    bool isActiveLocked() const override { return strokeActive_ && bufTilesDevice_.buffer != VK_NULL_HANDLE; }
    uint32_t findSlotLocked(int tx, int ty) const override {
        if (!strokeActive_) return 0xFFFFFFFFu;
        const auto it = slotByTileKey_.find(tileKey(tx, ty));
        return it == slotByTileKey_.end() ? 0xFFFFFFFFu : it->second;
    }
    void collectSlotsLocked(std::vector<StrokeMaskSlotInfo>& outSlots) const override {
        outSlots.clear();
        if (!strokeActive_) return;
        outSlots.reserve(slotCoords_.size());
        for (uint32_t slot = 0; slot < static_cast<uint32_t>(slotCoords_.size()); ++slot) {
            outSlots.push_back(StrokeMaskSlotInfo{slotCoords_[slot], slot});
        }
    }

private:
    struct PendingUpload {
        uint32_t slot = 0;
        const float* hostPtr = nullptr;
    };

    bool ensureDescriptorSetLocked(VulkanComputeDevice& dev, const VulkanStrokeShader& shader) {
        if (descSet_ != VK_NULL_HANDLE) return true;
        const VkApi& vk = dev.vk();
        VkDevice device = dev.device();

        VkDescriptorPoolSize poolSize{};
        poolSize.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        poolSize.descriptorCount = 4;
        VkDescriptorPoolCreateInfo dpInfo{};
        dpInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        dpInfo.maxSets = 1;
        dpInfo.poolSizeCount = 1;
        dpInfo.pPoolSizes = &poolSize;
        if (vk.CreateDescriptorPool(device, &dpInfo, nullptr, &descPool_) != VK_SUCCESS)
            return false;

        VkDescriptorSetLayout layout = shader.descSetLayout();
        VkDescriptorSetAllocateInfo dsAlloc{};
        dsAlloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        dsAlloc.descriptorPool = descPool_;
        dsAlloc.descriptorSetCount = 1;
        dsAlloc.pSetLayouts = &layout;
        if (vk.AllocateDescriptorSets(device, &dsAlloc, &descSet_) != VK_SUCCESS) {
            vk.DestroyDescriptorPool(device, descPool_, nullptr);
            descPool_ = VK_NULL_HANDLE;
            return false;
        }
        return true;
    }

    void updateDescriptorsLocked(VulkanComputeDevice& dev) {
        VkDescriptorBufferInfo infos[4] = {
            {bufDabs_.buffer, 0, VK_WHOLE_SIZE},
            {bufJobs_.buffer, 0, VK_WHOLE_SIZE},
            {bufIndices_.buffer, 0, VK_WHOLE_SIZE},
            {bufTilesDevice_.buffer, 0, VK_WHOLE_SIZE},
        };
        VkWriteDescriptorSet writes[4]{};
        for (uint32_t i = 0; i < 4; ++i) {
            writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[i].dstSet = descSet_;
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            writes[i].pBufferInfo = &infos[i];
        }
        dev.vk().UpdateDescriptorSets(dev.device(), 4, writes, 0, nullptr);
        descriptorsBound_ = true;
    }

    void copyStagingToGridLocked(TileGrid<1, float>& grid) {
        const auto* vals = static_cast<const float*>(bufTileStaging_.mapped);
        constexpr size_t kTileFloats = static_cast<size_t>(kTileSize) * kTileSize;
        for (size_t i = 0; i < dirtySlots_.size(); ++i) {
            const uint32_t slot = dirtySlots_[i];
            slotDirtyFlag_[slot] = 0u;
            const float* src = vals + i * kTileFloats;
            bool any = false;
            for (size_t w = 0; w < kTileFloats; ++w) {
                if (src[w] != 0.0f) {
                    any = true;
                    break;
                }
            }
            if (!any) continue;
            const TileCoord tc = slotCoords_[slot];
            auto& dstTile = grid.ensureTile(tc.x, tc.y);
            std::memcpy(dstTile.data(), src, kTileBytes);
        }
        dirtySlots_.clear();
    }

    void destroyResourcesLocked(VulkanComputeDevice& dev) {
        VkDevice device = dev.device();
        if (device == VK_NULL_HANDLE) return;
        const bool hadResources = descPool_ != VK_NULL_HANDLE ||
                                  bufDabs_.buffer != VK_NULL_HANDLE ||
                                  bufJobs_.buffer != VK_NULL_HANDLE ||
                                  bufIndices_.buffer != VK_NULL_HANDLE ||
                                  bufTilesDevice_.buffer != VK_NULL_HANDLE ||
                                  bufTileStaging_.buffer != VK_NULL_HANDLE;
        if (!hadResources) return;

        dev.waitSharedAsyncFencesLocked();
        dev.destroyBuffer(bufDabs_);
        dev.destroyBuffer(bufJobs_);
        dev.destroyBuffer(bufIndices_);
        dev.destroyBuffer(bufTilesDevice_);
        dev.destroyBuffer(bufTileStaging_);
        if (descPool_ != VK_NULL_HANDLE) {
            dev.vk().DestroyDescriptorPool(device, descPool_, nullptr);
            descPool_ = VK_NULL_HANDLE;
            descSet_ = VK_NULL_HANDLE;
        }
        descriptorsBound_ = false;
        strokeActive_ = false;
    }

    bool strokeActive_ = false;
    bool descriptorsBound_ = false;
    VkDescriptorPool descPool_ = VK_NULL_HANDLE;
    VkDescriptorSet descSet_ = VK_NULL_HANDLE;

    VkBuf bufDabs_{};
    VkBuf bufJobs_{};
    VkBuf bufIndices_{};
    VkBuf bufTilesDevice_{};
    VkBuf bufTileStaging_{};

    std::unordered_map<uint64_t, uint32_t> slotByTileKey_;
    std::vector<TileCoord> slotCoords_;
    std::vector<uint8_t> slotDirtyFlag_;
    std::vector<uint32_t> dirtySlots_;
    std::vector<uint32_t> newZeroSlots_;
    std::vector<PendingUpload> newUploadSlots_;
    std::vector<VkBufferCopy> uploadCopies_;
    std::vector<VkBufferCopy> readbackCopies_;
};

class VulkanComputeRasterBackend final : public BrushRasterBackend {
public:
    VulkanComputeRasterBackend()
        : deviceDesc_(VulkanComputeDevice::instance().adapterDescription()),
          cpuFallback_(cpuSupportsAvx2() ? createAvx2RasterBackend() : createScalarRasterBackend()) {}

    RasterBackendKind kind() const override { return RasterBackendKind::VulkanCompute; }
    const char* name() const override { return "Vulkan 1.1 Compute"; }
    std::string deviceName() const override { return deviceDesc_; }
    bool available() const override { return VulkanStrokeShader::instance().isReady(); }

    void beginStroke() override {
        inStroke_ = true;
        touchedInStroke_ = false;
        pool_.beginStroke();
    }

    IntRect stampRoundBatch(StrokeMask& mask, const PreparedDab* dabs, size_t count,
                            const DabTexture& texture) override {
        if (!mask.valid() || !dabs || count == 0) return {};

        if (texture.active() || !VulkanStrokeShader::instance().isReady()) {
            if (inStroke_ && touchedInStroke_) {
                syncToHost(mask);
                touchedInStroke_ = false;
            }
            const IntRect r = cpuFallback_->stampRoundBatch(mask, dabs, count, texture);
            stats_.totalBatches += 1;
            stats_.totalDabs += count;
            stats_.lastBatchMs = cpuFallback_->stats().lastBatchMs;
            return r;
        }

        const auto t0 = std::chrono::steady_clock::now();
        const IntRect dirty = binner_.bin(dabs, count);
        if (dirty.empty()) return dirty;

        mutableJobs_.assign(binner_.jobs().begin(), binner_.jobs().end());
        const auto& indices = binner_.dabIndices();
        if (mutableJobs_.empty()) return dirty;

        TileGrid<1, float>& grid = mask.mutableTiles();
        grid.include(dirty.x0, dirty.y0);
        grid.include(dirty.x1 - 1, dirty.y1 - 1);

        bool didReadback = false;
        if (!pool_.dispatchRoundDabs(
                dabs, count, mutableJobs_, indices, grid, /*residentMode=*/inStroke_, didReadback)) {
            if (inStroke_ && touchedInStroke_) {
                syncToHost(mask);
                touchedInStroke_ = false;
            }
            return cpuFallback_->stampRoundBatch(mask, dabs, count, texture);
        }

        if (inStroke_) touchedInStroke_ = true;
        mask.mergeBounds(dirty);
        const auto t1 = std::chrono::steady_clock::now();
        stats_.totalBatches += 1;
        stats_.totalDabs += count;
        stats_.totalTiles += mutableJobs_.size();
        stats_.gpuDispatches += 1;
        if (didReadback) stats_.gpuReadbacks += 1;
        stats_.lastBatchMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
        return dirty;
    }

    void syncToHost(StrokeMask& mask) override {
        if (!inStroke_ || !touchedInStroke_ || !mask.valid()) return;
        if (pool_.syncDirtySlotsToHost(mask.mutableTiles())) {
            stats_.gpuReadbacks += 1;
        }
    }

    void endStroke(StrokeMask& mask) override {
        if (!inStroke_) return;
        inStroke_ = false;
        const bool hadGpuTiles = touchedInStroke_;
        touchedInStroke_ = false;
        if (mask.valid() && pool_.endStroke(mask.mutableTiles()) && hadGpuTiles) {
            stats_.gpuReadbacks += 1;
        }
    }

    void discardStroke() override {
        if (!inStroke_) return;
        inStroke_ = false;
        touchedInStroke_ = false;
        pool_.discardStroke();
    }

    bool hasResidentGpuStrokeMask() const override {
        return inStroke_ && touchedInStroke_;
    }

    const VulkanStrokePool* residentGpuStrokePool() const override {
        return (inStroke_ && touchedInStroke_) ? &pool_ : nullptr;
    }

private:
    bool inStroke_ = false;
    bool touchedInStroke_ = false;
    std::string deviceDesc_;
    TileBinner binner_;
    std::vector<TileJob> mutableJobs_;
    VulkanStrokePoolImpl pool_;
    std::unique_ptr<BrushRasterBackend> cpuFallback_;
};

} // namespace

void vulkanStrokePipelineShutdownLocked(VulkanComputeDevice& dev) {
    if (!VulkanStrokeShader::isConstructed()) return;
    VulkanStrokeShader::instance().shutdownExternalLocked(dev);
}

bool probeVulkanCompute(std::string& outAdapterName) {
    auto& shader = VulkanStrokeShader::instance();
    const bool ok = shader.isReady();
    outAdapterName = VulkanComputeDevice::instance().adapterDescription();
    return ok;
}

std::unique_ptr<BrushRasterBackend> createVulkanComputeRasterBackend() {
    if (!VulkanStrokeShader::instance().isReady()) return nullptr;
    return std::make_unique<VulkanComputeRasterBackend>();
}

} // namespace prisma

#else

namespace prisma {

bool probeVulkanCompute(std::string& outAdapterName) {
    outAdapterName.clear();
    return false;
}

std::unique_ptr<BrushRasterBackend> createVulkanComputeRasterBackend() {
    return nullptr;
}

} // namespace prisma

#endif // PRISMA_HAVE_VULKAN_COMPUTE
