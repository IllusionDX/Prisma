#include "widgets/widget_common.h"

namespace prisma::desktop::widgets {

using namespace prismaui;
using namespace detail;

ElementPtr gradient_bar(const GradientBarProps& props, const StudioPalette& pal) {
    const uint64_t hid = element_id(props.id);
    struct GradDragState {
        int dragging_idx = -1;
    };

    auto eval_ramp_color = [](const std::vector<GradientStopUi>& stops, float t) -> Color {
        if (stops.empty()) return rgb(0xFFFFFF);
        if (stops.size() == 1 || t <= stops.front().position) return stops.front().color;
        if (t >= stops.back().position) return stops.back().color;
        for (size_t i = 0; i + 1 < stops.size(); ++i) {
            if (t >= stops[i].position && t <= stops[i + 1].position) {
                float span = std::max(1e-5f, stops[i + 1].position - stops[i].position);
                return lerp_color(stops[i].color, stops[i + 1].color, (t - stops[i].position) / span);
            }
        }
        return stops.back().color;
    };

    return canvas(
        [hid, props, eval_ramp_color](Rect b, Window& w, PrepaintContext& cx) {
            auto& st = w.use_state<GradDragState>(hid ^ 0x47524144ULL);
            Hitbox hb{};
            hb.id = hid;
            hb.bounds = b.intersect(cx.clip_rect);
            hb.cursor = CursorKind::Hand;

            const float pad_x = 6.0f;
            const float track_w = std::max(8.0f, b.w - pad_x * 2.0f);

            auto& cb = hb.ensure_callbacks();
            cb.on_mouse_down = [hid, props, b, pad_x, track_w, &w, &st, eval_ramp_color](MouseDownEvent& ev) {
                if (!props.stops || props.stops->empty()) return;
                auto& stops = *props.stops;
                const float t = std::clamp((ev.position.x - (b.x + pad_x)) / track_w, 0.0f, 1.0f);

                int hit_idx = -1;
                float best_d = 9.5f;
                for (int i = 0; i < static_cast<int>(stops.size()); ++i) {
                    const float hx = b.x + pad_x + stops[i].position * track_w;
                    const float d = std::fabs(ev.position.x - hx);
                    if (d < best_d) { best_d = d; hit_idx = i; }
                }

                if (ev.button == MouseButton::Right) {
                    if (hit_idx >= 0 && stops.size() > 2) {
                        stops.erase(stops.begin() + hit_idx);
                        int next_sel = std::clamp(hit_idx, 0, static_cast<int>(stops.size()) - 1);
                        if (props.on_select) props.on_select(next_sel);
                        if (props.on_change) props.on_change();
                        w.notify();
                    }
                    ev.handled = true;
                    return;
                }
                if (ev.button != MouseButton::Left) return;

                if (hit_idx >= 0) {
                    st.dragging_idx = hit_idx;
                    if (props.on_select) props.on_select(hit_idx);
                    w.capture_mouse(hid);
                } else {
                    Color c = eval_ramp_color(stops, t);
                    stops.push_back({t, c});
                    std::sort(stops.begin(), stops.end(), [](const GradientStopUi& a, const GradientStopUi& rhs) {
                        return a.position < rhs.position;
                    });
                    int added_idx = 0;
                    for (int i = 0; i < static_cast<int>(stops.size()); ++i) {
                        if (std::fabs(stops[i].position - t) < 1e-4f) { added_idx = i; break; }
                    }
                    st.dragging_idx = added_idx;
                    if (props.on_select) props.on_select(added_idx);
                    if (props.on_change) props.on_change();
                    w.capture_mouse(hid);
                }
                w.notify();
                ev.handled = true;
            };

            cb.on_mouse_move = [hid, props, b, pad_x, track_w, &w, &st](MouseMoveEvent& ev) {
                if (w.captured_hitbox() != hid || !ev.left_down || !props.stops) return;
                auto& stops = *props.stops;
                if (st.dragging_idx < 0 || st.dragging_idx >= static_cast<int>(stops.size())) return;
                const float t = std::clamp((ev.position.x - (b.x + pad_x)) / track_w, 0.0f, 1.0f);
                stops[st.dragging_idx].position = t;
                while (st.dragging_idx > 0 && stops[st.dragging_idx].position < stops[st.dragging_idx - 1].position) {
                    std::swap(stops[st.dragging_idx], stops[st.dragging_idx - 1]);
                    --st.dragging_idx;
                }
                while (st.dragging_idx + 1 < static_cast<int>(stops.size()) &&
                       stops[st.dragging_idx].position > stops[st.dragging_idx + 1].position) {
                    std::swap(stops[st.dragging_idx], stops[st.dragging_idx + 1]);
                    ++st.dragging_idx;
                }
                if (props.on_select) props.on_select(st.dragging_idx);
                if (props.on_change) props.on_change();
                w.notify();
                ev.handled = true;
            };

            cb.on_mouse_up = [hid, &w, &st](MouseUpEvent& ev) {
                if (w.captured_hitbox() == hid) {
                    st.dragging_idx = -1;
                    w.release_mouse();
                    ev.handled = true;
                }
            };

            cx.hitboxes.insert(std::move(hb));
        },
        [props, pal](Rect b, Scene& sc, PaintContext&) {
            const float pad_x = 6.0f;
            const float track_w = std::max(8.0f, b.w - pad_x * 2.0f);
            const Rect ramp_r{b.x + pad_x, b.y + 3.0f, track_w, std::max(12.0f, b.h - 17.0f)};

            sc.push_clip(ramp_r, Corners::all(2.0f));
            paint_checkerboard(sc, ramp_r, 5.0f, pal);
            if (props.stops && !props.stops->empty()) {
                const auto& stops = *props.stops;
                const float x_first = ramp_r.x + stops.front().position * ramp_r.w;
                if (x_first > ramp_r.x) {
                    sc.paint_quad({{ramp_r.x, ramp_r.y, x_first - ramp_r.x, ramp_r.h},
                                   stops.front().color, stops.front().color, GradientDirection::None,
                                   Color::transparent(), 0.0f, {}, false});
                }
                for (size_t i = 0; i + 1 < stops.size(); ++i) {
                    const float x0 = ramp_r.x + stops[i].position * ramp_r.w;
                    const float x1 = ramp_r.x + stops[i + 1].position * ramp_r.w;
                    if (x1 > x0) {
                        sc.paint_quad({{x0, ramp_r.y, x1 - x0, ramp_r.h},
                                       stops[i].color, stops[i + 1].color, GradientDirection::Horizontal,
                                       Color::transparent(), 0.0f, {}, false});
                    }
                }
                const float x_last = ramp_r.x + stops.back().position * ramp_r.w;
                if (x_last < ramp_r.right()) {
                    sc.paint_quad({{x_last, ramp_r.y, ramp_r.right() - x_last, ramp_r.h},
                                   stops.back().color, stops.back().color, GradientDirection::None,
                                   Color::transparent(), 0.0f, {}, false});
                }
            }
            sc.pop_clip();

            sc.paint_quad({ramp_r, Color::transparent(), Color::transparent(), GradientDirection::None,
                           pal.border_control, 1.0f, Corners::all(2.0f), true});

            if (props.stops) {
                const float hy = ramp_r.bottom() + 2.0f;
                for (int i = 0; i < static_cast<int>(props.stops->size()); ++i) {
                    const auto& s = (*props.stops)[i];
                    const float cx_pos = ramp_r.x + s.position * ramp_r.w;
                    const bool sel = (i == props.selected_index);
                    const float hw = sel ? 10.0f : 8.0f;
                    const float hh = sel ? 11.0f : 9.0f;
                    sc.paint_quad({{cx_pos - hw * 0.5f, hy, hw, hh},
                                   s.color.with_alpha(1.0f), s.color.with_alpha(1.0f), GradientDirection::None,
                                   sel ? pal.accent : pal.border_control, sel ? 1.5f : 1.0f, Corners::all(2.0f), true});
                }
            }
        }
    ).w_full().h(props.height).into_any();
}

} // namespace prisma::desktop::widgets
