#include "paint/document.h"
#include "paint/raster/vulkancompositor.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_set>
#include <vector>

namespace prisma {

struct Document::LiquifySession {
    struct LayerSnap {
        int layerIndex = -1;
        uint64_t layerId = 0;
        TileGrid<4, uint8_t> orig;
        TileEdit undoEdit;
        std::unordered_set<uint64_t> capturedKeys;
    };

    int width = 0;
    int height = 0;
    std::vector<float> dispX;
    std::vector<float> dispY;
    std::vector<float> scratchX;
    std::vector<float> scratchY;
    std::vector<LayerSnap> layers;
};

namespace {

inline float sampleFieldBilinear(const std::vector<float>& field, int w, int h, float x, float y) {
    const float cx = std::clamp(x, 0.0f, static_cast<float>(w - 1));
    const float cy = std::clamp(y, 0.0f, static_cast<float>(h - 1));
    const int x0 = static_cast<int>(cx);
    const int y0 = static_cast<int>(cy);
    const int x1 = std::min(x0 + 1, w - 1);
    const int y1 = std::min(y0 + 1, h - 1);
    const float fx = cx - static_cast<float>(x0);
    const float fy = cy - static_cast<float>(y0);

    const float v00 = field[static_cast<size_t>(y0) * w + x0];
    const float v10 = field[static_cast<size_t>(y0) * w + x1];
    const float v01 = field[static_cast<size_t>(y1) * w + x0];
    const float v11 = field[static_cast<size_t>(y1) * w + x1];
    const float top = v00 + (v10 - v00) * fx;
    const float bot = v01 + (v11 - v01) * fx;
    return top + (bot - top) * fy;
}

inline void samplePremulRgba8(const TileGrid<4, uint8_t>& grid, int x, int y,
                              float& r, float& g, float& b, float& a) {
    const uint8_t* p = grid.at(x, y);
    if (!p || p[3] == 0u) {
        r = g = b = a = 0.0f;
        return;
    }
    const float af = p[3] * (1.0f / 255.0f);
    r = p[0] * af;
    g = p[1] * af;
    b = p[2] * af;
    a = p[3];
}

inline void sampleTileGridBilinear(const TileGrid<4, uint8_t>& grid, int w, int h,
                                   float sx, float sy, uint8_t out[4]) {
    const float cx = std::clamp(sx, 0.0f, static_cast<float>(w - 1));
    const float cy = std::clamp(sy, 0.0f, static_cast<float>(h - 1));
    const int x0 = static_cast<int>(cx);
    const int y0 = static_cast<int>(cy);
    const int x1 = std::min(x0 + 1, w - 1);
    const int y1 = std::min(y0 + 1, h - 1);
    const float fx = cx - static_cast<float>(x0);
    const float fy = cy - static_cast<float>(y0);

    const float w00 = (1.0f - fx) * (1.0f - fy);
    const float w10 = fx * (1.0f - fy);
    const float w01 = (1.0f - fx) * fy;
    const float w11 = fx * fy;

    float r00, g00, b00, a00;
    float r10, g10, b10, a10;
    float r01, g01, b01, a01;
    float r11, g11, b11, a11;
    samplePremulRgba8(grid, x0, y0, r00, g00, b00, a00);
    samplePremulRgba8(grid, x1, y0, r10, g10, b10, a10);
    samplePremulRgba8(grid, x0, y1, r01, g01, b01, a01);
    samplePremulRgba8(grid, x1, y1, r11, g11, b11, a11);

    const float a = a00 * w00 + a10 * w10 + a01 * w01 + a11 * w11;
    if (a < 0.5f) {
        out[0] = out[1] = out[2] = out[3] = 0u;
        return;
    }

    const float r = r00 * w00 + r10 * w10 + r01 * w01 + r11 * w11;
    const float g = g00 * w00 + g10 * w10 + g01 * w01 + g11 * w11;
    const float b = b00 * w00 + b10 * w10 + b01 * w01 + b11 * w11;
    const float invA = 255.0f / a;

    out[0] = static_cast<uint8_t>(std::clamp(static_cast<int>(r * invA + 0.5f), 0, 255));
    out[1] = static_cast<uint8_t>(std::clamp(static_cast<int>(g * invA + 0.5f), 0, 255));
    out[2] = static_cast<uint8_t>(std::clamp(static_cast<int>(b * invA + 0.5f), 0, 255));
    out[3] = static_cast<uint8_t>(std::clamp(static_cast<int>(a + 0.5f), 0, 255));
}

TileState captureRgba8Tile(const TileGrid<4, uint8_t>& grid, uint64_t key) {
    TileState ts{};
    ts.key = key;
    const int tx = keyTileX(key);
    const int ty = keyTileY(key);
    if (const auto* t = grid.tile(tx, ty)) {
        ts.present = true;
        ts.pixels = TypedTile<4, uint8_t>{*t};
    } else {
        ts.present = false;
    }
    return ts;
}

} // namespace

bool Document::isLiquifyActive() const {
    return liquify_ != nullptr;
}

void Document::LiquifySessionDeleter::operator()(LiquifySession* p) const {
    delete p;
}

void Document::cancelLiquify() {
    liquify_.reset();
}

void Document::beginLiquify(bool multiLayer) {
    if (!valid()) return;
    if (liquify_) endLiquify();

    syncAllGpuLayersToHost();

    std::unique_ptr<LiquifySession, LiquifySessionDeleter> sess(new LiquifySession());
    sess->width = width_;
    sess->height = height_;
    const size_t total = static_cast<size_t>(width_) * static_cast<size_t>(height_);
    sess->dispX.assign(total, 0.0f);
    sess->dispY.assign(total, 0.0f);

    auto addLayer = [&](int idx) {
        if (idx < 0 || idx >= count()) return;
        const Layer& l = layers_[static_cast<size_t>(idx)];
        if (!l.visible || l.isFolder()) return;
        const auto* rgba8 = std::get_if<TileGrid<4, uint8_t>>(&l.pixels.data());
        if (!rgba8 || rgba8->tiles().empty()) return;

        LiquifySession::LayerSnap snap;
        snap.layerIndex = idx;
        snap.layerId = l.id;
        snap.orig = *rgba8;
        snap.undoEdit.layer = idx;
        sess->layers.push_back(std::move(snap));
    };

    if (multiLayer) {
        for (int i = 0; i < count(); ++i) {
            addLayer(i);
        }
    } else {
        addLayer(active_);
    }

    if (sess->layers.empty()) return;
    liquify_ = std::move(sess);
}

void Document::dabLiquify(float x, float y, float prevX, float prevY,
                          float radius, float strength, float hardness,
                          LiquifyMode mode, float pressure) {
    if (!liquify_ || !valid()) return;

    const float R = std::max(2.0f, radius);
    const float str = std::clamp(strength, 0.01f, 1.0f) * std::clamp(pressure, 0.05f, 1.0f);
    const float hard = std::clamp(hardness, 0.0f, 0.98f);
    const float moveDx = x - prevX;
    const float moveDy = y - prevY;

    if (mode == LiquifyMode::Push && (moveDx * moveDx + moveDy * moveDy) < 1e-4f) {
        return;
    }

    const int bx0 = std::clamp(static_cast<int>(std::floor(x - R)), 0, width_ - 1);
    const int by0 = std::clamp(static_cast<int>(std::floor(y - R)), 0, height_ - 1);
    const int bx1 = std::clamp(static_cast<int>(std::ceil(x + R)), 0, width_ - 1);
    const int by1 = std::clamp(static_cast<int>(std::ceil(y + R)), 0, height_ - 1);
    if (bx0 > bx1 || by0 > by1) return;

    const int bw = bx1 - bx0 + 1;
    const int bh = by1 - by0 + 1;
    const size_t boxCount = static_cast<size_t>(bw) * static_cast<size_t>(bh);
    if (liquify_->scratchX.size() < boxCount) {
        liquify_->scratchX.resize(boxCount);
        liquify_->scratchY.resize(boxCount);
    }

    const float invR = 1.0f / R;
    const float invHardSpan = 1.0f / std::max(1e-4f, 1.0f - hard);

    // 1) Update displacement field in the brush bounding box using backward-mapping composition.
    for (int py = by0; py <= by1; ++py) {
        const float relY = static_cast<float>(py) - y;
        const size_t rowBase = static_cast<size_t>(py) * width_;
        const size_t sRowBase = static_cast<size_t>(py - by0) * bw;

        for (int px = bx0; px <= bx1; ++px) {
            const size_t fIdx = rowBase + px;
            const size_t sIdx = sRowBase + (px - bx0);
            const float relX = static_cast<float>(px) - x;
            const float dist2 = relX * relX + relY * relY;

            if (dist2 >= R * R) {
                liquify_->scratchX[sIdx] = liquify_->dispX[fIdx];
                liquify_->scratchY[sIdx] = liquify_->dispY[fIdx];
                continue;
            }

            float selW = 1.0f;
            if (hasSelection_) {
                const uint8_t* sp = selectionMask_.at(px, py);
                if (!sp || *sp == 0u) {
                    liquify_->scratchX[sIdx] = liquify_->dispX[fIdx];
                    liquify_->scratchY[sIdx] = liquify_->dispY[fIdx];
                    continue;
                }
                selW = (*sp) * (1.0f / 255.0f);
            }

            const float t = std::sqrt(dist2) * invR;
            float falloff = 1.0f;
            if (t > hard) {
                const float u = (t - hard) * invHardSpan;
                const float om = 1.0f - u * u;
                falloff = om * om;
            }
            const float w = falloff * str * selW;

            if (mode == LiquifyMode::Reconstruct) {
                const float keep = 1.0f - std::clamp(w * 0.45f, 0.0f, 1.0f);
                liquify_->scratchX[sIdx] = liquify_->dispX[fIdx] * keep;
                liquify_->scratchY[sIdx] = liquify_->dispY[fIdx] * keep;
                continue;
            }

            float stepDx = 0.0f;
            float stepDy = 0.0f;
            switch (mode) {
            case LiquifyMode::Push:
                stepDx = -moveDx * w;
                stepDy = -moveDy * w;
                break;
            case LiquifyMode::Expand:
                stepDx = -relX * (w * 0.16f);
                stepDy = -relY * (w * 0.16f);
                break;
            case LiquifyMode::Pinch:
                stepDx = relX * (w * 0.16f);
                stepDy = relY * (w * 0.16f);
                break;
            case LiquifyMode::TwirlCW:
            case LiquifyMode::TwirlCCW: {
                const float angle = (mode == LiquifyMode::TwirlCW ? -1.0f : 1.0f) * w * 0.22f;
                const float ca = std::cos(angle);
                const float sa = std::sin(angle);
                const float rx = x + relX * ca - relY * sa;
                const float ry = y + relX * sa + relY * ca;
                stepDx = rx - static_cast<float>(px);
                stepDy = ry - static_cast<float>(py);
                break;
            }
            default:
                break;
            }

            const float sx = static_cast<float>(px) + stepDx;
            const float sy = static_cast<float>(py) + stepDy;
            liquify_->scratchX[sIdx] = stepDx + sampleFieldBilinear(liquify_->dispX, width_, height_, sx, sy);
            liquify_->scratchY[sIdx] = stepDy + sampleFieldBilinear(liquify_->dispY, width_, height_, sx, sy);
        }
    }

    for (int py = by0; py <= by1; ++py) {
        std::memcpy(liquify_->dispX.data() + static_cast<size_t>(py) * width_ + bx0,
                    liquify_->scratchX.data() + static_cast<size_t>(py - by0) * bw,
                    static_cast<size_t>(bw) * sizeof(float));
        std::memcpy(liquify_->dispY.data() + static_cast<size_t>(py) * width_ + bx0,
                    liquify_->scratchY.data() + static_cast<size_t>(py - by0) * bw,
                    static_cast<size_t>(bw) * sizeof(float));
    }

    // 2) Resample ONLY the dirty bounding box from each target layer's untouched original snapshot!
    const int tx0 = bx0 / kTileSize;
    const int tx1 = bx1 / kTileSize;
    const int ty0 = by0 / kTileSize;
    const int ty1 = by1 / kTileSize;

    std::vector<uint64_t> dirtyKeys;
    dirtyKeys.reserve(static_cast<size_t>(tx1 - tx0 + 1) * static_cast<size_t>(ty1 - ty0 + 1));

    for (auto& snap : liquify_->layers) {
        if (snap.layerIndex < 0 || snap.layerIndex >= count()) continue;
        Layer& target = layers_[static_cast<size_t>(snap.layerIndex)];
        auto* dstGrid = std::get_if<TileGrid<4, uint8_t>>(&target.pixels.data());
        if (!dstGrid) continue;

        dirtyKeys.clear();

        for (int ty = ty0; ty <= ty1; ++ty) {
            const int py0 = std::max(by0, ty * kTileSize);
            const int py1 = std::min(by1, (ty + 1) * kTileSize - 1);
            for (int tx = tx0; tx <= tx1; ++tx) {
                const int px0 = std::max(bx0, tx * kTileSize);
                const int px1 = std::min(bx1, (tx + 1) * kTileSize - 1);
                const uint64_t key = tileKey(tx, ty);

                // Lazily capture original tile state for atomic undo on first touch.
                if (snap.capturedKeys.insert(key).second) {
                    snap.undoEdit.tiles.push_back(captureRgba8Tile(snap.orig, key));
                }

                uint8_t* dstTile = nullptr;
                if (auto* existing = dstGrid->tile(tx, ty)) {
                    dstTile = existing->data();
                }

                bool wroteNonZero = false;
                for (int py = py0; py <= py1; ++py) {
                    const size_t fRow = static_cast<size_t>(py) * width_;
                    const int ly = py - ty * kTileSize;
                    for (int px = px0; px <= px1; ++px) {
                        const float ux = static_cast<float>(px) + liquify_->dispX[fRow + px];
                        const float uy = static_cast<float>(py) + liquify_->dispY[fRow + px];

                        uint8_t rgba[4];
                        sampleTileGridBilinear(snap.orig, width_, height_, ux, uy, rgba);

                        if (rgba[3] != 0u) {
                            if (!dstTile) {
                                dstTile = dstGrid->ensureTile(tx, ty).data();
                            }
                            wroteNonZero = true;
                        }
                        if (dstTile) {
                            const int lx = px - tx * kTileSize;
                            uint8_t* d = dstTile + (static_cast<size_t>(ly) * kTileSize + lx) * 4u;
                            d[0] = rgba[0];
                            d[1] = rgba[1];
                            d[2] = rgba[2];
                            d[3] = rgba[3];
                        }
                    }
                }

                if (dstTile || wroteNonZero) {
                    dirtyKeys.push_back(key);
                }
            }
        }

        if (!dirtyKeys.empty()) {
            noteLayerTilesMutated(snap.layerId, dirtyKeys);
        }
    }

    markDirty(bx0, by0, bx1 + 1, by1 + 1);
}

void Document::endLiquify() {
    if (!liquify_) return;

    MultiTileEdit multi;
    for (auto& snap : liquify_->layers) {
        if (!snap.undoEdit.tiles.empty()) {
            multi.edits.push_back(std::move(snap.undoEdit));
        }
    }

    liquify_.reset();

    if (multi.edits.size() == 1) {
        pushStep(std::move(multi.edits[0]));
    } else if (multi.edits.size() > 1) {
        pushStep(std::move(multi));
    }
}

} // namespace prisma
