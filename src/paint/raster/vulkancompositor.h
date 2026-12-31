#ifndef PRISMA_PAINT_RASTER_VULKANCOMPOSITOR_H
#define PRISMA_PAINT_RASTER_VULKANCOMPOSITOR_H

#include "paint/blend.h"
#include "paint/layer.h"
#include "paint/stroketarget.h"
#include "paint/tilegrid.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace prisma {

enum class GpuExternalHandleKind : int32_t {
    None = 0,
    VulkanOpaqueWin32Nt = 1, // Windows VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT
    VulkanOpaquePosixFd = 2, // Linux   VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT
};

struct GpuPresentSurfaceInfo {
    GpuExternalHandleKind handleKind = GpuExternalHandleKind::None;
    int32_t width = 0;
    int32_t height = 0;
    uint64_t memorySize = 0;
    int64_t imageHandle = 0;         // exported Win32 HANDLE or POSIX fd (caller owns/closes)
    int64_t renderCompleteSem = 0;   // signaled by Vulkan compute when image write completes
    int64_t presentDoneSem = 0;      // signaled by host compositor (Avalonia/Skia) after reading
    int32_t vkImageLayout = 5;       // VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL (5)
    bool isDedicatedAllocation = true;
    uint8_t deviceUuid[16] = {};
};

struct GpuCompositorStats {
    uint64_t dispatches = 0;
    uint64_t tilesComposited = 0;
    uint64_t tilesUploaded = 0;
    uint64_t tilesCacheHit = 0;
    uint64_t tilesReadback = 0;
    uint64_t gpuCommits = 0;
    uint64_t tilesCommitted = 0;
    uint64_t gpuPresents = 0;
    uint64_t tilesPresented = 0;
    uint64_t lazyLayerSyncs = 0;
    uint64_t lazyLayerTilesSynced = 0;
    double lastDispatchMs = 0.0;
    double lastCommitMs = 0.0;
    double lastPresentMs = 0.0;
};

// 100% DEVICE_LOCAL VRAM-resident Vulkan 1.1 Compute layer compositor & stroke committer.
//
// Caches RGBA8 layer tiles persistently inside DEVICE_LOCAL GDDR6 VRAM (16 KB / tile),
// folds live stroke previews directly from the brush rasterizer's DEVICE_LOCAL VRAM
// stroke mask buffer (zero CPU readback of the stroke mask!), bakes strokes GPU->GPU
// directly into VRAM layer tiles on pen-up (commit_stroke.comp, zero mask readback!),
// executes all 26 W3C/CSP blend modes + clipping groups in one GPU compute dispatch,
// and performs lazy coalesced HOST_CACHED DMA readback only when CPU needs pixels
// (undo, save/export, or CPU fallback).
class VulkanLayerCompositor {
public:
    VulkanLayerCompositor();
    ~VulkanLayerCompositor();

    VulkanLayerCompositor(const VulkanLayerCompositor&) = delete;
    VulkanLayerCompositor& operator=(const VulkanLayerCompositor&) = delete;

    static bool isAvailable();

    // Clears all cached layer tiles in VRAM (e.g. on Document::reset).
    void invalidateAll();

    // Marks specific tiles of one layer (by stable Layer::id) as needing re-upload on next
    // composite (unmodified layers stay 100% resident in DEVICE_LOCAL VRAM with zero upload!).
    void invalidateLayerTiles(uint64_t layerId, const std::vector<uint64_t>& tileKeys);
    void invalidateLayer(uint64_t layerId);

    // True when one or more layer tiles hold newer GPU-committed pixels than host RAM.
    bool hasGpuAheadTiles() const;
    bool hasGpuAheadTiles(uint64_t layerId) const;
    void collectGpuAheadTileKeys(uint64_t layerId, std::vector<uint64_t>& outKeys) const;

    // Metadata query (0 GPU readbacks): returns tile coords currently touched in the
    // given engine's active DEVICE_LOCAL VRAM stroke mask pool.
    bool collectResidentStrokeTiles(const VulkanStrokePool* strokePool,
                                    std::vector<TileCoord>& outCoords) const;

    // GPU->GPU stroke commit in DEVICE_LOCAL VRAM: bakes the active Vulkan stroke mask
    // from `strokePool` directly into `layerId`'s persistent VRAM tile pool with ZERO PCIe readback!
    bool commitResidentStroke(const VulkanStrokePool* strokePool,
                              uint64_t layerId,
                              const TileGrid<4, uint8_t>& hostGrid,
                              uint32_t colorRgba,
                              bool erase,
                              std::vector<TileCoord>& outCommittedCoords);

    // Lazily pulls GPU-ahead layer tiles back into `hostGrid` via one coalesced HOST_CACHED
    // DMA readback. If `onlyTileKeys` is empty, syncs all GPU-ahead tiles for `layerId`;
    // otherwise syncs only the intersection with `onlyTileKeys`.
    bool syncLayerTilesToHost(uint64_t layerId,
                              const std::vector<uint64_t>& onlyTileKeys,
                              TileGrid<4, uint8_t>& hostGrid);

    // Composites `dirtyTiles` of an RGBA8 layer stack in DEVICE_LOCAL VRAM.
    // - `activePreview` (optional): live StrokePreview whose mask is either resident
    //   in the Vulkan brush rasterizer's DEVICE_LOCAL VRAM pool (zero copy!) or CPU fallback.
    // - `readbackToHost`: when true, DMA-copies the composited dirty tiles back into `outComposite`;
    //   when false, keeps composited output resident in DEVICE_LOCAL VRAM (pure zero-readback mode).
    bool compositeTiles(const std::vector<Layer>& layers,
                        const std::vector<TileCoord>& dirtyTiles,
                        const StrokePreview* activePreview,
                        TileGrid<4, uint8_t>& outComposite,
                        bool readbackToHost = true);

    // Lazily reads back the last composited VRAM output tiles into `outComposite`
    // (for when compositeTiles was called with readbackToHost = false).
    bool readbackLastComposite(TileGrid<4, uint8_t>& outComposite);

    // ---- Zero-copy direct GPU presentation (external VkImage + binary semaphores) ----
    static constexpr int kMaxPresentSlots = 2;
    static bool supportsDirectPresent();
    bool ensurePresentSurface(int width, int height, GpuPresentSurfaceInfo& outInfo, int slotIndex = 0);
    void releasePresentSurface();
    bool hasPresentSurface(int slotIndex = 0) const;
    bool presentSurfaceNeedsFullPopulate(int slotIndex = 0) const;
    bool presentSurfaceHasCarriedDirty(int slotIndex = 0) const;
    void markPresentSurfaceNeedsFullPopulate();

    // Composites `dirtyTiles` into premultiplied RGBA8 in DEVICE_LOCAL VRAM, copies
    // only the dirty tiles VRAM->VRAM into the shared present VkImage, and synchronizes
    // with the host UI compositor via external Vulkan binary semaphores (0 CPU readbacks!).
    bool compositeToPresentSurface(const std::vector<Layer>& layers,
                                   const std::vector<TileCoord>& dirtyTiles,
                                   const StrokePreview* activePreview,
                                   bool waitForPresentDone,
                                   int slotIndex = 0);

    // Records dirty-tile VRAM compositing + VRAM->VRAM copy directly into a caller-owned
    // VkCommandBuffer and persistent DEVICE_LOCAL VkImage (for native VkSwapchainKHR viewports).
    // Caller MUST already hold VulkanComputeDevice::instance().mutex() and have begun `vkCmdBuf`.
    // Transitions `vkTargetImage` from `targetInitialLayout` -> TRANSFER_DST -> SHADER_READ_ONLY_OPTIMAL.
    bool recordCompositeIntoImageLocked(void* vkCmdBuf,
                                        void* vkTargetImage,
                                        int targetWidth,
                                        int targetHeight,
                                        int targetInitialLayout,
                                        const std::vector<Layer>& layers,
                                        const std::vector<TileCoord>& dirtyTiles,
                                        const StrokePreview* activePreview);

    // Uploads eight-bit premultiplied tiles straight into the caller's VkImage: how the
    // viewport is shown a document whose composite is deeper than RGBA8 and is therefore
    // composited on the host. Same layout transitions as recordCompositeIntoImageLocked.
    bool recordUploadTilesIntoImageLocked(void* vkCmdBuf,
                                          void* vkTargetImage,
                                          int targetWidth,
                                          int targetHeight,
                                          int targetInitialLayout,
                                          const TileGrid<4, uint8_t>& premulTiles,
                                          const std::vector<TileCoord>& dirtyTiles);

    const GpuCompositorStats& stats() const { return stats_; }
    void resetStats() { stats_ = {}; }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    GpuCompositorStats stats_{};
};

} // namespace prisma

#endif // PRISMA_PAINT_RASTER_VULKANCOMPOSITOR_H
