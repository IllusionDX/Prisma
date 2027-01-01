#ifndef PRISMA_PAINT_STROKEMASK_H
#define PRISMA_PAINT_STROKEMASK_H

#include "paint/blend.h"
#include "paint/intrect.h"
#include "paint/texturemask.h"
#include "paint/tipmask.h"
#include "paint/tilegrid.h"

#include <algorithm>
#include <cstdint>

namespace prisma {

// One stroke's coverage, kept apart from the layer so the stroke composites
// once at a uniform alpha instead of darkening wherever stamps overlap. Sparse
// like the layers, so a small stroke does not allocate a canvas-sized mask.
class StrokeMask {
public:
    void reset(int w, int h) {
        grid_.resize(w, h);
        bounds_ = {};
    }
    bool valid() const { return grid_.valid(); }
    int width() const { return grid_.width(); }
    int height() const { return grid_.height(); }
    const IntRect& bounds() const { return bounds_; }

    // Max-blends a soft round stamp, allocating only the tiles it touches, and
    // returns the rect it changed. `antialias` is the rim band in pixels.
    IntRect stamp(float x, float y, float radius, float hardness, float flow,
                  float antialias = 0.0f, const DabTexture& texture = {});

    // Max-blends an elliptical (flattened/calligraphy) stamp with aspect ratio in (0, 1] and rotation.
    IntRect stampEllipse(float x, float y, float radius, float aspect, float angle,
                         float hardness, float flow, float antialias = 0.0f,
                         const DabTexture& texture = {});

    // The stamp a flat dab falls to when its narrow axis is too thin for the rim band: a
    // rectangle along the long axis whose breadth fades from the middle of the band out
    // and whose short ends are cut by their pixel coverage.
    IntRect stampQuad(float x, float y, float radius, float aspect, float angle,
                      float hardness, float flow, float antialias,
                      const DabTexture& texture);

    // Max-blends a bitmap tip: the coverage of a point is the tip's own, sampled
    // bilinearly, scaled so the tip's width spans `radius` pixels each way from the
    // center. Returns the rect it changed.
    IntRect stampTip(float x, float y, float radius, const uint8_t* alpha, int tipW, int tipH,
                     float flow, float angle = 0.0f, const DabTexture& texture = {},
                     float aspect = 1.0f, bool flipH = false, bool flipV = false);

    // Same as stampTip above, using trilinear mipmap filtering when downscaling `tip`.
    IntRect stampTip(float x, float y, float radius, const TipMask& tip,
                     float flow, float angle = 0.0f, const DabTexture& texture = {},
                     float aspect = 1.0f, bool flipH = false, bool flipV = false);

    float coverage(int x, int y) const {
        const float* p = grid_.at(x, y);
        return p ? *p : 0.0f;
    }
    const TileGrid<1, float>& tiles() const { return grid_; }
    TileGrid<1, float>& mutableTiles() { return grid_; }
    void mergeBounds(const IntRect& rect) { bounds_.merge(rect); }

    // Modulates accumulated stroke coverage once with a texture (post-stroke mode).
    void applyTexture(const DabTexture& texture);

    // Extracts a boundary edge mask (pixels inside the stroke whose neighborhood
    // drops below their own coverage) for Watercolor Edge rendering.
    void extractEdgeMask(StrokeMask& outEdge, int radiusPx, float opacityScale) const;

    // Combines this stroke mask with a secondary Dual Brush mask in-place.
    // dualMode: 0=Multiply, 1=Darken, 2=Subtract, 3=Height, 4=Overlay.
    void combineDual(const StrokeMask& dual, int dualMode);

    // Clips this stroke mask to pixels where `allowed` is non-zero (Anti-overflow).
    void clipToRegion(const TileGrid<1>& allowed);

    // Zeroes the tiles a rect touches without giving them back, so the next dab of a
    // build-up stroke reuses them: such a stroke stamps thousands of dabs and must not
    // allocate a tile for each one.
    void clearRect(const IntRect& rect);

    // A tile of coverage copied in, for a mask that is filled from somewhere else: a stroke
    // painted on a worker arrives one batch of tiles at a time.
    void putTile(uint64_t key, const float* pixels) {
        auto& tile = grid_.ensureTile(keyTileX(key), keyTileY(key));
        std::copy(pixels, pixels + tile.size(), tile.begin());
    }

private:
    TileGrid<1, float> grid_;
    IntRect bounds_;
};

// Composites a coverage grid onto a layer: `color` is r|g<<8|b<<16|a<<24; with
// `erase` the coverage removes alpha instead of painting color, and `blend` mixes
// the color with what is already there before the coverage weighs it in. A stroke's
// float coverage mask and a fill's 8-bit region share the same path.
template <int BPP, typename T, typename MaskT>
void applyCoverage(TileGrid<BPP, T>& dst, const TileGrid<1, MaskT>& coverage, uint32_t color,
                   bool erase, const float* inks = nullptr,
                   BlendMode blend = BlendMode::Normal);

// Writes per-pixel straight RGBA from `colours` directly into `dst` wherever `coverage`
// is non-zero. When `selection` is non-null, its coverage (0..255) weights the
// replacement against the existing pixel; when `alphaLock` is true, existing alpha is
// preserved and fully transparent pixels are left untouched.
template <int BPP, typename T>
void applyCoverageColour(TileGrid<BPP, T>& dst, const TileGrid<1, float>& coverage,
                         const TileGrid<4, float>& colours, float alphaScale, BlendMode blend,
                         const TileGrid<1>* selection = nullptr, bool alphaLock = false);

} // namespace prisma

#endif // PRISMA_PAINT_STROKEMASK_H
