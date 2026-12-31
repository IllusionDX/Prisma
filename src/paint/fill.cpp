#include "paint/fill.h"

#include "paint/intrect.h"
#include "paint/pixelops.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace prisma {

namespace {

// Whether a pixel is within `tol` of the seed, channel by channel and alpha
// included: a region that stopped against a half-covered edge pixel has to see
// the difference, or a fill would creep over the line it stopped against. The
// distance is compared in the units the sample stores, so the same tolerance
// number means the same distance at every depth.
template <int BPP, typename T>
bool sameColor(const TileGrid<BPP, T>& img, int x, int y, const T* seed, double tol) {
    const T* p = img.at(x, y);
    for (int i = 0; i < BPP; ++i) {
        // A pixel with no tile reads as zero, and both sides are read in the channels'
        // own units, which is the scale the tolerance was worked out for.
        const double v = p ? ChannelOps<T>::toUnits(p[i]) : 0.0;
        if (std::abs(v - ChannelOps<T>::toUnits(seed[i])) > tol) return false;
    }
    return true;
}

} // namespace

template <int BPP, typename T>
TileGrid<1> floodFillRegion(const TileGrid<BPP, T>& sample, int x, int y, int tolerance,
                            float antialias) {
    TileGrid<1> coverage;
    if (!sample.valid()) return coverage;
    if (x < 0 || y < 0 || x >= sample.width() || y >= sample.height()) return coverage;
    coverage.resize(sample.width(), sample.height());

    T seed[BPP] = {};
    if (const T* s = sample.at(x, y))
        for (int i = 0; i < BPP; ++i) seed[i] = s[i];

    const double tol = toleranceInChannels<T>(std::clamp(tolerance, 0, 255));
    const int w = sample.width(), h = sample.height();
    // One byte per pixel is enough to remember the region while it is being found,
    // and it is far smaller than the canvas itself. The region is only written out
    // once the scan is done, so the scan never reads a pixel it wrote: looking for a
    // region in the grid it is about to be painted into needs no copy.
    std::vector<uint8_t> seen((size_t)w * (size_t)h, 0);
    std::vector<std::pair<int, int>> stack;
    stack.push_back({x, y});
    // The seed seeds the extent as well: `add` on its own leaves the origin in it,
    // and the extent is what the border pass and the write-out walk.
    IntRect out;
    out = {x, y, x + 1, y + 1};

    while (!stack.empty()) {
        const auto [sx, sy] = stack.back();
        stack.pop_back();
        if (seen[(size_t)sy * w + sx] || !sameColor(sample, sx, sy, seed, tol)) continue;

        int x0 = sx;
        while (x0 > 0 && !seen[(size_t)sy * w + x0 - 1] && sameColor(sample, x0 - 1, sy, seed, tol))
            --x0;
        int x1 = sx;
        while (x1 < w - 1 && !seen[(size_t)sy * w + x1 + 1] && sameColor(sample, x1 + 1, sy, seed, tol))
            ++x1;

        for (int i = x0; i <= x1; ++i) {
            seen[(size_t)sy * w + i] = 1;
            out.add(i, sy);
        }

        for (int ny = sy - 1; ny <= sy + 1; ny += 2) {
            if (ny < 0 || ny >= h) continue;
            int i = x0;
            while (i <= x1) {
                while (i <= x1 && (seen[(size_t)ny * w + i] || !sameColor(sample, i, ny, seed, tol)))
                    ++i;
                if (i > x1) break;
                stack.push_back({i, ny});
                while (i <= x1 && !seen[(size_t)ny * w + i] && sameColor(sample, i, ny, seed, tol))
                    ++i;
            }
        }
    }

    // Antialiasing: a pixel the region cuts diagonally is only partly inside, so it
    // gets a partial coverage instead of being left as a hard step. Along a straight
    // edge a pixel is fully outside and stays at nothing, which is what keeps a fill
    // from creeping over the line it stopped against.
    const bool soft = antialias > 0.0f;
    std::vector<uint8_t> edge;
    if (soft) {
        const float k = std::min(0.5f, antialias * 0.5f);
        edge.assign((size_t)w * (size_t)h, 0);
        const int ex0 = std::max(0, out.x0 - 2), ex1 = std::min(w, out.x1 + 2);
        const int ey0 = std::max(0, out.y0 - 2), ey1 = std::min(h, out.y1 + 2);
        for (int py = ey0; py < ey1; ++py) {
            for (int px = ex0; px < ex1; ++px) {
                const size_t i = (size_t)py * w + px;
                if (seen[i]) continue;
                const bool l = px > 0 && seen[i - 1];
                const bool r = px + 1 < w && seen[i + 1];
                const bool u = py > 0 && seen[i - w];
                const bool d = py + 1 < h && seen[i + w];
                // Only a corner leaves a pixel part in: opposite neighbors mean
                // the region passes on both sides and the pixel is all gap.
                const bool corner = (l && u) || (l && d) || (r && u) || (r && d) ||
                                    (int)l + (int)r + (int)u + (int)d >= 3;
                if (corner) edge[i] = (uint8_t)std::lround(k * 255.0f);
            }
        }
        if (antialias >= 2.0f) {
            // The widest setting feathers one pixel further, at half strength.
            const std::vector<uint8_t> first = edge;
            for (int py = ey0; py < ey1; ++py) {
                for (int px = ex0; px < ex1; ++px) {
                    const size_t i = (size_t)py * w + px;
                    if (seen[i] || first[i]) continue;
                    uint8_t m = 0;
                    if (px > 0) m = std::max(m, first[i - 1]);
                    if (px + 1 < w) m = std::max(m, first[i + 1]);
                    if (py > 0) m = std::max(m, first[i - w]);
                    if (py + 1 < h) m = std::max(m, first[i + w]);
                    edge[i] = (uint8_t)(m / 2);
                }
            }
        }
    }

    // The region and its border, written out as one coverage grid, tile by tile:
    // resolving each tile once and indexing into it is what keeps a fill of a whole
    // canvas from hashing per pixel.
    for (int ty = tileOf(out.y0); ty <= tileOf(out.y1 - 1); ++ty) {
        const int row0 = std::max(out.y0, ty * kTileSize);
        const int row1 = std::min(out.y1, (ty + 1) * kTileSize);
        for (int tx = tileOf(out.x0); tx <= tileOf(out.x1 - 1); ++tx) {
            const int col0 = std::max(out.x0, tx * kTileSize);
            const int col1 = std::min(out.x1, (tx + 1) * kTileSize);

            // A tile is only allocated once something lands in it, so the coverage
            // is as sparse as the region and the record that follows it.
            uint8_t* data = nullptr;
            for (int py = row0; py < row1; ++py) {
                for (int px = col0; px < col1; ++px) {
                    const size_t i = (size_t)py * w + px;
                    const uint8_t v = seen[i] ? (uint8_t)255 : (soft ? edge[i] : (uint8_t)0);
                    if (v == 0) continue;
                    if (!data) data = coverage.ensureTile(tx, ty).data();
                    data[TileGrid<1>::tileOffset(px, py)] = v;
                }
            }
        }
    }

    return coverage;
}

// The formats the tools can already read; a deeper one is instantiated here the day the
// storage takes it.
template TileGrid<1> floodFillRegion<4, uint8_t>(const TileGrid<4, uint8_t>&, int, int, int,
                                                 float);
template TileGrid<1> floodFillRegion<4, uint16_t>(const TileGrid<4, uint16_t>&, int, int, int,
                                                  float);
template TileGrid<1> floodFillRegion<4, Half>(const TileGrid<4, Half>&, int, int, int, float);
template TileGrid<1> floodFillRegion<4, float>(const TileGrid<4, float>&, int, int, int, float);
template TileGrid<1> floodFillRegion<5, uint8_t>(const TileGrid<5, uint8_t>&, int, int, int,
                                                 float);
template TileGrid<1> floodFillRegion<5, uint16_t>(const TileGrid<5, uint16_t>&, int, int, int,
                                                  float);
template TileGrid<1> floodFillRegion<5, Half>(const TileGrid<5, Half>&, int, int, int, float);
template TileGrid<1> floodFillRegion<5, float>(const TileGrid<5, float>&, int, int, int, float);

} // namespace prisma
