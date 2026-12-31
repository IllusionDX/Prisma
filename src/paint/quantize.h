#ifndef PRISMA_PAINT_QUANTIZE_H
#define PRISMA_PAINT_QUANTIZE_H

#include <cstdint>
#include <vector>

namespace prisma {

// A picture reduced to a palette: the colors it uses, which one each of its pixels is, and
// the fewest bits an index needs. Kept apart from the PNG codec because what it decides -
// how a picture with more colors than the palette holds is approximated - is a color
// decision rather than a file one.
struct IndexedPicture {
    int width = 0;
    int height = 0;
    int colorCount = 0;
    bool hasAlpha = false;
    int bitsPerPixel = 8;                 // 1, 2, 4 or 8, whatever the palette fits in
    std::vector<uint8_t> colors;         // three or four bytes per entry, r g b a
    std::vector<uint8_t> indices;         // one per pixel, row by row
};

// The picture as a palette of at most `maxColors` entries. A picture that already has few
// enough colors comes back with every one of them, exactly; one with more is reduced by
// median cut, which spends the palette on the colors that cover the most pixels.
//
// `samples` are eight-bit, row by row, in the three or four samples per pixel the caller
// says - the layout the formats here are written in.
IndexedPicture quantizeToPalette(const uint8_t *samples, int width, int height, bool alpha,
                                 int maxColors = 256);

} // namespace prisma

#endif // PRISMA_PAINT_QUANTIZE_H
