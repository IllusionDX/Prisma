#ifndef PRISMA_PAINT_DYNAMICS_H
#define PRISMA_PAINT_DYNAMICS_H

#include "paint/curve.h"

#include <string>
#include <vector>

namespace prisma {

// The channels a dab can be shaped by. A sensor is what the hand reports or what the
// stroke knows about itself; it is read once per dab and fed to the curves. All of
// them read 0..1 except the two the stroke measures - distance and time - which read
// their own unit, so a curve that wants a fade says how long one unit of its x is
// worth (Dynamic::range).
enum class Sensor {
    Pressure,
    Speed,
    TiltX,
    TiltY,
    Rotation,
    Wheel,
    Distance,    // pixels along the stroke
    Time,        // milliseconds since the stroke began
    Direction,   // the stroke's own angle, as a fraction of a turn
    Random,      // a fresh value each dab
};

// What a dynamic shapes. Size is the dab's radius, Opacity how much it deposits.
enum class DynParam {
    Size,
    Opacity,
    // The tip's own turn, in turns of a circle: a curve on the random sensor gives the
    // scattered rotation a bristle has, one on direction makes the tip follow the stroke.
    Angle,
    // How far the dab may land from the stroke, as a fraction of its radius: the position
    // scatter that turns a line into a spray.
    Scatter,
    // The share of the drawing color the dab carries, and how opaque that mixture is: the
    // two knobs of Ink -> Color Mixing, which a sensor can shape like any other parameter.
    AmountOfPaint,
    DensityOfPaint,
    // The radius of the pickup blur on the same sensors.
    Blur,
    // How much of the pattern the coverage takes, on the same sensors: zero is a brush
    // with no texture at all.
    TextureDepth,
    // Stroke-level opacity ceiling separate from per-dab flow (Opacity).
    StrokeOpacity,
    // Multiplier applied to the dab spacing interval.
    Interval,
    // Multiplier applied to the dab thickness ratio.
    Thickness,
    // Multipliers applied to spray burst radius and particle count.
    SpraySize,
    SprayDensity,
    Count,
};

// The stable id a sensor is kept under in a preset file, and how a panel names it.
const char *sensorKey(Sensor sensor);
bool sensorFromKey(const std::string &key, Sensor &out);
const char *sensorLabel(Sensor sensor);

// The same for a parameter.
const char *dynParamKey(DynParam param);
bool dynParamFromKey(const std::string &key, DynParam &out);

// One sensor driving one parameter through one curve: what the sensor reads, shaped
// by the curve, is the fraction of the parameter the dab uses. `range` is the reading
// one unit of the curve's x stands for, for a sensor measured in something other than
// 0..1; zero leaves the reading as it comes.
struct Dynamic {
    Sensor sensor = Sensor::Pressure;
    Curve curve;
    float range = 0.0f;

    bool operator==(const Dynamic &other) const {
        return sensor == other.sensor && range == other.range
               && curve.points() == other.curve.points();
    }
    bool operator!=(const Dynamic &other) const { return !(*this == other); }
};

// A dab's sensor readings. The first two keep their order, so a plain
// `SensorReadings{pressure, speed}` still reads as it always did.
struct SensorReadings {
    float pressure = 1.0f;
    float speed = 0.0f;      // 0 still, 1 as fast as the stroke measures
    float tiltX = 0.5f;      // 0.5 is upright
    float tiltY = 0.5f;
    float rotation = 0.5f;   // 0.5 is one pose; 0 and 1 the same one again
    float wheel = 0.5f;
    float distance = 0.0f;   // pixels
    float time = 0.0f;       // milliseconds
    float direction = 0.0f;  // a fraction of a turn
    float random = 0.5f;     // fresh each dab

    float value(Sensor sensor) const {
        switch (sensor) {
        case Sensor::Pressure: return pressure;
        case Sensor::Speed: return speed;
        case Sensor::TiltX: return tiltX;
        case Sensor::TiltY: return tiltY;
        case Sensor::Rotation: return rotation;
        case Sensor::Wheel: return wheel;
        case Sensor::Distance: return distance;
        case Sensor::Time: return time;
        case Sensor::Direction: return direction;
        case Sensor::Random: return random;
        }
        return 1.0f;
    }
};

// The dynamics of one preset: for each parameter, the sensors that shape it.
// Nothing set for a parameter means the brush's own response decides it, which
// is what keeps a preset from before this painting exactly as it used to. The
// plain data a painter holds and reads per dab.
class Dynamics
{
public:
    // Adds a curve shaping `param` from `sensor`. Several may shape one
    // parameter; their fractions multiply, so a dab can be small for a light
    // touch and also small for a fast hand at once. `range` scales a sensor that
    // is not already 0..1 (distance in pixels, time in milliseconds).
    void add(DynParam param, Sensor sensor, const Curve &curve, float range = 0.0f);
    void clear();

    // The one shaping `param` from `sensor`, or null when nothing does.
    const Dynamic *find(DynParam param, Sensor sensor) const;
    // Replaces its curve or its range; false when nothing shapes it.
    bool setCurve(DynParam param, Sensor sensor, const Curve &curve);
    bool setRange(DynParam param, Sensor sensor, float range);
    // Takes it away; false when nothing shaped it.
    bool remove(DynParam param, Sensor sensor);

    const std::vector<Dynamic> &forParam(DynParam param) const { return list_[int(param)]; }
    bool empty(DynParam param) const { return list_[int(param)].empty(); }

    // The fraction of `param` to use: the product of each curve's value at its
    // sensor's reading, or one when nothing shapes it.
    float factor(DynParam param, const SensorReadings &readings) const;

    // The same dynamics, value by value: what a preset compares a stored one to.
    bool operator==(const Dynamics &other) const {
        for (int p = 0; p < int(DynParam::Count); ++p)
            if (list_[p] != other.list_[p]) return false;
        return true;
    }
    bool operator!=(const Dynamics &other) const { return !(*this == other); }

private:
    std::vector<Dynamic> list_[int(DynParam::Count)];
};

} // namespace prisma

#endif // PRISMA_PAINT_DYNAMICS_H
