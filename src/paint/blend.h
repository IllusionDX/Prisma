#ifndef PRISMA_PAINT_BLEND_H
#define PRISMA_PAINT_BLEND_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string_view>

namespace prisma {

// How a layer meets what is under it. The values are the order the panel lists
// them in - Normal, the darkening set, the lightening set, the contrast set, the
// comparison pair, and the tonality set - so that order is part of the
// interface and must not be shuffled.
enum class BlendMode {
    Normal = 0,
    Darken,
    Multiply,
    ColorBurn,
    Lighten,
    Screen,
    ColorDodge,
    Overlay,
    // Soft Light is the one name several formulas circulate under; this is the
    // variant the spec defines, which is why the panel labels it (SVG).
    SoftLight,
    HardLight,
    Difference,
    Exclusion,
    Hue,
    Saturation,
    Color,
    Luminosity,
    // Not from the spec: SAI's Shine, which SAI also calls Luminosity. It is an
    // additive mode - the source, scaled by its own alpha, is added to the
    // backdrop - and since our compositing already weighs by alpha it lands as a
    // plain additive B. That makes it the same arithmetic a Linear Dodge would
    // have; the label is what says which name a file means.
    LuminosityShineSai,
    // Clip Studio's set, appended so the panel order above never moves. The
    // comment on each names the value Clip Studio stores for it.
    //
    // CspAdd (11) is deliberately absent: it is the same pixel as Shine above for
    // every input, so it is one mode with a second label, not a second mode.
    LinearBurn,     // 4
    Subtract,       // 5
    DarkerColor,    // 6: the whole colour of lower luminance, never per channel
    LighterColor,   // 13
    VividLight,     // 17
    LinearLight,    // 18
    PinLight,       // 19
    HardMix,        // 20
    Divide,         // 36: backdrop over source, not the other way round
    // Alpha-dependent and density-comparison modes appended to preserve existing indices.
    GlowDodge,      // 26: color dodge evaluated against alpha-scaled source
    AddGlow,        // 27: additive glow with post-blend clamping
    BlackBurn,      // 28: subtract sa^2 / 4 from backdrop channels
    WhiteBurn,      // 29: add sa^2 / 4 to backdrop channels
    CompareDensity, // 30: replace pixel when source alpha >= backdrop alpha
    EraseCompare,   // 31: clamp backdrop alpha to 1 - source alpha
    Background,     // 32: destination-over (paint behind existing pixels)
};

constexpr int kBlendModeCount = int(BlendMode::Background) + 1;

// The stable key a preset stores for a mode, and the way back from it. Not the panel
// label: a preset written before a label changed has to keep loading, so these keys never
// move. "erase" is not a mode here - it is the tool removing alpha - and a brush that says
// erase paints normal.
inline const char *blendModeName(BlendMode mode) {
    switch (mode) {
    case BlendMode::Normal: return "normal";
    case BlendMode::Darken: return "darken";
    case BlendMode::Multiply: return "multiply";
    case BlendMode::ColorBurn: return "color_burn";
    case BlendMode::LinearBurn: return "linear_burn";
    case BlendMode::Subtract: return "subtract";
    case BlendMode::DarkerColor: return "darker_color";
    case BlendMode::Lighten: return "lighten";
    case BlendMode::Screen: return "screen";
    case BlendMode::ColorDodge: return "color_dodge";
    case BlendMode::LighterColor: return "lighter_color";
    case BlendMode::Overlay: return "overlay";
    case BlendMode::SoftLight: return "soft_light";
    case BlendMode::HardLight: return "hard_light";
    case BlendMode::VividLight: return "vivid_light";
    case BlendMode::LinearLight: return "linear_light";
    case BlendMode::PinLight: return "pin_light";
    case BlendMode::HardMix: return "hard_mix";
    case BlendMode::Difference: return "difference";
    case BlendMode::Exclusion: return "exclusion";
    case BlendMode::Hue: return "hue";
    case BlendMode::Saturation: return "saturation";
    case BlendMode::Color: return "color";
    case BlendMode::Luminosity: return "luminosity";
    // One entry for one arithmetic: a file that says Add and one that says Shine are the
    // same pixels, and this key is the additive mode.
    case BlendMode::LuminosityShineSai: return "add";
    case BlendMode::Divide: return "divide";
    case BlendMode::GlowDodge: return "glow_dodge";
    case BlendMode::AddGlow: return "add_glow";
    case BlendMode::BlackBurn: return "black_burn";
    case BlendMode::WhiteBurn: return "white_burn";
    case BlendMode::CompareDensity: return "compare_density";
    case BlendMode::EraseCompare: return "erase_compare";
    case BlendMode::Background: return "background";
    }
    return "normal";
}

// False when the key is not a mode this engine has: a preset from a newer file keeps its
// own key, and the brush paints normal until an engine answers to it.
inline bool blendModeFromName(std::string_view name, BlendMode &out) {
    for (int i = 0; i < kBlendModeCount; ++i) {
        const BlendMode mode = BlendMode(i);
        if (name == blendModeName(mode)) {
            out = mode;
            return true;
        }
    }
    return false;
}

// Straight-alpha source-over of one pixel; `sa` is 0..1.
inline void srcOverPixel(uint8_t* d, uint8_t sr, uint8_t sg, uint8_t sb, float sa) {
    if (sa <= 0.0f) return;
    if (sa >= 1.0f) {
        d[0] = sr; d[1] = sg; d[2] = sb; d[3] = 255;
        return;
    }
    const float da = d[3] / 255.0f;
    const float oa = sa + da * (1.0f - sa);
    const float w = da * (1.0f - sa);
    if (oa > 0.0f) {
        d[0] = (uint8_t)std::clamp((sr * sa + d[0] * w) / oa, 0.0f, 255.0f);
        d[1] = (uint8_t)std::clamp((sg * sa + d[1] * w) / oa, 0.0f, 255.0f);
        d[2] = (uint8_t)std::clamp((sb * sa + d[2] * w) / oa, 0.0f, 255.0f);
    }
    // Rounded: a build-up stroke with a faint flow lands one level at a time, and
    // truncating that level away is what kept a light touch from ever building up.
    d[3] = (uint8_t)std::lround(std::clamp(oa, 0.0f, 1.0f) * 255.0f);
}

// The blend functions work on non-premultiplied 0..1 channels: `b` is the
// backdrop, everything already composited under the layer, and `s` the layer's
// own pixel.
//
// The formulas are the ones in "Compositing and Blending Level 1" (W3C CSS
// Working Group, Candidate Recommendation Draft of 21 March 2024,
// https://www.w3.org/TR/compositing-1/): the separable modes in section 10.1,
// the tonality ones in 10.2 together with the Lum, ClipColor, SetLum, Sat and
// SetSat helpers they are built from, and the general composite in section 6.
// The modes are older than the spec; the spec is where every one of them is
// written down, and where these were checked against. The last of them, SAI's
// Shine, is the exception and says so where it is declared.

inline float blendLuminance(const float c[3]) {
    return 0.3f * c[0] + 0.59f * c[1] + 0.11f * c[2];
}

// Pulls a color back into range about its own luminance, the way the spec's
// ClipColor does: scaling towards the ends would change the hue it is meant to
// keep.
inline void blendClipColor(float c[3]) {
    const float l = blendLuminance(c);
    const float lo = std::min({c[0], c[1], c[2]});
    const float hi = std::max({c[0], c[1], c[2]});
    if (lo < 0.0f)
        for (int i = 0; i < 3; ++i)
            c[i] = l + (c[i] - l) * l / (l - lo);
    if (hi > 1.0f)
        for (int i = 0; i < 3; ++i)
            c[i] = l + (c[i] - l) * (1.0f - l) / (hi - l);
}

inline void blendSetLum(float c[3], float l) {
    const float d = l - blendLuminance(c);
    c[0] += d; c[1] += d; c[2] += d;
    blendClipColor(c);
}

inline float blendSaturation(const float c[3]) {
    return std::max({c[0], c[1], c[2]}) - std::min({c[0], c[1], c[2]});
}

// Scales a color's saturation to `s` without touching its hue.
inline void blendSetSat(float c[3], float s) {
    int lo = 0, hi = 0;
    for (int i = 1; i < 3; ++i) {
        if (c[i] < c[lo]) lo = i;
        if (c[i] > c[hi]) hi = i;
    }
    if (c[hi] <= c[lo]) {       // a gray has no hue to keep
        c[0] = c[1] = c[2] = 0.0f;
        return;
    }
    const int mid = 3 - lo - hi;
    c[mid] = (c[mid] - c[lo]) * s / (c[hi] - c[lo]);
    c[hi] = s;
    c[lo] = 0.0f;
}

// Clip Studio's stored-domain chain for the two ends of Vivid Light, as 0..255
// levels. Needed only where a mode is *defined* by a cut: there the decision must
// be made the way the source makes it, because the source truncates where a float
// rounds, and half a level is enough to flip a pixel to the far end. The colour
// output of such a mode is 0 or 255, so nothing else gets quantised.
inline int cspBurnLevel(int b, int s) {
    if (s <= 0) return (b >= 255) ? 255 : 0;
    const int t = (255 - b) * 255 / s;
    return 255 - std::min(255, t);
}

inline int cspDodgeLevel(int b, int s) {
    if (b <= 0) return 0;
    if (s >= 255) return 255;
    return std::min(255, b * 255 / (255 - s));
}

inline int cspVividLevel(int b, int s) {
    return s < 128 ? cspBurnLevel(b, s * 2) : cspDodgeLevel(b, 2 * s - 255);
}

// One channel of the separable modes.
inline float blendSeparable(BlendMode mode, float b, float s) {
    switch (mode) {
    case BlendMode::Darken:
        return std::min(b, s);
    case BlendMode::Multiply:
        return b * s;
    case BlendMode::ColorBurn:
        if (b >= 1.0f) return 1.0f;
        return s <= 0.0f ? 0.0f : 1.0f - std::min(1.0f, (1.0f - b) / s);
    case BlendMode::Lighten:
        return std::max(b, s);
    case BlendMode::Screen:
        return b + s - b * s;
    case BlendMode::ColorDodge:
        if (b <= 0.0f) return 0.0f;
        return s >= 1.0f ? 1.0f : std::min(1.0f, b / (1.0f - s));
    case BlendMode::Overlay:
        // Overlay is Hard Light with the two roles the other way round.
        return blendSeparable(BlendMode::HardLight, s, b);
    case BlendMode::SoftLight: {
        if (s <= 0.5f)
            return b - (1.0f - 2.0f * s) * b * (1.0f - b);
        const float d = b <= 0.25f ? ((16.0f * b - 12.0f) * b + 4.0f) * b : std::sqrt(b);
        return b + (2.0f * s - 1.0f) * (d - b);
    }
    case BlendMode::HardLight:
        return s <= 0.5f ? blendSeparable(BlendMode::Multiply, b, 2.0f * s)
                         : blendSeparable(BlendMode::Screen, b, 2.0f * s - 1.0f);
    case BlendMode::Difference:
        return std::fabs(b - s);
    case BlendMode::Exclusion:
        return b + s - 2.0f * b * s;
    case BlendMode::LuminosityShineSai:
        return std::min(1.0f, b + s);   // additive: SAI's Shine, and Clip Studio's Add
    case BlendMode::LinearBurn:
        return std::max(0.0f, std::min(1.0f, b + s - 1.0f));
    case BlendMode::Subtract:
        return std::max(0.0f, std::min(1.0f, b - s));
    case BlendMode::VividLight:
        return s <= 0.5f ? blendSeparable(BlendMode::ColorBurn, b, 2.0f * s)
                         : blendSeparable(BlendMode::ColorDodge, b, 2.0f * s - 1.0f);
    case BlendMode::LinearLight:
        return std::max(0.0f, std::min(1.0f, b + 2.0f * s - 1.0f));
    case BlendMode::PinLight:
        return s <= 0.5f ? std::min(b, 2.0f * s) : std::max(b, 2.0f * s - 1.0f);
    case BlendMode::HardMix: {
        // The one mode that cannot be decided in float: its whole output is the
        // side of the 50% cut, so half a level of rounding turns a white pixel
        // black. Decided in the stored domain, exactly as the source does.
        const int b8 = int(b * 255.0f + 0.5f);
        const int s8 = int(s * 255.0f + 0.5f);
        return cspVividLevel(b8, s8) < 128 ? 0.0f : 1.0f;
    }
    case BlendMode::Divide:
        // Backdrop over source, the reverse of the usual sense, and the reason a
        // divide against black is black rather than white.
        if (b <= 0.0f) return 0.0f;
        return s <= 0.0f ? 1.0f : std::min(1.0f, b / s);
    case BlendMode::AddGlow:
        return std::min(1.0f, b + s);
    case BlendMode::GlowDodge:
        if (b + s >= 1.0f) return 1.0f;
        return s >= 1.0f ? 0.0f : std::min(1.0f, b / (1.0f - s));
    default:
        return s;               // Normal, and the pixel the layer is on its own
    }
}

// True for modes whose formula consumes source alpha directly before or instead of the
// generic separable backdrop-blend composite.
inline bool blendIsAlphaComposite(BlendMode mode) {
    switch (mode) {
    case BlendMode::GlowDodge:
    case BlendMode::AddGlow:
    case BlendMode::BlackBurn:
    case BlendMode::WhiteBurn:
    case BlendMode::CompareDensity:
    case BlendMode::EraseCompare:
    case BlendMode::Background:
        return true;
    default:
        return false;
    }
}

// Premultiplied RGB + alpha composite for alpha-dependent blend modes.
inline void compositeAlphaDependentBlend(BlendMode mode, float acc[3], float& a,
                                           const float s[3], float sa, bool clip) {
    if (sa <= 0.0f) return;
    switch (mode) {
    case BlendMode::GlowDodge: {
        if (a <= 0.0f) {
            if (!clip) {
                for (int i = 0; i < 3; ++i) acc[i] = s[i] * sa;
                a = sa;
            }
            return;
        }
        const float newA = clip ? a : std::min(1.0f, sa + a);
        const float outASo = sa + a * (1.0f - sa);
        const float w = a / outASo;
        for (int i = 0; i < 3; ++i) {
            const float b = acc[i] / a;
            const float sp = s[i] * sa;
            const float res = (b + sp >= 1.0f) ? 1.0f
                              : (sp >= 1.0f ? 0.0f : std::min(1.0f, b / (1.0f - sp)));
            const float straight = (clip || a >= 1.0f) ? res : (s[i] + (res - s[i]) * w);
            acc[i] = straight * newA;
        }
        a = newA;
        return;
    }
    case BlendMode::AddGlow: {
        if (a <= 0.0f) {
            if (!clip) {
                for (int i = 0; i < 3; ++i) acc[i] = s[i] * sa;
                a = sa;
            }
            return;
        }
        if (clip || a >= 1.0f) {
            for (int i = 0; i < 3; ++i) {
                const float b = acc[i] / a;
                acc[i] = std::clamp(b + s[i] * sa, 0.0f, 1.0f) * a;
            }
            return;
        }
        const float outA = sa + a * (1.0f - sa);
        const float wb = a / outA;
        const float ws = sa / outA;
        for (int i = 0; i < 3; ++i) {
            const float b = acc[i] / a;
            const float sum = std::min(1.0f, b + s[i]);
            const float blendS = b + (sum - b) * ws;
            const float straight = s[i] + (blendS - s[i]) * wb;
            acc[i] = straight * outA;
        }
        a = outA;
        return;
    }
    case BlendMode::BlackBurn: {
        if (a <= 0.0f) return;
        const float delta = sa * sa * 0.25f;
        for (int i = 0; i < 3; ++i) {
            const float b = acc[i] / a;
            acc[i] = std::max(0.0f, b - delta) * a;
        }
        return;
    }
    case BlendMode::WhiteBurn: {
        if (a <= 0.0f) return;
        const float delta = sa * sa * 0.25f;
        for (int i = 0; i < 3; ++i) {
            const float b = acc[i] / a;
            acc[i] = std::min(1.0f, b + delta) * a;
        }
        return;
    }
    case BlendMode::CompareDensity: {
        if (clip) {
            if (sa >= a) {
                for (int i = 0; i < 3; ++i) acc[i] = s[i] * a;
            }
            return;
        }
        if (sa >= a) {
            for (int i = 0; i < 3; ++i) acc[i] = s[i] * sa;
            a = sa;
        }
        return;
    }
    case BlendMode::EraseCompare: {
        if (a <= 0.0f) return;
        const float newA = std::min(a, 1.0f - sa);
        const float k = newA / a;
        for (int i = 0; i < 3; ++i) acc[i] *= k;
        a = newA;
        return;
    }
    case BlendMode::Background: {
        if (clip || a >= 1.0f) return;
        const float under = sa * (1.0f - a);
        for (int i = 0; i < 3; ++i) acc[i] += s[i] * under;
        a += under;
        return;
    }
    default:
        return;
    }
}

// The blended color of one pixel: the separable modes channel by channel, and
// the four tonality ones through the luminance and saturation of the two.
inline void blendPixel(BlendMode mode, const float b[3], const float s[3], float out[3]) {
    switch (mode) {
    case BlendMode::Hue:
        out[0] = s[0]; out[1] = s[1]; out[2] = s[2];
        blendSetSat(out, blendSaturation(b));
        blendSetLum(out, blendLuminance(b));
        return;
    case BlendMode::Saturation:
        out[0] = b[0]; out[1] = b[1]; out[2] = b[2];
        blendSetSat(out, blendSaturation(s));
        blendSetLum(out, blendLuminance(b));
        return;
    case BlendMode::Color:
        out[0] = s[0]; out[1] = s[1]; out[2] = s[2];
        blendSetLum(out, blendLuminance(b));
        return;
    case BlendMode::Luminosity:
        out[0] = b[0]; out[1] = b[1]; out[2] = b[2];
        blendSetLum(out, blendLuminance(s));
        return;
    // The two "colour" comparators take one whole colour or the other. Reading
    // them as Darken and Lighten is a common mistake: those go channel by channel
    // and can invent a colour neither side had.
    case BlendMode::DarkerColor: {
        const float *pick = blendLuminance(b) < blendLuminance(s) ? b : s;
        out[0] = pick[0]; out[1] = pick[1]; out[2] = pick[2];
        return;
    }
    case BlendMode::LighterColor: {
        const float *pick = blendLuminance(b) > blendLuminance(s) ? b : s;
        out[0] = pick[0]; out[1] = pick[1]; out[2] = pick[2];
        return;
    }
    default:
        out[0] = blendSeparable(mode, b[0], s[0]);
        out[1] = blendSeparable(mode, b[1], s[1]);
        out[2] = blendSeparable(mode, b[2], s[2]);
        return;
    }
}

} // namespace prisma

#endif // PRISMA_PAINT_BLEND_H
