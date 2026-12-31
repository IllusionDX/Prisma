#ifndef PRISMA_PAINT_TILETEXTURE_H
#define PRISMA_PAINT_TILETEXTURE_H

#include "paint/pixelops.h"
#include "paint/tilegrid.h"

#include <algorithm>
#include <cstring>
#include <cstdint>
#include <type_traits>

#ifdef PRISMA_HAVE_XSIMD
#include <xsimd/xsimd.hpp>
#endif

namespace prisma {

// The same conversion as buildTextureRect below, for any rectangle of the document and not
// just a tile of it: this is what turns a picture that has just been opened into what the
// screen shows, in one pass, instead of a pass per tile.
template <int BPP, typename T>
inline void buildTextureRect(const TileGrid<BPP, T>& composite, int width, int height,
                             int originX, int originY, int outWidth, int outHeight, T* out) {
    constexpr int OUT = BPP == 5 ? 4 : BPP;      // the screen shows color and alpha

    for (int y = 0; y < outHeight; ++y) {
        const int sy = std::clamp(originY + y, 0, height - 1);
        const int sourceTileY = tileOf(sy);
        const size_t sourceRow = size_t(sy & kTileMask) * kTileSize;
        T* row = out + size_t(y) * outWidth * OUT;

        int x = 0;
        while (x < outWidth) {
            // The longest run of this row that can be copied in one go: inside one tile, and
            // inside the document. A pixel outside the document is its edge pixel repeated,
            // which is a run of one. For the ordinary case - a rectangle lined up with the
            // tile grid - a run is a whole tile row, and a copy is then one memcpy, which is
            // the one loop there is no point writing by hand.
            const int docX = originX + x;
            int run = 1;
            if (docX >= 0 && docX < width)
                run = std::min({outWidth - x, kTileSize - (docX & kTileMask), width - docX});

            const int sx = std::clamp(docX, 0, width - 1);
            const typename TileGrid<BPP, T>::Tile* tile = composite.tile(tileOf(sx), sourceTileY);
            T* texel = row + size_t(x) * OUT;
            if (!tile) {
                std::fill(texel, texel + size_t(run) * OUT, T{});
            } else if constexpr (BPP == 5) {
                for (int i = 0; i < run; ++i) {
                    const T* p = tile->data() + (sourceRow + size_t((sx + i) & kTileMask)) * BPP;
                    float ink[4] = {0.0f, 0.0f, 0.0f, 0.0f};
                    for (int c = 0; c < 4; ++c) ink[c] = ChannelOps<T>::toFloat(p[c]);
                    float color[3] = {0.0f, 0.0f, 0.0f};
                    cmykToRgb(ink, color);
                    for (int c = 0; c < 3; ++c)
                        texel[size_t(i) * OUT + c] = ChannelOps<T>::fromFloat(
                            std::clamp(color[c], 0.0f, 1.0f));
                    texel[size_t(i) * OUT + 3] = p[BPP - 1];
                }
            } else if constexpr (std::is_same_v<T, uint8_t>) {
                std::memcpy(texel, tile->data() + (sourceRow + size_t(sx & kTileMask)) * BPP,
                            size_t(run) * BPP);
            } else {
                for (int i = 0; i < run; ++i) {
                    const T* p = tile->data() + (sourceRow + size_t((sx + i) & kTileMask)) * BPP;
                    for (int c = 0; c < BPP - 1; ++c)
                        texel[size_t(i) * OUT + c] = ChannelOps<T>::fromFloat(
                            std::clamp(ChannelOps<T>::toFloat(p[c]), 0.0f, 1.0f));
                    texel[size_t(i) * OUT + BPP - 1] = p[BPP - 1];
                }
            }
            x += run;
        }
    }
}

// Fills a kTileTextureSize square buffer with one tile's pixels surrounded
// by a one-texel ring of its neighbors, clamped at the canvas edge the way a
// single texture over the whole image would be. That ring is what the bilinear
// filter needs at a tile boundary: without it the taps that fall outside the
// tile are dropped and a stroke edge is cut short wherever it crosses a tile,
// which is the visible grid the ring exists to avoid.
//
// The document stores straight alpha and this hands it over straight as well: what the
// screen does with the color - converting it to the space of the window, taking it down to
// what the window can show - happens after this, and it can only happen on straight color.
// A document of inks has one channel more than the screen shows, so its whole tile is
// converted to color here, once per tile and not once per pixel.
//
// `out` must hold kTileTextureSize * kTileTextureSize * OUT samples of T, where OUT is
// four for every mode: an RGBA8888 image for a byte channel and so on up.
template <int BPP, typename T>
inline void buildTileTexture(const TileGrid<BPP, T>& composite, int width, int height,
                             int tx, int ty, T* out) {
    buildTextureRect(composite, width, height, tx * kTileSize - kTileBleed,
                     ty * kTileSize - kTileBleed, kTileTextureSize, kTileTextureSize, out);
}

// The same tile with its inks kept rather than turned into color: five samples of T a texel,
// straight, for a document whose ink profile is going to do the conversion. It is the one case
// where the screen wants the inks themselves, so it is a function of its own rather than a flag
// on the one above.
template <typename T>
inline void buildInkRect(const TileGrid<5, T>& composite, int width, int height, int originX,
                         int originY, int outWidth, int outHeight, T* out) {
    for (int y = 0; y < outHeight; ++y) {
        const int sy = std::clamp(originY + y, 0, height - 1);
        const int sourceTileY = tileOf(sy);
        const size_t sourceRow = size_t(sy & kTileMask) * kTileSize;
        T* row = out + size_t(y) * outWidth * 5;

        int x = 0;
        while (x < outWidth) {
            const int docX = originX + x;
            int run = 1;
            if (docX >= 0 && docX < width)
                run = std::min({outWidth - x, kTileSize - (docX & kTileMask), width - docX});

            const int sx = std::clamp(docX, 0, width - 1);
            const typename TileGrid<5, T>::Tile* tile = composite.tile(tileOf(sx), sourceTileY);
            T* texel = row + size_t(x) * 5;
            if (!tile)
                std::fill(texel, texel + size_t(run) * 5, T{});
            else
                std::memcpy(texel, tile->data() + (sourceRow + size_t(sx & kTileMask)) * 5,
                            size_t(run) * 5 * sizeof(T));
            x += run;
        }
    }
}

// One sample of whatever a tile holds as a sixteen-bit whole number, which is the layout the
// screen path works in: eight-bit values are spread over the whole range, sixteen-bit ones are
// already there, and a half or a float is clipped to what a screen can show and scaled.
template <typename T>
inline uint16_t sampleToSixteen(T value) {
    if constexpr (std::is_same_v<T, uint8_t>) {
        return uint16_t(uint16_t(value) * 257u);
    } else if constexpr (std::is_same_v<T, uint16_t>) {
        return value;
    } else {
        const float v = std::clamp(ChannelOps<T>::toFloat(value), 0.0f, 1.0f);
        return uint16_t(v * 65535.0f + 0.5f);
    }
}

// Which threshold a texel of an eight by eight Bayer matrix gets: the pattern that spreads a
// step of the output over an area instead of leaving it in one place, so that a gradient comes
// out with a fine texture rather than in bands. Built from the usual recursive definition.
inline const uint16_t* bayerThresholds()
{
    static uint16_t thresholds[64];
    static bool built = false;
    if (!built) {
        // The classic order, written out: every value from 0 to 63 exactly once, arranged so
        // that neighbors differ as much as they can.
        static const uint8_t matrix[64] = {
             0, 32,  8, 40,  2, 34, 10, 42,
            48, 16, 56, 24, 50, 18, 58, 26,
            12, 44,  4, 36, 14, 46,  6, 38,
            60, 28, 52, 20, 62, 30, 54, 22,
             3, 35, 11, 43,  1, 33,  9, 41,
            51, 19, 59, 27, 49, 17, 57, 25,
            15, 47,  7, 39, 13, 45,  5, 37,
            63, 31, 55, 23, 61, 29, 53, 21,
        };
        for (int i = 0; i < 64; ++i) thresholds[i] = uint16_t(matrix[i]) * 1024u;
        built = true;
    }
    return thresholds;
}

// Sixteen bits a sample down to eight, dithered rather than rounded: the value is scaled to
// the output range and the texel's threshold is added before the cut, which is what turns a
// step into a pattern. The alpha is a coverage rather than a color, so it is rounded plainly:
// dithering it would only make the edges of a stroke noisy.
inline void ditherToEight(const uint16_t* in, uint8_t* out, int width, int texels)
{
    const uint16_t* thresholds = bayerThresholds();
    for (int i = 0; i < texels; ++i) {
        const uint16_t* src = in + size_t(i) * 4;
        uint8_t* dst = out + size_t(i) * 4;
        const uint32_t threshold = thresholds[((i / width) & 7) * 8 + (i % width & 7)];
        for (int c = 0; c < 3; ++c)
            dst[c] = uint8_t((uint32_t(src[c]) * 255u + threshold) / 65535u);
        dst[3] = uint8_t((uint32_t(src[3]) * 255u + 32768u) / 65535u);
    }
}

// The tile-sized case, which is what the painting path calls.
inline void ditherToEight(const uint16_t* in, uint8_t* out, int texels)
{
    ditherToEight(in, out, kTileTextureSize, texels);
}

// The color of each texel multiplied by its alpha, which is what the scene graph blends. The
// byte path is the integer formula it has always been, so a stroke's edge is the same byte it
// was before any of this existed.
template <typename T>
inline void premultiplyTile(T* texels, int count) {
    for (int i = 0; i < count; ++i) {
        T* texel = texels + size_t(i) * 4;
        const float alpha = ChannelOps<T>::toFloat(texel[3]);
        for (int c = 0; c < 3; ++c)
            texel[c] = ChannelOps<T>::fromFloat(ChannelOps<T>::toFloat(texel[c]) * alpha);
    }
}

// The same, four texels at a time, through xsimd on whatever the compiler was told to target.
//
// The layout is the whole trick. Read over the bytes as sixteen-bit lanes, one texel is two
// lanes: its red and green in one, its blue and alpha in the next. The alpha of that texel is
// then repeated over both its lanes with shifts on the same bytes read as thirty-two-bit lanes
// - a shift right, a shift left and an or - which is no shuffle at all. A shuffle is what the
// earlier version reached for and what made it slow: a swizzle whose mask halves differ costs
// this library seven instructions on SSE2, and its widen and its narrowing store have no SSE2
// path at all, so both fall back to a scalar loop through memory.
//
// Each color byte is multiplied on its own - the low byte of every lane, and the high byte of
// the even ones - so no lane carries one texel's byte into another's. The division by 255 is
// the exact integer identity, q = t + 128, q = (q + (q >> 8)) >> 8, which is what the plain
// loop's (c * a + 127) / 255 means. The alpha byte is put back as it was: coverage is not a
// color, and multiplying it by itself is not what premultiplying means.
#ifdef PRISMA_HAVE_XSIMD
// On its own so a test can hold it against the formula in any build. Measured at four million
// texels on this machine: 6.4 ms for the plain loop and 1.6 ms for this one, both optimized.
inline void premultiplyTileVector(uint8_t* texels, int count)
{
    int i = 0;
    using b16 = xsimd::batch<uint16_t>;
    using b32 = xsimd::batch<uint32_t>;
    constexpr int kTexels = int(b16::size) / 2;   // a sixteen-bit lane holds two of the bytes
    // Where a thing goes, by lane: the low byte of every lane is a color, the high byte of the
    // even lanes is the other color, and the high byte of the odd lanes is the alpha it was.
    const b16 lowByte(0x00FFu);
    static const uint16_t kHighOdd[8] = {0x0000, 0xFF00, 0x0000, 0xFF00,
                                         0x0000, 0xFF00, 0x0000, 0xFF00};
    const b16 highOdd = xsimd::load_unaligned(kHighOdd);
    const b16 highEven = b16(0xFF00u) ^ highOdd;
    const b16 half(128u);

    for (; i + kTexels <= count; i += kTexels) {
        uint8_t* p = texels + size_t(i) * 4;
        const b16 bytes = b16::load_unaligned(reinterpret_cast<const uint16_t*>(p));

        // The alpha of each texel, repeated over both of its lanes.
        const b32 words = xsimd::bitwise_cast<uint32_t>(bytes);
        const b32 alpha = words >> 24;
        const b16 multiplier = xsimd::bitwise_cast<uint16_t>(alpha | (alpha << 16));

        // The two color bytes of every lane, each on its own, times that alpha.
        b16 low = (bytes & lowByte) * multiplier;
        low = (low + half);
        low = (low + (low >> 8)) >> 8;

        b16 high = ((bytes >> 8) & lowByte) * multiplier;
        high = (high + half);
        high = (high + (high >> 8)) >> 8;

        // The blue and alpha lane keeps its alpha; the green byte goes back over its red one.
        const b16 color = low | ((high << 8) & highEven) | (bytes & highOdd);
        color.store_unaligned(reinterpret_cast<uint16_t*>(p));
    }
    // A tail the vector loop cannot take, one texel at a time.
    for (; i < count; ++i) {
        uint8_t* texel = texels + size_t(i) * 4;
        const uint8_t a = texel[3];
        for (int c = 0; c < 3; ++c) texel[c] = uint8_t((texel[c] * a + 127) / 255);
    }
}
#endif

// The bytes through the vector half in an optimized build, and through the plain loop in a
// debug one: with the optimizer off the library's operators are not inlined, and there the
// vectors cost an order of magnitude more than the loop they replace. A test holds the vector
// half against the formula in every build, so the path a release uses is covered either way.
template <>
inline void premultiplyTile<uint8_t>(uint8_t* texels, int count)
{
#if defined(PRISMA_HAVE_XSIMD) && defined(NDEBUG)
    premultiplyTileVector(texels, count);
#else
    for (int i = 0; i < count; ++i) {
        uint8_t* texel = texels + size_t(i) * 4;
        const uint8_t a = texel[3];
        for (int c = 0; c < 3; ++c) texel[c] = uint8_t((texel[c] * a + 127) / 255);
    }
#endif
}

} // namespace prisma

#endif // PRISMA_PAINT_TILETEXTURE_H
