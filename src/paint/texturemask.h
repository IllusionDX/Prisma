#ifndef PRISMA_PAINT_TEXTUREMASK_H
#define PRISMA_PAINT_TEXTUREMASK_H

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace prisma {

// A brush texture: the pattern that modulates a stroke, one byte per texel. Unlike a tip,
// which is stamped inside one dab, a texture is read from the position the pixel is at, so
// the pattern stays put while the dabs walk over it - which is what makes a brush look
// grainy, chalky or paper-like instead of like a row of identical stamps.
//
// The paint core has no idea what a PNG is: the application decodes the material and hands
// the levels over.
struct TextureMask {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> level;   // width * height, row-major, 0..255

    bool valid() const {
        return width > 0 && height > 0 && level.size() == size_t(width) * size_t(height);
    }

    // The pattern at an image pixel: `scale` image pixels per texel and `angle` turns of a
    // circle. The lookup is the original's - the pattern turns with the brush about the
    // canvas origin, u = (x cos + y sin)/scale and v = (y cos - x sin)/scale - and reads a
    // bilinear blend when the pattern is enlarged, a plain texel when it is shrunk.
    float at(float x, float y, float scale, float angle) const {
        if (!valid()) return 0.0f;
        if (scale <= 0.0f) scale = 1.0f;
        float px = x, py = y;
        if (angle != 0.0f) {
            const float turn = angle * 6.28318530717958647692f;
            const float c = std::cos(turn), s = std::sin(turn);
            px = x * c + y * s;
            py = y * c - x * s;
        }
        const float u = wrap(px / scale, width);
        const float v = wrap(py / scale, height);
        if (scale <= 1.0f)
            return float(level[size_t(int(v)) * size_t(width) + size_t(int(u))]) / 255.0f;
        const int x0 = int(u), y0 = int(v);
        const int x1 = (x0 + 1) % width, y1 = (y0 + 1) % height;
        const float fx = u - float(x0), fy = v - float(y0);
        const auto texel = [this](int tx, int ty) {
            return float(level[size_t(ty) * size_t(width) + size_t(tx)]) / 255.0f;
        };
        const float top = texel(x0, y0) * (1.0f - fx) + texel(x1, y0) * fx;
        const float bottom = texel(x0, y1) * (1.0f - fx) + texel(x1, y1) * fx;
        return top * (1.0f - fy) + bottom * fy;
    }

    // The pattern's mean level, 0..1: the pivot an emphasized density reads the pattern
    // about.
    float mean() const {
        if (!valid()) return 0.0f;
        double sum = 0.0;
        for (uint8_t value : level) sum += value;
        return float(sum / double(level.size()) / 255.0);
    }

private:
    static float wrap(float v, int n) {
        float r = v - float(int(v / float(n))) * float(n);
        if (r < 0.0f) r += float(n);
        return r;
    }
};

// How the pattern is blended with the coverage. The values are the order the file numbers
// them in, 0 to 9, and the arithmetic of each is the original's (Q15; the coverage and the
// pattern are both 0..0x8000, `strength` is the dab's flow, `depth` the texture density in
// Q10, `average` the pattern's mean as the pivot of an emphasized density).
enum class TextureBlendMode {
    Normal = 0,
    Multiply = 1,
    Subtract = 2,
    Compare = 3,
    Outline = 4,
    Overlay = 5,
    ColorDodge = 6,
    ColorBurn = 7,
    HardMix = 8,
    Height = 9,
};

// How a dab reads the pattern: the mask, the scale of it and its turn. Bundled because it
// travels together from the brush to the stamp loop.
struct DabTexture {
    const TextureMask *mask = nullptr;
    float scale = 1.0f;     // image pixels per texel
    float angle = 0.0f;     // turns of the canvas
    float depth = 1.0f;     // how much of the pattern the coverage takes (the density)
    float brightness = 0.0f; // -1..+1
    float contrast = 0.0f;   // -1..+1
    bool emphasizeDensity = false;
    TextureBlendMode mode = TextureBlendMode::Multiply;
    bool applyPerPlot = false;
    // The dab's own flow: the strength the modes that weigh the pattern by it read.
    float strength = 1.0f;
    // The pattern's mean, 0..1: the pivot an emphasized density scales about.
    float average = 0.0f;
    // The texture's levels were flipped for an inverted pattern: brightness leans the other
    // way, because the internal pattern value is the darkness of the texel.
    bool inverted = false;
    // Brightness and contrast fold into a three-point remap over the pattern (Q15, its
    // slope in Q15), built once per dab from the brush.
    bool remapOn = false;
    int remapX1 = 0, remapX2 = 32768, remapY1 = 0, remapY2 = 32768, remapSlope = 32768;

    bool active() const { return mask != nullptr && mask->valid() && depth > 0.0f; }

    bool usesExtendedParams() const {
        return brightness != 0.0f || contrast != 0.0f || emphasizeDensity || applyPerPlot ||
               mode != TextureBlendMode::Multiply;
    }

    // The three-point remap brightness and contrast fold into the pattern. The curve goes
    // from its lower knee (x1, y1) to its upper knee (x2, y2) with `slope` in Q15; the
    // original shifts the pivot by half the brightness and tilts the ends by half the
    // contrast, then clips the ends back into the unit range.
    void buildRemap() {
        remapOn = false;
        if (std::abs(brightness) <= 1e-8f && std::abs(contrast) <= 1e-8f) return;
        remapOn = true;
        const double b = double(brightness) * (inverted ? 1.0 : -1.0);
        const double c = double(contrast);
        const double halfB = b * 0.5, halfC = c * 0.5;
        double x1 = 0.0, x2 = 1.0, y1 = 0.0, y2 = 1.0;
        if (c < 0.0) {
            y1 = std::abs(c) * 0.5 - halfB;
            x2 = (halfC + 1.0) - halfB;
            x1 = 0.0;
            y2 = 1.0;
        } else {
            x1 = halfC + halfB;
            y2 = 1.0;
            x2 = (1.0 - halfC) + halfB;
            y1 = 0.0;
        }
        double slope = 1.0;
        if (x1 < x2) slope = (y2 - y1) / (x2 - x1);
        if (c < 0.0) {
            if (slope > 1e-8) {
                if (y1 < 0.0) {
                    x1 = -y1 / slope;
                    y1 = 0.0;
                }
                if (y2 > 1.0) {
                    x2 = 1.0 - (1.0 - y2) / slope;
                    y2 = 1.0;
                }
            }
        } else {
            if (x1 < 0.0) {
                y1 = y1 - slope * x1;
                x1 = 0.0;
            }
            if (x2 > 1.0) {
                y2 = (1.0 - x1) * slope + y1;
                x2 = 1.0;
            }
        }
        const auto q15 = [](double v) {
            const double clamped = std::clamp(v, 0.0, 1.0);
            return int(clamped * 32768.0 + 0.5);
        };
        remapX1 = q15(x1);
        remapX2 = q15(x2);
        remapY1 = q15(y1);
        remapY2 = q15(y2);
        remapSlope = int(slope * 32768.0 + (slope >= 0.0 ? 0.5 : -0.5));
    }

    // The Multiply fast path: the coverage times one minus the pattern's density. Only
    // right for the plain Multiply case, which is the one `usesExtendedParams` lets through.
    float scaleCoverage(float x, float y) const {
        if (!active()) return 1.0f;
        const float pat = mask->at(x, y, scale, angle);
        const float amount = 1.0f - depth * pat;
        return amount < 0.0f ? 0.0f : (amount > 1.0f ? 1.0f : amount);
    }

    // The pattern the dab reads at a pixel, in Q15, with the brightness/contrast remap and
    // the density scaling the original applies before the mode's arithmetic.
    int patternQ15(float x, float y, float dabX, float dabY, int densityQ) const {
        const float sx = applyPerPlot ? (x - dabX) : x;
        const float sy = applyPerPlot ? (y - dabY) : y;
        float pat = mask->at(sx, sy, scale, angle);
        pat = pat < 0.0f ? 0.0f : (pat > 1.0f ? 1.0f : pat);
        int f = int(pat * 32768.0f + 0.5f);
        if (remapOn) {
            if (f < remapX1)
                f = remapY1;
            else if (f < remapX2)
                f = std::min(remapY2, ((f - remapX1) * remapSlope >> 15) + remapY1);
            else
                f = remapY2;
        }
        const int m = int(mode);
        if (m != 9) {
            const int avg = int(std::clamp(average, 0.0f, 1.0f) * 32768.0f + 0.5f);
            if (emphasizeDensity)
                f = std::clamp(((f - avg) * densityQ >> 10) + avg, 0, 32768);
            else
                f = (f * densityQ) >> 10;
        }
        return f;
    }

    float modulate(float cov, float x, float y, float dabX = 0.0f, float dabY = 0.0f) const {
        if (!active() || cov <= 0.0f) return cov;
        const int m = int(mode);
        // The pattern reads in Q15; the density is Q10, ten times over when it is
        // emphasized or when the mode is Height, whose formula takes the coverage straight.
        const int densityQ =
            int(double(depth) * ((emphasizeDensity || m == 9) ? 10.0 : 1.0) * 1024.0 + 0.5);
        const int f = patternQ15(x, y, dabX, dabY, densityQ);
        if (m > 9) return std::clamp(cov, 0.0f, 1.0f);
        const int a = int(std::clamp(cov, 0.0f, 1.0f) * 32768.0f + 0.5f);
        const int s = int(std::clamp(strength, 0.0f, 1.0f) * 32768.0f + 0.5f);
        const int avg = int(std::clamp(average, 0.0f, 1.0f) * 32768.0f + 0.5f);
        long long r = a;
        switch (mode) {
        case TextureBlendMode::Normal: {
            const int c = emphasizeDensity ? avg : 0x4000;
            r = (long long(a) * (0x8000 + c - f)) >> 15;
            break;
        }
        case TextureBlendMode::Multiply:
            r = (long long(a) * (0x8000 - f)) >> 15;
            break;
        case TextureBlendMode::Subtract: {
            const int c = emphasizeDensity ? ((long long(f) * s) >> 15) : 0;
            r = a - c;
            break;
        }
        case TextureBlendMode::Compare: {
            int c = 0x8000 - f;
            if (emphasizeDensity) c = int((long long(c) * s) >> 15);
            r = std::min(a, c);
            break;
        }
        case TextureBlendMode::Outline:
            if (emphasizeDensity)
                r = (((long long(a) - 0x4000) * densityQ) >> 10) + 0x4000 - ((long long(f) * s) >> 15);
            else
                r = ((long long(a) * (densityQ + 0x400)) >> 10) - f;
            break;
        case TextureBlendMode::Overlay: {
            const int inv = 0x8000 - f;
            if (a < 0x4000)
                r = (2LL * a * inv + 0x4000) >> 15;
            else
                r = 2LL * (a - ((long long(a) * inv + 0x4000) >> 15) + inv) - 0x8000;
            break;
        }
        case TextureBlendMode::ColorDodge:
            if (a > f)
                r = 0x8000;
            else if (f <= 0)
                r = 0;
            else
                r = (long long(a) << 15) / f;
            break;
        case TextureBlendMode::ColorBurn:
            if (0x8000 - f + a < 0x8000)
                r = 0;
            else if (f == 0x8000 || a >= 0x8000)
                r = 0x8000;
            else
                r = 0x8000 - (long long(0x8000 - a) * 0x8000) / (0x8000 - f);
            break;
        case TextureBlendMode::HardMix:
            r = 2LL * a - f;
            break;
        case TextureBlendMode::Height:
            r = std::min<long long>(
                s, ((long long(a) * densityQ) >> 10) - (((long long(0x8000 - f) * s) >> 15)));
            break;
        }
        r = std::clamp<long long>(r, 0, 0x8000);
        return float(r) / 32768.0f;
    }
};

} // namespace prisma

#endif // PRISMA_PAINT_TEXTUREMASK_H
