#include "paint/brush.h"

#include <algorithm>
#include <cmath>

namespace prisma {

float brushCoverage(float dist, float radius, float hardness, float antialias) {
    if (radius <= 0.0f) return 0.0f;
    const float d = std::fabs(dist);
    const float aa = std::max(0.0f, antialias);
    // The falloff is a width, not a fraction: it grows with the brush, but it
    // stops growing past the reference radius, so a large brush keeps an edge
    // instead of a gradient over half of its body. The shape never reaches past
    // the rim, so a brush is never bigger than the size it says.
    const float shaped = radius * (1.0f - std::clamp(hardness, 0.0f, 1.0f)) *
                         kSoftReferenceRadius / (kSoftReferenceRadius + radius);
    const float inner = radius - shaped;
    // The rim is never sharper than the antialiasing setting, and it is centered
    // on the radius, so a hard brush ends where its own outline says.
    const float band = std::max(shaped, aa);
    if (band <= 0.0f) return d <= radius ? 1.0f : 0.0f;   // antialiasing off
    const bool softEdge = shaped > aa;
    const float mid = softEdge ? (inner + radius) * 0.5f : radius;
    // Sub-pixel attenuation: when the dab is narrower than half the AA band,
    // centering the edge at `radius` alone would leave >= 50% coverage at
    // d = 0 even as radius -> 0. Scaling by radius / (band * 0.5) lets hairline
    // needle tips vanish smoothly to zero like Clip Studio Paint.
    const float scale = radius < band * 0.5f ? (radius / (band * 0.5f)) : 1.0f;
    const float t = std::clamp(0.5f - (d - mid) / band, 0.0f, 1.0f);
    // Soft brushes use smoothstep so there is no hard inner ring; crisp AA rims
    // use true linear pixel coverage instead of smoothstep's 1.5x contrast cliff.
    return softEdge ? (scale * t * t * (3.0f - 2.0f * t)) : (scale * t);
}

BrushDab makeBrushDab(float radius, float hardness, float antialias) {
    BrushDab dab;
    if (radius <= 0.0f) {
        dab.inner2 = -1.0f;   // never "fully inside"
        dab.outer2 = 0.0f;    // always "fully outside"
        return dab;
    }

    const float aa = std::max(0.0f, antialias);
    const float shaped = radius * (1.0f - std::clamp(hardness, 0.0f, 1.0f)) *
                         kSoftReferenceRadius / (kSoftReferenceRadius + radius);
    const float inner = radius - shaped;
    const float band = std::max(shaped, aa);

    if (band <= 0.0f) {
        // Antialiasing off: a hard edge sitting exactly on the radius.
        dab.inner2 = radius * radius;
        dab.outer2 = radius * radius;
        return dab;
    }

    const bool softEdge = shaped > aa;
    const float mid = softEdge ? (inner + radius) * 0.5f : radius;
    const float lo = mid - band * 0.5f;
    const float hi = mid + band * 0.5f;
    dab.mid = mid;
    dab.band = band;
    dab.scale = radius < band * 0.5f ? (radius / (band * 0.5f)) : 1.0f;
    dab.linear = !softEdge;
    // A band that reaches past the center leaves no fully covered pixel, so the
    // inner bound must not claim one.
    dab.inner2 = lo > 0.0f ? lo * lo : -1.0f;
    dab.outer2 = hi > 0.0f ? hi * hi : 0.0f;
    return dab;
}

float BrushDab::coverage(float dist2) const {
    if (dist2 <= inner2) return 1.0f;
    if (dist2 >= outer2) return 0.0f;
    const float d = std::sqrt(dist2);
    const float t = std::clamp(0.5f - (d - mid) / band, 0.0f, 1.0f);
    return linear ? (scale * t) : (scale * t * t * (3.0f - 2.0f * t));
}

} // namespace prisma
