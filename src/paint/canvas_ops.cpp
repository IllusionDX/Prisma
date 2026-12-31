#include "paint/document.h"

#include "paint/pixelops.h"
#include "paint/raster/vulkancompositor.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace prisma {
namespace {

constexpr int kMaxCanvasDim = 16384;
constexpr double kPi = 3.14159265358979323846;

inline float kernelWeight(float x, Document::ResizeInterpolation interp) {
    const float ax = std::abs(x);
    switch (interp) {
    case Document::ResizeInterpolation::Nearest:
        return ax < 0.5f ? 1.0f : 0.0f;
    case Document::ResizeInterpolation::Bilinear:
        return ax < 1.0f ? (1.0f - ax) : 0.0f;
    case Document::ResizeInterpolation::Bicubic: {
        // Catmull-Rom (a = -0.5)
        if (ax < 1.0f) return (1.5f * ax - 2.5f) * ax * ax + 1.0f;
        if (ax < 2.0f) return ((-0.5f * ax + 2.5f) * ax - 4.0f) * ax + 2.0f;
        return 0.0f;
    }
    case Document::ResizeInterpolation::Lanczos3: {
        if (ax < 1e-6f) return 1.0f;
        if (ax >= 3.0f) return 0.0f;
        const double px = kPi * static_cast<double>(ax);
        const double px3 = px / 3.0;
        return static_cast<float>((std::sin(px) / px) * (std::sin(px3) / px3));
    }
    }
    return 0.0f;
}

inline float kernelRadius(Document::ResizeInterpolation interp) {
    switch (interp) {
    case Document::ResizeInterpolation::Nearest:  return 0.5f;
    case Document::ResizeInterpolation::Bilinear: return 1.0f;
    case Document::ResizeInterpolation::Bicubic:  return 2.0f;
    case Document::ResizeInterpolation::Lanczos3: return 3.0f;
    }
    return 1.0f;
}

struct AxisTap {
    int src = 0;
    float weight = 0.0f;
};

struct AxisPlan {
    std::vector<int> offsets; // size = dstLen + 1
    std::vector<AxisTap> taps;
};

AxisPlan buildAxisPlan(int srcLen, int dstLen, Document::ResizeInterpolation interp) {
    AxisPlan plan;
    plan.offsets.resize(static_cast<size_t>(dstLen) + 1u, 0);
    if (srcLen <= 0 || dstLen <= 0) return plan;

    if (interp == Document::ResizeInterpolation::Nearest) {
        plan.taps.reserve(static_cast<size_t>(dstLen));
        const double scale = static_cast<double>(srcLen) / static_cast<double>(dstLen);
        for (int d = 0; d < dstLen; ++d) {
            plan.offsets[static_cast<size_t>(d)] = static_cast<int>(plan.taps.size());
            const int s = std::clamp(static_cast<int>(std::floor((d + 0.5) * scale)), 0, srcLen - 1);
            plan.taps.push_back(AxisTap{s, 1.0f});
        }
        plan.offsets[static_cast<size_t>(dstLen)] = static_cast<int>(plan.taps.size());
        return plan;
    }

    const double scale = static_cast<double>(dstLen) / static_cast<double>(srcLen);
    const double filterScale = (scale < 1.0) ? scale : 1.0; // anti-aliased downscaling
    const double baseR = static_cast<double>(kernelRadius(interp));
    const double support = baseR / filterScale;

    plan.taps.reserve(static_cast<size_t>(dstLen) * static_cast<size_t>(std::ceil(support * 2.0) + 2));

    for (int d = 0; d < dstLen; ++d) {
        plan.offsets[static_cast<size_t>(d)] = static_cast<int>(plan.taps.size());
        const double center = (static_cast<double>(d) + 0.5) / scale - 0.5;
        const int left = std::max(0, static_cast<int>(std::floor(center - support)));
        const int right = std::min(srcLen - 1, static_cast<int>(std::ceil(center + support)));

        float wSum = 0.0f;
        const size_t startTap = plan.taps.size();
        for (int s = left; s <= right; ++s) {
            const float w = kernelWeight(static_cast<float>((s - center) * filterScale), interp);
            if (std::abs(w) > 1e-6f) {
                plan.taps.push_back(AxisTap{s, w});
                wSum += w;
            }
        }
        if (wSum > 1e-6f) {
            const float inv = 1.0f / wSum;
            for (size_t i = startTap; i < plan.taps.size(); ++i) plan.taps[i].weight *= inv;
        } else {
            const int s = std::clamp(static_cast<int>(std::lround(center)), 0, srcLen - 1);
            plan.taps.push_back(AxisTap{s, 1.0f});
        }
    }
    plan.offsets[static_cast<size_t>(dstLen)] = static_cast<int>(plan.taps.size());
    return plan;
}

void resamplePixelBuffer(PixelBuffer& buf, int oldW, int oldH, int newW, int newH,
                         const AxisPlan& planX, const AxisPlan& planY) {
    std::visit(
        [&](auto& grid) {
            using Grid = std::decay_t<decltype(grid)>;
            using T = typename Grid::Channel;
            constexpr int BPP = Grid::kChannels;
            constexpr int C = BPP - 1;

            if (grid.tiles().empty()) {
                grid.clear();
                grid.resize(newW, newH);
                return;
            }

            // Extract premultiplied float rows for source [0..oldW, 0..oldH).
            std::vector<float> src(static_cast<size_t>(oldW) * oldH * BPP, 0.0f);
            for (const auto& entry : grid.tiles()) {
                const int tx = keyTileX(entry.first);
                const int ty = keyTileY(entry.first);
                const int x0 = tx * kTileSize;
                const int y0 = ty * kTileSize;
                if (x0 >= oldW || y0 >= oldH || x0 + kTileSize <= 0 || y0 + kTileSize <= 0) continue;
                const int px0 = std::max(0, x0);
                const int py0 = std::max(0, y0);
                const int px1 = std::min(oldW, x0 + kTileSize);
                const int py1 = std::min(oldH, y0 + kTileSize);
                const T* tileData = entry.second.data();
                for (int py = py0; py < py1; ++py) {
                    const int ly = py - y0;
                    for (int px = px0; px < px1; ++px) {
                        const int lx = px - x0;
                        const T* p = tileData + (static_cast<size_t>(ly) * kTileSize + lx) * BPP;
                        const float a = ChannelOps<T>::toFloat(p[C]);
                        if (a <= 0.0f) continue;
                        float* dst = src.data() + (static_cast<size_t>(py) * oldW + px) * BPP;
                        for (int c = 0; c < C; ++c) dst[c] = ChannelOps<T>::toFloat(p[c]) * a;
                        dst[C] = a;
                    }
                }
            }

            // Pass 1: Horizontal (oldW x oldH -> newW x oldH)
            std::vector<float> tmp(static_cast<size_t>(newW) * oldH * BPP, 0.0f);
            for (int y = 0; y < oldH; ++y) {
                const float* sRow = src.data() + static_cast<size_t>(y) * oldW * BPP;
                float* tRow = tmp.data() + static_cast<size_t>(y) * newW * BPP;
                for (int dx = 0; dx < newW; ++dx) {
                    const int t0 = planX.offsets[static_cast<size_t>(dx)];
                    const int t1 = planX.offsets[static_cast<size_t>(dx) + 1u];
                    float acc[BPP] = {};
                    for (int k = t0; k < t1; ++k) {
                        const AxisTap& tap = planX.taps[static_cast<size_t>(k)];
                        const float* sp = sRow + static_cast<size_t>(tap.src) * BPP;
                        for (int c = 0; c < BPP; ++c) acc[c] += sp[c] * tap.weight;
                    }
                    float* dp = tRow + static_cast<size_t>(dx) * BPP;
                    for (int c = 0; c < BPP; ++c) dp[c] = acc[c];
                }
            }

            // Pass 2: Vertical (newW x oldH -> newW x newH) & write back sparse tiles
            Grid next;
            next.resize(newW, newH);
            for (int dy = 0; dy < newH; ++dy) {
                const int t0 = planY.offsets[static_cast<size_t>(dy)];
                const int t1 = planY.offsets[static_cast<size_t>(dy) + 1u];
                for (int dx = 0; dx < newW; ++dx) {
                    float acc[BPP] = {};
                    for (int k = t0; k < t1; ++k) {
                        const AxisTap& tap = planY.taps[static_cast<size_t>(k)];
                        const float* tp = tmp.data() + (static_cast<size_t>(tap.src) * newW + dx) * BPP;
                        for (int c = 0; c < BPP; ++c) acc[c] += tp[c] * tap.weight;
                    }
                    const float a = std::clamp(acc[C], 0.0f, 1.0f);
                    if (a <= 1e-5f) continue;
                    const float invA = 1.0f / a;
                    T* out = next.writeAt(dx, dy);
                    for (int c = 0; c < C; ++c)
                        out[c] = ChannelOps<T>::fromFloat(std::clamp(acc[c] * invA, 0.0f, 1.0f));
                    out[C] = ChannelOps<T>::fromFloat(a);
                }
            }
            grid = std::move(next);
        },
        buf.data());
}

void resampleMaskBuffer(MaskBuffer& buf, float maskDefault, int oldW, int oldH, int newW, int newH,
                        const AxisPlan& planX, const AxisPlan& planY) {
    std::visit(
        [&](auto& grid) {
            using Grid = std::decay_t<decltype(grid)>;
            using MT = typename Grid::Channel;

            if (grid.tiles().empty()) {
                grid.clear();
                grid.resize(newW, newH);
                return;
            }

            std::vector<float> src(static_cast<size_t>(oldW) * oldH, maskDefault);
            for (const auto& entry : grid.tiles()) {
                const int tx = keyTileX(entry.first);
                const int ty = keyTileY(entry.first);
                const int x0 = tx * kTileSize;
                const int y0 = ty * kTileSize;
                if (x0 >= oldW || y0 >= oldH || x0 + kTileSize <= 0 || y0 + kTileSize <= 0) continue;
                const int px0 = std::max(0, x0);
                const int py0 = std::max(0, y0);
                const int px1 = std::min(oldW, x0 + kTileSize);
                const int py1 = std::min(oldH, y0 + kTileSize);
                const MT* tileData = entry.second.data();
                for (int py = py0; py < py1; ++py) {
                    const int ly = py - y0;
                    for (int px = px0; px < px1; ++px) {
                        const int lx = px - x0;
                        src[static_cast<size_t>(py) * oldW + px] =
                            ChannelOps<MT>::toFloat(tileData[static_cast<size_t>(ly) * kTileSize + lx]);
                    }
                }
            }

            std::vector<float> tmp(static_cast<size_t>(newW) * oldH, maskDefault);
            for (int y = 0; y < oldH; ++y) {
                const float* sRow = src.data() + static_cast<size_t>(y) * oldW;
                float* tRow = tmp.data() + static_cast<size_t>(y) * newW;
                for (int dx = 0; dx < newW; ++dx) {
                    const int t0 = planX.offsets[static_cast<size_t>(dx)];
                    const int t1 = planX.offsets[static_cast<size_t>(dx) + 1u];
                    float acc = 0.0f;
                    for (int k = t0; k < t1; ++k) {
                        const AxisTap& tap = planX.taps[static_cast<size_t>(k)];
                        acc += sRow[tap.src] * tap.weight;
                    }
                    tRow[dx] = acc;
                }
            }

            Grid next;
            next.resize(newW, newH);
            const MT defSample = ChannelOps<MT>::fromFloat(maskDefault);
            const int ntx = (newW + kTileSize - 1) / kTileSize;
            const int nty = (newH + kTileSize - 1) / kTileSize;
            for (int ty = 0; ty < nty; ++ty) {
                const int y0 = ty * kTileSize;
                const int y1 = std::min(newH, y0 + kTileSize);
                for (int tx = 0; tx < ntx; ++tx) {
                    const int x0 = tx * kTileSize;
                    const int x1 = std::min(newW, x0 + kTileSize);
                    typename Grid::Tile tile;
                    std::fill(tile.begin(), tile.end(), defSample);
                    bool differs = false;
                    for (int dy = y0; dy < y1; ++dy) {
                        const int t0 = planY.offsets[static_cast<size_t>(dy)];
                        const int t1 = planY.offsets[static_cast<size_t>(dy) + 1u];
                        for (int dx = x0; dx < x1; ++dx) {
                            float acc = 0.0f;
                            for (int k = t0; k < t1; ++k) {
                                const AxisTap& tap = planY.taps[static_cast<size_t>(k)];
                                acc += tmp[static_cast<size_t>(tap.src) * newW + dx] * tap.weight;
                            }
                            const float v = std::clamp(acc, 0.0f, 1.0f);
                            if (std::abs(v - maskDefault) > 1e-4f) differs = true;
                            tile[static_cast<size_t>(dy - y0) * kTileSize + (dx - x0)] =
                                ChannelOps<MT>::fromFloat(v);
                        }
                    }
                    if (differs) {
                        next.ensureTile(tx, ty) = tile;
                    }
                }
            }
            grid = std::move(next);
        },
        buf.data());
}

void shiftPixelBuffer(PixelBuffer& buf, int oldW, int oldH, int newW, int newH, int offX, int offY) {
    std::visit(
        [&](auto& grid) {
            using Grid = std::decay_t<decltype(grid)>;
            using T = typename Grid::Channel;
            constexpr int BPP = Grid::kChannels;
            constexpr int C = BPP - 1;

            Grid next;
            next.resize(newW, newH);
            for (const auto& entry : grid.tiles()) {
                const int tx = keyTileX(entry.first);
                const int ty = keyTileY(entry.first);
                const int sx0 = tx * kTileSize;
                const int sy0 = ty * kTileSize;
                const T* tileData = entry.second.data();
                for (int ly = 0; ly < kTileSize; ++ly) {
                    const int sy = sy0 + ly;
                    if (sy < 0 || sy >= oldH) continue;
                    const int dy = sy + offY;
                    if (dy < 0 || dy >= newH) continue;
                    for (int lx = 0; lx < kTileSize; ++lx) {
                        const int sx = sx0 + lx;
                        if (sx < 0 || sx >= oldW) continue;
                        const int dx = sx + offX;
                        if (dx < 0 || dx >= newW) continue;
                        const T* p = tileData + (static_cast<size_t>(ly) * kTileSize + lx) * BPP;
                        if (ChannelOps<T>::toFloat(p[C]) <= 0.0f) continue;
                        T* dst = next.writeAt(dx, dy);
                        for (int c = 0; c < BPP; ++c) dst[c] = p[c];
                    }
                }
            }
            grid = std::move(next);
        },
        buf.data());
}

void shiftMaskBuffer(MaskBuffer& buf, float maskDefault, int oldW, int oldH, int newW, int newH,
                     int offX, int offY) {
    std::visit(
        [&](auto& grid) {
            using Grid = std::decay_t<decltype(grid)>;
            using MT = typename Grid::Channel;

            if (grid.tiles().empty()) {
                grid.clear();
                grid.resize(newW, newH);
                return;
            }

            const MT defSample = ChannelOps<MT>::fromFloat(maskDefault);
            Grid next;
            next.resize(newW, newH);
            for (const auto& entry : grid.tiles()) {
                const int tx = keyTileX(entry.first);
                const int ty = keyTileY(entry.first);
                const int sx0 = tx * kTileSize;
                const int sy0 = ty * kTileSize;
                const MT* tileData = entry.second.data();
                for (int ly = 0; ly < kTileSize; ++ly) {
                    const int sy = sy0 + ly;
                    if (sy < 0 || sy >= oldH) continue;
                    const int dy = sy + offY;
                    if (dy < 0 || dy >= newH) continue;
                    for (int lx = 0; lx < kTileSize; ++lx) {
                        const int sx = sx0 + lx;
                        if (sx < 0 || sx >= oldW) continue;
                        const int dx = sx + offX;
                        if (dx < 0 || dx >= newW) continue;
                        const MT v = tileData[static_cast<size_t>(ly) * kTileSize + lx];
                        const int dtx = tileOf(dx);
                        const int dty = tileOf(dy);
                        const bool existed = next.tile(dtx, dty) != nullptr;
                        if (!existed && std::abs(ChannelOps<MT>::toFloat(v) - maskDefault) <= 1e-4f)
                            continue;
                        auto& dt = next.ensureTile(dtx, dty);
                        if (!existed) std::fill(dt.begin(), dt.end(), defSample);
                        dt[static_cast<size_t>(dy & kTileMask) * kTileSize + (dx & kTileMask)] = v;
                    }
                }
            }
            grid = std::move(next);
        },
        buf.data());
}

inline void mapCoord(Document::CanvasTransformOp op, int x, int y, int oldW, int oldH,
                     int& outX, int& outY) {
    switch (op) {
    case Document::CanvasTransformOp::Rotate90CW:
        outX = oldH - 1 - y;
        outY = x;
        return;
    case Document::CanvasTransformOp::Rotate180:
        outX = oldW - 1 - x;
        outY = oldH - 1 - y;
        return;
    case Document::CanvasTransformOp::Rotate90CCW:
        outX = y;
        outY = oldW - 1 - x;
        return;
    case Document::CanvasTransformOp::FlipHorizontal:
        outX = oldW - 1 - x;
        outY = y;
        return;
    case Document::CanvasTransformOp::FlipVertical:
        outX = x;
        outY = oldH - 1 - y;
        return;
    }
    outX = x;
    outY = y;
}

void transformPixelBuffer(PixelBuffer& buf, int oldW, int oldH, int newW, int newH,
                          Document::CanvasTransformOp op) {
    std::visit(
        [&](auto& grid) {
            using Grid = std::decay_t<decltype(grid)>;
            using T = typename Grid::Channel;
            constexpr int BPP = Grid::kChannels;
            constexpr int C = BPP - 1;

            Grid next;
            next.resize(newW, newH);
            for (const auto& entry : grid.tiles()) {
                const int tx = keyTileX(entry.first);
                const int ty = keyTileY(entry.first);
                const int sx0 = tx * kTileSize;
                const int sy0 = ty * kTileSize;
                const T* tileData = entry.second.data();
                for (int ly = 0; ly < kTileSize; ++ly) {
                    const int sy = sy0 + ly;
                    if (sy < 0 || sy >= oldH) continue;
                    for (int lx = 0; lx < kTileSize; ++lx) {
                        const int sx = sx0 + lx;
                        if (sx < 0 || sx >= oldW) continue;
                        const T* p = tileData + (static_cast<size_t>(ly) * kTileSize + lx) * BPP;
                        if (ChannelOps<T>::toFloat(p[C]) <= 0.0f) continue;
                        int dx = 0, dy = 0;
                        mapCoord(op, sx, sy, oldW, oldH, dx, dy);
                        if (dx < 0 || dx >= newW || dy < 0 || dy >= newH) continue;
                        T* dst = next.writeAt(dx, dy);
                        for (int c = 0; c < BPP; ++c) dst[c] = p[c];
                    }
                }
            }
            grid = std::move(next);
        },
        buf.data());
}

void transformMaskBuffer(MaskBuffer& buf, float maskDefault, int oldW, int oldH, int newW, int newH,
                         Document::CanvasTransformOp op) {
    std::visit(
        [&](auto& grid) {
            using Grid = std::decay_t<decltype(grid)>;
            using MT = typename Grid::Channel;

            if (grid.tiles().empty()) {
                grid.clear();
                grid.resize(newW, newH);
                return;
            }

            const MT defSample = ChannelOps<MT>::fromFloat(maskDefault);
            Grid next;
            next.resize(newW, newH);
            for (const auto& entry : grid.tiles()) {
                const int tx = keyTileX(entry.first);
                const int ty = keyTileY(entry.first);
                const int sx0 = tx * kTileSize;
                const int sy0 = ty * kTileSize;
                const MT* tileData = entry.second.data();
                for (int ly = 0; ly < kTileSize; ++ly) {
                    const int sy = sy0 + ly;
                    if (sy < 0 || sy >= oldH) continue;
                    for (int lx = 0; lx < kTileSize; ++lx) {
                        const int sx = sx0 + lx;
                        if (sx < 0 || sx >= oldW) continue;
                        const MT v = tileData[static_cast<size_t>(ly) * kTileSize + lx];
                        int dx = 0, dy = 0;
                        mapCoord(op, sx, sy, oldW, oldH, dx, dy);
                        if (dx < 0 || dx >= newW || dy < 0 || dy >= newH) continue;
                        const int dtx = tileOf(dx);
                        const int dty = tileOf(dy);
                        const bool existed = next.tile(dtx, dty) != nullptr;
                        if (!existed && std::abs(ChannelOps<MT>::toFloat(v) - maskDefault) <= 1e-4f)
                            continue;
                        auto& dt = next.ensureTile(dtx, dty);
                        if (!existed) std::fill(dt.begin(), dt.end(), defSample);
                        dt[static_cast<size_t>(dy & kTileMask) * kTileSize + (dx & kTileMask)] = v;
                    }
                }
            }
            grid = std::move(next);
        },
        buf.data());
}

} // namespace

bool Document::resizeImage(int newW, int newH, double newDpi,
                           ResizeInterpolation interp, bool resamplePixels) {
    if (!valid()) return false;
    newDpi = newDpi > 0.0 ? newDpi : dpi_;

    if (!resamplePixels) {
        if (std::abs(newDpi - dpi_) < 1e-6) return true;
        CanvasGeometryEdit edit;
        edit.width = width_;
        edit.height = height_;
        edit.dpi = dpi_;
        edit.layers = layers_;
        edit.active = active_;
        dpi_ = newDpi;
        pushStep(std::move(edit));
        return true;
    }

    if (newW < 1 || newH < 1 || newW > kMaxCanvasDim || newH > kMaxCanvasDim) return false;
    if (newW == width_ && newH == height_ && std::abs(newDpi - dpi_) < 1e-6) return true;

    if (transform_) commitTransform();
    if (liquify_) endLiquify();
    syncAllGpuLayersToHost();

    CanvasGeometryEdit edit;
    edit.width = width_;
    edit.height = height_;
    edit.dpi = dpi_;
    edit.layers = layers_;
    edit.active = active_;

    const int oldW = width_;
    const int oldH = height_;
    const AxisPlan planX = buildAxisPlan(oldW, newW, interp);
    const AxisPlan planY = buildAxisPlan(oldH, newH, interp);

    for (Layer& l : layers_) {
        if (l.isFolder()) continue;
        resamplePixelBuffer(l.pixels, oldW, oldH, newW, newH, planX, planY);
        if (l.hasMask) {
            resampleMaskBuffer(l.mask, l.maskDefault, oldW, oldH, newW, newH, planX, planY);
        }
    }

    width_ = newW;
    height_ = newH;
    dpi_ = newDpi;
    composite_ = makeBuffer(format_);
    composite_.resize(width_, height_);
    clearSelection();

    noteAllLayersMutated();
    if (gpuCompositor_) {
        gpuCompositor_->releasePresentSurface();
    }
    pushStep(std::move(edit));
    markAllDirty();
    return true;
}

bool Document::resizeCanvas(int newW, int newH, int offsetX, int offsetY) {
    if (!valid()) return false;
    if (newW < 1 || newH < 1 || newW > kMaxCanvasDim || newH > kMaxCanvasDim) return false;
    if (newW == width_ && newH == height_ && offsetX == 0 && offsetY == 0) return true;

    if (transform_) commitTransform();
    if (liquify_) endLiquify();
    syncAllGpuLayersToHost();

    CanvasGeometryEdit edit;
    edit.width = width_;
    edit.height = height_;
    edit.dpi = dpi_;
    edit.layers = layers_;
    edit.active = active_;

    const int oldW = width_;
    const int oldH = height_;
    for (Layer& l : layers_) {
        if (l.isFolder()) continue;
        shiftPixelBuffer(l.pixels, oldW, oldH, newW, newH, offsetX, offsetY);
        if (l.hasMask) {
            shiftMaskBuffer(l.mask, l.maskDefault, oldW, oldH, newW, newH, offsetX, offsetY);
        }
    }

    width_ = newW;
    height_ = newH;
    composite_ = makeBuffer(format_);
    composite_.resize(width_, height_);
    clearSelection();

    noteAllLayersMutated();
    if (gpuCompositor_) {
        gpuCompositor_->releasePresentSurface();
    }
    pushStep(std::move(edit));
    markAllDirty();
    return true;
}

bool Document::cropToSelection() {
    if (!valid() || !hasSelection_) return false;

    int x0 = width_, y0 = height_, x1 = -1, y1 = -1;
    for (const auto& entry : selectionMask_.tiles()) {
        const int tx = keyTileX(entry.first);
        const int ty = keyTileY(entry.first);
        const int bx0 = tx * kTileSize;
        const int by0 = ty * kTileSize;
        const uint8_t* data = entry.second.data();
        for (int ly = 0; ly < kTileSize; ++ly) {
            const int py = by0 + ly;
            if (py < 0 || py >= height_) continue;
            for (int lx = 0; lx < kTileSize; ++lx) {
                const int px = bx0 + lx;
                if (px < 0 || px >= width_) continue;
                if (data[static_cast<size_t>(ly) * kTileSize + lx] > 0u) {
                    x0 = std::min(x0, px);
                    y0 = std::min(y0, py);
                    x1 = std::max(x1, px);
                    y1 = std::max(y1, py);
                }
            }
        }
    }
    if (x1 < x0 || y1 < y0) return false;
    return resizeCanvas(x1 - x0 + 1, y1 - y0 + 1, -x0, -y0);
}

bool Document::transformCanvas(CanvasTransformOp op) {
    if (!valid()) return false;
    if (transform_) commitTransform();
    if (liquify_) endLiquify();
    syncAllGpuLayersToHost();

    CanvasGeometryEdit edit;
    edit.width = width_;
    edit.height = height_;
    edit.dpi = dpi_;
    edit.layers = layers_;
    edit.active = active_;

    const int oldW = width_;
    const int oldH = height_;
    const bool swapsDims = (op == CanvasTransformOp::Rotate90CW || op == CanvasTransformOp::Rotate90CCW);
    const int newW = swapsDims ? oldH : oldW;
    const int newH = swapsDims ? oldW : oldH;

    for (Layer& l : layers_) {
        if (l.isFolder()) continue;
        transformPixelBuffer(l.pixels, oldW, oldH, newW, newH, op);
        if (l.hasMask) {
            transformMaskBuffer(l.mask, l.maskDefault, oldW, oldH, newW, newH, op);
        }
    }

    width_ = newW;
    height_ = newH;
    if (swapsDims) {
        composite_ = makeBuffer(format_);
        composite_.resize(width_, height_);
    }
    clearSelection();

    noteAllLayersMutated();
    if (gpuCompositor_ && swapsDims) {
        gpuCompositor_->releasePresentSurface();
    }
    pushStep(std::move(edit));
    markAllDirty();
    return true;
}

} // namespace prisma
