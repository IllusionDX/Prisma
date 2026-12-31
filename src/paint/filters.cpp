#include "paint/document.h"

#include "paint/pixelops.h"
#include "paint/raster/vulkancompositor.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace prisma {

struct Document::BlurSession {
    int layerIndex = -1;
    uint64_t layerId = 0;
    PixelBuffer originalPixels;
    bool hasAppliedPreview = false;
};

void Document::BlurSessionDeleter::operator()(BlurSession* p) const {
    delete p;
}

namespace {

std::vector<float> buildGaussianKernel(float radiusPx) {
    const float sigma = std::max(0.25f, radiusPx * 0.5f);
    const int half = std::clamp(static_cast<int>(std::ceil(sigma * 3.0f)), 1, 96);
    std::vector<float> k(static_cast<size_t>(half) * 2u + 1u);
    const float invTwoSigma2 = 1.0f / (2.0f * sigma * sigma);
    float sum = 0.0f;
    for (int i = -half; i <= half; ++i) {
        const float w = std::exp(-static_cast<float>(i * i) * invTwoSigma2);
        k[static_cast<size_t>(i + half)] = w;
        sum += w;
    }
    const float invSum = 1.0f / sum;
    for (float& w : k) w *= invSum;
    return k;
}

} // namespace

bool Document::isGaussianBlurActive() const {
    return blur_ != nullptr;
}

bool Document::beginGaussianBlur() {
    if (blur_) cancelGaussianBlur();
    if (!valid() || active_ < 0 || active_ >= count()) return false;
    if (isLayerEffectivelyLocked(active_)) return false;
    const Layer& l = layers_[static_cast<size_t>(active_)];
    if (l.isFolder() || l.kind == LayerKind::Correction) return false;

    if (transform_) commitTransform();
    if (liquify_) endLiquify();
    syncGpuLayerToHost(active_);

    auto session = std::make_unique<BlurSession>();
    session->layerIndex = active_;
    session->layerId = l.id;
    session->originalPixels = l.pixels;
    blur_.reset(session.release());
    return true;
}

void Document::previewGaussianBlur(float radiusPx) {
    if (!blur_ || blur_->layerIndex < 0 || blur_->layerIndex >= count()) return;
    Layer& target = layers_[static_cast<size_t>(blur_->layerIndex)];
    if (target.id != blur_->layerId) return;

    radiusPx = std::clamp(radiusPx, 0.0f, 120.0f);
    if (radiusPx < 0.1f) {
        target.pixels = blur_->originalPixels;
        blur_->hasAppliedPreview = false;
        noteAllLayersMutated();
        markDirtyClipChain(blur_->layerIndex);
        return;
    }

    const std::vector<float> kernel = buildGaussianKernel(radiusPx);
    const int half = static_cast<int>(kernel.size()) / 2;
    const bool useSel = hasSelection_;
    const bool alphaLock = target.alphaLock;
    const int w = width_;
    const int h = height_;

    // Start from pristine snapshot so repeated slider moves never accumulate blur.
    target.pixels = blur_->originalPixels;

    std::visit(
        [&](auto& grid) {
            using Grid = std::decay_t<decltype(grid)>;
            using T = typename Grid::Channel;
            constexpr int BPP = Grid::kChannels;
            constexpr int C = BPP - 1;

            if (grid.tiles().empty()) return;

            // Compute tight dirty ROI around occupied tiles expanded by kernel radius.
            int rx0 = w, ry0 = h, rx1 = -1, ry1 = -1;
            for (const auto& entry : grid.tiles()) {
                const int tx = keyTileX(entry.first);
                const int ty = keyTileY(entry.first);
                rx0 = std::min(rx0, tx * kTileSize);
                ry0 = std::min(ry0, ty * kTileSize);
                rx1 = std::max(rx1, (tx + 1) * kTileSize - 1);
                ry1 = std::max(ry1, (ty + 1) * kTileSize - 1);
            }
            rx0 = std::clamp(rx0 - half, 0, w - 1);
            ry0 = std::clamp(ry0 - half, 0, h - 1);
            rx1 = std::clamp(rx1 + half, 0, w - 1);
            ry1 = std::clamp(ry1 + half, 0, h - 1);
            const int rw = rx1 - rx0 + 1;
            const int rh = ry1 - ry0 + 1;
            if (rw <= 0 || rh <= 0) return;

            // Extract premultiplied float ROI
            std::vector<float> src(static_cast<size_t>(rw) * rh * BPP, 0.0f);
            for (int y = ry0; y <= ry1; ++y) {
                for (int x = rx0; x <= rx1; ++x) {
                    const T* p = grid.at(x, y);
                    if (!p) continue;
                    const float a = ChannelOps<T>::toFloat(p[C]);
                    if (a <= 0.0f) continue;
                    float* dst = src.data() + (static_cast<size_t>(y - ry0) * rw + (x - rx0)) * BPP;
                    for (int c = 0; c < C; ++c) dst[c] = ChannelOps<T>::toFloat(p[c]) * a;
                    dst[C] = a;
                }
            }

            // Pass 1: Horizontal
            std::vector<float> tmp(static_cast<size_t>(rw) * rh * BPP, 0.0f);
            for (int y = 0; y < rh; ++y) {
                const float* sRow = src.data() + static_cast<size_t>(y) * rw * BPP;
                float* tRow = tmp.data() + static_cast<size_t>(y) * rw * BPP;
                for (int x = 0; x < rw; ++x) {
                    float acc[BPP] = {};
                    for (int k = -half; k <= half; ++k) {
                        const int sx = std::clamp(x + k, 0, rw - 1);
                        const float wt = kernel[static_cast<size_t>(k + half)];
                        const float* sp = sRow + static_cast<size_t>(sx) * BPP;
                        for (int c = 0; c < BPP; ++c) acc[c] += sp[c] * wt;
                    }
                    float* dp = tRow + static_cast<size_t>(x) * BPP;
                    for (int c = 0; c < BPP; ++c) dp[c] = acc[c];
                }
            }

            // Pass 2: Vertical & write back to sparse tiles (respecting selection & alphaLock)
            for (int y = 0; y < rh; ++y) {
                const int py = ry0 + y;
                for (int x = 0; x < rw; ++x) {
                    const int px = rx0 + x;
                    float sel = 1.0f;
                    if (useSel) {
                        sel = static_cast<float>(selectionMask_.pixel(px, py)) * (1.0f / 255.0f);
                        if (sel <= 0.0f) continue;
                    }

                    float acc[BPP] = {};
                    for (int k = -half; k <= half; ++k) {
                        const int sy = std::clamp(y + k, 0, rh - 1);
                        const float wt = kernel[static_cast<size_t>(k + half)];
                        const float* tp = tmp.data() + (static_cast<size_t>(sy) * rw + x) * BPP;
                        for (int c = 0; c < BPP; ++c) acc[c] += tp[c] * wt;
                    }

                    const float* orig = src.data() + (static_cast<size_t>(y) * rw + x) * BPP;
                    const float origA = orig[C];
                    if (alphaLock && origA <= 1e-6f) continue;

                    const float blurA = std::clamp(acc[C], 0.0f, 1.0f);
                    const float outA = alphaLock ? origA : (origA * (1.0f - sel) + blurA * sel);
                    if (outA <= 1e-5f) {
                        if (grid.at(px, py) != nullptr) {
                            T* existing = grid.writeAt(px, py);
                            for (int c = 0; c < BPP; ++c) existing[c] = ChannelOps<T>::fromFloat(0.0f);
                        }
                        continue;
                    }

                    float outCol[C];
                    const float invBlurA = blurA > 1e-6f ? (1.0f / blurA) : 0.0f;
                    const float invOrigA = origA > 1e-6f ? (1.0f / origA) : 0.0f;
                    for (int c = 0; c < C; ++c) {
                        const float bCol = blurA > 1e-6f ? (acc[c] * invBlurA) : (orig[c] * invOrigA);
                        const float oCol = origA > 1e-6f ? (orig[c] * invOrigA) : bCol;
                        outCol[c] = std::clamp(oCol * (1.0f - sel) + bCol * sel, 0.0f, 1.0f);
                    }

                    T* dst = grid.writeAt(px, py);
                    for (int c = 0; c < C; ++c) dst[c] = ChannelOps<T>::fromFloat(outCol[c]);
                    dst[C] = ChannelOps<T>::fromFloat(outA);
                }
            }
        },
        target.pixels.data());

    blur_->hasAppliedPreview = true;
    noteAllLayersMutated();
    markDirtyClipChain(blur_->layerIndex);
}

void Document::commitGaussianBlur() {
    if (!blur_) return;
    if (blur_->hasAppliedPreview && blur_->layerIndex >= 0 && blur_->layerIndex < count()) {
        Layer& target = layers_[static_cast<size_t>(blur_->layerIndex)];
        if (target.id == blur_->layerId) {
            TileEdit edit;
            edit.layer = blur_->layerIndex;
            std::visit(
                [&](auto& curGrid) {
                    using Grid = std::decay_t<decltype(curGrid)>;
                    using T = typename Grid::Channel;
                    constexpr int BPP = Grid::kChannels;
                    auto* origGrid = std::get_if<Grid>(&blur_->originalPixels.data());
                    if (!origGrid) return;

                    std::unordered_set<uint64_t> allKeys;
                    for (const auto& kv : curGrid.tiles()) allKeys.insert(kv.first);
                    for (const auto& kv : origGrid->tiles()) allKeys.insert(kv.first);

                    for (uint64_t key : allKeys) {
                        const int tx = keyTileX(key);
                        const int ty = keyTileY(key);
                        TileState st;
                        st.key = key;
                        if (const auto* origTile = origGrid->tile(tx, ty)) {
                            st.present = true;
                            st.pixels = TypedTile<BPP, T>{*origTile};
                        }
                        edit.tiles.push_back(std::move(st));
                    }
                },
                target.pixels.data());
            if (!edit.tiles.empty()) {
                pushStep(std::move(edit));
            }
        }
    }
    blur_.reset();
}

void Document::cancelGaussianBlur() {
    if (!blur_) return;
    if (blur_->layerIndex >= 0 && blur_->layerIndex < count()) {
        Layer& target = layers_[static_cast<size_t>(blur_->layerIndex)];
        if (target.id == blur_->layerId) {
            target.pixels = std::move(blur_->originalPixels);
            noteAllLayersMutated();
            markDirtyClipChain(blur_->layerIndex);
        }
    }
    blur_.reset();
}

} // namespace prisma
