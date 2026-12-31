#include "widgets/widget_common.h"

namespace prisma::desktop::widgets {

using namespace prismaui;

ElementPtr brush_size_grid(
    std::string id,
    float selected_size_px,
    const StudioPalette& pal,
    std::function<void(float)> on_select) {
    static constexpr float kSizes[] = {
        1, 2, 4, 7, 10, 14, 20, 28, 40, 60, 90, 140, 200, 300, 400
    };
    constexpr int kCount = static_cast<int>(std::size(kSizes));

    auto grid = div().id(id).grid_cols(5).w_full().gap(2.0f);
    for (int idx = 0; idx < kCount; ++idx) {
        const float sz = kSizes[idx];
        const bool selected = std::fabs(selected_size_px - sz) < 0.6f;
        const float norm = std::log(sz + 1.0f) / std::log(401.0f);
        const float dot_r = std::clamp(1.1f + norm * 6.9f, 1.1f, 8.0f);
        const float dot_d = dot_r * 2.0f;

        grid.child(
            div().id(id + "-" + std::to_string(idx))
                .flex().flex_col().w_full().h_rem(2.0f).items_center().justify_between()
                .py(2.0f).rounded(2.0f).cursor_pointer()
                .bg(selected ? pal.bg_selected : Color::transparent())
                .border(1.0f, selected ? pal.accent_muted : Color::transparent())
                .hover_bg(selected ? pal.bg_selected : pal.bg_hover)
                .on_click([sz, on_select](ClickEvent&, Window& w) {
                    if (on_select) on_select(sz);
                    w.notify();
                })
                .child(
                    div().w_full().h(16.0f).flex().flex_row().items_center().justify_center()
                        .child(
                            div().size(dot_d).rounded_full()
                                .bg(selected ? pal.text : pal.text.mul_alpha(0.85f))
                        )
                )
                .child(
                    text(std::to_string(static_cast<int>(sz)))
                        .size_rem(0.625f).tabular_nums()
                        .color(selected ? pal.text : pal.text_dim)
                )
        );
    }
    return std::move(grid).into_any();
}

} // namespace prisma::desktop::widgets
