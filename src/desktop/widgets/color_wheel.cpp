#include "widgets/widget_common.h"

#include <vector>

namespace prisma::desktop::widgets {

using namespace prismaui;
using namespace detail;

namespace {

void ensure_hue_ring_texture(GpuContext& gpu, ColorWheelCache& cache, int px_size,
                             float outer_r, float inner_r) {
    px_size = std::clamp(px_size, 64, 512);
    if (cache.ring_tex.valid() &&
        cache.cached_px == px_size &&
        cache.cached_epoch == gpu.device_epoch()) {
        return;
    }

    if (cache.ring_tex.valid()) {
        gpu.destroy_texture(cache.ring_tex);
    }

    std::vector<uint8_t> rgba(static_cast<size_t>(px_size) * static_cast<size_t>(px_size) * 4u, 0);
    const float half = static_cast<float>(px_size) * 0.5f;
    const float scale = half / std::max(1.0f, outer_r);
    const float r_out = outer_r * scale - 1.0f;
    const float r_in = inner_r * scale;

    for (int y = 0; y < px_size; ++y) {
        const float dy = (static_cast<float>(y) + 0.5f) - half;
        for (int x = 0; x < px_size; ++x) {
            const float dx = (static_cast<float>(x) + 0.5f) - half;
            const float dist = std::sqrt(dx * dx + dy * dy);
            if (dist < r_in - 1.5f || dist > r_out + 1.5f) continue;

            const float outer_aa = std::clamp((r_out + 0.6f - dist) / 1.2f, 0.0f, 1.0f);
            const float inner_aa = std::clamp((dist - (r_in - 0.6f)) / 1.2f, 0.0f, 1.0f);
            const float alpha = outer_aa * inner_aa;
            if (alpha <= 0.002f) continue;

            float ang = std::atan2(dy, dx) - kWheelStartAngleRad;
            while (ang < 0.0f) ang += kTwoPi;
            while (ang >= kTwoPi) ang -= kTwoPi;
            const float hue_deg = (ang / kTwoPi) * 360.0f;
            const Color col = hsv_to_rgba(hue_deg, 1.0f, 1.0f);

            const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(px_size) + static_cast<size_t>(x)) * 4u;
            rgba[idx + 0] = static_cast<uint8_t>(std::clamp(std::lround(col.r * 255.0f), 0l, 255l));
            rgba[idx + 1] = static_cast<uint8_t>(std::clamp(std::lround(col.g * 255.0f), 0l, 255l));
            rgba[idx + 2] = static_cast<uint8_t>(std::clamp(std::lround(col.b * 255.0f), 0l, 255l));
            rgba[idx + 3] = static_cast<uint8_t>(std::clamp(std::lround(alpha * 255.0f), 0l, 255l));
        }
    }

    cache.ring_tex = gpu.create_rgba8_texture(px_size, px_size, rgba.data());
    cache.cached_px = px_size;
    cache.cached_epoch = gpu.device_epoch();
}

struct WheelGeom {
    float cx = 0.0f;
    float cy = 0.0f;
    float outer = 50.0f;
    float inner = 37.0f;
    Rect square{};
};

WheelGeom compute_wheel_geom(Rect b) {
    constexpr float kRingThickness = 15.0f;
    constexpr float kRingGap = 6.0f;
    const float side = std::max(40.0f, std::min(b.w, b.h) - 2.0f);
    const float outer = side * 0.5f;
    const float inner = std::max(10.0f, outer - kRingThickness);
    const float half = std::max(8.0f, (inner - kRingGap) * 0.70710678f);
    const float cx = b.x + b.w * 0.5f;
    const float cy = b.y + b.h * 0.5f;
    return {cx, cy, outer, inner, Rect{cx - half, cy - half, half * 2.0f, half * 2.0f}};
}

} // namespace

ElementPtr color_wheel(
    std::string id,
    float hue_deg,
    float sat,
    float val,
    float height_px,
    ColorWheelCache& cache,
    const StudioPalette& pal,
    std::function<void(float new_h_deg, float new_s, float new_v)> on_change) {
    const uint64_t hid = element_id(id);

    return canvas(
        [hid, hue_deg, sat, val, &cache, on_change](Rect b, Window& w, PrepaintContext& cx) {
            Hitbox hb{};
            hb.id = hid;
            hb.bounds = b.intersect(cx.clip_rect);
            hb.cursor = CursorKind::Crosshair;

            auto apply_pick = [b, hue_deg, sat, val, &cache, on_change](Vec2 p) {
                const WheelGeom g = compute_wheel_geom(b);
                if (cache.drag_target == ColorWheelCache::DragTarget::Ring) {
                    float ang = std::atan2(p.y - g.cy, p.x - g.cx) - kWheelStartAngleRad;
                    while (ang < 0.0f) ang += kTwoPi;
                    while (ang >= kTwoPi) ang -= kTwoPi;
                    if (on_change) on_change((ang / kTwoPi) * 360.0f, sat, val);
                } else if (cache.drag_target == ColorWheelCache::DragTarget::Square) {
                    const float new_s = std::clamp((p.x - g.square.x) / std::max(1.0f, g.square.w), 0.0f, 1.0f);
                    const float new_v = 1.0f - std::clamp((p.y - g.square.y) / std::max(1.0f, g.square.h), 0.0f, 1.0f);
                    if (on_change) on_change(hue_deg, new_s, new_v);
                }
            };

            auto& cb = hb.ensure_callbacks();
            cb.on_mouse_down = [hid, b, &cache, &w, apply_pick](MouseDownEvent& ev) {
                if (ev.button != MouseButton::Left) return;
                const WheelGeom g = compute_wheel_geom(b);
                const float dist = std::hypot(ev.position.x - g.cx, ev.position.y - g.cy);
                if (g.square.contains(ev.position)) {
                    cache.drag_target = ColorWheelCache::DragTarget::Square;
                } else if (dist >= g.inner - 3.0f && dist <= g.outer + 4.0f) {
                    cache.drag_target = ColorWheelCache::DragTarget::Ring;
                } else {
                    cache.drag_target = ColorWheelCache::DragTarget::None;
                    return;
                }
                w.capture_mouse(hid);
                apply_pick(ev.position);
                ev.handled = true;
            };

            cb.on_mouse_move = [hid, &cache, &w, apply_pick](MouseMoveEvent& ev) {
                if (w.captured_hitbox() != hid || cache.drag_target == ColorWheelCache::DragTarget::None) return;
                apply_pick(ev.position);
                ev.handled = true;
            };

            cb.on_mouse_up = [hid, &cache, &w](MouseUpEvent& ev) {
                if (cache.drag_target != ColorWheelCache::DragTarget::None) {
                    cache.drag_target = ColorWheelCache::DragTarget::None;
                    if (w.captured_hitbox() == hid) w.release_mouse();
                    ev.handled = true;
                }
            };

            cx.hitboxes.insert(std::move(hb));
        },
        [hue_deg, sat, val, &cache, pal](Rect b, Scene& sc, PaintContext& pcx) {
            const WheelGeom g = compute_wheel_geom(b);
            const int ring_px = static_cast<int>(std::ceil(g.outer * 2.0f * std::max(1.0f, pcx.dpi_scale) * 2.0f));
            ensure_hue_ring_texture(pcx.gpu, cache, ring_px, g.outer, g.inner);

            if (cache.ring_tex.valid()) {
                sc.paint_texture(
                    {g.cx - g.outer, g.cy - g.outer, g.outer * 2.0f, g.outer * 2.0f},
                    cache.ring_tex, {0.0f, 0.0f, 1.0f, 1.0f}, false, rgb(0xFFFFFF), AlphaMode::Straight);
            }

            const Color pure_hue = hsv_to_rgba(hue_deg, 1.0f, 1.0f);
            const Corners sq_rad = Corners::all(2.0f);
            sc.paint_quad({g.square, pure_hue, pure_hue, GradientDirection::None,
                           Color::transparent(), 0.0f, sq_rad, false});
            sc.paint_quad({g.square, rgb(0xFFFFFF), rgb(0xFFFFFF).with_alpha(0.0f),
                           GradientDirection::Horizontal, Color::transparent(), 0.0f, sq_rad, false});
            sc.paint_quad({g.square, rgb(0x000000).with_alpha(0.0f), rgb(0x000000),
                           GradientDirection::Vertical, pal.border_control, 1.0f, sq_rad, false});

            const float mid_r = (g.inner + g.outer) * 0.5f;
            const float ang = kWheelStartAngleRad + (hue_deg / 360.0f) * kTwoPi;
            const Vec2 hue_pos{g.cx + std::cos(ang) * mid_r, g.cy + std::sin(ang) * mid_r};
            const float hr = std::max(4.0f, (g.outer - g.inner) * 0.38f);
            sc.paint_quad({{hue_pos.x - hr - 1.0f, hue_pos.y - hr - 1.0f, (hr + 1.0f) * 2.0f, (hr + 1.0f) * 2.0f},
                           Color::transparent(), Color::transparent(), GradientDirection::None,
                           rgb(0x000000).mul_alpha(0.7f), 1.2f, Corners::all(hr + 1.0f), false});
            sc.paint_quad({{hue_pos.x - hr, hue_pos.y - hr, hr * 2.0f, hr * 2.0f},
                           Color::transparent(), Color::transparent(), GradientDirection::None,
                           rgb(0xEAECEA), 1.6f, Corners::all(hr), false});

            const Vec2 sv_pos{
                g.square.x + std::clamp(sat, 0.0f, 1.0f) * g.square.w,
                g.square.y + (1.0f - std::clamp(val, 0.0f, 1.0f)) * g.square.h
            };
            const float sr = 5.0f;
            sc.paint_quad({{sv_pos.x - sr - 1.0f, sv_pos.y - sr - 1.0f, (sr + 1.0f) * 2.0f, (sr + 1.0f) * 2.0f},
                           Color::transparent(), Color::transparent(), GradientDirection::None,
                           rgb(0x000000).mul_alpha(0.7f), 1.2f, Corners::all(sr + 1.0f), false});
            sc.paint_quad({{sv_pos.x - sr, sv_pos.y - sr, sr * 2.0f, sr * 2.0f},
                           Color::transparent(), Color::transparent(), GradientDirection::None,
                           rgb(0xEAECEA), 1.6f, Corners::all(sr), false});
        }
    ).w_full().h(height_px).into_any();
}

} // namespace prisma::desktop::widgets
