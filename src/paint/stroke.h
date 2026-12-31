#ifndef PRISMA_PAINT_STROKE_H
#define PRISMA_PAINT_STROKE_H

#include "paint/spline.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace prisma {

// Walks a stroke along a Catmull-Rom spline through the reported points,
// carrying the leftover distance between samples so slow, jittery moves neither
// clump nor leave gaps. The stamp interval comes from the pressure at each
// point, so the tail narrows with the taper and its dabs keep overlapping
// instead of separating into beads.
//
// A point's tangent is the chord through the points either side of it, so a
// segment cannot be stamped until the point after it has arrived: the curve is
// drawn one sample behind the pen. That cost is what an honest tangent buys.
class Stroke {
public:
    // How the walk bends between the reported points.
    SplineKind kind = SplineKind::Centripetal;

    void begin(float x, float y, float pressure) {
        pts_[0] = {x, y, pressure};
        count_ = 1;
        since_ = 0.0f;
        spacing_ = 0.0f;
        have_ = true;
    }

    // Calls out(x, y, pressure) for every stamp reached up to the point before
    // the newest, which is as far as the tangents are known. `spacingFor` maps a
    // pressure to the stamp interval, so the spacing follows the taper instead
    // of being frozen at the start.
    template <class F, class SpacingFn>
    void to(float x, float y, float pressure, SpacingFn&& spacingFor, F&& out) {
        if (!have_) {
            begin(x, y, pressure);
            return;
        }
        // A release that runs out without the pen moving reports the same point
        // again and again. A repeated point is not a control point: two of them
        // in a row make the curve loop back through itself, stamping dabs
        // around a place the pen never was. Keep the one point, and let the
        // latest pressure land on it.
        if (count_ > 0) {
            const Sample& last = pts_[count_ - 1];
            if (std::fabs(x - last.x) < kRepeatEps && std::fabs(y - last.y) < kRepeatEps) {
                pts_[count_ - 1].pressure = pressure;
                return;
            }
        }
        // Keep the last four points: the segment stamped now sits between the
        // middle two, with one on either side for its tangents.
        if (count_ < 4) {
            pts_[count_++] = {x, y, pressure};
        } else {
            for (int i = 1; i < 4; ++i) pts_[i - 1] = pts_[i];
            pts_[3] = {x, y, pressure};
        }
        if (count_ == 3) {
            // The first segment has nothing before it: mirror the start so the
            // line leaves straight instead of kinking on the first sample.
            const Sample a{2.0f * pts_[0].x - pts_[1].x, 2.0f * pts_[0].y - pts_[1].y,
                           pts_[0].pressure};
            segment(a, pts_[0], pts_[1], pts_[2], spacingFor, out);
        } else if (count_ == 4) {
            segment(pts_[0], pts_[1], pts_[2], pts_[3], spacingFor, out);
        }
    }

    // Draws the last segment, which was waiting on the point that ends it.
    template <class F, class SpacingFn>
    void flush(SpacingFn&& spacingFor, F&& out) {
        if (count_ == 2) {
            const Sample a{2.0f * pts_[0].x - pts_[1].x, 2.0f * pts_[0].y - pts_[1].y,
                           pts_[0].pressure};
            segment(a, pts_[0], pts_[1], pts_[1], spacingFor, out);
        } else if (count_ == 3) {
            segment(pts_[0], pts_[1], pts_[2], pts_[2], spacingFor, out);
        } else if (count_ == 4) {
            segment(pts_[1], pts_[2], pts_[3], pts_[3], spacingFor, out);
        }
        count_ = 0;
        have_ = false;
    }

private:
    struct Sample {
        float x = 0.0f, y = 0.0f, pressure = 1.0f;
    };

    // Points this close in both axes are the same point.
    static constexpr float kRepeatEps = 1e-3f;

    // Stamps the Catmull-Rom curve from b to c, with a and d shaping the turns
    // at either end. The interval comes from `spacingFor` at each interpolated
    // point, so it narrows with the taper.
    template <class F, class SpacingFn>
    void segment(const Sample& a, const Sample& b, const Sample& c, const Sample& d,
                 SpacingFn&& spacingFor, F&& out) {
        // Size the walk from the control polygon, which bounds the curve's
        // length, and from the smallest interval the segment can ask for, so a
        // step never jumps past a stamp.
        const float chord = std::hypot(c.x - b.x, c.y - b.y);
        const float span = chord + 0.5f * (std::hypot(c.x - a.x, c.y - a.y) +
                                           std::hypot(d.x - b.x, d.y - b.y));
        const float sMin = std::max(0.5f, std::min(spacingFor(b.pressure), spacingFor(c.pressure)));
        const float step = std::min(0.5f, sMin * 0.25f);
        const int steps = std::max(2, (int)std::ceil(span / step));

        float px = b.x, py = b.y;
        for (int i = 1; i <= steps; ++i) {
            const float t = (float)i / (float)steps;
            const SplinePoint q =
                catmullRom(a.x, a.y, b.x, b.y, c.x, c.y, d.x, d.y, t, kind);
            const float seg = std::hypot(q.x - px, q.y - py);
            const float pt = b.pressure + (c.pressure - b.pressure) * t;
            const float spacing = std::max(0.5f, spacingFor(pt));
            since_ += seg;
            // A spacing that shrank since the last stamp must not reinterpret
            // distance covered under the larger interval as a backlog of
            // coincident dabs, which is the blob at the taper.
            if (spacing_ > 0.0f && spacing < spacing_) since_ = std::min(since_, spacing);
            spacing_ = spacing;
            // Every stamp this step contains, placed exactly where the spacing
            // runs out instead of at the step that crossed it: rounding to the
            // step would drift the rhythm.
            while (since_ >= spacing && seg > 1e-6f) {
                const float f = (seg - (since_ - spacing)) / seg;
                out(px + (q.x - px) * f, py + (q.y - py) * f, pt);
                since_ -= spacing;
            }
            px = q.x;
            py = q.y;
        }
    }

    std::array<Sample, 4> pts_;
    int count_ = 0;
    float since_ = 0.0f;    // distance covered since the last stamp
    float spacing_ = 0.0f;  // the interval last used, to catch a shrink
    bool have_ = false;
};

} // namespace prisma

#endif // PRISMA_PAINT_STROKE_H
