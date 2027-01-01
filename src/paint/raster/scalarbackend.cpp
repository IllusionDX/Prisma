#include "paint/raster/rasterbackend.h"

#include <algorithm>
#include <chrono>
#include <cmath>

#if defined(_MSC_VER)
#pragma float_control(precise, on)
#pragma fp_contract(off)
#endif

namespace prisma {

namespace {

inline uint8_t evalDabPixelStrict(const PreparedDab& d, int px, int py, const DabTexture& texture) {
    const float dx = (float(px) + 0.5f) - d.x;
    const float dy = (float(py) + 0.5f) - d.y;
    const float dist2 = dx * dx + dy * dy;
    if (dist2 >= d.outer2) return 0u;

    float val = d.scaleAlpha;
    if (dist2 > d.inner2) {
        const float dist = std::sqrt(dist2);
        float cov = 1.0f;
        if ((d.flags & kDabFlagProfile) != 0u) {
            const float dn = dist * d.invRadius;
            if (dn > d.profile) {
                const float e = (dn - d.profile) * d.invSpan;
                cov = dn >= d.join ? 2.0f * (1.0f - e) * (1.0f - e) : 1.0f - 2.0f * e * e;
            }
        }
        if (d.aaBand > 0.0f) {
            const float rim = (d.radius - dist) / d.aaBand;
            if (rim < 1.0f) cov *= rim > 0.0f ? rim : 0.0f;
        }
        val = cov * d.scaleAlpha;
    }

    if (texture.active()) val *= texture.scaleCoverage(float(px) + 0.5f, float(py) + 0.5f);
    return static_cast<uint8_t>(std::clamp(val, 0.0f, 255.0f));
}

class ScalarRasterBackend final : public BrushRasterBackend {
public:
    RasterBackendKind kind() const override { return RasterBackendKind::Scalar; }
    const char* name() const override { return "Scalar"; }
    std::string deviceName() const override { return "CPU Scalar (IEEE-754 Reference)"; }

    IntRect stampRoundBatch(StrokeMask& mask, const PreparedDab* dabs, size_t count,
                            const DabTexture& texture) override {
        IntRect dirty;
        if (!mask.valid() || !dabs || count == 0) return dirty;

        const auto t0 = std::chrono::steady_clock::now();
        TileGrid<1>& grid = mask.mutableTiles();
        uint64_t touchedTiles = 0;

        for (size_t i = 0; i < count; ++i) {
            const PreparedDab& d = dabs[i];
            if (d.empty()) continue;

            grid.include(d.x0, d.y0);
            grid.include(d.x1 - 1, d.y1 - 1);
            dirty.merge(IntRect{d.x0, d.y0, d.x1, d.y1});

            const int tx0 = tileOf(d.x0);
            const int tx1 = tileOf(d.x1 - 1);
            const int ty0 = tileOf(d.y0);
            const int ty1 = tileOf(d.y1 - 1);

            for (int ty = ty0; ty <= ty1; ++ty) {
                const int row0 = std::max(d.y0, ty * kTileSize);
                const int row1 = std::min(d.y1, (ty + 1) * kTileSize);
                for (int tx = tx0; tx <= tx1; ++tx) {
                    const int col0 = std::max(d.x0, tx * kTileSize);
                    const int col1 = std::min(d.x1, (tx + 1) * kTileSize);
                    ++touchedTiles;

                    uint8_t* data = nullptr;
                    if (TileGrid<1>::Tile* existing = grid.tile(tx, ty))
                        data = existing->data();

                    for (int py = row0; py < row1; ++py) {
                        const size_t rowOff = static_cast<size_t>(py & kTileMask) * kTileSize;
                        for (int pxi = col0; pxi < col1; ++pxi) {
                            const uint8_t v = evalDabPixelStrict(d, pxi, py, texture);
                            if (v == 0u) continue;
                            const size_t o = rowOff + static_cast<size_t>(pxi & kTileMask);
                            const uint8_t cur = data ? data[o] : 0u;
                            if (v > cur) {
                                if (!data) data = grid.ensureTile(tx, ty).data();
                                data[o] = v;
                            }
                        }
                    }
                }
            }
        }

        if (!dirty.empty()) mask.mergeBounds(dirty);
        const auto t1 = std::chrono::steady_clock::now();
        stats_.totalBatches += 1;
        stats_.totalDabs += count;
        stats_.totalTiles += touchedTiles;
        stats_.scalarDispatches += 1;
        stats_.lastBatchMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
        return dirty;
    }
};

} // namespace

IntRect BrushRasterBackend::stampTip(StrokeMask& mask, float x, float y, float radius,
                                     const uint8_t* alpha, int tipW, int tipH,
                                     float flow, float angle, const DabTexture& texture) {
    return mask.stampTip(x, y, radius, alpha, tipW, tipH, flow, angle, texture);
}

std::unique_ptr<BrushRasterBackend> createScalarRasterBackend() {
    return std::make_unique<ScalarRasterBackend>();
}

} // namespace prisma
