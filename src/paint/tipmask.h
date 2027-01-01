#ifndef PRISMA_PAINT_TIPMASK_H
#define PRISMA_PAINT_TIPMASK_H

#include <algorithm>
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

    struct MipLevel {
        int width = 0;
        int height = 0;
        std::vector<uint8_t> alpha;
    };
    mutable std::vector<MipLevel> mips;

    bool valid() const {
        return width > 0 && height > 0 && alpha.size() == size_t(width) * size_t(height);
    }

    void invalidateMips() { mips.clear(); }

    // Lazily builds a 2x box-downsampled mip pyramid down to 2x2 so shrunk bitmap tips
    // stay smooth and anti-aliased instead of dropping thin features.
    void ensureMips() const {
        if (!mips.empty() || !valid()) return;
        int prevW = width;
        int prevH = height;
        const uint8_t* prev = alpha.data();
        while (prevW > 2 && prevH > 2) {
            const int nw = std::max(1, prevW / 2);
            const int nh = std::max(1, prevH / 2);
            MipLevel lvl;
            lvl.width = nw;
            lvl.height = nh;
            lvl.alpha.resize(size_t(nw) * size_t(nh));
            for (int y = 0; y < nh; ++y) {
                const int sy0 = y * 2;
                const int sy1 = std::min(prevH - 1, sy0 + 1);
                for (int x = 0; x < nw; ++x) {
                    const int sx0 = x * 2;
                    const int sx1 = std::min(prevW - 1, sx0 + 1);
                    const unsigned sum = unsigned(prev[size_t(sy0) * size_t(prevW) + size_t(sx0)]) +
                                         unsigned(prev[size_t(sy0) * size_t(prevW) + size_t(sx1)]) +
                                         unsigned(prev[size_t(sy1) * size_t(prevW) + size_t(sx0)]) +
                                         unsigned(prev[size_t(sy1) * size_t(prevW) + size_t(sx1)]);
                    lvl.alpha[size_t(y) * size_t(nw) + size_t(x)] = uint8_t((sum + 2u) >> 2u);
                }
            }
            prevW = nw;
            prevH = nh;
            mips.push_back(std::move(lvl));
            prev = mips.back().alpha.data();
        }
    }
};

} // namespace prisma

#endif // PRISMA_PAINT_TIPMASK_H
