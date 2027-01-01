#ifndef PRISMA_PAINT_PIXELOPS_H
#define PRISMA_PAINT_PIXELOPS_H

#include "paint/blend.h"
#include "paint/half.h"
#include "paint/tilegrid.h"

#include <algorithm>
#include <cstdint>
#include <type_traits>

namespace prisma {

// How one channel of a depth converts to and from the 0..1 float the compositor
// works in, and what its full scale is. This is all a depth needs besides its
// storage: the compositing, the blend modes and the tools are the same
// arithmetic at every depth, so a new one is a specialisation here and a
// TileGrid to go with it, not a second copy of the engine.
template <typename T> struct ChannelOps;

template <> struct ChannelOps<uint8_t> {
    static constexpr double kMax = 255.0;
    static float toFloat(uint8_t v) { return v / 255.0f; }
    static uint8_t fromFloat(float v) { return (uint8_t)std::clamp(v * 255.0f, 0.0f, 255.0f); }
    // From a channel the interface handed over, exactly: going through the float
    // and back rounds, and a byte off is a pixel off.
    static uint8_t fromInterface(uint8_t v) { return v; }
    // And the way back: the channel as the interface's 8 bits, which is exact for
    // a byte and a quantisation for anything deeper.
    static uint8_t toInterface(uint8_t v) { return v; }
    // The channel in its own units, which is the scale a fill's tolerance is measured
    // in: a byte is 0..255, a 16-bit integer 0..65535, a float its own value.
    static double toUnits(uint8_t v) { return double(v); }
};

template <> struct ChannelOps<uint16_t> {
    static constexpr double kMax = 65535.0;
    static float toFloat(uint16_t v) { return v / 65535.0f; }
    static uint16_t fromFloat(float v) {
        return (uint16_t)std::clamp(v * 65535.0f, 0.0f, 65535.0f);
    }
    static uint16_t fromInterface(uint8_t v) { return (uint16_t)(v * 257); }
    static uint8_t toInterface(uint16_t v) { return (uint8_t)(v / 257); }
    static double toUnits(uint16_t v) { return double(v); }
};

template <> struct ChannelOps<float> {
    static constexpr double kMax = 1.0;
    static float toFloat(float v) { return v; }
    // A float has no ceiling to saturate at: what passes 1.0 is kept, and it is
    // the screen that clips it, not the storage.
    static float fromFloat(float v) { return v; }
    static float fromInterface(uint8_t v) { return v / 255.0f; }
    static uint8_t toInterface(float v) { return (uint8_t)std::clamp(v * 255.0f, 0.0f, 255.0f); }
    static double toUnits(float v) { return double(v); }
};

template <> struct ChannelOps<Half> {
    static constexpr double kMax = 1.0;
    static float toFloat(Half v) { return halfToFloat(v.bits); }
    // A half saturates at the largest value it can hold, which is far above 1.0: the
    // point of it is to keep the highlights a byte cannot, and an infinity in the
    // storage would poison every blend that touched it.
    static Half fromFloat(float v) { return Half{floatToHalf(v)}; }
    static Half fromInterface(uint8_t v) { return Half{floatToHalf(v / 255.0f)}; }
    static uint8_t toInterface(Half v) {
        return (uint8_t)std::clamp(halfToFloat(v.bits) * 255.0f, 0.0f, 255.0f);
    }
    static double toUnits(Half v) { return double(halfToFloat(v.bits)); }
};

// A tolerance the interface gives in its own 8-bit units, as the same distance
// in the channels this depth stores.
template <typename T>
inline double toleranceInChannels(int tolerance8) {
    return double(tolerance8) * ChannelOps<T>::kMax / 255.0;
}

// One pixel's straight color and its alpha, both in 0..1. `color` holds the
// channels without the alpha: three for RGB, four inks for CMYK.
template <int BPP, typename T>
inline void loadPixel(const T* p, float color[BPP - 1], float& alpha) {
    if (!p) {
        for (int i = 0; i < BPP - 1; ++i) color[i] = 0.0f;
        alpha = 0.0f;
        return;
    }
    for (int i = 0; i < BPP - 1; ++i) color[i] = ChannelOps<T>::toFloat(p[i]);
    alpha = ChannelOps<T>::toFloat(p[BPP - 1]);
}

// The same the other way, which is where a depth saturates and quantises.
template <int BPP, typename T>
inline void storePixel(T* p, const float color[BPP - 1], float alpha) {
    for (int i = 0; i < BPP - 1; ++i) p[i] = ChannelOps<T>::fromFloat(color[i]);
    p[BPP - 1] = ChannelOps<T>::fromFloat(alpha);
}

// The inks of a pixel as the color the screen shows, which is the separation's own
// inverse: r = (1-C)(1-K). One conversion per tile on the way to the texture, and one
// per pixel wherever the interface has to name a color.
inline void cmykToRgb(const float ink[4], float rgb[3]) {
    const float k = 1.0f - ink[3];
    rgb[0] = (1.0f - ink[0]) * k;
    rgb[1] = (1.0f - ink[1]) * k;
    rgb[2] = (1.0f - ink[2]) * k;
}

// And the other way, for a color the interface hands over: the black is what the
// three of them have in common, and the rest is what is left over.
inline void rgbToCmyk(const float rgb[3], float ink[4]) {
    const float k = 1.0f - std::max({rgb[0], rgb[1], rgb[2]});
    const float room = 1.0f - k;
    if (room <= 0.0f) {                       // black has no color in it
        ink[0] = ink[1] = ink[2] = 0.0f;
        ink[3] = 1.0f;
        return;
    }
    ink[0] = (1.0f - rgb[0] - k) / room;
    ink[1] = (1.0f - rgb[1] - k) / room;
    ink[2] = (1.0f - rgb[2] - k) / room;
    ink[3] = k;
}

// The color a tool paints, in the pixel's own channels; the color's own alpha
// comes back apart, 0..1. The interface hands the color over in 8 bits sRGB and
// this is the one place a depth converts it, which is what keeps the compositing
// and the blend modes free of any notion of a depth.
//
// A CMYK document takes it through the separation that the screen conversion undoes -
// r = (1-C)(1-K) - so that what is painted is the color that was picked. Unless the caller
// already has the inks, which is what a document with an ink profile does: there the inks come
// from the profile, and what is painted prints as the color that was picked.
template <int BPP, typename T>
inline float unpackColor(uint32_t argb, T ink[BPP - 1], const float *inkOverride = nullptr) {
    const float alpha = ((argb >> 24) & 0xFF) / 255.0f;
    if constexpr (BPP == 4) {
        ink[0] = ChannelOps<T>::fromInterface((uint8_t)(argb & 0xFF));
        ink[1] = ChannelOps<T>::fromInterface((uint8_t)((argb >> 8) & 0xFF));
        ink[2] = ChannelOps<T>::fromInterface((uint8_t)((argb >> 16) & 0xFF));
    } else if (inkOverride) {
        for (int i = 0; i < 4; ++i) ink[i] = ChannelOps<T>::fromFloat(inkOverride[i]);
    } else {
        const float rgb[3] = {((argb >> 0) & 0xFF) / 255.0f, ((argb >> 8) & 0xFF) / 255.0f,
                              ((argb >> 16) & 0xFF) / 255.0f};
        float ink4[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        rgbToCmyk(rgb, ink4);
        for (int i = 0; i < 4; ++i) ink[i] = ChannelOps<T>::fromFloat(ink4[i]);
    }
    return alpha;
}

// Straight-alpha source-over of one pixel with a color already in its channels;
// `alphaScale` is what the color lays down, which is where a stroke's coverage
// goes. The 8-bit case is the integer routine the strokes have always used, so a
// stroke lands on exactly the bytes it always did.
template <int BPP, typename T>
inline void srcOverSample(T* p, const T ink[BPP - 1], float alphaScale) {
    if constexpr (std::is_same_v<T, uint8_t> && BPP == 4) {
        srcOverPixel(p, ink[0], ink[1], ink[2], alphaScale);
        return;
    }
    if (alphaScale <= 0.0f) return;
    if (alphaScale >= 1.0f) {
        for (int i = 0; i < BPP - 1; ++i) p[i] = ink[i];
        p[BPP - 1] = ChannelOps<T>::fromFloat(1.0f);
        return;
    }
    const float da = ChannelOps<T>::toFloat(p[BPP - 1]);
    const float oa = alphaScale + da * (1.0f - alphaScale);
    const float w = da * (1.0f - alphaScale);
    if (oa > 0.0f)
        for (int i = 0; i < BPP - 1; ++i)
            p[i] = ChannelOps<T>::fromFloat((ChannelOps<T>::toFloat(ink[i]) * alphaScale +
                                             ChannelOps<T>::toFloat(p[i]) * w) / oa);
    p[BPP - 1] = ChannelOps<T>::fromFloat(oa);
}

// Blends the ink with the pixel as it stands and then composites the result through
// the coverage: blend first, then alpha, which is the order the source composer uses
// and the only order that makes a mode mean anything mid-stroke. Only the colour
// channels go through the mode; alpha stays a question of coverage.
//
// A document of inks blends each channel by its light, the same way the layer
// compositor does, so that a Multiply darkens in inks as it does in colour.
template <int BPP, typename T>
inline void blendSample(T* p, const T ink[BPP - 1], float alphaScale, BlendMode mode) {
    if (mode == BlendMode::Normal || alphaScale <= 0.0f) {
        srcOverSample<BPP>(p, ink, alphaScale);
        return;
    }
    float s[BPP - 1], b[BPP - 1], mixed[BPP - 1];
    for (int i = 0; i < BPP - 1; ++i) s[i] = ChannelOps<T>::toFloat(ink[i]);
    float backdropAlpha = 0.0f;
    loadPixel<BPP, T>(p, b, backdropAlpha);
    if constexpr (BPP == 4) {
        if (blendIsAlphaComposite(mode)) {
            float acc[3] = {b[0] * backdropAlpha, b[1] * backdropAlpha, b[2] * backdropAlpha};
            float outA = backdropAlpha;
            compositeAlphaDependentBlend(mode, acc, outA, s, alphaScale, false);
            if (outA <= 0.0f) {
                p[0] = ChannelOps<T>::fromFloat(0.0f);
                p[1] = ChannelOps<T>::fromFloat(0.0f);
                p[2] = ChannelOps<T>::fromFloat(0.0f);
                p[3] = ChannelOps<T>::fromFloat(0.0f);
            } else {
                p[0] = ChannelOps<T>::fromFloat(acc[0] / outA);
                p[1] = ChannelOps<T>::fromFloat(acc[1] / outA);
                p[2] = ChannelOps<T>::fromFloat(acc[2] / outA);
                p[3] = ChannelOps<T>::fromFloat(outA);
            }
            return;
        }
        blendPixel(mode, b, s, mixed);
    } else {
        float bRGB[3], sRGB[3], mRGB[3];
        cmykToRgb(b, bRGB);
        cmykToRgb(s, sRGB);
        blendPixel(mode, bRGB, sRGB, mRGB);
        rgbToCmyk(mRGB, mixed);
    }
    T blended[BPP - 1];
    for (int i = 0; i < BPP - 1; ++i) blended[i] = ChannelOps<T>::fromFloat(mixed[i]);
    srcOverSample<BPP>(p, blended, alphaScale);
}

// Takes alpha away through a coverage: what the eraser does. The 8-bit branch is
// the expression the eraser has always used, kept as it was.
template <int BPP, typename T>
inline void erasePixel(T* p, float coverage) {
    if constexpr (std::is_same_v<T, uint8_t>) {
        // Rounded, for the same reason the painter's alpha is: a light eraser has to
        // take a level away on average, not lose every pass below one level.
        p[BPP - 1] = (uint8_t)std::lround(
            std::clamp(p[BPP - 1] * (1.0f - coverage), 0.0f, 255.0f));
    } else {
        p[BPP - 1] = ChannelOps<T>::fromFloat(
            ChannelOps<T>::toFloat(p[BPP - 1]) * (1.0f - coverage));
    }
}

} // namespace prisma

#endif // PRISMA_PAINT_PIXELOPS_H
