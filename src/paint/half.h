#ifndef PRISMA_PAINT_HALF_H
#define PRISMA_PAINT_HALF_H

#include <cmath>
#include <cstdint>
#include <cstring>

namespace prisma {

// A 16-bit float, which is what a 16F document stores: same range as a half in
// libjxl or Qt, written here because the paint core has no Qt in it. The
// compositing works in float and only the storage is 16 bits, so the whole of what
// this needs to be is the two conversions.
struct Half {
    uint16_t bits = 0;

    friend bool operator==(Half a, Half b) { return a.bits == b.bits; }
    friend bool operator!=(Half a, Half b) { return a.bits != b.bits; }
};

// Qt's own 16-bit float is stored the same way, which is what lets a tile be handed
// to a texture without a conversion in between.
static_assert(sizeof(Half) == 2, "a half has to stay two bytes");

inline float halfToFloat(uint16_t h)
{
    const uint32_t sign = uint32_t(h & 0x8000u) << 16;
    const uint32_t exponent = (h >> 10) & 0x1Fu;
    const uint32_t mantissa = h & 0x3FFu;
    uint32_t bits = 0;

    if (exponent == 0) {
        if (mantissa == 0) {
            bits = sign;                                   // signed zero
        } else {
            // A subnormal half: shift the leading one up to where the implicit one
            // would be, and count the shifts to fix the exponent.
            uint32_t m = mantissa;
            int shift = 0;
            while ((m & 0x400u) == 0) {
                m <<= 1;
                ++shift;
            }
            bits = sign | (uint32_t(113 - shift) << 23) | ((m & 0x3FFu) << 13);
        }
    } else if (exponent == 0x1Fu) {
        bits = sign | 0x7F800000u | (mantissa << 13);       // infinity or a nan
    } else {
        bits = sign | ((exponent - 15u + 127u) << 23) | (mantissa << 13);
    }

    float out = 0.0f;
    std::memcpy(&out, &bits, sizeof(out));
    return out;
}

// The largest value a half holds. Anything past it has no representation, and an
// infinity in the storage would poison every blend that touched it, so that is
// where a conversion saturates.
constexpr float kHalfMax = 65504.0f;

inline uint16_t floatToHalf(float value)
{
    if (std::isnan(value)) return 0x7E00u;                  // a quiet nan
    if (!std::isfinite(value)) return value > 0.0f ? 0x7C00u : 0xFC00u;
    if (value > kHalfMax) return 0x7BFFu;                   // the largest finite half
    if (value < -kHalfMax) return 0xFBFFu;

    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));

    const uint32_t sign = (bits >> 16) & 0x8000u;
    const int exponent = int((bits >> 23) & 0xFFu) - 127 + 15;
    const uint32_t mantissa = bits & 0x7FFFFFu;

    // Rounding to nearest, with the carry adding into the exponent when the mantissa
    // fills up: that is why the fields are added together rather than or-ed.
    if (exponent <= 0) {
        if (exponent < -10) return uint16_t(sign);          // too small to be a half
        const uint32_t m = (mantissa | 0x800000u) >> uint32_t(1 - exponent);
        return uint16_t(sign + ((m + 0x0FFFu + ((m >> 13) & 1u)) >> 13));
    }
    if (exponent >= 0x1F) return uint16_t(sign | 0x7C00u);

    return uint16_t(sign + (uint32_t(exponent) << 10) +
                    ((mantissa + 0x0FFFu + ((mantissa >> 13) & 1u)) >> 13));
}

} // namespace prisma

#endif // PRISMA_PAINT_HALF_H
