#include "paint/document.h"

#include "paint/blend.h"
#include "paint/pixelops.h"
#include "paint/raster/vulkancompositor.h"
#include "paint/raster/vulkandevice.h"
#include "paint/strokemask.h"
#include "paint/threadpool.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <type_traits>
#include <variant>

#if defined(__SSE2__) || (defined(_MSC_VER) && (defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)))
#include <emmintrin.h>
#define PRISMA_DOC_HAVE_SSE2 1
#else
#define PRISMA_DOC_HAVE_SSE2 0
#endif

namespace prisma {

namespace {

// One tile as the layer has it now, for a record to hold: its pixels, or the fact
// that the layer does not have it at all. Taken before the edit writes, because
// having it beforehand is the whole point.
TileState captureTile(PixelBuffer& pixels, uint64_t key) {
    TileState state;
    state.key = key;
    std::visit(
        [&](auto& grid) {
            using Grid = std::decay_t<decltype(grid)>;
            if (typename Grid::Tile* tile = grid.tile(keyTileX(key), keyTileY(key))) {
                state.present = true;
                state.pixels =
                    TypedTile<Grid::kChannels, typename Grid::Channel>{*tile};
            }
        },
        pixels.data());
    return state;
}

// The commit's one depth-dependent step: the interface's 8-bit color goes into
// the layer's own channels. The coverage stays 8 bits at every depth, because it
// says how much of a pixel the stroke covers rather than what color it is.
template <typename MaskT>
void applyCoverageToBuffer(PixelBuffer& pixels, const TileGrid<1, MaskT>& coverage, uint32_t color,
                           bool erase, const float* inks, BlendMode blend, bool alphaLock = false) {
    if (!alphaLock) {
        std::visit(
            [&](auto& grid) {
                using Grid = std::decay_t<decltype(grid)>;
                applyCoverage<Grid::kChannels, typename Grid::Channel, MaskT>(
                    grid, coverage, color, erase, inks, blend);
            },
            pixels.data());
        return;
    }
    if (erase) return; // Lock Transparent Pixels prevents erasing alpha

    std::visit(
        [&](auto& grid) {
            using Grid = std::decay_t<decltype(grid)>;
            using T = typename Grid::Channel;
            constexpr int BPP = Grid::kChannels;
            constexpr int C = BPP - 1;
            T ink[C] = {};
            const float colorAlpha = unpackColor<BPP>(color, ink, inks);
            if (colorAlpha <= 0.0f) return;
            float sCol[C] = {};
            for (int c = 0; c < C; ++c) sCol[c] = ChannelOps<T>::toFloat(ink[c]);

            for (const auto& entry : coverage.tiles()) {
                const int tx = keyTileX(entry.first);
                const int ty = keyTileY(entry.first);
                auto* dstTile = grid.tile(tx, ty);
                if (!dstTile) continue;
                const MaskT* cov = entry.second.data();
                T* dst = dstTile->data();
                for (int i = 0; i < kTileSize * kTileSize; ++i) {
                    float cVal = 0.0f;
                    if constexpr (std::is_same_v<MaskT, float>)
                        cVal = cov[i];
                    else
                        cVal = static_cast<float>(cov[i]) / 255.0f;
                    if (cVal <= 0.0f) continue;
                    T* dp = dst + static_cast<size_t>(i) * BPP;
                    const float da = ChannelOps<T>::toFloat(dp[C]);
                    if (da <= 1e-6f) continue; // locked transparent pixel
                    const float sa = cVal * colorAlpha;
                    float dCol[C] = {};
                    for (int c = 0; c < C; ++c) dCol[c] = ChannelOps<T>::toFloat(dp[c]);
                    if constexpr (C == 3) {
                        if (blendIsAlphaComposite(blend)) {
                            float acc[3] = {dCol[0] * da, dCol[1] * da, dCol[2] * da};
                            float outA = da;
                            compositeAlphaDependentBlend(blend, acc, outA, sCol, sa, true);
                            for (int c = 0; c < C; ++c)
                                dp[c] = ChannelOps<T>::fromFloat(
                                    outA > 0.0f ? std::clamp(acc[c] / outA, 0.0f, 1.0f) : 0.0f);
                            continue;
                        }
                    }
                    float mixed[C];
                    if (blend == BlendMode::Normal) {
                        for (int c = 0; c < C; ++c) mixed[c] = sCol[c];
                    } else if constexpr (C == 3) {
                        blendPixel(blend, dCol, sCol, mixed);
                    } else {
                        for (int c = 0; c < C; ++c)
                            mixed[c] = 1.0f - blendSeparable(blend, 1.0f - dCol[c], 1.0f - sCol[c]);
                    }
                    const float inv = 1.0f - sa;
                    for (int c = 0; c < C; ++c)
                        dp[c] = ChannelOps<T>::fromFloat(std::clamp(mixed[c] * sa + dCol[c] * inv, 0.0f, 1.0f));
                }
            }
        },
        pixels.data());
}

// ---- Non-destructive Correction Layer math (RGB 0..1) ----
inline void rgbToHsl(float r, float g, float b, float& h, float& s, float& l) {
    const float mx = std::max({r, g, b});
    const float mn = std::min({r, g, b});
    l = 0.5f * (mx + mn);
    const float d = mx - mn;
    if (d <= 1e-6f) {
        h = 0.0f; s = 0.0f;
        return;
    }
    s = l > 0.5f ? (d / (2.0f - mx - mn)) : (d / (mx + mn));
    if (mx == r) h = (g - b) / d + (g < b ? 6.0f : 0.0f);
    else if (mx == g) h = (b - r) / d + 2.0f;
    else h = (r - g) / d + 4.0f;
    h /= 6.0f;
}

inline float hue2rgb(float p, float q, float t) {
    if (t < 0.0f) t += 1.0f;
    if (t > 1.0f) t -= 1.0f;
    if (t < 1.0f / 6.0f) return p + (q - p) * 6.0f * t;
    if (t < 0.5f) return q;
    if (t < 2.0f / 3.0f) return p + (q - p) * (2.0f / 3.0f - t) * 6.0f;
    return p;
}

inline void hslToRgb(float h, float s, float l, float& r, float& g, float& b) {
    if (s <= 1e-6f) {
        r = g = b = l;
        return;
    }
    const float q = l < 0.5f ? l * (1.0f + s) : (l + s - l * s);
    const float p = 2.0f * l - q;
    r = hue2rgb(p, q, h + 1.0f / 3.0f);
    g = hue2rgb(p, q, h);
    b = hue2rgb(p, q, h - 1.0f / 3.0f);
}

inline void applyCorrectionRgb(const CorrectionParams& p, float rgb[3]) {
    switch (p.kind) {
    case CorrectionKind::HueSaturation: {
        float h = 0.0f, s = 0.0f, l = 0.0f;
        rgbToHsl(rgb[0], rgb[1], rgb[2], h, s, l);
        h += p.p0 / 360.0f;
        h -= std::floor(h);
        const float satDelta = p.p1 / 100.0f;
        s = satDelta >= 0.0f ? (s + (1.0f - s) * satDelta) : (s * (1.0f + satDelta));
        s = std::clamp(s, 0.0f, 1.0f);
        const float lumDelta = p.p2 / 100.0f;
        l = lumDelta >= 0.0f ? (l + (1.0f - l) * lumDelta) : (l * (1.0f + lumDelta));
        l = std::clamp(l, 0.0f, 1.0f);
        hslToRgb(h, s, l, rgb[0], rgb[1], rgb[2]);
        return;
    }
    case CorrectionKind::BrightnessContrast: {
        const float bOff = p.p0 / 200.0f; // -0.5 .. +0.5
        const float c = p.p1 / 100.0f;    // -1 .. +1
        const float factor = (1.0f + c) / std::max(0.05f, 1.0f - c * 0.5f);
        for (int i = 0; i < 3; ++i) {
            float v = (rgb[i] + bOff - 0.5f) * factor + 0.5f;
            rgb[i] = std::clamp(v, 0.0f, 1.0f);
        }
        return;
    }
    case CorrectionKind::Levels: {
        const float inBlack = std::clamp(p.p0, 0.0f, 0.99f);
        const float gamma = std::clamp(p.p1, 0.1f, 5.0f);
        const float inWhite = std::clamp(p.p2, inBlack + 0.005f, 1.0f);
        const float outBlack = std::clamp(p.p3, 0.0f, 1.0f);
        const float outWhite = std::clamp(p.p4, 0.0f, 1.0f);
        const float invRange = 1.0f / (inWhite - inBlack);
        const float invGamma = 1.0f / gamma;
        for (int i = 0; i < 3; ++i) {
            float v = std::clamp((rgb[i] - inBlack) * invRange, 0.0f, 1.0f);
            v = std::pow(v, invGamma);
            rgb[i] = std::clamp(outBlack + v * (outWhite - outBlack), 0.0f, 1.0f);
        }
        return;
    }
    case CorrectionKind::Invert: {
        rgb[0] = 1.0f - rgb[0];
        rgb[1] = 1.0f - rgb[1];
        rgb[2] = 1.0f - rgb[2];
        return;
    }
    case CorrectionKind::None:
        return;
    }
}

// Fast exact (v + 128 + ((v + 128) >> 8)) >> 8 matching (v + 127) / 255 for all v in [0, 65025].
inline uint32_t fastDiv255(uint32_t v) noexcept {
    const uint32_t t = v + 128u;
    return (t + (t >> 8)) >> 8;
}

// Fast exact floor(v / 255) matching ChannelOps<uint8_t>::fromFloat truncation for all v in [0, 65025].
inline uint32_t fastFloorDiv255(uint32_t v) noexcept {
    return (v + (v >> 8) + 1u) >> 8;
}

inline void premultiplyRowRgba8(const uint8_t* src, uint8_t* dst, int count) noexcept {
    int x = 0;
#if PRISMA_DOC_HAVE_SSE2
    const __m128i zero = _mm_setzero_si128();
    const __m128i c128 = _mm_set1_epi16(128);
    const __m128i alphaMask = _mm_setr_epi16(0, 0, 0, 255, 0, 0, 0, 255);
    for (; x + 4 <= count; x += 4) {
        const __m128i px = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + x * 4));
        // Fast check: all 4 pixels opaque (a == 255) or all zero.
        const __m128i hiBytes = _mm_srli_epi32(px, 24);
        const __m128i isOpaque = _mm_cmpeq_epi32(hiBytes, _mm_set1_epi32(255));
        if (_mm_movemask_epi8(isOpaque) == 0xFFFF) {
            _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + x * 4), px);
            continue;
        }
        const __m128i isZero = _mm_cmpeq_epi32(hiBytes, zero);
        if (_mm_movemask_epi8(isZero) == 0xFFFF) {
            _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + x * 4), zero);
            continue;
        }
        // Lo 2 pixels: [r0 g0 b0 a0 | r1 g1 b1 a1]
        __m128i lo = _mm_unpacklo_epi8(px, zero);
        __m128i alo = _mm_shufflelo_epi16(lo, _MM_SHUFFLE(3, 3, 3, 3));
        alo = _mm_shufflehi_epi16(alo, _MM_SHUFFLE(3, 3, 3, 3));
        // Replace alpha lane multiplier with 255 so alpha stays unchanged (a * 255 / 255 == a).
        alo = _mm_or_si128(_mm_andnot_si128(alphaMask, alo), alphaMask);
        __m128i mlo = _mm_add_epi16(_mm_mullo_epi16(lo, alo), c128);
        mlo = _mm_srli_epi16(_mm_add_epi16(mlo, _mm_srli_epi16(mlo, 8)), 8);

        // Hi 2 pixels: [r2 g2 b2 a2 | r3 g3 b3 a3]
        __m128i hi = _mm_unpackhi_epi8(px, zero);
        __m128i ahi = _mm_shufflelo_epi16(hi, _MM_SHUFFLE(3, 3, 3, 3));
        ahi = _mm_shufflehi_epi16(ahi, _MM_SHUFFLE(3, 3, 3, 3));
        ahi = _mm_or_si128(_mm_andnot_si128(alphaMask, ahi), alphaMask);
        __m128i mhi = _mm_add_epi16(_mm_mullo_epi16(hi, ahi), c128);
        mhi = _mm_srli_epi16(_mm_add_epi16(mhi, _mm_srli_epi16(mhi, 8)), 8);

        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + x * 4), _mm_packus_epi16(mlo, mhi));
    }
#endif
    for (; x < count; ++x) {
        const uint8_t* s = src + x * 4;
        uint8_t* d = dst + x * 4;
        const uint32_t a = s[3];
        if (a == 255u) {
            d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = 255u;
        } else if (a == 0u) {
            d[0] = 0u; d[1] = 0u; d[2] = 0u; d[3] = 0u;
        } else {
            d[0] = static_cast<uint8_t>(fastDiv255(static_cast<uint32_t>(s[0]) * a));
            d[1] = static_cast<uint8_t>(fastDiv255(static_cast<uint32_t>(s[1]) * a));
            d[2] = static_cast<uint8_t>(fastDiv255(static_cast<uint32_t>(s[2]) * a));
            d[3] = static_cast<uint8_t>(a);
        }
    }
}

inline bool isTileAllZeroFast(const uint8_t* data, size_t bytes) noexcept {
    size_t i = 0;
#if PRISMA_DOC_HAVE_SSE2
    __m128i acc = _mm_setzero_si128();
    for (; i + 64 <= bytes; i += 64) {
        __m128i v0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(data + i + 0));
        __m128i v1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(data + i + 16));
        __m128i v2 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(data + i + 32));
        __m128i v3 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(data + i + 48));
        acc = _mm_or_si128(acc, _mm_or_si128(_mm_or_si128(v0, v1), _mm_or_si128(v2, v3)));
    }
    if (_mm_movemask_epi8(_mm_cmpeq_epi8(acc, _mm_setzero_si128())) != 0xFFFF) return false;
#endif
    for (; i < bytes; ++i) {
        if (data[i] != 0u) return false;
    }
    return true;
}

// SIMD-accelerated straight-alpha Normal-blend compositing of `src` (with layer opacity `ok` 0..255)
// over `dst` for one row of `colCount` pixels, matching ChannelOps<uint8_t>::fromFloat truncation.
inline void compositeRgba8NormalRow(uint8_t* dst, const uint8_t* src, int colCount, uint32_t ok) noexcept {
    int pxi = 0;
#if PRISMA_DOC_HAVE_SSE2
    const __m128i zero = _mm_setzero_si128();
    const __m128i c1 = _mm_set1_epi16(1);
    const __m128i c255 = _mm_set1_epi16(255);
    const __m128i vOk = _mm_set1_epi16(static_cast<short>(ok));
    const __m128i alphaKeep = _mm_setr_epi16(0, 0, 0, 255, 0, 0, 0, 255);

    for (; pxi + 4 <= colCount; pxi += 4) {
        const __m128i sPx = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + pxi * 4));
        const __m128i sAlpha32 = _mm_srli_epi32(sPx, 24);
        // Fast skip: all 4 source pixels completely transparent.
        if (_mm_movemask_epi8(_mm_cmpeq_epi32(sAlpha32, zero)) == 0xFFFF) continue;

        // Fast overwrite: full layer opacity and all 4 source pixels opaque.
        if (ok == 255u && _mm_movemask_epi8(_mm_cmpeq_epi32(sAlpha32, _mm_set1_epi32(255))) == 0xFFFF) {
            _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + pxi * 4), sPx);
            continue;
        }

        const __m128i dPx = _mm_loadu_si128(reinterpret_cast<const __m128i*>(dst + pxi * 4));
        const __m128i dAlpha32 = _mm_srli_epi32(dPx, 24);
        // Fast SIMD path: all 4 destination pixels are opaque (da == 255, e.g. over Paper!).
        if (_mm_movemask_epi8(_mm_cmpeq_epi32(dAlpha32, _mm_set1_epi32(255))) == 0xFFFF) {
            auto blend2 = [&](__m128i s16, __m128i d16) -> __m128i {
                __m128i sa = _mm_shufflelo_epi16(s16, _MM_SHUFFLE(3, 3, 3, 3));
                sa = _mm_shufflehi_epi16(sa, _MM_SHUFFLE(3, 3, 3, 3));
                if (ok != 255u) {
                    __m128i p = _mm_mullo_epi16(sa, vOk);
                    sa = _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(p, _mm_srli_epi16(p, 8)), c1), 8);
                }
                __m128i inv = _mm_sub_epi16(c255, sa);
                __m128i prod = _mm_add_epi16(_mm_mullo_epi16(s16, sa), _mm_mullo_epi16(d16, inv));
                __m128i res = _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(prod, _mm_srli_epi16(prod, 8)), c1), 8);
                return _mm_or_si128(_mm_andnot_si128(alphaKeep, res), alphaKeep);
            };
            const __m128i lo = blend2(_mm_unpacklo_epi8(sPx, zero), _mm_unpacklo_epi8(dPx, zero));
            const __m128i hi = blend2(_mm_unpackhi_epi8(sPx, zero), _mm_unpackhi_epi8(dPx, zero));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + pxi * 4), _mm_packus_epi16(lo, hi));
            continue;
        }

        // Mixed transparent destination: fall back per-pixel for these 4 pixels.
        for (int j = 0; j < 4; ++j) {
            const size_t off = static_cast<size_t>(pxi + j) * 4u;
            const uint32_t rawA = src[off + 3];
            if (rawA == 0u) continue;
            const uint32_t sa = (ok == 255u) ? rawA : fastFloorDiv255(rawA * ok);
            if (sa == 0u) continue;
            uint8_t* d = dst + off;
            if (sa == 255u) {
                d[0] = src[off + 0]; d[1] = src[off + 1]; d[2] = src[off + 2]; d[3] = 255u;
                continue;
            }
            const uint32_t da = d[3];
            if (da == 255u) {
                const uint32_t inv = 255u - sa;
                d[0] = static_cast<uint8_t>(fastFloorDiv255(src[off + 0] * sa + d[0] * inv));
                d[1] = static_cast<uint8_t>(fastFloorDiv255(src[off + 1] * sa + d[1] * inv));
                d[2] = static_cast<uint8_t>(fastFloorDiv255(src[off + 2] * sa + d[2] * inv));
            } else if (da == 0u) {
                d[0] = src[off + 0]; d[1] = src[off + 1]; d[2] = src[off + 2]; d[3] = static_cast<uint8_t>(sa);
            } else {
                const uint32_t inv = 255u - sa;
                const uint32_t da_inv = fastFloorDiv255(da * inv);
                const uint32_t out_a = sa + da_inv;
                if (out_a > 0u) {
                    d[0] = static_cast<uint8_t>((src[off + 0] * sa + d[0] * da_inv) / out_a);
                    d[1] = static_cast<uint8_t>((src[off + 1] * sa + d[1] * da_inv) / out_a);
                    d[2] = static_cast<uint8_t>((src[off + 2] * sa + d[2] * da_inv) / out_a);
                    d[3] = static_cast<uint8_t>(std::min(255u, out_a));
                }
            }
        }
    }
#endif
    for (; pxi < colCount; ++pxi) {
        const size_t off = static_cast<size_t>(pxi) * 4u;
        const uint32_t rawA = src[off + 3];
        if (rawA == 0u) continue;
        const uint32_t sa = (ok == 255u) ? rawA : fastFloorDiv255(rawA * ok);
        if (sa == 0u) continue;
        uint8_t* d = dst + off;
        if (sa == 255u) {
            d[0] = src[off + 0]; d[1] = src[off + 1]; d[2] = src[off + 2]; d[3] = 255u;
            continue;
        }
        const uint32_t da = d[3];
        if (da == 255u) {
            const uint32_t inv = 255u - sa;
            d[0] = static_cast<uint8_t>(fastFloorDiv255(src[off + 0] * sa + d[0] * inv));
            d[1] = static_cast<uint8_t>(fastFloorDiv255(src[off + 1] * sa + d[1] * inv));
            d[2] = static_cast<uint8_t>(fastFloorDiv255(src[off + 2] * sa + d[2] * inv));
        } else if (da == 0u) {
            d[0] = src[off + 0]; d[1] = src[off + 1]; d[2] = src[off + 2]; d[3] = static_cast<uint8_t>(sa);
        } else {
            const uint32_t inv = 255u - sa;
            const uint32_t da_inv = fastFloorDiv255(da * inv);
            const uint32_t out_a = sa + da_inv;
            if (out_a > 0u) {
                d[0] = static_cast<uint8_t>((src[off + 0] * sa + d[0] * da_inv) / out_a);
                d[1] = static_cast<uint8_t>((src[off + 1] * sa + d[1] * da_inv) / out_a);
                d[2] = static_cast<uint8_t>((src[off + 2] * sa + d[2] * da_inv) / out_a);
                d[3] = static_cast<uint8_t>(std::min(255u, out_a));
            }
        }
    }
}

} // namespace

Document::Document() = default;
Document::~Document() = default;
Document::Document(Document&&) noexcept = default;
Document& Document::operator=(Document&&) noexcept = default;

// Puts one layer's pixel into an accumulator: C color channels premultiplied, and an
// alpha. C is three for RGB and four for the inks. The separable modes work a channel
// at a time, which is what lets one piece of code serve both; the tonality ones are
// about hue and luminance, have no definition in inks, and the panel does not offer
// them for a CMYK layer, so they are not reached here.
//
// `clip` is what a clipped layer asks for: the source is confined to the backdrop's
// alpha, which is left alone, rather than adding coverage of its own. That is what
// keeps the base's color from bleeding into a clipped layer where the base is only
// partly opaque, and what keeps a clipped set from making the canvas more opaque than
// the layer it stands on.
template <int C>
inline void compositeLayer(float acc[C], float& a, const float s[C], float sa, BlendMode mode,
                           bool clip) {
    if (sa <= 0.0f) return;
    const float inv = 1.0f - sa;

    if (mode == BlendMode::Normal && !clip) {
        // The common case, kept as the plain source-over it has always been.
        for (int i = 0; i < C; ++i) acc[i] = s[i] * sa + acc[i] * inv;
        a = sa + a * inv;
        return;
    }

    // Every other case mixes the source with the backdrop first, which means the
    // backdrop has to be taken apart. The formula is the compositing spec's
    // (section 6; blend.h names the document): the result is the source where
    // the backdrop is missing, the blend where both are, and the backdrop where
    // the source is missing. With no backdrop under it the blend carries no
    // weight and it is plain source-over, which is what a mode at the bottom of
    // the stack should do.
    if constexpr (C == 3) {
        if (blendIsAlphaComposite(mode)) {
            compositeAlphaDependentBlend(mode, acc, a, s, sa, clip);
            return;
        }
    }

    float mixed[C];
    for (int i = 0; i < C; ++i) mixed[i] = s[i];
    if (mode != BlendMode::Normal) {
        float backdrop[C];
        for (int i = 0; i < C; ++i) backdrop[i] = a > 0.0f ? acc[i] / a : s[i];
        if constexpr (C == 3) {
            blendPixel(mode, backdrop, s, mixed);
        } else {
            // Inks have no hue to rotate, so only the channel-by-channel modes mean
            // anything here and the panel offers only those for a document of inks. Each
            // channel is blended by its light - the complement of the ink - so that a
            // Multiply darkens in a document of inks the way it does in one of color,
            // which is what the mode means to whoever chose it.
            for (int i = 0; i < C; ++i)
                mixed[i] = 1.0f - blendSeparable(mode, 1.0f - backdrop[i], 1.0f - s[i]);
        }
    }

    if (clip) {
        // Source-atop: both the source and the blend are confined to the
        // backdrop's alpha, and the backdrop's alpha is what comes out.
        const float w = sa * a;
        const float above = 1.0f - a;
        for (int i = 0; i < C; ++i)
            acc[i] = w * (above * s[i] + a * mixed[i]) + inv * acc[i];
        return;                 // `a` is left alone on purpose
    }

    const float sourceShare = (1.0f - a) * sa;
    const float blendShare = a * sa;
    for (int i = 0; i < C; ++i)
        acc[i] = sourceShare * s[i] + blendShare * mixed[i] + inv * acc[i];
    a = sa + a * inv;
}

void Document::reset(int w, int h, PixelFormat format, double dpi) {
    const bool sizeChanged = (w != width_ || h != height_);
    width_ = w;
    height_ = h;
    // The storage takes every RGB depth; asking for one the paths cannot carry yet
    // leaves an 8-bit document, which is what pixelFormat() goes on to report.
    format_ = bufferSupports(format) ? format : PixelFormat{};
    // A fresh document is in no space until it is told which: the old one is not something a
    // new document can inherit, and guessing here would be guessing about color.
    colorSpace_ = ColorSpace{};
    dpi_ = dpi > 0.0 ? dpi : kDefaultDpi;
    layers_.clear();
    cancelLiquify();
    cancelTransform();
    cancelMagicFill();
    cancelGaussianBlur();
    selectionMask_.clear();
    selectionPreviewMask_.clear();
    hasSelection_ = false;
    hasSelectionPreview_ = false;
    ++selectionRevision_;
    hostCompositeStale_ = false;
    noteAllLayersMutated();
    if (gpuCompositor_) {
        if (sizeChanged) {
            gpuCompositor_->releasePresentSurface();
        } else {
            gpuCompositor_->markPresentSurfaceNeedsFullPopulate();
        }
    }
    composite_ = makeBuffer(format_);
    composite_.resize(w, h);
    Layer bottom;
    bottom.id = ++nextLayerId_;
    bottom.name = "Background";   // starts empty: a clean layer costs nothing
    bottom.pixels = makeBuffer(format_);
    bottom.pixels.resize(w, h);
    layers_.push_back(std::move(bottom));
    active_ = 0;
    previews_.clear();
    clearHistory();
    // A fresh document composites to nothing, so the composite is already
    // correct and there is nothing to recompute. Marking the whole canvas dirty
    // here instead made the first stroke recomposite every tile: 841 ms on a
    // 1600x1200 canvas for a stroke that covered two tiles.
    dirtyPending_.clear();
    dirtyPendingKeys_.clear();
    viewportDirtyPending_.clear();
    viewportDirtyPendingKeys_.clear();
    dirtyTiles_.clear();
}

void Document::setActiveIndex(int i) {
    if (i < 0 || i >= count()) return;
    if (i == active_) return;
    active_ = i;
    // Choosing another layer ends any run a slider had open, so a drag that comes
    // back to this layer later is a step of its own.
    open_ = false;
}

Layer* Document::active() {
    return (active_ >= 0 && active_ < count()) ? &layers_[active_] : nullptr;
}

const Layer* Document::active() const {
    return (active_ >= 0 && active_ < count()) ? &layers_[active_] : nullptr;
}

int Document::findLayerById(uint64_t id) const {
    if (id == 0) return -1;
    for (int i = 0; i < count(); ++i) {
        if (layers_[static_cast<size_t>(i)].id == id) return i;
    }
    return -1;
}

bool Document::isDescendantOf(int index, uint64_t ancestorId) const {
    if (ancestorId == 0 || index < 0 || index >= count()) return false;
    uint64_t pid = layers_[static_cast<size_t>(index)].parentId;
    int guard = count();
    while (pid != 0 && guard-- > 0) {
        if (pid == ancestorId) return true;
        const int pIdx = findLayerById(pid);
        if (pIdx < 0) break;
        pid = layers_[static_cast<size_t>(pIdx)].parentId;
    }
    return false;
}

int Document::subtreeStart(int index) const {
    if (index < 0 || index >= count()) return index;
    const Layer& head = layers_[static_cast<size_t>(index)];
    if (!head.isFolder() || head.id == 0) return index;
    int start = index;
    while (start > 0 && isDescendantOf(start - 1, head.id)) {
        --start;
    }
    return start;
}

int Document::layerDepth(int index) const {
    if (index < 0 || index >= count()) return 0;
    int depth = 0;
    uint64_t pid = layers_[static_cast<size_t>(index)].parentId;
    int guard = count();
    while (pid != 0 && guard-- > 0) {
        ++depth;
        const int pIdx = findLayerById(pid);
        if (pIdx < 0) break;
        pid = layers_[static_cast<size_t>(pIdx)].parentId;
    }
    return depth;
}

bool Document::canClipLayer(int index) const {
    if (index <= 0 || index >= count()) return false;
    const uint64_t pid = layers_[static_cast<size_t>(index)].parentId;
    const int below = subtreeStart(index) - 1;
    if (below < 0) return false;
    return layers_[static_cast<size_t>(below)].parentId == pid;
}

void Document::setLayerExpanded(int index, bool expanded) {
    if (index < 0 || index >= count()) return;
    Layer& l = layers_[static_cast<size_t>(index)];
    if (!l.isFolder()) return;
    l.expanded = expanded;
}

Layer& Document::addLayer(const std::string& name, int at) {
    Layer l;
    l.id = ++nextLayerId_;
    l.name = name.empty() ? ("Layer " + std::to_string(count() + 1)) : name;
    l.pixels = makeBuffer(format_);
    l.pixels.resize(width_, height_);

    int index = 0;
    uint64_t parentId = 0;
    if (at < 0) {
        if (const Layer* act = active()) {
            if (act->isFolder()) {
                // Inserting while a folder is selected puts the new layer at the top inside it.
                index = active_;
                parentId = act->id;
            } else {
                index = active_ + 1;
                parentId = act->parentId;
            }
        } else {
            index = count();
            parentId = 0;
        }
    } else {
        index = std::clamp(at, 0, count());
        if (index < count()) {
            const Layer& above = layers_[static_cast<size_t>(index)];
            parentId = above.isFolder() ? above.id : above.parentId;
        }
    }
    l.parentId = parentId;

    layers_.insert(layers_.begin() + index, std::move(l));
    // A layer created directly under a clipped sibling joins its clip group.
    if (index + 1 < count() &&
        layers_[static_cast<size_t>(index + 1)].parentId == parentId &&
        layers_[static_cast<size_t>(index + 1)].clipped) {
        layers_[static_cast<size_t>(index)].clipped = true;
    }

    LayerEdit edit;
    edit.kind = LayerEdit::Kind::Add;
    edit.index = index;
    edit.count = 1;
    pushStep(std::move(edit));
    active_ = index;
    return layers_[static_cast<size_t>(index)];
}

Layer& Document::addFolder(const std::string& name, int at) {
    int folderNum = 1;
    for (const Layer& existing : layers_) {
        if (existing.isFolder()) ++folderNum;
    }
    Layer f;
    f.id = ++nextLayerId_;
    f.kind = LayerKind::Folder;
    f.expanded = true;
    f.name = name.empty() ? ("Folder " + std::to_string(folderNum)) : name;
    f.pixels = makeBuffer(format_);
    f.pixels.resize(width_, height_);

    int index = 0;
    uint64_t parentId = 0;
    if (at < 0) {
        if (const Layer* act = active()) {
            if (act->isFolder()) {
                index = active_;
                parentId = act->id;
            } else {
                index = active_ + 1;
                parentId = act->parentId;
            }
        } else {
            index = count();
        }
    } else {
        index = std::clamp(at, 0, count());
        if (index < count()) {
            const Layer& above = layers_[static_cast<size_t>(index)];
            parentId = above.isFolder() ? above.id : above.parentId;
        }
    }
    f.parentId = parentId;

    layers_.insert(layers_.begin() + index, std::move(f));
    LayerEdit edit;
    edit.kind = LayerEdit::Kind::Add;
    edit.index = index;
    edit.count = 1;
    pushStep(std::move(edit));
    active_ = index;
    return layers_[static_cast<size_t>(index)];
}

Layer& Document::appendLayer(Layer&& layer) {
    if (layer.id == 0)
        layer.id = ++nextLayerId_;
    else if (layer.id > nextLayerId_)
        nextLayerId_ = layer.id;
    layer.pixels = makeBuffer(format_);
    layer.pixels.resize(width_, height_);
    layers_.push_back(std::move(layer));
    return layers_.back();
}

void Document::removeLayer(int i) {
    if (i < 0 || i >= count()) return;
    const int start = subtreeStart(i);
    const int subCount = i - start + 1;
    if (count() - subCount < 1) return;       // keep at least one layer

    for (int k = start; k <= i; ++k) syncGpuLayerToHost(k);
    markDirtyFrom(start);                     // the pixels that are about to leave

    LayerEdit edit;
    edit.kind = LayerEdit::Kind::Remove;
    edit.index = start;
    edit.count = subCount;
    edit.held = true;
    if (subCount > 1) {
        edit.subtree.reserve(static_cast<size_t>(subCount));
        for (int k = start; k <= i; ++k)
            edit.subtree.push_back(std::move(layers_[static_cast<size_t>(k)]));
        layers_.erase(layers_.begin() + start, layers_.begin() + i + 1);
    } else {
        edit.layer = std::move(layers_[static_cast<size_t>(i)]);
        layers_.erase(layers_.begin() + i);
    }
    active_ = std::clamp(active_ >= start ? active_ - subCount : active_, 0, count() - 1);
    pushStep(std::move(edit));
}

void Document::moveLayer(int from, int to) {
    if (from < 0 || from >= count()) return;
    to = std::clamp(to, 0, count() - 1);
    if (from == to) return;

    const int start = subtreeStart(from);
    const int subCount = from - start + 1;
    if (to >= start && to <= from) return;

    // Infer target parent and insertion slot for flat moveLayer(from, to) callers.
    uint64_t newParentId = layers_[static_cast<size_t>(from)].parentId;
    int insertAt = 0;
    if (to > from) {
        // Moving upward past `to`: land directly above `to` in `to`'s parent.
        newParentId = layers_[static_cast<size_t>(to)].parentId;
        insertAt = to - subCount + 1;
    } else {
        // Moving downward to `to`: land at `to`'s subtree start in `to`'s parent.
        newParentId = layers_[static_cast<size_t>(to)].parentId;
        insertAt = subtreeStart(to);
    }
    moveLayerTo(from, insertAt, newParentId);
}

void Document::moveLayerTo(int from, int toInsertIndex, uint64_t newParentId) {
    if (from < 0 || from >= count()) return;
    const int start = subtreeStart(from);
    const int subCount = from - start + 1;
    const uint64_t movedId = layers_[static_cast<size_t>(from)].id;

    // Validate newParentId: must be 0 or an existing folder that is NOT movedId or a descendant.
    if (newParentId != 0) {
        const int pIdx = findLayerById(newParentId);
        if (pIdx < 0 || !layers_[static_cast<size_t>(pIdx)].isFolder()) return;
        if (newParentId == movedId || isDescendantOf(pIdx, movedId)) return;
    }

    const int remaining = count() - subCount;
    const int clampedTo = std::clamp(toInsertIndex, 0, remaining);
    const uint64_t oldParentId = layers_[static_cast<size_t>(from)].parentId;
    const bool oldClipped = layers_[static_cast<size_t>(from)].clipped;
    if (clampedTo == start && newParentId == oldParentId) return;

    markDirtyFrom(std::min(start, clampedTo));

    std::vector<Layer> moved;
    moved.reserve(static_cast<size_t>(subCount));
    for (int k = start; k <= from; ++k)
        moved.push_back(std::move(layers_[static_cast<size_t>(k)]));
    layers_.erase(layers_.begin() + start, layers_.begin() + from + 1);
    layers_.insert(layers_.begin() + clampedTo,
                   std::make_move_iterator(moved.begin()),
                   std::make_move_iterator(moved.end()));

    const int newHead = clampedTo + subCount - 1;
    layers_[static_cast<size_t>(newHead)].parentId = newParentId;
    if (layers_[static_cast<size_t>(newHead)].clipped && !canClipLayer(newHead)) {
        layers_[static_cast<size_t>(newHead)].clipped = false;
    }

    LayerEdit edit;
    edit.kind = LayerEdit::Kind::Move;
    edit.index = start;
    edit.to = clampedTo;
    edit.count = subCount;
    edit.parentId = oldParentId;
    edit.clipped = oldClipped;
    active_ = newHead;
    pushStep(std::move(edit));
    markDirtyFrom(std::min(start, clampedTo));
}

void Document::setLayerVisible(int i, bool visible) {
    if (i < 0 || i >= count()) return;
    if (layers_[i].visible == visible) return;

    LayerEdit edit;
    edit.kind = LayerEdit::Kind::Visible;
    edit.index = i;
    edit.visible = layers_[i].visible;        // what undoing has to put back
    layers_[i].visible = visible;
    pushStep(std::move(edit));
    markDirtyClipChain(i);
}

void Document::setLayerOpacity(int i, float opacity, bool mergeable) {
    if (i < 0 || i >= count()) return;
    const float clamped = std::clamp(opacity, 0.0f, 1.0f);
    if (layers_[i].opacity == clamped) return;

    LayerEdit edit;
    edit.kind = LayerEdit::Kind::Opacity;
    edit.index = i;
    edit.opacity = layers_[i].opacity;
    layers_[i].opacity = clamped;
    pushStep(std::move(edit), mergeable);
    markDirtyClipChain(i);
}

void Document::setLayerClipped(int i, bool clipped) {
    if (i < 0 || i >= count()) return;
    if (clipped && !canClipLayer(i)) return;
    if (layers_[i].clipped == clipped) return;

    LayerEdit edit;
    edit.kind = LayerEdit::Kind::Clip;
    edit.index = i;
    edit.clipped = layers_[i].clipped;        // what undoing has to put back
    layers_[i].clipped = clipped;
    pushStep(std::move(edit));
    // What this layer shows changes, and with it what the clipped layers above it
    // are masked by.
    markDirtyClipChain(i);
}

void Document::setLayerBlend(int i, BlendMode mode) {
    if (i < 0 || i >= count()) return;
    if (layers_[i].blend == mode) return;

    LayerEdit edit;
    edit.kind = LayerEdit::Kind::Blend;
    edit.index = i;
    edit.blend = layers_[i].blend;            // what undoing has to put back
    layers_[i].blend = mode;
    pushStep(std::move(edit));
    // A mode changes how this layer (or folder subtree) reads over the backdrop.
    markDirtyClipChain(i);
}

void Document::renameLayer(int i, const std::string& name) {
    if (i < 0 || i >= count()) return;
    if (layers_[i].name == name) return;

    LayerEdit edit;
    edit.kind = LayerEdit::Kind::Rename;
    edit.index = i;
    edit.name = layers_[i].name;
    layers_[i].name = name;
    pushStep(std::move(edit));
}

// ---- pixels ----

void Document::applyStroke(int layerIndex, const StrokeMask& mask, uint32_t color, bool erase,
                           const float* inks, BlendMode blend) {
    applyMask(layerIndex, mask.tiles(), color, erase, inks, blend);
}

// One dab of a build-up stroke. The stroke opened its own step at beginStroke, so this
// joins that step instead of recording one: a thousand dabs are still one undo.
void Document::commitLive(int layer, const StrokeMask& mask, uint32_t color, bool erase,
                          const float* inks, BlendMode blend) {
    applyStroke(layer, mask, color, erase, inks, blend);
}

void Document::applyFill(int layerIndex, const TileGrid<1>& coverage, uint32_t color,
                         const float* inks) {
    applyMask(layerIndex, coverage, color, false, inks);
}

void Document::clearLayer(int layerIndex) {
    if (layerIndex < 0 || layerIndex >= count()) return;
    TileGrid<1> coverage;
    coverage.resize(width_, height_);
    const int tilesX = (width_ + kTileSize - 1) / kTileSize;
    const int tilesY = (height_ + kTileSize - 1) / kTileSize;
    for (int ty = 0; ty < tilesY; ++ty) {
        const int rows = std::min(kTileSize, height_ - ty * kTileSize);
        for (int tx = 0; tx < tilesX; ++tx) {
            const int cols = std::min(kTileSize, width_ - tx * kTileSize);
            auto& tile = coverage.ensureTile(tx, ty);
            for (int r = 0; r < rows; ++r) {
                std::memset(tile.data() + static_cast<size_t>(r) * kTileSize, 255,
                            static_cast<size_t>(cols));
            }
        }
    }
    applyMask(layerIndex, coverage, 0u, true);
}

// The commit both pixel tools share. The tiles the coverage can change are captured
// before anything is written, which is the whole of what makes the edit reversible:
// the record holds what they had before, and undoing is that same swap run
// backwards.
//
// With a stroke surface open on this layer the capture joins that stroke's step, and a
// tile already held by it is not taken again: the first touch of a tile is what undo
// has to put back, and taking it twice would put back a half-painted tile.
void Document::applyMask(int layerIndex, const TileGrid<1>& coverage, uint32_t color, bool erase,
                         const float* inks, BlendMode blend) {
    applyMaskImpl(layerIndex, coverage, color, erase, inks, blend);
}

void Document::applyMask(int layerIndex, const TileGrid<1, float>& coverage, uint32_t color,
                         bool erase, const float* inks, BlendMode blend) {
    applyMaskImpl(layerIndex, coverage, color, erase, inks, blend);
}

template <typename MaskT>
void Document::applyMaskImpl(int layerIndex, const TileGrid<1, MaskT>& coverage, uint32_t color,
                             bool erase, const float* inks, BlendMode blend) {
    if (layerIndex < 0 || layerIndex >= count()) return;
    if (isLayerEffectivelyLocked(layerIndex)) return;
    syncGpuLayerToHost(layerIndex);
    Layer& target = layers_[layerIndex];

    TileGrid<1, MaskT> clippedCoverage;
    const TileGrid<1, MaskT>* effectiveCoverage = &coverage;
    if (hasSelection_) {
        clippedCoverage.resize(width_, height_);
        for (const auto& entry : coverage.tiles()) {
            const int tx = keyTileX(entry.first);
            const int ty = keyTileY(entry.first);
            const auto* selTile = selectionMask_.tile(tx, ty);
            if (!selTile) continue;
            const MaskT* src = entry.second.data();
            const uint8_t* sel = selTile->data();
            bool any = false;
            for (int i = 0; i < kTileSize * kTileSize; ++i) {
                if constexpr (std::is_same_v<MaskT, float>) {
                    if (src[i] > 0.0f && sel[i] != 0u) {
                        any = true;
                        break;
                    }
                } else {
                    if (src[i] != 0u && sel[i] != 0u) {
                        any = true;
                        break;
                    }
                }
            }
            if (!any) continue;
            auto& dstTile = clippedCoverage.ensureTile(tx, ty);
            MaskT* dst = dstTile.data();
            for (int i = 0; i < kTileSize * kTileSize; ++i) {
                if constexpr (std::is_same_v<MaskT, float>)
                    dst[i] = src[i] * (float(sel[i]) / 255.0f);
                else
                    dst[i] = static_cast<uint8_t>((uint32_t(src[i]) * sel[i] + 127u) / 255u);
            }
        }
        if (clippedCoverage.tiles().empty()) return;
        effectiveCoverage = &clippedCoverage;
    }

    const bool live = surfaceOpen_ && surfaceLayer_ == layerIndex;

    // Layer Mask painting path: when the user selected the layer's mask thumbnail,
    // brushes/erasers/fills paint grayscale coverage directly onto `target.mask`
    // at the document's native channel depth (8-bit, 16-bit, Half float, or 32-bit float).
    if (target.hasMask && target.editingMask) {
        if (!target.mask.valid() || target.mask.width() != width_ || target.mask.height() != height_) {
            target.mask = makeMaskBuffer(format_);
            target.mask.resize(width_, height_);
        }
        const float cr = static_cast<float>(color & 0xFFu) / 255.0f;
        const float cg = static_cast<float>((color >> 8) & 0xFFu) / 255.0f;
        const float cb = static_cast<float>((color >> 16) & 0xFFu) / 255.0f;
        const float ca = static_cast<float>((color >> 24) & 0xFFu) / 255.0f;
        const float targetVal = erase ? 0.0f : (0.299f * cr + 0.587f * cg + 0.114f * cb);
        const float strength = erase ? 1.0f : ca;

        const bool liveMask = live && surfaceEditingMask_;
        MaskTileEdit localMask;
        localMask.layer = layerIndex;
        MaskTileEdit& maskEdit = liveMask ? surfaceMaskEdit_ : localMask;
        maskEdit.layer = layerIndex;

        std::vector<uint64_t> dirty;
        dirty.reserve(effectiveCoverage->tiles().size());
        std::visit(
            [&](auto& maskGrid) {
                using MaskGrid = std::decay_t<decltype(maskGrid)>;
                using MT = typename MaskGrid::Channel;
                const MT defSample = ChannelOps<MT>::fromFloat(target.maskDefault);

                for (const auto& entry : effectiveCoverage->tiles()) {
                    const uint64_t key = entry.first;
                    const int tx = keyTileX(key);
                    const int ty = keyTileY(key);
                    dirty.push_back(key);

                    const bool existed = maskGrid.tile(tx, ty) != nullptr;
                    if (!liveMask || surfaceCaptured_.insert(key).second) {
                        MaskTileState st;
                        st.key = key;
                        st.present = existed;
                        if (existed) {
                            st.pixels = TypedTile<1, MT>{*maskGrid.tile(tx, ty)};
                        }
                        maskEdit.tiles.push_back(std::move(st));
                    }

                    auto& dstTile = maskGrid.ensureTile(tx, ty);
                    if (!existed) {
                        std::fill(dstTile.begin(), dstTile.end(), defSample);
                    }

                    const MaskT* covData = entry.second.data();
                    MT* dstData = dstTile.data();
                    for (int i = 0; i < kTileSize * kTileSize; ++i) {
                        float cVal = 0.0f;
                        if constexpr (std::is_same_v<MaskT, float>)
                            cVal = covData[i];
                        else
                            cVal = static_cast<float>(covData[i]) / 255.0f;
                        if (cVal <= 0.0f) continue;
                        const float eff = cVal * strength;
                        const float cur = ChannelOps<MT>::toFloat(dstData[i]);
                        const float next = std::clamp(cur * (1.0f - eff) + targetVal * eff, 0.0f, 1.0f);
                        dstData[i] = ChannelOps<MT>::fromFloat(next);
                    }
                }
            },
            target.mask.data());

        noteLayerMaskTilesMutated(target.id, dirty);
        if (gpuCompositor_) gpuCompositor_->invalidateAll();
        for (uint64_t key : dirty) {
            const int tx = keyTileX(key), ty = keyTileY(key);
            markDirty(tx * kTileSize, ty * kTileSize, std::min((tx + 1) * kTileSize, width_),
                      std::min((ty + 1) * kTileSize, height_));
        }
        if (!liveMask) pushStep(std::move(localMask));
        return;
    }

    if (target.kind == LayerKind::Correction) return; // only mask is paintable on correction layers

    TileEdit local;                        // the step this call records on its own
    local.layer = layerIndex;
    TileEdit& edit = live ? surfaceEdit_ : local;
    edit.layer = layerIndex;

    // Two different sets, and conflating them is what leaves half a stroke on screen: `undo`
    // holds the tiles whose *before* pixels were taken, once each, while `dirty` is every
    // tile this call writes - a tile painted for the second time still has to be recomposited
    // or the screen keeps the first dab and nothing after it.
    std::vector<uint64_t> dirty;
    dirty.reserve(effectiveCoverage->tiles().size());
    for (const auto& entry : effectiveCoverage->tiles()) {
        dirty.push_back(entry.first);
        if (live && !surfaceCaptured_.insert(entry.first).second) continue;
        edit.tiles.push_back(captureTile(target.pixels, entry.first));
    }

    applyCoverageToBuffer(target.pixels, *effectiveCoverage, color, erase, inks, blend, target.alphaLock);
    noteLayerTilesMutated(target.id, dirty);

    for (uint64_t key : dirty) {
        const int tx = keyTileX(key), ty = keyTileY(key);
        markDirty(tx * kTileSize, ty * kTileSize, std::min((tx + 1) * kTileSize, width_),
                  std::min((ty + 1) * kTileSize, height_));
    }
    if (!live) pushStep(std::move(local));
}

// An engine's own stroke, opened: from here each applySurface writes through, and
// the first touch of a tile is what the step captures.
void Document::beginSurface(int layerIndex) {
    surfaceOpen_ = true;
    surfaceLayer_ = layerIndex;
    surfaceEditingMask_ = (layerIndex >= 0 && layerIndex < count() &&
                           layers_[static_cast<size_t>(layerIndex)].hasMask &&
                           layers_[static_cast<size_t>(layerIndex)].editingMask);
    surfaceEdit_ = TileEdit{};
    surfaceEdit_.layer = layerIndex;
    surfaceMaskEdit_ = MaskTileEdit{};
    surfaceMaskEdit_.layer = layerIndex;
    surfaceCaptured_.clear();
}

// Restores every tile captured since beginSurface() while keeping the surface open, so a
// stroke can be replayed cleanly into the same undo step.
void Document::revertSurface() {
    if (!surfaceOpen_) return;
    if (surfaceEditingMask_) {
        if (surfaceMaskEdit_.layer >= 0 && surfaceMaskEdit_.layer < count() &&
            !surfaceMaskEdit_.tiles.empty()) {
            Layer& target = layers_[static_cast<size_t>(surfaceMaskEdit_.layer)];
            for (MaskTileState& tile : surfaceMaskEdit_.tiles) {
                swapMaskTile(target.mask, tile);
                const int tx = keyTileX(tile.key), ty = keyTileY(tile.key);
                markDirty(tx * kTileSize, ty * kTileSize,
                          std::min((tx + 1) * kTileSize, width_),
                          std::min((ty + 1) * kTileSize, height_));
            }
        }
        surfaceMaskEdit_.tiles.clear();
        surfaceCaptured_.clear();
        return;
    }
    if (surfaceEdit_.layer >= 0 && surfaceEdit_.layer < count() &&
        !surfaceEdit_.tiles.empty()) {
        Layer& target = layers_[static_cast<size_t>(surfaceEdit_.layer)];
        std::vector<uint64_t> dirty;
        dirty.reserve(surfaceEdit_.tiles.size());
        for (TileState& tile : surfaceEdit_.tiles) {
            swapTile(target.pixels, tile);
            dirty.push_back(tile.key);
            const int tx = keyTileX(tile.key), ty = keyTileY(tile.key);
            markDirty(tx * kTileSize, ty * kTileSize,
                      std::min((tx + 1) * kTileSize, width_),
                      std::min((ty + 1) * kTileSize, height_));
        }
        noteLayerTilesMutated(target.id, dirty);
    }
    surfaceEdit_.tiles.clear();
    surfaceCaptured_.clear();
}

// Closed: the one step the stroke is, or nothing at all when it reached no tile.
void Document::endSurface() {
    if (!surfaceOpen_) return;
    surfaceOpen_ = false;
    surfaceCaptured_.clear();
    if (surfaceEditingMask_) {
        surfaceEditingMask_ = false;
        if (surfaceMaskEdit_.tiles.empty()) return;
        pushStep(std::move(surfaceMaskEdit_));
        surfaceMaskEdit_ = MaskTileEdit{};
        return;
    }
    if (surfaceEdit_.tiles.empty()) return;
    pushStep(std::move(surfaceEdit_));
    surfaceEdit_ = TileEdit{};
}

// A color engine's stroke lands here, tile by tile: each tile is captured before
// it is written and then written at the layer's own depth, so undo and redo are
// the same swap as any other pixel edit. A tile that only partly covers the canvas
// is written clamped, and one that misses it is skipped rather than allocated.
//
// A stroke that has to show as it goes calls this per sample: only the tiles of
// that sample are marked dirty, and only a tile the stroke has not reached before
// is captured, so the cost is the tiles it just painted rather than all of them.
void Document::applySurface(int layerIndex, const std::vector<SurfaceTile>& tiles) {
    if (layerIndex < 0 || layerIndex >= count() || tiles.empty()) return;
    if (isLayerEffectivelyLocked(layerIndex)) return;
    syncGpuLayerToHost(layerIndex);
    Layer& target = layers_[layerIndex];

    TileEdit local;
    local.layer = layerIndex;
    const bool live = surfaceOpen_ && surfaceLayer_ == layerIndex;
    TileEdit& edit = live ? surfaceEdit_ : local;

    std::vector<TileState> written;
    written.reserve(tiles.size());
    std::visit(
        [&](auto& grid) {
            using Grid = std::decay_t<decltype(grid)>;
            if constexpr (Grid::kChannels == 4) {
                using T = typename Grid::Channel;
                for (const SurfaceTile& tile : tiles) {
                    const int tx = keyTileX(tile.key);
                    const int ty = keyTileY(tile.key);
                    const int x0 = tx * kTileSize;
                    const int y0 = ty * kTileSize;
                    if (x0 >= grid.width() || y0 >= grid.height() || x0 + kTileSize <= 0
                        || y0 + kTileSize <= 0)
                        continue;
                    if (!live || surfaceCaptured_.insert(tile.key).second)
                        edit.tiles.push_back(captureTile(target.pixels, tile.key));
                    TileState mark;
                    mark.key = tile.key;
                    written.push_back(std::move(mark));
                    T* dst = grid.ensureTile(tx, ty).data();
                    for (int py = 0; py < kTileSize; ++py) {
                        const int y = y0 + py;
                        if (y >= grid.height()) break;
                        for (int pxi = 0; pxi < kTileSize; ++pxi) {
                            const int x = x0 + pxi;
                            if (x >= grid.width()) break;
                            const size_t src = (size_t(py) * kTileSize + pxi) * 4;
                            T* p = dst + Grid::tileOffset(x, y);
                            for (int c = 0; c < 4; ++c)
                                p[c] = ChannelOps<T>::fromFloat(tile.rgba[src + c] / 65535.0f);
                        }
                    }
                }
            }
        },
        target.pixels.data());
    if (written.empty()) return;
    {
        std::vector<uint64_t> dirtyKeys;
        dirtyKeys.reserve(written.size());
        for (const TileState& ts : written) dirtyKeys.push_back(ts.key);
        noteLayerTilesMutated(target.id, dirtyKeys);
    }
    markDirtyTiles(written);
    if (!live) pushStep(std::move(edit));
}

// ---- history ----

void Document::pushStep(Step step, bool mergeable) {
    // A slider drag is one step, not one per sample: the step already on the stack
    // holds the value the drag started from, so folding into it is what makes
    // Ctrl+Z undo the gesture rather than the last pixel of it.
    if (mergeable && open_ && !undo_.empty()) {
        LayerEdit* top = std::get_if<LayerEdit>(&undo_.back());
        LayerEdit* edit = std::get_if<LayerEdit>(&step);
        if (top && edit && top->kind == edit->kind && top->index == edit->index) {
            redo_.clear();
            return;
        }
    }
    undo_.push_back(std::move(step));
    undoIds_.push_back(++stepSerial_);
    redo_.clear();
    redoIds_.clear();
    open_ = mergeable;
    trimHistory();
}

size_t Document::historyBytes() const {
    size_t total = 0;
    for (const Step& step : undo_) total += heldBytes(step);
    for (const Step& step : redo_) total += heldBytes(step);
    return total;
}

void Document::setHistoryBudget(size_t bytes) {
    historyBudget_ = bytes;
    // A budget that just got smaller takes effect now rather than at the next edit.
    trimHistory();
}

void Document::trimHistory() {
    // The oldest step is the one to give up, and the newest is never given up, so
    // the edit just made is always reversible. Only a step that holds pixels has
    // anything to release, which is what the byte budget is measuring.
    size_t total = historyBytes();
    while (undo_.size() > 1 && total > historyBudget_) {
        total -= heldBytes(undo_.front());
        undo_.erase(undo_.begin());
        undoIds_.erase(undoIds_.begin());
    }
    // What an undone step holds is the pixels the document gave up to undo it, so
    // once the undo side is down to its last step the memory is all in the redo
    // side, and the only thing left to give away is the future. Without this the
    // budget would drop steps that hold nothing and never come back under it.
    if (total > historyBudget_) {
        redo_.clear();
        redoIds_.clear();
    }
}

void Document::clearHistory() {
    undo_.clear();
    redo_.clear();
    undoIds_.clear();
    redoIds_.clear();
    // Nothing recorded and nothing saved: a fresh document has not been changed.
    savedStepId_ = 0;
    open_ = false;
}

void Document::markSaved() {
    savedStepId_ = currentStepId();
}

void Document::undo() {
    if (transform_) { cancelTransform(); return; }
    if (undo_.empty()) return;
    syncAllGpuLayersToHost();
    Step step = std::move(undo_.back());
    undo_.pop_back();
    const size_t id = undoIds_.back();
    undoIds_.pop_back();
    if (CanvasGeometryEdit* geo = std::get_if<CanvasGeometryEdit>(&step)) {
        const bool sizeChanged = (width_ != geo->width || height_ != geo->height);
        std::swap(width_, geo->width);
        std::swap(height_, geo->height);
        std::swap(dpi_, geo->dpi);
        std::swap(layers_, geo->layers);
        std::swap(active_, geo->active);
        if (sizeChanged) {
            composite_ = makeBuffer(format_);
            composite_.resize(width_, height_);
            clearSelection();
            if (gpuCompositor_) gpuCompositor_->releasePresentSurface();
        }
    } else {
        applyEdit(layers_, active_, step);
    }
    noteApplied(step);
    redo_.push_back(std::move(step));
    redoIds_.push_back(id);
}

void Document::redo() {
    if (transform_) cancelTransform();
    if (redo_.empty()) return;
    syncAllGpuLayersToHost();
    Step step = std::move(redo_.back());
    redo_.pop_back();
    const size_t id = redoIds_.back();
    redoIds_.pop_back();
    if (CanvasGeometryEdit* geo = std::get_if<CanvasGeometryEdit>(&step)) {
        const bool sizeChanged = (width_ != geo->width || height_ != geo->height);
        std::swap(width_, geo->width);
        std::swap(height_, geo->height);
        std::swap(dpi_, geo->dpi);
        std::swap(layers_, geo->layers);
        std::swap(active_, geo->active);
        if (sizeChanged) {
            composite_ = makeBuffer(format_);
            composite_.resize(width_, height_);
            clearSelection();
            if (gpuCompositor_) gpuCompositor_->releasePresentSurface();
        }
    } else {
        applyEdit(layers_, active_, step);
    }
    noteApplied(step);
    undo_.push_back(std::move(step));
    undoIds_.push_back(id);
}

void Document::markDirtyTiles(const std::vector<TileState>& tiles) {
    for (const TileState& tile : tiles) {
        const int tx = keyTileX(tile.key), ty = keyTileY(tile.key);
        markDirty(tx * kTileSize, ty * kTileSize,
                  std::min((tx + 1) * kTileSize, width_),
                  std::min((ty + 1) * kTileSize, height_));
    }
}

// Undo and redo run the same swap, so what has to happen afterwards is the same:
// repaint the tiles the edit could have changed, and close any run a slider left
// open, because an undo ends the gesture either way.
void Document::noteApplied(const Step& step) {
    open_ = false;
    if (std::holds_alternative<StackReplaceEdit>(step) ||
        std::holds_alternative<CanvasGeometryEdit>(step)) {
        noteAllLayersMutated();
        markAllDirty();
        return;
    }
    if (const MaskTileEdit* maskEdit = std::get_if<MaskTileEdit>(&step)) {
        std::vector<uint64_t> keys;
        keys.reserve(maskEdit->tiles.size());
        for (const MaskTileState& tile : maskEdit->tiles) {
            keys.push_back(tile.key);
            const int tx = keyTileX(tile.key), ty = keyTileY(tile.key);
            markDirty(tx * kTileSize, ty * kTileSize,
                      std::min((tx + 1) * kTileSize, width_),
                      std::min((ty + 1) * kTileSize, height_));
        }
        if (maskEdit->layer >= 0 && maskEdit->layer < count()) {
            noteLayerMaskTilesMutated(layers_[static_cast<size_t>(maskEdit->layer)].id, keys);
        }
        if (gpuCompositor_) gpuCompositor_->invalidateAll();
        return;
    }
    if (const MultiTileEdit* multi = std::get_if<MultiTileEdit>(&step)) {
        for (const TileEdit& edit : multi->edits) {
            if (edit.layer >= 0 && edit.layer < count()) {
                std::vector<uint64_t> keys;
                keys.reserve(edit.tiles.size());
                for (const TileState& ts : edit.tiles) keys.push_back(ts.key);
                noteLayerTilesMutated(layers_[static_cast<size_t>(edit.layer)].id, keys);
            }
            markDirtyTiles(edit.tiles);
        }
        return;
    }
    if (const TileEdit* edit = std::get_if<TileEdit>(&step)) {
        // The keys do not change when the two swap, so the tiles to rebuild are the
        // ones the record names, whichever side of the swap they ended up on.
        if (edit->layer >= 0 && edit->layer < count()) {
            std::vector<uint64_t> keys;
            keys.reserve(edit->tiles.size());
            for (const TileState& ts : edit->tiles) keys.push_back(ts.key);
            noteLayerTilesMutated(layers_[static_cast<size_t>(edit->layer)].id, keys);
        }
        markDirtyTiles(edit->tiles);
        return;
    }
    const LayerEdit& edit = std::get<LayerEdit>(step);
    switch (edit.kind) {
    case LayerEdit::Kind::None:
    case LayerEdit::Kind::Rename:
    case LayerEdit::Kind::Lock:
    case LayerEdit::Kind::AlphaLock:
        return;                     // a name or lock flag is not pixels

    case LayerEdit::Kind::Correction:
        if (gpuCompositor_) gpuCompositor_->invalidateAll();
        markDirty(0, 0, width_, height_);
        return;

    case LayerEdit::Kind::Visible:
    case LayerEdit::Kind::Opacity:
    case LayerEdit::Kind::Clip:
        // The layer and the clipped layers that stand on it are what can change.
        markDirtyClipChain(edit.index);
        return;

    case LayerEdit::Kind::Blend:
        markDirtyClipChain(edit.index);
        return;

    case LayerEdit::Kind::Add:
    case LayerEdit::Kind::Remove:
        if (edit.held) {
            markDirtyLayer(edit.layer);
            for (const Layer& l : edit.subtree) markDirtyLayer(l);
        }
        markDirtyFrom(edit.index);
        return;

    case LayerEdit::Kind::Move:
        // A move changes which layer stands on which at both ends of it.
        markDirtyFrom(std::min(edit.index, edit.to));
        return;
    }
}

void Document::noteLayerTilesMutated(uint64_t layerId, const std::vector<uint64_t>& keys) {
    if (layerId == 0 || keys.empty()) return;
    if (const int idx = findLayerById(layerId); idx >= 0) {
        ++layers_[static_cast<size_t>(idx)].pixelRevision;
    }
    if (!externalInvalidation_.fullInvalidation) {
        auto& set = externalInvalidation_.dirtyColorTiles[layerId];
        for (uint64_t k : keys) set.insert(k);
    }
    if (gpuCompositor_) gpuCompositor_->invalidateLayerTiles(layerId, keys);
}

void Document::noteLayerMaskTilesMutated(uint64_t layerId, const std::vector<uint64_t>& keys) {
    if (layerId == 0 || keys.empty()) return;
    if (const int idx = findLayerById(layerId); idx >= 0) {
        ++layers_[static_cast<size_t>(idx)].maskRevision;
    }
    if (!externalInvalidation_.fullInvalidation) {
        auto& set = externalInvalidation_.dirtyMaskTiles[layerId];
        for (uint64_t k : keys) set.insert(k);
    }
}

void Document::noteAllLayersMutated() {
    for (Layer& l : layers_) {
        ++l.pixelRevision;
        ++l.maskRevision;
    }
    externalInvalidation_.fullInvalidation = true;
    externalInvalidation_.dirtyColorTiles.clear();
    externalInvalidation_.dirtyMaskTiles.clear();
    if (gpuCompositor_) gpuCompositor_->invalidateAll();
}

void Document::consumeExternalTileInvalidations(ExternalTileInvalidation& out) {
    out = std::move(externalInvalidation_);
    externalInvalidation_ = ExternalTileInvalidation{};
    externalInvalidation_.fullInvalidation = false;
}

void Document::markExternalLayerPixelsDirty(int layerIndex) {
    if (layerIndex < 0 || layerIndex >= count()) return;
    Layer& l = layers_[static_cast<size_t>(layerIndex)];
    ++l.pixelRevision;
    if (!externalInvalidation_.fullInvalidation) {
        auto& set = externalInvalidation_.dirtyColorTiles[l.id];
        std::visit(
            [&](const auto& grid) {
                for (const auto& kv : grid.tiles()) set.insert(kv.first);
            },
            l.pixels.data());
    }
    if (gpuCompositor_) gpuCompositor_->invalidateAll();
}

void Document::markExternalAllDirty() {
    noteAllLayersMutated();
}

void Document::markAllDirty() {
    syncAllGpuLayersToHost();
    noteAllLayersMutated();
    markDirty(0, 0, width_, height_);
}

// The tiles a rectangle covers, rather than the rectangle itself. A long diagonal stroke
// covers most of the canvas as a rectangle and a handful of tiles as tiles, and
// recompositing the rectangle is what a stall on a large canvas is made of. Each tile is
// queued once, which is what the key set is for.
void Document::markDirty(int x0, int y0, int x1, int y1) {
    if (x1 <= x0 || y1 <= y0 || width_ <= 0 || height_ <= 0) return;
    const int tx0 = std::max(0, tileOf(x0));
    const int ty0 = std::max(0, tileOf(y0));
    const int tx1 = std::min(tileOf(width_ - 1) + 1, tileOf(x1 - 1) + 1);
    const int ty1 = std::min(tileOf(height_ - 1) + 1, tileOf(y1 - 1) + 1);
    for (int ty = ty0; ty < ty1; ++ty) {
        for (int tx = tx0; tx < tx1; ++tx) {
            const uint64_t key = tileKey(tx, ty);
            if (dirtyPendingKeys_.insert(key).second)
                dirtyPending_.push_back(TileCoord{tx, ty});
            if (viewportDirtyPendingKeys_.insert(key).second)
                viewportDirtyPending_.push_back(TileCoord{tx, ty});
        }
    }
}

void Document::markDirtyLayer(const Layer& layer) {
    // Dirty the exact tiles the layer occupies rather than their bounding box,
    // so toggling a diagonal or rounded stroke never recomposites empty corners.
    if (width_ <= 0 || height_ <= 0) return;
    if (layer.kind == LayerKind::Correction) {
        markDirty(0, 0, width_, height_);
        return;
    }
    const int maxTx = tileOf(width_ - 1);
    const int maxTy = tileOf(height_ - 1);
    std::visit(
        [&](const auto& grid) {
            for (const auto& entry : grid.tiles()) {
                const int tx = keyTileX(entry.first);
                const int ty = keyTileY(entry.first);
                if (tx < 0 || ty < 0 || tx > maxTx || ty > maxTy) continue;
                if (dirtyPendingKeys_.insert(entry.first).second)
                    dirtyPending_.push_back(TileCoord{tx, ty});
                if (viewportDirtyPendingKeys_.insert(entry.first).second)
                    viewportDirtyPending_.push_back(TileCoord{tx, ty});
            }
        },
        layer.pixels.data());
    if (gpuCompositor_ && layer.id != 0) {
        std::vector<uint64_t> gpuKeys;
        gpuCompositor_->collectGpuAheadTileKeys(layer.id, gpuKeys);
        for (uint64_t key : gpuKeys) {
            const int tx = keyTileX(key);
            const int ty = keyTileY(key);
            if (tx < 0 || ty < 0 || tx > maxTx || ty > maxTy) continue;
            if (dirtyPendingKeys_.insert(key).second)
                dirtyPending_.push_back(TileCoord{tx, ty});
            if (viewportDirtyPendingKeys_.insert(key).second)
                viewportDirtyPending_.push_back(TileCoord{tx, ty});
        }
    }
}

void Document::markDirtyClipChain(int index) {
    if (index < 0 || index >= count()) return;
    const int start = subtreeStart(index);
    for (int k = start; k <= index; ++k)
        markDirtyLayer(layers_[static_cast<size_t>(k)]);

    // Any clipped sibling (layer or folder) standing directly above this one in the same
    // parent is masked by this item's alpha and must also be rebuilt.
    const uint64_t pid = layers_[static_cast<size_t>(index)].parentId;
    int k = index + 1;
    while (k < count()) {
        // Advance to the next direct sibling in `pid` (skipping descendants of any folder sibling).
        if (layers_[static_cast<size_t>(k)].parentId != pid) {
            // Check if this is a descendant of a later sibling folder in `pid`.
            int ancestor = k;
            bool foundSibling = false;
            while (ancestor < count()) {
                if (layers_[static_cast<size_t>(ancestor)].parentId == pid) {
                    foundSibling = true;
                    break;
                }
                ++ancestor;
            }
            if (!foundSibling) break;
            if (!layers_[static_cast<size_t>(ancestor)].clipped) break;
            for (int m = k; m <= ancestor; ++m)
                markDirtyLayer(layers_[static_cast<size_t>(m)]);
            k = ancestor + 1;
            continue;
        }
        if (!layers_[static_cast<size_t>(k)].clipped) break;
        markDirtyLayer(layers_[static_cast<size_t>(k)]);
        ++k;
    }
}

void Document::markDirtyFrom(int index) {
    for (int k = std::max(0, index); k < count(); ++k)
        markDirtyLayer(layers_[(size_t)k]);
}

int Document::buildCompositeProgram(const std::vector<Layer>& layers,
                                    std::vector<CompositeOp>& outOps) {
    outOps.clear();
    const int n = static_cast<int>(layers.size());
    if (n <= 0) return 0;

    int maxDepth = 0;

    auto emitChildren = [&](auto&& self, uint64_t parentId, int depth) -> void {
        if (depth > maxDepth) maxDepth = depth;

        // Collect direct children of `parentId` in bottom-to-top order.
        std::vector<int> siblings;
        for (int i = 0; i < n; ++i) {
            if (layers[static_cast<size_t>(i)].parentId == parentId)
                siblings.push_back(i);
        }

        const size_t sc = siblings.size();
        for (size_t si = 0; si < sc; ) {
            const int baseIdx = siblings[si];
            size_t runEnd = si + 1;
            while (runEnd < sc && layers[static_cast<size_t>(siblings[runEnd])].clipped) {
                ++runEnd;
            }

            const Layer& base = layers[static_cast<size_t>(baseIdx)];
            const bool baseActive = base.visible && base.opacity > 0.0f;

            if (runEnd == si + 1) {
                // Single unclipped layer or folder.
                if (baseActive) {
                    if (base.isFolder()) {
                        CompositeOp push{};
                        push.kind = static_cast<uint32_t>(CompositeOpKind::PushGroup);
                        outOps.push_back(push);

                        self(self, base.id, depth + 1);

                        CompositeOp pop{};
                        pop.kind = static_cast<uint32_t>(CompositeOpKind::PopGroup);
                        pop.blendMode = static_cast<uint32_t>(base.blend);
                        pop.clip = 0u;
                        pop.opacity = base.opacity;
                        outOps.push_back(pop);
                    } else {
                        CompositeOp op{};
                        op.kind = static_cast<uint32_t>(CompositeOpKind::Layer);
                        op.layerIndex = static_cast<uint32_t>(baseIdx);
                        op.blendMode = static_cast<uint32_t>(base.blend);
                        op.clip = 0u;
                        outOps.push_back(op);
                    }
                }
            } else {
                // Clipping group: base (layer or folder) + contiguous clipped siblings above it.
                if (baseActive) {
                    CompositeOp pushGrp{};
                    pushGrp.kind = static_cast<uint32_t>(CompositeOpKind::PushGroup);
                    outOps.push_back(pushGrp);
                    if (depth + 1 > maxDepth) maxDepth = depth + 1;

                    if (base.isFolder()) {
                        CompositeOp pushBase{};
                        pushBase.kind = static_cast<uint32_t>(CompositeOpKind::PushGroup);
                        outOps.push_back(pushBase);

                        self(self, base.id, depth + 2);

                        CompositeOp popBase{};
                        popBase.kind = static_cast<uint32_t>(CompositeOpKind::PopGroup);
                        popBase.blendMode = static_cast<uint32_t>(BlendMode::Normal);
                        popBase.clip = 0u;
                        popBase.opacity = base.opacity;
                        outOps.push_back(popBase);
                    } else {
                        CompositeOp baseOp{};
                        baseOp.kind = static_cast<uint32_t>(CompositeOpKind::Layer);
                        baseOp.layerIndex = static_cast<uint32_t>(baseIdx);
                        baseOp.blendMode = static_cast<uint32_t>(BlendMode::Normal);
                        baseOp.clip = 0u;
                        outOps.push_back(baseOp);
                    }

                    for (size_t ci = si + 1; ci < runEnd; ++ci) {
                        const int clipIdx = siblings[ci];
                        const Layer& cl = layers[static_cast<size_t>(clipIdx)];
                        if (!cl.visible || cl.opacity <= 0.0f) continue;

                        if (cl.isFolder()) {
                            CompositeOp pushCl{};
                            pushCl.kind = static_cast<uint32_t>(CompositeOpKind::PushGroup);
                            outOps.push_back(pushCl);

                            self(self, cl.id, depth + 2);

                            CompositeOp popCl{};
                            popCl.kind = static_cast<uint32_t>(CompositeOpKind::PopGroup);
                            popCl.blendMode = static_cast<uint32_t>(cl.blend);
                            popCl.clip = 1u;
                            popCl.opacity = cl.opacity;
                            outOps.push_back(popCl);
                        } else {
                            CompositeOp clipOp{};
                            clipOp.kind = static_cast<uint32_t>(CompositeOpKind::Layer);
                            clipOp.layerIndex = static_cast<uint32_t>(clipIdx);
                            clipOp.blendMode = static_cast<uint32_t>(cl.blend);
                            clipOp.clip = 1u;
                            outOps.push_back(clipOp);
                        }
                    }

                    CompositeOp popGrp{};
                    popGrp.kind = static_cast<uint32_t>(CompositeOpKind::PopGroup);
                    popGrp.blendMode = static_cast<uint32_t>(base.blend);
                    popGrp.clip = 0u;
                    popGrp.opacity = 1.0f;
                    outOps.push_back(popGrp);
                }
            }

            si = runEnd;
        }
    };

    emitChildren(emitChildren, 0, 0);
    return maxDepth;
}

void Document::recompositeTile(const TileCoord& c) {
    // The depth is a runtime property, so a tile is entered once, at the type the
    // document stores: a visit inside the pixel loop would cost more than the
    // compositing it guards.
    std::visit(
        [&](auto& grid) {
            using Grid = std::decay_t<decltype(grid)>;
            recompositeTileAt<Grid>(c, grid, nullptr);
        },
        composite_.data());
}

template <typename Grid>
void Document::recompositeTileToPtr(const TileCoord& c,
                                    const std::vector<CompositeOp>& ops,
                                    typename Grid::Channel* outData,
                                    bool& outIsZero) const {
    using T = typename Grid::Channel;
    constexpr int BPP = Grid::kChannels;

    const int x0 = c.x * kTileSize;
    const int y0 = c.y * kTileSize;
    if (x0 >= width_ || y0 >= height_ || !outData) {
        outIsZero = true;
        return;
    }

    const int colCount = std::min(x0 + kTileSize, width_) - x0;
    const int rowCount = std::min(y0 + kTileSize, height_) - y0;
    const bool blending = !previews_.empty();

    const size_t layerCount = layers_.size();
    const void* stackTiles[64];
    const void* stackMaskTiles[64];
    float stackOpacity[64];
    BlendMode stackBlend[64];
    std::vector<const void*> dynTiles, dynMaskTiles;
    std::vector<float> dynOpacity;
    std::vector<BlendMode> dynBlend;

    const void** lTiles = stackTiles;
    const void** lMaskTiles = stackMaskTiles;
    float* lOpacity = stackOpacity;
    BlendMode* lBlend = stackBlend;
    if (layerCount > 64) {
        dynTiles.assign(layerCount, nullptr);
        dynMaskTiles.assign(layerCount, nullptr);
        dynOpacity.assign(layerCount, 0.0f);
        dynBlend.assign(layerCount, BlendMode::Normal);
        lTiles = dynTiles.data();
        lMaskTiles = dynMaskTiles.data();
        lOpacity = dynOpacity.data();
        lBlend = dynBlend.data();
    }

    for (size_t li = 0; li < layerCount; ++li) {
        const Layer& l = layers_[li];
        lTiles[li] = nullptr;
        lMaskTiles[li] = nullptr;
        lOpacity[li] = 0.0f;
        lBlend[li] = l.blend;
        if (!l.visible || l.opacity <= 0.0f) continue;
        lOpacity[li] = l.opacity;
        if (l.hasMask && l.maskEnabled) {
            if (const auto* maskGrid = std::get_if<TileGrid<1, T>>(&l.mask.data())) {
                if (const auto* mt = maskGrid->tile(c.x, c.y))
                    lMaskTiles[li] = mt->data();
            }
        }
        if (const Grid* layer = std::get_if<Grid>(&l.pixels.data()))
            if (const typename Grid::Tile* t = layer->tile(c.x, c.y))
                lTiles[li] = t->data();
    }

    if (!blending) {
        bool hasGroupOrCorrectionOrClipOrMask = false;
        bool allNormalBlend = true;
        int activeRasterCount = 0;
        int singleActiveIdx = -1;
        int activeIndices[64];

        for (const CompositeOp& op : ops) {
            if (op.kind != static_cast<uint32_t>(CompositeOpKind::Layer)) {
                hasGroupOrCorrectionOrClipOrMask = true;
                break;
            }
            const int li = static_cast<int>(op.layerIndex);
            const Layer& cl = layers_[static_cast<size_t>(li)];
            if (cl.kind == LayerKind::Correction) {
                hasGroupOrCorrectionOrClipOrMask = true;
                break;
            }
            if (op.clip != 0u || (cl.hasMask && cl.maskEnabled)) {
                hasGroupOrCorrectionOrClipOrMask = true;
                break;
            }
            if (!lTiles[li]) continue;
            if (lBlend[li] != BlendMode::Normal) allNormalBlend = false;
            if (activeRasterCount < 64) activeIndices[activeRasterCount] = li;
            ++activeRasterCount;
            singleActiveIdx = li;
        }

        if (!hasGroupOrCorrectionOrClipOrMask) {
            if (activeRasterCount == 0) {
                std::memset(outData, 0, Grid::kTileBytes);
                outIsZero = true;
                return;
            }
            if (activeRasterCount == 1 && lOpacity[singleActiveIdx] >= 0.9999f &&
                lBlend[singleActiveIdx] == BlendMode::Normal) {
                std::memcpy(outData, lTiles[singleActiveIdx], Grid::kTileBytes);
                outIsZero = false;
                return;
            }
            if constexpr (std::is_same_v<T, uint8_t> && BPP == 4) {
                if (allNormalBlend && activeRasterCount > 0 && activeRasterCount <= 64) {
                    uint8_t* dstTile = outData;
                    uint32_t op8[64];
                    const uint8_t* srcTiles[64];
                    for (int k = 0; k < activeRasterCount; ++k) {
                        const int li = activeIndices[k];
                        srcTiles[k] = static_cast<const uint8_t*>(lTiles[li]);
                        op8[k] = static_cast<uint32_t>(std::clamp(
                            static_cast<int>(std::lround(lOpacity[li] * 255.0f)), 0, 255));
                    }

                    if (op8[0] == 255u) {
                        std::memcpy(dstTile, srcTiles[0], Grid::kTileBytes);
                    } else {
                        std::memset(dstTile, 0, Grid::kTileBytes);
                        const uint8_t* s0 = srcTiles[0];
                        const uint32_t o0 = op8[0];
                        for (int py = 0; py < rowCount; ++py) {
                            const size_t rowBase = static_cast<size_t>(py) * kTileSize * 4u;
                            for (int pxi = 0; pxi < colCount; ++pxi) {
                                const size_t off = rowBase + static_cast<size_t>(pxi) * 4u;
                                const uint32_t a = fastDiv255(static_cast<uint32_t>(s0[off + 3]) * o0);
                                dstTile[off + 0] = a ? s0[off + 0] : 0u;
                                dstTile[off + 1] = a ? s0[off + 1] : 0u;
                                dstTile[off + 2] = a ? s0[off + 2] : 0u;
                                dstTile[off + 3] = static_cast<uint8_t>(a);
                            }
                        }
                    }

                    for (int k = 1; k < activeRasterCount; ++k) {
                        const uint8_t* sk = srcTiles[k];
                        const uint32_t ok = op8[k];
                        for (int py = 0; py < rowCount; ++py) {
                            const size_t rowBase = static_cast<size_t>(py) * kTileSize * 4u;
                            compositeRgba8NormalRow(dstTile + rowBase, sk + rowBase, colCount, ok);
                        }
                    }

                    outIsZero = isTileAllZeroFast(dstTile, Grid::kTileBytes);
                    return;
                }
            }
        }
    }

    struct ResolvedPreview {
        const float* mask = nullptr;
        T ink[BPP - 1];
        float alpha = 0.0f;
        float luma = 1.0f;
        bool erase = false;
        int layer = -1;
    };
    constexpr int kMaxPreviews = 8;
    ResolvedPreview resolved[kMaxPreviews];
    int resolvedCount = 0;
    if (blending) {
        for (const StrokePreview& shown : previews_) {
            if (!shown.mask || resolvedCount >= kMaxPreviews) continue;
            ResolvedPreview& r = resolved[resolvedCount];
            r.layer = shown.layer;
            r.erase = shown.erase;
            r.alpha = unpackColor<BPP>(shown.color, r.ink, shown.hasInks ? shown.inks : nullptr);
            const float pr = static_cast<float>(shown.color & 0xFFu) / 255.0f;
            const float pg = static_cast<float>((shown.color >> 8) & 0xFFu) / 255.0f;
            const float pb = static_cast<float>((shown.color >> 16) & 0xFFu) / 255.0f;
            r.luma = 0.299f * pr + 0.587f * pg + 0.114f * pb;
            if (const TileGrid<1, float>::Tile* m = shown.mask->tiles().tile(c.x, c.y))
                r.mask = m->data();
            ++resolvedCount;
        }
    }

    const uint8_t* selTileData = (hasSelection_ && resolvedCount > 0)
                                     ? (selectionMask_.tile(c.x, c.y) ? selectionMask_.tile(c.x, c.y)->data() : nullptr)
                                     : nullptr;

    bool anyWritten = false;
    for (int py = 0; py < rowCount; ++py) {
        const size_t rowOffset = size_t(py) * kTileSize;
        for (int pxi = 0; pxi < colCount; ++pxi) {
            const size_t offset = (rowOffset + pxi) * BPP;

            const auto sourceAt = [&](int li, float s[Grid::kChannels - 1], float& sa) {
                const Layer& l = layers_[static_cast<size_t>(li)];
                const bool editMaskNow = l.hasMask && l.editingMask;
                T p[Grid::kChannels] = {};
                if (const void* src = lTiles[li]) {
                    const T* sp = static_cast<const T*>(src) + offset;
                    for (int i = 0; i < Grid::kChannels; ++i) p[i] = sp[i];
                }
                float maskAlpha = (l.hasMask && l.maskEnabled)
                                      ? (lMaskTiles[li]
                                             ? ChannelOps<T>::toFloat(
                                                   static_cast<const T*>(lMaskTiles[li])[rowOffset + pxi])
                                             : l.maskDefault)
                                      : 1.0f;
                for (int i = 0; i < resolvedCount; ++i) {
                    const ResolvedPreview& r = resolved[i];
                    if (r.layer != li || !r.mask) continue;
                    float cov = r.mask[rowOffset + pxi];
                    if (hasSelection_) {
                        cov *= selTileData ? (float(selTileData[rowOffset + pxi]) / 255.0f) : 0.0f;
                    }
                    if (cov <= 0.0f) continue;
                    if (editMaskNow) {
                        if (l.maskEnabled) {
                            const float targetVal = r.erase ? 0.0f : r.luma;
                            const float eff = r.erase ? cov : (cov * r.alpha);
                            maskAlpha = maskAlpha * (1.0f - eff) + targetVal * eff;
                        }
                    } else if (l.alphaLock) {
                        if (!r.erase) {
                            const float da = ChannelOps<T>::toFloat(p[Grid::kChannels - 1]);
                            if (da > 1e-6f) {
                                const float eff = cov * r.alpha;
                                const float inv = 1.0f - eff;
                                for (int ch = 0; ch < Grid::kChannels - 1; ++ch) {
                                    const float d = ChannelOps<T>::toFloat(p[ch]);
                                    const float sc = ChannelOps<T>::toFloat(r.ink[ch]);
                                    p[ch] = ChannelOps<T>::fromFloat(std::clamp(sc * eff + d * inv, 0.0f, 1.0f));
                                }
                            }
                        }
                    } else if (r.erase) {
                        erasePixel<Grid::kChannels>(p, cov);
                    } else {
                        srcOverSample<Grid::kChannels>(p, r.ink, cov * r.alpha);
                    }
                }
                loadPixel<Grid::kChannels>(p, s, sa);
                sa *= lOpacity[li] * maskAlpha;
            };

            constexpr int C = BPP == 5 ? 4 : 3;
            struct GroupFrame {
                float acc[C];
                float a;
            };
            constexpr int kMaxGroupStack = 16;
            GroupFrame stack[kMaxGroupStack];
            int stackTop = 0;
            float acc[C] = {};
            float s[BPP - 1] = {};
            float sa = 0.0f;
            float a = 0.0f;

            for (const CompositeOp& op : ops) {
                if (op.kind == static_cast<uint32_t>(CompositeOpKind::PushGroup)) {
                    if (stackTop < kMaxGroupStack) {
                        GroupFrame& frame = stack[stackTop++];
                        for (int i = 0; i < C; ++i) frame.acc[i] = acc[i];
                        frame.a = a;
                    }
                    for (int i = 0; i < C; ++i) acc[i] = 0.0f;
                    a = 0.0f;
                } else if (op.kind == static_cast<uint32_t>(CompositeOpKind::Layer)) {
                    const int li = static_cast<int>(op.layerIndex);
                    const Layer& cl = layers_[static_cast<size_t>(li)];
                    if (cl.kind == LayerKind::Correction && cl.correction.kind != CorrectionKind::None) {
                        if (a > 1e-6f) {
                            const float maskAlpha = (cl.hasMask && cl.maskEnabled)
                                ? (lMaskTiles[li]
                                       ? ChannelOps<T>::toFloat(
                                             static_cast<const T*>(lMaskTiles[li])[rowOffset + pxi])
                                       : cl.maskDefault)
                                : 1.0f;
                            const float eff = std::clamp(lOpacity[li] * maskAlpha, 0.0f, 1.0f);
                            if (eff > 1e-6f) {
                                const float invA = 1.0f / a;
                                if constexpr (C == 3) {
                                    float baseRgb[3] = { acc[0] * invA, acc[1] * invA, acc[2] * invA };
                                    float adjRgb[3] = { baseRgb[0], baseRgb[1], baseRgb[2] };
                                    applyCorrectionRgb(cl.correction, adjRgb);
                                    for (int ch = 0; ch < 3; ++ch) {
                                        const float outC = baseRgb[ch] * (1.0f - eff) + adjRgb[ch] * eff;
                                        acc[ch] = std::clamp(outC, 0.0f, 1.0f) * a;
                                    }
                                } else {
                                    float cmyk[4] = { acc[0] * invA, acc[1] * invA, acc[2] * invA, acc[3] * invA };
                                    float rgb[3];
                                    cmykToRgb(cmyk, rgb);
                                    applyCorrectionRgb(cl.correction, rgb);
                                    const float k = 1.0f - std::max({rgb[0], rgb[1], rgb[2]});
                                    float adjCmyk[4] = {0.0f, 0.0f, 0.0f, 1.0f};
                                    if (k < 1.0f - 1e-6f) {
                                        const float ik = 1.0f / (1.0f - k);
                                        adjCmyk[0] = (1.0f - rgb[0] - k) * ik;
                                        adjCmyk[1] = (1.0f - rgb[1] - k) * ik;
                                        adjCmyk[2] = (1.0f - rgb[2] - k) * ik;
                                        adjCmyk[3] = k;
                                    }
                                    for (int ch = 0; ch < 4; ++ch) {
                                        const float outC = cmyk[ch] * (1.0f - eff) + adjCmyk[ch] * eff;
                                        acc[ch] = std::clamp(outC, 0.0f, 1.0f) * a;
                                    }
                                }
                            }
                        }
                    } else {
                        sourceAt(li, s, sa);
                        compositeLayer<C>(acc, a, s, sa, static_cast<BlendMode>(op.blendMode), op.clip != 0u);
                    }
                } else if (op.kind == static_cast<uint32_t>(CompositeOpKind::PopGroup)) {
                    float gAcc[C];
                    for (int i = 0; i < C; ++i) gAcc[i] = acc[i];
                    const float ga = a;
                    if (stackTop > 0) {
                        const GroupFrame& top = stack[--stackTop];
                        for (int i = 0; i < C; ++i) acc[i] = top.acc[i];
                        a = top.a;
                    } else {
                        for (int i = 0; i < C; ++i) acc[i] = 0.0f;
                        a = 0.0f;
                    }
                    if (ga > 0.0f) {
                        float gs[C];
                        for (int i = 0; i < C; ++i) gs[i] = gAcc[i] / ga;
                        compositeLayer<C>(acc, a, gs, ga * op.opacity,
                                          static_cast<BlendMode>(op.blendMode), op.clip != 0u);
                    }
                }
            }

            T* dst = outData + offset;
            if (a > 0.0f) {
                anyWritten = true;
                float color[C];
                for (int i = 0; i < C; ++i) color[i] = acc[i] / a;
                storePixel<BPP>(dst, color, a);
            } else {
                const float clear[BPP - 1] = {};
                storePixel<BPP>(dst, clear, 0.0f);
            }
        }
    }

    if (!anyWritten) {
        outIsZero = true;
        return;
    }
    if constexpr (std::is_same_v<T, uint8_t>) {
        outIsZero = isTileAllZeroFast(outData, Grid::kTileBytes);
    } else {
        outIsZero = false;
        for (size_t i = 0; i < Grid::kTileElements; ++i) {
            if (outData[i] != T{}) return;
        }
        outIsZero = true;
    }
}

template <typename Grid>
void Document::recompositeTileAt(const TileCoord& c, Grid& composite,
                                 const std::vector<CompositeOp>* prebuiltOps) {
    if (c.x * kTileSize >= width_ || c.y * kTileSize >= height_) return;
    std::vector<CompositeOp> localOps;
    const std::vector<CompositeOp>* opsPtr = prebuiltOps;
    if (!opsPtr) {
        buildCompositeProgram(layers_, localOps);
        opsPtr = &localOps;
    }

    // Fast skip before allocating a tile in `composite` when no layer or preview touches this tile.
    if (previews_.empty()) {
        bool anySource = false;
        for (const Layer& l : layers_) {
            if (!l.visible || l.opacity <= 0.0f || l.isFolder()) continue;
            if (l.kind == LayerKind::Correction) continue;
            if (const Grid* layer = std::get_if<Grid>(&l.pixels.data())) {
                if (layer->tile(c.x, c.y) != nullptr) {
                    anySource = true;
                    break;
                }
            }
        }
        if (!anySource) {
            composite.dropTile(c.x, c.y);
            return;
        }
    }

    bool isZero = true;
    auto& tile = composite.ensureTile(c.x, c.y);
    recompositeTileToPtr<Grid>(c, *opsPtr, tile.data(), isZero);
    if (isZero) {
        composite.dropTile(c.x, c.y);
    }
}

IntRect Document::contentBounds() const {
    IntRect r{0, 0, width_, height_};
    std::vector<uint64_t> gpuKeys;
    for (const Layer& layer : layers_) {
        const IntRect b = std::visit([](const auto& grid) { return grid.bounds(); }, layer.pixels.data());
        r.merge(b);
        if (gpuCompositor_ && layer.id != 0) {
            gpuCompositor_->collectGpuAheadTileKeys(layer.id, gpuKeys);
            for (uint64_t key : gpuKeys) {
                const int tx = keyTileX(key);
                const int ty = keyTileY(key);
                r.merge(IntRect{tx * kTileSize, ty * kTileSize, (tx + 1) * kTileSize, (ty + 1) * kTileSize});
            }
        }
    }
    return r;
}

IntRect Document::compositeExtent() const {
    return std::visit([](const auto& grid) { return grid.extent(); }, composite_.data());
}

bool Document::canUseGpuCompositor() const {
    if (!gpuCompositing_) return false;
    if (anyActiveLayerMask() || anyActiveCorrectionLayer()) return false;
    if (hasSelection_ && !previews_.empty()) return false;
    if (!std::holds_alternative<TileGrid<4, uint8_t>>(composite_.data())) return false;
    if (layers_.empty()) return false;
    if (previews_.size() > 1) return false;
    if (previews_.size() == 1 && previews_[0].hasInks) return false;
    if (!VulkanLayerCompositor::isAvailable()) return false;
    // Keep the trivial 1-layer opaque Normal no-preview byte-copy on CPU ONLY when
    // no GPU-ahead VRAM tiles exist on that layer.
    if (previews_.empty() && layers_.size() == 1 &&
        layers_[0].visible && layers_[0].opacity == 1.0f &&
        layers_[0].blend == BlendMode::Normal &&
        !(gpuCompositor_ && gpuCompositor_->hasGpuAheadTiles())) {
        return false;
    }
    return true;
}

bool Document::willUseGpuCompositorForPreview() const {
    if (!canUseGpuCompositor()) return false;
    if (previews_.size() != 1) return false;
    return previews_[0].gpuResidentMask;
}

VulkanLayerCompositor* Document::gpuCompositor() {
    if (!gpuCompositor_ && VulkanLayerCompositor::isAvailable()) {
        gpuCompositor_ = std::make_unique<VulkanLayerCompositor>();
    }
    return gpuCompositor_.get();
}

void Document::syncGpuLayerToHost(int layerIndex) {
    if (!gpuCompositor_ || !gpuCompositor_->hasGpuAheadTiles()) return;
    if (layerIndex < 0 || layerIndex >= count()) return;
    Layer& layer = layers_[(size_t)layerIndex];
    auto* rgba8 = std::get_if<TileGrid<4, uint8_t>>(&layer.pixels.data());
    if (!rgba8 || layer.id == 0) return;
    std::vector<uint64_t> gpuKeys;
    gpuCompositor_->collectGpuAheadTileKeys(layer.id, gpuKeys);
    if (gpuKeys.empty()) return;
    static const std::vector<uint64_t> kAllKeys;
    if (gpuCompositor_->syncLayerTilesToHost(layer.id, kAllKeys, *rgba8)) {
        ++layer.pixelRevision;
        if (!externalInvalidation_.fullInvalidation) {
            auto& set = externalInvalidation_.dirtyColorTiles[layer.id];
            for (uint64_t k : gpuKeys) set.insert(k);
        }
    }
}

void Document::syncAllGpuLayersToHost() {
    if (!gpuCompositor_ || !gpuCompositor_->hasGpuAheadTiles()) return;
    for (int i = 0; i < count(); ++i) {
        syncGpuLayerToHost(i);
    }
}

bool Document::ensureGpuPresentSurface(GpuPresentSurfaceInfo& outInfo, int slotIndex) {
    if (!gpuCompositing_ || width_ <= 0 || height_ <= 0) return false;
    if (!std::holds_alternative<TileGrid<4, uint8_t>>(composite_.data())) return false;
    VulkanLayerCompositor* comp = gpuCompositor();
    if (!comp || !VulkanLayerCompositor::supportsDirectPresent()) return false;
    const bool wasAllocated = comp->hasPresentSurface(slotIndex);
    if (!comp->ensurePresentSurface(width_, height_, outInfo, slotIndex)) return false;
    if (!wasAllocated && slotIndex == 0) {
        // Queue all canvas tiles so the very first GPU present populates the entire VkImage.
        markDirty(0, 0, width_, height_);
    }
    return true;
}

bool Document::recompositeToGpuPresentSurface(bool waitForPresentDone, int* outPresentedTiles, int slotIndex) {
    if (outPresentedTiles) *outPresentedTiles = 0;
    if (!composite_.valid()) return false;
    if (!gpuCompositing_ || previews_.size() > 1) return false;
    if (previews_.size() == 1 && previews_[0].hasInks) return false;
    if (!std::holds_alternative<TileGrid<4, uint8_t>>(composite_.data())) return false;

    VulkanLayerCompositor* comp = gpuCompositor();
    if (!comp || !comp->hasPresentSurface(slotIndex)) return false;

    if (comp->presentSurfaceNeedsFullPopulate(slotIndex)) {
        markDirty(0, 0, width_, height_);
    }
    if (dirtyPending_.empty() && !comp->presentSurfaceHasCarriedDirty(slotIndex)) return true;

    const StrokePreview* preview = previews_.empty() ? nullptr : &previews_[0];
    if (!comp->compositeToPresentSurface(layers_, dirtyPending_, preview, waitForPresentDone, slotIndex)) {
        return false;
    }

    const int countPresented = std::max(1, static_cast<int>(dirtyPending_.size()));
    for (const TileCoord& c : dirtyPending_) {
        dirtyTiles_.push_back(c);
    }
    dirtyPending_.clear();
    dirtyPendingKeys_.clear();
    hostCompositeStale_ = true;
    if (outPresentedTiles) *outPresentedTiles = countPresented;
    return true;
}

void Document::releaseGpuPresentSurface() {
    if (gpuCompositor_) gpuCompositor_->releasePresentSurface();
}

bool Document::recordGpuCompositeIntoImageLocked(void* vkCmdBuf,
                                                 void* vkTargetImage,
                                                 int targetWidth,
                                                 int targetHeight,
                                                 int targetInitialLayout,
                                                 bool fullPopulate,
                                                 bool& outWroteComposite) {
    outWroteComposite = false;
    // Caller already holds VulkanComputeDevice::mutex() and verified Vulkan is ready.
    if (!valid() || !gpuCompositing_ || layers_.empty() || previews_.size() > 1) {
        return false;
    }
    // The VRAM compositor composites RGBA8 tiles only. A document at any other depth or
    // with active layer masks is composited on the host, and the viewport is handed the
    // eight-bit premultiplied copy of the tiles that changed.
    if (!std::holds_alternative<TileGrid<4, uint8_t>>(composite_.data()) ||
        anyActiveLayerMask() || anyActiveCorrectionLayer() ||
        (hasSelection_ && !previews_.empty())) {
        return recordHostCompositeIntoImageLocked(vkCmdBuf, vkTargetImage, targetWidth, targetHeight,
                                                  targetInitialLayout, fullPopulate, outWroteComposite);
    }
    if (!gpuCompositor_)
        gpuCompositor_ = std::make_unique<VulkanLayerCompositor>();

    std::vector<TileCoord> fullTiles;
    const std::vector<TileCoord>* tilesToComposite = &viewportDirtyPending_;
    if (fullPopulate) {
        const int tilesX = (width_ + kTileSize - 1) / kTileSize;
        const int tilesY = (height_ + kTileSize - 1) / kTileSize;
        fullTiles.reserve(static_cast<size_t>(tilesX) * static_cast<size_t>(tilesY));
        for (int ty = 0; ty < tilesY; ++ty) {
            for (int tx = 0; tx < tilesX; ++tx) {
                fullTiles.push_back(TileCoord{tx, ty});
            }
        }
        tilesToComposite = &fullTiles;
    }
    if (tilesToComposite->empty()) {
        return true;
    }

    const StrokePreview* activePreview = nullptr;
    if (previews_.size() == 1 && !previews_[0].hasInks &&
        previews_[0].layer >= 0 && previews_[0].layer < static_cast<int>(layers_.size())) {
        activePreview = &previews_[0];
    }

    if (!gpuCompositor_->recordCompositeIntoImageLocked(
            vkCmdBuf, vkTargetImage, targetWidth, targetHeight, targetInitialLayout,
            layers_, *tilesToComposite, activePreview)) {
        return false;
    }

    viewportDirtyPending_.clear();
    viewportDirtyPendingKeys_.clear();
    dirtyPending_.clear();
    dirtyPendingKeys_.clear();
    hostCompositeStale_ = true;
    outWroteComposite = true;
    return true;
}

bool Document::recordGpuCompositeIntoVulkanImage(void* vkCmdBuf,
                                                 void* vkTargetImage,
                                                 int targetWidth,
                                                 int targetHeight,
                                                 int targetInitialLayout,
                                                 bool fullPopulate,
                                                 void* vkFrameFence,
                                                 bool& outWroteComposite) {
    outWroteComposite = false;
#if defined(PRISMA_HAVE_VULKAN_COMPUTE)
    if (!VulkanComputeDevice::isInitialized()) return false;
    auto& dev = VulkanComputeDevice::instance();
    std::lock_guard<std::mutex> lock(dev.mutex());
    if (!dev.isReadyLocked()) return false;
    const bool ok = recordGpuCompositeIntoImageLocked(
        vkCmdBuf, vkTargetImage, targetWidth, targetHeight,
        targetInitialLayout, fullPopulate, outWroteComposite);
    if (ok && outWroteComposite && vkFrameFence) {
        dev.trackSharedAsyncFenceLocked(reinterpret_cast<VkFence>(vkFrameFence));
    }
    return ok;
#else
    (void)vkCmdBuf;
    (void)vkTargetImage;
    (void)targetWidth;
    (void)targetHeight;
    (void)targetInitialLayout;
    (void)fullPopulate;
    (void)vkFrameFence;
    return false;
#endif
}

bool Document::recordHostCompositeIntoImageLocked(void* vkCmdBuf, void* vkTargetImage,
                                                  int targetWidth, int targetHeight,
                                                  int targetInitialLayout, bool fullPopulate,
                                                  bool& outWroteComposite) {
    outWroteComposite = false;
    if (!valid() || !composite_.valid()) return false;

    std::vector<TileCoord> fullTiles;
    const std::vector<TileCoord>* tiles = &viewportDirtyPending_;
    if (fullPopulate) {
        const int tilesX = (width_ + kTileSize - 1) / kTileSize;
        const int tilesY = (height_ + kTileSize - 1) / kTileSize;
        fullTiles.reserve(static_cast<size_t>(tilesX) * static_cast<size_t>(tilesY));
        for (int ty = 0; ty < tilesY; ++ty) {
            for (int tx = 0; tx < tilesX; ++tx) {
                fullTiles.push_back(TileCoord{tx, ty});
            }
        }
        tiles = &fullTiles;
    }
    if (tiles->empty()) return true;

    // Composite the tiles on the host at the document's own depth, then take them off the
    // host dirty queue: this call is the host work they were waiting for.
    for (const TileCoord& c : *tiles) {
        recompositeTile(c);
        const uint64_t key = tileKey(c.x, c.y);
        if (dirtyPendingKeys_.erase(key) > 0) {
            dirtyPending_.erase(std::remove_if(dirtyPending_.begin(), dirtyPending_.end(),
                                               [key](const TileCoord& t) { return tileKey(t.x, t.y) == key; }),
                                dirtyPending_.end());
        }
    }

    // The viewport's texture holds premultiplied eight-bit color, the same copy the
    // interface's readback makes of a deep document, laid out tile by tile as it is.
    TileGrid<4, uint8_t> premul;
    premul.resize(width_, height_);
    for (const TileCoord& c : *tiles) {
        if (c.x < 0 || c.y < 0 || c.x * kTileSize >= width_ || c.y * kTileSize >= height_) continue;
        uint8_t* tile = premul.ensureTile(c.x, c.y).data();
        const int x0 = c.x * kTileSize;
        const int y0 = c.y * kTileSize;
        for (int lx = 0; lx < kTileSize; ++lx) {
            const int x = x0 + lx;
            if (x >= width_) break;
            for (int ly = 0; ly < kTileSize; ++ly) {
                const int y = y0 + ly;
                if (y >= height_) break;
                const uint32_t px = compositePixel8(x, y);
                const uint32_t a = (px >> 24) & 0xFFu;
                uint8_t* d = tile + TileGrid<4, uint8_t>::tileOffset(x, y);
                d[0] = uint8_t(((px & 0xFFu) * a + 127u) / 255u);
                d[1] = uint8_t((((px >> 8) & 0xFFu) * a + 127u) / 255u);
                d[2] = uint8_t((((px >> 16) & 0xFFu) * a + 127u) / 255u);
                d[3] = uint8_t(a);
            }
        }
    }

    VulkanLayerCompositor* comp = gpuCompositor();
    if (!comp || !comp->recordUploadTilesIntoImageLocked(vkCmdBuf, vkTargetImage, targetWidth,
                                                         targetHeight, targetInitialLayout,
                                                         premul, *tiles)) {
        return false;
    }

    viewportDirtyPending_.clear();
    viewportDirtyPendingKeys_.clear();
    outWroteComposite = true;
    return true;
}

bool Document::consumeViewportDirtyTilesPremulRgba8(bool fullPopulate, ViewportTileUploadFn uploadFn, void* user) {
    if (!valid() || !composite_.valid() || !uploadFn) return false;

    // If a GPU stroke wrote to GPU-resident layer tiles, ensure host layer tiles are synced first.
    syncAllGpuLayersToHost();

    std::vector<TileCoord> fullTiles;
    const std::vector<TileCoord>* tiles = &viewportDirtyPending_;
    if (fullPopulate) {
        const int tilesX = (width_ + kTileSize - 1) / kTileSize;
        const int tilesY = (height_ + kTileSize - 1) / kTileSize;
        fullTiles.reserve(static_cast<size_t>(tilesX) * static_cast<size_t>(tilesY));
        for (int ty = 0; ty < tilesY; ++ty) {
            for (int tx = 0; tx < tilesX; ++tx) {
                fullTiles.push_back(TileCoord{tx, ty});
            }
        }
        tiles = &fullTiles;
    }

    if (tiles->empty()) return false;

    // Hoist the compositing program ONCE for the entire batch instead of rebuilding per tile.
    buildCompositeProgram(layers_, compositeOps_);

    auto* rgba8Composite = std::get_if<TileGrid<4, uint8_t>>(&composite_.data());
    bool erasedAnyHostDirty = false;

    // Filter valid in-bounds tiles and clear matching host dirty keys.
    std::vector<TileCoord> validTiles;
    validTiles.reserve(tiles->size());
    for (const TileCoord& c : *tiles) {
        if (c.x < 0 || c.y < 0 || c.x * kTileSize >= width_ || c.y * kTileSize >= height_)
            continue;
        validTiles.push_back(c);
        const uint64_t key = tileKey(c.x, c.y);
        if (dirtyPendingKeys_.erase(key) > 0) {
            erasedAnyHostDirty = true;
        }
    }
    const size_t tileCount = validTiles.size();
    if (tileCount == 0) {
        viewportDirtyPending_.clear();
        viewportDirtyPendingKeys_.clear();
        return false;
    }

    constexpr size_t kRgbaTileBytes = static_cast<size_t>(kTileSize) * kTileSize * 4u;

    if (rgba8Composite && tileCount >= 8) {
        // Multi-threaded SIMD compositing + fused straight-to-premultiplied RGBA8 conversion.
        // Pre-allocate destination tile buffers on the main thread so worker threads touch
        // disjoint memory with zero map mutations and zero locks.
        std::vector<uint8_t*> compPtrs(tileCount, nullptr);
        std::vector<uint8_t> isZero(tileCount, 1u);
        const size_t needScratch = tileCount * kRgbaTileBytes;
        if (premulScratch_.size() < needScratch) {
            premulScratch_.resize(needScratch);
        }
        const bool hasPreviews = !previews_.empty();

        for (size_t i = 0; i < tileCount; ++i) {
            const TileCoord c = validTiles[i];
            bool anySource = hasPreviews;
            if (!anySource) {
                for (const Layer& l : layers_) {
                    if (!l.visible || l.opacity <= 0.0f || l.isFolder() || l.kind == LayerKind::Correction)
                        continue;
                    if (const auto* lg = std::get_if<TileGrid<4, uint8_t>>(&l.pixels.data())) {
                        if (lg->tile(c.x, c.y) != nullptr) {
                            anySource = true;
                            break;
                        }
                    }
                }
            }
            if (!anySource) {
                rgba8Composite->dropTile(c.x, c.y);
                compPtrs[i] = nullptr;
            } else {
                compPtrs[i] = rgba8Composite->ensureTile(c.x, c.y).data();
            }
        }

        PaintThreadPool::instance().parallelFor(tileCount, 8, [&](size_t i) {
            const TileCoord c = validTiles[i];
            const int x0 = c.x * kTileSize;
            const int y0 = c.y * kTileSize;
            const int tw = std::min(kTileSize, width_ - x0);
            const int th = std::min(kTileSize, height_ - y0);
            const int rowPitch = tw * 4;
            uint8_t* dstBase = premulScratch_.data() + i * kRgbaTileBytes;

            if (!compPtrs[i]) {
                std::memset(dstBase, 0, static_cast<size_t>(th) * static_cast<size_t>(rowPitch));
                return;
            }
            bool zeroTile = true;
            recompositeTileToPtr<TileGrid<4, uint8_t>>(c, compositeOps_, compPtrs[i], zeroTile);
            isZero[i] = zeroTile ? 1u : 0u;
            if (zeroTile) {
                std::memset(dstBase, 0, static_cast<size_t>(th) * static_cast<size_t>(rowPitch));
            } else {
                const uint8_t* srcBase = compPtrs[i];
                for (int ly = 0; ly < th; ++ly) {
                    premultiplyRowRgba8(srcBase + static_cast<size_t>(ly) * kTileSize * 4u,
                                        dstBase + static_cast<size_t>(ly) * rowPitch, tw);
                }
            }
        });

        for (size_t i = 0; i < tileCount; ++i) {
            const TileCoord c = validTiles[i];
            if (compPtrs[i] && isZero[i]) {
                rgba8Composite->dropTile(c.x, c.y);
            }
            const int x0 = c.x * kTileSize;
            const int y0 = c.y * kTileSize;
            const int tw = std::min(kTileSize, width_ - x0);
            const int th = std::min(kTileSize, height_ - y0);
            uploadFn(user, x0, y0, tw, th, premulScratch_.data() + i * kRgbaTileBytes, tw * 4);
        }
    } else if (!rgba8Composite && tileCount >= 8) {
        // Multi-threaded compositing for deep formats (16-bit, Half, Float, CMYK).
        std::vector<uint8_t> isZero(tileCount, 1u);
        std::vector<uint8_t> premulScratch(tileCount * kRgbaTileBytes, 0u);
        std::visit(
            [&](auto& grid) {
                using Grid = std::decay_t<decltype(grid)>;
                using T = typename Grid::Channel;
                std::vector<T*> compPtrs(tileCount, nullptr);
                for (size_t i = 0; i < tileCount; ++i) {
                    compPtrs[i] = grid.ensureTile(validTiles[i].x, validTiles[i].y).data();
                }
                PaintThreadPool::instance().parallelFor(tileCount, 4, [&](size_t i) {
                    bool zeroTile = true;
                    recompositeTileToPtr<Grid>(validTiles[i], compositeOps_, compPtrs[i], zeroTile);
                    isZero[i] = zeroTile ? 1u : 0u;
                });
                for (size_t i = 0; i < tileCount; ++i) {
                    if (isZero[i]) grid.dropTile(validTiles[i].x, validTiles[i].y);
                }
            },
            composite_.data());

        PaintThreadPool::instance().parallelFor(tileCount, 4, [&](size_t i) {
            if (isZero[i]) return;
            const TileCoord c = validTiles[i];
            const int x0 = c.x * kTileSize;
            const int y0 = c.y * kTileSize;
            const int tw = std::min(kTileSize, width_ - x0);
            const int th = std::min(kTileSize, height_ - y0);
            const int rowPitch = tw * 4;
            uint8_t* dstBase = premulScratch.data() + i * kRgbaTileBytes;
            for (int ly = 0; ly < th; ++ly) {
                const int y = y0 + ly;
                uint8_t* row = dstBase + static_cast<size_t>(ly) * rowPitch;
                for (int lx = 0; lx < tw; ++lx) {
                    const uint32_t px = compositePixel8(x0 + lx, y);
                    const uint32_t a = (px >> 24) & 0xFFu;
                    uint8_t* d = row + lx * 4;
                    d[0] = static_cast<uint8_t>(fastDiv255((px & 0xFFu) * a));
                    d[1] = static_cast<uint8_t>(fastDiv255(((px >> 8) & 0xFFu) * a));
                    d[2] = static_cast<uint8_t>(fastDiv255(((px >> 16) & 0xFFu) * a));
                    d[3] = static_cast<uint8_t>(a);
                }
            }
        });

        for (size_t i = 0; i < tileCount; ++i) {
            const TileCoord c = validTiles[i];
            const int x0 = c.x * kTileSize;
            const int y0 = c.y * kTileSize;
            const int tw = std::min(kTileSize, width_ - x0);
            const int th = std::min(kTileSize, height_ - y0);
            uploadFn(user, x0, y0, tw, th, premulScratch.data() + i * kRgbaTileBytes, tw * 4);
        }
    } else {
        std::vector<uint8_t> tileScratch(kRgbaTileBytes);
        for (const TileCoord& c : validTiles) {
            std::visit(
                [&](auto& grid) {
                    using Grid = std::decay_t<decltype(grid)>;
                    recompositeTileAt<Grid>(c, grid, &compositeOps_);
                },
                composite_.data());

            const int x0 = c.x * kTileSize;
            const int y0 = c.y * kTileSize;
            const int tw = std::min(kTileSize, width_ - x0);
            const int th = std::min(kTileSize, height_ - y0);
            const int rowPitch = tw * 4;

            if (rgba8Composite) {
                const auto* tile = rgba8Composite->tile(c.x, c.y);
                if (!tile) {
                    std::memset(tileScratch.data(), 0, static_cast<size_t>(th) * static_cast<size_t>(rowPitch));
                } else {
                    const uint8_t* srcTile = tile->data();
                    for (int ly = 0; ly < th; ++ly) {
                        premultiplyRowRgba8(srcTile + static_cast<size_t>(ly) * kTileSize * 4u,
                                            tileScratch.data() + static_cast<size_t>(ly) * rowPitch, tw);
                    }
                }
            } else {
                for (int ly = 0; ly < th; ++ly) {
                    const int y = y0 + ly;
                    uint8_t* row = tileScratch.data() + static_cast<size_t>(ly) * rowPitch;
                    for (int lx = 0; lx < tw; ++lx) {
                        const uint32_t px = compositePixel8(x0 + lx, y);
                        const uint32_t a = (px >> 24) & 0xFFu;
                        uint8_t* d = row + lx * 4;
                        d[0] = static_cast<uint8_t>(fastDiv255((px & 0xFFu) * a));
                        d[1] = static_cast<uint8_t>(fastDiv255(((px >> 8) & 0xFFu) * a));
                        d[2] = static_cast<uint8_t>(fastDiv255(((px >> 16) & 0xFFu) * a));
                        d[3] = static_cast<uint8_t>(a);
                    }
                }
            }

            uploadFn(user, x0, y0, tw, th, tileScratch.data(), rowPitch);
        }
    }

    if (erasedAnyHostDirty) {
        if (dirtyPendingKeys_.empty()) {
            dirtyPending_.clear();
        } else {
            dirtyPending_.erase(
                std::remove_if(dirtyPending_.begin(), dirtyPending_.end(),
                               [this](const TileCoord& t) {
                                   return dirtyPendingKeys_.find(tileKey(t.x, t.y)) == dirtyPendingKeys_.end();
                               }),
                dirtyPending_.end());
        }
    }

    viewportDirtyPending_.clear();
    viewportDirtyPendingKeys_.clear();
    hostCompositeStale_ = false;
    return true;
}

void Document::takeViewportDirtyTilesForExternalGpu(bool fullPopulate, std::vector<TileCoord>& outTiles) {
    outTiles.clear();
    if (!valid()) return;
    syncAllGpuLayersToHost();
    if (fullPopulate) {
        const int tilesX = (width_ + kTileSize - 1) / kTileSize;
        const int tilesY = (height_ + kTileSize - 1) / kTileSize;
        outTiles.reserve(static_cast<size_t>(tilesX) * static_cast<size_t>(tilesY));
        for (int ty = 0; ty < tilesY; ++ty) {
            for (int tx = 0; tx < tilesX; ++tx) {
                outTiles.push_back(TileCoord{tx, ty});
            }
        }
    } else {
        outTiles.reserve(viewportDirtyPending_.size());
        for (const TileCoord& c : viewportDirtyPending_) {
            if (c.x >= 0 && c.y >= 0 && c.x * kTileSize < width_ && c.y * kTileSize < height_) {
                outTiles.push_back(c);
            }
        }
    }
    viewportDirtyPending_.clear();
    viewportDirtyPendingKeys_.clear();
    if (!outTiles.empty()) {
        dirtyPending_.clear();
        dirtyPendingKeys_.clear();
        hostCompositeStale_ = true;
    }
}

uint32_t Document::sampleCompositePixel8(int x, int y) {
    if (!valid() || x < 0 || y < 0 || x >= width_ || y >= height_) return 0u;
    const int tx = tileOf(x);
    const int ty = tileOf(y);
    const uint64_t key = tileKey(tx, ty);
    if (hostCompositeStale_ || dirtyPendingKeys_.find(key) != dirtyPendingKeys_.end()) {
        syncAllGpuLayersToHost();
        recompositeTile(TileCoord{tx, ty});
        if (!hostCompositeStale_ && dirtyPendingKeys_.erase(key) > 0) {
            dirtyPending_.erase(
                std::remove_if(dirtyPending_.begin(), dirtyPending_.end(),
                               [key](const TileCoord& t) { return tileKey(t.x, t.y) == key; }),
                dirtyPending_.end());
        }
    }
    return compositePixel8(x, y);
}

void Document::ensureHostComposite() {
    if (!hostCompositeStale_) return;
    hostCompositeStale_ = false;
    // Mark only host dirtyPending_ (not viewportDirtyPending_) so Navigator/picker readbacks
    // never force the native viewport to re-composite the whole canvas.
    if (width_ > 0 && height_ > 0) {
        const int tx1 = tileOf(width_ - 1) + 1;
        const int ty1 = tileOf(height_ - 1) + 1;
        for (int ty = 0; ty < ty1; ++ty) {
            for (int tx = 0; tx < tx1; ++tx) {
                const uint64_t key = tileKey(tx, ty);
                if (dirtyPendingKeys_.insert(key).second)
                    dirtyPending_.push_back(TileCoord{tx, ty});
            }
        }
    }
    recomposite();
}

bool Document::commitGpuResidentStroke(int layerIndex, const VulkanStrokePool* strokePool,
                                       uint32_t color, bool erase,
                                       const float* inks) {
    if (!gpuCompositing_ || !strokePool || inks != nullptr || surfaceOpen_ || hasSelection_) return false;
    if (layerIndex < 0 || layerIndex >= count()) return false;
    if (isLayerEffectivelyLocked(layerIndex)) return false;
    Layer& target = layers_[(size_t)layerIndex];
    if ((target.hasMask && target.editingMask) || target.alphaLock || target.kind == LayerKind::Correction)
        return false;
    auto* rgba8 = std::get_if<TileGrid<4, uint8_t>>(&target.pixels.data());
    if (!rgba8 || target.id == 0) return false;

    VulkanLayerCompositor* comp = gpuCompositor();
    if (!comp) return false;

    std::vector<TileCoord> touchedCoords;
    if (!comp->collectResidentStrokeTiles(strokePool, touchedCoords) || touchedCoords.empty()) {
        return false;
    }

    // If any of these tiles already hold an un-synced prior GPU commit on this layer,
    // lazily pull ONLY those overlapping tiles so undo captures their exact pre-stroke state.
    std::vector<uint64_t> touchedKeys;
    touchedKeys.reserve(touchedCoords.size());
    for (const TileCoord& tc : touchedCoords) {
        touchedKeys.push_back(tileKey(tc.x, tc.y));
    }
    if (comp->hasGpuAheadTiles(target.id)) {
        comp->syncLayerTilesToHost(target.id, touchedKeys, *rgba8);
    }

    std::vector<TileCoord> committedCoords;
    if (!comp->commitResidentStroke(strokePool, target.id, *rgba8, color, erase, committedCoords)) {
        return false;
    }

    if (!committedCoords.empty()) {
        // Capture exact before-state from host tiles (commitResidentStroke only wrote VRAM).
        TileEdit edit;
        edit.layer = layerIndex;
        edit.tiles.reserve(committedCoords.size());
        for (const TileCoord& tc : committedCoords) {
            edit.tiles.push_back(captureTile(target.pixels, tileKey(tc.x, tc.y)));
            markDirty(tc.x * kTileSize, tc.y * kTileSize,
                      std::min((tc.x + 1) * kTileSize, width_),
                      std::min((tc.y + 1) * kTileSize, height_));
        }
        pushStep(std::move(edit));
    }
    return true;
}

bool Document::tryGpuRecomposite() {
    if (!canUseGpuCompositor()) return false;
    auto* rgba8 = std::get_if<TileGrid<4, uint8_t>>(&composite_.data());
    if (!rgba8) return false;
    VulkanLayerCompositor* comp = gpuCompositor();
    if (!comp) return false;
    const StrokePreview* preview = previews_.empty() ? nullptr : &previews_[0];
    return comp->compositeTiles(layers_, dirtyPending_, preview, *rgba8, /*readbackToHost=*/true);
}

void Document::recomposite() {
    if (dirtyPending_.empty() || !composite_.valid()) return;

    if (tryGpuRecomposite()) {
        for (const TileCoord& c : dirtyPending_) {
            dirtyTiles_.push_back(c);
        }
        dirtyPending_.clear();
        dirtyPendingKeys_.clear();
        return;
    }

    // Ensure CPU recomposite always sees any lazily committed VRAM layer tiles.
    syncAllGpuLayersToHost();

    // Hoist composite program once and parallelize across hardware cores on multi-tile batches.
    buildCompositeProgram(layers_, compositeOps_);
    const size_t n = dirtyPending_.size();
    if (n >= 8) {
        std::vector<uint8_t> isZero(n, 1u);
        std::visit(
            [&](auto& grid) {
                using Grid = std::decay_t<decltype(grid)>;
                using T = typename Grid::Channel;
                std::vector<T*> outPtrs(n, nullptr);
                const bool hasPreviews = !previews_.empty();
                for (size_t i = 0; i < n; ++i) {
                    const TileCoord c = dirtyPending_[i];
                    if (c.x < 0 || c.y < 0 || c.x * kTileSize >= width_ || c.y * kTileSize >= height_)
                        continue;
                    bool anySource = hasPreviews;
                    if (!anySource) {
                        for (const Layer& l : layers_) {
                            if (!l.visible || l.opacity <= 0.0f || l.isFolder() || l.kind == LayerKind::Correction)
                                continue;
                            if (const Grid* lg = std::get_if<Grid>(&l.pixels.data())) {
                                if (lg->tile(c.x, c.y) != nullptr) {
                                    anySource = true;
                                    break;
                                }
                            }
                        }
                    }
                    if (!anySource) {
                        grid.dropTile(c.x, c.y);
                    } else {
                        outPtrs[i] = grid.ensureTile(c.x, c.y).data();
                    }
                }
                PaintThreadPool::instance().parallelFor(n, 4, [&](size_t i) {
                    if (!outPtrs[i]) return;
                    bool zeroTile = true;
                    recompositeTileToPtr<Grid>(dirtyPending_[i], compositeOps_, outPtrs[i], zeroTile);
                    isZero[i] = zeroTile ? 1u : 0u;
                });
                for (size_t i = 0; i < n; ++i) {
                    if (outPtrs[i] && isZero[i]) {
                        grid.dropTile(dirtyPending_[i].x, dirtyPending_[i].y);
                    }
                }
            },
            composite_.data());
        for (const TileCoord& c : dirtyPending_) dirtyTiles_.push_back(c);
    } else {
        for (const TileCoord& c : dirtyPending_) {
            std::visit(
                [&](auto& grid) {
                    using Grid = std::decay_t<decltype(grid)>;
                    recompositeTileAt<Grid>(c, grid, &compositeOps_);
                },
                composite_.data());
            dirtyTiles_.push_back(c);
        }
    }
    dirtyPending_.clear();
    dirtyPendingKeys_.clear();
}

std::vector<TileCoord> Document::takeDirtyTiles() {
    std::vector<TileCoord> out = std::move(dirtyTiles_);
    dirtyTiles_.clear();
    return out;
}

uint32_t Document::sampleActiveLayer8(float x, float y, float radius) const {
    if (active_ < 0 || active_ >= static_cast<int>(layers_.size())) return 0u;
    const Layer& layer = layers_[static_cast<size_t>(active_)];
    if (layer.isFolder()) return 0u;

    const float r = std::max(1.0f, radius * 0.45f);
    const int pts[5][2] = {
        { static_cast<int>(std::lround(x)), static_cast<int>(std::lround(y)) },
        { static_cast<int>(std::lround(x + r)), static_cast<int>(std::lround(y)) },
        { static_cast<int>(std::lround(x - r)), static_cast<int>(std::lround(y)) },
        { static_cast<int>(std::lround(x)), static_cast<int>(std::lround(y + r)) },
        { static_cast<int>(std::lround(x)), static_cast<int>(std::lround(y - r)) }
    };

    float sumR = 0.0f, sumG = 0.0f, sumB = 0.0f, sumA = 0.0f;
    float weight = 0.0f;

    std::visit(
        [&](const auto& grid) {
            using Grid = std::decay_t<decltype(grid)>;
            using T = typename Grid::Channel;
            constexpr int BPP = Grid::kChannels;
            for (int i = 0; i < 5; ++i) {
                const T* p = grid.at(pts[i][0], pts[i][1]);
                if (!p) continue;
                const float w = (i == 0) ? 2.0f : 1.0f;
                if constexpr (BPP == 4) {
                    const float a = ChannelOps<T>::toFloat(p[3]);
                    sumA += a * w;
                    if (a > 1e-4f) {
                        sumR += ChannelOps<T>::toFloat(p[0]) * a * w;
                        sumG += ChannelOps<T>::toFloat(p[1]) * a * w;
                        sumB += ChannelOps<T>::toFloat(p[2]) * a * w;
                    }
                } else {
                    const float a = ChannelOps<T>::toFloat(p[4]);
                    sumA += a * w;
                    if (a > 1e-4f) {
                        const float c = ChannelOps<T>::toFloat(p[0]);
                        const float m = ChannelOps<T>::toFloat(p[1]);
                        const float y = ChannelOps<T>::toFloat(p[2]);
                        const float k = ChannelOps<T>::toFloat(p[3]);
                        sumR += (1.0f - c) * (1.0f - k) * a * w;
                        sumG += (1.0f - m) * (1.0f - k) * a * w;
                        sumB += (1.0f - y) * (1.0f - k) * a * w;
                    }
                }
                weight += w;
            }
        },
        layer.pixels.data());

    if (weight <= 0.0f || sumA <= 1e-4f) return 0u;
    const float avgA = std::clamp(sumA / weight, 0.0f, 1.0f);
    const float avgR = std::clamp(sumR / sumA, 0.0f, 1.0f);
    const float avgG = std::clamp(sumG / sumA, 0.0f, 1.0f);
    const float avgB = std::clamp(sumB / sumA, 0.0f, 1.0f);
    return static_cast<uint32_t>(std::lround(avgR * 255.0f)) |
           (static_cast<uint32_t>(std::lround(avgG * 255.0f)) << 8) |
           (static_cast<uint32_t>(std::lround(avgB * 255.0f)) << 16) |
           (static_cast<uint32_t>(std::lround(avgA * 255.0f)) << 24);
}

uint32_t Document::sampleActiveLayerMix(float x, float y, float radius, float hardness,
                                        int blurRadius, float extension) const {
    if (active_ < 0 || active_ >= static_cast<int>(layers_.size())) return 0u;
    const Layer &layer = layers_[static_cast<size_t>(active_)];
    if (layer.isFolder()) return 0u;

    // The footprint: the dab's reach, which a hard tip widens and a soft one narrows.
    const float reach = std::max(1.0f, radius) * (1.5f - 0.5f * std::clamp(hardness, 0.0f, 1.0f));
    const int side = static_cast<int>(std::ceil(2.0f * reach)) + 5;
    const int half = side / 2;
    const int x0 = static_cast<int>(std::floor(x)) - half;
    const int y0 = static_cast<int>(std::floor(y)) - half;

    // The patch, premultiplied: four floats a pixel.
    std::vector<float> patch(static_cast<size_t>(side) * side * 4, 0.0f);
    std::visit(
        [&](const auto &grid) {
            using Grid = std::decay_t<decltype(grid)>;
            using T = typename Grid::Channel;
            constexpr int BPP = Grid::kChannels;
            for (int j = 0; j < side; ++j) {
                for (int i = 0; i < side; ++i) {
                    const T *p = grid.at(x0 + i, y0 + j);
                    if (!p) continue;
                    float cr, cg, cb, a;
                    if constexpr (BPP == 4) {
                        a = ChannelOps<T>::toFloat(p[3]);
                        cr = ChannelOps<T>::toFloat(p[0]);
                        cg = ChannelOps<T>::toFloat(p[1]);
                        cb = ChannelOps<T>::toFloat(p[2]);
                    } else {
                        a = ChannelOps<T>::toFloat(p[4]);
                        const float c = ChannelOps<T>::toFloat(p[0]);
                        const float m = ChannelOps<T>::toFloat(p[1]);
                        const float yy = ChannelOps<T>::toFloat(p[2]);
                        const float k = ChannelOps<T>::toFloat(p[3]);
                        cr = (1.0f - c) * (1.0f - k);
                        cg = (1.0f - m) * (1.0f - k);
                        cb = (1.0f - yy) * (1.0f - k);
                    }
                    float *q = &patch[(static_cast<size_t>(j) * side + i) * 4];
                    q[0] = cr * a;
                    q[1] = cg * a;
                    q[2] = cb * a;
                    q[3] = a;
                }
            }
        },
        layer.pixels.data());

    // The blur: a box blur, horizontal then vertical, a sliding window of radius w. The
    // result is mixed back towards the sharp patch by the extension.
    const int w = std::min(blurRadius, half);
    if (w > 0 && extension < 1.0f) {
        std::vector<float> rowBlur(patch.size(), 0.0f);
        for (int j = 0; j < side; ++j) {
            for (int ch = 0; ch < 4; ++ch) {
                const float *row = &patch[(static_cast<size_t>(j) * side) * 4 + ch];
                float *dst = &rowBlur[(static_cast<size_t>(j) * side) * 4 + ch];
                int lo = 0, hi = std::min(side - 1, w);
                float sum = 0.0f;
                for (int k = lo; k <= hi; ++k) sum += row[static_cast<size_t>(k) * 4];
                for (int i = 0; i < side; ++i) {
                    dst[static_cast<size_t>(i) * 4] = sum / float(hi - lo + 1);
                    const int nextLo = std::max(0, i + 1 - w);
                    const int nextHi = std::min(side - 1, i + 1 + w);
                    while (lo < nextLo) { sum -= row[static_cast<size_t>(lo) * 4]; ++lo; }
                    while (hi < nextHi) { sum += row[static_cast<size_t>(++hi) * 4]; }
                }
            }
        }
        const float sharp = std::clamp(extension, 0.0f, 1.0f);
        const float soft = 1.0f - sharp;
        for (int i = 0; i < side; ++i) {
            for (int ch = 0; ch < 4; ++ch) {
                const float *col = &rowBlur[(static_cast<size_t>(i) * 4) + ch];
                const float *orig = &patch[(static_cast<size_t>(i) * 4) + ch];
                int lo = 0, hi = std::min(side - 1, w);
                float sum = 0.0f;
                for (int k = lo; k <= hi; ++k) sum += col[static_cast<size_t>(k) * side * 4];
                for (int j = 0; j < side; ++j) {
                    const float mean = sum / float(hi - lo + 1);
                    float &cell = patch[(static_cast<size_t>(j) * side + i) * 4 + ch];
                    cell = orig[static_cast<size_t>(j) * side * 4] * sharp + mean * soft;
                    const int nextLo = std::max(0, j + 1 - w);
                    const int nextHi = std::min(side - 1, j + 1 + w);
                    while (lo < nextLo) { sum -= col[static_cast<size_t>(lo) * side * 4]; ++lo; }
                    while (hi < nextHi) { sum += col[static_cast<size_t>(++hi) * side * 4]; }
                }
            }
        }
    }

    // The average: colour weighted by coverage, alpha as the share of the footprint.
    float sumA = 0.0f, sumR = 0.0f, sumG = 0.0f, sumB = 0.0f;
    for (size_t k = 0; k < static_cast<size_t>(side) * side; ++k) {
        sumR += patch[k * 4 + 0];
        sumG += patch[k * 4 + 1];
        sumB += patch[k * 4 + 2];
        sumA += patch[k * 4 + 3];
    }
    if (sumA <= 1e-4f) return 0u;
    const float avgA = std::clamp(sumA / float(side * side), 0.0f, 1.0f);
    const float avgR = std::clamp(sumR / sumA, 0.0f, 1.0f);
    const float avgG = std::clamp(sumG / sumA, 0.0f, 1.0f);
    const float avgB = std::clamp(sumB / sumA, 0.0f, 1.0f);
    return static_cast<uint32_t>(std::lround(avgR * 255.0f)) |
           (static_cast<uint32_t>(std::lround(avgG * 255.0f)) << 8) |
           (static_cast<uint32_t>(std::lround(avgB * 255.0f)) << 16) |
           (static_cast<uint32_t>(std::lround(avgA * 255.0f)) << 24);
}

bool Document::activeLayerPixel(int x, int y, float &r, float &g, float &b, float &a) const {
    if (active_ < 0 || active_ >= static_cast<int>(layers_.size())) return false;
    const Layer &layer = layers_[static_cast<size_t>(active_)];
    if (layer.isFolder()) return false;
    bool ok = false;
    std::visit(
        [&](const auto &grid) {
            using Grid = std::decay_t<decltype(grid)>;
            using T = typename Grid::Channel;
            const T *p = grid.at(x, y);
            if (!p) return;
            if constexpr (Grid::kChannels == 4) {
                a = ChannelOps<T>::toFloat(p[3]);
                r = ChannelOps<T>::toFloat(p[0]);
                g = ChannelOps<T>::toFloat(p[1]);
                b = ChannelOps<T>::toFloat(p[2]);
            } else {
                a = ChannelOps<T>::toFloat(p[4]);
                const float c = ChannelOps<T>::toFloat(p[0]);
                const float m = ChannelOps<T>::toFloat(p[1]);
                const float yv = ChannelOps<T>::toFloat(p[2]);
                const float k = ChannelOps<T>::toFloat(p[3]);
                r = (1.0f - c) * (1.0f - k);
                g = (1.0f - m) * (1.0f - k);
                b = (1.0f - yv) * (1.0f - k);
            }
            ok = true;
        },
        layer.pixels.data());
    return ok;
}

void Document::commitLiveColour(int layerIndex, const StrokeMask& mask,
                                const TileGrid<4, float>& colours, float alphaScale,
                                const float* inks, BlendMode blend) {
    (void)inks;
    if (layerIndex < 0 || layerIndex >= count()) return;
    if (isLayerEffectivelyLocked(layerIndex)) return;
    syncGpuLayerToHost(layerIndex);
    Layer& target = layers_[layerIndex];
    if (target.kind == LayerKind::Correction) return;
    if (target.hasMask && target.editingMask) return;

    const TileGrid<1, float>& coverage = mask.tiles();
    std::vector<uint64_t> dirty;
    dirty.reserve(coverage.tiles().size());
    for (const auto& entry : coverage.tiles()) {
        if (hasSelection_ && !selectionMask_.tile(keyTileX(entry.first), keyTileY(entry.first)))
            continue;
        dirty.push_back(entry.first);
    }
    if (dirty.empty()) return;

    const bool live = surfaceOpen_ && surfaceLayer_ == layerIndex;
    TileEdit local;
    local.layer = layerIndex;
    TileEdit& edit = live ? surfaceEdit_ : local;
    edit.layer = layerIndex;

    for (uint64_t key : dirty) {
        if (live && !surfaceCaptured_.insert(key).second) continue;
        edit.tiles.push_back(captureTile(target.pixels, key));
    }

    const TileGrid<1>* sel = hasSelection_ ? &selectionMask_ : nullptr;
    std::visit(
        [&](auto& grid) {
            using Grid = std::decay_t<decltype(grid)>;
            applyCoverageColour<Grid::kChannels, typename Grid::Channel>(
                grid, coverage, colours, alphaScale, blend, sel, target.alphaLock);
        },
        target.pixels.data());
    noteLayerTilesMutated(target.id, dirty);

    for (uint64_t key : dirty) {
        const int tx = keyTileX(key), ty = keyTileY(key);
        markDirty(tx * kTileSize, ty * kTileSize, std::min((tx + 1) * kTileSize, width_),
                  std::min((ty + 1) * kTileSize, height_));
    }
    if (!live) pushStep(std::move(local));
}

bool Document::layerReference(int index) const {
    if (index < 0 || index >= static_cast<int>(layers_.size())) return false;
    return layers_[static_cast<size_t>(index)].reference;
}

void Document::setLayerReference(int index, bool reference) {
    if (index < 0 || index >= static_cast<int>(layers_.size())) return;
    layers_[static_cast<size_t>(index)].reference = reference;
}

bool Document::layerLocked(int index) const {
    if (index < 0 || index >= static_cast<int>(layers_.size())) return false;
    return layers_[static_cast<size_t>(index)].locked;
}

bool Document::isLayerEffectivelyLocked(int index) const {
    if (index < 0 || index >= static_cast<int>(layers_.size())) return false;
    const Layer& layer = layers_[static_cast<size_t>(index)];
    if (layer.locked) return true;
    uint64_t pid = layer.parentId;
    int guard = count();
    while (pid != 0 && guard-- > 0) {
        const int pIdx = findLayerById(pid);
        if (pIdx < 0) break;
        if (layers_[static_cast<size_t>(pIdx)].locked) return true;
        pid = layers_[static_cast<size_t>(pIdx)].parentId;
    }
    return false;
}

void Document::setLayerLocked(int index, bool locked) {
    if (index < 0 || index >= count()) return;
    if (layers_[static_cast<size_t>(index)].locked == locked) return;

    LayerEdit edit;
    edit.kind = LayerEdit::Kind::Lock;
    edit.index = index;
    edit.locked = layers_[static_cast<size_t>(index)].locked;
    layers_[static_cast<size_t>(index)].locked = locked;
    pushStep(std::move(edit));
}

int Document::duplicateLayer(int index) {
    if (index < 0 || index >= count()) return -1;
    if (transform_) commitTransform();
    if (liquify_) endLiquify();
    syncAllGpuLayersToHost();

    const int start = subtreeStart(index);
    const int subCount = index - start + 1;

    std::vector<std::pair<uint64_t, uint64_t>> idMap;
    idMap.reserve(static_cast<size_t>(subCount));
    std::vector<Layer> clones;
    clones.reserve(static_cast<size_t>(subCount));

    for (int i = start; i <= index; ++i) {
        const Layer& src = layers_[static_cast<size_t>(i)];
        const uint64_t newId = ++nextLayerId_;
        idMap.emplace_back(src.id, newId);
    }

    const auto remapParent = [&](uint64_t oldPid, bool isRoot) -> uint64_t {
        if (isRoot || oldPid == 0) return oldPid;
        for (const auto& kv : idMap) {
            if (kv.first == oldPid) return kv.second;
        }
        return oldPid;
    };

    for (int k = 0; k < subCount; ++k) {
        const Layer& src = layers_[static_cast<size_t>(start + k)];
        const bool isRoot = (start + k == index);
        Layer copy = src;
        copy.id = idMap[static_cast<size_t>(k)].second;
        copy.parentId = remapParent(src.parentId, isRoot);
        if (isRoot) {
            copy.name = src.name + " Copy";
        }
        clones.push_back(std::move(copy));
    }

    const int insertPos = index + 1;
    layers_.insert(layers_.begin() + insertPos,
                   std::make_move_iterator(clones.begin()),
                   std::make_move_iterator(clones.end()));

    LayerEdit edit;
    edit.kind = LayerEdit::Kind::Add;
    edit.index = insertPos;
    edit.count = subCount;
    pushStep(std::move(edit));

    active_ = insertPos + subCount - 1;
    markDirtyFrom(insertPos);
    return active_;
}

bool Document::canMergeDown(int index) const {
    if (index <= 0 || index >= count()) return false;
    const Layer& upper = layers_[static_cast<size_t>(index)];
    const Layer& lower = layers_[static_cast<size_t>(index - 1)];
    if (upper.isFolder() || lower.isFolder()) return false;
    if (upper.parentId != lower.parentId) return false;
    if (isLayerEffectivelyLocked(index) || isLayerEffectivelyLocked(index - 1)) return false;
    return true;
}

bool Document::mergeDown(int index) {
    if (!canMergeDown(index)) return false;
    if (transform_) commitTransform();
    if (liquify_) endLiquify();
    syncAllGpuLayersToHost();

    StackReplaceEdit edit;
    edit.layers = layers_;
    edit.active = active_;

    const Layer upper = layers_[static_cast<size_t>(index)];
    Layer& lower = layers_[static_cast<size_t>(index - 1)];

    if (upper.visible && upper.opacity > 0.0f) {
        std::visit(
            [&](auto& dstGrid) {
                using Grid = std::decay_t<decltype(dstGrid)>;
                using T = typename Grid::Channel;
                constexpr int BPP = Grid::kChannels;
                constexpr int C = BPP - 1;

                const auto* srcGrid = std::get_if<Grid>(&upper.pixels.data());
                if (!srcGrid) return;

                std::unordered_set<uint64_t> keys;
                for (const auto& kv : srcGrid->tiles()) keys.insert(kv.first);
                for (const auto& kv : dstGrid.tiles()) keys.insert(kv.first);

                for (uint64_t key : keys) {
                    const int tx = keyTileX(key);
                    const int ty = keyTileY(key);
                    const auto* srcTile = srcGrid->tile(tx, ty);
                    if (!srcTile) continue;
                    const auto* upperMaskGrid = (upper.hasMask && upper.maskEnabled)
                                                    ? std::get_if<TileGrid<1, T>>(&upper.mask.data())
                                                    : nullptr;
                    const auto* upperMaskTile = upperMaskGrid ? upperMaskGrid->tile(tx, ty) : nullptr;

                    auto& dstTile = dstGrid.ensureTile(tx, ty);
                    const T* srcPtr = srcTile->data();
                    T* dstPtr = dstTile.data();

                    for (int p = 0; p < kTileSize * kTileSize; ++p) {
                        const size_t off = static_cast<size_t>(p) * BPP;
                        float sColor[C] = {};
                        float sa = 0.0f;
                        loadPixel<BPP, T>(srcPtr + off, sColor, sa);
                        const float maskFactor = (upper.hasMask && upper.maskEnabled)
                                                     ? (upperMaskTile ? ChannelOps<T>::toFloat((*upperMaskTile)[p])
                                                                      : upper.maskDefault)
                                                     : 1.0f;
                        sa *= upper.opacity * maskFactor;
                        if (sa <= 0.0f) continue;

                        float dColor[C] = {};
                        float da = 0.0f;
                        loadPixel<BPP, T>(dstPtr + off, dColor, da);
                        float acc[C] = {};
                        for (int c = 0; c < C; ++c) acc[c] = dColor[c] * da;

                        compositeLayer<C>(acc, da, sColor, sa, upper.blend, upper.clipped);

                        if (da > 0.0f) {
                            const float invA = 1.0f / da;
                            for (int c = 0; c < C; ++c)
                                dstPtr[off + c] = ChannelOps<T>::fromFloat(std::clamp(acc[c] * invA, 0.0f, 1.0f));
                            dstPtr[off + C] = ChannelOps<T>::fromFloat(std::clamp(da, 0.0f, 1.0f));
                        } else {
                            for (int c = 0; c < BPP; ++c) dstPtr[off + c] = ChannelOps<T>::fromFloat(0.0f);
                        }
                    }
                }
            },
            lower.pixels.data());
    }

    layers_.erase(layers_.begin() + index);
    active_ = index - 1;
    pushStep(std::move(edit));
    if (gpuCompositor_) gpuCompositor_->invalidateAll();
    markAllDirty();
    return true;
}

bool Document::mergeVisible() {
    if (count() <= 0 || width_ <= 0 || height_ <= 0) return false;
    if (transform_) commitTransform();
    if (liquify_) endLiquify();

    const auto isEffectivelyVisible = [&](int idx) -> bool {
        if (!layers_[static_cast<size_t>(idx)].visible) return false;
        uint64_t pid = layers_[static_cast<size_t>(idx)].parentId;
        int guard = count();
        while (pid != 0 && guard-- > 0) {
            const int pIdx = findLayerById(pid);
            if (pIdx < 0) break;
            if (!layers_[static_cast<size_t>(pIdx)].visible) return false;
            pid = layers_[static_cast<size_t>(pIdx)].parentId;
        }
        return true;
    };

    int visibleCount = 0;
    for (int i = 0; i < count(); ++i) {
        if (isEffectivelyVisible(i)) ++visibleCount;
    }
    if (visibleCount == 0) return false;

    ensureHostComposite();
    recomposite();

    StackReplaceEdit edit;
    edit.layers = layers_;
    edit.active = active_;

    Layer merged;
    merged.id = ++nextLayerId_;
    merged.name = "Merged";
    merged.pixels = composite_;
    merged.visible = true;
    merged.opacity = 1.0f;
    merged.blend = BlendMode::Normal;

    std::vector<Layer> nextLayers;
    nextLayers.reserve(layers_.size());
    for (int i = 0; i < count(); ++i) {
        if (!isEffectivelyVisible(i)) {
            nextLayers.push_back(std::move(layers_[static_cast<size_t>(i)]));
        }
    }
    // Clear orphaned parentIds if a hidden child's parent folder was visible and merged away.
    for (Layer& l : nextLayers) {
        if (l.parentId != 0) {
            bool found = false;
            for (const Layer& cand : nextLayers) {
                if (cand.id == l.parentId) { found = true; break; }
            }
            if (!found) l.parentId = 0;
        }
    }

    nextLayers.push_back(std::move(merged));
    layers_ = std::move(nextLayers);
    active_ = static_cast<int>(layers_.size()) - 1;

    pushStep(std::move(edit));
    if (gpuCompositor_) gpuCompositor_->invalidateAll();
    markAllDirty();
    return true;
}

bool Document::flattenImage() {
    if (count() <= 0 || width_ <= 0 || height_ <= 0) return false;
    if (transform_) commitTransform();
    if (liquify_) endLiquify();

    ensureHostComposite();
    recomposite();

    StackReplaceEdit edit;
    edit.layers = layers_;
    edit.active = active_;

    Layer flat;
    flat.id = ++nextLayerId_;
    flat.name = "Background";
    flat.pixels = composite_;
    flat.visible = true;
    flat.opacity = 1.0f;
    flat.blend = BlendMode::Normal;

    layers_.clear();
    layers_.push_back(std::move(flat));
    active_ = 0;

    pushStep(std::move(edit));
    if (gpuCompositor_) gpuCompositor_->invalidateAll();
    markAllDirty();
    return true;
}

bool Document::anyActiveLayerMask() const {
    for (const Layer& l : layers_) {
        if (l.hasMask && l.maskEnabled) return true;
    }
    return false;
}

bool Document::anyActiveCorrectionLayer() const {
    for (const Layer& l : layers_) {
        if (l.visible && l.kind == LayerKind::Correction && l.correction.kind != CorrectionKind::None)
            return true;
    }
    return false;
}

bool Document::layerAlphaLock(int index) const {
    if (index < 0 || index >= count()) return false;
    return layers_[static_cast<size_t>(index)].alphaLock;
}

void Document::setLayerAlphaLock(int index, bool alphaLock) {
    if (index < 0 || index >= count()) return;
    if (layers_[static_cast<size_t>(index)].alphaLock == alphaLock) return;

    LayerEdit edit;
    edit.kind = LayerEdit::Kind::AlphaLock;
    edit.index = index;
    edit.alphaLock = layers_[static_cast<size_t>(index)].alphaLock;
    layers_[static_cast<size_t>(index)].alphaLock = alphaLock;
    pushStep(std::move(edit));
}

int Document::addCorrectionLayer(CorrectionKind kind, const CorrectionParams& params, const std::string& name) {
    if (!valid() || kind == CorrectionKind::None) return -1;
    if (transform_) commitTransform();
    if (liquify_) endLiquify();
    syncAllGpuLayersToHost();

    Layer l;
    l.id = ++nextLayerId_;
    l.kind = LayerKind::Correction;
    l.correction = params;
    l.correction.kind = kind;
    if (!name.empty()) {
        l.name = name;
    } else {
        switch (kind) {
        case CorrectionKind::HueSaturation: l.name = "Hue / Saturation / Luminosity"; break;
        case CorrectionKind::BrightnessContrast: l.name = "Brightness / Contrast"; break;
        case CorrectionKind::Levels: l.name = "Level Correction"; break;
        case CorrectionKind::Invert: l.name = "Reverse Gradient"; break;
        default: l.name = "Correction Layer"; break;
        }
    }
    l.pixels = makeBuffer(format_);
    l.pixels.resize(width_, height_);

    int index = 0;
    uint64_t parentId = 0;
    if (const Layer* act = active()) {
        if (act->isFolder()) {
            index = active_;
            parentId = act->id;
        } else {
            index = active_ + 1;
            parentId = act->parentId;
        }
    } else {
        index = count();
    }
    l.parentId = parentId;

    // If a selection is active, attach a Layer Mask initialized from the selection (CSP / PS style)!
    if (hasSelection_) {
        l.hasMask = true;
        l.maskEnabled = true;
        l.editingMask = true;
        l.mask = makeMaskBuffer(format_);
        l.mask.resize(width_, height_);
        l.maskDefault = 0.0f;
        std::visit(
            [&](auto& maskGrid) {
                using MT = typename std::decay_t<decltype(maskGrid)>::Channel;
                for (const auto& entry : selectionMask_.tiles()) {
                    const int tx = keyTileX(entry.first);
                    const int ty = keyTileY(entry.first);
                    auto& dstTile = maskGrid.ensureTile(tx, ty);
                    const uint8_t* src = entry.second.data();
                    MT* dst = dstTile.data();
                    for (int i = 0; i < kTileSize * kTileSize; ++i) {
                        dst[i] = ChannelOps<MT>::fromFloat(static_cast<float>(src[i]) / 255.0f);
                    }
                }
            },
            l.mask.data());
        clearSelection();
    }

    layers_.insert(layers_.begin() + index, std::move(l));
    LayerEdit edit;
    edit.kind = LayerEdit::Kind::Add;
    edit.index = index;
    edit.count = 1;
    pushStep(std::move(edit));
    active_ = index;

    if (gpuCompositor_) gpuCompositor_->invalidateAll();
    markAllDirty();
    return active_;
}

CorrectionParams Document::layerCorrectionParams(int index) const {
    if (index < 0 || index >= count()) return {};
    return layers_[static_cast<size_t>(index)].correction;
}

void Document::setLayerCorrectionParams(int index, const CorrectionParams& params, bool recordUndo) {
    if (index < 0 || index >= count()) return;
    Layer& l = layers_[static_cast<size_t>(index)];
    if (l.kind != LayerKind::Correction) return;

    if (recordUndo) {
        LayerEdit edit;
        edit.kind = LayerEdit::Kind::Correction;
        edit.index = index;
        edit.correction = l.correction;
        l.correction = params;
        pushStep(std::move(edit));
    } else {
        l.correction = params;
    }

    if (gpuCompositor_) gpuCompositor_->invalidateAll();
    markDirty(0, 0, width_, height_);
}

bool Document::layerHasMask(int index) const {
    if (index < 0 || index >= count()) return false;
    return layers_[static_cast<size_t>(index)].hasMask;
}

bool Document::layerMaskEnabled(int index) const {
    if (index < 0 || index >= count()) return false;
    return layers_[static_cast<size_t>(index)].maskEnabled;
}

bool Document::layerEditingMask(int index) const {
    if (index < 0 || index >= count()) return false;
    const Layer& l = layers_[static_cast<size_t>(index)];
    return l.hasMask && l.editingMask;
}

bool Document::createLayerMask(int index, bool hideAll) {
    if (index < 0 || index >= count()) return false;
    if (layers_[static_cast<size_t>(index)].isFolder()) return false;
    if (layers_[static_cast<size_t>(index)].hasMask) return false;
    if (transform_) commitTransform();
    if (liquify_) endLiquify();
    syncAllGpuLayersToHost();

    StackReplaceEdit edit;
    edit.layers = layers_;
    edit.active = active_;

    Layer& l = layers_[static_cast<size_t>(index)];
    l.hasMask = true;
    l.maskEnabled = true;
    l.editingMask = true;
    l.mask = makeMaskBuffer(format_);
    l.mask.resize(width_, height_);

    if (hasSelection_ && !hideAll) {
        // Photoshop / CSP: create mask from active selection (white inside, black outside)
        // at the document's native channel depth.
        l.maskDefault = 0.0f;
        std::visit(
            [&](auto& maskGrid) {
                using MT = typename std::decay_t<decltype(maskGrid)>::Channel;
                for (const auto& entry : selectionMask_.tiles()) {
                    const int tx = keyTileX(entry.first);
                    const int ty = keyTileY(entry.first);
                    auto& dstTile = maskGrid.ensureTile(tx, ty);
                    const uint8_t* src = entry.second.data();
                    MT* dst = dstTile.data();
                    for (int i = 0; i < kTileSize * kTileSize; ++i) {
                        dst[i] = ChannelOps<MT>::fromFloat(static_cast<float>(src[i]) / 255.0f);
                    }
                }
            },
            l.mask.data());
        clearSelection();
    } else {
        l.maskDefault = hideAll ? 0.0f : 1.0f;
    }

    pushStep(std::move(edit));
    noteAllLayersMutated();
    markDirtyClipChain(index);
    return true;
}

bool Document::deleteLayerMask(int index) {
    if (index < 0 || index >= count()) return false;
    if (!layers_[static_cast<size_t>(index)].hasMask) return false;
    if (isLayerEffectivelyLocked(index)) return false;
    syncAllGpuLayersToHost();

    StackReplaceEdit edit;
    edit.layers = layers_;
    edit.active = active_;

    Layer& l = layers_[static_cast<size_t>(index)];
    l.hasMask = false;
    l.maskEnabled = true;
    l.editingMask = false;
    l.maskDefault = 1.0f;
    l.mask.clear();

    pushStep(std::move(edit));
    noteAllLayersMutated();
    markDirtyClipChain(index);
    return true;
}

bool Document::applyLayerMask(int index) {
    if (index < 0 || index >= count()) return false;
    if (!layers_[static_cast<size_t>(index)].hasMask) return false;
    if (isLayerEffectivelyLocked(index)) return false;
    if (transform_) commitTransform();
    if (liquify_) endLiquify();
    syncAllGpuLayersToHost();

    StackReplaceEdit edit;
    edit.layers = layers_;
    edit.active = active_;

    Layer& l = layers_[static_cast<size_t>(index)];
    if (l.maskEnabled) {
        std::visit(
            [&](auto& grid) {
                using Grid = std::decay_t<decltype(grid)>;
                using T = typename Grid::Channel;
                constexpr int BPP = Grid::kChannels;
                constexpr int AlphaIdx = BPP - 1;

                std::vector<uint64_t> keys;
                keys.reserve(grid.tiles().size());
                for (const auto& kv : grid.tiles()) keys.push_back(kv.first);

                const auto* maskGrid = std::get_if<TileGrid<1, T>>(&l.mask.data());
                for (uint64_t key : keys) {
                    const int tx = keyTileX(key);
                    const int ty = keyTileY(key);
                    auto* tile = grid.tile(tx, ty);
                    if (!tile) continue;
                    const auto* maskTile = maskGrid ? maskGrid->tile(tx, ty) : nullptr;
                    T* data = tile->data();
                    for (int p = 0; p < kTileSize * kTileSize; ++p) {
                        const float m = maskTile ? ChannelOps<T>::toFloat((*maskTile)[p]) : l.maskDefault;
                        const size_t off = static_cast<size_t>(p) * BPP;
                        const float a = ChannelOps<T>::toFloat(data[off + AlphaIdx]) * m;
                        data[off + AlphaIdx] = ChannelOps<T>::fromFloat(std::clamp(a, 0.0f, 1.0f));
                        if (a <= 0.0f) {
                            for (int c = 0; c < BPP; ++c) data[off + c] = ChannelOps<T>::fromFloat(0.0f);
                        }
                    }
                    if (Grid::tileIsZero(*tile)) grid.dropTile(tx, ty);
                }
            },
            l.pixels.data());
    }

    l.hasMask = false;
    l.maskEnabled = true;
    l.editingMask = false;
    l.maskDefault = 1.0f;
    l.mask.clear();

    pushStep(std::move(edit));
    noteAllLayersMutated();
    markDirtyClipChain(index);
    return true;
}

bool Document::invertLayerMask(int index) {
    if (index < 0 || index >= count()) return false;
    if (!layers_[static_cast<size_t>(index)].hasMask) return false;
    if (isLayerEffectivelyLocked(index)) return false;
    syncAllGpuLayersToHost();

    StackReplaceEdit edit;
    edit.layers = layers_;
    edit.active = active_;

    Layer& l = layers_[static_cast<size_t>(index)];
    l.maskDefault = 1.0f - l.maskDefault;
    std::visit(
        [](auto& maskGrid) {
            using MT = typename std::decay_t<decltype(maskGrid)>::Channel;
            for (auto& entry : maskGrid.tiles()) {
                MT* d = entry.second.data();
                for (int i = 0; i < kTileSize * kTileSize; ++i) {
                    d[i] = ChannelOps<MT>::fromFloat(std::clamp(1.0f - ChannelOps<MT>::toFloat(d[i]), 0.0f, 1.0f));
                }
            }
        },
        l.mask.data());

    pushStep(std::move(edit));
    noteAllLayersMutated();
    markDirtyClipChain(index);
    return true;
}

void Document::setLayerMaskEnabled(int index, bool enabled) {
    if (index < 0 || index >= count()) return;
    Layer& l = layers_[static_cast<size_t>(index)];
    if (!l.hasMask || l.maskEnabled == enabled) return;
    syncAllGpuLayersToHost();

    StackReplaceEdit edit;
    edit.layers = layers_;
    edit.active = active_;

    l.maskEnabled = enabled;
    pushStep(std::move(edit));
    if (gpuCompositor_) gpuCompositor_->invalidateAll();
    markDirtyClipChain(index);
}

void Document::setLayerEditingMask(int index, bool editing) {
    if (index < 0 || index >= count()) return;
    Layer& l = layers_[static_cast<size_t>(index)];
    l.editingMask = l.hasMask && editing;
}

bool Document::buildReferenceBarrierMask(int startX, int startY, int tolerance,
                                         TileGrid<1>& outAllowed) const {
    if (startX < 0 || startY < 0 || startX >= width_ || startY >= height_) return false;

    std::vector<int> refIndices;
    for (int i = 0; i < static_cast<int>(layers_.size()); ++i) {
        const Layer& l = layers_[static_cast<size_t>(i)];
        if (l.visible && !l.isFolder() && l.reference)
            refIndices.push_back(i);
    }
    if (refIndices.empty()) return false;

    // Barrier alpha threshold: higher tolerance treats faint pixels as passable.
    const float alphaThreshold = std::clamp(0.15f + (float(std::clamp(tolerance, 0, 255)) / 255.0f) * 0.70f,
                                            0.05f, 0.95f);

    const auto isWall = [&](int x, int y) -> bool {
        for (int idx : refIndices) {
            const Layer& l = layers_[static_cast<size_t>(idx)];
            float a = 0.0f;
            std::visit(
                [&](const auto& grid) {
                    using Grid = std::decay_t<decltype(grid)>;
                    using T = typename Grid::Channel;
                    constexpr int BPP = Grid::kChannels;
                    if (const T* p = grid.at(x, y))
                        a = ChannelOps<T>::toFloat(p[BPP - 1]);
                },
                l.pixels.data());
            if (a >= alphaThreshold) return true;
        }
        return false;
    };

    outAllowed.resize(width_, height_);
    if (isWall(startX, startY)) {
        // Started directly on a reference line: allow painting on lines only if desired;
        // returning false falls back to unrestricted stroke.
        return false;
    }

    // Fast scanline flood-fill over canvas bounds to mark reachable non-wall pixels.
    std::vector<uint8_t> visited(static_cast<size_t>(width_) * static_cast<size_t>(height_), 0);
    std::vector<std::pair<int, int>> stack;
    stack.reserve(1024);
    stack.emplace_back(startX, startY);

    while (!stack.empty()) {
        auto [sx, sy] = stack.back();
        stack.pop_back();
        if (sy < 0 || sy >= height_) continue;
        int lx = sx;
        while (lx > 0 && !visited[size_t(sy) * size_t(width_) + size_t(lx - 1)] && !isWall(lx - 1, sy))
            --lx;
        int rx = sx;
        while (rx + 1 < width_ && !visited[size_t(sy) * size_t(width_) + size_t(rx + 1)] && !isWall(rx + 1, sy))
            ++rx;

        bool spanUp = false, spanDown = false;
        for (int x = lx; x <= rx; ++x) {
            const size_t idx = size_t(sy) * size_t(width_) + size_t(x);
            if (visited[idx]) continue;
            visited[idx] = 1;
            outAllowed.setPixel(x, sy, 255u);

            if (sy > 0) {
                const bool passUp = !visited[size_t(sy - 1) * size_t(width_) + size_t(x)] && !isWall(x, sy - 1);
                if (!spanUp && passUp) {
                    stack.emplace_back(x, sy - 1);
                    spanUp = true;
                } else if (spanUp && !passUp) {
                    spanUp = false;
                }
            }
            if (sy + 1 < height_) {
                const bool passDown = !visited[size_t(sy + 1) * size_t(width_) + size_t(x)] && !isWall(x, sy + 1);
                if (!spanDown && passDown) {
                    stack.emplace_back(x, sy + 1);
                    spanDown = true;
                } else if (spanDown && !passDown) {
                    spanDown = false;
                }
            }
        }
    }
    return true;
}

void Document::eraseAllVisibleLayers(const StrokeMask& mask) {
    if (mask.bounds().empty()) return;
    for (int i = 0; i < static_cast<int>(layers_.size()); ++i) {
        if (layers_[static_cast<size_t>(i)].visible && !layers_[static_cast<size_t>(i)].isFolder() &&
            !isLayerEffectivelyLocked(i)) {
            commit(i, mask, 0u, true, nullptr);
        }
    }
}

uint32_t Document::compositePixel8(int x, int y) const {
    return std::visit(
        [&](const auto& grid) -> uint32_t {
            using Grid = std::decay_t<decltype(grid)>;
            using T = typename Grid::Channel;
            constexpr int BPP = Grid::kChannels;
            const T* p = grid.at(x, y);
            if (!p) return 0;                 // outside the canvas, or never painted
            if constexpr (BPP == 4) {
                return uint32_t(ChannelOps<T>::toInterface(p[0])) |
                       (uint32_t(ChannelOps<T>::toInterface(p[1])) << 8) |
                       (uint32_t(ChannelOps<T>::toInterface(p[2])) << 16) |
                       (uint32_t(ChannelOps<T>::toInterface(p[3])) << 24);
            } else {
                // A document of inks names a color by what the inks make, which is what
                // the interface is speaking when it picks one or compares a fill.
                float ink[4] = {0.0f, 0.0f, 0.0f, 0.0f};
                for (int i = 0; i < 4; ++i) ink[i] = ChannelOps<T>::toFloat(p[i]);
                float color[3] = {0.0f, 0.0f, 0.0f};
                cmykToRgb(ink, color);
                return uint32_t(ChannelOps<float>::toInterface(color[0])) |
                       (uint32_t(ChannelOps<float>::toInterface(color[1])) << 8) |
                       (uint32_t(ChannelOps<float>::toInterface(color[2])) << 16) |
                       (uint32_t(ChannelOps<T>::toInterface(p[BPP - 1])) << 24);
            }
        },
        composite_.data());
}

// The stroke in progress, keyed by its own mask: a stroke that publishes again replaces what
// it published, and a stroke that commits takes its own away without touching the others.
void Document::publish(const StrokePreview& preview) {
    for (StrokePreview& shown : previews_) {
        if (shown.mask == preview.mask) {
            shown = preview;
            return;
        }
    }
    previews_.push_back(preview);
}

void Document::dropPreview(const StrokeMask* mask) {
    previews_.erase(std::remove_if(previews_.begin(), previews_.end(),
                                   [mask](const StrokePreview& p) { return p.mask == mask; }),
                    previews_.end());
}

// The stroke is over: the coverage it was showing becomes the layer's, which is the same
// write and the same step of history the painter would have made by hand.
void Document::commit(int layer, const StrokeMask& mask, uint32_t color, bool erase,
                      const float* inks) {
    applyStroke(layer, mask, color, erase, inks);
}

// ---- Selection Mask (Rectangle Marquee + Freehand Lasso + Boolean Ops) ----

namespace {

void rasterizeRectMask(TileGrid<1>& out, int docW, int docH, int x, int y, int w, int h) {
    out.clear();
    out.resize(docW, docH);
    if (w <= 0 || h <= 0 || docW <= 0 || docH <= 0) return;

    const int x0 = std::clamp(x, 0, docW);
    const int y0 = std::clamp(y, 0, docH);
    const int x1 = std::clamp(x + w, 0, docW);
    const int y1 = std::clamp(y + h, 0, docH);
    if (x0 >= x1 || y0 >= y1) return;

    const int tx0 = x0 / kTileSize;
    const int tx1 = (x1 - 1) / kTileSize;
    const int ty0 = y0 / kTileSize;
    const int ty1 = (y1 - 1) / kTileSize;

    for (int ty = ty0; ty <= ty1; ++ty) {
        const int py0 = std::max(y0, ty * kTileSize);
        const int py1 = std::min(y1, (ty + 1) * kTileSize);
        for (int tx = tx0; tx <= tx1; ++tx) {
            const int px0 = std::max(x0, tx * kTileSize);
            const int px1 = std::min(x1, (tx + 1) * kTileSize);
            auto& tile = out.ensureTile(tx, ty);
            const int cols = px1 - px0;
            const int lx0 = px0 - tx * kTileSize;
            for (int py = py0; py < py1; ++py) {
                const int ly = py - ty * kTileSize;
                std::memset(tile.data() + static_cast<size_t>(ly) * kTileSize + lx0, 255,
                            static_cast<size_t>(cols));
            }
        }
    }
}

void rasterizeLassoMask(TileGrid<1>& out, int docW, int docH, const float* xyPoints, int pointCount) {
    out.clear();
    out.resize(docW, docH);
    if (!xyPoints || pointCount < 3 || docW <= 0 || docH <= 0) return;

    float minYf = xyPoints[1];
    float maxYf = xyPoints[1];
    for (int i = 1; i < pointCount; ++i) {
        const float py = xyPoints[i * 2 + 1];
        minYf = std::min(minYf, py);
        maxYf = std::max(maxYf, py);
    }

    const int yStart = std::clamp(static_cast<int>(std::floor(minYf)), 0, docH - 1);
    const int yEnd = std::clamp(static_cast<int>(std::ceil(maxYf)), 0, docH - 1);
    if (yStart > yEnd) return;

    std::vector<float> nodes;
    nodes.reserve(32);

    for (int y = yStart; y <= yEnd; ++y) {
        const float fy = static_cast<float>(y) + 0.5f;
        nodes.clear();

        int j = pointCount - 1;
        for (int i = 0; i < pointCount; ++i) {
            const float x0 = xyPoints[j * 2];
            const float y0 = xyPoints[j * 2 + 1];
            const float x1 = xyPoints[i * 2];
            const float y1 = xyPoints[i * 2 + 1];
            if ((y0 <= fy && y1 > fy) || (y1 <= fy && y0 > fy)) {
                const float t = (fy - y0) / (y1 - y0);
                nodes.push_back(x0 + t * (x1 - x0));
            }
            j = i;
        }

        if (nodes.size() < 2) continue;
        std::sort(nodes.begin(), nodes.end());

        const int ty = y / kTileSize;
        const int ly = y - ty * kTileSize;

        for (size_t k = 0; k + 1 < nodes.size(); k += 2) {
            const int x0 = std::clamp(static_cast<int>(std::ceil(nodes[k] - 0.5f)), 0, docW);
            const int x1 = std::clamp(static_cast<int>(std::floor(nodes[k + 1] - 0.5f)) + 1, 0, docW);
            if (x0 >= x1) continue;

            const int tx0 = x0 / kTileSize;
            const int tx1 = (x1 - 1) / kTileSize;
            for (int tx = tx0; tx <= tx1; ++tx) {
                const int px0 = std::max(x0, tx * kTileSize);
                const int px1 = std::min(x1, (tx + 1) * kTileSize);
                auto& tile = out.ensureTile(tx, ty);
                std::memset(tile.data() + static_cast<size_t>(ly) * kTileSize + (px0 - tx * kTileSize),
                            255, static_cast<size_t>(px1 - px0));
            }
        }
    }
}

bool combineSelectionMasks(TileGrid<1>& dst,
                           const TileGrid<1>& base, bool hasBase,
                           const TileGrid<1>& shape,
                           Document::SelectionOp op,
                           int docW, int docH) {
    TileGrid<1> result;
    result.resize(docW, docH);

    auto writeNonEmpty = [&](int tx, int ty, const std::array<uint8_t, kTileSize * kTileSize>& buf) {
        for (uint8_t v : buf) {
            if (v != 0u) {
                auto& t = result.ensureTile(tx, ty);
                std::memcpy(t.data(), buf.data(), buf.size());
                return;
            }
        }
    };

    if (op == Document::SelectionOp::Replace || !hasBase) {
        if (op == Document::SelectionOp::Subtract || (op == Document::SelectionOp::Intersect && !hasBase)) {
            dst.clear();
            dst.resize(docW, docH);
            return false;
        }
        dst = shape;
        return !dst.tiles().empty();
    }

    if (op == Document::SelectionOp::Add) {
        result = base;
        for (const auto& entry : shape.tiles()) {
            const int tx = keyTileX(entry.first);
            const int ty = keyTileY(entry.first);
            auto& d = result.ensureTile(tx, ty);
            const uint8_t* s = entry.second.data();
            for (int i = 0; i < kTileSize * kTileSize; ++i) {
                if (s[i] > d[i]) d[i] = s[i];
            }
        }
        dst = std::move(result);
        return !dst.tiles().empty();
    }

    std::array<uint8_t, kTileSize * kTileSize> tmp{};
    if (op == Document::SelectionOp::Subtract) {
        for (const auto& entry : base.tiles()) {
            const int tx = keyTileX(entry.first);
            const int ty = keyTileY(entry.first);
            const auto* sTile = shape.tile(tx, ty);
            if (!sTile) {
                auto& d = result.ensureTile(tx, ty);
                std::memcpy(d.data(), entry.second.data(), d.size());
                continue;
            }
            const uint8_t* b = entry.second.data();
            const uint8_t* s = sTile->data();
            for (int i = 0; i < kTileSize * kTileSize; ++i) {
                tmp[i] = b[i] > s[i] ? static_cast<uint8_t>(b[i] - s[i]) : 0u;
            }
            writeNonEmpty(tx, ty, tmp);
        }
        dst = std::move(result);
        return !dst.tiles().empty();
    }

    // Intersect
    for (const auto& entry : base.tiles()) {
        const int tx = keyTileX(entry.first);
        const int ty = keyTileY(entry.first);
        const auto* sTile = shape.tile(tx, ty);
        if (!sTile) continue;
        const uint8_t* b = entry.second.data();
        const uint8_t* s = sTile->data();
        for (int i = 0; i < kTileSize * kTileSize; ++i) {
            tmp[i] = std::min(b[i], s[i]);
        }
        writeNonEmpty(tx, ty, tmp);
    }
    dst = std::move(result);
    return !dst.tiles().empty();
}

} // namespace

void Document::selectRect(int x, int y, int w, int h, SelectionOp op) {
    TileGrid<1> shape;
    rasterizeRectMask(shape, width_, height_, x, y, w, h);
    hasSelection_ = combineSelectionMasks(selectionMask_, selectionMask_, hasSelection_, shape, op, width_, height_);
    hasSelectionPreview_ = false;
    selectionPreviewMask_.clear();
    ++selectionRevision_;
}

void Document::selectLasso(const float* xyPoints, int pointCount, SelectionOp op) {
    TileGrid<1> shape;
    rasterizeLassoMask(shape, width_, height_, xyPoints, pointCount);
    hasSelection_ = combineSelectionMasks(selectionMask_, selectionMask_, hasSelection_, shape, op, width_, height_);
    hasSelectionPreview_ = false;
    selectionPreviewMask_.clear();
    ++selectionRevision_;
}

void Document::setSelectionPreviewRect(int x, int y, int w, int h, SelectionOp op) {
    TileGrid<1> shape;
    rasterizeRectMask(shape, width_, height_, x, y, w, h);
    hasSelectionPreview_ = combineSelectionMasks(selectionPreviewMask_, selectionMask_, hasSelection_, shape, op, width_, height_);
    ++selectionRevision_;
}

void Document::setSelectionPreviewLasso(const float* xyPoints, int pointCount, SelectionOp op) {
    TileGrid<1> shape;
    rasterizeLassoMask(shape, width_, height_, xyPoints, pointCount);
    hasSelectionPreview_ = combineSelectionMasks(selectionPreviewMask_, selectionMask_, hasSelection_, shape, op, width_, height_);
    ++selectionRevision_;
}

void Document::clearSelectionPreview() {
    if (!hasSelectionPreview_) return;
    hasSelectionPreview_ = false;
    selectionPreviewMask_.clear();
    ++selectionRevision_;
}

void Document::selectAll() {
    selectRect(0, 0, width_, height_, SelectionOp::Replace);
}

void Document::clearSelection() {
    if (!hasSelection_ && !hasSelectionPreview_) return;
    selectionMask_.clear();
    selectionPreviewMask_.clear();
    hasSelection_ = false;
    hasSelectionPreview_ = false;
    ++selectionRevision_;
}

void Document::invertSelection() {
    if (!hasSelection_) {
        selectAll();
        return;
    }
    TileGrid<1> full;
    rasterizeRectMask(full, width_, height_, 0, 0, width_, height_);
    hasSelection_ = combineSelectionMasks(selectionMask_, full, true, selectionMask_, SelectionOp::Subtract, width_, height_);
    hasSelectionPreview_ = false;
    selectionPreviewMask_.clear();
    ++selectionRevision_;
}

void Document::fillSelection(int layerIndex, uint32_t colorRgba) {
    if (layerIndex < 0 || layerIndex >= count()) return;
    if (hasSelection_) {
        applyMask(layerIndex, selectionMask_, colorRgba, false);
    } else {
        TileGrid<1> full;
        rasterizeRectMask(full, width_, height_, 0, 0, width_, height_);
        applyMask(layerIndex, full, colorRgba, false);
    }
}

bool Document::copyActiveSelectionMaskR8(std::vector<uint8_t>& outMask, int& outW, int& outH) const {
    outW = width_;
    outH = height_;
    if (width_ <= 0 || height_ <= 0 || (!hasSelection_ && !hasSelectionPreview_)) {
        outMask.clear();
        return false;
    }

    const TileGrid<1>& active = hasSelectionPreview_ ? selectionPreviewMask_ : selectionMask_;
    outMask.assign(static_cast<size_t>(width_) * static_cast<size_t>(height_), 0u);
    for (const auto& entry : active.tiles()) {
        const int tx = keyTileX(entry.first);
        const int ty = keyTileY(entry.first);
        const int x0 = tx * kTileSize;
        const int y0 = ty * kTileSize;
        if (x0 >= width_ || y0 >= height_) continue;
        const int tw = std::min(kTileSize, width_ - x0);
        const int th = std::min(kTileSize, height_ - y0);
        const uint8_t* src = entry.second.data();
        for (int ly = 0; ly < th; ++ly) {
            std::memcpy(outMask.data() + static_cast<size_t>(y0 + ly) * width_ + x0,
                        src + static_cast<size_t>(ly) * kTileSize,
                        static_cast<size_t>(tw));
        }
    }
    return true;
}

} // namespace prisma
