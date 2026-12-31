#ifndef PRISMA_PAINT_TEXTUREMASK_H
#define PRISMA_PAINT_TEXTUREMASK_H

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace prisma {

// A brush texture: the pattern that modulates a stroke, one byte per texel. Unlike a tip,
// which is stamped inside one dab, a texture is read from the canvas position, so the
// pattern stays put while the dabs walk over it - which is what makes a brush look grainy,
// chalky or paper-like instead of like a row of identical stamps.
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

    // The pattern at an image pixel, tiled, at `scale` image pixels per texel and turned by
    // `angle` turns. Sampled bilinearly, so a scale other than one does not turn the pattern
    // into blocks. `depth` is how much of the pattern the brush uses: zero leaves the
    // coverage alone, one takes it whole.
    float at(float x, float y, float scale, float angle, float depth) const {
        if (!valid() || depth <= 0.0f) return 1.0f;
        if (scale <= 0.0f) scale = 1.0f;
        // Turned about the canvas origin, so the pattern turns with the brush and does not
        // slide along the stroke.
        float px = x, py = y;
        if (angle != 0.0f) {
            const float turn = angle * 6.28318530717958647692f;
            const float c = std::cos(turn), s = std::sin(turn);
            px = x * c - y * s;
            py = x * s + y * c;
        }
        const float u = wrap(px / scale, width);
        const float v = wrap(py / scale, height);
        const int x0 = int(u), y0 = int(v);
        const int x1 = (x0 + 1) % width, y1 = (y0 + 1) % height;
        const float fx = u - float(x0), fy = v - float(y0);
        const auto texel = [this](int tx, int ty) {
            return float(level[size_t(ty) * size_t(width) + size_t(tx)]) / 255.0f;
        };
        const float top = texel(x0, y0) * (1.0f - fx) + texel(x1, y0) * fx;
        const float bottom = texel(x0, y1) * (1.0f - fx) + texel(x1, y1) * fx;
        const float pattern = top * (1.0f - fy) + bottom * fy;
        // The depth is how far the pattern may take the coverage down, never up: a texture
        // darkens the deposit, it does not add one.
        const float amount = 1.0f - depth * (1.0f - pattern);
        return amount < 0.0f ? 0.0f : (amount > 1.0f ? 1.0f : amount);
    }

private:
    static float wrap(float v, int n) {
        float r = v - float(int(v / float(n))) * float(n);
        if (r < 0.0f) r += float(n);
        return r;
    }
};

enum class TextureBlendMode {
    Normal = 0,
    Multiply = 1,
    Subtract = 2,
    CompareDensity = 3,
    Height = 4,
};

// How a dab reads the pattern: the mask, the scale of it and its turn. Bundled because it
// travels together from the brush to the stamp loop.
struct DabTexture {
    const TextureMask *mask = nullptr;
    float scale = 1.0f;     // image pixels per texel
    float angle = 0.0f;     // turns of the canvas
    float depth = 1.0f;     // how much of the pattern the coverage takes
    float brightness = 0.0f; // -1..+1
    float contrast = 0.0f;   // -1..+1
    bool emphasizeDensity = false;
    TextureBlendMode mode = TextureBlendMode::Multiply;
    bool applyPerPlot = false;

    bool active() const { return mask != nullptr && mask->valid() && depth > 0.0f; }

    bool usesExtendedParams() const {
        return brightness != 0.0f || contrast != 0.0f || emphasizeDensity || applyPerPlot ||
               mode != TextureBlendMode::Multiply;
    }

    float samplePattern(float x, float y, float dabX = 0.0f, float dabY = 0.0f) const {
        if (!active()) return 1.0f;
        const float sx = applyPerPlot ? (x - dabX) : x;
        const float sy = applyPerPlot ? (y - dabY) : y;
        // Raw pattern in [0, 1] via at(..., depth = 1.0f)
        float pat = mask->at(sx, sy, scale, angle, 1.0f);
        if (brightness != 0.0f)
            pat += brightness * 0.5f;
        if (contrast != 0.0f) {
            const float factor = contrast >= 0.0f ? (1.0f + contrast * 3.0f)
                                                  : (1.0f / (1.0f - contrast * 2.0f));
            pat = (pat - 0.5f) * factor + 0.5f;
        }
        pat = pat < 0.0f ? 0.0f : (pat > 1.0f ? 1.0f : pat);
        if (emphasizeDensity) {
            // Smoothstep S-curve emphasizes paper valleys and peaks.
            pat = pat * pat * (3.0f - 2.0f * pat);
        }
        return pat;
    }

    float modulate(float cov, float x, float y, float dabX = 0.0f, float dabY = 0.0f) const {
        if (!active() || cov <= 0.0f) return cov;
        if (!usesExtendedParams()) {
            return cov * mask->at(x, y, scale, angle, depth);
        }
        const float pat = samplePattern(x, y, dabX, dabY);
        const float invPat = 1.0f - pat;
        float out = cov;
        switch (mode) {
        case TextureBlendMode::Normal:
            out = cov * (1.0f - depth) + (cov * pat) * depth;
            break;
        case TextureBlendMode::Multiply:
            out = cov * (1.0f - depth * invPat);
            break;
        case TextureBlendMode::Subtract:
            out = cov - depth * invPat;
            break;
        case TextureBlendMode::CompareDensity:
            out = cov > (invPat * depth) ? cov : 0.0f;
            break;
        case TextureBlendMode::Height: {
            const float denom = 1.0f - depth * 0.5f;
            out = (cov - invPat * depth) / (denom > 0.05f ? denom : 0.05f);
            break;
        }
        }
        return out < 0.0f ? 0.0f : (out > 1.0f ? 1.0f : out);
    }
};

} // namespace prisma

#endif // PRISMA_PAINT_TEXTUREMASK_H
