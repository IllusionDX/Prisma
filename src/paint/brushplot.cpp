#include "paint/brushplot.h"

#include "paint/brush.h"

#include <algorithm>
#include <cmath>

namespace prisma {
namespace {

constexpr double kEpsilon = 1e-8;

int64_t roundHalfAway(double value) {
    const double bias = 0.50000001;
    return int64_t(value >= 0.0 ? value + bias : value - bias);
}

int floorEps(double v) { return int(v >= 0.0 ? v + 1e-8 : v - 0.99999999); }

// The root solver the graph splines and the ellipse rows share.
constexpr double kSinTable[451] = {
    0.0, 0.0174524064372835, 0.034899496702501,
    0.0523359562429438, 0.0697564737441253, 0.0871557427476582,
    0.104528463267653, 0.121869343405147, 0.139173100960065,
    0.156434465040231, 0.17364817766693, 0.190808995376545,
    0.207911690817759, 0.224951054343865, 0.241921895599668,
    0.258819045102521, 0.275637355816999, 0.292371704722737,
    0.309016994374947, 0.325568154457157, 0.342020143325669,
    0.3583679495453, 0.374606593415912, 0.390731128489274,
    0.4067366430758, 0.422618261740699, 0.438371146789077,
    0.453990499739547, 0.469471562785891, 0.484809620246337,
    0.5, 0.515038074910054, 0.529919264233205,
    0.544639035015027, 0.559192903470747, 0.573576436351046,
    0.587785252292473, 0.601815023152048, 0.615661475325658,
    0.629320391049838, 0.642787609686539, 0.656059028990507,
    0.669130606358858, 0.681998360062498, 0.694658370458997,
    0.707106781186547, 0.719339800338651, 0.73135370161917,
    0.743144825477394, 0.754709580222772, 0.766044443118978,
    0.777145961456971, 0.788010753606722, 0.798635510047293,
    0.809016994374947, 0.819152044288992, 0.829037572555042,
    0.838670567945424, 0.848048096156426, 0.857167300702112,
    0.866025403784439, 0.874619707139396, 0.882947592858927,
    0.891006524188368, 0.898794046299167, 0.90630778703665,
    0.913545457642601, 0.92050485345244, 0.927183854566787,
    0.933580426497202, 0.939692620785908, 0.945518575599317,
    0.951056516295154, 0.956304755963035, 0.961261695938319,
    0.965925826289068, 0.970295726275996, 0.974370064785235,
    0.978147600733806, 0.981627183447664, 0.984807753012208,
    0.987688340595138, 0.99026806874157, 0.992546151641322,
    0.994521895368273, 0.996194698091746, 0.997564050259824,
    0.998629534754574, 0.999390827019096, 0.999847695156391,
    1.0, 0.999847695156391, 0.999390827019096,
    0.998629534754574, 0.997564050259824, 0.996194698091746,
    0.994521895368273, 0.992546151641322, 0.99026806874157,
    0.987688340595138, 0.984807753012208, 0.981627183447664,
    0.978147600733806, 0.974370064785235, 0.970295726275996,
    0.965925826289068, 0.961261695938319, 0.956304755963036,
    0.951056516295154, 0.945518575599317, 0.939692620785908,
    0.933580426497202, 0.927183854566787, 0.92050485345244,
    0.913545457642601, 0.90630778703665, 0.898794046299167,
    0.891006524188368, 0.882947592858927, 0.874619707139396,
    0.866025403784439, 0.857167300702112, 0.848048096156426,
    0.838670567945424, 0.829037572555042, 0.819152044288992,
    0.809016994374947, 0.798635510047293, 0.788010753606722,
    0.777145961456971, 0.766044443118978, 0.754709580222772,
    0.743144825477394, 0.731353701619171, 0.719339800338651,
    0.707106781186548, 0.694658370458997, 0.681998360062499,
    0.669130606358858, 0.656059028990507, 0.642787609686539,
    0.629320391049837, 0.615661475325658, 0.601815023152049,
    0.587785252292473, 0.573576436351046, 0.559192903470747,
    0.544639035015027, 0.529919264233205, 0.515038074910054,
    0.5, 0.484809620246337, 0.469471562785891,
    0.453990499739547, 0.438371146789078, 0.422618261740699,
    0.4067366430758, 0.390731128489274, 0.374606593415912,
    0.358367949545301, 0.342020143325669, 0.325568154457157,
    0.309016994374948, 0.292371704722737, 0.275637355816999,
    0.258819045102521, 0.241921895599668, 0.224951054343865,
    0.207911690817759, 0.190808995376545, 0.173648177666931,
    0.156434465040231, 0.139173100960065, 0.121869343405148,
    0.104528463267654, 0.0871557427476582, 0.0697564737441255,
    0.0523359562429443, 0.0348994967025011, 0.0174524064372834,
    0.0, -0.0174524064372832, -0.0348994967025009,
    -0.0523359562429436, -0.0697564737441248, -0.0871557427476579,
    -0.104528463267653, -0.121869343405148, -0.139173100960066,
    -0.156434465040231, -0.17364817766693, -0.190808995376545,
    -0.207911690817759, -0.224951054343865, -0.241921895599668,
    -0.25881904510252, -0.275637355816999, -0.292371704722737,
    -0.309016994374948, -0.325568154457157, -0.342020143325669,
    -0.3583679495453, -0.374606593415912, -0.390731128489274,
    -0.4067366430758, -0.422618261740699, -0.438371146789077,
    -0.453990499739546, -0.46947156278589, -0.484809620246337,
    -0.5, -0.515038074910054, -0.529919264233205,
    -0.544639035015027, -0.559192903470747, -0.573576436351046,
    -0.587785252292473, -0.601815023152048, -0.615661475325658,
    -0.629320391049837, -0.642787609686539, -0.656059028990507,
    -0.669130606358858, -0.681998360062498, -0.694658370458997,
    -0.707106781186547, -0.719339800338651, -0.73135370161917,
    -0.743144825477394, -0.754709580222772, -0.766044443118978,
    -0.777145961456971, -0.788010753606722, -0.798635510047293,
    -0.809016994374947, -0.819152044288992, -0.829037572555041,
    -0.838670567945424, -0.848048096156426, -0.857167300702112,
    -0.866025403784438, -0.874619707139396, -0.882947592858927,
    -0.891006524188368, -0.898794046299167, -0.90630778703665,
    -0.913545457642601, -0.92050485345244, -0.927183854566787,
    -0.933580426497202, -0.939692620785908, -0.945518575599317,
    -0.951056516295154, -0.956304755963035, -0.961261695938319,
    -0.965925826289068, -0.970295726275996, -0.974370064785235,
    -0.978147600733806, -0.981627183447664, -0.984807753012208,
    -0.987688340595138, -0.99026806874157, -0.992546151641322,
    -0.994521895368273, -0.996194698091746, -0.997564050259824,
    -0.998629534754574, -0.999390827019096, -0.999847695156391,
    -1.0, -0.999847695156391, -0.999390827019096,
    -0.998629534754574, -0.997564050259824, -0.996194698091746,
    -0.994521895368273, -0.992546151641322, -0.99026806874157,
    -0.987688340595138, -0.984807753012208, -0.981627183447664,
    -0.978147600733806, -0.974370064785235, -0.970295726275997,
    -0.965925826289068, -0.961261695938319, -0.956304755963035,
    -0.951056516295154, -0.945518575599317, -0.939692620785908,
    -0.933580426497202, -0.927183854566787, -0.92050485345244,
    -0.913545457642601, -0.90630778703665, -0.898794046299167,
    -0.891006524188368, -0.882947592858927, -0.874619707139396,
    -0.866025403784439, -0.857167300702112, -0.848048096156426,
    -0.838670567945424, -0.829037572555042, -0.819152044288992,
    -0.809016994374948, -0.798635510047293, -0.788010753606722,
    -0.777145961456971, -0.766044443118978, -0.754709580222772,
    -0.743144825477394, -0.73135370161917, -0.719339800338651,
    -0.707106781186548, -0.694658370458998, -0.681998360062499,
    -0.669130606358859, -0.656059028990507, -0.64278760968654,
    -0.629320391049837, -0.615661475325658, -0.601815023152048,
    -0.587785252292473, -0.573576436351046, -0.559192903470747,
    -0.544639035015027, -0.529919264233205, -0.515038074910054,
    -0.5, -0.484809620246338, -0.469471562785891,
    -0.453990499739547, -0.438371146789078, -0.422618261740699,
    -0.4067366430758, -0.390731128489274, -0.374606593415912,
    -0.358367949545301, -0.342020143325669, -0.325568154457157,
    -0.309016994374948, -0.292371704722737, -0.275637355816999,
    -0.258819045102521, -0.241921895599668, -0.224951054343865,
    -0.20791169081776, -0.190808995376545, -0.17364817766693,
    -0.156434465040231, -0.139173100960066, -0.121869343405148,
    -0.104528463267654, -0.0871557427476583, -0.0697564737441256,
    -0.0523359562429435, -0.0348994967025008, -0.0174524064372836,
    0.0, 0.0174524064372835, 0.034899496702501,
    0.0523359562429438, 0.0697564737441253, 0.0871557427476582,
    0.104528463267653, 0.121869343405147, 0.139173100960065,
    0.156434465040231, 0.17364817766693, 0.190808995376545,
    0.207911690817759, 0.224951054343865, 0.241921895599668,
    0.258819045102521, 0.275637355816999, 0.292371704722737,
    0.309016994374947, 0.325568154457157, 0.342020143325669,
    0.3583679495453, 0.374606593415912, 0.390731128489274,
    0.4067366430758, 0.422618261740699, 0.438371146789077,
    0.453990499739547, 0.469471562785891, 0.484809620246337,
    0.5, 0.515038074910054, 0.529919264233205,
    0.544639035015027, 0.559192903470747, 0.573576436351046,
    0.587785252292473, 0.601815023152048, 0.615661475325658,
    0.629320391049838, 0.642787609686539, 0.656059028990507,
    0.669130606358858, 0.681998360062498, 0.694658370458997,
    0.707106781186547, 0.719339800338651, 0.73135370161917,
    0.743144825477394, 0.754709580222772, 0.766044443118978,
    0.777145961456971, 0.788010753606722, 0.798635510047293,
    0.809016994374947, 0.819152044288992, 0.829037572555042,
    0.838670567945424, 0.848048096156426, 0.857167300702112,
    0.866025403784439, 0.874619707139396, 0.882947592858927,
    0.891006524188368, 0.898794046299167, 0.90630778703665,
    0.913545457642601, 0.92050485345244, 0.927183854566787,
    0.933580426497202, 0.939692620785908, 0.945518575599317,
    0.951056516295154, 0.956304755963035, 0.961261695938319,
    0.965925826289068, 0.970295726275996, 0.974370064785235,
    0.978147600733806, 0.981627183447664, 0.984807753012208,
    0.987688340595138, 0.99026806874157, 0.992546151641322,
    0.994521895368273, 0.996194698091746, 0.997564050259824,
    0.998629534754574, 0.999390827019096, 0.999847695156391,
    1.0,
};

// Sine and cosine of an angle in degrees, interpolated from the one-degree table.
void sinCosDegrees(double degrees, double& sinOut, double& cosOut) {
    const double flo = std::floor(degrees);
    const double frac = degrees - flo;
    const int i = int(flo);
    const int a = i < 0 ? 0 : (i > 449 ? 449 : i);
    const double s0 = kSinTable[a];
    const double s1 = kSinTable[a + 1];
    sinOut = s0 + (s1 - s0) * frac;
    const double c0 = kSinTable[a + 90];
    const double c1 = kSinTable[a + 91];
    cosOut = c0 + (c1 - c0) * frac;
}

} // namespace

void CoverageGrid::reset(int left, int top, int w, int h) {
    x0 = left;
    y0 = top;
    width = w;
    height = h;
    data.assign(size_t(w) * size_t(h), 0);
}

uint16_t CoverageGrid::value(int x, int y) const {
    const int px = x - x0, py = y - y0;
    if (px < 0 || px >= width || py < 0 || py >= height) return 0;
    return data[size_t(py) * size_t(width) + size_t(px)];
}

HardnessEffect::HardnessEffect(int bits) : bits_(bits), gridSize_(1 << (bits & 0x1f)) {}

void HardnessEffect::setHardness(double hardness, int kind) {
    if (hardness >= 0.99999999) {
        hardness_ = 1.0;
        return;
    }
    if (hardness_ - 1e-8 <= hardness && hardness <= hardness_ + 1e-8) {
        if (kind != 0) {
            if (kind_ != 0) return;
        } else if (kind_ == 0) {
            return;
        }
    }
    hardness_ = hardness;
    kind_ = kind;

    const int n = gridSize_;
    const double norm = 1.0 / double(n * n);
    // The hardness radius: full coverage inside it, the falloff between it and the rim.
    const double profile = hardness * 1.3 - 0.3;
    if (kind == 0) {
        // The 16-bit coverage plane: full inside profile^2, two quadratic joins outside.
        plane16_.assign(size_t(n) * size_t(n), 0);
        for (int row = 0; row < n; ++row) {
            for (int col = 0; col < n; ++col) {
                const double r2 = double(col * col + row * row) * norm;
                const double dn = std::sqrt(r2);
                const uint16_t v = dn < 1.0
                                       ? uint16_t(int(hardnessProfile(float(hardness), float(dn)) *
                                                      32768.0))
                                       : uint16_t(0);
                plane16_[size_t(row) * size_t(n) + size_t(col)] = v;
            }
        }
        return;
    }
    // The wide gradient plane: the same joins reached through the radius, gained by
    // 32768 / (1 - profile) and capped.
    plane32_.assign(size_t(n) * size_t(n), 0);
    const double gain = 0.0 < profile ? 32768.0 / (1.0 - profile) : 32768.0;
    for (int row = 0; row < n; ++row) {
        for (int col = 0; col < n; ++col) {
            const double r2 = double(col * col + row * row) * norm;
            uint32_t v = 0;
            if (r2 < 1.0) {
                const double d = std::sqrt(r2);
                const double t = 0.5 <= d ? (1.0 - d) * (1.0 - d) * 2.0 : 1.0 - (d * d + d * d);
                double scaled = t * gain;
                if (2147483647.0 < scaled) scaled = 2147483647.0;
                v = uint32_t(int64_t(scaled));
            }
            plane32_[size_t(row) * size_t(n) + size_t(col)] = v;
        }
    }
}

bool HardnessEffect::hasPlane() const {
    return kind_ == 0 ? !plane16_.empty() : !plane32_.empty();
}

void HardnessEffect::setOrigin(const PointF& centre, double radius) {
    scale_ = roundHalfAway(double(gridSize_ << 8) / radius);
    const double scale = double(scale_);
    offsetX_ = roundHalfAway(scale * centre.x);
    offsetY_ = roundHalfAway(scale * centre.y);
}

void HardnessEffect::setRow(int row) {
    rowBase_ = int((int64_t(row) * scale_ - offsetY_) >> 8);
}

void HardnessEffect::setMatrix(double divisor, double first, double second) {
    const double scaledSecond = second * 256.0;
    matrix_[0] = int(roundHalfAway(scaledSecond / divisor));
    matrix_[1] = int(roundHalfAway(first * 256.0 / divisor));
    matrix_[2] = int(roundHalfAway(-first * 256.0));
    matrix_[3] = int(roundHalfAway(scaledSecond));
}

uint16_t HardnessEffect::sample(int x) const {
    const int32_t u = int32_t((int64_t(x) * scale_ - offsetX_) >> 8);
    const int32_t colValue = int32_t(int64_t(rowBase_) * matrix_[1] + int64_t(u) * matrix_[0]);
    const int32_t rowValue = int32_t(int64_t(u) * matrix_[2] + int64_t(rowBase_) * matrix_[3]);
    const int32_t col = ((colValue ^ (colValue >> 31)) - (colValue >> 31)) >> 8;
    const int32_t row = ((rowValue ^ (rowValue >> 31)) - (rowValue >> 31)) >> 8;
    if (col >= gridSize_ || row >= gridSize_) return 0;
    return plane16At((size_t(row) << bits_) + size_t(col));
}

uint32_t HardnessEffect::sampleWide(int x) const {
    const int32_t u = int32_t((int64_t(x) * scale_ - offsetX_) >> 8);
    const int32_t colValue = int32_t(int64_t(rowBase_) * matrix_[1] + int64_t(u) * matrix_[0]);
    const int32_t rowValue = int32_t(int64_t(u) * matrix_[2] + int64_t(rowBase_) * matrix_[3]);
    const int32_t col = ((colValue ^ (colValue >> 31)) - (colValue >> 31)) >> 8;
    const int32_t row = ((rowValue ^ (rowValue >> 31)) - (rowValue >> 31)) >> 8;
    if (col >= gridSize_ || row >= gridSize_) return 0;
    const size_t index = (size_t(row) << bits_) + size_t(col);
    return index < plane32_.size() ? plane32_[index] : 0;
}

double BrushPlot::edgeWidth(int aa, double radius) {
    return std::min(radius, double(antialiasBand(aa)));
}

void BrushPlot::accumulate(CoverageGrid& grid, int x, int y, uint32_t covValue) {
    const int px = x - grid.x0, py = y - grid.y0;
    if (px < 0 || px >= grid.width || py < 0 || py >= grid.height) return;
    uint16_t& cell = grid.data[size_t(py) * size_t(grid.width) + size_t(px)];
    const uint32_t old = cell;
    const uint32_t spanRate = (covValue * flow_) >> 15;

    uint32_t rate = spanRate;
    if (hardnessProfile_ != 0) {
        uint32_t sample = 0;
        if (matrixMode_ != 0) {
            // An ellipse reads the plane through its rotation matrix.
            effect_.setRow(y);
            sample = effect_.sample(x);
        } else {
            // The disc reads the plane in its own grid window; off the grid the cell stays.
            const int rowCell = int((int64_t(y) * effect_.scale() - effect_.offsetY()) >> 8);
            const int rowAbs = rowCell < 0 ? -rowCell : rowCell;
            if (rowAbs >= effect_.gridSize()) return;
            const int colCell = int((int64_t(x) * effect_.scale() - effect_.offsetX()) >> 8);
            const int colAbs = colCell < 0 ? -colCell : colCell;
            if (colAbs >= effect_.gridSize()) return;
            sample = effect_.plane16At((size_t(rowAbs) << effect_.bits()) + size_t(colAbs));
        }
        rate = (sample * spanRate) >> 15;
    }

    if (maxMode_ == 0) {
        if (old < ceiling_) cell = uint16_t(old + (((ceiling_ - old) * rate) >> 15));
    } else {
        const uint32_t covered = (ceiling_ * rate) >> 15;
        if (old < covered) cell = uint16_t(covered);
    }
}

void BrushPlot::stampAaDisc(CoverageGrid& grid, double cx, double cy, double w) {
    const double radius = radius_;
    const double r2 = radius * radius;
    const double inner = std::max(0.0, radius - w);
    const double inner2 = inner * inner;
    const double invW = 1.0 / w;
    const double half = 0.5;
    int y0 = int(std::floor(cy - radius)) - 2;
    int y1 = int(std::ceil(cy + radius)) + 2;
    for (int y = y0; y <= y1; ++y) {
        const double dy = double(y) - (cy - half);
        const double dy2 = dy * dy;
        const double v = r2 - dy2;
        if (!(0.0 < v)) continue;
        const double hc = std::sqrt(v);
        int xl = int(cx - hc) - 1;
        int xr = int(cx + hc) + 1;
        if (xl < grid.x0) xl = grid.x0;
        if (xr > grid.x0 + grid.width) xr = grid.x0 + grid.width;
        if (!(xl < xr)) continue;
        const double iv = inner2 - dy2;
        int xinL = xr;
        int xinR = xr;
        if (0.0 < iv) {
            const double hi = std::sqrt(iv);
            xinL = int(cx - hi) + 1;
            xinR = int(cx + hi);
            if (xinL < grid.x0) xinL = grid.x0;
            if (xinR < grid.x0) xinR = grid.x0;
            if (xinL > grid.x0 + grid.width) xinL = grid.x0 + grid.width;
            if (xinR > grid.x0 + grid.width) xinR = grid.x0 + grid.width;
        }
        int x = xl;
        double dx = double(x) - (cx - half);
        while (x < xinL) {
            uint32_t covValue = 0x8000;
            const double d2 = dx * dx + dy2;
            if (d2 != 0.0) {
                const double cval = (radius - std::sqrt(d2)) * invW;
                if (!(0.0 < cval)) {
                    dx += 1.0;
                    ++x;
                    continue;
                }
                covValue = !(cval < 1.0) ? 0x8000u : uint32_t(int(cval * 32768.0));
            }
            accumulate(grid, x, y, covValue);
            dx += 1.0;
            ++x;
        }
        if (xinL < xinR) {
            for (int xx = xinL; xx < xinR; ++xx) accumulate(grid, xx, y, 0x8000u);
            x = xinR;
            dx = double(xinR) - (cx - half);
        }
        while (x < xr) {
            uint32_t covValue = 0x8000;
            const double d2 = dx * dx + dy2;
            if (d2 != 0.0) {
                const double cval = (radius - std::sqrt(d2)) * invW;
                if (!(0.0 < cval)) {
                    dx += 1.0;
                    ++x;
                    continue;
                }
                covValue = !(cval < 1.0) ? 0x8000u : uint32_t(int(cval * 32768.0));
            }
            accumulate(grid, x, y, covValue);
            dx += 1.0;
            ++x;
        }
    }
}

// AA class 0 with unit thickness: per row the half chord shrunk by 0.4, one full span.
void BrushPlot::stampHardDisc(CoverageGrid& grid) {
    const double r2 = radius_ * radius_;
    const int gx0 = grid.x0, gx1 = grid.x0 + grid.width;
    int ys = floorEps(cy_ - radius_);
    int ye = int(std::ceil(cy_ + radius_));
    if (ys < grid.y0) ys = grid.y0;
    if (ye > grid.y0 + grid.height) ye = grid.y0 + grid.height;
    for (int y = ys; y < ye; ++y) {
        const double dy = double(y) - (cy_ - 0.5);
        const double v = r2 - dy * dy;
        if (!(0.0 < v)) continue;
        double hw = std::sqrt(v) - 0.4;
        if (hw < 0.0) hw = 0.0;
        const double left = cx_ - hw;
        const double right = hw + cx_;
        if (!(left < double(gx1)) || !(double(gx0) <= right)) continue;
        int x0 = gx0;
        if (left > double(gx0)) x0 = int(left);
        int x1 = gx1 - 1;
        if (right < double(x1)) x1 = int(right);
        for (int x = x0; x <= x1; ++x) accumulate(grid, x, y, 0x8000u);
    }
}

// The rotated AA ellipse: with B = R * thickness the semi-axes are B along the orientation
// (cos, sin) and R across it. The outer quadratic gives the row span [left, right], the inner
// ellipse (B - w, R - w) the full coverage span; the band between them ramps linearly in x,
// and `scale` carries the vertical fade of the rows without an inner span.
void BrushPlot::stampEllipseAa(CoverageGrid& grid, double w, double thickness, double sin,
                                   double cos) {
    const double R = radius_;
    const double B = R * thickness;
    const double cx = cx_;
    const double cyt = cy_ - 0.5;
    const double R2 = R * R;
    const double B2 = B * B;
    const double ex = B2 * cos * cos + R2 * sin * sin;
    const double ey = B2 * sin * sin + R2 * cos * cos;
    const double h = (R2 - B2) * sin * cos;
    const double r2b2 = R2 * B2;
    const double invEy = 1.0 / ey;
    const double bm = 0.0 < B - w ? B - w : 0.0;
    const double rw = 0.0 < R - w ? R - w : 0.0;
    const double inEx = bm * bm * sin * sin + rw * rw * cos * cos;
    const double inH = (rw * rw - bm * bm) * sin * cos;
    const double inEy = rw * rw * sin * sin + bm * bm * cos * cos;
    const double inRR = rw * rw * bm * bm;
    const double invInEx = inEx != 0.0 ? 1.0 / inEx : 0.0;

    const double yext = std::sqrt(ey);
    const double yMin = cyt - yext;
    const double yMax = cyt + yext;
    const int gx0 = grid.x0, gx1 = grid.x0 + grid.width;
    int ys = floorEps(yMin);
    int ye = int(std::ceil(yMax));
    if (ys < grid.y0) ys = grid.y0;
    if (ye > grid.y0 + grid.height) ye = grid.y0 + grid.height;
    for (int y = ys; y < ye; ++y) {
        const double dy = double(y) - cyt;
        const double dy2 = dy * dy;
        const double b1 = dy * h;
        const double disc = b1 * b1 - (dy2 * ex - r2b2) * ey;
        if (!(0.0 < disc)) continue;
        const double s = std::sqrt(disc);
        const double left = cx + 0.5 - (s + b1) * invEy;
        const double right = cx + 0.4999 - (b1 - s) * invEy;
        const int xStart = left > double(gx0) ? int(left) : gx0;
        const int xEnd = double(gx1) > right ? int(right) : gx1;
        if (xStart >= xEnd) continue;
        const double span = right - left;
        const double q1 = left + span * 0.25;
        const double q3 = left + span * 0.75;
        double scale = 1.0;
        double li = 0.0, ri = 0.0;
        int xl = 0, xr = 0;
        const double b1In = dy * inH;
        const double dIn = b1In * b1In - (dy2 * inEy - inRR) * inEx;
        if (1.0 < dIn) {
            const double sIn = std::sqrt(dIn);
            li = cx + 0.5 - (sIn + b1In) * invInEx;
            ri = cx + 0.4999 - (b1In - sIn) * invInEx;
            if (q1 > ri) {
                li = q1 - (ri - li);
                ri = q1;
            } else if (li > q3) {
                ri = q3 + (ri - li);
                li = q3;
            }
            xl = li > double(gx0) ? int(li) : gx0;
            xr = double(gx1) > ri ? int(ri) : gx1;
            if (xl > gx1) xl = gx1;
            if (xr < gx0) xr = gx0;
        } else {
            // No inner span on this row: the vertical fade from the closer tip scales the
            // coverage; the span collapses to the clamped middle point between q1 and q3.
            const double dist = cy_ > double(y) ? (double(y) - yMin) + 0.5 : (yMax - double(y)) - 0.5;
            const double vAA = dist / w;
            if (vAA < 0.0) continue;
            scale = vAA < 1.0 ? vAA : 1.0;
            double mid = cx - b1In * invInEx + 0.5;
            if (mid < q1) mid = q1;
            if (mid > q3) mid = q3;
            const int xmid = int(mid);
            li = double(xmid);
            ri = li;
            xl = xmid < gx0 ? gx0 : (xmid > gx1 ? gx1 : xmid);
            xr = xl;
        }
        int x = xStart;
        if (x < xl) {
            const double ramp = scale / ((li - left) + 1.0);
            for (; x < xl; ++x) {
                const double cov = (double(x + 1) - left) * ramp;
                if (0.0 < cov)
                    accumulate(grid, x, y, !(cov < 1.0) ? 0x8000u : uint32_t(int(cov * 32768.0)));
            }
        }
        if (xl < xr) {
            for (int xx = xl; xx < xr; ++xx) accumulate(grid, xx, y, 0x8000u);
            x = xr;
        }
        if (x < xEnd) {
            const double ramp = scale / ((right - ri) + 1.0);
            for (; x < xEnd; ++x) {
                const double cov = ((right - double(x)) - 1.0) * ramp;
                if (0.0 < cov)
                    accumulate(grid, x, y, !(cov < 1.0) ? 0x8000u : uint32_t(int(cov * 32768.0)));
            }
        }
    }
}

// The rotated ellipse without an edge band (AA class 0, thickness != 1): one full span per row
// between the two roots. The angle words enter swapped relative to the AA path, the right
// root carries the 1.001 shift and the span ends one short of the rect's end.
void BrushPlot::stampEllipseHard(CoverageGrid& grid, double thickness, double sin,
                                     double cos) {
    const double R = radius_;
    const double B = R * thickness;
    const double cx = cx_;
    const double cyt = cy_ - 0.5;
    const double R2 = R * R;
    const double B2 = B * B;
    const double ex = B2 * sin * sin + R2 * cos * cos;
    const double ey = R2 * sin * sin + B2 * cos * cos;
    const double h = (R2 - B2) * sin * cos;
    const double r2b2 = R2 * B2;
    const double invEx = 1.0 / ex;
    const int gx0 = grid.x0, gx1 = grid.x0 + grid.width;
    int ys = int(std::floor(cy_ - R));
    int ye = int(std::ceil(cy_ + R));
    if (ys < grid.y0) ys = grid.y0;
    if (ye > grid.y0 + grid.height) ye = grid.y0 + grid.height;
    for (int y = ys; y < ye; ++y) {
        const double dy = double(y) - cyt;
        const double b1 = dy * h;
        const double disc = b1 * b1 - (dy * dy * ey - r2b2) * ex;
        if (!(0.0 < disc)) continue;
        const double s = std::sqrt(disc);
        const double left = cx - (s + b1) * invEx;
        const double right = cx - (b1 - s) * invEx - 1.001;
        if (double(gx1 - 1) < left || right < double(gx0)) continue;
        const int xl = left > double(gx0) ? int(left) : gx0;
        const int xr = double(gx1 - 1) <= right ? gx1 - 1 : int(right);
        for (int x = xl; x <= xr; ++x) accumulate(grid, x, y, 0x8000u);
    }
}

// The small-dab fallback when the AA band does not fit the minor axis: the four corners of
// the rotated rectangle (a along (cos, sin), b across) form a scanline polygon; a row takes
// the first two edges crossing it and each pixel's coverage is the linear fade across the b
// edges (ramp width w, |dy * cos - dx * sin| from b) times the sub-pixel fractions at the
// first and last column.
void BrushPlot::stampQuadFallback(CoverageGrid& grid, double a, double b, double w,
                                      double sin, double cos) {
    const double cx = cx_;
    const double cyt = cy_ - 0.5;
    PointF p[4];
    p[0] = PointF{cx + a * cos - b * sin, cyt + a * sin + b * cos};
    p[1] = PointF{cx + a * cos + b * sin, cyt + a * sin - b * cos};
    p[2] = PointF{cx - a * cos + b * sin, cyt - a * sin - b * cos};
    p[3] = PointF{cx - a * cos - b * sin, cyt - a * sin + b * cos};
    struct Edge {
        PointF start, end;
        double slope = 0.0;
        bool horizontal = true;
    };
    Edge edges[4];
    for (int i = 0; i < 4; ++i) {
        const PointF& cur = p[i];
        const PointF& next = p[(i + 1) & 3];
        if (!(cur.y < next.y - 1e-8) && !(next.y + 1e-8 < cur.y)) {
            edges[i].start = cur;
            edges[i].end = next;
            edges[i].horizontal = true;
            continue;
        }
        edges[i].horizontal = false;
        const PointF& lo = next.y <= cur.y ? next : cur;
        const PointF& hi = next.y <= cur.y ? cur : next;
        edges[i].start = lo;
        edges[i].end = hi;
        edges[i].slope = (hi.x - lo.x) * (1.0 / (hi.y - lo.y));
    }
    double minX = p[0].x, maxX = p[0].x, minY = p[0].y, maxY = p[0].y;
    for (int i = 1; i < 4; ++i) {
        minX = std::min(minX, p[i].x);
        maxX = std::max(maxX, p[i].x);
        minY = std::min(minY, p[i].y);
        maxY = std::max(maxY, p[i].y);
    }
    int x0r = floorEps(minX), x1r = int(std::ceil(maxX));
    int y0r = floorEps(minY), y1r = int(std::ceil(maxY));
    if (x0r < grid.x0) x0r = grid.x0;
    if (x1r > grid.x0 + grid.width) x1r = grid.x0 + grid.width;
    if (y0r < grid.y0) y0r = grid.y0;
    if (y1r > grid.y0 + grid.height) y1r = grid.y0 + grid.height;
    if (!(x0r < x1r) || !(y0r < y1r)) return;
    for (int y = y0r; y < y1r; ++y) {
        double cross[2] = {0.0, 0.0};
        int count = 0;
        for (int i = 0; i < 4 && count < 2; ++i) {
            if (edges[i].horizontal) continue;
            if (!(edges[i].start.y <= double(y) && double(y) <= edges[i].end.y)) continue;
            cross[count] = (double(y) - edges[i].start.y) * edges[i].slope + edges[i].start.x;
            ++count;
        }
        if (count < 2) continue;
        double left = std::min(cross[0], cross[1]);
        double right = std::max(cross[0], cross[1]);
        bool leftClamped = false, rightClamped = false;
        if (antiAlias_ == 0) right -= 1.0;
        if (double(x0r) > left) {
            left = double(x0r);
            leftClamped = true;
        }
        if (right >= double(x1r)) {
            right = double(x1r) - 1.0;
            rightClamped = true;
        }
        const int xStart = floorEps(left);
        const int xEnd = floorEps(right);
        if (xEnd < xStart) continue;
        if (antiAlias_ == 0) {
            for (int x = xStart; x <= xEnd; ++x) accumulate(grid, x, y, 0x8000u);
            continue;
        }
        const double dy = double(y) - cyt;
        for (int x = xStart; x <= xEnd; ++x) {
            const double du = std::fabs(dy * cos - (double(x) - cx) * sin);
            if (!(du < b)) continue;
            double cov = 1.0;
            if (b - w < du) cov = (b - du) / w;
            if (x == xStart && !leftClamped) cov *= (double(x + 1) - left);
            if (x == xEnd && !rightClamped) cov *= (right - double(x));
            const uint32_t c = uint32_t(int(cov * 32768.0));
            if (c != 0) accumulate(grid, x, y, c);
        }
    }
}

bool BrushPlot::stamp(CoverageGrid& grid, const PlotDab& dab,
                          const PlotParams& params, std::string& error) {
    (void)error;
    if (params.size <= kEpsilon || params.opacity <= kEpsilon || params.flow <= kEpsilon) return true;
    double radius = params.size;
    double thickness = params.thickness;
    bool flip = params.flip;
    if (1.00000001 < thickness) {
        // Aspect above 1: the long axis folds into the radius, the aspect inverts and the
        // orientation turns 90 degrees.
        radius *= thickness;
        thickness = 1.0 / thickness;
        flip = !flip;
    }
    cx_ = dab.x;
    cy_ = dab.y;
    radius_ = radius;
    hardness_ = params.hardness;
    antiAlias_ = params.aa;
    centred_ = antiAlias_ != 0;
    hardnessProfile_ = hardness_ < 0.99999999 ? 1u : 0u;
    matrixMode_ = 0;
    maxMode_ = 0;
    ceiling_ = uint32_t(int(params.opacity * 32768.0 + 0.5));
    flow_ = uint32_t(int(params.flow * 32768.0 + 0.5));
    if (hardnessProfile_ != 0) {
        // The profile plane is filled from the hardness and mapped over the (centred) dab
        // centre and radius; without a plane nothing is drawn.
        effect_.setHardness(hardness_, 0);
        PointF origin{cx_, cy_};
        if (centred_) {
            origin.x -= 0.5;
            origin.y -= 0.5;
        }
        effect_.setOrigin(origin, radius_);
        if (!effect_.hasPlane()) return true;
    }
    if (thickness <= 1.00000001 && 0.99999999 <= thickness) {
        if (antiAlias_ == 0)
            stampHardDisc(grid);
        else
            stampAaDisc(grid, cx_, cy_, edgeWidth(antiAlias_, radius_));
        return true;
    }
    // Thickness != 1: the rotated ellipse path, which reads the profile through the matrix.
    matrixMode_ = 1;
    if (thickness < 1e-8) return true;
    int angle = params.rotation >= 0.0 ? int(params.rotation + 0.5) : int(params.rotation - 0.5);
    if (flip) {
        angle += 90;
        if (angle > 360) angle -= 360;
    }
    const double sin = kSinTable[angle];
    const double cos = kSinTable[angle + 90];
    if (hardnessProfile_ != 0) effect_.setMatrix(thickness, sin, cos);
    const double minor = radius_ * thickness;
    double w = edgeWidth(antiAlias_, minor);
    if (w * 0.5 + 2.0 <= minor) {
        if (antiAlias_ == 0)
            stampEllipseHard(grid, thickness, sin, cos);
        else
            stampEllipseAa(grid, w, thickness, sin, cos);
    } else {
        // The minor axis is too small for the band: the quad half extents shrink and, with AA
        // on, the edge band widens by 1.5 capped at b - 0.75.
        const double a = std::max(minor - 0.5, minor * 0.5);
        const double b = std::max(radius_ - 0.8, radius_ * 0.8);
        if (antiAlias_ != 0) {
            w += 1.5;
            const double limit = b - 0.75;
            if (limit < w) w = limit < 0.0 ? 0.0 : limit;
        }
        stampQuadFallback(grid, a, b, w, sin, cos);
    }
    return true;
}

SprayBurst sprayBurstOf(const BrushStyle& style, const PlotDab& dab, double sizeBase,
                                PlotState& state) {
    SprayBurst burst;
    double radius = sizeBase;
    if (style.size.flags != 1) radius = style.size.apply(radius, dab, state, true);
    burst.radius = radius * dab.sizeScale;
    double count = style.sprayDensityBase;
    if (style.sprayDensity.flags != 1) count = style.sprayDensity.apply(count, dab, state, true);
    burst.count = int(count + (0.0 <= count ? 0.5 : -0.5));
    if (burst.count < 1) burst.count = 1;
    burst.bias = style.sprayBias;
    return burst;
}

void sprayOffsetOf(const SprayBurst& burst, double& dx, double& dy, PlotState& state) {
    const auto uniform = [&state]() {
        state.rng = state.rng * 0x41c64e6du + 0x12d687u;
        return double((state.rng >> 16) & 0x7fffu) * (1.0 / 32768.0);
    };
    double f = 1.0;
    if (burst.bias > -1.0) {
        const double r1 = uniform();
        const double r2 = uniform();
        if (burst.bias <= 0.0) {
            // Negative bias biases the radius toward the centre: max of two draws squeezed by
            // the bias.
            f = std::max(r1, r2) * (burst.bias + 1.0) - burst.bias;
        } else {
            // Positive bias biases toward the rim.
            const double d = 1.0 - burst.bias;
            if (r1 <= d) {
                f = d * r1 <= r2 ? d * r2 : r1;
            } else if ((1.0 - r1) / burst.bias <= r2) {
                f = 1.0 - r2 * burst.bias;
            } else {
                f = r1;
            }
        }
    }
    double sinA = 0.0;
    double cosA = 1.0;
    sinCosDegrees(uniform() * 360.0, sinA, cosA);
    dx = cosA * f * burst.radius;
    dy = sinA * f * burst.radius;
}

bool stampDab(BrushPlot& plot, CoverageGrid& grid, const BrushStyle& style,
                  const PlotDab& dab, const PlotParams& params, double sizeBase,
                  PlotState& state, int& dabs, std::string& error) {
    if ((style.sprayFlag & 1) == 0) {
        if (!plot.stamp(grid, dab, params, error)) return false;
        ++dabs;
        return true;
    }
    if ((style.sprayFlag & 2) != 0) {
        error = "spray flag bit 1 (fixed spray points): not painted";
        return false;
    }
    const SprayBurst burst = sprayBurstOf(style, dab, sizeBase, state);
    for (int i = 0; i < burst.count; ++i) {
        double dx = 0.0;
        double dy = 0.0;
        sprayOffsetOf(burst, dx, dy, state);
        PlotDab dot = dab;
        dot.x += dx;
        dot.y += dy;
        // The per-dot random refresh re-rolls each parameter whose effector carries the random
        // bit: the spray size's makes the dot size a draw between the floor and 1.
        PlotParams dotParams = params;
        if ((style.spraySize.flags & 0x80u) != 0) {
            state.rng = state.rng * 0x41c64e6du + 0x12d687u;
            const double rnd = double((state.rng >> 16) & 0x7fffu) * (1.0 / 32768.0);
            dotParams.size = params.size * (rnd * (1.0 - double(style.spraySize.randomFloor)) +
                                            double(style.spraySize.randomFloor));
        }
        if (!plot.stamp(grid, dot, dotParams, error)) return false;
        ++dabs;
    }
    return true;
}

} // namespace prisma
