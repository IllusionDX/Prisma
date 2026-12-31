#ifndef PRISMA_PAINT_SPLINE_H
#define PRISMA_PAINT_SPLINE_H

#include <algorithm>
#include <cmath>

namespace prisma {

// Catmull-Rom spline: the curve from p1 to p2, with p0 and p3 shaping the
// tangents. It passes exactly through p1 and p2, so smoothing never moves the
// points the pen reported; it only rounds the joins between them. Stamping the
// straight chord between two samples instead puts a corner at every sample,
// which is what makes fast curves look faceted.
struct SplinePoint {
    float x = 0.0f, y = 0.0f;
};

// How the knots between the four points are spaced, which is what decides how far the curve
// bends at a turn and what it does when the hand speeds up and the samples come unevenly
// spaced.
enum class SplineKind {
    // Equal knots: the classic form, with the fixed basis below. Assumes the samples are
    // evenly spaced in time, which they are not, so a sudden move can make it overshoot.
    Uniform,
    // Knots at the square root of the distance between the points, which is Clip Studio's own
    // and the usual answer to uneven spacing: the curve stays bound to the points instead of
    // looping or cusping when the hand accelerates.
    Centripetal,
};

inline SplinePoint catmullRom(float x0, float y0, float x1, float y1,
                              float x2, float y2, float x3, float y3, float t,
                              SplineKind kind = SplineKind::Uniform) {
    if (kind == SplineKind::Centripetal) {
        // Knots by the square root of the distance, and the Hermite tangents they give. A
        // repeated point has no distance to space a knot by, so that falls back to the classic
        // form, which is what a straight run wants anyway.
        const auto knot = [](float ax, float ay, float bx, float by) {
            return std::sqrt(std::hypot(bx - ax, by - ay));
        };
        const float t0 = 0.0f;
        const float t1 = t0 + knot(x0, y0, x1, y1);
        const float t2 = t1 + knot(x1, y1, x2, y2);
        const float t3 = t2 + knot(x2, y2, x3, y3);
        if (t1 > t0 && t2 > t1 && t3 > t2) {
            const float m1x = (t2 - t1) * ((x1 - x0) / (t1 - t0) - (x2 - x0) / (t2 - t0) +
                                           (x2 - x1) / (t2 - t1));
            const float m1y = (t2 - t1) * ((y1 - y0) / (t1 - t0) - (y2 - y0) / (t2 - t0) +
                                           (y2 - y1) / (t2 - t1));
            const float m2x = (t2 - t1) * ((x2 - x1) / (t2 - t1) - (x3 - x1) / (t3 - t1) +
                                           (x3 - x2) / (t3 - t2));
            const float m2y = (t2 - t1) * ((y2 - y1) / (t2 - t1) - (y3 - y1) / (t3 - t1) +
                                           (y3 - y2) / (t3 - t2));
            const float u = std::clamp(t, 0.0f, 1.0f);
            const float u2 = u * u;
            const float u3 = u2 * u;
            const float h00 = 2.0f * u3 - 3.0f * u2 + 1.0f;
            const float h10 = u3 - 2.0f * u2 + u;
            const float h01 = -2.0f * u3 + 3.0f * u2;
            const float h11 = u3 - u2;
            return {h00 * x1 + h10 * m1x + h01 * x2 + h11 * m2x,
                    h00 * y1 + h10 * m1y + h01 * y2 + h11 * m2y};
        }
    }

    const float t2 = t * t;
    const float t3 = t2 * t;
    const float c0 = -0.5f * t3 + t2 - 0.5f * t;
    const float c1 = 1.5f * t3 - 2.5f * t2 + 1.0f;
    const float c2 = -1.5f * t3 + 2.0f * t2 + 0.5f * t;
    const float c3 = 0.5f * t3 - 0.5f * t2;
    return {x0 * c0 + x1 * c1 + x2 * c2 + x3 * c3,
            y0 * c0 + y1 * c1 + y2 * c2 + y3 * c3};
}

} // namespace prisma

#endif // PRISMA_PAINT_SPLINE_H
