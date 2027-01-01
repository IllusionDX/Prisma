#include "paint/dynamics.h"

#include <algorithm>

namespace prisma {

const char *sensorKey(Sensor sensor)
{
    switch (sensor) {
    case Sensor::Pressure: return "pressure";
    case Sensor::Speed: return "speed";
    case Sensor::TiltX: return "tiltX";
    case Sensor::TiltY: return "tiltY";
    case Sensor::Rotation: return "rotation";
    case Sensor::Wheel: return "wheel";
    case Sensor::Distance: return "distance";
    case Sensor::Time: return "time";
    case Sensor::Direction: return "direction";
    case Sensor::Random: return "random";
    }
    return "";
}

bool sensorFromKey(const std::string &key, Sensor &out)
{
    if (key == "pressure") { out = Sensor::Pressure; return true; }
    if (key == "speed") { out = Sensor::Speed; return true; }
    if (key == "tiltX") { out = Sensor::TiltX; return true; }
    if (key == "tiltY") { out = Sensor::TiltY; return true; }
    if (key == "rotation") { out = Sensor::Rotation; return true; }
    if (key == "wheel") { out = Sensor::Wheel; return true; }
    if (key == "distance") { out = Sensor::Distance; return true; }
    if (key == "time") { out = Sensor::Time; return true; }
    if (key == "direction") { out = Sensor::Direction; return true; }
    if (key == "random") { out = Sensor::Random; return true; }
    return false;
}

const char *sensorLabel(Sensor sensor)
{
    switch (sensor) {
    case Sensor::Pressure: return "Pressure";
    case Sensor::Speed: return "Velocity";
    case Sensor::TiltX: return "Tilt X";
    case Sensor::TiltY: return "Tilt Y";
    case Sensor::Rotation: return "Rotation";
    case Sensor::Wheel: return "Wheel";
    case Sensor::Distance: return "Distance";
    case Sensor::Time: return "Time";
    case Sensor::Direction: return "Direction";
    case Sensor::Random: return "Random";
    }
    return "";
}

const char *dynParamKey(DynParam param)
{
    switch (param) {
    case DynParam::Size: return "size";
    case DynParam::Opacity: return "opacity";
    case DynParam::Angle: return "angle";
    case DynParam::Scatter: return "scatter";
    case DynParam::AmountOfPaint: return "amountOfPaint";
    case DynParam::DensityOfPaint: return "densityOfPaint";
    case DynParam::Blur: return "blur";
    case DynParam::TextureDepth: return "textureDepth";
    case DynParam::StrokeOpacity: return "strokeOpacity";
    case DynParam::Interval: return "interval";
    case DynParam::Thickness: return "thickness";
    case DynParam::SpraySize: return "spraySize";
    case DynParam::SprayDensity: return "sprayDensity";
    case DynParam::Count: return "count";
    }
    return "";
}

bool dynParamFromKey(const std::string &key, DynParam &out)
{
    if (key == "size") { out = DynParam::Size; return true; }
    if (key == "opacity") { out = DynParam::Opacity; return true; }
    if (key == "angle") { out = DynParam::Angle; return true; }
    if (key == "scatter") { out = DynParam::Scatter; return true; }
    if (key == "amountOfPaint") { out = DynParam::AmountOfPaint; return true; }
    if (key == "densityOfPaint") { out = DynParam::DensityOfPaint; return true; }
    if (key == "blur") { out = DynParam::Blur; return true; }
    if (key == "textureDepth") { out = DynParam::TextureDepth; return true; }
    if (key == "strokeOpacity") { out = DynParam::StrokeOpacity; return true; }
    if (key == "interval") { out = DynParam::Interval; return true; }
    if (key == "thickness") { out = DynParam::Thickness; return true; }
    if (key == "spraySize") { out = DynParam::SpraySize; return true; }
    if (key == "sprayDensity") { out = DynParam::SprayDensity; return true; }
    return false;
}

void Dynamics::add(DynParam param, Sensor sensor, const Curve &curve, float range)
{
    if (param == DynParam::Count) return;
    list_[int(param)].push_back(Dynamic{sensor, curve, range});
}

void Dynamics::clear()
{
    for (auto &list : list_) list.clear();
}

const Dynamic *Dynamics::find(DynParam param, Sensor sensor) const
{
    if (param == DynParam::Count) return nullptr;
    for (const Dynamic &dynamic : list_[int(param)])
        if (dynamic.sensor == sensor) return &dynamic;
    return nullptr;
}

bool Dynamics::setCurve(DynParam param, Sensor sensor, const Curve &curve)
{
    if (param == DynParam::Count) return false;
    for (Dynamic &dynamic : list_[int(param)]) {
        if (dynamic.sensor == sensor) {
            dynamic.curve = curve;
            return true;
        }
    }
    return false;
}

bool Dynamics::setRange(DynParam param, Sensor sensor, float range)
{
    if (param == DynParam::Count) return false;
    for (Dynamic &dynamic : list_[int(param)]) {
        if (dynamic.sensor == sensor) {
            dynamic.range = range;
            return true;
        }
    }
    return false;
}

bool Dynamics::remove(DynParam param, Sensor sensor)
{
    if (param == DynParam::Count) return false;
    std::vector<Dynamic> &list = list_[int(param)];
    for (auto it = list.begin(); it != list.end(); ++it) {
        if (it->sensor == sensor) {
            list.erase(it);
            return true;
        }
    }
    return false;
}

float Dynamics::factor(DynParam param, const SensorReadings &readings) const
{
    if (param == DynParam::Count) return 1.0f;
    float out = 1.0f;
    for (const Dynamic &dynamic : list_[int(param)]) {
        // A sensor measured in something other than 0..1 is read over the range a
        // curve wants; the rest arrive ready to use.
        float x = readings.value(dynamic.sensor);
        if (dynamic.range > 0.0f) x = std::clamp(x / dynamic.range, 0.0f, 1.0f);
        out *= dynamic.curve.value(x);
    }
    return out;
}

} // namespace prisma
