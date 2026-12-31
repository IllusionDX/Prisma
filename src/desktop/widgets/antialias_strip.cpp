#include "widgets/widget_common.h"

namespace prisma::desktop::widgets {

using namespace prismaui;

ElementPtr antialias_strip(
    std::string id,
    int level,
    const StudioPalette& pal,
    std::function<void(int)> on_change) {
    auto strip = div().id(id).flex().flex_row().w_full().h(22.0f)
        .rounded(2.0f).bg(pal.bg_recessed).border_1(pal.border_hairline)
        .overflow_hidden();

    for (int i = 0; i < 4; ++i) {
        const bool sel = (level == i);
        auto cell = div().id(id + "-step-" + std::to_string(i))
            .flex().flex_row().flex_1().h_full().items_center().justify_center()
            .cursor_pointer()
            .bg(sel ? pal.bg_selected : Color::transparent())
            .hover_bg(sel ? pal.bg_selected : pal.bg_hover)
            .on_click([i, on_change](ClickEvent&, Window& w) {
                if (on_change) on_change(i);
                w.notify();
            });
        if (i > 0) cell.border_l(1.0f, pal.border_hairline);

        cell.child(
            canvas(nullptr, [i, sel, pal](Rect b, Scene& sc, PaintContext&) {
                const Vec2 c{b.x + b.w * 0.5f, b.y + b.h * 0.5f};
                const Color fg = sel ? pal.accent : pal.text_muted;
                if (i == 0) {
                    sc.paint_quad({{c.x - 3.5f, c.y - 3.5f, 7.0f, 7.0f},
                                   fg, fg, GradientDirection::None,
                                   Color::transparent(), 0.0f, {}, true});
                } else {
                    const float halo_r = 3.8f + static_cast<float>(i) * 0.9f;
                    const float halo_a = (34.0f + static_cast<float>(i) * 20.0f) / 255.0f;
                    sc.paint_quad({{c.x - halo_r, c.y - halo_r, halo_r * 2.0f, halo_r * 2.0f},
                                   fg.mul_alpha(halo_a), fg.mul_alpha(halo_a), GradientDirection::None,
                                   Color::transparent(), 0.0f, Corners::all(halo_r), false});
                    const float core_r = 3.2f - static_cast<float>(i) * 0.3f;
                    sc.paint_quad({{c.x - core_r, c.y - core_r, core_r * 2.0f, core_r * 2.0f},
                                   fg, fg, GradientDirection::None,
                                   Color::transparent(), 0.0f, Corners::all(core_r), false});
                }
            }).size_full()
        );
        strip.child(std::move(cell));
    }

    return std::move(strip).into_any();
}

} // namespace prisma::desktop::widgets
