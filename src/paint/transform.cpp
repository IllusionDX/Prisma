#include "paint/document.h"
#include "paint/raster/vulkancompositor.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <unordered_set>
#include <vector>

namespace prisma {

struct Document::TransformSession {
    int layerIndex = -1;
    uint64_t layerId = 0;
    int width = 0;
    int height = 0;

    // Extracted source patch (tight bounding box of active layer or selection).
    int srcX0 = 0;
    int srcY0 = 0;
    int srcW = 0;
    int srcH = 0;
    std::vector<uint8_t> srcRgba; // straight RGBA8, size = srcW * srcH * 4

    // Full untouched original layer snapshot (for cancel & lazy undo capture).
    TileGrid<4, uint8_t> origGrid;
    // Layer with the floating selection cut out (empty when transforming whole layer).
    TileGrid<4, uint8_t> baseGrid;
    bool hasBaseBackground = false;

    TileEdit undoEdit;
    std::unordered_set<uint64_t> capturedKeys;

    // Last rendered destination bounding box (clamped to canvas) for minimal dirty updates.
    int prevX0 = 0;
    int prevY0 = 0;
    int prevX1 = -1;
    int prevY1 = -1;

    // Live overlay state read directly by Vulkan / D3D11 / OpenGL3 viewports.
    float quad[8] = {};
    float pivotX = 0.0f;
    float pivotY = 0.0f;
    int32_t hoverHandle = -1;
};

void Document::TransformSessionDeleter::operator()(TransformSession* p) const {
    delete p;
}

namespace {

TileState captureRgba8Tile(const TileGrid<4, uint8_t>& grid, uint64_t key) {
    TileState state;
    state.key = key;
    if (const auto* tile = grid.tile(keyTileX(key), keyTileY(key))) {
        state.present = true;
        state.pixels = TypedTile<4, uint8_t>{*tile};
    }
    return state;
}

// Closed-form projective homography mapping unit square (0,0),(1,0),(1,1),(0,1)
// to arbitrary quad (x0,y0),(x1,y1),(x2,y2),(x3,y3) (Heckbert 1989), then inverted
// via exact 3x3 adjugate so (px, py) -> (u, v) in [0, 1]^2.
struct InvHomography {
    double m[9] = {};
    bool valid = false;
};

InvHomography computeInvHomography(const float q[8]) {
    const double x0 = q[0], y0 = q[1]; // TL (0,0)
    const double x1 = q[2], y1 = q[3]; // TR (1,0)
    const double x2 = q[4], y2 = q[5]; // BR (1,1)
    const double x3 = q[6], y3 = q[7]; // BL (0,1)

    const double dx1 = x1 - x2;
    const double dx2 = x3 - x2;
    const double dx3 = x0 - x1 + x2 - x3;
    const double dy1 = y1 - y2;
    const double dy2 = y3 - y2;
    const double dy3 = y0 - y1 + y2 - y3;

    double a, b, c, d, e, f, g, h;
    if (std::abs(dx3) < 1e-9 && std::abs(dy3) < 1e-9) {
        // Pure affine transform (parallel edges)
        a = x1 - x0;
        b = x2 - x1;
        c = x0;
        d = y1 - y0;
        e = y2 - y1;
        f = y0;
        g = 0.0;
        h = 0.0;
    } else {
        const double det = dx1 * dy2 - dx2 * dy1;
        if (std::abs(det) < 1e-12) return {};
        g = (dx3 * dy2 - dx2 * dy3) / det;
        h = (dx1 * dy3 - dx3 * dy1) / det;
        a = x1 - x0 + g * x1;
        b = x3 - x0 + h * x3;
        c = x0;
        d = y1 - y0 + g * y1;
        e = y3 - y0 + h * y3;
        f = y0;
    }

    // Forward matrix F = [a b c; d e f; g h 1].
    // Adjugate (inverse up to scale, which cancels in perspective divide):
    InvHomography inv;
    inv.m[0] = e - f * h;
    inv.m[1] = c * h - b;
    inv.m[2] = b * f - c * e;
    inv.m[3] = f * g - d;
    inv.m[4] = a - c * g;
    inv.m[5] = c * d - a * f;
    inv.m[6] = d * h - e * g;
    inv.m[7] = b * g - a * h;
    inv.m[8] = a * e - b * d;

    const double detF = a * inv.m[0] + b * inv.m[3] + c * inv.m[6];
    if (std::abs(detF) < 1e-12) return {};
    inv.valid = true;
    return inv;
}

inline void fetchPremul(const std::vector<uint8_t>& src, int w, int h, int x, int y,
                        float& r, float& g, float& b, float& a) {
    if (x < 0 || y < 0 || x >= w || y >= h) {
        r = g = b = a = 0.0f;
        return;
    }
    const uint8_t* p = src.data() + (static_cast<size_t>(y) * w + x) * 4u;
    if (p[3] == 0u) {
        r = g = b = a = 0.0f;
        return;
    }
    const float af = p[3] * (1.0f / 255.0f);
    r = p[0] * af;
    g = p[1] * af;
    b = p[2] * af;
    a = static_cast<float>(p[3]);
}

inline void sampleNearest(const std::vector<uint8_t>& src, int w, int h,
                          float sx, float sy, uint8_t out[4]) {
    const int ix = static_cast<int>(std::floor(sx));
    const int iy = static_cast<int>(std::floor(sy));
    if (ix < 0 || iy < 0 || ix >= w || iy >= h) {
        out[0] = out[1] = out[2] = out[3] = 0u;
        return;
    }
    const uint8_t* p = src.data() + (static_cast<size_t>(iy) * w + ix) * 4u;
    out[0] = p[0];
    out[1] = p[1];
    out[2] = p[2];
    out[3] = p[3];
}

inline void sampleBilinear(const std::vector<uint8_t>& src, int w, int h,
                           float sx, float sy, uint8_t out[4]) {
    // Pixel-center convention: sample at (sx - 0.5, sy - 0.5)
    const float gx = sx - 0.5f;
    const float gy = sy - 0.5f;
    const int x0 = static_cast<int>(std::floor(gx));
    const int y0 = static_cast<int>(std::floor(gy));
    const float fx = gx - static_cast<float>(x0);
    const float fy = gy - static_cast<float>(y0);

    const float w00 = (1.0f - fx) * (1.0f - fy);
    const float w10 = fx * (1.0f - fy);
    const float w01 = (1.0f - fx) * fy;
    const float w11 = fx * fy;

    float r00, g00, b00, a00;
    float r10, g10, b10, a10;
    float r01, g01, b01, a01;
    float r11, g11, b11, a11;
    fetchPremul(src, w, h, x0,     y0,     r00, g00, b00, a00);
    fetchPremul(src, w, h, x0 + 1, y0,     r10, g10, b10, a10);
    fetchPremul(src, w, h, x0,     y0 + 1, r01, g01, b01, a01);
    fetchPremul(src, w, h, x0 + 1, y0 + 1, r11, g11, b11, a11);

    const float a = a00 * w00 + a10 * w10 + a01 * w01 + a11 * w11;
    if (a < 0.5f) {
        out[0] = out[1] = out[2] = out[3] = 0u;
        return;
    }
    const float r = r00 * w00 + r10 * w10 + r01 * w01 + r11 * w11;
    const float g = g00 * w00 + g10 * w10 + g01 * w01 + g11 * w11;
    const float b = b00 * w00 + b10 * w10 + b01 * w01 + b11 * w11;
    const float invA = 255.0f / a;
    out[0] = static_cast<uint8_t>(std::clamp(r * invA + 0.5f, 0.0f, 255.0f));
    out[1] = static_cast<uint8_t>(std::clamp(g * invA + 0.5f, 0.0f, 255.0f));
    out[2] = static_cast<uint8_t>(std::clamp(b * invA + 0.5f, 0.0f, 255.0f));
    out[3] = static_cast<uint8_t>(std::clamp(a + 0.5f, 0.0f, 255.0f));
}

inline float catmullRomWeight(float x) {
    const float ax = std::abs(x);
    if (ax <= 1.0f) return 1.5f * ax * ax * ax - 2.5f * ax * ax + 1.0f;
    if (ax < 2.0f) return -0.5f * ax * ax * ax + 2.5f * ax * ax - 4.0f * ax + 2.0f;
    return 0.0f;
}

inline void sampleBicubic(const std::vector<uint8_t>& src, int w, int h,
                          float sx, float sy, uint8_t out[4]) {
    const float gx = sx - 0.5f;
    const float gy = sy - 0.5f;
    const int x0 = static_cast<int>(std::floor(gx));
    const int y0 = static_cast<int>(std::floor(gy));
    const float fx = gx - static_cast<float>(x0);
    const float fy = gy - static_cast<float>(y0);

    float wx[4] = {
        catmullRomWeight(fx + 1.0f),
        catmullRomWeight(fx),
        catmullRomWeight(1.0f - fx),
        catmullRomWeight(2.0f - fx)
    };
    float wy[4] = {
        catmullRomWeight(fy + 1.0f),
        catmullRomWeight(fy),
        catmullRomWeight(1.0f - fy),
        catmullRomWeight(2.0f - fy)
    };

    float sumR = 0.0f, sumG = 0.0f, sumB = 0.0f, sumA = 0.0f;
    for (int j = 0; j < 4; ++j) {
        const float yw = wy[j];
        if (yw == 0.0f) continue;
        const int iy = y0 - 1 + j;
        for (int i = 0; i < 4; ++i) {
            const float wt = yw * wx[i];
            if (wt == 0.0f) continue;
            float r, g, b, a;
            fetchPremul(src, w, h, x0 - 1 + i, iy, r, g, b, a);
            sumR += r * wt;
            sumG += g * wt;
            sumB += b * wt;
            sumA += a * wt;
        }
    }

    const float a = std::clamp(sumA, 0.0f, 255.0f);
    if (a < 0.5f) {
        out[0] = out[1] = out[2] = out[3] = 0u;
        return;
    }
    const float invA = 255.0f / a;
    out[0] = static_cast<uint8_t>(std::clamp(sumR * invA + 0.5f, 0.0f, 255.0f));
    out[1] = static_cast<uint8_t>(std::clamp(sumG * invA + 0.5f, 0.0f, 255.0f));
    out[2] = static_cast<uint8_t>(std::clamp(sumB * invA + 0.5f, 0.0f, 255.0f));
    out[3] = static_cast<uint8_t>(std::clamp(a + 0.5f, 0.0f, 255.0f));
}

inline void compositeOverStraight(const uint8_t dst[4], const uint8_t src[4], uint8_t out[4]) {
    if (src[3] == 0u) {
        out[0] = dst[0]; out[1] = dst[1]; out[2] = dst[2]; out[3] = dst[3];
        return;
    }
    if (src[3] == 255u || dst[3] == 0u) {
        out[0] = src[0]; out[1] = src[1]; out[2] = src[2]; out[3] = src[3];
        return;
    }
    const float sa = src[3] * (1.0f / 255.0f);
    const float da = dst[3] * (1.0f / 255.0f);
    const float oa = sa + da * (1.0f - sa);
    const float invOa = 1.0f / oa;
    out[0] = static_cast<uint8_t>(std::clamp((src[0] * sa + dst[0] * da * (1.0f - sa)) * invOa + 0.5f, 0.0f, 255.0f));
    out[1] = static_cast<uint8_t>(std::clamp((src[1] * sa + dst[1] * da * (1.0f - sa)) * invOa + 0.5f, 0.0f, 255.0f));
    out[2] = static_cast<uint8_t>(std::clamp((src[2] * sa + dst[2] * da * (1.0f - sa)) * invOa + 0.5f, 0.0f, 255.0f));
    out[3] = static_cast<uint8_t>(std::clamp(oa * 255.0f + 0.5f, 0.0f, 255.0f));
}

} // namespace

bool Document::isTransformActive() const {
    return transform_ != nullptr;
}

Document::TransformOverlay Document::transformOverlay() const {
    TransformOverlay ov;
    if (!transform_) return ov;
    ov.active = true;
    std::memcpy(ov.quad, transform_->quad, sizeof(ov.quad));
    ov.pivotX = transform_->pivotX;
    ov.pivotY = transform_->pivotY;
    ov.hoverHandle = transform_->hoverHandle;
    return ov;
}

bool Document::beginTransform(int32_t outBoundsXywh[4]) {
    if (transform_) cancelTransform();
    if (liquify_) endLiquify();
    if (width_ <= 0 || height_ <= 0 || active_ < 0 || active_ >= count()) return false;

    Layer& layer = layers_[static_cast<size_t>(active_)];
    if (layer.isFolder() || isLayerEffectivelyLocked(active_)) return false;

    auto* srcGrid = std::get_if<TileGrid<4, uint8_t>>(&layer.pixels.data());
    if (!srcGrid) return false;

    // Scan tight non-transparent bounding box (intersected with selection mask if active).
    int bx0 = width_, by0 = height_, bx1 = -1, by1 = -1;
    const bool useSel = hasSelection_;
    const int ntx = (width_ + kTileSize - 1) / kTileSize;
    const int nty = (height_ + kTileSize - 1) / kTileSize;

    for (int ty = 0; ty < nty; ++ty) {
        const int y0 = ty * kTileSize;
        const int y1 = std::min(height_, y0 + kTileSize);
        for (int tx = 0; tx < ntx; ++tx) {
            const auto* tile = srcGrid->tile(tx, ty);
            if (!tile) continue;
            const TileGrid<1>::Tile* selTile = useSel ? selectionMask_.tile(tx, ty) : nullptr;
            if (useSel && !selTile) continue;

            const int x0 = tx * kTileSize;
            const int x1 = std::min(width_, x0 + kTileSize);
            for (int py = y0; py < y1; ++py) {
                const int ly = py - y0;
                for (int px = x0; px < x1; ++px) {
                    const int lx = px - x0;
                    const size_t idx = static_cast<size_t>(ly) * kTileSize + lx;
                    if (useSel && (*selTile)[idx] == 0u) continue;
                    if ((*tile)[idx * 4u + 3u] == 0u) continue;
                    if (px < bx0) bx0 = px;
                    if (py < by0) by0 = py;
                    if (px > bx1) bx1 = px;
                    if (py > by1) by1 = py;
                }
            }
        }
    }

    if (bx1 < bx0 || by1 < by0) return false; // Empty layer / empty selection

    auto session = std::make_unique<TransformSession>();
    session->layerIndex = active_;
    session->layerId = layer.id;
    session->width = width_;
    session->height = height_;
    session->srcX0 = bx0;
    session->srcY0 = by0;
    session->srcW = bx1 - bx0 + 1;
    session->srcH = by1 - by0 + 1;
    session->origGrid = *srcGrid;
    session->undoEdit.layer = active_;
    session->hasBaseBackground = useSel;

    session->srcRgba.assign(static_cast<size_t>(session->srcW) * session->srcH * 4u, 0u);
    if (useSel) {
        session->baseGrid = *srcGrid;
    } else {
        session->baseGrid.resize(width_, height_);
    }

    // Extract floating patch and (if selection) cut it out from baseGrid.
    for (int py = by0; py <= by1; ++py) {
        for (int px = bx0; px <= bx1; ++px) {
            const uint8_t* p = srcGrid->at(px, py);
            if (!p || p[3] == 0u) continue;
            const uint8_t mask = useSel ? selectionMask_.pixel(px, py) : 255u;
            if (mask == 0u) continue;

            uint8_t* dst = session->srcRgba.data() +
                           (static_cast<size_t>(py - by0) * session->srcW + (px - bx0)) * 4u;
            dst[0] = p[0];
            dst[1] = p[1];
            dst[2] = p[2];
            dst[3] = static_cast<uint8_t>((static_cast<uint32_t>(p[3]) * mask + 127u) / 255u);

            if (useSel) {
                uint8_t* bp = session->baseGrid.ensureTile(tileOf(px), tileOf(py)).data() +
                              (static_cast<size_t>(py & kTileMask) * kTileSize + (px & kTileMask)) * 4u;
                const uint8_t rem = static_cast<uint8_t>(255u - mask);
                bp[3] = static_cast<uint8_t>((static_cast<uint32_t>(bp[3]) * rem + 127u) / 255u);
                if (bp[3] == 0u) { bp[0] = bp[1] = bp[2] = 0u; }
            }
        }
    }

    const float fx0 = static_cast<float>(bx0);
    const float fy0 = static_cast<float>(by0);
    const float fx1 = static_cast<float>(bx1 + 1);
    const float fy1 = static_cast<float>(by1 + 1);
    session->quad[0] = fx0; session->quad[1] = fy0; // TL
    session->quad[2] = fx1; session->quad[3] = fy0; // TR
    session->quad[4] = fx1; session->quad[5] = fy1; // BR
    session->quad[6] = fx0; session->quad[7] = fy1; // BL
    session->pivotX = 0.5f * (fx0 + fx1);
    session->pivotY = 0.5f * (fy0 + fy1);
    session->prevX0 = bx0;
    session->prevY0 = by0;
    session->prevX1 = bx1;
    session->prevY1 = by1;

    if (outBoundsXywh) {
        outBoundsXywh[0] = bx0;
        outBoundsXywh[1] = by0;
        outBoundsXywh[2] = session->srcW;
        outBoundsXywh[3] = session->srcH;
    }

    transform_.reset(session.release());
    return true;
}

void Document::setTransformOverlay(const float quad[8], float pivotX, float pivotY, int32_t hoverHandle) {
    if (!transform_ || !quad) return;
    std::memcpy(transform_->quad, quad, sizeof(transform_->quad));
    transform_->pivotX = pivotX;
    transform_->pivotY = pivotY;
    transform_->hoverHandle = hoverHandle;
}

void Document::updateTransform(const float quad[8], int32_t interpMode,
                               float pivotX, float pivotY, int32_t hoverHandle) {
    if (!transform_ || !quad) return;
    setTransformOverlay(quad, pivotX, pivotY, hoverHandle);

    if (transform_->layerIndex < 0 || transform_->layerIndex >= count()) return;
    Layer& target = layers_[static_cast<size_t>(transform_->layerIndex)];
    auto* dstGrid = std::get_if<TileGrid<4, uint8_t>>(&target.pixels.data());
    if (!dstGrid) return;

    const InvHomography inv = computeInvHomography(quad);

    // Compute new quad bounding box clamped to canvas.
    float minX = quad[0], maxX = quad[0];
    float minY = quad[1], maxY = quad[1];
    for (int i = 1; i < 4; ++i) {
        minX = std::min(minX, quad[i * 2]);
        maxX = std::max(maxX, quad[i * 2]);
        minY = std::min(minY, quad[i * 2 + 1]);
        maxY = std::max(maxY, quad[i * 2 + 1]);
    }
    const bool newInCanvas = (maxX >= 0.0f && minX < static_cast<float>(width_) &&
                              maxY >= 0.0f && minY < static_cast<float>(height_));
    const int newX0 = newInCanvas ? std::clamp(static_cast<int>(std::floor(minX)) - 1, 0, width_ - 1) : 0;
    const int newY0 = newInCanvas ? std::clamp(static_cast<int>(std::floor(minY)) - 1, 0, height_ - 1) : 0;
    const int newX1 = newInCanvas ? std::clamp(static_cast<int>(std::ceil(maxX)) + 1, 0, width_ - 1) : -1;
    const int newY1 = newInCanvas ? std::clamp(static_cast<int>(std::ceil(maxY)) + 1, 0, height_ - 1) : -1;

    // Dirty union of previous quad bbox and new quad bbox so old pixels are cleanly erased.
    int ux0 = newX0, uy0 = newY0, ux1 = newX1, uy1 = newY1;
    const bool hasPrev = (transform_->prevX1 >= transform_->prevX0 && transform_->prevY1 >= transform_->prevY0);
    if (hasPrev) {
        if (newInCanvas) {
            ux0 = std::min(ux0, transform_->prevX0);
            uy0 = std::min(uy0, transform_->prevY0);
            ux1 = std::max(ux1, transform_->prevX1);
            uy1 = std::max(uy1, transform_->prevY1);
        } else {
            ux0 = transform_->prevX0;
            uy0 = transform_->prevY0;
            ux1 = transform_->prevX1;
            uy1 = transform_->prevY1;
        }
    }
    if (ux1 < ux0 || uy1 < uy0) {
        transform_->prevX0 = newX0; transform_->prevY0 = newY0;
        transform_->prevX1 = newX1; transform_->prevY1 = newY1;
        return;
    }

    // Center homogeneous w sign: rejects inverted-w projective artifacts on extreme/bowtie quads.
    const double centerX = 0.25 * (static_cast<double>(quad[0]) + quad[2] + quad[4] + quad[6]);
    const double centerY = 0.25 * (static_cast<double>(quad[1]) + quad[3] + quad[5] + quad[7]);
    const double wCenter = inv.valid ? (inv.m[6] * centerX + inv.m[7] * centerY + inv.m[8]) : 0.0;
    const double wSign = (wCenter < 0.0) ? -1.0 : 1.0;

    const int tx0 = ux0 / kTileSize;
    const int tx1 = ux1 / kTileSize;
    const int ty0 = uy0 / kTileSize;
    const int ty1 = uy1 / kTileSize;

    const float srcWf = static_cast<float>(transform_->srcW);
    const float srcHf = static_cast<float>(transform_->srcH);
    const bool hasBase = transform_->hasBaseBackground;

    std::vector<uint64_t> dirtyKeys;
    dirtyKeys.reserve(static_cast<size_t>(tx1 - tx0 + 1) * static_cast<size_t>(ty1 - ty0 + 1));

    for (int ty = ty0; ty <= ty1; ++ty) {
        const int py0 = std::max(uy0, ty * kTileSize);
        const int py1 = std::min(uy1, (ty + 1) * kTileSize - 1);
        for (int tx = tx0; tx <= tx1; ++tx) {
            const int px0 = std::max(ux0, tx * kTileSize);
            const int px1 = std::min(ux1, (tx + 1) * kTileSize - 1);
            const uint64_t key = tileKey(tx, ty);

            if (transform_->capturedKeys.insert(key).second) {
                transform_->undoEdit.tiles.push_back(captureRgba8Tile(transform_->origGrid, key));
            }

            const TileGrid<4, uint8_t>::Tile* baseTile = hasBase ? transform_->baseGrid.tile(tx, ty) : nullptr;
            uint8_t* dstTile = nullptr;
            if (auto* existing = dstGrid->tile(tx, ty)) {
                dstTile = existing->data();
            }

            bool wroteNonZero = false;
            for (int py = py0; py <= py1; ++py) {
                const double cy = static_cast<double>(py) + 0.5;
                const double uRow = inv.m[1] * cy + inv.m[2];
                const double vRow = inv.m[4] * cy + inv.m[5];
                const double wRow = inv.m[7] * cy + inv.m[8];
                const int ly = py - ty * kTileSize;

                for (int px = px0; px <= px1; ++px) {
                    const int lx = px - tx * kTileSize;
                    const size_t off = (static_cast<size_t>(ly) * kTileSize + lx) * 4u;

                    uint8_t bg[4] = {0u, 0u, 0u, 0u};
                    if (baseTile) {
                        bg[0] = (*baseTile)[off];
                        bg[1] = (*baseTile)[off + 1];
                        bg[2] = (*baseTile)[off + 2];
                        bg[3] = (*baseTile)[off + 3];
                    }

                    uint8_t fg[4] = {0u, 0u, 0u, 0u};
                    if (inv.valid && newInCanvas && px >= newX0 && px <= newX1 && py >= newY0 && py <= newY1) {
                        const double cx = static_cast<double>(px) + 0.5;
                        const double w = inv.m[6] * cx + wRow;
                        if (w * wSign > 1e-9) {
                            const double invW = 1.0 / w;
                            const double u = (inv.m[0] * cx + uRow) * invW;
                            const double v = (inv.m[3] * cx + vRow) * invW;
                            if (u >= 0.0 && u <= 1.0 && v >= 0.0 && v <= 1.0) {
                                const float sx = static_cast<float>(u) * srcWf;
                                const float sy = static_cast<float>(v) * srcHf;
                                if (interpMode == 2) {
                                    sampleNearest(transform_->srcRgba, transform_->srcW, transform_->srcH, sx, sy, fg);
                                } else if (interpMode == 1) {
                                    sampleBicubic(transform_->srcRgba, transform_->srcW, transform_->srcH, sx, sy, fg);
                                } else {
                                    sampleBilinear(transform_->srcRgba, transform_->srcW, transform_->srcH, sx, sy, fg);
                                }
                            }
                        }
                    }

                    uint8_t outPx[4];
                    compositeOverStraight(bg, fg, outPx);

                    if (outPx[3] != 0u) {
                        if (!dstTile) {
                            dstTile = dstGrid->ensureTile(tx, ty).data();
                        }
                        wroteNonZero = true;
                    }
                    if (dstTile) {
                        dstTile[off]     = outPx[0];
                        dstTile[off + 1] = outPx[1];
                        dstTile[off + 2] = outPx[2];
                        dstTile[off + 3] = outPx[3];
                    }
                }
            }

            if (dstTile || wroteNonZero) {
                dirtyKeys.push_back(key);
            }
        }
    }

    transform_->prevX0 = newX0;
    transform_->prevY0 = newY0;
    transform_->prevX1 = newX1;
    transform_->prevY1 = newY1;

    if (!dirtyKeys.empty()) {
        noteLayerTilesMutated(transform_->layerId, dirtyKeys);
    }
    markDirty(ux0, uy0, ux1 + 1, uy1 + 1);
}

void Document::commitTransform() {
    if (!transform_) return;
    const bool hadSelectionFloat = transform_->hasBaseBackground;
    TileEdit edit = std::move(transform_->undoEdit);
    transform_.reset();
    if (hadSelectionFloat) {
        clearSelection();
    }
    if (!edit.tiles.empty()) {
        pushStep(std::move(edit));
    }
}

void Document::cancelTransform() {
    if (!transform_) return;
    const int layerIdx = transform_->layerIndex;
    const uint64_t layerId = transform_->layerId;
    if (layerIdx >= 0 && layerIdx < count() && !transform_->capturedKeys.empty()) {
        Layer& target = layers_[static_cast<size_t>(layerIdx)];
        if (auto* dstGrid = std::get_if<TileGrid<4, uint8_t>>(&target.pixels.data())) {
            std::vector<uint64_t> dirtyKeys;
            dirtyKeys.reserve(transform_->capturedKeys.size());
            int ux0 = width_, uy0 = height_, ux1 = -1, uy1 = -1;
            for (const auto& entry : transform_->undoEdit.tiles) {
                const int tx = keyTileX(entry.key);
                const int ty = keyTileY(entry.key);
                if (const auto* origTile = transform_->origGrid.tile(tx, ty)) {
                    auto& dst = dstGrid->ensureTile(tx, ty);
                    std::memcpy(dst.data(), origTile->data(), std::min(dst.size(), origTile->size()));
                } else {
                    dstGrid->dropTile(tx, ty);
                }
                dirtyKeys.push_back(entry.key);
                ux0 = std::min(ux0, tx * kTileSize);
                uy0 = std::min(uy0, ty * kTileSize);
                ux1 = std::max(ux1, std::min(width_ - 1, (tx + 1) * kTileSize - 1));
                uy1 = std::max(uy1, std::min(height_ - 1, (ty + 1) * kTileSize - 1));
            }
            if (!dirtyKeys.empty()) {
                noteLayerTilesMutated(layerId, dirtyKeys);
            }
            if (ux1 >= ux0 && uy1 >= uy0) {
                markDirty(ux0, uy0, ux1 + 1, uy1 + 1);
            }
        }
    }
    transform_.reset();
}

} // namespace prisma
