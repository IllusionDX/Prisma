#include "paint/brushstyle.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace prisma {
namespace {

constexpr double kEpsilon = 1e-8;

struct BeReader {
    const uint8_t* data = nullptr;
    size_t size = 0;
    size_t at = 0;
    bool ok = true;

    explicit BeReader(const std::vector<uint8_t>& bytes) : data(bytes.data()), size(bytes.size()) {}

    uint32_t u32() {
        if (at + 4 > size) {
            ok = false;
            return 0;
        }
        const uint32_t v = (uint32_t(data[at]) << 24) | (uint32_t(data[at + 1]) << 16) |
                           (uint32_t(data[at + 2]) << 8) | uint32_t(data[at + 3]);
        at += 4;
        return v;
    }
    float f32() {
        const uint32_t bits = u32();
        float v = 0.0f;
        std::memcpy(&v, &bits, sizeof(v));
        return v;
    }
};

double beDouble(const uint8_t* bytes) {
    uint64_t bits = 0;
    for (int i = 0; i < 8; ++i) bits = (bits << 8) | uint64_t(bytes[i]);
    double v = 0.0;
    std::memcpy(&v, &bits, sizeof(v));
    return v;
}

int solveQuadratic(double a, double b, double c, double roots[2]) {
    if (a < -kEpsilon || kEpsilon < a) {
        const double disc = b * b - a * 4.0 * c;
        if (disc >= -kEpsilon) {
            if (disc <= kEpsilon) {
                const double r = -b / (a + a);
                roots[0] = r;
                roots[1] = r;
                return 2;
            }
            const double s = std::sqrt(disc);
            const double k = -0.5 / a;
            roots[0] = (s + b) * k;
            roots[1] = (b - s) * k;
            return 2;
        }
    } else if (b < -kEpsilon || kEpsilon < b) {
        roots[0] = -c / b;
        return 1;
    }
    return 0;
}

double linearLerp(const GraphPoint& a, const GraphPoint& b, double x) {
    if (std::abs(b.x - a.x) <= kEpsilon) return a.y;
    return ((b.y - a.y) / (b.x - a.x)) * (x - a.x) + a.y;
}

double quadEval(const GraphPoint& p0, const GraphPoint& p1, const GraphPoint& p2,
                double x) {
    const double a = (p0.x - 2.0 * p1.x) + p2.x;
    const double b = (2.0 * p1.x) - (2.0 * p0.x);
    const double c = p0.x - x;
    double roots[2];
    const int n = solveQuadratic(a, b, c, roots);
    for (int i = 0; i < n; ++i) {
        const double t = roots[i];
        if (0.0 <= t && t < 1.0) {
            const double u = 1.0 - t;
            return (u + u) * t * p1.y + u * u * p0.y + t * t * p2.y;
        }
    }
    return linearLerp(p0, p2, x);
}

} // namespace

double graphValue(const std::vector<GraphPoint>& pts, double x) {
    const int n = int(pts.size());
    if (n < 2) return 0.0;
    if (n == 2) return linearLerp(pts[0], pts[1], x);
    if (n == 3) return quadEval(pts[0], pts[1], pts[2], x);
    if (pts[1].x <= x) {
        if (x < pts[size_t(n - 2)].x) {
            int i = 1;
            while (!(x < pts[size_t(i + 1)].x)) ++i;
            const GraphPoint& left = pts[size_t(i)];
            const GraphPoint& right = pts[size_t(i + 1)];
            const GraphPoint mid{(left.x + right.x) * 0.5, (left.y + right.y) * 0.5};
            if (mid.x <= x) {
                GraphPoint p2;
                if (n - 3 <= i)
                    p2 = pts[size_t(n - 1)];
                else
                    p2 = GraphPoint{(right.x + pts[size_t(i + 2)].x) * 0.5,
                                        (right.y + pts[size_t(i + 2)].y) * 0.5};
                return quadEval(mid, right, p2, x);
            }
            GraphPoint p0;
            if (i < 2)
                p0 = pts[0];
            else
                p0 = GraphPoint{(left.x + pts[size_t(i - 1)].x) * 0.5,
                                    (left.y + pts[size_t(i - 1)].y) * 0.5};
            return quadEval(p0, left, mid, x);
        }
        const GraphPoint& a = pts[size_t(n - 3)];
        const GraphPoint& b = pts[size_t(n - 2)];
        const GraphPoint p0{(a.x + b.x) * 0.5, (a.y + b.y) * 0.5};
        return quadEval(p0, b, pts[size_t(n - 1)], x);
    }
    const GraphPoint p2{(pts[1].x + pts[2].x) * 0.5, (pts[1].y + pts[2].y) * 0.5};
    return quadEval(pts[0], pts[1], p2, x);
}

bool BrushEffector::read(const ClipDatabase& database, const std::string& column,
                             int64_t mainId, std::string& error) {
    // The graphs are resolved by id from the graph table.
    const std::vector<uint8_t> blob = database.blob(
        "select " + column + " from BrushStyle where MainId = ?", {mainId});
    if (blob.empty()) return true;
    BeReader reader(blob);
    flags = reader.u32();
    if (!reader.ok) {
        error = column + " blob is truncated";
        return false;
    }
    auto readGraph = [&](int64_t id, std::vector<GraphPoint>& points) -> bool {
        const std::vector<uint8_t> raw = database.blob(
            "select ControlPoints from BrushEffectorGraphData where MainId = ?", {id});
        const double count = database.number(
            "select ControlNumber from BrushEffectorGraphData where MainId = ?", {id});
        points.clear();
        if (raw.size() < size_t(count) * 16) {
            error = column + ": effector graph " + std::to_string(id) + " is missing";
            return false;
        }
        for (int i = 0; i < int(count); ++i)
            points.push_back(GraphPoint{beDouble(&raw[size_t(i) * 16]),
                                            beDouble(&raw[size_t(i) * 16 + 8])});
        return true;
    };
    if ((flags & 0x10u) != 0) {
        graphFloor = reader.f32();
        const uint32_t id = reader.u32();
        if (!reader.ok) {
            error = column + " blob is truncated";
            return false;
        }
        if (!readGraph(id, graph)) return false;
    }
    if ((flags & 0x20u) != 0) {
        bandFloor = reader.f32();
        const uint32_t id = reader.u32();
        if (!reader.ok) {
            error = column + " blob is truncated";
            return false;
        }
        if (!readGraph(id, bandGraph)) return false;
    }
    if ((flags & 0x40u) != 0) {
        traceFloor = reader.f32();
        if (!reader.ok) {
            error = column + " blob is truncated";
            return false;
        }
    }
    if ((flags & 0x80u) != 0) {
        randomFloor = reader.f32();
        if (!reader.ok) {
            error = column + " blob is truncated";
            return false;
        }
    }
    if ((flags & 0x100u) != 0) {
        auxFloor = reader.f32();
        if (!reader.ok) {
            error = column + " blob is truncated";
            return false;
        }
    }
    // The band's ceiling closes the blob: read only when the stream still has bytes.
    if ((flags & 0x20u) != 0 && reader.at + 4 <= reader.size) bandCeiling = reader.f32();
    return true;
}

double BrushEffector::apply(double value, const PlotDab& dab, PlotState& state,
                                bool useRandom) const {
    double v = value;
    if ((flags & 0x10u) != 0 && !graph.empty()) {
        const double g = graphValue(graph, dab.graphInput);
        v *= (1.0 - double(graphFloor)) * g + double(graphFloor);
    }
    if ((flags & 0x20u) != 0 && !bandGraph.empty()) {
        const double g = graphValue(bandGraph, dab.bandInput);
        v *= (double(bandCeiling) - double(bandFloor)) * g + double(bandFloor);
    }
    if ((flags & 0x40u) != 0)
        v *= (1.0 - dab.traceInput) * (1.0 - double(traceFloor)) + double(traceFloor);
    if (useRandom && (flags & 0x80u) != 0) {
        state.rng = state.rng * 0x41c64e6du + 0x12d687u;
        const double rnd = double((state.rng >> 16) & 0x7fffu) * (1.0 / 32768.0);
        v *= rnd * (1.0 - double(randomFloor)) + double(randomFloor);
    }
    if ((flags & 0x100u) != 0)
        v *= (1.0 - double(auxFloor)) * dab.auxInput + double(auxFloor);
    return v;
}


bool BrushStyle::randomEnabled() const {
    const uint32_t low = styleFlag & 0xFFu;
    return ((rotationEffector & 0x40u) != 0) || ((low & 0x30u) != 0x30u);
}

double BrushStyle::intervalOf(const PlotDab& dab, PlotState& state, double size,
                                  double hardness, double thickness, bool hardSoft, int aa,
                                  int callerFlag, std::string& error) const {
    const int kind = autoIntervalType;
    if (kind == 4 || kind == 5) {
        // Spacing from the soft edge width: a quarter of the edge, never under the base.
        state.spacing = 1.0;
        if (3.0 < size) {
            double v = (1.0 - hardness) * size;
            if (4.0 < v) {
                v *= 0.25;
                state.spacing = v;
                if (kind == 5 && intervalBase < state.spacing) state.spacing = intervalBase;
            }
        }
        return state.spacing;
    }
    double d17 = 0.0;
    if (kind == 0) {
        d17 = intervalBase;
        if (interval.flags != 1) d17 = interval.apply(d17, dab, state, false);
    } else {
        // Automatic types: a base fraction by hardness, narrowed by the thickness.
        const double k = kind == 1 ? 0.12 : (kind == 3 ? 0.04 : 0.08);
        d17 = k * (3.5 - std::max(hardness, 0.2) * 2.5);
        if (thickness < 1.0) d17 *= std::max(0.01, thickness);
    }
    if (kind != 0) {
        (void)hardSoft;
        (void)aa;
        (void)callerFlag;
        (void)error;
    }
    const int i13 = (styleFlag & 0x8000u) != 0 ? callerFlag : 1;
    double d18;
    if (i13 == 0)
        d18 = std::min(d17, 0.25);
    else
        d18 = d17;
    const double base = std::max(0.1, size);
    double spacing = base * d18 + base * d18;
    double floor = 1.0;
    if (aa != 0 && thickness < 1.0) floor = std::max(0.5, thickness);
    if (spacing < floor) spacing = floor;
    state.spacing = spacing;
    return spacing;
}

bool BrushStyle::computeParams(const PlotDab& dab, double sizeBase, int mode,
                                   PlotState& state, bool randomOn, int callerFlag,
                                   PlotParams& out, std::string& error) const {
    if ((styleFlag & 0x10u) != 0) {
        error = "texture effector (style flag 0x10): not painted";
        return false;
    }
    // Spray flag bit 0 picks the spray size input through the spray size effector (without
    // its random term).
    double size = sizeBase;
    if ((sprayFlag & 1) != 0) {
        size = spraySizeBase;
        if (spraySize.flags != 1) size = spraySize.apply(size, dab, state, false);
    } else if (this->size.flags != 1) {
        if ((dab.flags & 2u) != 0) {
            error = "dab flag 2 (random effector refresh): not painted";
            return false;
        }
        size = this->size.apply(size, dab, state, randomOn && (dab.flags & 1u) != 0);
    }
    size *= dab.sizeScale;

    int aa = mode == 0 ? antiAlias : 0;
    bool hardSoft = false;
    double hardness = this->hardness;
    if (hardness < 0.99999999) {
        hardSoft = true;
        // A wide soft edge (over 25 px) loses the AA class: the profile is the edge.
        if (size > 3.0 && 25.0 < (1.0 - hardness) * size) aa = 0;
    } else {
        hardness = 1.0;
    }

    double thickness = 1.0;
    if ((this->thickness.flags & 1u) != 0) {
        thickness = thicknessBase;
        if (this->thickness.flags != 1)
            thickness = this->thickness.apply(thickness, dab, state, false);
        if (thickness * size < 1.0) {
            if (1.0 <= size)
                thickness = 1.0 / size;
            else
                thickness = 1.0 <= thickness ? thickness : 1.0;
        }
    }

    double rotation = 0.0;
    if ((rotationEffector & 1u) != 0) {
        rotation = rotationBase;
        if ((rotationEffector & 0x30u) != 0) {
            error = "rotation effector 0x30 bits (dab angle term): not painted";
            return false;
        }
        if ((rotationEffector & 0x40u) != 0) {
            error = "rotation effector 0x40 bit (spray angle): not painted";
            return false;
        }
        if ((rotationEffector & 0x80u) != 0) {
            error = "rotation random (0x80): not painted";
            return false;
        }
        while (360.0 < rotation) rotation -= 360.0;
        while (rotation < 0.0) rotation += 360.0;
    }

    double opacity = 1.0;
    if ((this->opacity.flags & 1u) != 0 && this->opacity.flags != 1) {
        const double v = this->opacity.apply(1.0, dab, state, false);
        if (v <= 1.0) opacity = v;
    }

    double flow = 1.0;
    if ((this->flow.flags & 1u) != 0) {
        flow = flowBase;
        if (this->flow.flags != 1) {
            if ((dab.flags & 2u) != 0) {
                error = "dab flag 2 on the flow effector: not painted";
                return false;
            }
            flow = this->flow.apply(flow, dab, state, false);
        }
        flow *= dab.flowScale;
    }

    // The interval is taken before the small-size clamp and the soft-brush size scale, both
    // of which change `size` after it.
    const double interval = intervalOf(dab, state, size, hardness, thickness, hardSoft, aa,
                                       callerFlag, error);

    if (size < 1.0) {
        double scale = size;
        if ((styleFlag & 8u) != 0) scale = std::max(0.51, size);
        if (aa != 0 || hardSoft) {
            flow *= scale;
            size = 1.0;
        }
    }

    if ((styleFlag & 0x1004u) == 4u) {
        error = "style flag 0x1004 == 4: not painted";
        return false;
    }

    flow = std::min(1.0, flow);
    // Soft brushes widen the radius by 1.5 - hardness * 0.5.
    if (hardSoft) size *= 1.5 - hardness * 0.5;
    out.size = size;
    out.opacity = opacity;
    out.flow = flow;
    out.thickness = thickness;
    out.rotation = rotation;
    out.aa = aa;
    out.interval = interval;
    out.hardness = hardness;
    out.flip = (styleFlag & 0x40u) != 0;
    return true;
}

bool BrushStyle::read(const ClipDatabase& database, int64_t mainId, std::string& error) {
    *this = BrushStyle();
    this->mainId = mainId;
    styleFlag = uint32_t(database.number("select StyleFlag from BrushStyle where MainId = ?", {mainId}));
    antiAlias = int(database.number("select AntiAlias from BrushStyle where MainId = ?", {mainId}));
    autoIntervalType = int(database.number(
        "select AutoIntervalType from BrushStyle where MainId = ?", {mainId}));
    sprayFlag = int(database.number("select SprayFlag from BrushStyle where MainId = ?", {mainId}));
    hardness = database.number("select Hardness from BrushStyle where MainId = ?", {mainId});
    intervalBase = database.number("select IntervalBase from BrushStyle where MainId = ?", {mainId});
    thicknessBase = database.number("select ThicknessBase from BrushStyle where MainId = ?", {mainId});
    flowBase = database.number("select FlowBase from BrushStyle where MainId = ?", {mainId});
    rotationBase = database.number("select RotationBase from BrushStyle where MainId = ?", {mainId});
    rotationEffector = uint32_t(database.number(
        "select RotationEffector from BrushStyle where MainId = ?", {mainId}));
    spraySizeBase = database.number("select SpraySizeBase from BrushStyle where MainId = ?", {mainId});
    sprayDensityBase = database.number("select SprayDensityBase from BrushStyle where MainId = ?", {mainId});
    sprayBias = database.number("select SprayBias from BrushStyle where MainId = ?", {mainId});
    if (!size.read(database, "SizeEffector", mainId, error)) return false;
    if (!opacity.read(database, "OpacityEffector", mainId, error)) return false;
    if (!flow.read(database, "FlowEffector", mainId, error)) return false;
    if (!thickness.read(database, "ThicknessEffector", mainId, error)) return false;
    if (!interval.read(database, "IntervalEffector", mainId, error)) return false;
    if (!spraySize.read(database, "SpraySizeEffector", mainId, error)) return false;
    if (!sprayDensity.read(database, "SprayDensityEffector", mainId, error)) return false;
    return true;
}


} // namespace prisma
