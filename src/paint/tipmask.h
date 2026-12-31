#ifndef PRISMA_PAINT_TIPMASK_H
#define PRISMA_PAINT_TIPMASK_H

#include <cstddef>
#include <cstdint>
#include <vector>

namespace prisma {

// A brush tip as an engine stamps it: how much of each pixel the tip covers, one
// byte per pixel, as wide as it is tall in its own little grid. It is the tip's own
// shape, so the hard round stamp is what a missing one falls back to.
//
// The paint core has no idea what a PNG is: the application decodes one - a bitmap,
// a GIMP brush, whatever it can read - and hands this over, which is what keeps the
// core free of any image format.
struct TipMask {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> alpha;   // width * height, row-major, 0..255

    bool valid() const {
        return width > 0 && height > 0 && alpha.size() == size_t(width) * size_t(height);
    }
};

} // namespace prisma

#endif // PRISMA_PAINT_TIPMASK_H
