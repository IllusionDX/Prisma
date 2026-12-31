#ifndef PRISMA_PAINT_CURVE_H
#define PRISMA_PAINT_CURVE_H

#include <vector>

namespace prisma {

// One control point of a response curve: what comes in across, what goes out up.
struct CurvePoint {
    float x = 0.0f;
    float y = 0.0f;
    bool operator==(const CurvePoint &other) const { return x == other.x && y == other.y; }
};

// A response curve: what a sensor reports against what the brush is given, both from
// nothing to everything. The points are sorted by x, the first sits at nothing and the
// last at everything, and between them the curve is a monotone cubic: monotone because a
// curve that dipped would make a light touch paint harder than a firm one, which is never
// what anyone means.
//
// The identity - (0,0) to (1,1) - is the default, and a curve with two points is the
// straight line between them rather than a special case. It shapes the tablet's pressure
// today, and every sensor a preset drives a parameter with tomorrow.
class Curve
{
public:
    Curve();

    const std::vector<CurvePoint> &points() const { return points_; }

    // Takes a whole curve, sorts it, clamps it and makes the ends span the range.
    void setPoints(const std::vector<CurvePoint> &points);
    // Adds a point between the ends, at the x and y given.
    void addPoint(float x, float y);
    // Moves one. The ends keep their x, so the curve always says what to do with nothing
    // and with everything; the interior is clamped between its neighbors.
    void movePoint(int index, float x, float y);
    // Takes one out. The two ends cannot go: a curve needs both of them.
    bool removePoint(int index);

    // What the brush gets for a sensor reading, clamped to the range.
    float value(float raw) const;
    bool identity() const;

    // The curve read across at `count` even steps, which is how it is drawn: the same
    // function that is applied, so the picture cannot lie about the brush.
    std::vector<CurvePoint> sample(int count) const;

private:
    void rebuild();

    std::vector<CurvePoint> points_;
    std::vector<float> slopes_;   // the tangent at each point, for the interpolator
};

} // namespace prisma

#endif // PRISMA_PAINT_CURVE_H
