#include "widgets/widget_common.h"

namespace prisma::desktop::widgets {

using namespace prismaui;
using namespace detail;

ElementPtr scrub_bar(const ScrubBarProps& props, const StudioPalette& pal) {
    const uint64_t hid = element_id(props.id);
    const std::string val_text = format_scrub_value(props.value, props.decimals, props.suffix);
    const float span = std::max(1e-5f, props.max_value - props.min_value);
    const float frac = std::clamp((props.value - props.min_value) / span, 0.0f, 1.0f);

    auto bar = div()
        .w_full()
        .h(props.height)
        .overflow_hidden()
        .rounded(2.0f);

    bar.child(
        canvas(
            [hid, props](Rect b, Window& w, PrepaintContext& cx) {
                auto& st = w.use_state<ScrubBarState>(hid);
                st.hovered = b.intersect(cx.clip_rect).contains(cx.mouse_pos);

                Hitbox hb{};
                hb.id = hid;
                hb.bounds = b.intersect(cx.clip_rect);
                hb.cursor = CursorKind::ResizeEW;

                auto& cb = hb.ensure_callbacks();
                cb.on_mouse_down = [hid, props, b, &w](MouseDownEvent& ev) {
                    if (ev.button != MouseButton::Left) return;
                    auto& s = w.use_state<ScrubBarState>(hid);
                    s.dragging = true;
                    s.drag_start_x = ev.position.x;
                    w.capture_mouse(hid);

                    const float usable = std::max(1.0f, b.w - 2.0f);
                    const float t = std::clamp((ev.position.x - (b.x + 1.0f)) / usable, 0.0f, 1.0f);
                    float next_v = snap_step(props.min_value + t * (props.max_value - props.min_value),
                                             props.min_value, props.max_value,
                                             ev.mods.shift ? props.step * 0.1f : props.step);
                    s.drag_start_val = next_v;
                    if (props.on_change) props.on_change(next_v);
                    ev.handled = true;
                };

                cb.on_mouse_move = [hid, props, b, &w](MouseMoveEvent& ev) {
                    auto& s = w.use_state<ScrubBarState>(hid);
                    if (!s.dragging || w.captured_hitbox() != hid) return;
                    const float usable = std::max(1.0f, b.w - 2.0f);
                    float next_v = props.value;
                    if (ev.mods.shift) {
                        const float dx = ev.position.x - s.drag_start_x;
                        const float delta = (dx / usable) * (props.max_value - props.min_value) * 0.15f;
                        next_v = snap_step(s.drag_start_val + delta,
                                           props.min_value, props.max_value, props.step * 0.1f);
                    } else {
                        const float t = std::clamp((ev.position.x - (b.x + 1.0f)) / usable, 0.0f, 1.0f);
                        next_v = snap_step(props.min_value + t * (props.max_value - props.min_value),
                                           props.min_value, props.max_value, props.step);
                        s.drag_start_x = ev.position.x;
                        s.drag_start_val = next_v;
                    }
                    if (props.on_change) props.on_change(next_v);
                    ev.handled = true;
                };

                cb.on_mouse_up = [hid, props, &w](MouseUpEvent& ev) {
                    auto& s = w.use_state<ScrubBarState>(hid);
                    if (s.dragging) {
                        s.dragging = false;
                        if (w.captured_hitbox() == hid) w.release_mouse();
                        if (props.on_edit_end) props.on_edit_end();
                        ev.handled = true;
                    }
                };

                cb.on_mouse_wheel = [props](MouseWheelEvent& ev) {
                    const float mult = ev.mods.shift ? 0.1f : 1.0f;
                    const float step = std::max(1e-4f, props.step) * mult;
                    const float dir = (ev.delta_y > 0.0f) ? 1.0f : -1.0f;
                    float next_v = snap_step(props.value + dir * step,
                                             props.min_value, props.max_value, step);
                    if (props.on_change) props.on_change(next_v);
                    if (props.on_edit_end) props.on_edit_end();
                    ev.handled = true;
                };

                cx.hitboxes.insert(std::move(hb));
            },
            [hid, props, frac, pal](Rect b, Scene& sc, PaintContext& pcx) {
                const bool active = pcx.hitboxes &&
                    (pcx.hitboxes->is_hovered(hid) ||
                     (pcx.hitboxes->find_by_id(hid) != nullptr &&
                      pcx.hitboxes->find_by_id(hid)->bounds.contains(pcx.mouse_pos)));

                const Color track_bg = active ? pal.bg_control : pal.bg_recessed;
                const Color fill_bg = active
                    ? lerp_color(pal.accent_fill, pal.accent, 0.12f)
                    : pal.accent_fill;
                const Color border_col = active ? pal.accent_muted : pal.border_hairline;

                sc.paint_quad({b, track_bg, track_bg, GradientDirection::None,
                               Color::transparent(), 0.0f, Corners::all(2.0f), true});

                Rect inner{b.x + 1.0f, b.y + 1.0f, std::max(0.0f, b.w - 2.0f), std::max(0.0f, b.h - 2.0f)};
                sc.push_clip(inner, Corners::all(1.5f));

                if (props.show_checkerboard && inner.w > 0.0f && inner.h > 0.0f) {
                    paint_checkerboard(sc, inner, 4.5f, pal);
                }

                const float fill_w = std::round(inner.w * frac);
                if (fill_w > 0.0f) {
                    if (props.show_checkerboard) {
                        sc.paint_quad({{inner.x, inner.y, fill_w, inner.h},
                                       fill_bg.mul_alpha(0.15f), fill_bg.mul_alpha(0.82f),
                                       GradientDirection::Horizontal, Color::transparent(), 0.0f, {}, false});
                    } else {
                        sc.paint_quad({{inner.x, inner.y, fill_w, inner.h},
                                       fill_bg, fill_bg, GradientDirection::None,
                                       Color::transparent(), 0.0f, {}, false});
                    }
                    if (fill_w < inner.w) {
                        sc.paint_quad({{inner.x + fill_w - 1.0f, inner.y, 1.0f, inner.h},
                                       pal.accent, pal.accent, GradientDirection::None,
                                       Color::transparent(), 0.0f, {}, true});
                    }
                }
                sc.pop_clip();

                sc.paint_quad({b, Color::transparent(), Color::transparent(), GradientDirection::None,
                               border_col, 1.0f, Corners::all(2.0f), true});
            }
        ).size_full()
    );

    auto overlay = div().inset_0().absolute().flex().flex_row().items_center().px(6.0f);
    if (props.label.empty()) {
        overlay.justify_center()
            .child(text(val_text).size(11.5f).tabular_nums().color(pal.text));
    } else {
        overlay.justify_between()
            .child(text(props.label).size(11.5f).color(pal.text_muted))
            .child(text(val_text).size(11.5f).tabular_nums().color(pal.text));
    }
    bar.child(std::move(overlay));
    return std::move(bar).into_any();
}

} // namespace prisma::desktop::widgets
