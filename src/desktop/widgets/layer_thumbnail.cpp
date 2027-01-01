#include "widgets/widget_common.h"

namespace prisma::desktop::widgets {

using namespace prismaui;
using namespace detail;

ElementPtr layer_thumbnail(
    TextureHandle tex,
    float width_px,
    float height_px,
    bool active_border,
    bool show_disabled_x,
    const StudioPalette& pal) {
    return canvas(nullptr, [tex, active_border, show_disabled_x, pal](Rect b, Scene& sc, PaintContext&) {
        if (b.w <= 2.0f || b.h <= 2.0f) return;

        Rect inner{b.x + 1.0f, b.y + 1.0f, std::max(0.0f, b.w - 2.0f), std::max(0.0f, b.h - 2.0f)};
        sc.push_clip(inner, Corners::all(1.0f));
        paint_checkerboard(sc, inner, 3.5f, pal);

        if (tex.valid() && tex.width > 0 && tex.height > 0) {
            const float scale = std::min(inner.w / static_cast<float>(tex.width),
                                         inner.h / static_cast<float>(tex.height));
            const float dw = static_cast<float>(tex.width) * scale;
            const float dh = static_cast<float>(tex.height) * scale;
            const Rect dst{inner.x + (inner.w - dw) * 0.5f, inner.y + (inner.h - dh) * 0.5f, dw, dh};
            sc.paint_texture(dst, tex, {0.0f, 0.0f, 1.0f, 1.0f}, false,
                             rgb(0xFFFFFF), AlphaMode::Premultiplied);
        }

        if (show_disabled_x) {
            const Color xcol = rgb(0xC94A4A);
            sc.paint_line({inner.x + 2.0f, inner.y + 2.0f}, {inner.right() - 2.0f, inner.bottom() - 2.0f}, xcol, 1.5f);
            sc.paint_line({inner.right() - 2.0f, inner.y + 2.0f}, {inner.x + 2.0f, inner.bottom() - 2.0f}, xcol, 1.5f);
        }
        sc.pop_clip();

        sc.paint_quad({b, Color::transparent(), Color::transparent(), GradientDirection::None,
                       active_border ? pal.accent : pal.border_control, 1.0f, Corners::all(1.5f), true});
    }).w(width_px).h(height_px).into_any();
}

const std::vector<BlendModeEntry>& studio_blend_modes() {
    static const std::vector<BlendModeEntry> kModes = {
        {prisma::BlendMode::Normal,             "Normal",           false},
        {prisma::BlendMode::Darken,             "Darken",           true},
        {prisma::BlendMode::Multiply,           "Multiply",         false},
        {prisma::BlendMode::ColorBurn,          "Color Burn",       false},
        {prisma::BlendMode::LinearBurn,         "Linear Burn",      false},
        {prisma::BlendMode::Subtract,           "Subtract",         false},
        {prisma::BlendMode::Lighten,            "Lighten",          true},
        {prisma::BlendMode::Screen,             "Screen",           false},
        {prisma::BlendMode::ColorDodge,         "Color Dodge",      false},
        {prisma::BlendMode::GlowDodge,          "Glow Dodge",       false},
        {prisma::BlendMode::LuminosityShineSai, "Add",              false},
        {prisma::BlendMode::AddGlow,            "Add (Glow)",       false},
        {prisma::BlendMode::Overlay,            "Overlay",          true},
        {prisma::BlendMode::SoftLight,          "Soft Light",       false},
        {prisma::BlendMode::HardLight,          "Hard Light",       false},
        {prisma::BlendMode::VividLight,         "Vivid Light",      false},
        {prisma::BlendMode::LinearLight,        "Linear Light",     false},
        {prisma::BlendMode::PinLight,           "Pin Light",        false},
        {prisma::BlendMode::Difference,         "Difference",       true},
        {prisma::BlendMode::Exclusion,          "Exclusion",        false},
        {prisma::BlendMode::Divide,             "Divide",           false},
        {prisma::BlendMode::Hue,                "Hue",              true},
        {prisma::BlendMode::Saturation,         "Saturation",       false},
        {prisma::BlendMode::Color,              "Color",            false},
        {prisma::BlendMode::Luminosity,         "Luminosity",       false},
        {prisma::BlendMode::BlackBurn,          "Black Burn",       true},
        {prisma::BlendMode::WhiteBurn,          "White Burn",       false},
        {prisma::BlendMode::CompareDensity,     "Compare Density",  false},
        {prisma::BlendMode::EraseCompare,       "Erase (Compare)",  false},
        {prisma::BlendMode::Background,         "Background",       false},
    };
    return kModes;
}

const char* blend_mode_label(prisma::BlendMode mode) {
    for (const auto& entry : studio_blend_modes()) {
        if (entry.mode == mode) return entry.label;
    }
    return "Normal";
}

} // namespace prisma::desktop::widgets
