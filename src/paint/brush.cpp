#include "paint/brush.h"

#include <algorithm>
#include <cmath>

namespace prisma {

float hardnessProfile(float hardness, float dn) {
    const float h = std::clamp(hardness, 0.0f, 1.0f);
    if (h >= 0.99999999f) return dn < 1.0f ? 1.0f : 0.0f;
    const float p = std::clamp(h * 1.3f - 0.3f, 0.0f, 1.0f);
    if (dn >= 1.0f) return 0.0f;
    if (dn <= p) return 1.0f;
    const float e = (dn - p) / (1.0f - p);
    const float join = 1.0f - 0.5f * (1.0f - p);
    return dn >= join ? 2.0f * (1.0f - e) * (1.0f - e) : 1.0f - 2.0f * e * e;
}

float BrushDab::profileAt(float dn) const {
    if (dn >= 1.0f) return 0.0f;
    if (!soft || dn <= profile) return 1.0f;
    const float e = (dn - profile) * invSpan;
    return dn >= join ? 2.0f * (1.0f - e) * (1.0f - e) : 1.0f - 2.0f * e * e;
}

float BrushDab::coverage(float dist2) const {
    if (radius <= 0.0f) return 0.0f;
    const float d = std::sqrt(dist2);
    if (d >= radius) return 0.0f;
    float cov = profileAt(d * invRadius);
    if (aaBand > 0.0f) {
        const float rim = (radius - d) / aaBand;
        if (rim < 1.0f) cov *= rim > 0.0f ? rim : 0.0f;
    }
    return cov;
}

BrushDab makeBrushDab(float radius, float hardness, float antialias) {
    BrushDab dab;
    if (radius <= 0.0f) return dab;
    dab.radius = radius;
    dab.invRadius = 1.0f / radius;
    const float h = std::clamp(hardness, 0.0f, 1.0f);
    dab.soft = h < 0.99999999f;
    if (dab.soft) {
        dab.profile = std::clamp(h * 1.3f - 0.3f, 0.0f, 1.0f);
        dab.invSpan = dab.profile < 1.0f ? 1.0f / (1.0f - dab.profile) : 0.0f;
        dab.join = 1.0f - 0.5f * (1.0f - dab.profile);
    }
    const float aa = std::max(0.0f, antialias);
    dab.aaBand = aa > 0.0f ? std::min(aa, radius) : 0.0f;
    return dab;
}

float brushCoverage(float dist, float radius, float hardness, float antialias) {
    return makeBrushDab(radius, hardness, antialias).coverage(dist * dist);
}

} // namespace prisma
