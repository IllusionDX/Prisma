#ifndef PRISMA_PAINT_RASTER_TILEBINNING_H
#define PRISMA_PAINT_RASTER_TILEBINNING_H

#include "paint/raster/rasterbackend.h"
#include "paint/tilegrid.h"

#include <algorithm>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace prisma {

// One 64x64 tile work item referencing a slice of dab indices in TileBinner::dabIndices
// and a persistent slot in the DEVICE_LOCAL VRAM tile pool.
// Matches the 32-byte HLSL/GLSL std430 StructuredBuffer<TileJob> layout verbatim.
struct alignas(16) TileJob {
    int32_t tx = 0;
    int32_t ty = 0;
    uint32_t dabStart = 0;
    uint32_t dabCount = 0;
    uint32_t tileSlot = 0;
    uint32_t pad0 = 0;
    uint32_t pad1 = 0;
    uint32_t pad2 = 0;
};

static_assert(sizeof(TileJob) == 32, "TileJob must be 32 bytes for GPU std430 SSBO");

// Reusable zero-churn tile binner: groups a batch of PreparedDabs by touched 64x64 tiles
// so both AVX2 (L1 cache resident per tile) and GPU Compute (1 dispatch over all tiles)
// process every tile in a single pass with zero redundant tile lookups.
class TileBinner {
public:
    IntRect bin(const PreparedDab* dabs, size_t count) {
        jobs_.clear();
        dabIndices_.clear();
        tileToIndex_.clear();
        perTileLists_.clear();
        totalTileDabPairs_ = 0;

        IntRect dirty;
        if (!dabs || count == 0) return dirty;

        for (size_t i = 0; i < count; ++i) {
            const PreparedDab& d = dabs[i];
            if (d.empty()) continue;

            dirty.merge(IntRect{d.x0, d.y0, d.x1, d.y1});

            const int tx0 = tileOf(d.x0);
            const int tx1 = tileOf(d.x1 - 1);
            const int ty0 = tileOf(d.y0);
            const int ty1 = tileOf(d.y1 - 1);

            for (int ty = ty0; ty <= ty1; ++ty) {
                const float tileY0 = static_cast<float>(ty * kTileSize);
                const float tileY1 = static_cast<float>((ty + 1) * kTileSize);
                const float closestY = std::clamp(d.y, tileY0, tileY1);
                const float dy = closestY - d.y;
                const float dy2 = dy * dy;
                if (dy2 > d.outer2) continue;

                for (int tx = tx0; tx <= tx1; ++tx) {
                    const float tileX0 = static_cast<float>(tx * kTileSize);
                    const float tileX1 = static_cast<float>((tx + 1) * kTileSize);
                    const float closestX = std::clamp(d.x, tileX0, tileX1);
                    const float dx = closestX - d.x;
                    if (dx * dx + dy2 > d.outer2) continue;

                    const uint64_t key = tileKey(tx, ty);
                    auto [it, inserted] = tileToIndex_.emplace(key, perTileLists_.size());
                    if (inserted) {
                        perTileLists_.emplace_back();
                        jobs_.push_back(TileJob{tx, ty, 0u, 0u, static_cast<uint32_t>(jobs_.size()), 0u, 0u, 0u});
                    }
                    perTileLists_[it->second].push_back(static_cast<uint32_t>(i));
                    ++totalTileDabPairs_;
                }
            }
        }

        // Flatten per-tile dab lists into one contiguous GPU/SIMD-friendly index array.
        dabIndices_.reserve(totalTileDabPairs_);
        for (size_t t = 0; t < jobs_.size(); ++t) {
            const auto& list = perTileLists_[t];
            jobs_[t].dabStart = static_cast<uint32_t>(dabIndices_.size());
            jobs_[t].dabCount = static_cast<uint32_t>(list.size());
            dabIndices_.insert(dabIndices_.end(), list.begin(), list.end());
        }
        return dirty;
    }

    const std::vector<TileJob>& jobs() const { return jobs_; }
    const std::vector<uint32_t>& dabIndices() const { return dabIndices_; }
    size_t totalTileDabPairs() const { return totalTileDabPairs_; }

private:
    std::vector<TileJob> jobs_;
    std::vector<uint32_t> dabIndices_;
    std::unordered_map<uint64_t, size_t> tileToIndex_;
    std::vector<std::vector<uint32_t>> perTileLists_;
    size_t totalTileDabPairs_ = 0;
};

} // namespace prisma

#endif // PRISMA_PAINT_RASTER_TILEBINNING_H
