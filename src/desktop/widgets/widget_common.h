#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>

#include "widgets/studio_widgets.h"

namespace prisma::desktop::widgets::detail {

inline constexpr float kPi = 3.14159265358979323846f;
inline constexpr float kTwoPi = 6.28318530717958647692f;
// Yellow at top, blue at bottom (classic HSV wheel orientation).
inline constexpr float kWheelStartAngleRad = -150.0f * kPi / 180.0f;

inline prismaui::Color hsv_to_rgba(float h_deg, float s, float v) {
    float h = std::fmod(std::fmod(h_deg, 360.0f) + 360.0f, 360.0f) / 60.0f;
    float c = v * s;
    float x = c * (1.0f - std::fabs(std::fmod(h, 2.0f) - 1.0f));
    float m = v - c;
    float r = 0.0f, g = 0.0f, b = 0.0f;
    if (h < 1.0f)      { r = c; g = x; b = 0.0f; }
    else if (h < 2.0f) { r = x; g = c; b = 0.0f; }
    else if (h < 3.0f) { r = 0.0f; g = c; b = x; }
    else if (h < 4.0f) { r = 0.0f; g = x; b = c; }
    else if (h < 5.0f) { r = x; g = 0.0f; b = c; }
    else               { r = c; g = 0.0f; b = x; }
    return {r + m, g + m, b + m, 1.0f};
}

inline prismaui::Color lerp_color(prismaui::Color a, prismaui::Color b, float t) {
    return {
        a.r + (b.r - a.r) * t,
        a.g + (b.g - a.g) * t,
        a.b + (b.b - a.b) * t,
        a.a + (b.a - a.a) * t
    };
}

inline void paint_checkerboard(prismaui::Scene& sc, prismaui::Rect r, float cell,
                               const StudioPalette& pal) {
    sc.paint_checkerboard(r, cell, pal.checker_a, pal.checker_b);
}

inline std::string format_scrub_value(float v, int decimals, std::string_view suffix) {
    char buf[64];
    if (decimals <= 0) {
        std::snprintf(buf, sizeof(buf), "%.0f", std::round(v));
    } else if (decimals == 1) {
        std::snprintf(buf, sizeof(buf), "%.1f", v);
    } else {
        std::snprintf(buf, sizeof(buf), "%.2f", v);
    }
    std::string s(buf);
    if (!suffix.empty()) {
        s.append(suffix.data(), suffix.size());
    }
    return s;
}

inline float snap_step(float v, float min_v, float max_v, float step) {
    v = std::clamp(v, min_v, max_v);
    if (step > 0.0f) {
        v = min_v + std::round((v - min_v) / step) * step;
        v = std::clamp(v, min_v, max_v);
    }
    return v;
}

} // namespace prisma::desktop::widgets::detail
