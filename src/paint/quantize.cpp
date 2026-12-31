#include "paint/quantize.h"

#include <algorithm>
#include <utility>

namespace prisma {

namespace {

// One color of the picture, once, with how many pixels use it. The key holds r, g, b and
// a from the top, which is also the order the channels are compared in.
struct Color {
    uint32_t key = 0;
    uint32_t count = 0;
};

uint8_t channelOf(uint32_t key, int channel)
{
    return uint8_t((key >> (24 - 8 * channel)) & 0xFFu);
}

// A run of colors the cut is still dividing, with the weight it holds: keeping it here is
// what stops choosing the next run to split from walking every run again.
struct Box {
    int begin = 0;
    int end = 0;
    uint64_t weight = 0;
};

uint64_t weightBetween(const std::vector<Color> &colors, int begin, int end)
{
    uint64_t sum = 0;
    for (int i = begin; i < end; ++i) sum += colors[size_t(i)].count;
    return sum;
}

// The channel a run spreads over most, which is the one a cut through it divides best.
int widestChannel(const std::vector<Color> &colors, const Box &box)
{
    uint8_t low[4] = {255, 255, 255, 255};
    uint8_t high[4] = {0, 0, 0, 0};
    for (int i = box.begin; i < box.end; ++i) {
        const uint32_t key = colors[size_t(i)].key;
        for (int c = 0; c < 4; ++c) {
            const uint8_t v = channelOf(key, c);
            low[c] = std::min(low[c], v);
            high[c] = std::max(high[c], v);
        }
    }
    int widest = 0;
    for (int c = 1; c < 4; ++c)
        if (int(high[c]) - int(low[c]) > int(high[widest]) - int(low[widest])) widest = c;
    return widest;
}

} // namespace

IndexedPicture quantizeToPalette(const uint8_t *samples, int width, int height, bool alpha,
                                 int maxColors)
{
    IndexedPicture out;
    if (width <= 0 || height <= 0 || !samples) return out;
    maxColors = std::clamp(maxColors, 1, 256);

    out.width = width;
    out.height = height;
    out.hasAlpha = alpha;

    const int channels = alpha ? 4 : 3;
    const size_t pixels = size_t(width) * size_t(height);
    // A pixel's color as one key, which is what the palette is looked up by. Asked twice:
    // once to collect the colors, and once per pixel at the end, when the list of them has
    // been sorted and no longer says which pixel was which.
    const auto keyOf = [&](size_t i) {
        const uint8_t *p = samples + i * size_t(channels);
        return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8)
               | uint32_t(alpha ? p[3] : 0xFFu);
    };

    // The picture's colors, once each. Sorting the pixels' keys and counting the runs does
    // that with one sort and one pass, which is what a picture of a few megapixels can
    // afford, and it is what lets a picture with few enough colors come back exactly.
    std::vector<uint32_t> sorted(pixels);
    for (size_t i = 0; i < pixels; ++i) sorted[i] = keyOf(i);
    std::sort(sorted.begin(), sorted.end());

    std::vector<Color> colors;
    for (size_t i = 0; i < pixels;) {
        const uint32_t key = sorted[i];
        size_t run = 1;
        while (i + run < pixels && sorted[i + run] == key) ++run;
        colors.push_back(Color{key, uint32_t(run)});
        i += run;
    }

    // The palette: one entry per color when there are few enough of them, and one per run
    // of the cut when there are not. `entryOf` says which entry each color of the list
    // became, against the list's order at the end, which the cut has moved about.
    const int distinct = int(colors.size());
    std::vector<int> entryOf(size_t(distinct), 0);
    std::vector<uint32_t> palette;

    if (distinct <= maxColors) {
        // Few enough colors as they are: every one of them is in the palette, and the
        // picture comes back the picture it was.
        palette.reserve(size_t(distinct));
        for (int i = 0; i < distinct; ++i) {
            palette.push_back(colors[size_t(i)].key);
            entryOf[size_t(i)] = i;
        }
    } else {
        // More colors than the palette holds: the room is spent by median cut, splitting
        // the run that covers the most pixels along the channel it spreads over most, until
        // there are as many runs as colors allowed.
        std::vector<Box> boxes;
        boxes.push_back(Box{0, distinct, weightBetween(colors, 0, distinct)});
        while (int(boxes.size()) < maxColors) {
            size_t chosen = boxes.size();
            for (size_t b = 0; b < boxes.size(); ++b)
                if (boxes[b].end - boxes[b].begin >= 2
                    && (chosen == boxes.size() || boxes[b].weight > boxes[chosen].weight))
                    chosen = b;
            if (chosen == boxes.size()) break;          // nothing left that can be cut

            const Box box = boxes[chosen];
            const int shift = 24 - 8 * widestChannel(colors, box);
            std::sort(colors.begin() + box.begin, colors.begin() + box.end,
                      [shift](const Color &a, const Color &b) {
                          return ((a.key >> shift) & 0xFFu) < ((b.key >> shift) & 0xFFu);
                      });
            // The cut is at the median by pixels, so the halves hold about the same amount
            // of picture rather than the same number of colors.
            const uint64_t half = box.weight / 2;
            uint64_t running = 0;
            int cut = box.begin + 1;
            for (int i = box.begin; i < box.end - 1; ++i) {
                running += colors[size_t(i)].count;
                cut = i + 1;
                if (running >= half) break;
            }
            boxes[chosen] = Box{box.begin, cut, weightBetween(colors, box.begin, cut)};
            boxes.push_back(Box{cut, box.end, weightBetween(colors, cut, box.end)});
        }

        // Each run becomes one palette entry, its color the mean of what is in it weighted
        // by how many pixels each color of it covers.
        palette.reserve(boxes.size());
        for (const Box &box : boxes) {
            uint64_t sum[4] = {0, 0, 0, 0};
            for (int i = box.begin; i < box.end; ++i) {
                const uint32_t key = colors[size_t(i)].key;
                const uint64_t weight = colors[size_t(i)].count;
                for (int c = 0; c < 4; ++c) sum[c] += uint64_t(channelOf(key, c)) * weight;
            }
            uint32_t key = 0;
            for (int c = 0; c < 4; ++c) {
                const uint8_t v =
                    uint8_t(box.weight ? (sum[c] + box.weight / 2) / box.weight : 0);
                key |= uint32_t(v) << (24 - 8 * c);
            }
            const int entry = int(palette.size());
            palette.push_back(key);
            for (int i = box.begin; i < box.end; ++i) entryOf[size_t(i)] = entry;
        }
    }

    out.colorCount = int(palette.size());
    out.bitsPerPixel = out.colorCount <= 2    ? 1
                       : out.colorCount <= 4  ? 2
                       : out.colorCount <= 16 ? 4
                                               : 8;
    const int entry = alpha ? 4 : 3;
    out.colors.resize(size_t(out.colorCount) * size_t(entry));
    for (int i = 0; i < out.colorCount; ++i)
        for (int c = 0; c < entry; ++c)
            out.colors[size_t(i) * size_t(entry) + size_t(c)] =
                channelOf(palette[size_t(i)], c);

    // Which entry each color is, in key order: the cut has moved the colors about, so this
    // is the table a pixel's color is found in by bisection rather than the list itself.
    std::vector<std::pair<uint32_t, uint8_t>> lookup;
    lookup.resize(size_t(distinct));
    for (int i = 0; i < distinct; ++i)
        lookup[size_t(i)] = {colors[size_t(i)].key, uint8_t(entryOf[size_t(i)])};
    std::sort(lookup.begin(), lookup.end());

    out.indices.resize(pixels);
    for (size_t i = 0; i < pixels; ++i) {
        const std::pair<uint32_t, uint8_t> key{keyOf(i), 0};
        const std::vector<std::pair<uint32_t, uint8_t>>::const_iterator found =
            std::lower_bound(lookup.begin(), lookup.end(), key);
        out.indices[i] = found->second;
    }
    return out;
}

} // namespace prisma
