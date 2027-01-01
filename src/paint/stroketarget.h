#ifndef PRISMA_PAINT_STROKETARGET_H
#define PRISMA_PAINT_STROKETARGET_H

#include "paint/strokemask.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace prisma {

class Document;
class VulkanStrokePool;

// A stroke in progress. The composite shows it over the layer it targets, so what is
// on screen mid-stroke is exactly what committing the stroke will produce.
struct StrokePreview {
    const StrokeMask* mask = nullptr;
    uint32_t color = 0;                  // r | g<<8 | b<<16 | a<<24
    // The inks the color means, when the caller has them: a document with an ink profile
    // converts through the profile, and then the preview has to be shown with the same inks
    // the stroke will land or it would change color when the stroke ended.
    float inks[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    bool hasInks = false;
    int layer = 0;
    bool erase = false;
    // Non-null when the live stroke coverage tiles are currently resident in this engine's
    // DEVICE_LOCAL Vulkan VRAM pool so the GPU layer compositor can read them with zero readback.
    const VulkanStrokePool* gpuStrokePool = nullptr;
    bool gpuResidentMask = false;
};

// What a stroke asks of the surface it lands on: how big it is, where the paint goes, and
// what changed. A Document answers it directly. A stroke painted on a worker answers it with
// a queue, and the canvas applies what comes back - which is what keeps the painting off the
// thread that has to keep the pointer moving.
class StrokeTarget {
public:
    virtual ~StrokeTarget() = default;

    virtual int width() const = 0;
    virtual int height() const = 0;
    virtual bool valid() const = 0;
    virtual int activeIndex() const = 0;

    // These pixels changed, so whoever holds the composite is told.
    virtual void markDirty(int x0, int y0, int x1, int y1) = 0;
    // The stroke so far, over the layer it targets.
    virtual void publish(const StrokePreview& preview) = 0;
    // The stroke is over: its coverage is the layer's now, as one step of history.
    virtual void commit(int layer, const StrokeMask& mask, uint32_t color, bool erase,
                        const float* inks) = 0;
    // Fast GPU->GPU commit path: when the stroke mask is resident in DEVICE_LOCAL VRAM,
    // bakes it directly into the target layer's VRAM tile pool with zero mask readback.
    // Returns true if committed on GPU; false falls back to CPU readback + commit().
    virtual bool commitGpuResidentStroke(int layer, const VulkanStrokePool* strokePool,
                                         uint32_t color, bool erase,
                                         const float* inks) {
        (void)layer;
        (void)strokePool;
        (void)color;
        (void)erase;
        (void)inks;
        return false;
    }

    // A stroke that composites as it goes opens one history step here and closes it at
    // endStroke, so a build-up stroke of a thousand dabs is still one undo. The default
    // is a target that only knows whole strokes: it commits each one on its own, which
    // keeps the picture right and the history coarse.
    virtual void beginStroke(int layer) { (void)layer; }
    virtual void revertStroke() {}
    virtual void endStroke() {}
    // One dab of a build-up stroke, blended as it lands.
    virtual void commitLive(int layer, const StrokeMask& mask, uint32_t color, bool erase,
                           const float* inks, BlendMode blend) {
        (void)blend;
        commit(layer, mask, color, erase, inks);
    }
    // The same, with a colour per pixel: `colours` holds straight RGB in its three channels,
    // laid out like the mask. A target that carries only flat colours commits the
    // coverage-weighted average of the plane instead.
    virtual void commitLiveColour(int layer, const StrokeMask& mask,
                                  const TileGrid<4, float>& colours, float alphaScale,
                                  const float* inks, BlendMode blend) {
        float sumW = 0.0f, r = 0.0f, g = 0.0f, b = 0.0f;
        for (const auto& entry : mask.tiles().tiles()) {
            const int tx = keyTileX(entry.first), ty = keyTileY(entry.first);
            const TileGrid<4, float>::Tile* tile = colours.tile(tx, ty);
            if (!tile) continue;
            for (size_t i = 0; i < kTileSize * kTileSize; ++i) {
                const float w = entry.second[i] / 255.0f;
                if (w <= 0.0f) continue;
                const float* c = tile->data() + i * 4;
                sumW += w;
                r += c[0] * w;
                g += c[1] * w;
                b += c[2] * w;
            }
        }
        if (sumW <= 0.0f) return;
        const auto byte = [](float v) {
            return uint32_t(std::clamp(std::lround(v * 255.0f), 0l, 255l));
        };
        const uint32_t packed = byte(r / sumW) | (byte(g / sumW) << 8) | (byte(b / sumW) << 16) |
                                (byte(alphaScale) << 24);
        commitLive(layer, mask, packed, false, inks, blend);
    }
    // That stroke is committed or gone, so it is no longer shown in progress.
    virtual void dropPreview(const StrokeMask* mask) = 0;

    // The document itself, when the target is one a stroke can read as well as write. An
    // engine that paints for itself reads the layer as it goes and cannot run behind a
    // queue: such a target answers null, and the caller keeps that engine on its own thread.
    virtual Document* document() { return nullptr; }
};

} // namespace prisma

#endif // PRISMA_PAINT_STROKETARGET_H
