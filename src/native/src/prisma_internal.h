#ifndef PRISMA_NATIVE_INTERNAL_H
#define PRISMA_NATIVE_INTERNAL_H

#include "prisma/prisma_engine.h"

#include "paint/blend.h"
#include "paint/colorspace.h"
#include "paint/curve.h"
#include "paint/document.h"
#include "paint/painter.h"
#include "paint/raster/vulkancompositor.h"
#include "paint/tilegrid.h"

#include <algorithm>
#include <cstring>
#include <vector>

struct PrismaDocument {
    prisma::Document doc;
    prisma::Painter painter;
    prisma::Curve pressureCurve;
    uint32_t colorRgba = 0xFF000000u;
    bool erase = false;
    std::vector<prisma::TileCoord> pendingDirty;

    void initDefault(int width, int height, double dpi, uint32_t backgroundRgba = 0xFFFFFFFFu,
                     prisma::PixelFormat format = {}) {
        const int w = std::max(1, width);
        const int h = std::max(1, height);
        doc.reset(w, h, format, dpi);
        // A document of color is sRGB until a file says otherwise; one of inks has no space
        // of its own until an inks profile arrives with the picture.
        if (format.mode == prisma::ColorMode::RGB)
            doc.setColorSpace(prisma::wellKnownSpace(prisma::WellKnownSpace::SRgb));
        if (doc.count() == 0) {
            doc.addLayer("Background", 0);
        } else {
            doc.layers()[0].name = "Background";
        }

        // A fresh document is one layer. A white page is that layer painted, not a second
        // background layer; a transparent page leaves it empty. The paint leaves no undo
        // step: a new document has nothing to take back.
        if (backgroundRgba != 0) fillLayerSolid(0, backgroundRgba);

        doc.clearHistory();
        doc.markSaved();
        doc.markAllDirty();
        if (doc.gpuCompositor() && doc.gpuCompositor()->hasPresentSurface()) {
            // Keep dirtyPending_ populated so the next GPU present repaints the new canvas.
            pendingDirty.clear();
        } else {
            doc.recomposite();
            pendingDirty.clear();
        }
    }

    void fillLayerSolid(int layerIndex, uint32_t rgba) {
        if (layerIndex < 0 || layerIndex >= doc.count()) return;
        // A fill whose color has no alpha is a clear: blending it writes nothing, so the erase
        // path is what has to run.
        if ((rgba >> 24) == 0) {
            doc.clearLayer(layerIndex);
            return;
        }
        prisma::TileGrid<1> cov;
        cov.resize(doc.width(), doc.height());
        const int tilesX = (doc.width() + prisma::kTileSize - 1) / prisma::kTileSize;
        const int tilesY = (doc.height() + prisma::kTileSize - 1) / prisma::kTileSize;
        for (int ty = 0; ty < tilesY; ++ty) {
            const int rows = std::min(prisma::kTileSize, doc.height() - ty * prisma::kTileSize);
            for (int tx = 0; tx < tilesX; ++tx) {
                const int cols = std::min(prisma::kTileSize, doc.width() - tx * prisma::kTileSize);
                auto& tile = cov.ensureTile(tx, ty);
                for (int r = 0; r < rows; ++r) {
                    std::memset(tile.data() + static_cast<size_t>(r) * prisma::kTileSize,
                                255, static_cast<size_t>(cols));
                }
            }
        }
        doc.applyFill(layerIndex, cov, rgba);
    }

    void collectDirty() {
        auto fresh = doc.takeDirtyTiles();
        if (!fresh.empty()) {
            pendingDirty.insert(pendingDirty.end(), fresh.begin(), fresh.end());
        }
    }
};

namespace prisma_native {

inline bool validLayer(const PrismaDocument* d, int32_t index) {
    return d != nullptr && index >= 0 && index < d->doc.count();
}

inline prisma::BlendMode clampBlend(int32_t mode) {
    if (mode < 0 || mode >= prisma::kBlendModeCount) return prisma::BlendMode::Normal;
    return static_cast<prisma::BlendMode>(mode);
}

PrismaResult readCompositeRect(PrismaDocument* d,
                               int32_t x, int32_t y, int32_t width, int32_t height,
                               uint8_t* outBuf, int32_t outStride,
                               bool premulBgra);

} // namespace prisma_native

#endif // PRISMA_NATIVE_INTERNAL_H
