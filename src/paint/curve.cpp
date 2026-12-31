#include "paint/curve.h"

#include <algorithm>
#include <cmath>

namespace prisma {

namespace {

// Two points closer than this in x are one point: on the same x there is no slope between
// them to interpolate. Small on purpose - a curve read from a file (Clip Studio writes
// points a thousandth of the way in) has to keep the shape the file gave it, and the editor
// tells its handles apart by y.
constexpr float kMinGap = 1e-4f;

float clamped(float value) { return std::clamp(value, 0.0f, 1.0f); }

} // namespace

Curve::Curve()
{
    points_ = {{0.0f, 0.0f}, {1.0f, 1.0f}};
    rebuild();
}

void Curve::setPoints(const std::vector<CurvePoint> &points)
{
    points_ = points;
    rebuild();
}

void Curve::addPoint(float x, float y)
{
    points_.push_back({clamped(x), clamped(y)});
    rebuild();
}

void Curve::movePoint(int index, float x, float y)
{
    if (index < 0 || index >= int(points_.size())) return;
    points_[size_t(index)].y = clamped(y);
    // The two ends keep their x: the curve has to say what to do with a pen that is
    // barely touching and with one pressed all the way down.
    if (index > 0 && index + 1 < int(points_.size())) points_[size_t(index)].x = clamped(x);
    rebuild();
}

bool Curve::removePoint(int index)
{
    if (index <= 0 || index + 1 >= int(points_.size())) return false;
    points_.erase(points_.begin() + index);
    rebuild();
    return true;
}

// Sorts by x, clamps everything, makes the first point sit at nothing and the last at
// everything, drops the points that ended up on top of a neighbor, and works out the
// tangents the interpolator uses.
void Curve::rebuild()
{
    if (points_.size() < 2) points_ = {{0.0f, 0.0f}, {1.0f, 1.0f}};
    std::sort(points_.begin(), points_.end(),
              [](const CurvePoint &a, const CurvePoint &b) { return a.x < b.x; });
    for (CurvePoint &point : points_) point.y = clamped(point.y);
    points_.front().x = 0.0f;
    points_.back().x = 1.0f;

    std::vector<CurvePoint> kept;
    kept.push_back(points_.front());
    for (size_t i = 1; i + 1 < points_.size(); ++i) {
        const float x = std::clamp(points_[i].x, kMinGap, 1.0f - kMinGap);
        if (x - kept.back().x < kMinGap) continue;
        kept.push_back({x, points_[i].y});
    }
    kept.push_back(points_.back());
    // The last interior point may still be too close to the end once the ends moved.
    while (kept.size() > 2 && kept.back().x - kept[kept.size() - 2].x < kMinGap)
        kept.erase(kept.end() - 2, kept.end() - 1);
    points_ = std::move(kept);

    // The tangents: the slope of the neighbors averaged, then pulled back so the curve
    // cannot overshoot between two points - Fritsch and Carlson's rule, which is what
    // makes the interpolant monotone.
    const size_t count = points_.size();
    slopes_.assign(count, 0.0f);
    if (count == 2) {
        slopes_[0] = slopes_[1] = (points_[1].y - points_[0].y) / (points_[1].x - points_[0].x);
        return;
    }
    std::vector<float> deltas(count - 1);
    for (size_t i = 0; i + 1 < count; ++i)
        deltas[i] = (points_[i + 1].y - points_[i].y) / (points_[i + 1].x - points_[i].x);
    slopes_[0] = deltas[0];
    slopes_[count - 1] = deltas[count - 2];
    for (size_t i = 1; i + 1 < count; ++i) slopes_[i] = (deltas[i - 1] + deltas[i]) / 2.0f;
    for (size_t i = 0; i + 1 < count; ++i) {
        if (deltas[i] == 0.0f) {
            slopes_[i] = slopes_[i + 1] = 0.0f;
            continue;
        }
        const float alpha = slopes_[i] / deltas[i];
        const float beta = slopes_[i + 1] / deltas[i];
        const float square = alpha * alpha + beta * beta;
        if (square > 9.0f) {
            const float tau = 3.0f / std::sqrt(square);
            slopes_[i] = tau * alpha * deltas[i];
            slopes_[i + 1] = tau * beta * deltas[i];
        }
    }
}

float Curve::value(float raw) const
{
    if (points_.size() < 2) return clamped(raw);
    const float x = clamped(raw);
    size_t i = 0;
    while (i + 2 < points_.size() && x > points_[i + 1].x) ++i;
    const float span = points_[i + 1].x - points_[i].x;
    if (span <= 0.0f) return points_[i].y;
    const float t = (x - points_[i].x) / span;
    const float t2 = t * t;
    const float t3 = t2 * t;
    // The Hermite basis: the two ends, each pulled by its tangent.
    const float h00 = 2.0f * t3 - 3.0f * t2 + 1.0f;
    const float h10 = t3 - 2.0f * t2 + t;
    const float h01 = -2.0f * t3 + 3.0f * t2;
    const float h11 = t3 - t2;
    return clamped(h00 * points_[i].y + h10 * span * slopes_[i] + h01 * points_[i + 1].y
                   + h11 * span * slopes_[i + 1]);
}

bool Curve::identity() const
{
    return points_.size() == 2 && points_[0].x == 0.0f && points_[0].y == 0.0f
           && points_[1].x == 1.0f && points_[1].y == 1.0f;
}

std::vector<CurvePoint> Curve::sample(int count) const
{
    std::vector<CurvePoint> out;
    if (count < 2) count = 2;
    out.reserve(size_t(count));
    for (int i = 0; i < count; ++i) {
        const float x = float(i) / float(count - 1);
        out.push_back({x, value(x)});
    }
    return out;
}

} // namespace prisma
