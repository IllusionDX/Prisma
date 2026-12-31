#include "paint/document.h"

#include "paint/blend.h"
#include "paint/pixelops.h"
#include "paint/raster/vulkancompositor.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace prisma {
namespace {

constexpr float kTwoPi = 6.28318530717958647692f;

// Fast deterministic triangular-PDF dither noise in [-1, +1] / 255 for 8-bit smoothness.
inline float triDither8(int x, int y) {
    uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u;
    h = (h ^ (h >> 13u)) * 1274126177u;
    h ^= (h >> 16u);
    const float u1 = static_cast<float>(h & 0xFFFFu) * (1.0f / 65535.0f);
    const float u2 = static_cast<float>((h >> 16u) & 0xFFFFu) * (1.0f / 65535.0f);
    return (u1 - u2) * (1.0f / 255.0f);
}

inline float applyRepeat(float t, Document::GradientRepeat repeat) {
    switch (repeat) {
    case Document::GradientRepeat::None:
        return std::clamp(t, 0.0f, 1.0f);
    case Document::GradientRepeat::Repeat: {
        float f = std::fmod(t, 1.0f);
        if (f < 0.0f) f += 1.0f;
        return f;
    }
    case Document::GradientRepeat::Mirror: {
        float f = std::fmod(std::abs(t), 2.0f);
        return f <= 1.0f ? f : (2.0f - f);
    }
    }
    return std::clamp(t, 0.0f, 1.0f);
}

inline float evalGradientT(float px, float py, float x0, float y0,
                           float dx, float dy, float lenSq, float len,
                           Document::GradientShape shape,
                           Document::GradientRepeat repeat, bool reverse) {
    float raw = 0.0f;
    const float rx = px - x0;
    const float ry = py - y0;

    switch (shape) {
    case Document::GradientShape::Linear:
        raw = (rx * dx + ry * dy) / lenSq;
        break;
    case Document::GradientShape::Radial:
        raw = std::sqrt(rx * rx + ry * ry) / len;
        break;
    case Document::GradientShape::Reflected:
        raw = std::abs((rx * dx + ry * dy) / lenSq);
        break;
    case Document::GradientShape::Conical: {
        const float baseAngle = std::atan2(dy, dx);
        float a = std::atan2(ry, rx) - baseAngle;
        while (a < 0.0f) a += kTwoPi;
        while (a >= kTwoPi) a -= kTwoPi;
        raw = a / kTwoPi;
        break;
    }
    }
    const float t = applyRepeat(raw, repeat);
    return reverse ? (1.0f - t) : t;
}

// ---- sRGB <-> Linear <-> Oklab for perceptual gradient interpolation ----

inline float srgbToLinear(float c) {
    return c <= 0.04045f ? (c / 12.92f) : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

inline float linearToSrgb(float c) {
    c = std::clamp(c, 0.0f, 1.0f);
    return c <= 0.0031308f ? (12.92f * c) : (1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f);
}

inline void srgbToOklab(float r, float g, float b, float out[3]) {
    const float lr = srgbToLinear(r);
    const float lg = srgbToLinear(g);
    const float lb = srgbToLinear(b);

    const float l = std::cbrt(std::max(0.0f, 0.4122214708f * lr + 0.5363325363f * lg + 0.0514459929f * lb));
    const float m = std::cbrt(std::max(0.0f, 0.2119034982f * lr + 0.6806995451f * lg + 0.1073969566f * lb));
    const float s = std::cbrt(std::max(0.0f, 0.0883024619f * lr + 0.2817188376f * lg + 0.6299787005f * lb));

    out[0] = 0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s;
    out[1] = 1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s;
    out[2] = 0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s;
}

inline void oklabToSrgb(float L, float a, float b, float out[3]) {
    const float l_ = L + 0.3963377774f * a + 0.2158037573f * b;
    const float m_ = L - 0.1055613458f * a - 0.0638541728f * b;
    const float s_ = L - 0.0894841775f * a - 1.2914855480f * b;

    const float l = l_ * l_ * l_;
    const float m = m_ * m_ * m_;
    const float s = s_ * s_ * s_;

    const float lr = +4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s;
    const float lg = -1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s;
    const float lb = -0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s;

    out[0] = linearToSrgb(lr);
    out[1] = linearToSrgb(lg);
    out[2] = linearToSrgb(lb);
}

struct PreparedStop {
    float pos;
    float r, g, b, a;
    float pr, pg, pb;
    float okL, okA, okB;
    float luma;
};

std::vector<PreparedStop> prepareStops(const Document::GradientStop* stops, int count) {
    std::vector<PreparedStop> out;
    out.reserve(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i) {
        PreparedStop s{};
        s.pos = std::clamp(stops[i].position, 0.0f, 1.0f);
        const uint32_t rgba = stops[i].rgba;
        s.r = static_cast<float>(rgba & 0xFFu) * (1.0f / 255.0f);
        s.g = static_cast<float>((rgba >> 8) & 0xFFu) * (1.0f / 255.0f);
        s.b = static_cast<float>((rgba >> 16) & 0xFFu) * (1.0f / 255.0f);
        s.a = static_cast<float>((rgba >> 24) & 0xFFu) * (1.0f / 255.0f);
        s.pr = s.r * s.a;
        s.pg = s.g * s.a;
        s.pb = s.b * s.a;
        float ok[3];
        srgbToOklab(s.r, s.g, s.b, ok);
        s.okL = ok[0]; s.okA = ok[1]; s.okB = ok[2];
        s.luma = 0.299f * s.r + 0.587f * s.g + 0.114f * s.b;
        out.push_back(s);
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const PreparedStop& a, const PreparedStop& b) { return a.pos < b.pos; });
    return out;
}

inline void sampleRamp(const std::vector<PreparedStop>& stops, float t,
                       Document::GradientColorSpace cs,
                       float& outR, float& outG, float& outB, float& outA) {
    if (t <= stops.front().pos) {
        outR = stops.front().r; outG = stops.front().g; outB = stops.front().b; outA = stops.front().a;
        return;
    }
    if (t >= stops.back().pos) {
        outR = stops.back().r; outG = stops.back().g; outB = stops.back().b; outA = stops.back().a;
        return;
    }

    size_t idx = 0;
    for (size_t i = 0; i + 1 < stops.size(); ++i) {
        if (t <= stops[i + 1].pos) { idx = i; break; }
    }
    const PreparedStop& s0 = stops[idx];
    const PreparedStop& s1 = stops[idx + 1];
    const float span = s1.pos - s0.pos;
    const float f = span > 1e-6f ? std::clamp((t - s0.pos) / span, 0.0f, 1.0f) : 0.0f;

    outA = s0.a + (s1.a - s0.a) * f;
    if (outA <= 1e-6f) {
        outR = outG = outB = 0.0f;
        return;
    }

    if (cs == Document::GradientColorSpace::Oklab) {
        const float L = s0.okL + (s1.okL - s0.okL) * f;
        const float A = s0.okA + (s1.okA - s0.okA) * f;
        const float B = s0.okB + (s1.okB - s0.okB) * f;
        float rgb[3];
        oklabToSrgb(L, A, B, rgb);
        outR = rgb[0]; outG = rgb[1]; outB = rgb[2];
    } else {
        const float invA = 1.0f / outA;
        outR = std::clamp((s0.pr + (s1.pr - s0.pr) * f) * invA, 0.0f, 1.0f);
        outG = std::clamp((s0.pg + (s1.pg - s0.pg) * f) * invA, 0.0f, 1.0f);
        outB = std::clamp((s0.pb + (s1.pb - s0.pb) * f) * invA, 0.0f, 1.0f);
    }
}

inline void rgbToCmyk(float r, float g, float b, float cmyk[4]) {
    const float k = 1.0f - std::max({r, g, b});
    if (k >= 1.0f - 1e-6f) {
        cmyk[0] = cmyk[1] = cmyk[2] = 0.0f;
        cmyk[3] = 1.0f;
        return;
    }
    const float inv = 1.0f / (1.0f - k);
    cmyk[0] = (1.0f - r - k) * inv;
    cmyk[1] = (1.0f - g - k) * inv;
    cmyk[2] = (1.0f - b - k) * inv;
    cmyk[3] = k;
}

} // namespace

bool Document::applyGradient(int layerIndex, float x0, float y0, float x1, float y1,
                             const GradientStop* stops, int stopCount,
                             GradientShape shape, GradientRepeat repeat,
                             BlendMode blend, GradientColorSpace colorSpace,
                             float opacity, bool reverse, bool dither) {
    if (!valid() || layerIndex < 0 || layerIndex >= count()) return false;
    if (!stops || stopCount < 2) return false;
    if (isLayerEffectivelyLocked(layerIndex)) return false;

    Layer& target = layers_[static_cast<size_t>(layerIndex)];
    if (target.isFolder()) return false;

    opacity = std::clamp(opacity, 0.0f, 1.0f);
    if (opacity <= 0.0f) return false;

    const float dx = x1 - x0;
    const float dy = y1 - y0;
    const float lenSq = dx * dx + dy * dy;
    if (lenSq < 1e-4f) return false;
    const float len = std::sqrt(lenSq);

    if (transform_) commitTransform();
    if (liquify_) endLiquify();
    syncGpuLayerToHost(layerIndex);

    const std::vector<PreparedStop> ramp = prepareStops(stops, std::min(stopCount, 64));
    const int ntx = (width_ + kTileSize - 1) / kTileSize;
    const int nty = (height_ + kTileSize - 1) / kTileSize;
    const bool useSel = hasSelection_;

    // ---- Path A: Painting gradient onto Layer Mask (at document's native channel depth!) ----
    if (target.hasMask && target.editingMask) {
        if (!target.mask.valid() || target.mask.width() != width_ || target.mask.height() != height_) {
            target.mask = makeMaskBuffer(format_);
            target.mask.resize(width_, height_);
        }

        MaskTileEdit edit;
        edit.layer = layerIndex;
        std::vector<uint64_t> dirtyKeys;

        std::visit(
            [&](auto& maskGrid) {
                using MaskGrid = std::decay_t<decltype(maskGrid)>;
                using MT = typename MaskGrid::Channel;
                const MT defSample = ChannelOps<MT>::fromFloat(target.maskDefault);
                const bool applyDither = dither && std::is_same_v<MT, uint8_t>;

                for (int ty = 0; ty < nty; ++ty) {
                    const int py0 = ty * kTileSize;
                    const int py1 = std::min(height_, py0 + kTileSize);
                    for (int tx = 0; tx < ntx; ++tx) {
                        const auto* selTile = useSel ? selectionMask_.tile(tx, ty) : nullptr;
                        if (useSel && !selTile) continue;

                        const uint64_t key = tileKey(tx, ty);
                        const bool existed = maskGrid.tile(tx, ty) != nullptr;
                        MaskTileState st;
                        st.key = key;
                        st.present = existed;
                        if (existed) st.pixels = TypedTile<1, MT>{*maskGrid.tile(tx, ty)};

                        auto& dstTile = maskGrid.ensureTile(tx, ty);
                        if (!existed) std::fill(dstTile.begin(), dstTile.end(), defSample);
                        MT* dst = dstTile.data();

                        const int px0 = tx * kTileSize;
                        const int px1 = std::min(width_, px0 + kTileSize);
                        bool modified = false;

                        for (int py = py0; py < py1; ++py) {
                            const int ly = py - py0;
                            for (int px = px0; px < px1; ++px) {
                                const size_t idx = static_cast<size_t>(ly) * kTileSize + (px - px0);
                                const float sel = useSel ? (static_cast<float>((*selTile)[idx]) * (1.0f / 255.0f)) : 1.0f;
                                if (sel <= 0.0f) continue;

                                const float t = evalGradientT(px + 0.5f, py + 0.5f, x0, y0, dx, dy, lenSq, len,
                                                              shape, repeat, reverse);
                                float sr, sg, sb, sa;
                                sampleRamp(ramp, t, colorSpace, sr, sg, sb, sa);
                                const float effA = sa * opacity * sel;
                                if (effA <= 1e-6f) continue;

                                const float targetLuma = 0.299f * sr + 0.587f * sg + 0.114f * sb;
                                const float cur = ChannelOps<MT>::toFloat(dst[idx]);
                                float next = cur * (1.0f - effA) + targetLuma * effA;
                                if (applyDither) next += triDither8(px, py);
                                dst[idx] = ChannelOps<MT>::fromFloat(std::clamp(next, 0.0f, 1.0f));
                                modified = true;
                            }
                        }
                        if (modified) {
                            edit.tiles.push_back(std::move(st));
                            dirtyKeys.push_back(key);
                        } else if (!existed) {
                            maskGrid.dropTile(tx, ty);
                        }
                    }
                }
            },
            target.mask.data());

        if (!edit.tiles.empty()) {
            noteLayerMaskTilesMutated(target.id, dirtyKeys);
            if (gpuCompositor_) gpuCompositor_->invalidateAll();
            for (uint64_t key : dirtyKeys) {
                const int tx = keyTileX(key), ty = keyTileY(key);
                markDirty(tx * kTileSize, ty * kTileSize,
                          std::min((tx + 1) * kTileSize, width_),
                          std::min((ty + 1) * kTileSize, height_));
            }
            pushStep(std::move(edit));
        }
        return true;
    }

    // ---- Path B: Painting gradient onto Layer Pixels (RGB/CMYK, 8/16/Half/Float, BlendMode) ----
    TileEdit edit;
    edit.layer = layerIndex;
    std::vector<uint64_t> dirtyKeys;

    std::visit(
        [&](auto& grid) {
            using Grid = std::decay_t<decltype(grid)>;
            using T = typename Grid::Channel;
            constexpr int BPP = Grid::kChannels;
            constexpr int C = BPP - 1;
            const bool applyDither = dither && std::is_same_v<T, uint8_t>;

            for (int ty = 0; ty < nty; ++ty) {
                const int py0 = ty * kTileSize;
                const int py1 = std::min(height_, py0 + kTileSize);
                for (int tx = 0; tx < ntx; ++tx) {
                    const auto* selTile = useSel ? selectionMask_.tile(tx, ty) : nullptr;
                    if (useSel && !selTile) continue;

                    const uint64_t key = tileKey(tx, ty);
                    const bool existed = grid.tile(tx, ty) != nullptr;
                    TileState st;
                    st.key = key;
                    st.present = existed;
                    if (existed) st.pixels = TypedTile<BPP, T>{*grid.tile(tx, ty)};

                    auto& dstTile = grid.ensureTile(tx, ty);
                    T* dst = dstTile.data();

                    const int px0 = tx * kTileSize;
                    const int px1 = std::min(width_, px0 + kTileSize);
                    bool modified = false;

                    for (int py = py0; py < py1; ++py) {
                        const int ly = py - py0;
                        for (int px = px0; px < px1; ++px) {
                            const size_t idx = static_cast<size_t>(ly) * kTileSize + (px - px0);
                            const float sel = useSel ? (static_cast<float>((*selTile)[idx]) * (1.0f / 255.0f)) : 1.0f;
                            if (sel <= 0.0f) continue;

                            const float t = evalGradientT(px + 0.5f, py + 0.5f, x0, y0, dx, dy, lenSq, len,
                                                          shape, repeat, reverse);
                            float sr, sg, sb, ga;
                            sampleRamp(ramp, t, colorSpace, sr, sg, sb, ga);
                            const float sa = ga * opacity * sel;
                            if (sa <= 1e-6f) continue;

                            float sCol[C];
                            if constexpr (C == 3) {
                                sCol[0] = sr; sCol[1] = sg; sCol[2] = sb;
                            } else {
                                rgbToCmyk(sr, sg, sb, sCol);
                            }

                            T* dp = dst + idx * BPP;
                            float dCol[C] = {};
                            float da = 0.0f;
                            loadPixel<BPP, T>(dp, dCol, da);
                            if (target.alphaLock && da <= 1e-6f) continue;

                            float mixed[C];
                            if (blend == BlendMode::Normal || da <= 1e-6f) {
                                for (int c = 0; c < C; ++c) mixed[c] = sCol[c];
                            } else if constexpr (C == 3) {
                                blendPixel(blend, dCol, sCol, mixed);
                            } else {
                                for (int c = 0; c < C; ++c)
                                    mixed[c] = 1.0f - blendSeparable(blend, 1.0f - dCol[c], 1.0f - sCol[c]);
                            }

                            const float invSa = 1.0f - sa;
                            const float outA = target.alphaLock ? da : (sa + da * invSa);
                            const float noise = applyDither ? triDither8(px, py) : 0.0f;
                            if (outA > 1e-6f) {
                                if (target.alphaLock) {
                                    for (int c = 0; c < C; ++c) {
                                        const float cOut = mixed[c] * sa + dCol[c] * invSa;
                                        dp[c] = ChannelOps<T>::fromFloat(std::clamp(cOut + noise, 0.0f, 1.0f));
                                    }
                                } else {
                                    const float invOutA = 1.0f / outA;
                                    const float srcShare = (1.0f - da) * sa;
                                    const float blendShare = da * sa;
                                    for (int c = 0; c < C; ++c) {
                                        const float premul = srcShare * sCol[c] + blendShare * mixed[c] + invSa * dCol[c] * da;
                                        dp[c] = ChannelOps<T>::fromFloat(std::clamp(premul * invOutA + noise, 0.0f, 1.0f));
                                    }
                                    dp[C] = ChannelOps<T>::fromFloat(std::clamp(outA + noise, 0.0f, 1.0f));
                                }
                            }
                            modified = true;
                        }
                    }

                    if (modified) {
                        edit.tiles.push_back(std::move(st));
                        dirtyKeys.push_back(key);
                    } else if (!existed) {
                        grid.dropTile(tx, ty);
                    }
                }
            }
        },
        target.pixels.data());

    if (!edit.tiles.empty()) {
        if (!dirtyKeys.empty()) {
            noteLayerTilesMutated(target.id, dirtyKeys);
        }
        for (uint64_t key : dirtyKeys) {
            const int tx = keyTileX(key), ty = keyTileY(key);
            markDirty(tx * kTileSize, ty * kTileSize,
                      std::min((tx + 1) * kTileSize, width_),
                      std::min((ty + 1) * kTileSize, height_));
        }
        pushStep(std::move(edit));
    }
    return true;
}

} // namespace prisma
