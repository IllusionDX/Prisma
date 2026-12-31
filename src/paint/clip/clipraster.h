#ifndef PRISMA_PAINT_CLIP_CLIPRASTER_H
#define PRISMA_PAINT_CLIP_CLIPRASTER_H

#include <cstdint>
#include <string>
#include <vector>

namespace prisma {

class ClipContainer;
class ClipDatabase;

// A decoded offscreen: straight RGBA8888, row-major, four bytes a pixel.
struct ClipImage {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgba;

    bool empty() const { return width <= 0 || height <= 0 || rgba.empty(); }
    const uint8_t* scanLine(int y) const { return rgba.data() + size_t(y) * size_t(width) * 4; }
};

// An offscreen's attribute: the bitmap size, the tile grid, the channel packing the tiles
// inflate to, and whether an untouched tile reads as opaque.
struct ClipOffscreenFormat {
    int width = 0;
    int height = 0;
    int gridWidth = 0;
    int gridHeight = 0;
    int tileWidth = 0;
    int tileHeight = 0;
    int channels = 0;   // per pixel in a tile: the alpha plane plus the colour buffer
    std::string layout; // "rgba8", "gray8" or "gray8+alpha"; empty when the packing is none of them
    bool defaultFill = false;

    // False, with a reason, when the blob is not the three labelled sections it should be.
    bool parse(const std::vector<uint8_t>& attribute, std::string& error);
};

// Decodes one offscreen into straight RGBA: the `Offscreen` row names the format and the
// external cell holding the tile blocks. False, with a reason, when the packing is not one
// this reader honours or the blocks do not add up.
bool readOffscreenImage(const ClipContainer& container, const ClipDatabase& database,
                        int64_t offscreenId, ClipImage& out, std::string& error);

} // namespace prisma

#endif // PRISMA_PAINT_CLIP_CLIPRASTER_H
