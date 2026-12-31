#include "paint/document.h"
#include "paint/fill.h"
#include "paint/raster/vulkancompositor.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <unordered_set>
#include <vector>

namespace prisma {

namespace {

struct ClipboardImage {
    int x0 = 0;
    int y0 = 0;
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgba; // straight RGBA8, size = width * height * 4
};

std::mutex& clipboardMutex() {
    static std::mutex m;
    return m;
}

ClipboardImage& globalClipboard() {
    static ClipboardImage c;
    return c;
}

TileState captureSelOpTile(const TileGrid<4, uint8_t>& grid, uint64_t key) {
    TileState ts{};
    ts.key = key;
    if (const auto* t = grid.tile(keyTileX(key), keyTileY(key))) {
        ts.present = true;
        ts.pixels = TypedTile<4, uint8_t>{*t};
    }
    return ts;
}

void combineSelectionGrid(TileGrid<1>& dst, const TileGrid<1>& incoming,
                          int w, int h, Document::SelectionOp op) {
    if (op == Document::SelectionOp::Replace) {
        dst = incoming;
        return;
    }

    const int ntx = (w + kTileSize - 1) / kTileSize;
    const int nty = (h + kTileSize - 1) / kTileSize;

    for (int ty = 0; ty < nty; ++ty) {
        const int y0 = ty * kTileSize;
        const int y1 = std::min(h, y0 + kTileSize);
        for (int tx = 0; tx < ntx; ++tx) {
            const auto* aTile = dst.tile(tx, ty);
            const auto* bTile = incoming.tile(tx, ty);
            if (!aTile && !bTile) continue;
            if (op == Document::SelectionOp::Add && !bTile) continue;
            if (op == Document::SelectionOp::Subtract && (!aTile || !bTile)) continue;
            if (op == Document::SelectionOp::Intersect && !aTile) continue;
            if (op == Document::SelectionOp::Intersect && !bTile) {
                dst.dropTile(tx, ty);
                continue;
            }

            const int x0 = tx * kTileSize;
            const int x1 = std::min(w, x0 + kTileSize);
            auto& outTile = dst.ensureTile(tx, ty);
            bool anyNonZero = false;

            for (int py = y0; py < y1; ++py) {
                const int ly = py - y0;
                for (int px = x0; px < x1; ++px) {
                    const size_t idx = static_cast<size_t>(ly) * kTileSize + (px - x0);
                    const uint8_t av = aTile ? (*aTile)[idx] : 0u;
                    const uint8_t bv = bTile ? (*bTile)[idx] : 0u;
                    uint8_t rv = av;
                    switch (op) {
                    case Document::SelectionOp::Add:
                        rv = std::max(av, bv);
                        break;
                    case Document::SelectionOp::Subtract:
                        rv = av > bv ? static_cast<uint8_t>(av - bv) : 0u;
                        break;
                    case Document::SelectionOp::Intersect:
                        rv = std::min(av, bv);
                        break;
                    default:
                        rv = bv;
                        break;
                    }
                    outTile[idx] = rv;
                    if (rv != 0u) {
                        anyNonZero = true;
                        dst.include(px, py);
                    }
                }
            }
            if (!anyNonZero) {
                dst.dropTile(tx, ty);
            }
        }
    }
}

void boxBlurSeparable1D(const std::vector<uint8_t>& src, std::vector<uint8_t>& dst,
                        std::vector<uint8_t>& tmp, int w, int h, int radius) {
    const int win = 2 * radius + 1;
    // Horizontal pass
    for (int y = 0; y < h; ++y) {
        const uint8_t* sRow = src.data() + static_cast<size_t>(y) * w;
        uint8_t* tRow = tmp.data() + static_cast<size_t>(y) * w;
        int sum = 0;
        for (int dx = -radius; dx <= radius; ++dx) {
            const int sx = std::clamp(dx, 0, w - 1);
            sum += sRow[sx];
        }
        for (int x = 0; x < w; ++x) {
            tRow[x] = static_cast<uint8_t>((sum + radius) / win);
            const int remX = std::clamp(x - radius, 0, w - 1);
            const int addX = std::clamp(x + radius + 1, 0, w - 1);
            sum += static_cast<int>(sRow[addX]) - static_cast<int>(sRow[remX]);
        }
    }
    // Vertical pass
    for (int x = 0; x < w; ++x) {
        int sum = 0;
        for (int dy = -radius; dy <= radius; ++dy) {
            const int sy = std::clamp(dy, 0, h - 1);
            sum += tmp[static_cast<size_t>(sy) * w + x];
        }
        for (int y = 0; y < h; ++y) {
            dst[static_cast<size_t>(y) * w + x] = static_cast<uint8_t>((sum + radius) / win);
            const int remY = std::clamp(y - radius, 0, h - 1);
            const int addY = std::clamp(y + radius + 1, 0, h - 1);
            sum += static_cast<int>(tmp[static_cast<size_t>(addY) * w + x]) -
                   static_cast<int>(tmp[static_cast<size_t>(remY) * w + x]);
        }
    }
}

void writeFlatMaskToSelection(const std::vector<uint8_t>& flat, int w, int h,
                              TileGrid<1>& dst, bool& outHasSelection) {
    dst.resize(w, h);
    bool any = false;
    const int ntx = (w + kTileSize - 1) / kTileSize;
    const int nty = (h + kTileSize - 1) / kTileSize;

    for (int ty = 0; ty < nty; ++ty) {
        const int y0 = ty * kTileSize;
        const int y1 = std::min(h, y0 + kTileSize);
        for (int tx = 0; tx < ntx; ++tx) {
            const int x0 = tx * kTileSize;
            const int x1 = std::min(w, x0 + kTileSize);
            bool tileHasAny = false;
            for (int py = y0; py < y1 && !tileHasAny; ++py) {
                const uint8_t* row = flat.data() + static_cast<size_t>(py) * w;
                for (int px = x0; px < x1; ++px) {
                    if (row[px] != 0u) { tileHasAny = true; break; }
                }
            }
            if (!tileHasAny) continue;

            auto& tile = dst.ensureTile(tx, ty);
            any = true;
            for (int py = y0; py < y1; ++py) {
                const uint8_t* row = flat.data() + static_cast<size_t>(py) * w;
                const int ly = py - y0;
                for (int px = x0; px < x1; ++px) {
                    const uint8_t v = row[px];
                    tile[static_cast<size_t>(ly) * kTileSize + (px - x0)] = v;
                    if (v != 0u) dst.include(px, py);
                }
            }
        }
    }
    outHasSelection = any;
}

} // namespace

void Document::selectMagicWand(int x, int y, int tolerance, bool sampleAllLayers, SelectionOp op) {
    if (width_ <= 0 || height_ <= 0) return;
    if (x < 0 || y < 0 || x >= width_ || y >= height_) return;

    TileGrid<1> region;
    if (sampleAllLayers || active_ < 0 || active_ >= count() || layers_[static_cast<size_t>(active_)].isFolder()) {
        ensureHostComposite();
        recomposite();
        visitComposite([&](const auto& grid) {
            region = floodFillRegion(grid, x, y, std::clamp(tolerance, 0, 255), 0.0f);
        });
    } else {
        const Layer& layer = layers_[static_cast<size_t>(active_)];
        std::visit([&](const auto& grid) {
            region = floodFillRegion(grid, x, y, std::clamp(tolerance, 0, 255), 0.0f);
        }, layer.pixels.data());
    }

    if (!selectionMask_.valid() || selectionMask_.width() != width_ || selectionMask_.height() != height_) {
        selectionMask_.resize(width_, height_);
    }

    combineSelectionGrid(selectionMask_, region, width_, height_, op);
    hasSelection_ = !selectionMask_.empty();
    hasSelectionPreview_ = false;
    ++selectionRevision_;
}

void Document::expandSelection(int deltaPx) {
    if (!hasSelection_ || deltaPx == 0 || width_ <= 0 || height_ <= 0) return;

    const int r = std::clamp(std::abs(deltaPx), 1, 32);
    const bool dilate = deltaPx > 0;
    const size_t total = static_cast<size_t>(width_) * height_;
    std::vector<uint8_t> src(total, 0u);
    std::vector<uint8_t> tmp(total, 0u);
    std::vector<uint8_t> dst(total, 0u);

    for (int y = 0; y < height_; ++y) {
        uint8_t* row = src.data() + static_cast<size_t>(y) * width_;
        for (int x = 0; x < width_; ++x) {
            row[x] = static_cast<uint8_t>(selectionMask_.pixel(x, y));
        }
    }

    // Separable 1D morphological max (expand) or min (contract) with O(r) per pixel.
    for (int y = 0; y < height_; ++y) {
        const uint8_t* sRow = src.data() + static_cast<size_t>(y) * width_;
        uint8_t* tRow = tmp.data() + static_cast<size_t>(y) * width_;
        for (int x = 0; x < width_; ++x) {
            uint8_t best = dilate ? 0u : 255u;
            for (int dx = -r; dx <= r; ++dx) {
                const int sx = x + dx;
                const uint8_t v = (sx >= 0 && sx < width_) ? sRow[sx] : 0u;
                best = dilate ? std::max(best, v) : std::min(best, v);
            }
            tRow[x] = best;
        }
    }

    for (int x = 0; x < width_; ++x) {
        for (int y = 0; y < height_; ++y) {
            uint8_t best = dilate ? 0u : 255u;
            for (int dy = -r; dy <= r; ++dy) {
                const int sy = y + dy;
                const uint8_t v = (sy >= 0 && sy < height_) ? tmp[static_cast<size_t>(sy) * width_ + x] : 0u;
                best = dilate ? std::max(best, v) : std::min(best, v);
            }
            dst[static_cast<size_t>(y) * width_ + x] = best;
        }
    }

    writeFlatMaskToSelection(dst, width_, height_, selectionMask_, hasSelection_);
    ++selectionRevision_;
}

void Document::featherSelection(int radiusPx) {
    if (!hasSelection_ || radiusPx <= 0 || width_ <= 0 || height_ <= 0) return;

    const int r = std::clamp(radiusPx, 1, 32);
    const size_t total = static_cast<size_t>(width_) * height_;
    std::vector<uint8_t> bufA(total, 0u);
    std::vector<uint8_t> bufB(total, 0u);
    std::vector<uint8_t> tmp(total, 0u);

    for (int y = 0; y < height_; ++y) {
        uint8_t* row = bufA.data() + static_cast<size_t>(y) * width_;
        for (int x = 0; x < width_; ++x) {
            row[x] = static_cast<uint8_t>(selectionMask_.pixel(x, y));
        }
    }

    // 3-pass separable box blur closely approximates a true Gaussian feather.
    boxBlurSeparable1D(bufA, bufB, tmp, width_, height_, r);
    boxBlurSeparable1D(bufB, bufA, tmp, width_, height_, r);
    boxBlurSeparable1D(bufA, bufB, tmp, width_, height_, r);

    writeFlatMaskToSelection(bufB, width_, height_, selectionMask_, hasSelection_);
    ++selectionRevision_;
}

bool Document::copySelectionToClipboard() {
    if (width_ <= 0 || height_ <= 0 || active_ < 0 || active_ >= count()) return false;
    if (transform_) commitTransform();
    const Layer& layer = layers_[static_cast<size_t>(active_)];
    if (layer.isFolder()) return false;
    const auto* grid = std::get_if<TileGrid<4, uint8_t>>(&layer.pixels.data());
    if (!grid) return false;

    int bx0 = width_, by0 = height_, bx1 = -1, by1 = -1;
    const bool useSel = hasSelection_;
    const int ntx = (width_ + kTileSize - 1) / kTileSize;
    const int nty = (height_ + kTileSize - 1) / kTileSize;

    for (int ty = 0; ty < nty; ++ty) {
        const int y0 = ty * kTileSize;
        const int y1 = std::min(height_, y0 + kTileSize);
        for (int tx = 0; tx < ntx; ++tx) {
            const auto* tile = grid->tile(tx, ty);
            if (!tile) continue;
            const auto* selTile = useSel ? selectionMask_.tile(tx, ty) : nullptr;
            if (useSel && !selTile) continue;

            const int x0 = tx * kTileSize;
            const int x1 = std::min(width_, x0 + kTileSize);
            for (int py = y0; py < y1; ++py) {
                const int ly = py - y0;
                for (int px = x0; px < x1; ++px) {
                    const size_t idx = static_cast<size_t>(ly) * kTileSize + (px - x0);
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

    if (bx1 < bx0 || by1 < by0) return false;

    ClipboardImage clip;
    clip.x0 = bx0;
    clip.y0 = by0;
    clip.width = bx1 - bx0 + 1;
    clip.height = by1 - by0 + 1;
    clip.rgba.assign(static_cast<size_t>(clip.width) * clip.height * 4u, 0u);

    for (int py = by0; py <= by1; ++py) {
        for (int px = bx0; px <= bx1; ++px) {
            const uint8_t* p = grid->at(px, py);
            if (!p || p[3] == 0u) continue;
            const uint8_t m = useSel ? static_cast<uint8_t>(selectionMask_.pixel(px, py)) : 255u;
            if (m == 0u) continue;
            uint8_t* dst = clip.rgba.data() +
                           (static_cast<size_t>(py - by0) * clip.width + (px - bx0)) * 4u;
            dst[0] = p[0];
            dst[1] = p[1];
            dst[2] = p[2];
            dst[3] = static_cast<uint8_t>((static_cast<uint32_t>(p[3]) * m + 127u) / 255u);
        }
    }

    std::lock_guard<std::mutex> lock(clipboardMutex());
    globalClipboard() = std::move(clip);
    return true;
}

bool Document::cutSelectionToClipboard() {
    if (active_ < 0 || active_ >= count() || isLayerEffectivelyLocked(active_)) return false;
    if (!copySelectionToClipboard()) return false;

    Layer& layer = layers_[static_cast<size_t>(active_)];
    auto* grid = std::get_if<TileGrid<4, uint8_t>>(&layer.pixels.data());
    if (!grid) return false;

    const bool useSel = hasSelection_;
    TileEdit edit;
    edit.layer = active_;
    std::unordered_set<uint64_t> captured;
    std::vector<uint64_t> dirtyKeys;

    int ux0 = width_, uy0 = height_, ux1 = -1, uy1 = -1;
    const int ntx = (width_ + kTileSize - 1) / kTileSize;
    const int nty = (height_ + kTileSize - 1) / kTileSize;

    for (int ty = 0; ty < nty; ++ty) {
        const int y0 = ty * kTileSize;
        const int y1 = std::min(height_, y0 + kTileSize);
        for (int tx = 0; tx < ntx; ++tx) {
            auto* tile = grid->tile(tx, ty);
            if (!tile) continue;
            const auto* selTile = useSel ? selectionMask_.tile(tx, ty) : nullptr;
            if (useSel && !selTile) continue;

            const uint64_t key = tileKey(tx, ty);
            const int x0 = tx * kTileSize;
            const int x1 = std::min(width_, x0 + kTileSize);
            bool modified = false;

            for (int py = y0; py < y1; ++py) {
                const int ly = py - y0;
                for (int px = x0; px < x1; ++px) {
                    const size_t idx = static_cast<size_t>(ly) * kTileSize + (px - x0);
                    const uint8_t m = useSel ? (*selTile)[idx] : 255u;
                    if (m == 0u) continue;
                    uint8_t* p = tile->data() + idx * 4u;
                    if (p[3] == 0u) continue;

                    if (captured.insert(key).second) {
                        edit.tiles.push_back(captureSelOpTile(*grid, key));
                    }
                    const uint8_t rem = static_cast<uint8_t>(255u - m);
                    p[3] = static_cast<uint8_t>((static_cast<uint32_t>(p[3]) * rem + 127u) / 255u);
                    if (p[3] == 0u) { p[0] = p[1] = p[2] = 0u; }
                    modified = true;
                    ux0 = std::min(ux0, px); uy0 = std::min(uy0, py);
                    ux1 = std::max(ux1, px); uy1 = std::max(uy1, py);
                }
            }
            if (modified) dirtyKeys.push_back(key);
        }
    }

    if (!edit.tiles.empty()) {
        if (gpuCompositor_ && !dirtyKeys.empty()) {
            gpuCompositor_->invalidateLayerTiles(layer.id, dirtyKeys);
        }
        if (ux1 >= ux0 && uy1 >= uy0) {
            markDirty(ux0, uy0, ux1 + 1, uy1 + 1);
        }
        pushStep(std::move(edit));
    }
    return true;
}

bool Document::pasteClipboardToNewLayer() {
    ClipboardImage clip;
    {
        std::lock_guard<std::mutex> lock(clipboardMutex());
        if (globalClipboard().width <= 0 || globalClipboard().height <= 0 || globalClipboard().rgba.empty())
            return false;
        clip = globalClipboard();
    }

    if (width_ <= 0 || height_ <= 0) return false;
    if (transform_) commitTransform();

    const int insertAt = std::clamp(active_ + 1, 0, count());
    addLayer("Pasted Layer", insertAt);
    const int newIdx = active_;
    if (newIdx < 0 || newIdx >= count()) return false;

    Layer& dstLayer = layers_[static_cast<size_t>(newIdx)];
    auto* dstGrid = std::get_if<TileGrid<4, uint8_t>>(&dstLayer.pixels.data());
    if (!dstGrid) return false;

    const int dstX0 = std::max(0, clip.x0);
    const int dstY0 = std::max(0, clip.y0);
    const int dstX1 = std::min(width_, clip.x0 + clip.width);
    const int dstY1 = std::min(height_, clip.y0 + clip.height);
    if (dstX1 <= dstX0 || dstY1 <= dstY0) return true;

    std::unordered_set<uint64_t> dirtySet;
    for (int py = dstY0; py < dstY1; ++py) {
        const int sy = py - clip.y0;
        for (int px = dstX0; px < dstX1; ++px) {
            const int sx = px - clip.x0;
            const uint8_t* src = clip.rgba.data() + (static_cast<size_t>(sy) * clip.width + sx) * 4u;
            if (src[3] == 0u) continue;
            const int tx = tileOf(px);
            const int ty = tileOf(py);
            auto& tile = dstGrid->ensureTile(tx, ty);
            dstGrid->include(px, py);
            const size_t off = (static_cast<size_t>(py & kTileMask) * kTileSize + (px & kTileMask)) * 4u;
            tile[off]     = src[0];
            tile[off + 1] = src[1];
            tile[off + 2] = src[2];
            tile[off + 3] = src[3];
            dirtySet.insert(tileKey(tx, ty));
        }
    }

    if (gpuCompositor_ && !dirtySet.empty()) {
        std::vector<uint64_t> keys(dirtySet.begin(), dirtySet.end());
        gpuCompositor_->invalidateLayerTiles(dstLayer.id, keys);
    }
    markDirty(dstX0, dstY0, dstX1, dstY1);
    setActiveIndex(newIdx);
    return true;
}

bool Document::hasClipboardImage() {
    std::lock_guard<std::mutex> lock(clipboardMutex());
    return globalClipboard().width > 0 && globalClipboard().height > 0 && !globalClipboard().rgba.empty();
}

} // namespace prisma
