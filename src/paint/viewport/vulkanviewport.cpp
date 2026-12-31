#include "paint/viewport/canvasviewport.h"

#if defined(PRISMA_HAVE_VULKAN_COMPUTE)

#include "paint/document.h"
#include "paint/raster/vulkandevice.h"

#include "viewport_quad_frag_spv.h"
#include "viewport_quad_vert_spv.h"

#include <algorithm>
#include <array>
#include <chrono>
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
#elif !defined(__APPLE__)
#include <X11/Xlib.h>
#include <vulkan/vulkan_xlib.h>
#endif

namespace prisma {

namespace {

constexpr uint32_t kMaxFramesInFlight = 2;

struct alignas(16) ViewportPushConstants {
    float viewportW = 1.0f;
    float viewportH = 1.0f;
    float docW = 1.0f;
    float docH = 1.0f;
    float panX = 0.0f;
    float panY = 0.0f;
    float zoom = 1.0f;
    float dpr = 1.0f;
    float cursorX = 0.0f;
    float cursorY = 0.0f;
    float cursorRadius = 12.0f;
    uint32_t cursorKind = 0u;
    uint32_t hasSelection = 0u;
    float animTime = 0.0f;
    uint32_t tActive = 0u;
    int32_t tHoverHandle = -1;
    float tQuad01[4] = {};
    float tQuad23[4] = {};
    float tPivot[2] = {};
    float rotationRad = 0.0f;
    uint32_t flipFlags = 0u;
    float lineGuide[4] = {};
};
static_assert(sizeof(ViewportPushConstants) == 128, "Push constant layout must match viewport_quad.frag");

class VulkanViewport final : public ICanvasViewport {
public:
    ~VulkanViewport() override {
        shutdown();
    }

    bool initialize(void* nativeWindowHandle, void* nativeDisplayHandle,
                    int width, int height) override {
        if (!nativeWindowHandle) return false;

        auto& dev = VulkanComputeDevice::instance();
        if (!dev.ensureInitialized() || !dev.supportsSwapchain())
            return false;

        std::lock_guard<std::mutex> lock(dev.mutex());
        shutdownLocked(dev);

        width_ = std::max(0, width);
        height_ = std::max(0, height);

        if (!createSurfaceLocked(dev, nativeWindowHandle, nativeDisplayHandle))
            return false;

        VkBool32 presentSupported = VK_FALSE;
        if (dev.vk().GetPhysicalDeviceSurfaceSupportKHR(
                dev.physicalDevice(), dev.queueFamily(), surface_, &presentSupported) != VK_SUCCESS ||
            presentSupported != VK_TRUE) {
            shutdownLocked(dev);
            return false;
        }

        if (!createSharedResourcesLocked(dev)) {
            shutdownLocked(dev);
            return false;
        }

        if (width_ > 0 && height_ > 0) {
            if (!recreateSwapchainLocked(dev)) {
                shutdownLocked(dev);
                return false;
            }
        } else {
            swapchainDirty_ = true;
        }

        initialized_ = true;
        return true;
    }

    void resize(int width, int height) override {
        auto& dev = VulkanComputeDevice::instance();
        if (!dev.isReady()) return;
        std::lock_guard<std::mutex> lock(dev.mutex());
        const int w = std::max(0, width);
        const int h = std::max(0, height);
        if (w == width_ && h == height_) return;
        width_ = w;
        height_ = h;
        swapchainDirty_ = true;
    }

    void invalidateCanvas() override {
        auto& dev = VulkanComputeDevice::instance();
        if (!dev.isReady()) return;
        std::lock_guard<std::mutex> lock(dev.mutex());
        canvasNeedsFullPopulate_ = true;
    }

    bool present(Document& doc, const ViewportCamera& camera, const ViewportCursor& cursor) override {
        if (!initialized_ || !doc.valid()) return false;

        auto& dev = VulkanComputeDevice::instance();
        if (!dev.isReady()) return false;
        std::lock_guard<std::mutex> lock(dev.mutex());

        if (width_ <= 0 || height_ <= 0) {
            return true; // Minimized / zero-sized host window.
        }

        if (swapchain_ == VK_NULL_HANDLE || swapchainDirty_) {
            if (!recreateSwapchainLocked(dev)) {
                return false;
            }
        }

        const int docW = doc.width();
        const int docH = doc.height();
        if (canvasImage_ == VK_NULL_HANDLE || docW != canvasW_ || docH != canvasH_) {
            if (!recreateCanvasTextureLocked(dev, docW, docH)) {
                return false;
            }
        }

        const VkApi& vk = dev.vk();
        VkDevice device = dev.device();

        const uint32_t slot = frameIndex_ % kMaxFramesInFlight;
        const uint32_t otherSlot = 1u - slot;

        // 1) Wait ONLY for the frame-in-flight fence of this slot (N-2) before reusing its cmdBuf.
        if (vk.WaitForFences(device, 1, &inFlightFences_[slot], VK_TRUE, 2000000000ull) != VK_SUCCESS)
            return false;
        // This slot's fence is now signaled and is about to be reset; untrack it immediately so
        // waitSharedAsyncFencesLocked() can never wait on a freshly reset (unsubmitted) fence!
        dev.untrackSharedAsyncFenceLocked(inFlightFences_[slot]);

        // 2) If this frame needs to upload/dispatch dirty tiles through VulkanLayerCompositor's
        //    shared SSBOs, make sure any other in-flight slot finished reading those SSBOs.
        const bool needsComposite = canvasNeedsFullPopulate_ || doc.hasPendingDirtyTiles();
        if (needsComposite) {
            dev.waitSharedAsyncFencesLocked();
            slotWroteComposite_[otherSlot] = false;
        }

        uint32_t imageIndex = 0;
        VkResult acq = vk.AcquireNextImageKHR(
            device, swapchain_, 1000000000ull, imageAvailableSems_[slot], VK_NULL_HANDLE, &imageIndex);
        if (acq == VK_ERROR_OUT_OF_DATE_KHR) {
            swapchainDirty_ = true;
            return true;
        }
        if (acq != VK_SUCCESS && acq != VK_SUBOPTIMAL_KHR) {
            return false;
        }
        if (acq == VK_SUBOPTIMAL_KHR) {
            swapchainDirty_ = true;
        }

        if (vk.ResetFences(device, 1, &inFlightFences_[slot]) != VK_SUCCESS)
            return false;

        VkCommandBuffer cmd = cmdBufs_[slot];
        if (vk.ResetCommandBuffer(cmd, 0) != VK_SUCCESS)
            return false;

        VkCommandBufferBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (vk.BeginCommandBuffer(cmd, &bi) != VK_SUCCESS)
            return false;

        // 3) Inline dirty-tile VRAM compute + copy into persistent canvasImage_ (zero readback!).
        bool wroteComposite = false;
        if (needsComposite) {
            const int initLayout = canvasInitialized_
                                       ? static_cast<int>(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
                                       : static_cast<int>(VK_IMAGE_LAYOUT_UNDEFINED);
            if (doc.recordGpuCompositeIntoImageLocked(
                    cmd,
                    reinterpret_cast<void*>(canvasImage_),
                    canvasW_,
                    canvasH_,
                    initLayout,
                    canvasNeedsFullPopulate_,
                    wroteComposite)) {
                if (wroteComposite) {
                    canvasInitialized_ = true;
                    canvasNeedsFullPopulate_ = false;
                }
            }
        }
        slotWroteComposite_[slot] = wroteComposite;

        // Ensure canvasImage_ is in SHADER_READ_ONLY_OPTIMAL even if document had 0 tiles on first frame.
        if (!canvasInitialized_) {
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
            toDst.image = canvasImage_;
            toDst.subresourceRange = range;
            vk.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                  0, 0, nullptr, 0, nullptr, 1, &toDst);

            VkClearColorValue zero{};
            vk.CmdClearColorImage(cmd, canvasImage_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &range);

            VkImageMemoryBarrier toFrag{};
            toFrag.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            toFrag.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            toFrag.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            toFrag.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            toFrag.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            toFrag.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            toFrag.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            toFrag.image = canvasImage_;
            toFrag.subresourceRange = range;
            vk.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                  0, 0, nullptr, 0, nullptr, 1, &toFrag);
            canvasInitialized_ = true;
        }

        // 3b) Upload active R8 selection mask into selImage_ only when selectionRevision changes.
        const bool hasSel = doc.hasActiveSelection();
        if (hasSel && selRevision_ != doc.selectionRevision()) {
            int sw = 0, sh = 0;
            if (doc.copyActiveSelectionMaskR8(selScratch_, sw, sh) && sw == canvasW_ && sh == canvasH_ &&
                selImage_ != VK_NULL_HANDLE) {
                bool grew = false;
                const VkDeviceSize bytes = static_cast<VkDeviceSize>(selScratch_.size());
                if (dev.ensureHostBuffer(selStaging_, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, false, grew) &&
                    selStaging_.mapped) {
                    std::memcpy(selStaging_.mapped, selScratch_.data(), selScratch_.size());

                    VkImageSubresourceRange sRange{};
                    sRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                    sRange.levelCount = 1u;
                    sRange.layerCount = 1u;

                    VkImageMemoryBarrier toDst{};
                    toDst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                    toDst.srcAccessMask = selInitialized_ ? VK_ACCESS_SHADER_READ_BIT : 0;
                    toDst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                    toDst.oldLayout = selInitialized_ ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
                    toDst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                    toDst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                    toDst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                    toDst.image = selImage_;
                    toDst.subresourceRange = sRange;
                    vk.CmdPipelineBarrier(cmd,
                                          selInitialized_ ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                          VK_PIPELINE_STAGE_TRANSFER_BIT,
                                          0, 0, nullptr, 0, nullptr, 1, &toDst);

                    VkBufferImageCopy region{};
                    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                    region.imageSubresource.layerCount = 1u;
                    region.imageExtent = {static_cast<uint32_t>(canvasW_), static_cast<uint32_t>(canvasH_), 1u};
                    vk.CmdCopyBufferToImage(cmd, selStaging_.buffer, selImage_,
                                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &region);

                    VkImageMemoryBarrier toFrag{};
                    toFrag.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                    toFrag.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                    toFrag.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                    toFrag.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                    toFrag.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                    toFrag.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                    toFrag.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                    toFrag.image = selImage_;
                    toFrag.subresourceRange = sRange;
                    vk.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                          0, 0, nullptr, 0, nullptr, 1, &toFrag);
                    selInitialized_ = true;
                    selRevision_ = doc.selectionRevision();
                }
            }
        } else if (!selInitialized_ && selImage_ != VK_NULL_HANDLE) {
            VkImageSubresourceRange sRange{};
            sRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            sRange.levelCount = 1u;
            sRange.layerCount = 1u;

            VkImageMemoryBarrier toFrag{};
            toFrag.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            toFrag.srcAccessMask = 0;
            toFrag.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            toFrag.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            toFrag.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            toFrag.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            toFrag.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            toFrag.image = selImage_;
            toFrag.subresourceRange = sRange;
            vk.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                  0, 0, nullptr, 0, nullptr, 1, &toFrag);
            selInitialized_ = true;
        }

        // 4) Single fullscreen-triangle RenderPass drawing backdrop + checkerboard + canvas + AA cursor.
        VkClearValue clearVal{};
        clearVal.color = {{0.0706f, 0.0706f, 0.0706f, 1.0f}};

        VkRenderPassBeginInfo rpBi{};
        rpBi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        rpBi.renderPass = renderPass_;
        rpBi.framebuffer = framebuffers_[imageIndex];
        rpBi.renderArea.offset = {0, 0};
        rpBi.renderArea.extent = swapchainExtent_;
        rpBi.clearValueCount = 1;
        rpBi.pClearValues = &clearVal;

        vk.CmdBeginRenderPass(cmd, &rpBi, VK_SUBPASS_CONTENTS_INLINE);

        VkViewport vp{};
        vp.x = 0.0f;
        vp.y = 0.0f;
        vp.width = static_cast<float>(swapchainExtent_.width);
        vp.height = static_cast<float>(swapchainExtent_.height);
        vp.minDepth = 0.0f;
        vp.maxDepth = 1.0f;
        vk.CmdSetViewport(cmd, 0, 1, &vp);

        VkRect2D sc{};
        sc.offset = {0, 0};
        sc.extent = swapchainExtent_;
        vk.CmdSetScissor(cmd, 0, 1, &sc);

        vk.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, graphicsPipeline_);
        vk.CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout_,
                                 0, 1, &descSet_, 0, nullptr);

        static const auto sAnimStart = std::chrono::steady_clock::now();
        const float animSec = std::chrono::duration<float>(std::chrono::steady_clock::now() - sAnimStart).count();

        ViewportPushConstants pc{};
        pc.viewportW = static_cast<float>(swapchainExtent_.width);
        pc.viewportH = static_cast<float>(swapchainExtent_.height);
        pc.docW = static_cast<float>(canvasW_);
        pc.docH = static_cast<float>(canvasH_);
        pc.panX = camera.panX;
        pc.panY = camera.panY;
        pc.zoom = std::max(0.01f, camera.zoom);
        pc.dpr = std::max(0.5f, camera.dpr);
        pc.cursorX = cursor.x;
        pc.cursorY = cursor.y;
        pc.cursorRadius = cursor.radiusPx;
        pc.cursorKind = static_cast<uint32_t>(cursor.kind);
        pc.hasSelection = (hasSel && selInitialized_) ? 1u : 0u;
        pc.animTime = animSec;
        pc.rotationRad = camera.rotationRad;
        pc.flipFlags = camera.flipFlags;
        pc.lineGuide[0] = cursor.lineGuideX0;
        pc.lineGuide[1] = cursor.lineGuideY0;
        pc.lineGuide[2] = cursor.lineGuideX1;
        pc.lineGuide[3] = cursor.lineGuideY1;

        const auto tfOv = doc.transformOverlay();
        if (tfOv.active) {
            const float cx = pc.viewportW * 0.5f;
            const float cy = pc.viewportH * 0.5f;
            const float ca = std::cos(camera.rotationRad);
            const float sa = std::sin(camera.rotationRad);
            auto mapDocToScreen = [&](float dx, float dy, float& outX, float& outY) {
                float px = dx * pc.zoom + pc.panX - cx;
                float py = dy * pc.zoom + pc.panY - cy;
                if ((camera.flipFlags & 1u) != 0u) px = -px;
                if ((camera.flipFlags & 2u) != 0u) py = -py;
                outX = px * ca - py * sa + cx;
                outY = px * sa + py * ca + cy;
            };
            pc.tActive = 1u;
            pc.tHoverHandle = tfOv.hoverHandle;
            mapDocToScreen(tfOv.quad[0], tfOv.quad[1], pc.tQuad01[0], pc.tQuad01[1]);
            mapDocToScreen(tfOv.quad[2], tfOv.quad[3], pc.tQuad01[2], pc.tQuad01[3]);
            mapDocToScreen(tfOv.quad[4], tfOv.quad[5], pc.tQuad23[0], pc.tQuad23[1]);
            mapDocToScreen(tfOv.quad[6], tfOv.quad[7], pc.tQuad23[2], pc.tQuad23[3]);
            mapDocToScreen(tfOv.pivotX, tfOv.pivotY, pc.tPivot[0], pc.tPivot[1]);
        }

        vk.CmdPushConstants(cmd, pipelineLayout_, VK_SHADER_STAGE_FRAGMENT_BIT,
                            0, sizeof(ViewportPushConstants), &pc);
        vk.CmdDraw(cmd, 3, 1, 0, 0);

        vk.CmdEndRenderPass(cmd);

        if (vk.EndCommandBuffer(cmd) != VK_SUCCESS)
            return false;

        // 5) Single non-blocking queue submit + immediate swapchain present (zero post-submit CPU wait!).
        const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSubmitInfo submit{};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &imageAvailableSems_[slot];
        submit.pWaitDstStageMask = &waitStage;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &cmd;
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &renderFinishedSems_[slot];

        if (vk.QueueSubmit(dev.queue(), 1, &submit, inFlightFences_[slot]) != VK_SUCCESS)
            return false;
        if (wroteComposite) {
            dev.trackSharedAsyncFenceLocked(inFlightFences_[slot]);
        }

        VkPresentInfoKHR presentInfo{};
        presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        presentInfo.waitSemaphoreCount = 1;
        presentInfo.pWaitSemaphores = &renderFinishedSems_[slot];
        presentInfo.swapchainCount = 1;
        presentInfo.pSwapchains = &swapchain_;
        presentInfo.pImageIndices = &imageIndex;

        VkResult pres = vk.QueuePresentKHR(dev.queue(), &presentInfo);
        if (pres == VK_ERROR_OUT_OF_DATE_KHR || pres == VK_SUBOPTIMAL_KHR) {
            swapchainDirty_ = true;
        } else if (pres != VK_SUCCESS) {
            return false;
        }

        frameIndex_++;
        return true;
    }

    ViewportBackendKind backendKind() const override {
        return ViewportBackendKind::Vulkan;
    }

    std::string backendName() const override {
        return presentModeName_;
    }

    void shutdown() override {
        if (VulkanComputeDevice::isProcessTerminating()) {
            initialized_ = false;
            return;
        }
        if (!VulkanComputeDevice::isInitialized()) {
            initialized_ = false;
            return;
        }
        auto& dev = VulkanComputeDevice::instance();
        std::lock_guard<std::mutex> lock(dev.mutex());
        shutdownLocked(dev);
    }

private:
    bool createSurfaceLocked(VulkanComputeDevice& dev, void* nativeWin, void* nativeDisplay) {
        const VkApi& vk = dev.vk();
#if defined(_WIN32)
        (void)nativeDisplay;
        auto fn = reinterpret_cast<PFN_vkCreateWin32SurfaceKHR>(vk.CreatePlatformSurfaceKHR);
        if (!fn) return false;
        VkWin32SurfaceCreateInfoKHR ci{};
        ci.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
        ci.hinstance = GetModuleHandleW(nullptr);
        ci.hwnd = static_cast<HWND>(nativeWin);
        return fn(dev.instanceHandle(), &ci, nullptr, &surface_) == VK_SUCCESS;
#elif !defined(__APPLE__)
        auto fn = reinterpret_cast<PFN_vkCreateXlibSurfaceKHR>(vk.CreatePlatformSurfaceKHR);
        if (!fn || !nativeDisplay) return false;
        VkXlibSurfaceCreateInfoKHR ci{};
        ci.sType = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR;
        ci.dpy = static_cast<Display*>(nativeDisplay);
        ci.window = reinterpret_cast<Window>(nativeWin);
        return fn(dev.instanceHandle(), &ci, nullptr, &surface_) == VK_SUCCESS;
#else
        (void)vk; (void)nativeWin; (void)nativeDisplay;
        return false;
#endif
    }

    bool createSharedResourcesLocked(VulkanComputeDevice& dev) {
        const VkApi& vk = dev.vk();
        VkDevice device = dev.device();

        // Sampler (linear clamp-to-edge; fragment shader uses texelFetch when zoom >= 4x)
        VkSamplerCreateInfo sInfo{};
        sInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sInfo.magFilter = VK_FILTER_LINEAR;
        sInfo.minFilter = VK_FILTER_LINEAR;
        sInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (vk.CreateSampler(device, &sInfo, nullptr, &canvasSampler_) != VK_SUCCESS)
            return false;

        // Descriptor set layout: binding 0 = uCanvasTex, binding 1 = uSelTex (R8 selection mask)
        std::array<VkDescriptorSetLayoutBinding, 2> bindings{};
        bindings[0].binding = 0;
        bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        bindings[0].descriptorCount = 1;
        bindings[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        bindings[1].binding = 1;
        bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        bindings[1].descriptorCount = 1;
        bindings[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

        VkDescriptorSetLayoutCreateInfo dslInfo{};
        dslInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        dslInfo.bindingCount = static_cast<uint32_t>(bindings.size());
        dslInfo.pBindings = bindings.data();
        if (vk.CreateDescriptorSetLayout(device, &dslInfo, nullptr, &descSetLayout_) != VK_SUCCESS)
            return false;

        VkDescriptorPoolSize poolSize{};
        poolSize.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        poolSize.descriptorCount = 2;

        VkDescriptorPoolCreateInfo dpInfo{};
        dpInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        dpInfo.maxSets = 1;
        dpInfo.poolSizeCount = 1;
        dpInfo.pPoolSizes = &poolSize;
        if (vk.CreateDescriptorPool(device, &dpInfo, nullptr, &descPool_) != VK_SUCCESS)
            return false;

        VkDescriptorSetAllocateInfo dsAlloc{};
        dsAlloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        dsAlloc.descriptorPool = descPool_;
        dsAlloc.descriptorSetCount = 1;
        dsAlloc.pSetLayouts = &descSetLayout_;
        if (vk.AllocateDescriptorSets(device, &dsAlloc, &descSet_) != VK_SUCCESS)
            return false;

        // Pipeline layout with 48-byte fragment push constants
        VkPushConstantRange pcr{};
        pcr.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        pcr.offset = 0;
        pcr.size = sizeof(ViewportPushConstants);

        VkPipelineLayoutCreateInfo plInfo{};
        plInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        plInfo.setLayoutCount = 1;
        plInfo.pSetLayouts = &descSetLayout_;
        plInfo.pushConstantRangeCount = 1;
        plInfo.pPushConstantRanges = &pcr;
        if (vk.CreatePipelineLayout(device, &plInfo, nullptr, &pipelineLayout_) != VK_SUCCESS)
            return false;

        // Shader modules
        VkShaderModuleCreateInfo vsInfo{};
        vsInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        vsInfo.codeSize = sizeof(kViewportQuadVertSpv);
        vsInfo.pCode = kViewportQuadVertSpv;
        if (vk.CreateShaderModule(device, &vsInfo, nullptr, &vertModule_) != VK_SUCCESS)
            return false;

        VkShaderModuleCreateInfo fsInfo{};
        fsInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        fsInfo.codeSize = sizeof(kViewportQuadFragSpv);
        fsInfo.pCode = kViewportQuadFragSpv;
        if (vk.CreateShaderModule(device, &fsInfo, nullptr, &fragModule_) != VK_SUCCESS)
            return false;

        // Per-frame-in-flight command buffers, fences (signaled!), and semaphores
        VkCommandBufferAllocateInfo cbAlloc{};
        cbAlloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        cbAlloc.commandPool = dev.commandPool();
        cbAlloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cbAlloc.commandBufferCount = kMaxFramesInFlight;
        if (vk.AllocateCommandBuffers(device, &cbAlloc, cmdBufs_.data()) != VK_SUCCESS)
            return false;

        VkFenceCreateInfo fInfo{};
        fInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        VkSemaphoreCreateInfo sCi{};
        sCi.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

        for (uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
            if (vk.CreateFence(device, &fInfo, nullptr, &inFlightFences_[i]) != VK_SUCCESS ||
                vk.CreateVkSemaphore(device, &sCi, nullptr, &imageAvailableSems_[i]) != VK_SUCCESS ||
                vk.CreateVkSemaphore(device, &sCi, nullptr, &renderFinishedSems_[i]) != VK_SUCCESS) {
                return false;
            }
            slotWroteComposite_[i] = false;
        }

        return true;
    }

    bool createPipelineForFormatLocked(VulkanComputeDevice& dev, VkFormat format) {
        const VkApi& vk = dev.vk();
        VkDevice device = dev.device();

        if (renderPass_ != VK_NULL_HANDLE && graphicsPipeline_ != VK_NULL_HANDLE &&
            swapchainFormat_ == format) {
            return true;
        }

        if (graphicsPipeline_ != VK_NULL_HANDLE) {
            vk.DestroyPipeline(device, graphicsPipeline_, nullptr);
            graphicsPipeline_ = VK_NULL_HANDLE;
        }
        if (renderPass_ != VK_NULL_HANDLE) {
            vk.DestroyRenderPass(device, renderPass_, nullptr);
            renderPass_ = VK_NULL_HANDLE;
        }

        VkAttachmentDescription colorAtt{};
        colorAtt.format = format;
        colorAtt.samples = VK_SAMPLE_COUNT_1_BIT;
        colorAtt.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; // Fullscreen triangle covers 100% of pixels
        colorAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        colorAtt.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        colorAtt.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        colorAtt.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        colorAtt.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

        VkAttachmentReference colorRef{};
        colorRef.attachment = 0;
        colorRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &colorRef;

        VkSubpassDependency dep{};
        dep.srcSubpass = VK_SUBPASS_EXTERNAL;
        dep.dstSubpass = 0;
        dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dep.srcAccessMask = 0;
        dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

        VkRenderPassCreateInfo rpInfo{};
        rpInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        rpInfo.attachmentCount = 1;
        rpInfo.pAttachments = &colorAtt;
        rpInfo.subpassCount = 1;
        rpInfo.pSubpasses = &subpass;
        rpInfo.dependencyCount = 1;
        rpInfo.pDependencies = &dep;
        if (vk.CreateRenderPass(device, &rpInfo, nullptr, &renderPass_) != VK_SUCCESS)
            return false;

        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = vertModule_;
        stages[0].pName = "main";
        stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = fragModule_;
        stages[1].pName = "main";

        VkPipelineVertexInputStateCreateInfo vertexInput{};
        vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

        VkPipelineInputAssemblyStateCreateInfo inputAsm{};
        inputAsm.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        inputAsm.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

        VkPipelineViewportStateCreateInfo vpState{};
        vpState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        vpState.viewportCount = 1;
        vpState.scissorCount = 1;

        VkPipelineRasterizationStateCreateInfo rast{};
        rast.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        rast.polygonMode = VK_POLYGON_MODE_FILL;
        rast.cullMode = VK_CULL_MODE_NONE;
        rast.frontFace = VK_FRONT_FACE_CLOCKWISE;
        rast.lineWidth = 1.0f;

        VkPipelineMultisampleStateCreateInfo ms{};
        ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

        VkPipelineColorBlendAttachmentState cbAtt{};
        cbAtt.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                               VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        cbAtt.blendEnable = VK_FALSE;

        VkPipelineColorBlendStateCreateInfo cb{};
        cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        cb.attachmentCount = 1;
        cb.pAttachments = &cbAtt;

        const VkDynamicState dynStates[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dyn{};
        dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dyn.dynamicStateCount = 2;
        dyn.pDynamicStates = dynStates;

        VkGraphicsPipelineCreateInfo gpInfo{};
        gpInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        gpInfo.stageCount = 2;
        gpInfo.pStages = stages;
        gpInfo.pVertexInputState = &vertexInput;
        gpInfo.pInputAssemblyState = &inputAsm;
        gpInfo.pViewportState = &vpState;
        gpInfo.pRasterizationState = &rast;
        gpInfo.pMultisampleState = &ms;
        gpInfo.pColorBlendState = &cb;
        gpInfo.pDynamicState = &dyn;
        gpInfo.layout = pipelineLayout_;
        gpInfo.renderPass = renderPass_;
        gpInfo.subpass = 0;

        if (vk.CreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gpInfo, nullptr, &graphicsPipeline_) != VK_SUCCESS)
            return false;

        swapchainFormat_ = format;
        return true;
    }

    bool recreateSwapchainLocked(VulkanComputeDevice& dev) {
        const VkApi& vk = dev.vk();
        VkDevice device = dev.device();
        VkPhysicalDevice pd = dev.physicalDevice();

        vk.DeviceWaitIdle(device);
        destroySwapchainViewsAndFbsLocked(dev);

        VkSurfaceCapabilitiesKHR caps{};
        if (vk.GetPhysicalDeviceSurfaceCapabilitiesKHR(pd, surface_, &caps) != VK_SUCCESS)
            return false;

        VkExtent2D extent{};
        if (caps.currentExtent.width != UINT32_MAX && caps.currentExtent.width > 0 && caps.currentExtent.height > 0) {
            extent = caps.currentExtent;
        } else {
            extent.width = std::clamp(static_cast<uint32_t>(std::max(1, width_)),
                                      caps.minImageExtent.width, caps.maxImageExtent.width);
            extent.height = std::clamp(static_cast<uint32_t>(std::max(1, height_)),
                                       caps.minImageExtent.height, caps.maxImageExtent.height);
        }
        if (extent.width == 0 || extent.height == 0) {
            return false;
        }

        uint32_t fmtCount = 0;
        vk.GetPhysicalDeviceSurfaceFormatsKHR(pd, surface_, &fmtCount, nullptr);
        if (fmtCount == 0) return false;
        std::vector<VkSurfaceFormatKHR> fmts(fmtCount);
        vk.GetPhysicalDeviceSurfaceFormatsKHR(pd, surface_, &fmtCount, fmts.data());

        VkSurfaceFormatKHR chosenFmt = fmts[0];
        for (const auto& f : fmts) {
            if ((f.format == VK_FORMAT_B8G8R8A8_UNORM || f.format == VK_FORMAT_R8G8B8A8_UNORM) &&
                f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
                chosenFmt = f;
                break;
            }
        }

        uint32_t pmCount = 0;
        vk.GetPhysicalDeviceSurfacePresentModesKHR(pd, surface_, &pmCount, nullptr);
        std::vector<VkPresentModeKHR> modes(pmCount);
        if (pmCount > 0)
            vk.GetPhysicalDeviceSurfacePresentModesKHR(pd, surface_, &pmCount, modes.data());

        // Prefer MAILBOX (lowest latency, tear-free 144/240 Hz), fallback to FIFO.
        VkPresentModeKHR chosenMode = VK_PRESENT_MODE_FIFO_KHR;
        presentModeName_ = "Vulkan 1.1 Swapchain (FIFO)";
        for (auto m : modes) {
            if (m == VK_PRESENT_MODE_MAILBOX_KHR) {
                chosenMode = VK_PRESENT_MODE_MAILBOX_KHR;
                presentModeName_ = "Vulkan 1.1 Swapchain (MAILBOX)";
                break;
            }
        }

        uint32_t imageCount = std::max(caps.minImageCount + 1u, 3u);
        if (caps.maxImageCount > 0 && imageCount > caps.maxImageCount)
            imageCount = caps.maxImageCount;

        if (!createPipelineForFormatLocked(dev, chosenFmt.format))
            return false;

        VkSwapchainKHR oldSwapchain = swapchain_;
        VkSwapchainCreateInfoKHR scInfo{};
        scInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
        scInfo.surface = surface_;
        scInfo.minImageCount = imageCount;
        scInfo.imageFormat = chosenFmt.format;
        scInfo.imageColorSpace = chosenFmt.colorSpace;
        scInfo.imageExtent = extent;
        scInfo.imageArrayLayers = 1;
        scInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        scInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        scInfo.preTransform = caps.currentTransform;
        scInfo.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        scInfo.presentMode = chosenMode;
        scInfo.clipped = VK_TRUE;
        scInfo.oldSwapchain = oldSwapchain;

        VkSwapchainKHR fresh = VK_NULL_HANDLE;
        if (vk.CreateSwapchainKHR(device, &scInfo, nullptr, &fresh) != VK_SUCCESS)
            return false;

        if (oldSwapchain != VK_NULL_HANDLE)
            vk.DestroySwapchainKHR(device, oldSwapchain, nullptr);
        swapchain_ = fresh;
        swapchainExtent_ = extent;

        uint32_t actualCount = 0;
        vk.GetSwapchainImagesKHR(device, swapchain_, &actualCount, nullptr);
        swapchainImages_.resize(actualCount);
        vk.GetSwapchainImagesKHR(device, swapchain_, &actualCount, swapchainImages_.data());

        swapchainViews_.resize(actualCount, VK_NULL_HANDLE);
        framebuffers_.resize(actualCount, VK_NULL_HANDLE);
        for (uint32_t i = 0; i < actualCount; ++i) {
            VkImageViewCreateInfo ivInfo{};
            ivInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            ivInfo.image = swapchainImages_[i];
            ivInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
            ivInfo.format = chosenFmt.format;
            ivInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            ivInfo.subresourceRange.levelCount = 1;
            ivInfo.subresourceRange.layerCount = 1;
            if (vk.CreateImageView(device, &ivInfo, nullptr, &swapchainViews_[i]) != VK_SUCCESS)
                return false;

            VkFramebufferCreateInfo fbInfo{};
            fbInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
            fbInfo.renderPass = renderPass_;
            fbInfo.attachmentCount = 1;
            fbInfo.pAttachments = &swapchainViews_[i];
            fbInfo.width = extent.width;
            fbInfo.height = extent.height;
            fbInfo.layers = 1;
            if (vk.CreateFramebuffer(device, &fbInfo, nullptr, &framebuffers_[i]) != VK_SUCCESS)
                return false;
        }

        swapchainDirty_ = false;
        return true;
    }

    bool recreateCanvasTextureLocked(VulkanComputeDevice& dev, int docW, int docH) {
        const VkApi& vk = dev.vk();
        VkDevice device = dev.device();

        vk.DeviceWaitIdle(device);
        destroyCanvasTextureLocked(dev);

        VkImageCreateInfo imgInfo{};
        imgInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        imgInfo.imageType = VK_IMAGE_TYPE_2D;
        imgInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
        imgInfo.extent = {static_cast<uint32_t>(docW), static_cast<uint32_t>(docH), 1u};
        imgInfo.mipLevels = 1;
        imgInfo.arrayLayers = 1;
        imgInfo.samples = VK_SAMPLE_COUNT_1_BIT;
        imgInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        imgInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        imgInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        imgInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

        if (vk.CreateImage(device, &imgInfo, nullptr, &canvasImage_) != VK_SUCCESS)
            return false;

        VkMemoryRequirements req{};
        vk.GetImageMemoryRequirements(device, canvasImage_, &req);
        uint32_t memIdx = dev.findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (memIdx == UINT32_MAX) {
            destroyCanvasTextureLocked(dev);
            return false;
        }

        VkMemoryAllocateInfo alloc{};
        alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        alloc.allocationSize = req.size;
        alloc.memoryTypeIndex = memIdx;
        if (vk.AllocateMemory(device, &alloc, nullptr, &canvasMemory_) != VK_SUCCESS ||
            vk.BindImageMemory(device, canvasImage_, canvasMemory_, 0) != VK_SUCCESS) {
            destroyCanvasTextureLocked(dev);
            return false;
        }

        VkImageViewCreateInfo ivInfo{};
        ivInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        ivInfo.image = canvasImage_;
        ivInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
        ivInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        ivInfo.subresourceRange.levelCount = 1;
        ivInfo.subresourceRange.layerCount = 1;
        if (vk.CreateImageView(device, &ivInfo, nullptr, &canvasView_) != VK_SUCCESS) {
            destroyCanvasTextureLocked(dev);
            return false;
        }

        // Also create matching R8_UNORM selection mask image for GPU marching ants.
        VkImageCreateInfo selImgInfo = imgInfo;
        selImgInfo.format = VK_FORMAT_R8_UNORM;
        if (vk.CreateImage(device, &selImgInfo, nullptr, &selImage_) != VK_SUCCESS) {
            destroyCanvasTextureLocked(dev);
            return false;
        }
        VkMemoryRequirements selReq{};
        vk.GetImageMemoryRequirements(device, selImage_, &selReq);
        uint32_t selMemIdx = dev.findMemoryType(selReq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        VkMemoryAllocateInfo selAlloc{};
        selAlloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        selAlloc.allocationSize = selReq.size;
        selAlloc.memoryTypeIndex = selMemIdx;
        if (selMemIdx == UINT32_MAX ||
            vk.AllocateMemory(device, &selAlloc, nullptr, &selMemory_) != VK_SUCCESS ||
            vk.BindImageMemory(device, selImage_, selMemory_, 0) != VK_SUCCESS) {
            destroyCanvasTextureLocked(dev);
            return false;
        }
        VkImageViewCreateInfo selIvInfo = ivInfo;
        selIvInfo.image = selImage_;
        selIvInfo.format = VK_FORMAT_R8_UNORM;
        if (vk.CreateImageView(device, &selIvInfo, nullptr, &selView_) != VK_SUCCESS) {
            destroyCanvasTextureLocked(dev);
            return false;
        }

        VkDescriptorImageInfo dImg{};
        dImg.sampler = canvasSampler_;
        dImg.imageView = canvasView_;
        dImg.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        VkDescriptorImageInfo sImg{};
        sImg.sampler = canvasSampler_;
        sImg.imageView = selView_;
        sImg.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        std::array<VkWriteDescriptorSet, 2> writes{};
        writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].dstSet = descSet_;
        writes[0].dstBinding = 0;
        writes[0].descriptorCount = 1;
        writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[0].pImageInfo = &dImg;

        writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[1].dstSet = descSet_;
        writes[1].dstBinding = 1;
        writes[1].descriptorCount = 1;
        writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[1].pImageInfo = &sImg;
        vk.UpdateDescriptorSets(device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);

        canvasW_ = docW;
        canvasH_ = docH;
        canvasInitialized_ = false;
        canvasNeedsFullPopulate_ = true;
        selInitialized_ = false;
        selRevision_ = 0;
        return true;
    }

    void destroySwapchainViewsAndFbsLocked(VulkanComputeDevice& dev) {
        const VkApi& vk = dev.vk();
        VkDevice device = dev.device();
        for (auto fb : framebuffers_) {
            if (fb != VK_NULL_HANDLE) vk.DestroyFramebuffer(device, fb, nullptr);
        }
        framebuffers_.clear();
        for (auto iv : swapchainViews_) {
            if (iv != VK_NULL_HANDLE) vk.DestroyImageView(device, iv, nullptr);
        }
        swapchainViews_.clear();
        swapchainImages_.clear();
    }

    void destroyCanvasTextureLocked(VulkanComputeDevice& dev) {
        const VkApi& vk = dev.vk();
        VkDevice device = dev.device();
        if (selView_ != VK_NULL_HANDLE) { vk.DestroyImageView(device, selView_, nullptr); selView_ = VK_NULL_HANDLE; }
        if (selImage_ != VK_NULL_HANDLE) { vk.DestroyImage(device, selImage_, nullptr); selImage_ = VK_NULL_HANDLE; }
        if (selMemory_ != VK_NULL_HANDLE) { vk.FreeMemory(device, selMemory_, nullptr); selMemory_ = VK_NULL_HANDLE; }
        dev.destroyBuffer(selStaging_);
        selInitialized_ = false;
        selRevision_ = 0;
        if (canvasView_ != VK_NULL_HANDLE) { vk.DestroyImageView(device, canvasView_, nullptr); canvasView_ = VK_NULL_HANDLE; }
        if (canvasImage_ != VK_NULL_HANDLE) { vk.DestroyImage(device, canvasImage_, nullptr); canvasImage_ = VK_NULL_HANDLE; }
        if (canvasMemory_ != VK_NULL_HANDLE) { vk.FreeMemory(device, canvasMemory_, nullptr); canvasMemory_ = VK_NULL_HANDLE; }
        canvasW_ = 0;
        canvasH_ = 0;
        canvasInitialized_ = false;
    }

    void shutdownLocked(VulkanComputeDevice& dev) {
        VkDevice device = dev.device();
        const VkApi& vk = dev.vk();
        if (device != VK_NULL_HANDLE) {
            if (vk.DeviceWaitIdle) vk.DeviceWaitIdle(device);
            destroySwapchainViewsAndFbsLocked(dev);
            if (swapchain_ != VK_NULL_HANDLE) { vk.DestroySwapchainKHR(device, swapchain_, nullptr); swapchain_ = VK_NULL_HANDLE; }
            destroyCanvasTextureLocked(dev);

            for (uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
                if (inFlightFences_[i] != VK_NULL_HANDLE) {
                    dev.untrackSharedAsyncFenceLocked(inFlightFences_[i]);
                    vk.DestroyFence(device, inFlightFences_[i], nullptr);
                    inFlightFences_[i] = VK_NULL_HANDLE;
                }
                if (imageAvailableSems_[i] != VK_NULL_HANDLE) { vk.DestroyVkSemaphore(device, imageAvailableSems_[i], nullptr); imageAvailableSems_[i] = VK_NULL_HANDLE; }
                if (renderFinishedSems_[i] != VK_NULL_HANDLE) { vk.DestroyVkSemaphore(device, renderFinishedSems_[i], nullptr); renderFinishedSems_[i] = VK_NULL_HANDLE; }
            }
            if (cmdBufs_[0] != VK_NULL_HANDLE && vk.FreeCommandBuffers) {
                vk.FreeCommandBuffers(device, dev.commandPool(), kMaxFramesInFlight, cmdBufs_.data());
                cmdBufs_.fill(VK_NULL_HANDLE);
            }
            if (graphicsPipeline_ != VK_NULL_HANDLE) { vk.DestroyPipeline(device, graphicsPipeline_, nullptr); graphicsPipeline_ = VK_NULL_HANDLE; }
            if (renderPass_ != VK_NULL_HANDLE) { vk.DestroyRenderPass(device, renderPass_, nullptr); renderPass_ = VK_NULL_HANDLE; }
            if (vertModule_ != VK_NULL_HANDLE) { vk.DestroyShaderModule(device, vertModule_, nullptr); vertModule_ = VK_NULL_HANDLE; }
            if (fragModule_ != VK_NULL_HANDLE) { vk.DestroyShaderModule(device, fragModule_, nullptr); fragModule_ = VK_NULL_HANDLE; }
            if (pipelineLayout_ != VK_NULL_HANDLE) { vk.DestroyPipelineLayout(device, pipelineLayout_, nullptr); pipelineLayout_ = VK_NULL_HANDLE; }
            if (descPool_ != VK_NULL_HANDLE) { vk.DestroyDescriptorPool(device, descPool_, nullptr); descPool_ = VK_NULL_HANDLE; }
            if (descSetLayout_ != VK_NULL_HANDLE) { vk.DestroyDescriptorSetLayout(device, descSetLayout_, nullptr); descSetLayout_ = VK_NULL_HANDLE; }
            if (canvasSampler_ != VK_NULL_HANDLE) { vk.DestroySampler(device, canvasSampler_, nullptr); canvasSampler_ = VK_NULL_HANDLE; }
        }
        if (surface_ != VK_NULL_HANDLE && dev.instanceHandle() != VK_NULL_HANDLE && vk.DestroySurfaceKHR) {
            vk.DestroySurfaceKHR(dev.instanceHandle(), surface_, nullptr);
            surface_ = VK_NULL_HANDLE;
        }
        initialized_ = false;
    }

    bool initialized_ = false;
    int width_ = 0;
    int height_ = 0;
    bool swapchainDirty_ = true;
    uint32_t frameIndex_ = 0;
    std::string presentModeName_ = "Vulkan 1.1 Swapchain";

    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkFormat swapchainFormat_ = VK_FORMAT_UNDEFINED;
    VkExtent2D swapchainExtent_{};
    std::vector<VkImage> swapchainImages_;
    std::vector<VkImageView> swapchainViews_;
    std::vector<VkFramebuffer> framebuffers_;

    VkRenderPass renderPass_ = VK_NULL_HANDLE;
    VkShaderModule vertModule_ = VK_NULL_HANDLE;
    VkShaderModule fragModule_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout descSetLayout_ = VK_NULL_HANDLE;
    VkDescriptorPool descPool_ = VK_NULL_HANDLE;
    VkDescriptorSet descSet_ = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout_ = VK_NULL_HANDLE;
    VkPipeline graphicsPipeline_ = VK_NULL_HANDLE;

    VkSampler canvasSampler_ = VK_NULL_HANDLE;
    VkImage canvasImage_ = VK_NULL_HANDLE;
    VkDeviceMemory canvasMemory_ = VK_NULL_HANDLE;
    VkImageView canvasView_ = VK_NULL_HANDLE;
    int canvasW_ = 0;
    int canvasH_ = 0;
    bool canvasInitialized_ = false;
    bool canvasNeedsFullPopulate_ = true;

    VkImage selImage_ = VK_NULL_HANDLE;
    VkDeviceMemory selMemory_ = VK_NULL_HANDLE;
    VkImageView selView_ = VK_NULL_HANDLE;
    VkBuf selStaging_{};
    std::vector<uint8_t> selScratch_;
    bool selInitialized_ = false;
    uint64_t selRevision_ = 0;

    std::array<VkCommandBuffer, kMaxFramesInFlight> cmdBufs_{};
    std::array<VkFence, kMaxFramesInFlight> inFlightFences_{};
    std::array<VkSemaphore, kMaxFramesInFlight> imageAvailableSems_{};
    std::array<VkSemaphore, kMaxFramesInFlight> renderFinishedSems_{};
    std::array<bool, kMaxFramesInFlight> slotWroteComposite_{};
};

} // namespace

bool isVulkanViewportSupported() {
    auto& dev = VulkanComputeDevice::instance();
    return dev.ensureInitialized() && dev.supportsSwapchain();
}

std::unique_ptr<ICanvasViewport> createVulkanViewport() {
    return std::make_unique<VulkanViewport>();
}

} // namespace prisma

#endif // PRISMA_HAVE_VULKAN_COMPUTE
