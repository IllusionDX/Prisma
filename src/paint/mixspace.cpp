#include "paint/mixspace.h"

#include <algorithm>
#include <cmath>

namespace prisma {
namespace {

// The primaries the space is built on: the linear RGB to X, Y, Z matrix, rows X, Y, Z.
constexpr double kRgbToXyz[3][3] = {
    { 0.4124, 0.3576, 0.1805 },
    { 0.2126, 0.7152, 0.0722 },
    { 0.0193, 0.1192, 0.9505 },
};
// X, Y, Z to the cone response, before the white balance below.
constexpr double kXyzToCone[3][3] = {
    { 0.38971, 0.68898, -0.07868 },
    { -0.22981, 1.18340, 0.04641 },
    { 0.0, 0.0, 1.0 },
};
constexpr double kWhiteXyz[3] = { 0.95047, 1.0, 1.08883 };

struct Space {
    double toSpace[3][3];
    double fromSpace[3][3];
};

Space buildSpace()
{
    Space s{};
    // Linear RGB to the cone response, white-balanced so the white point reads 1, 1, 1: each
    // row is divided by the response of the white point to its own cone row.
    for (int i = 0; i < 3; ++i) {
        const double white = kXyzToCone[i][0] * kWhiteXyz[0] +
                             kXyzToCone[i][1] * kWhiteXyz[1] + kXyzToCone[i][2] * kWhiteXyz[2];
        for (int j = 0; j < 3; ++j) {
            double sum = 0.0;
            for (int k = 0; k < 3; ++k) sum += kXyzToCone[i][k] * kRgbToXyz[k][j];
            s.toSpace[i][j] = sum / white;
        }
    }
    // The inverse, the adjugate over the determinant.
    const double(*m)[3] = s.toSpace;
    const double det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) -
                       m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                       m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    s.fromSpace[0][0] = (m[1][1] * m[2][2] - m[1][2] * m[2][1]) / det;
    s.fromSpace[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) / det;
    s.fromSpace[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) / det;
    s.fromSpace[1][0] = (m[1][2] * m[2][0] - m[1][0] * m[2][2]) / det;
    s.fromSpace[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) / det;
    s.fromSpace[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) / det;
    s.fromSpace[2][0] = (m[1][0] * m[2][1] - m[1][1] * m[2][0]) / det;
    s.fromSpace[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) / det;
    s.fromSpace[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) / det;
    return s;
}

const Space &space()
{
    static const Space s = buildSpace();
    return s;
}

// The transfer curve of the space: the sRGB family with the exponent and the linear toe
// scaled by the linearity a = level / 4. decode takes a code value to linear light and
// encode brings it back; at a = 0 both are the identity curve.
struct Curve {
    double p, q, r, b, toe;
};

Curve curveFor(int linearity)
{
    const double a = double(std::clamp(linearity, 0, 4)) * 0.25;
    Curve c;
    c.p = 1.0 + 1.4 * a;
    c.q = 1.0 + 0.055 * a;
    c.r = 0.055 * a;
    c.b = 0.03928;
    c.toe = std::pow((c.r + c.b) / c.q, c.p);
    return c;
}

double encode(double x, const Curve &c)
{
    x = std::clamp(x, 0.0, 1.0);
    if (x <= c.toe) return (std::pow(c.toe, 1.0 / c.p) * c.q - c.r) / c.toe * x;
    return std::pow(x, 1.0 / c.p) * c.q - c.r;
}

double decode(double x, const Curve &c)
{
    x = std::clamp(x, 0.0, 1.0);
    if (x > c.b) return std::pow((x + c.r) / c.q, c.p);
    return std::pow((c.r + c.b) / c.q, c.p) / c.b * x;
}

// The perceptual transfer: the PQ curve on a scale of 80 in 10000.
constexpr double kPqM1 = 0.1593017578125;
constexpr double kPqM2 = 78.84375;
constexpr double kPqC1 = 0.8359375;
constexpr double kPqC2 = 18.875;
constexpr double kPqC3 = 18.6875;

double pqEncode(double x)
{
    x = std::clamp(x, 0.0, 1.0) * 80.0 / 10000.0;
    const double n = std::pow(x, kPqM1);
    return std::pow((n * kPqC2 + kPqC1) / (n * kPqC3 + 1.0), kPqM2);
}

double pqDecode(double x)
{
    const double v = std::pow(std::clamp(x, 0.0, 1.0), 1.0 / kPqM2);
    const double t = std::max(0.0, v - kPqC1);
    return std::pow(t / (kPqC2 - v * kPqC3), 1.0 / kPqM1) * 10000.0 / 80.0;
}

} // namespace

void mixSpaceTo(float r, float g, float b, int linearity, float &x, float &y, float &z)
{
    const Curve curve = curveFor(linearity);
    // The colour arrives as code values: the curve takes it to linear light first.
    const double lin[3] = { decode(r, curve), decode(g, curve), decode(b, curve) };
    const Space &s = space();
    double out[3];
    for (int i = 0; i < 3; ++i) {
        const double v = s.toSpace[i][0] * lin[0] + s.toSpace[i][1] * lin[1] +
                         s.toSpace[i][2] * lin[2];
        out[i] = pqEncode(v);
    }
    x = float(out[0]);
    y = float(out[1]);
    z = float(out[2]);
}

void mixSpaceFrom(float x, float y, float z, int linearity, float &r, float &g, float &b)
{
    const Curve curve = curveFor(linearity);
    const Space &s = space();
    const double in[3] = { pqDecode(x), pqDecode(y), pqDecode(z) };
    double out[3];
    for (int i = 0; i < 3; ++i) {
        const double v = s.fromSpace[i][0] * in[0] + s.fromSpace[i][1] * in[1] +
                         s.fromSpace[i][2] * in[2];
        out[i] = encode(v, curve);
    }
    r = float(std::clamp(out[0], 0.0, 1.0));
    g = float(std::clamp(out[1], 0.0, 1.0));
    b = float(std::clamp(out[2], 0.0, 1.0));
}

} // namespace prisma
