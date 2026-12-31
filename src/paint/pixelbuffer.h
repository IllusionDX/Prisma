#ifndef PRISMA_PAINT_PIXELBUFFER_H
#define PRISMA_PAINT_PIXELBUFFER_H

#include "paint/pixelformat.h"
#include "paint/pixelops.h"
#include "paint/tilegrid.h"

#include <cstddef>
#include <type_traits>
#include <variant>
#include <vector>

namespace prisma {

// The pixels of a layer or of the composite, at the document's format: a TileGrid
// whose channel count and channel type come from it. This variant is the one
// place a depth is a runtime value. What does not care about the depth - the
// history, the dirty rects, the layer list - asks the class below; what does care
// visits data() once per tile and then works in the depth's own type, which is
// what keeps the visit out of every pixel loop.
//
// The depths arrive here as their paths are written. The storage takes every depth of
// both color modes - RGB's four and the inks' four, which are the same depths with a
// fifth channel - and what lands one stage at a time is the screen and the file paths
// around it, which `bufferSupports` answers for.
using PixelBufferData = std::variant<TileGrid<4, uint8_t>, TileGrid<4, uint16_t>,
                                     TileGrid<4, Half>, TileGrid<4, float>,
                                     TileGrid<5, uint8_t>, TileGrid<5, uint16_t>,
                                     TileGrid<5, Half>, TileGrid<5, float>>;

// One tile of a layer traveling in the history. The channel count is part of the type
// as well as the sample type: a four-channel tile of bytes and a five-channel one are
// both a vector of bytes, and a variant could not tell those two apart.
template <int BPP, typename T>
struct TypedTile {
    using Tile = typename TileGrid<BPP, T>::Tile;

    Tile pixels;
};

using PixelTile =
    std::variant<TypedTile<4, uint8_t>, TypedTile<4, uint16_t>, TypedTile<4, Half>,
                 TypedTile<4, float>, TypedTile<5, uint8_t>, TypedTile<5, uint16_t>,
                 TypedTile<5, Half>, TypedTile<5, float>>;

using MaskBufferData = std::variant<TileGrid<1, uint8_t>, TileGrid<1, uint16_t>,
                                    TileGrid<1, Half>, TileGrid<1, float>>;

using MaskTile = std::variant<TypedTile<1, uint8_t>, TypedTile<1, uint16_t>,
                              TypedTile<1, Half>, TypedTile<1, float>>;

inline size_t tileBytes(const PixelTile& tile) {
    return std::visit(
        [](const auto& typed) {
            return typed.pixels.size() *
                   sizeof(typename std::decay_t<decltype(typed.pixels)>::value_type);
        },
        tile);
}

inline size_t maskTileBytes(const MaskTile& tile) {
    return std::visit(
        [](const auto& typed) {
            return typed.pixels.size() *
                   sizeof(typename std::decay_t<decltype(typed.pixels)>::value_type);
        },
        tile);
}

inline MaskBufferData makeMaskBuffer(PixelFormat format) {
    switch (format.depth) {
    case ChannelDepth::Int16: return TileGrid<1, uint16_t>{};
    case ChannelDepth::Half:  return TileGrid<1, Half>{};
    case ChannelDepth::Float: return TileGrid<1, float>{};
    case ChannelDepth::Int8:  break;
    }
    return TileGrid<1, uint8_t>{};
}

// Whether the whole path carries this format yet - storage, screen and files - which is
// what the New dialog may offer. Every depth of both modes is here: the ink mode
// converts to color for the screen and for the formats that hold no inks, and keeps
// its own inks in the format that does.
inline bool bufferSupports(PixelFormat) { return true; }

// The empty buffer of a format, or of RGB 8 when the one asked for is one the storage
// cannot take: a document never reports a format it is not storing.
inline PixelBufferData makeBuffer(PixelFormat format) {
    if (format.mode == ColorMode::CMYK) {
        switch (format.depth) {
        case ChannelDepth::Int16: return TileGrid<5, uint16_t>{};
        case ChannelDepth::Half:  return TileGrid<5, Half>{};
        case ChannelDepth::Float: return TileGrid<5, float>{};
        case ChannelDepth::Int8:  break;
        }
        return TileGrid<5, uint8_t>{};
    }
    switch (format.depth) {
    case ChannelDepth::Int16: return TileGrid<4, uint16_t>{};
    case ChannelDepth::Half:  return TileGrid<4, Half>{};
    case ChannelDepth::Float: return TileGrid<4, float>{};
    case ChannelDepth::Int8:  break;
    }
    return TileGrid<4, uint8_t>{};
}

class PixelBuffer {
public:
    bool valid() const {
        return std::visit([](const auto& g) { return g.valid(); }, data_);
    }
    int width() const { return std::visit([](const auto& g) { return g.width(); }, data_); }
    int height() const { return std::visit([](const auto& g) { return g.height(); }, data_); }
    size_t tileCount() const {
        return std::visit([](const auto& g) { return g.tileCount(); }, data_);
    }
    bool hasTile(int tx, int ty) const {
        return std::visit([&](const auto& g) { return g.tile(tx, ty) != nullptr; }, data_);
    }
    // What one of its tiles costs, which is what the history budget measures.
    size_t bytesPerTile() const {
        return std::visit([](const auto& g) { return g.kTileBytes; }, data_);
    }
    void resize(int w, int h) {
        std::visit([&](auto& g) { g.resize(w, h); }, data_);
    }
    void clear() { std::visit([](auto& g) { g.clear(); }, data_); }

    // Fills the whole buffer with one color, at its own depth: what a white page
    // is. The color comes in as the interface's 8 bits, as it does everywhere
    // else, and a fully transparent one simply leaves the buffer empty.
    void fill(uint32_t argb) {
        if ((argb & 0xFF000000u) == 0) {
            clear();
            return;
        }
        std::visit(
            [&](auto& grid) {
                using Grid = std::decay_t<decltype(grid)>;
                using T = typename Grid::Channel;
                constexpr int BPP = Grid::kChannels;
                T ink[BPP - 1] = {};
                const float alpha = unpackColor<BPP>(argb, ink);
                T value[BPP] = {};
                for (int i = 0; i < BPP - 1; ++i) value[i] = ink[i];
                value[BPP - 1] = ChannelOps<T>::fromFloat(alpha);
                for (int y = 0; y < grid.height(); ++y)
                    for (int x = 0; x < grid.width(); ++x) {
                        T* p = grid.writeAt(x, y);
                        for (int c = 0; c < BPP; ++c) p[c] = value[c];
                    }
            },
            data_);
    }

    // So a buffer can be set from the variant a format resolves to, and asked for
    // the format it holds.
    PixelBuffer() = default;
    PixelBuffer(PixelBufferData data) : data_(std::move(data)) {}
    PixelBuffer& operator=(PixelBufferData data) {
        data_ = std::move(data);
        return *this;
    }

    // For the loops that have to work at the depth's own type.
    PixelBufferData& data() { return data_; }
    const PixelBufferData& data() const { return data_; }

private:
    PixelBufferData data_;
};

// Single-channel sparse layer mask matching the document's channel depth
// (8-bit, 16-bit integer, 16-bit half float, or 32-bit float).
class MaskBuffer {
public:
    bool valid() const {
        return std::visit([](const auto& g) { return g.valid(); }, data_);
    }
    int width() const { return std::visit([](const auto& g) { return g.width(); }, data_); }
    int height() const { return std::visit([](const auto& g) { return g.height(); }, data_); }
    size_t tileCount() const {
        return std::visit([](const auto& g) { return g.tileCount(); }, data_);
    }
    size_t bytesPerTile() const {
        return std::visit([](const auto& g) { return g.kTileBytes; }, data_);
    }
    void resize(int w, int h) {
        std::visit([&](auto& g) { g.resize(w, h); }, data_);
    }
    void clear() { std::visit([](auto& g) { g.clear(); }, data_); }

    MaskBuffer() = default;
    MaskBuffer(MaskBufferData data) : data_(std::move(data)) {}
    MaskBuffer& operator=(MaskBufferData data) {
        data_ = std::move(data);
        return *this;
    }

    MaskBufferData& data() { return data_; }
    const MaskBufferData& data() const { return data_; }

private:
    MaskBufferData data_;
};

} // namespace prisma

#endif // PRISMA_PAINT_PIXELBUFFER_H
