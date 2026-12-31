#ifndef PRISMA_PAINT_RGBA8IMAGE_H
#define PRISMA_PAINT_RGBA8IMAGE_H

#include <cstdint>
#include <vector>

namespace prisma {

// A picture at the one depth the simple formats hold: straight RGBA, one byte a sample,
// row by row. The deeper codecs each have a struct of their own because they carry depth;
// this is what the formats that cannot hold anything else decode into.
struct Rgba8Image {
    int width = 0;
    int height = 0;
    bool alpha = false;               // the picture was written with transparency
    double dpi = 0.0;                 // 0 when the file does not say
    std::vector<uint8_t> samples;     // r, g, b, a: four bytes a pixel
};

} // namespace prisma

#endif // PRISMA_PAINT_RGBA8IMAGE_H
