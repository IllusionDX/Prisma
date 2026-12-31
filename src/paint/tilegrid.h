#ifndef PRISMA_PAINT_TILEGRID_H
#define PRISMA_PAINT_TILEGRID_H

#include "paint/intrect.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace prisma {

// 64x64 tiles: big enough that per-tile overhead disappears, small enough that
// a stray stamp only allocates a little.
constexpr int kTileShift = 6;
constexpr int kTileSize = 1 << kTileShift;
constexpr int kTileMask = kTileSize - 1;
// Tiles are uploaded with one texel of their neighbors around them. Bilinear
// filtering at a tile edge needs those texels; without them the filter taps
// that fall outside the tile are dropped and a stroke edge is cut short
// wherever it crosses a tile boundary - the visible grid this avoids.
constexpr int kTileBleed = 1;
constexpr int kTileTextureSize = kTileSize + 2 * kTileBleed;

inline int tileOf(int v) { return v >> kTileShift; }

struct TileCoord {
    int x = 0, y = 0;
};

inline uint64_t tileKey(int tx, int ty) {
    return ((uint64_t)(uint32_t)ty << 32) | (uint64_t)(uint32_t)tx;
}
inline int keyTileX(uint64_t k) { return (int)(uint32_t)k; }
inline int keyTileY(uint64_t k) { return (int)(k >> 32); }

// Sparse pixel storage: only tiles that were actually written hold memory, and
// pixels outside them read as zero. BPP is the channels per pixel - 4 for
// straight RGBA, 1 for a coverage mask - and T is what a channel is stored in,
// which is what makes a color depth a parameter of the grid rather than a
// second copy of it: 16 bits is BPP 4 of uint16_t, float is BPP 4 of float, and
// CMYK is BPP 5 of uint8_t. A clean 8000x8000 layer costs nothing instead of
// 256 MB.
template <int BPP, typename T = uint8_t>
class TileGrid {
public:
    using Channel = T;
    using Tile = std::vector<T>;

    // The channels a pixel of this grid has, which is what the pixel operations
    // need to know about it.
    static constexpr int kChannels = BPP;

    // What one tile costs. The history budget and the layer sizes are measured
    // in bytes, so a deeper document is seen to cost more per tile.
    static constexpr size_t kTileElements = (size_t)kTileSize * kTileSize * BPP;
    static constexpr size_t kTileBytes = kTileElements * sizeof(T);

    void resize(int w, int h) {
        width_ = std::max(0, w);
        height_ = std::max(0, h);
        tiles_.clear();
        ex0_ = 0;
        ey0_ = 0;
        ex1_ = width_;
        ey1_ = height_;
    }
    void clear() { tiles_.clear(); }

    int width() const { return width_; }
    int height() const { return height_; }

    // The area this grid answers for. It starts as the page and grows the first time something is
    // written outside it, which is what lets a layer keep content past the canvas edge instead of the
    // edge silently swallowing it: the page stays the page, the storage stops cutting.
    IntRect extent() const { return IntRect{ex0_, ey0_, ex1_, ey1_}; }

    // Grows the extent so it contains the pixel. Nothing is allocated: a grown extent with no tile
    // still reads as zero.
    void include(int x, int y) {
        if (x < ex0_) ex0_ = x;
        if (y < ey0_) ey0_ = y;
        if (x + 1 > ex1_) ex1_ = x + 1;
        if (y + 1 > ey1_) ey1_ = y + 1;
    }
    void include(const IntRect& r) {
        if (r.empty()) return;
        include(r.x0, r.y0);
        include(r.x1 - 1, r.y1 - 1);
    }

    // Where the tiles that exist actually are: the difference between this and extent() is what was
    // declared to exist but never painted.
    IntRect bounds() const {
        IntRect r{0, 0, 0, 0};
        for (const auto& entry : tiles_) {
            const int tx = keyTileX(entry.first);
            const int ty = keyTileY(entry.first);
            if (tileIsZero(entry.second)) continue;
            // Tiles are allocated whole, so the tile rect is clipped to the extent: the extent is what
            // was actually written, and it is the pixel-accurate answer.
            IntRect tile{tx * kTileSize, ty * kTileSize, (tx + 1) * kTileSize, (ty + 1) * kTileSize};
            tile.x0 = std::max(tile.x0, ex0_);
            tile.y0 = std::max(tile.y0, ey0_);
            tile.x1 = std::min(tile.x1, ex1_);
            tile.y1 = std::min(tile.y1, ey1_);
            r.merge(tile);
        }
        return r;
    }
    bool valid() const { return width_ > 0 && height_ > 0; }
    bool empty() const { return tiles_.empty(); }
    size_t tileCount() const { return tiles_.size(); }

    const Tile* tile(int tx, int ty) const {
        auto it = tiles_.find(tileKey(tx, ty));
        return it == tiles_.end() ? nullptr : &it->second;
    }
    Tile* tile(int tx, int ty) {
        auto it = tiles_.find(tileKey(tx, ty));
        return it == tiles_.end() ? nullptr : &it->second;
    }
    Tile& ensureTile(int tx, int ty) {
        Tile& t = tiles_[tileKey(tx, ty)];
        if (t.empty()) t.assign(kTileElements, T{});
        return t;
    }
    void dropTile(int tx, int ty) { tiles_.erase(tileKey(tx, ty)); }

    // The packed 8-bit value: AARRGGBB for RGBA, one byte for a coverage mask.
    // It is what the 8-bit pipeline and the interface speak, so it stays; the
    // deeper formats work through at(), which hands back the channels as the
    // format stores them instead of packing them into 32 bits.
    static constexpr bool kPacked8 = std::is_same_v<T, uint8_t> && (BPP == 1 || BPP == 4);

    // Straight RGBA (BPP 4) or coverage (BPP 1); 0 where no tile exists.
    uint32_t pixel(int x, int y) const {
        static_assert(kPacked8, "a deeper tile has no packed 32-bit value; use at()");
        if (x < ex0_ || y < ey0_ || x >= ex1_ || y >= ey1_) return 0;
        const Tile* t = tile(tileOf(x), tileOf(y));
        if (!t) return 0;
        const size_t o = tileOffset(x, y);
        const uint8_t* p = t->data() + o;
        if constexpr (BPP == 4)
            return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
                   ((uint32_t)p[3] << 24);
        else
            return p[0];
    }

    void setPixel(int x, int y, uint32_t v) {
        static_assert(kPacked8, "a deeper tile has no packed 32-bit value; use at()");
        if (v != 0) include(x, y);
        if (v == 0) {
            // Writing transparency into a missing tile stays allocation-free.
            Tile* t = tile(tileOf(x), tileOf(y));
            if (!t) return;
        }
        Tile& t = ensureTile(tileOf(x), tileOf(y));
        uint8_t* p = reinterpret_cast<uint8_t*>(t.data() + tileOffset(x, y));
        if constexpr (BPP == 4) {
            p[0] = (uint8_t)(v & 0xFF);
            p[1] = (uint8_t)((v >> 8) & 0xFF);
            p[2] = (uint8_t)((v >> 16) & 0xFF);
            p[3] = (uint8_t)((v >> 24) & 0xFF);
        } else {
            p[0] = (uint8_t)v;
        }
    }

    // One pixel's channels as the format stores them, or null where the layer has
    // no tile. Reading is what a missing tile means: zeroes, which is why the
    // caller that needs the difference can look at tile() instead.
    const T* at(int x, int y) const {
        if (x < ex0_ || y < ey0_ || x >= ex1_ || y >= ey1_) return nullptr;
        const Tile* t = tile(tileOf(x), tileOf(y));
        return t ? t->data() + tileOffset(x, y) : nullptr;
    }

    // The same for writing, which has to allocate the tile the pixel lives in:
    // that is why it is a second name and not an overload at() that quietly
    // turns a read into an allocation.
    T* writeAt(int x, int y) {
        include(x, y);
        return ensureTile(tileOf(x), tileOf(y)).data() + tileOffset(x, y);
    }

    const std::unordered_map<uint64_t, Tile>& tiles() const { return tiles_; }
    std::unordered_map<uint64_t, Tile>& tiles() { return tiles_; }

    // Offset of (x, y) inside its own tile, in elements of T - so for an 8-bit
    // channel it is a byte offset, and for a deeper one it is where the pixel's
    // channels start. Resolving the tile once and indexing with this replaces a
    // hash lookup per pixel, which is what the stamping and compositing loops
    // are made of.
    static constexpr size_t tileOffset(int x, int y) {
        return ((size_t)(y & kTileMask) * kTileSize + (x & kTileMask)) * BPP;
    }

    // Fills the whole canvas with one value, which is what "fill layer" means.
    void fill(uint32_t v) {
        static_assert(kPacked8, "a deeper tile has no packed 32-bit value; use at()");
        if (v == 0) {
            tiles_.clear();
            return;
        }
        for (int y = 0; y < height_; ++y)
            for (int x = 0; x < width_; ++x) setPixel(x, y, v);
    }

    static bool tileIsZero(const Tile& t) {
        for (T v : t)
            if (v != T{}) return false;
        return true;
    }

private:
    int width_ = 0, height_ = 0;
    int ex0_ = 0, ey0_ = 0, ex1_ = 0, ey1_ = 0;   // extent, page by default
    std::unordered_map<uint64_t, Tile> tiles_;
};

} // namespace prisma

#endif // PRISMA_PAINT_TILEGRID_H
