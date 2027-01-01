#ifndef PRISMA_PAINT_BRUSHSTYLE_H
#define PRISMA_PAINT_BRUSHSTYLE_H

#include "paint/clip/clipdatabase.h"

#include <cstdint>
#include <string>
#include <vector>

namespace prisma {

// A point in document space.
struct PointF {
    double x = 0.0;
    double y = 0.0;
};

// A control point of an effector graph: x is the sensor reading, y the share of the
// parameter the graph hands back.
struct GraphPoint {
    double x = 0.0;
    double y = 0.0;
};

// The value of an effector graph at `x`: a quadratic B-spline through the control points.
// Two points are a line, three one quadratic span; more are joined by spans whose ends are
// the midpoints between neighbouring points, the first and last span reaching the end points.
double graphValue(const std::vector<GraphPoint>& points, double x);

// One dab of the walk: where it lands, the readings its effectors answer to, the scales the
// stroke's curves carry and the per-dab flag word.
struct PlotDab {
    double x = 0.0;
    double y = 0.0;
    double graphInput = 0.0;   // the reading the graphs (flag 0x10) are drawn on
    double bandInput = 0.0;    // the reading the bands (flag 0x20) are drawn on
    double traceInput = 0.0;   // the reading the trace term (flag 0x40) weighs by
    double angle = 0.0;        // degrees
    double auxInput = 0.0;     // the reading the aux term (flag 0x100) weighs by
    double sizeScale = 1.0;    // multiplies the dab's size
    double flowScale = 1.0;    // multiplies the dab's flow
    uint32_t flags = 0;
};

// The walk's state: the random word, the last value and the running spacing.
struct PlotState {
    uint32_t rng = 0;
    uint32_t last = 0;
    double spacing = 0.0;
};

// The parameters one dab resolves to.
struct PlotParams {
    double size = 0.0;        // radius, before the soft-brush size scale
    double opacity = 1.0;     // the ceiling the dab may take coverage to
    double flow = 1.0;        // the share of that ceiling one dab lays down
    double thickness = 1.0;   // minor over major axis
    double rotation = 0.0;    // degrees
    int aa = 0;               // 0 none, 1..3 the edge band class
    double interval = 1.0;    // the spacing the walk advances by
    double hardness = 0.0;
    bool flip = false;        // turn the thickness orientation by 90 degrees
};

// One effector of a brush style: a flags word and, for every term it carries, the floor the
// term never goes under (the band also its ceiling). The terms multiply the parameter:
//   bit 0x10  a graph on the graph reading  (1 - floor) * graph(graphInput) + floor
//   bit 0x20  a band on the band reading   (ceiling - floor) * bandGraph(bandInput) + floor
//   bit 0x40  the trace term               (1 - traceInput) * (1 - floor) + floor
//   bit 0x80  a random draw                rnd * (1 - floor) + floor
//   bit 0x100 the aux term                 (1 - floor) * auxInput + floor
struct BrushEffector {
    uint32_t flags = 0;
    float graphFloor = 0.0f;
    float bandFloor = 0.0f;
    float bandCeiling = 0.0f;
    float traceFloor = 0.0f;
    float randomFloor = 0.0f;
    float auxFloor = 0.0f;
    std::vector<GraphPoint> graph;
    std::vector<GraphPoint> bandGraph;

    // Reads the effector's blob (`column`) and its graphs from `BrushStyle` / the graph table.
    // False with a reason when the blob or a graph is missing or short; an empty column leaves
    // the effector empty.
    bool read(const ClipDatabase& database, const std::string& column, int64_t mainId,
              std::string& error);

    // The multiplier over `value` for one dab. `useRandom` gates the random term, which
    // advances the state's random word.
    double apply(double value, const PlotDab& dab, PlotState& state,
                 bool useRandom) const;
};

// The brush style row a stroke is drawn with: the flags, the base values and the effectors
// that shape each of them per dab.
struct BrushStyle {
    int64_t mainId = 0;
    uint32_t styleFlag = 0;
    int antiAlias = 0;
    int autoIntervalType = 0;
    int sprayFlag = 0;
    double hardness = 0.0;
    double intervalBase = 0.0;
    double thicknessBase = 0.0;
    double flowBase = 0.0;
    double rotationBase = 0.0;
    uint32_t rotationEffector = 0;
    double spraySizeBase = 0.0;      // the spray size input
    double sprayDensityBase = 0.0;   // the burst count input
    double sprayBias = 0.0;          // the burst radius shaping
    BrushEffector size;
    BrushEffector opacity;
    BrushEffector flow;
    BrushEffector thickness;
    BrushEffector interval;
    BrushEffector spraySize;
    BrushEffector sprayDensity;

    // Reads the style row with its effectors and their graphs.
    bool read(const ClipDatabase& database, int64_t mainId, std::string& error);

    // Whether a dab randomises: the rotation flags carry a random bit, or the style does not
    // have both steady bits set.
    bool randomEnabled() const;

    // Resolves one dab's parameters: size, opacity, flow, thickness, rotation, AA class and
    // the interval (which is written to the state's spacing). `mode` 0 keeps the style's AA
    // class, the AA disc path. Branches the port does not paint report why in `error`.
    bool computeParams(const PlotDab& dab, double sizeBase, int mode, PlotState& state,
                       bool randomOn, int callerFlag, PlotParams& out, std::string& error) const;

    // The spacing: writes the state's spacing and returns it. Automatic types pick a spacing
    // from the hardness and thickness; the rest use the base through the interval effector.
    double intervalOf(const PlotDab& dab, PlotState& state, double size,
                      double hardness, double thickness, bool hardSoft, int aa, int callerFlag,
                      std::string& error) const;
};

} // namespace prisma

#endif // PRISMA_PAINT_BRUSHSTYLE_H
