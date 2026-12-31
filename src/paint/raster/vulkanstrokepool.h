#ifndef PRISMA_PAINT_RASTER_VULKANSTROKEPOOL_H
#define PRISMA_PAINT_RASTER_VULKANSTROKEPOOL_H

#include "paint/raster/vulkandevice.h"
#include "paint/tilegrid.h"

#include <cstdint>
#include <vector>

namespace prisma {

struct StrokeMaskSlotInfo {
    TileCoord coord;
    uint32_t slot = 0;
};

#if defined(PRISMA_HAVE_VULKAN_COMPUTE)

// Per-engine / per-document DEVICE_LOCAL VRAM stroke mask pool.
// Each VulkanComputeRasterBackend owns its own VulkanStrokePool so multiple open
// documents (and parallel test threads) can paint on the GPU concurrently without
// colliding or sharing mutable stroke slot state. All instances share the immutable
// VulkanComputeDevice and compiled round_dab compute pipeline.
//
// All *Locked() methods require the caller to hold VulkanComputeDevice::instance().mutex().
class VulkanStrokePool {
public:
    virtual ~VulkanStrokePool() = default;

    virtual VkBuffer deviceBufferLocked() const = 0;
    virtual bool isActiveLocked() const = 0;
    virtual uint32_t findSlotLocked(int tx, int ty) const = 0;
    virtual void collectSlotsLocked(std::vector<StrokeMaskSlotInfo>& outSlots) const = 0;
};

void vulkanStrokePipelineShutdownLocked(VulkanComputeDevice& dev);

#else

class VulkanStrokePool {
public:
    virtual ~VulkanStrokePool() = default;
};

#endif // PRISMA_HAVE_VULKAN_COMPUTE

} // namespace prisma

#endif // PRISMA_PAINT_RASTER_VULKANSTROKEPOOL_H
