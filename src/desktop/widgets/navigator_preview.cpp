#include "widgets/widget_common.h"

#include <cmath>

namespace prisma::desktop::widgets {

using namespace prismaui;

ElementPtr navigator_preview(const NavigatorProps& props, const StudioPalette& pal) {
    const uint64_t hid = element_id(props.id);

    auto compute_preview_rect = [](Rect b, int dw, int dh, float& out_scale) -> Rect {
        const float sx = (b.w - 8.0f) / static_cast<float>(std::max(1, dw));
        const float sy = (b.h - 8.0f) / static_cast<float>(std::max(1, dh));
        out_scale = std::max(1e-5f, std::min(sx, sy));
        const float pw = static_cast<float>(dw) * out_scale;
        const float ph = static_cast<float>(dh) * out_scale;
        return {b.x + (b.w - pw) * 0.5f, b.y + (b.h - ph) * 0.5f, pw, ph};
    };

    auto screen_local_to_doc = [](Vec2 local, const NavigatorProps& p) -> Vec2 {
        const float z = std::max(1e-4f, p.zoom);
        const float cx = static_cast<float>(p.doc_width) * 0.5f;
        const float cy = static_cast<float>(p.doc_height) * 0.5f;
        const float rx = (local.x - p.pan.x) / z - cx;
        const float ry = (local.y - p.pan.y) / z - cy;
        const float rad = p.rotation_deg * (3.1415926535f / 180.0f);
        const float c = std::cos(rad);
        const float s = std::sin(rad);
        const float fx = rx * c + ry * s;
        const float fy = -rx * s + ry * c;
        const float sx = p.flipped_h ? -1.0f : 1.0f;
        const float sy = p.flipped_v ? -1.0f : 1.0f;
        return {cx + sx * fx, cy + sy * fy};
    };

    return canvas(
        [hid, props, compute_preview_rect](Rect b, Window& w, PrepaintContext& cx) {
            Hitbox hb{};
            hb.id = hid;
            hb.bounds = b.intersect(cx.clip_rect);
            hb.cursor = CursorKind::Hand;

            auto center_on = [props, b, compute_preview_rect](Vec2 p) {
                if (props.doc_width <= 0 || props.doc_height <= 0) return;
                float scale = 1.0f;
                const Rect pr = compute_preview_rect(b, props.doc_width, props.doc_height, scale);
                const float doc_x = std::clamp((p.x - pr.x) / scale, 0.0f, static_cast<float>(props.doc_width));
                const float doc_y = std::clamp((p.y - pr.y) / scale, 0.0f, static_cast<float>(props.doc_height));
                if (props.on_center_doc) {
                    props.on_center_doc({doc_x, doc_y});
                } else if (props.on_pan) {
                    const Vec2 new_pan{
                        props.viewport_size.width * 0.5f - doc_x * props.zoom,
                        props.viewport_size.height * 0.5f - doc_y * props.zoom
                    };
                    props.on_pan(new_pan);
                }
            };

            auto& cb = hb.ensure_callbacks();
            cb.on_mouse_down = [hid, &w, center_on](MouseDownEvent& ev) {
                if (ev.button != MouseButton::Left) return;
                w.capture_mouse(hid);
                center_on(ev.position);
                ev.handled = true;
            };
            cb.on_mouse_move = [hid, &w, center_on](MouseMoveEvent& ev) {
                if (w.captured_hitbox() == hid && ev.left_down) {
                    center_on(ev.position);
                    ev.handled = true;
                }
            };
            cb.on_mouse_up = [hid, &w](MouseUpEvent& ev) {
                if (w.captured_hitbox() == hid) {
                    w.release_mouse();
                    ev.handled = true;
                }
            };

            cx.hitboxes.insert(std::move(hb));
        },
        [props, pal, compute_preview_rect, screen_local_to_doc](Rect b, Scene& sc, PaintContext&) {
            sc.paint_quad({b, pal.bg_recessed, pal.bg_recessed, GradientDirection::None,
                           Color::transparent(), 0.0f, {}, true});
            if (!props.doc_tex.valid() || props.doc_width <= 0 || props.doc_height <= 0) return;

            float scale = 1.0f;
            const Rect pr = compute_preview_rect(b, props.doc_width, props.doc_height, scale);
            sc.paint_checkerboard(pr, 5.0f, rgb(0xCFCFCF), rgb(0xADADAD));
            sc.paint_quad({pr, Color::transparent(), Color::transparent(), GradientDirection::None,
                           pal.border_hairline, 1.0f, {}, true});
            sc.paint_texture(pr, props.doc_tex, {0.0f, 0.0f, 1.0f, 1.0f}, false,
                             rgb(0xFFFFFF), AlphaMode::Premultiplied);

            if (props.viewport_size.width > 1.0f && props.viewport_size.height > 1.0f && props.zoom > 1e-4f) {
                const float vw = props.viewport_size.width;
                const float vh = props.viewport_size.height;
                const Vec2 d0 = screen_local_to_doc({0.0f, 0.0f}, props);
                const Vec2 d1 = screen_local_to_doc({vw,   0.0f}, props);
                const Vec2 d2 = screen_local_to_doc({vw,   vh},   props);
                const Vec2 d3 = screen_local_to_doc({0.0f, vh},   props);

                const Vec2 q[4] = {
                    {pr.x + d0.x * scale, pr.y + d0.y * scale},
                    {pr.x + d1.x * scale, pr.y + d1.y * scale},
                    {pr.x + d2.x * scale, pr.y + d2.y * scale},
                    {pr.x + d3.x * scale, pr.y + d3.y * scale}
                };

                sc.push_clip(b);
                for (int i = 0; i < 4; ++i) {
                    const Vec2 a = q[i];
                    const Vec2 nxt = q[(i + 1) % 4];
                    sc.paint_line(a, nxt, rgb(0x000000).mul_alpha(0.55f), 2.3f);
                    sc.paint_line(a, nxt, rgb(0xE04F4F), 1.25f);
                }
                sc.pop_clip();
            }
        }
    ).flex_1().w_full().into_any();
}

} // namespace prisma::desktop::widgets
