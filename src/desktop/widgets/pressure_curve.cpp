#include "widgets/widget_common.h"

namespace prisma::desktop::widgets {

using namespace prismaui;

ElementPtr pressure_curve(const PressureCurveProps& props, const StudioPalette& pal) {
    const uint64_t hid = element_id(props.id);
    struct CurveDragState {
        int dragging_idx = -1;
    };

    return canvas(
        [hid, props](Rect b, Window& w, PrepaintContext& cx) {
            auto& st = w.use_state<CurveDragState>(hid ^ 0x50435256ULL);
            Hitbox hb{};
            hb.id = hid;
            hb.bounds = b.intersect(cx.clip_rect);
            hb.cursor = CursorKind::Crosshair;

            const float pad = 8.0f;
            const Rect inner{b.x + pad, b.y + pad, std::max(8.0f, b.w - pad * 2.0f), std::max(8.0f, b.h - pad * 2.0f)};

            auto to_norm = [inner](Vec2 p) -> Vec2 {
                return {
                    std::clamp((p.x - inner.x) / inner.w, 0.0f, 1.0f),
                    std::clamp(1.0f - (p.y - inner.y) / inner.h, 0.0f, 1.0f)
                };
            };

            auto& cb = hb.ensure_callbacks();
            cb.on_mouse_down = [hid, props, inner, to_norm, &w, &st](MouseDownEvent& ev) {
                if (!props.curve) return;
                const auto& pts = props.curve->points();
                int hit_idx = -1;
                float best_d = 10.0f;
                for (int i = 0; i < static_cast<int>(pts.size()); ++i) {
                    const float px = inner.x + pts[i].x * inner.w;
                    const float py = inner.y + (1.0f - pts[i].y) * inner.h;
                    const float d = std::hypot(ev.position.x - px, ev.position.y - py);
                    if (d < best_d) { best_d = d; hit_idx = i; }
                }

                if (ev.button == MouseButton::Right) {
                    if (hit_idx > 0 && hit_idx + 1 < static_cast<int>(pts.size())) {
                        props.curve->removePoint(hit_idx);
                        if (props.on_change) props.on_change();
                        w.notify();
                    }
                    ev.handled = true;
                    return;
                }
                if (ev.button != MouseButton::Left) return;

                if (hit_idx >= 0) {
                    st.dragging_idx = hit_idx;
                } else {
                    const Vec2 n = to_norm(ev.position);
                    props.curve->addPoint(n.x, n.y);
                    const auto& npts = props.curve->points();
                    int found = -1;
                    float bd = 1e9f;
                    for (int i = 0; i < static_cast<int>(npts.size()); ++i) {
                        float d = std::fabs(npts[i].x - n.x);
                        if (d < bd) { bd = d; found = i; }
                    }
                    st.dragging_idx = found;
                    if (props.on_change) props.on_change();
                }
                w.capture_mouse(hid);
                w.notify();
                ev.handled = true;
            };

            cb.on_mouse_move = [hid, props, to_norm, &w, &st](MouseMoveEvent& ev) {
                if (w.captured_hitbox() != hid || !ev.left_down || !props.curve) return;
                if (st.dragging_idx < 0) return;
                const Vec2 n = to_norm(ev.position);
                props.curve->movePoint(st.dragging_idx, n.x, n.y);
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
            sc.paint_quad({b, pal.bg_recessed, pal.bg_recessed, GradientDirection::None,
                           pal.border_hairline, 1.0f, Corners::all(2.0f), true});

            const float pad = 8.0f;
            const Rect inner{b.x + pad, b.y + pad, std::max(8.0f, b.w - pad * 2.0f), std::max(8.0f, b.h - pad * 2.0f)};

            const Color grid_col = pal.border_hairline.mul_alpha(0.75f);
            for (int i = 0; i <= 4; ++i) {
                const float f = static_cast<float>(i) * 0.25f;
                sc.paint_line({inner.x + inner.w * f, inner.y}, {inner.x + inner.w * f, inner.bottom()}, grid_col, 1.0f);
                sc.paint_line({inner.x, inner.y + inner.h * f}, {inner.right(), inner.y + inner.h * f}, grid_col, 1.0f);
            }
            sc.paint_line({inner.x, inner.bottom()}, {inner.right(), inner.y}, pal.text_dim.mul_alpha(0.4f), 1.0f);

            if (!props.curve) return;
            const auto samples = props.curve->sample(40);
            for (size_t i = 0; i + 1 < samples.size(); ++i) {
                const Vec2 p0{inner.x + samples[i].x * inner.w, inner.y + (1.0f - samples[i].y) * inner.h};
                const Vec2 p1{inner.x + samples[i + 1].x * inner.w, inner.y + (1.0f - samples[i + 1].y) * inner.h};
                sc.paint_line(p0, p1, pal.accent, 1.8f);
            }

            for (const auto& pt : props.curve->points()) {
                const float px = inner.x + pt.x * inner.w;
                const float py = inner.y + (1.0f - pt.y) * inner.h;
                sc.paint_quad({{px - 4.0f, py - 4.0f, 8.0f, 8.0f},
                               pal.bg_panel, pal.bg_panel, GradientDirection::None,
                               pal.accent, 1.5f, Corners::all(4.0f), false});
            }
        }
    ).w_full().h(props.height).into_any();
}

} // namespace prisma::desktop::widgets
