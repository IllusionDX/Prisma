#ifndef PRISMA_PAINT_BRUSHPLOT_H
#define PRISMA_PAINT_BRUSHPLOT_H

#include "paint/brushstyle.h"

#include <cstdint>
#include <string>
#include <vector>

namespace prisma {

// The 16-bit coverage surface a dab paints into. Coordinates are canvas pixels; 0x8000 is
// full coverage. Rows accumulate toward the ceiling (the dab's opacity times 32768), so
// several dabs over the same pixel stack instead of replacing each other.
struct CoverageGrid {
    int x0 = 0;
    int y0 = 0;
    int width = 0;
    int height = 0;
    std::vector<uint16_t> data;

    void reset(int left, int top, int w, int h);
    uint16_t value(int x, int y) const;
};

// The radial hardness profile of a dab, as a sampled plane. The coverage falls from full to
// nothing between the hardness radius and the rim in two quadratic joins. The plane is a
// grid of `1 << bits` cells a side, filled once per hardness and sampled per span either
// through the grid's own scale and origin (unit thickness) or through the rotation matrix
// (an ellipse).
class HardnessEffect {
public:
    explicit HardnessEffect(int bits = 10);

    // Keeps `hardness` (1.0 at or above 0.99999999 builds no plane) and fills the plane for
    // the given kind (0 the 16-bit coverage plane, any other the wide gradient plane). A
    // call within 1e-8 of the stored hardness and the same kind keeps the plane.
    void setHardness(double hardness, int kind);
    bool hasPlane() const;

    // Maps `radius` pixels onto `gridSize` cells and puts the centre at cell zero.
    void setOrigin(const PointF& centre, double radius);
    int64_t scale() const { return scale_; }
    int64_t offsetX() const { return offsetX_; }
    int64_t offsetY() const { return offsetY_; }
    int gridSize() const { return gridSize_; }
    int bits() const { return bits_; }
    double hardness() const { return hardness_; }
    uint16_t plane16At(size_t index) const { return index < plane16_.size() ? plane16_[index] : 0; }

    // The row coordinate of a span and the 2x2 matrix of an ellipse's rotation, both over 256.
    void setRow(int row);
    void setMatrix(double divisor, double first, double second);
    // One column's sample of the 16-bit plane (0 outside the grid) and of the wide plane,
    // through the matrix.
    uint16_t sample(int x) const;
    uint32_t sampleWide(int x) const;

private:
    int bits_ = 10;
    int gridSize_ = 0x400;
    double hardness_ = -1.0;
    int kind_ = 0;
    int64_t scale_ = 0;
    int64_t offsetX_ = 0;
    int64_t offsetY_ = 0;
    int rowBase_ = 0;
    int matrix_[4] = {0x100, 0, 0, 0x100};
    std::vector<uint16_t> plane16_;
    std::vector<uint32_t> plane32_;
};

// The dab plotter: turns one dab into coverage on the grid. It stamps an AA disc, a hard
// disc, or a rotated ellipse for a flattened tip, reading the hardness profile through the
// bound hardness effect.
class BrushPlot {
public:
    // The edge band width of the AA classes: min(radius, 1.5 / 2.5 / 3.5) for 1 / 2 / 3.
    static double edgeWidth(int aa, double radius);

    // Stamps one dab: stores centre, radius, hardness, AA class, the profile flag, the
    // accumulate mode, the ceiling (opacity) and the flow, then runs the AA disc for unit
    // thickness or the rotated ellipse paths otherwise.
    bool stamp(CoverageGrid& grid, const PlotDab& dab, const PlotParams& params,
               std::string& error);

    // Writes one span's coverage into a cell: rate = cov * flow, then either the cell lerps
    // toward the ceiling (old + (ceiling - old) * rate) or, with the max accumulate mode,
    // keeps the strongest covered value (ceiling * rate). With a hardness profile the rate
    // is weighed by the plane sample.
    void accumulate(CoverageGrid& grid, int x, int y, uint32_t covValue);

    uint32_t ceiling() const { return ceiling_; }
    uint32_t flow() const { return flow_; }
    double radius() const { return radius_; }
    double hardness() const { return hardness_; }
    uint32_t hardnessProfile() const { return hardnessProfile_; }
    uint32_t maxMode() const { return maxMode_; }
    int antiAlias() const { return antiAlias_; }

private:
    // The AA disc: per row the left and right AA columns and the full middle span.
    void stampAaDisc(CoverageGrid& grid, double cx, double cy, double w);
    // AA class 0 with unit thickness: per row the half chord shrunk by 0.4.
    void stampHardDisc(CoverageGrid& grid);
    // The rotated AA ellipse (thickness != 1, AA on).
    void stampEllipseAa(CoverageGrid& grid, double w, double thickness, double sin, double cos);
    // The rotated ellipse without an edge band (AA class 0).
    void stampEllipseHard(CoverageGrid& grid, double thickness, double sin, double cos);
    // The small-dab fallback: the rotated rectangle with the per-edge linear coverage.
    void stampQuadFallback(CoverageGrid& grid, double a, double b, double w, double sin,
                           double cos);

    HardnessEffect effect_;
    double cx_ = 0.0;
    double cy_ = 0.0;
    double radius_ = 0.0;
    double hardness_ = 1.0;
    bool centred_ = false;
    uint32_t hardnessProfile_ = 0;
    uint32_t matrixMode_ = 0;
    uint32_t maxMode_ = 0;
    uint32_t ceiling_ = 0;
    uint32_t flow_ = 0;
    int antiAlias_ = 0;
};

// The scattered cloud one dab turns into when the spray flag is set: the burst radius, the
// amplitude of the radius shaping, the number of dots, and the dots' offsets off the dab.
struct SprayBurst {
    int count = 1;
    double radius = 0.0;
    double bias = 0.0;
};

// The burst of one dab: the size through the size effector, the dot count through the spray
// density effector (at least one) and the bias.
SprayBurst sprayBurstOf(const BrushStyle& style, const PlotDab& dab, double sizeBase,
                                PlotState& state);

// One dot's offset inside the burst: two draws shape the radius by the bias, a third the
// angle.
void sprayOffsetOf(const SprayBurst& burst, double& dx, double& dy, PlotState& state);

// Stamps one dab: a single dab at the centre, or a burst of scattered dots when the spray
// flag is set. `dabs` counts the stamps written; false with a reason when a branch is not
// painted or a stamp fails.
bool stampDab(BrushPlot& plot, CoverageGrid& grid, const BrushStyle& style,
                  const PlotDab& dab, const PlotParams& params, double sizeBase,
                  PlotState& state, int& dabs, std::string& error);

} // namespace prisma

#endif // PRISMA_PAINT_BRUSHSTYLE_H
