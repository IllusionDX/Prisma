#include "widgets/widget_common.h"

namespace prisma::desktop::widgets {

using namespace prismaui;
using namespace detail;

ElementPtr stroke_preview(const StrokePreviewProps& props, const StudioPalette& pal) {
    return canvas(nullptr, [props, pal](Rect b, Scene& sc, PaintContext&) {
        if (b.w <= 8.0f || b.h <= 6.0f) return;

        if (props.show_frame) {
            sc.paint_quad({b, pal.bg_recessed, pal.bg_recessed, GradientDirection::None,
                           pal.border_hairline, 1.0f, Corners::all(2.0f), true});
        }

        const float pad_x = props.show_frame ? 8.0f : 3.0f;
        const float usable_w = std::max(4.0f, b.w - pad_x * 2.0f);
        const float mid_y = b.y + b.h * 0.5f;
        const float amp = (b.h - 6.0f) * 0.27f;

        const float max_r = std::clamp(
            std::log2(std::max(1.0f, props.size_px) + 1.0f) * (props.show_frame ? 1.05f : 0.85f),
            1.0f,
            std::min(b.h * 0.28f, props.show_frame ? 6.5f : 4.8f));
        const float opacity = std::clamp(props.opacity, 0.15f, 1.0f);
        const float hardness = std::clamp(props.hardness, 0.0f, 1.0f);
        const float min_frac = std::clamp(props.min_size_frac, 0.0f, 1.0f);
        const Color ink_base = pal.text;

        constexpr int kSteps = 64;
        if (hardness < 0.85f) {
            const Color halo_col = ink_base.with_alpha(opacity * (1.0f - hardness) * 0.25f);
            for (int i = 0; i <= kSteps; ++i) {
                const float t = static_cast<float>(i) / static_cast<float>(kSteps);
                const float x = b.x + pad_x + t * usable_w;
                const float y = mid_y - std::sin(t * kTwoPi) * amp;
                const float env = props.pressure_taper ? std::pow(std::sin(t * kPi), 1.1f) : 1.0f;
                const float frac = props.pressure_taper ? (min_frac + (1.0f - min_frac) * env) : 1.0f;
                const float r = std::max(0.55f, max_r * frac * (1.35f - 0.35f * hardness));
                sc.paint_quad({{x - r, y - r, r * 2.0f, r * 2.0f},
                               halo_col, halo_col, GradientDirection::None,
                               Color::transparent(), 0.0f, Corners::all(r), false});
            }
        }

        const Color core_col = ink_base.with_alpha(opacity * (0.55f + 0.45f * hardness) * 0.92f);
        for (int i = 0; i <= kSteps; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(kSteps);
            const float x = b.x + pad_x + t * usable_w;
            const float y = mid_y - std::sin(t * kTwoPi) * amp;
            const float env = props.pressure_taper ? std::pow(std::sin(t * kPi), 1.15f) : 1.0f;
            const float frac = props.pressure_taper ? (min_frac + (1.0f - min_frac) * env) : 1.0f;
            const float r = std::max(0.5f, max_r * frac);
            sc.paint_quad({{x - r, y - r, r * 2.0f, r * 2.0f},
                           core_col, core_col, GradientDirection::None,
                           Color::transparent(), 0.0f, Corners::all(r), false});
        }
    }).w_full().h(props.height).into_any();
}

ElementPtr engine_stroke_banner(TextureHandle tex, std::string subtool_label,
                                float height_px, const StudioPalette& pal) {
    auto backdrop_and_stroke = canvas(nullptr, [tex, pal](Rect b, Scene& sc, PaintContext&) {
        if (b.w <= 4.0f || b.h <= 4.0f) return;
        const float half = std::floor(b.w * 0.5f);
        sc.paint_quad({{b.x, b.y, half, b.h},
                       rgb(0xB4B6B5), rgb(0xB4B6B5), GradientDirection::None,
                       Color::transparent(), 0.0f, {2.0f, 0.0f, 0.0f, 2.0f}, true});
        sc.paint_quad({{b.x + half, b.y, b.w - half, b.h},
                       rgb(0x3E413F), rgb(0x3E413F), GradientDirection::None,
                       Color::transparent(), 0.0f, {0.0f, 2.0f, 2.0f, 0.0f}, true});
        if (tex.valid()) {
            sc.paint_texture(b, tex, {0.0f, 0.0f, 1.0f, 1.0f}, false, rgb(0xFFFFFF));
        }
        sc.paint_quad({b, Color::transparent(), Color::transparent(), GradientDirection::None,
                       pal.border_control, 1.0f, Corners::all(2.0f), true});
    }).size_full().into_any();

    auto wrap = div().w_full().h(height_px).rounded(2.0f).overflow_hidden()
        .child(std::move(backdrop_and_stroke));
    if (!subtool_label.empty()) {
        wrap.child(
            div().absolute().left(4.0f).top(4.0f).px(5.0f).py(1.0f).rounded(2.0f)
                .bg(Color{0.08f, 0.09f, 0.08f, 0.72f})
                .child(text(std::move(subtool_label)).size(10.0f).color(rgb(0xECEFED)))
        );
    }
    return std::move(wrap).into_any();
}

ElementPtr engine_tip_dab_box(TextureHandle tex, float width_px, float height_px,
                              const StudioPalette& pal) {
    return canvas(nullptr, [tex, pal](Rect b, Scene& sc, PaintContext&) {
        if (b.w <= 4.0f || b.h <= 4.0f) return;
        sc.paint_quad({b, rgb(0x2F3230), rgb(0x2F3230), GradientDirection::None,
                       Color::transparent(), 0.0f, Corners::all(2.0f), true});
        if (tex.valid()) {
            sc.paint_texture(b, tex, {0.0f, 0.0f, 1.0f, 1.0f}, false, rgb(0xFFFFFF));
        }
        sc.paint_quad({b, Color::transparent(), Color::transparent(), GradientDirection::None,
                       pal.border_control, 1.0f, Corners::all(2.0f), true});
    }).w(width_px).h(height_px).into_any();
}

} // namespace prisma::desktop::widgets
