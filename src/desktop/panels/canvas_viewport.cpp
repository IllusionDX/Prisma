#include "panels/studio_panels.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace prisma::desktop::panels {

using namespace prismaui;
using namespace prisma::desktop::widgets;

namespace {

constexpr uint64_t kIdCanvas = element_id("prisma::canvas");
static constexpr std::string_view kEmptyLogoSvg =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">)"
    R"(<polygon points="12,2.5 21.5,19 2.5,19" fill="none" stroke="#E2E2E8" stroke-width="1.6" stroke-linejoin="round"/>)"
    R"(<polygon points="12,7.5 17.5,17 6.5,17" fill="#9A7CE8" fill-opacity="0.78"/>)"
    R"(</svg>)";

bool compute_visible_rotated_local_rect(const DocumentTab& tab, float vw, float vh,
                                        int& out_lx, int& out_ly, int& out_lw, int& out_lh) {
    const float dw = static_cast<float>(tab.doc.width());
    const float dh = static_cast<float>(tab.doc.height());
    const Vec2 c[4] = {
        tab.doc_to_screen_local({0.0f, 0.0f}),
        tab.doc_to_screen_local({dw,   0.0f}),
        tab.doc_to_screen_local({dw,   dh}),
        tab.doc_to_screen_local({0.0f, dh})
    };
    float min_x = c[0].x, max_x = c[0].x;
    float min_y = c[0].y, max_y = c[0].y;
    for (int i = 1; i < 4; ++i) {
        min_x = std::min(min_x, c[i].x);
        max_x = std::max(max_x, c[i].x);
        min_y = std::min(min_y, c[i].y);
        max_y = std::max(max_y, c[i].y);
    }
    const int x0 = std::max(0, static_cast<int>(std::floor(min_x)));
    const int y0 = std::max(0, static_cast<int>(std::floor(min_y)));
    const int x1 = std::min(static_cast<int>(std::ceil(vw)), static_cast<int>(std::ceil(max_x)));
    const int y1 = std::min(static_cast<int>(std::ceil(vh)), static_cast<int>(std::ceil(max_y)));
    if (x1 <= x0 || y1 <= y0) return false;
    out_lx = x0;
    out_ly = y0;
    out_lw = x1 - x0;
    out_lh = y1 - y0;
    return true;
}

} // namespace

ElementPtr build_canvas_column(StudioAppState& st, DocumentTab* cur,
                               const StudioPalette& pal, Window& win) {
    // 28px Document Tab Strip (hidden when zero tabs are open)
    auto tab_bar = div().flex().flex_row().w_full().h(28).px(4.0f).gap(2.0f).items_center()
        .bg(pal.bg_recessed).border_b(1.0f, pal.border_hairline);
    for (int i = 0; i < static_cast<int>(st.tabs.size()); ++i) {
        const bool active = (i == st.active_tab);
        const auto& t = st.tabs[i];
        std::string label = t->title + (t->doc.isModified() ? " *" : "");
        tab_bar.child(
            div().id("doc-tab-" + std::to_string(t->id))
                .flex().flex_row().items_center().gap(7.0f).h(24).px(10.0f)
                .bg(active ? pal.bg_panel : Color::transparent())
                .border_b(1.5f, active ? pal.accent : Color::transparent())
                .hover_bg(active ? pal.bg_panel : pal.bg_hover)
                .cursor_pointer()
                .on_mouse_down([&st, &win, i](MouseDownEvent& ev) {
                    if (ev.button == MouseButton::Middle) {
                        ev.handled = true;
                        st.request_close_tab(i, win.gpu());
                        win.notify();
                        return;
                    }
                    st.active_tab = i;
                })
                .child(text(label).size(12.0f).color(active ? pal.text : pal.text_muted))
                .child(
                    div().id("close-tab-" + std::to_string(t->id))
                        .size(16).rounded(2.0f).flex().flex_row().items_center().justify_center()
                        .hover_bg(pal.bg_hover)
                        .child(text("x").size(10.5f).color(pal.text_dim))
                        .on_mouse_down([&st, &win, i](MouseDownEvent& ev) {
                            ev.handled = true;
                            st.request_close_tab(i, win.gpu());
                            win.notify();
                        })
                )
        );
    }
    tab_bar.child(
        div().id("new-tab-btn").size(22).rounded(2.0f)
            .flex().flex_row().items_center().justify_center()
            .hover_bg(pal.bg_hover).cursor_pointer()
            .child(text("+").size(13.5f).color(pal.text_muted))
            .on_click([](ClickEvent&, Window& w) { w.dispatch_action("file::new_dialog"); })
    );

    ElementPtr viewport_el;
    if (!cur) {
        viewport_el = div().flex().flex_col().flex_1().size_full()
            .items_center().justify_center().gap_3()
            .child(svg_string("empty-logo", kEmptyLogoSvg).size(38).tint(pal.text_dim))
            .child(text("No document open").size(13.5f).color(pal.text_muted))
            .child(text("Press Ctrl+N for a new canvas or drop an image / brush file here").size(11.0f).color(pal.text_dim))
            .child(
                div().flex().flex_row().gap(8.0f).mt(4.0f)
                    .child(build_chip_button("empty-new-canvas", "New Canvas (Ctrl+N)", true, pal, [](Window& w) {
                        w.dispatch_action("file::new_dialog");
                    }))
                    .child(build_chip_button("empty-open-file", "Open File (Ctrl+O)", false, pal, [](Window& w) {
                        w.dispatch_action("file::open");
                    }))
            )
            .into_any();
    } else {
        viewport_el = canvas(
            [&st, cur](Rect bounds, Window& w, PrepaintContext& cx) {
                if (bounds.w > 10.0f && bounds.h > 10.0f) {
                    cur->last_viewport_size = {bounds.w, bounds.h};
                    if (cur->fit_on_next_layout) {
                        cur->fit_on_next_layout = false;
                        cur->fit_to_viewport();
                    } else if (!cur->pan_initialized) {
                        cur->pan_initialized = true;
                        cur->set_pan_for_doc_at_local(
                            {static_cast<float>(cur->doc.width()) * 0.5f, static_cast<float>(cur->doc.height()) * 0.5f},
                            {bounds.w * 0.5f, bounds.h * 0.5f});
                    }
                }

                // Pre-upload rotated viewport slice outside swapchain render pass ONLY when CPU fallback is active.
                if (w.gpu().backend_kind() != GpuBackendKind::D3D11 &&
                    w.gpu().backend_kind() != GpuBackendKind::Vulkan &&
                    std::fabs(cur->view_rotation_deg) >= 1e-3f && bounds.w > 4.0f && bounds.h > 4.0f) {
                    int lx = 0, ly = 0, lw = 0, lh = 0;
                    if (compute_visible_rotated_local_rect(*cur, bounds.w, bounds.h, lx, ly, lw, lh)) {
                        cur->sync_rotated_view_texture(w.gpu(), lx, ly, lw, lh);
                    }
                }

                Hitbox hb{};
                hb.id = kIdCanvas;
                hb.bounds = bounds.intersect(cx.clip_rect);
                const bool temp_eyedropper = st.alt_held && !st.ctrl_held && !st.space_held && !st.r_held;
                if (st.resizing_brush) {
                    hb.cursor = CursorKind::ResizeEW;
                } else if (st.scrub_zooming) {
                    hb.cursor = st.scrub_zoom_out ? CursorKind::ZoomOut : CursorKind::ZoomIn;
                } else if (st.space_held && st.ctrl_held) {
                    hb.cursor = CursorKind::ZoomIn;
                } else if (st.tool == ActiveTool::Hand || st.panning || st.space_held || st.r_held || st.rotating_view) {
                    hb.cursor = CursorKind::Hand;
                } else if (temp_eyedropper || st.eyedropping || st.tool == ActiveTool::Eyedropper) {
                    hb.cursor = CursorKind::Hidden;
                } else if (!cur->doc.isTransformActive() &&
                           (st.tool == ActiveTool::Brush || st.tool == ActiveTool::Eraser ||
                            st.tool == ActiveTool::Liquify || st.tool == ActiveTool::MagicFill)) {
                    hb.cursor = CursorKind::Hidden;
                } else {
                    hb.cursor = CursorKind::Crosshair;
                }

                auto to_doc = [cur, bounds](Vec2 vp) -> Vec2 {
                    return cur->screen_local_to_doc({vp.x - bounds.x, vp.y - bounds.y});
                };
                auto from_doc = [cur, bounds](Vec2 dp) -> Vec2 {
                    const Vec2 loc = cur->doc_to_screen_local(dp);
                    return {bounds.x + loc.x, bounds.y + loc.y};
                };
                auto clamp_stroke_doc = [&st, cur](Vec2 dp) -> Vec2 {
                    const float margin = std::max(128.0f, st.current_preset().size_px * 1.5f);
                    return {
                        std::clamp(dp.x, -margin, static_cast<float>(cur->doc.width()) + margin),
                        std::clamp(dp.y, -margin, static_cast<float>(cur->doc.height()) + margin)
                    };
                };
                auto effective_sel_op = [&st](const Modifiers& m) -> prisma::Document::SelectionOp {
                    if (m.shift && m.alt) return prisma::Document::SelectionOp::Intersect;
                    if (m.shift) return prisma::Document::SelectionOp::Add;
                    if (m.alt) return prisma::Document::SelectionOp::Subtract;
                    return static_cast<prisma::Document::SelectionOp>(st.sel_op);
                };
                auto compute_lollipop_screen_pos = [](const Vec2 c[4]) -> Vec2 {
                    const Vec2 top_mid{(c[0].x + c[1].x) * 0.5f, (c[0].y + c[1].y) * 0.5f};
                    const Vec2 bot_mid{(c[3].x + c[2].x) * 0.5f, (c[3].y + c[2].y) * 0.5f};
                    float nx = top_mid.x - bot_mid.x;
                    float ny = top_mid.y - bot_mid.y;
                    const float len = std::hypot(nx, ny);
                    if (len > 1e-3f) { nx /= len; ny /= len; } else { nx = 0.0f; ny = -1.0f; }
                    return {top_mid.x + nx * 24.0f, top_mid.y + ny * 24.0f};
                };

                auto hit_transform_handle = [&st, from_doc, compute_lollipop_screen_pos](Vec2 vp) -> int {
                    const float rad = 9.0f;
                    const Vec2 piv_v = from_doc({st.xf_pivot_x, st.xf_pivot_y});
                    if (std::hypot(vp.x - piv_v.x, vp.y - piv_v.y) <= rad) return 8;
                    Vec2 c[4];
                    for (int i = 0; i < 4; ++i) {
                        c[i] = from_doc({st.xf_quad[i * 2], st.xf_quad[i * 2 + 1]});
                        if (std::hypot(vp.x - c[i].x, vp.y - c[i].y) <= rad) return i;
                    }
                    const Vec2 lol = compute_lollipop_screen_pos(c);
                    if (std::hypot(vp.x - lol.x, vp.y - lol.y) <= rad + 1.5f) return 11;
                    for (int i = 0; i < 4; ++i) {
                        const Vec2 mid{(c[i].x + c[(i + 1) % 4].x) * 0.5f, (c[i].y + c[(i + 1) % 4].y) * 0.5f};
                        if (std::hypot(vp.x - mid.x, vp.y - mid.y) <= rad) return 4 + i;
                    }
                    bool inside = false;
                    for (int i = 0, j = 3; i < 4; j = i++) {
                        if (((c[i].y > vp.y) != (c[j].y > vp.y)) &&
                            (vp.x < (c[j].x - c[i].x) * (vp.y - c[i].y) / ((c[j].y - c[i].y) + 1e-6f) + c[i].x))
                            inside = !inside;
                    }
                    return inside ? 9 : 10;
                };

                auto& cb = hb.ensure_callbacks();
                cb.on_pointer = [&st, cur, bounds, &w, to_doc, clamp_stroke_doc, effective_sel_op, hit_transform_handle](PointerEvent& ev) {
                    // Ignore background pointer/tablet packets when this window does not have focus.
                    if (!w.is_window_focused()) {
                        if (st.painting) {
                            cur->painter.flushBatch();
                            cur->painter.end();
                            cur->mark_active_thumb_dirty();
                            if (st.recording_net_stroke) {
                                st.session_mgr.submit_local_op(st.active_net_stroke);
                                st.recording_net_stroke = false;
                                st.active_net_stroke.stroke.samples.clear();
                            }
                            st.painting = false;
                            w.release_mouse();
                        }
                        return;
                    }
                    st.hover_canvas_pos = ev.sample.position;
                    st.hover_doc_pos = to_doc(ev.sample.position);
                    st.cursor_in_canvas = true;
                    st.shift_held = ev.mods.shift;
                    st.ctrl_held = ev.mods.ctrl;
                    st.alt_held = ev.mods.alt;
                    st.open_menu = -1;
                    st.blend_dropdown_open = false;
                    st.layer_ctx_index = -1;

                    if (ev.action == PointerAction::Down && st.canvas_focus.valid() &&
                        w.focused_id() != st.canvas_focus.id) {
                        st.canvas_focus.focus(w);
                    }

                    // 1. Zoom-compensated Ctrl+Alt interactive resize (Brush / Eraser / Liquify / MagicFill)
                    if (ev.action == PointerAction::Down && ev.button == MouseButton::Left && ev.mods.ctrl && ev.mods.alt) {
                        st.resizing_brush = true;
                        st.resize_anchor = ev.sample.position;
                        if (st.tool == ActiveTool::Liquify) st.resize_start_px = st.liquify_radius;
                        else if (st.tool == ActiveTool::MagicFill) st.resize_start_px = st.magic_fill_radius;
                        else st.resize_start_px = st.current_preset().size_px;
                        w.capture_mouse(kIdCanvas);
                        ev.handled = true;
                        return;
                    }
                    if (st.resizing_brush) {
                        if (ev.action == PointerAction::Move) {
                            const float screen_dx = ev.sample.position.x - st.resize_anchor.x;
                            const float zoom_scale = 1.0f / std::max(0.15f, cur->zoom);
                            if (st.tool == ActiveTool::Liquify) {
                                st.liquify_radius = std::clamp(st.resize_start_px + screen_dx * 0.5f * zoom_scale, 8.0f, 600.0f);
                                st.status_message = "Liquify Radius: " + std::to_string(static_cast<int>(std::lround(st.liquify_radius))) + " px";
                            } else if (st.tool == ActiveTool::MagicFill) {
                                st.magic_fill_radius = std::clamp(st.resize_start_px + screen_dx * 0.5f * zoom_scale, 4.0f, 300.0f);
                                st.status_message = "Magic Fill Radius: " + std::to_string(static_cast<int>(std::lround(st.magic_fill_radius))) + " px";
                            } else {
                                st.current_preset().size_px = std::clamp(st.resize_start_px + screen_dx * zoom_scale, 1.0f, 400.0f);
                                st.status_message = "Brush Size: " + std::to_string(static_cast<int>(std::lround(st.current_preset().size_px))) + " px";
                            }
                        } else if (ev.action == PointerAction::Up || ev.action == PointerAction::Cancel) {
                            st.resizing_brush = false;
                            w.release_mouse();
                        }
                        ev.handled = true;
                        return;
                    }

                    // 2. Temporary Space+Ctrl interactive scrub zoom (native ZoomIn/ZoomOut cursor)
                    if (ev.action == PointerAction::Down && ev.button == MouseButton::Left && st.space_held && ev.mods.ctrl) {
                        st.scrub_zooming = true;
                        st.scrub_zoom_out = false;
                        st.scrub_zoom_anchor = ev.sample.position;
                        st.scrub_zoom_start_z = cur->zoom;
                        w.capture_mouse(kIdCanvas);
                        ev.handled = true;
                        return;
                    }
                    if (st.scrub_zooming) {
                        if (ev.action == PointerAction::Move) {
                            const float delta = (ev.sample.position.x - st.scrub_zoom_anchor.x) -
                                                (ev.sample.position.y - st.scrub_zoom_anchor.y);
                            const float old_z = cur->zoom;
                            cur->zoom = std::clamp(st.scrub_zoom_start_z * std::pow(1.0065f, delta), 0.08f, 16.0f);
                            st.scrub_zoom_out = (delta < 0.0f);
                            const Vec2 loc{st.scrub_zoom_anchor.x - bounds.x, st.scrub_zoom_anchor.y - bounds.y};
                            cur->pan.x = loc.x - (loc.x - cur->pan.x) * (cur->zoom / old_z);
                            cur->pan.y = loc.y - (loc.y - cur->pan.y) * (cur->zoom / old_z);
                            st.status_message = "Zoom: " + std::to_string(static_cast<int>(std::lround(cur->zoom * 100.0f))) + "%";
                        } else if (ev.action == PointerAction::Up || ev.action == PointerAction::Cancel) {
                            st.scrub_zooming = false;
                            st.scrub_zoom_out = false;
                            w.release_mouse();
                        }
                        ev.handled = true;
                        return;
                    }

                    // 3. Temporary R+Drag interactive view rotation (+Shift 15 deg snap)
                    if (ev.action == PointerAction::Down && ev.button == MouseButton::Left && st.r_held) {
                        st.rotating_view = true;
                        const Vec2 vc{bounds.x + bounds.w * 0.5f, bounds.y + bounds.h * 0.5f};
                        st.rotate_start_pointer_rad = std::atan2(ev.sample.position.y - vc.y, ev.sample.position.x - vc.x);
                        st.rotate_start_view_deg = cur->view_rotation_deg;
                        w.capture_mouse(kIdCanvas);
                        ev.handled = true;
                        return;
                    }
                    if (st.rotating_view) {
                        if (ev.action == PointerAction::Move) {
                            const Vec2 vc{bounds.x + bounds.w * 0.5f, bounds.y + bounds.h * 0.5f};
                            const float ang = std::atan2(ev.sample.position.y - vc.y, ev.sample.position.x - vc.x);
                            float new_deg = st.rotate_start_view_deg + (ang - st.rotate_start_pointer_rad) * (180.0f / 3.1415926535f);
                            if (ev.mods.shift) {
                                new_deg = std::round(new_deg / 15.0f) * 15.0f;
                            }
                            cur->rotate_view_around_center(new_deg);
                            char rbuf[48];
                            std::snprintf(rbuf, sizeof(rbuf), "View Rotation: %.1f deg", static_cast<double>(cur->view_rotation_deg));
                            st.status_message = rbuf;
                        } else if (ev.action == PointerAction::Up || ev.action == PointerAction::Cancel) {
                            st.rotating_view = false;
                            w.release_mouse();
                        }
                        ev.handled = true;
                        return;
                    }

                    // 4. Space hold, Middle button, or Hand tool -> Pan
                    if (ev.action == PointerAction::Down &&
                        (st.space_held || ev.button == MouseButton::Middle || st.tool == ActiveTool::Hand)) {
                        st.panning = true;
                        st.pan_last_pos = ev.sample.position;
                        w.capture_mouse(kIdCanvas);
                        ev.handled = true;
                        return;
                    }
                    if (st.panning) {
                        if (ev.action == PointerAction::Move) {
                            cur->pan.x += ev.sample.position.x - st.pan_last_pos.x;
                            cur->pan.y += ev.sample.position.y - st.pan_last_pos.y;
                            st.pan_last_pos = ev.sample.position;
                        } else if (ev.action == PointerAction::Up || ev.action == PointerAction::Cancel) {
                            st.panning = false;
                            w.release_mouse();
                        }
                        ev.handled = true;
                        return;
                    }

                    // Active Free Transform interactive quad manipulation
                    if (cur->doc.isTransformActive()) {
                        if (ev.action == PointerAction::Down && ev.button == MouseButton::Left) {
                            st.xf_drag_mode = hit_transform_handle(ev.sample.position);
                            st.xf_drag_start_doc = to_doc(ev.sample.position);
                            std::memcpy(st.xf_orig_quad, st.xf_quad, sizeof(st.xf_quad));
                            st.xf_orig_pivot_x = st.xf_pivot_x;
                            st.xf_orig_pivot_y = st.xf_pivot_y;
                            w.capture_mouse(kIdCanvas);
                            ev.handled = true;
                            return;
                        }
                        if (ev.action == PointerAction::Move) {
                            if (st.xf_drag_mode < 0) {
                                st.xf_hover_handle = hit_transform_handle(ev.sample.position);
                                return;
                            }
                            const Vec2 dp = to_doc(ev.sample.position);
                            float dx = dp.x - st.xf_drag_start_doc.x;
                            float dy = dp.y - st.xf_drag_start_doc.y;
                            if (st.xf_drag_mode == 8) {
                                st.xf_pivot_x = st.xf_orig_pivot_x + dx;
                                st.xf_pivot_y = st.xf_orig_pivot_y + dy;
                                cur->doc.setTransformOverlay(st.xf_quad, st.xf_pivot_x, st.xf_pivot_y, 8);
                            } else if (st.xf_drag_mode == 9) {
                                if (ev.mods.shift) {
                                    const float adx = std::fabs(dx), ady = std::fabs(dy);
                                    if (adx > ady * 2.0f) dy = 0.0f;
                                    else if (ady > adx * 2.0f) dx = 0.0f;
                                    else {
                                        const float d = (adx + ady) * 0.5f;
                                        dx = (dx < 0.0f) ? -d : d;
                                        dy = (dy < 0.0f) ? -d : d;
                                    }
                                }
                                for (int i = 0; i < 4; ++i) {
                                    st.xf_quad[i * 2 + 0] = st.xf_orig_quad[i * 2 + 0] + dx;
                                    st.xf_quad[i * 2 + 1] = st.xf_orig_quad[i * 2 + 1] + dy;
                                }
                                st.xf_pivot_x = st.xf_orig_pivot_x + dx;
                                st.xf_pivot_y = st.xf_orig_pivot_y + dy;
                                cur->doc.updateTransform(st.xf_quad, st.xf_interp, st.xf_pivot_x, st.xf_pivot_y, 9);
                            } else if (st.xf_drag_mode == 10 || st.xf_drag_mode == 11) {
                                const float a0 = std::atan2(st.xf_drag_start_doc.y - st.xf_orig_pivot_y, st.xf_drag_start_doc.x - st.xf_orig_pivot_x);
                                const float a1 = std::atan2(dp.y - st.xf_orig_pivot_y, dp.x - st.xf_orig_pivot_x);
                                float da = a1 - a0;
                                if (ev.mods.shift) {
                                    constexpr float kSnap = 3.1415926535f / 12.0f;
                                    da = std::round(da / kSnap) * kSnap;
                                }
                                const float ca = std::cos(da), sa = std::sin(da);
                                for (int i = 0; i < 4; ++i) {
                                    const float rx = st.xf_orig_quad[i * 2 + 0] - st.xf_orig_pivot_x;
                                    const float ry = st.xf_orig_quad[i * 2 + 1] - st.xf_orig_pivot_y;
                                    st.xf_quad[i * 2 + 0] = st.xf_orig_pivot_x + rx * ca - ry * sa;
                                    st.xf_quad[i * 2 + 1] = st.xf_orig_pivot_y + rx * sa + ry * ca;
                                }
                                cur->doc.updateTransform(st.xf_quad, st.xf_interp, st.xf_pivot_x, st.xf_pivot_y, 10);
                            } else if (st.xf_drag_mode >= 0 && st.xf_drag_mode < 4) {
                                const int idx = st.xf_drag_mode;
                                std::memcpy(st.xf_quad, st.xf_orig_quad, sizeof(st.xf_quad));
                                const bool persp = (st.xf_mode == 3) || (st.xf_mode == 0 && ev.mods.ctrl);
                                if (persp) {
                                    st.xf_quad[idx * 2 + 0] = st.xf_orig_quad[idx * 2 + 0] + dx;
                                    st.xf_quad[idx * 2 + 1] = st.xf_orig_quad[idx * 2 + 1] + dy;
                                    if (ev.mods.alt) {
                                        const int peer = (idx ^ 1);
                                        st.xf_quad[peer * 2 + 0] = st.xf_orig_quad[peer * 2 + 0] - dx;
                                        st.xf_quad[peer * 2 + 1] = st.xf_orig_quad[peer * 2 + 1] + dy;
                                    }
                                } else if (st.xf_mode == 2) {
                                    st.xf_quad[idx * 2 + 0] = st.xf_orig_quad[idx * 2 + 0] + dx;
                                } else {
                                    const int opp = (idx + 2) % 4;
                                    const float ox = ev.mods.alt ? st.xf_orig_pivot_x : st.xf_orig_quad[opp * 2 + 0];
                                    const float oy = ev.mods.alt ? st.xf_orig_pivot_y : st.xf_orig_quad[opp * 2 + 1];
                                    const float vx0 = st.xf_orig_quad[idx * 2 + 0] - ox, vy0 = st.xf_orig_quad[idx * 2 + 1] - oy;
                                    const float vx1 = (st.xf_orig_quad[idx * 2 + 0] + dx) - ox, vy1 = (st.xf_orig_quad[idx * 2 + 1] + dy) - oy;
                                    float sx = (std::fabs(vx0) > 1.0f) ? (vx1 / vx0) : 1.0f;
                                    float sy = (std::fabs(vy0) > 1.0f) ? (vy1 / vy0) : 1.0f;
                                    if (ev.mods.shift) {
                                        float uni = (std::fabs(sx) + std::fabs(sy)) * 0.5f;
                                        sx = (sx < 0.0f) ? -uni : uni;
                                        sy = (sy < 0.0f) ? -uni : uni;
                                    }
                                    for (int i = 0; i < 4; ++i) {
                                        st.xf_quad[i * 2 + 0] = ox + (st.xf_orig_quad[i * 2 + 0] - ox) * sx;
                                        st.xf_quad[i * 2 + 1] = oy + (st.xf_orig_quad[i * 2 + 1] - oy) * sy;
                                    }
                                    if (!ev.mods.alt) {
                                        st.xf_pivot_x = ox + (st.xf_orig_pivot_x - ox) * sx;
                                        st.xf_pivot_y = oy + (st.xf_orig_pivot_y - oy) * sy;
                                    }
                                }
                                cur->doc.updateTransform(st.xf_quad, st.xf_interp, st.xf_pivot_x, st.xf_pivot_y, idx);
                            } else if (st.xf_drag_mode >= 4 && st.xf_drag_mode < 8) {
                                const int e = st.xf_drag_mode - 4, a = e, b = (e + 1) % 4;
                                std::memcpy(st.xf_quad, st.xf_orig_quad, sizeof(st.xf_quad));
                                const bool skew = (st.xf_mode == 2) || (st.xf_mode == 0 && ev.mods.ctrl);
                                if (skew) {
                                    // Project delta onto the edge tangent vector for pure edge skew
                                    float tx = st.xf_orig_quad[b * 2 + 0] - st.xf_orig_quad[a * 2 + 0];
                                    float ty = st.xf_orig_quad[b * 2 + 1] - st.xf_orig_quad[a * 2 + 1];
                                    const float tlen = std::hypot(tx, ty);
                                    if (tlen > 1e-3f) { tx /= tlen; ty /= tlen; }
                                    const float proj = dx * tx + dy * ty;
                                    const float sdx = tx * proj, sdy = ty * proj;
                                    st.xf_quad[a * 2 + 0] = st.xf_orig_quad[a * 2 + 0] + sdx;
                                    st.xf_quad[a * 2 + 1] = st.xf_orig_quad[a * 2 + 1] + sdy;
                                    st.xf_quad[b * 2 + 0] = st.xf_orig_quad[b * 2 + 0] + sdx;
                                    st.xf_quad[b * 2 + 1] = st.xf_orig_quad[b * 2 + 1] + sdy;
                                    if (ev.mods.alt) {
                                        const int oa = (e + 2) % 4, ob = (e + 3) % 4;
                                        st.xf_quad[oa * 2 + 0] = st.xf_orig_quad[oa * 2 + 0] - sdx;
                                        st.xf_quad[oa * 2 + 1] = st.xf_orig_quad[oa * 2 + 1] - sdy;
                                        st.xf_quad[ob * 2 + 0] = st.xf_orig_quad[ob * 2 + 0] - sdx;
                                        st.xf_quad[ob * 2 + 1] = st.xf_orig_quad[ob * 2 + 1] - sdy;
                                    }
                                } else {
                                    st.xf_quad[a * 2 + 0] = st.xf_orig_quad[a * 2 + 0] + dx;
                                    st.xf_quad[a * 2 + 1] = st.xf_orig_quad[a * 2 + 1] + dy;
                                    st.xf_quad[b * 2 + 0] = st.xf_orig_quad[b * 2 + 0] + dx;
                                    st.xf_quad[b * 2 + 1] = st.xf_orig_quad[b * 2 + 1] + dy;
                                    if (ev.mods.alt) {
                                        const int oa = (e + 2) % 4, ob = (e + 3) % 4;
                                        st.xf_quad[oa * 2 + 0] = st.xf_orig_quad[oa * 2 + 0] - dx;
                                        st.xf_quad[oa * 2 + 1] = st.xf_orig_quad[oa * 2 + 1] - dy;
                                        st.xf_quad[ob * 2 + 0] = st.xf_orig_quad[ob * 2 + 0] - dx;
                                        st.xf_quad[ob * 2 + 1] = st.xf_orig_quad[ob * 2 + 1] - dy;
                                    } else {
                                        st.xf_pivot_x = st.xf_orig_pivot_x + dx * 0.5f;
                                        st.xf_pivot_y = st.xf_orig_pivot_y + dy * 0.5f;
                                    }
                                }
                                cur->doc.updateTransform(st.xf_quad, st.xf_interp, st.xf_pivot_x, st.xf_pivot_y, st.xf_drag_mode);
                            }
                            ev.handled = true;
                            return;
                        }
                        if ((ev.action == PointerAction::Up || ev.action == PointerAction::Cancel) && st.xf_drag_mode >= 0) {
                            st.xf_drag_mode = -1;
                            w.release_mouse();
                            ev.handled = true;
                        }
                        return;
                    }

                    // Right-click, Eyedropper tool, or temporary Alt+LeftClick / Alt+Drag eyedropper
                    const bool alt_eyedrop = (ev.button == MouseButton::Left && (ev.mods.alt || st.alt_held) && !ev.mods.ctrl);
                    auto sample_color_at = [&st, cur, &to_doc](Vec2 vp_pos) {
                        Vec2 dp = to_doc(vp_pos);
                        int ix = static_cast<int>(std::floor(dp.x)), iy = static_cast<int>(std::floor(dp.y));
                        if (ix >= 0 && iy >= 0 && ix < cur->doc.width() && iy < cur->doc.height()) {
                            st.set_primary_color(unpack_rgba8(cur->doc.sampleCompositePixel8(ix, iy)));
                            st.transparent_color_active = false;
                        }
                    };
                    if (ev.action == PointerAction::Down &&
                        (ev.button == MouseButton::Right || st.tool == ActiveTool::Eyedropper || alt_eyedrop)) {
                        sample_color_at(ev.sample.position);
                        st.eyedropping = true;
                        w.capture_mouse(kIdCanvas);
                        ev.handled = true;
                        return;
                    }
                    if (st.eyedropping) {
                        if (ev.action == PointerAction::Move) {
                            sample_color_at(ev.sample.position);
                        } else if (ev.action == PointerAction::Up || ev.action == PointerAction::Cancel) {
                            st.eyedropping = false;
                            w.release_mouse();
                        }
                        ev.handled = true;
                        return;
                    }

                    // Fill Bucket
                    if (ev.action == PointerAction::Down && ev.button == MouseButton::Left && st.tool == ActiveTool::Fill) {
                        Vec2 dp = to_doc(ev.sample.position);
                        int ix = static_cast<int>(std::floor(dp.x)), iy = static_cast<int>(std::floor(dp.y));
                        if (ix >= 0 && iy >= 0 && ix < cur->doc.width() && iy < cur->doc.height() && cur->doc.activeIndex() >= 0) {
                            cur->doc.ensureHostComposite();
                            cur->doc.recomposite();
                            const int tol = st.fill_tolerance;
                            const float aa = prisma::antialiasBand(st.fill_antialias);
                            prisma::TileGrid<1> cov = std::visit(
                                [ix, iy, tol, aa](const auto& grid) { return prisma::floodFillRegion(grid, ix, iy, tol, aa); },
                                cur->doc.composite().data());
                            cur->doc.applyFill(cur->doc.activeIndex(), cov, pack_rgba8(st.primary_color));
                            cur->mark_active_thumb_dirty();
                        }
                        ev.handled = true;
                        return;
                    }

                    // Magic Fill
                    if (st.tool == ActiveTool::MagicFill) {
                        if (ev.action == PointerAction::Down && ev.button == MouseButton::Left) {
                            Vec2 dp = to_doc(ev.sample.position);
                            cur->doc.beginMagicFill(st.magic_fill_lines_from, st.magic_fill_tolerance, st.magic_fill_gap,
                                                    st.magic_fill_under_lines, st.magic_fill_erase || st.transparent_color_active, pack_rgba8(st.primary_color));
                            cur->doc.dabMagicFill(dp.x, dp.y, dp.x, dp.y, st.magic_fill_radius);
                            st.magic_fill_prev = dp;
                            st.magic_filling = true;
                            w.capture_mouse(kIdCanvas);
                            ev.handled = true;
                        } else if (ev.action == PointerAction::Move && st.magic_filling) {
                            Vec2 dp = to_doc(ev.sample.position);
                            cur->doc.dabMagicFill(dp.x, dp.y, st.magic_fill_prev.x, st.magic_fill_prev.y, st.magic_fill_radius);
                            st.magic_fill_prev = dp;
                            ev.handled = true;
                        } else if ((ev.action == PointerAction::Up || ev.action == PointerAction::Cancel) && st.magic_filling) {
                            cur->doc.endMagicFill();
                            cur->mark_active_thumb_dirty();
                            st.magic_filling = false;
                            w.release_mouse();
                            ev.handled = true;
                        }
                        return;
                    }

                    // Gradient
                    if (st.tool == ActiveTool::Gradient) {
                        if (ev.action == PointerAction::Down && ev.button == MouseButton::Left) {
                            st.grad_start_doc = to_doc(ev.sample.position);
                            st.grad_end_doc = st.grad_start_doc;
                            st.grad_dragging = true;
                            w.capture_mouse(kIdCanvas);
                            ev.handled = true;
                        } else if (ev.action == PointerAction::Move && st.grad_dragging) {
                            Vec2 raw_end = to_doc(ev.sample.position);
                            if (ev.mods.shift) {
                                const float gdx = raw_end.x - st.grad_start_doc.x;
                                const float gdy = raw_end.y - st.grad_start_doc.y;
                                const float glen = std::hypot(gdx, gdy);
                                constexpr float kSnap = 3.1415926535f / 12.0f;
                                const float snapped = std::round(std::atan2(gdy, gdx) / kSnap) * kSnap;
                                raw_end = {st.grad_start_doc.x + std::cos(snapped) * glen,
                                           st.grad_start_doc.y + std::sin(snapped) * glen};
                            }
                            st.grad_end_doc = raw_end;
                            ev.handled = true;
                        } else if ((ev.action == PointerAction::Up || ev.action == PointerAction::Cancel) && st.grad_dragging) {
                            st.grad_dragging = false;
                            w.release_mouse();
                            if (ev.action == PointerAction::Up && cur->doc.activeIndex() >= 0 && !st.grad_stops.empty()) {
                                std::vector<prisma::Document::GradientStop> stops;
                                stops.reserve(st.grad_stops.size());
                                for (const auto& s : st.grad_stops) stops.push_back({s.position, pack_rgba8(s.color)});
                                cur->doc.applyGradient(
                                    cur->doc.activeIndex(), st.grad_start_doc.x, st.grad_start_doc.y,
                                    st.grad_end_doc.x, st.grad_end_doc.y, stops.data(), static_cast<int>(stops.size()),
                                    static_cast<prisma::Document::GradientShape>(st.grad_shape),
                                    static_cast<prisma::Document::GradientRepeat>(st.grad_repeat),
                                    st.grad_blend,
                                    static_cast<prisma::Document::GradientColorSpace>(st.grad_space),
                                    st.grad_opacity, st.grad_reverse, st.grad_dither);
                                cur->mark_active_thumb_dirty();
                            }
                            ev.handled = true;
                        }
                        return;
                    }

                    // Liquify
                    if (st.tool == ActiveTool::Liquify) {
                        if (ev.action == PointerAction::Down && ev.button == MouseButton::Left) {
                            if (!cur->doc.isLiquifyActive()) cur->doc.beginLiquify(st.liquify_multi_layer);
                            Vec2 dp = to_doc(ev.sample.position);
                            float p = std::clamp(ev.sample.pressure > 0.0f ? ev.sample.pressure : 1.0f, 0.1f, 1.0f);
                            cur->doc.dabLiquify(dp.x, dp.y, dp.x, dp.y, st.liquify_radius, st.liquify_strength,
                                                st.liquify_hardness, static_cast<prisma::Document::LiquifyMode>(st.liquify_mode), p);
                            st.liquify_prev_doc = dp;
                            st.liquify_dragging = true;
                            w.capture_mouse(kIdCanvas);
                            ev.handled = true;
                        } else if (ev.action == PointerAction::Move && st.liquify_dragging) {
                            Vec2 dp = to_doc(ev.sample.position);
                            float p = std::clamp(ev.sample.pressure > 0.0f ? ev.sample.pressure : 1.0f, 0.1f, 1.0f);
                            cur->doc.dabLiquify(dp.x, dp.y, st.liquify_prev_doc.x, st.liquify_prev_doc.y,
                                                st.liquify_radius, st.liquify_strength, st.liquify_hardness,
                                                static_cast<prisma::Document::LiquifyMode>(st.liquify_mode), p);
                            st.liquify_prev_doc = dp;
                            ev.handled = true;
                        } else if ((ev.action == PointerAction::Up || ev.action == PointerAction::Cancel) && st.liquify_dragging) {
                            st.liquify_dragging = false;
                            cur->mark_active_thumb_dirty();
                            w.release_mouse();
                            ev.handled = true;
                        }
                        return;
                    }

                    // Selection tools
                    if (st.tool == ActiveTool::MagicWand) {
                        if (ev.action == PointerAction::Down && ev.button == MouseButton::Left) {
                            Vec2 dp = to_doc(ev.sample.position);
                            int ix = static_cast<int>(std::floor(dp.x)), iy = static_cast<int>(std::floor(dp.y));
                            if (ix >= 0 && iy >= 0 && ix < cur->doc.width() && iy < cur->doc.height()) {
                                cur->doc.selectMagicWand(ix, iy, st.wand_tolerance, st.wand_sample_all, effective_sel_op(ev.mods));
                                st.status_message = "Magic Wand selection updated";
                            }
                            ev.handled = true;
                        }
                        return;
                    }
                    if (st.tool == ActiveTool::SelectRect) {
                        if (ev.action == PointerAction::Down && ev.button == MouseButton::Left) {
                            st.sel_start_doc = to_doc(ev.sample.position);
                            st.sel_cur_doc = st.sel_start_doc;
                            st.sel_dragging = true;
                            w.capture_mouse(kIdCanvas);
                            ev.handled = true;
                        } else if (ev.action == PointerAction::Move && st.sel_dragging) {
                            st.sel_cur_doc = to_doc(ev.sample.position);
                            const int x0 = static_cast<int>(std::floor(std::min(st.sel_start_doc.x, st.sel_cur_doc.x)));
                            const int y0 = static_cast<int>(std::floor(std::min(st.sel_start_doc.y, st.sel_cur_doc.y)));
                            const int rw = static_cast<int>(std::ceil(std::fabs(st.sel_cur_doc.x - st.sel_start_doc.x)));
                            const int rh = static_cast<int>(std::ceil(std::fabs(st.sel_cur_doc.y - st.sel_start_doc.y)));
                            cur->doc.setSelectionPreviewRect(x0, y0, rw, rh, effective_sel_op(ev.mods));
                            ev.handled = true;
                        } else if ((ev.action == PointerAction::Up || ev.action == PointerAction::Cancel) && st.sel_dragging) {
                            st.sel_dragging = false;
                            w.release_mouse();
                            cur->doc.clearSelectionPreview();
                            if (ev.action == PointerAction::Up) {
                                const int x0 = static_cast<int>(std::floor(std::min(st.sel_start_doc.x, st.sel_cur_doc.x)));
                                const int y0 = static_cast<int>(std::floor(std::min(st.sel_start_doc.y, st.sel_cur_doc.y)));
                                const int rw = static_cast<int>(std::ceil(std::fabs(st.sel_cur_doc.x - st.sel_start_doc.x)));
                                const int rh = static_cast<int>(std::ceil(std::fabs(st.sel_cur_doc.y - st.sel_start_doc.y)));
                                if (rw < 2 && rh < 2) cur->doc.clearSelection();
                                else cur->doc.selectRect(x0, y0, rw, rh, effective_sel_op(ev.mods));
                            }
                            ev.handled = true;
                        }
                        return;
                    }
                    if (st.tool == ActiveTool::SelectLasso) {
                        if (ev.action == PointerAction::Down && ev.button == MouseButton::Left) {
                            Vec2 dp = to_doc(ev.sample.position);
                            st.lasso_pts = {dp.x, dp.y};
                            st.sel_dragging = true;
                            w.capture_mouse(kIdCanvas);
                            ev.handled = true;
                        } else if (ev.action == PointerAction::Move && st.sel_dragging) {
                            Vec2 dp = to_doc(ev.sample.position);
                            if (st.lasso_pts.size() < 2 ||
                                std::hypot(dp.x - st.lasso_pts[st.lasso_pts.size() - 2],
                                           dp.y - st.lasso_pts[st.lasso_pts.size() - 1]) >= 2.0f) {
                                st.lasso_pts.push_back(dp.x);
                                st.lasso_pts.push_back(dp.y);
                            }
                            ev.handled = true;
                        } else if ((ev.action == PointerAction::Up || ev.action == PointerAction::Cancel) && st.sel_dragging) {
                            st.sel_dragging = false;
                            w.release_mouse();
                            if (ev.action == PointerAction::Up && st.lasso_pts.size() >= 6) {
                                cur->doc.selectLasso(st.lasso_pts.data(), static_cast<int>(st.lasso_pts.size() / 2), effective_sel_op(ev.mods));
                            }
                            st.lasso_pts.clear();
                            ev.handled = true;
                        }
                        return;
                    }

                    // Brush / Eraser stroke with coalesced stylus samples, tilt/twist forwarding, and Shift straight-line
                    const bool is_stylus = (ev.pointer_type == PointerType::Pen || ev.pointer_type == PointerType::Eraser);
                    auto resolve_pressure = [&st, is_stylus](float raw_p) -> float {
                        if (!is_stylus) return 1.0f;
                        const float mapped = st.settings.global_pressure_curve.value(std::clamp(raw_p, 0.0f, 1.0f));
                        return std::clamp(mapped, 0.01f, 1.0f);
                    };
                    st.last_input_stylus = is_stylus;
                    st.last_raw_pressure = is_stylus ? std::clamp(ev.sample.pressure, 0.0f, 1.0f) : 1.0f;
                    st.last_pressure = is_stylus ? resolve_pressure(ev.sample.pressure) : 1.0f;
                    st.last_tilt_x = is_stylus ? ev.sample.tilt_x : 0.0f;
                    st.last_tilt_y = is_stylus ? ev.sample.tilt_y : 0.0f;

                    const bool is_eraser = (st.tool == ActiveTool::Eraser) || st.transparent_color_active || (ev.pointer_type == PointerType::Eraser);
                    if (ev.action == PointerAction::Down && ev.button == MouseButton::Left) {
                        st.sync_painter_settings(*cur);
                        cur->painter.setStylusPose(
                            is_stylus ? ev.sample.tilt_x : 0.0f,
                            is_stylus ? ev.sample.tilt_y : 0.0f,
                            is_stylus ? ev.sample.twist : 0.0f,
                            is_stylus ? ev.sample.tangential_pressure : 0.0f);
                        Vec2 dp = clamp_stroke_doc(to_doc(ev.sample.position));
                        float p = resolve_pressure(ev.sample.pressure);

                        // Shift+Click straight-line stroke from previous stroke endpoint
                        if (ev.mods.shift && cur->has_last_stroke_point) {
                            const Vec2 p0 = cur->last_stroke_doc;
                            const int saved_stab = cur->painter.stabilizer;
                            cur->painter.stabilizer = 0;
                            cur->painter.begin(cur->doc, p0.x, p0.y, 1.0f, pack_rgba8(st.primary_color), is_eraser, 0.0f);
                            cur->painter.beginBatch();
                            cur->painter.move(dp.x, dp.y, 1.0f, 16.0f);
                            cur->painter.flushBatch();
                            cur->painter.end();
                            cur->painter.stabilizer = saved_stab;
                            cur->last_stroke_doc = dp;
                            cur->mark_active_thumb_dirty();
                            ev.handled = true;
                            return;
                        }

                        st.stroke_start_time = std::chrono::steady_clock::now();
                        cur->painter.begin(cur->doc, dp.x, dp.y, p, pack_rgba8(st.primary_color), is_eraser, 0.0f);
                        cur->painter.beginBatch();
                        cur->last_stroke_doc = dp;
                        cur->has_last_stroke_point = true;
                        st.painting = true;
                        if (st.session_mgr.is_active()) {
                            st.active_net_stroke = prisma::net::SessionOp{};
                            st.active_net_stroke.kind = prisma::net::OperationKind::Stroke;
                            auto& sop = st.active_net_stroke.stroke;
                            const int aidx = cur->doc.activeIndex();
                            sop.layer_id = (aidx >= 0 && aidx < cur->doc.count()) ? cur->doc.layers()[aidx].id : 0;
                            sop.color_rgba8 = pack_rgba8(st.primary_color);
                            sop.erase = is_eraser;
                            sop.blend_mode = cur->painter.brush.blend;
                            sop.size_px = cur->painter.brush.size;
                            sop.hardness = cur->painter.brush.hardness;
                            sop.opacity = cur->painter.brush.opacity;
                            sop.flow = cur->painter.brush.flow;
                            sop.spacing = cur->painter.brush.spacing;
                            sop.antialias = cur->painter.brush.antialias;
                            sop.stabilizer = cur->painter.stabilizer;
                            sop.taper = cur->painter.taper;
                            const auto& bp_ref = st.current_preset();
                            sop.pressure_size = bp_ref.pressure_size;
                            sop.pressure_size_min = bp_ref.pressure_size_min;
                            sop.pressure_opacity = bp_ref.pressure_opacity;
                            sop.pressure_opacity_min = bp_ref.pressure_opacity_min;
                            sop.samples.push_back({dp.x, dp.y, p, 0.0f});
                            st.recording_net_stroke = true;
                        }
                        w.capture_mouse(kIdCanvas);
                        ev.handled = true;
                    } else if (ev.action == PointerAction::Move && st.painting) {
                        const float now_ms = std::chrono::duration<float, std::milli>(
                            std::chrono::steady_clock::now() - st.stroke_start_time).count();
                        if (!ev.coalesced.empty()) {
                            const size_t n = ev.coalesced.size();
                            for (size_t i = 0; i < n; ++i) {
                                const auto& s = ev.coalesced[i];
                                if (is_stylus) {
                                    cur->painter.setStylusPose(s.tilt_x, s.tilt_y, s.twist, s.tangential_pressure);
                                }
                                Vec2 dp = clamp_stroke_doc(to_doc(s.position));
                                float p = resolve_pressure(s.pressure);
                                const float sample_t = std::max(0.0f, now_ms - static_cast<float>(n - 1 - i) * 0.5f);
                                cur->painter.move(dp.x, dp.y, p, sample_t);
                                if (st.recording_net_stroke) {
                                    st.active_net_stroke.stroke.samples.push_back({dp.x, dp.y, p, sample_t});
                                }
                                cur->last_stroke_doc = dp;
                            }
                        } else {
                            if (is_stylus) {
                                cur->painter.setStylusPose(ev.sample.tilt_x, ev.sample.tilt_y, ev.sample.twist, ev.sample.tangential_pressure);
                            }
                            Vec2 dp = clamp_stroke_doc(to_doc(ev.sample.position));
                            float p = resolve_pressure(ev.sample.pressure);
                            cur->painter.move(dp.x, dp.y, p, now_ms);
                            if (st.recording_net_stroke) {
                                st.active_net_stroke.stroke.samples.push_back({dp.x, dp.y, p, now_ms});
                            }
                            cur->last_stroke_doc = dp;
                        }
                        if (st.session_mgr.is_active()) {
                            st.session_mgr.send_cursor_update(true, true, cur->last_stroke_doc.x, cur->last_stroke_doc.y,
                                                              cur->painter.brush.size * 0.5f);
                        }
                        ev.handled = true;
                    } else if ((ev.action == PointerAction::Up || ev.action == PointerAction::Cancel) && st.painting) {
                        cur->painter.flushBatch();
                        cur->painter.end();
                        cur->mark_active_thumb_dirty();
                        if (st.recording_net_stroke) {
                            st.session_mgr.submit_local_op(st.active_net_stroke);
                            st.recording_net_stroke = false;
                            st.active_net_stroke.stroke.samples.clear();
                        }
                        st.painting = false;
                        w.release_mouse();
                        ev.handled = true;
                    }
                };

                cb.on_mouse_move = [&st, cur, &w, to_doc](MouseMoveEvent& ev) {
                    if (!w.is_window_focused()) return;
                    st.hover_canvas_pos = ev.position;
                    st.hover_doc_pos = to_doc(ev.position);
                    st.cursor_in_canvas = true;
                    st.shift_held = ev.mods.shift;
                    if (st.session_mgr.is_active() && !st.painting) {
                        st.session_mgr.send_cursor_update(true, false, st.hover_doc_pos.x, st.hover_doc_pos.y,
                                                          st.current_preset().size_px * 0.5f);
                    }
                };

                cb.on_mouse_wheel = [cur, bounds](MouseWheelEvent& ev) {
                    const float old_z = cur->zoom;
                    cur->zoom = std::clamp(cur->zoom * std::pow(1.15f, ev.delta_y), 0.08f, 16.0f);
                    const Vec2 local = ev.position - Vec2{bounds.x, bounds.y};
                    cur->pan.x = local.x - (local.x - cur->pan.x) * (cur->zoom / old_z);
                    cur->pan.y = local.y - (local.y - cur->pan.y) * (cur->zoom / old_z);
                    ev.handled = true;
                };
                cx.hitboxes.insert(std::move(hb));
            },
            [&st, cur, pal](Rect bounds, Scene& sc, PaintContext& pcx) {
                sc.push_clip(bounds);

                auto from_doc = [cur, bounds](Vec2 dp) -> Vec2 {
                    const Vec2 loc = cur->doc_to_screen_local(dp);
                    return {bounds.x + loc.x, bounds.y + loc.y};
                };

                const bool rotated = (std::fabs(cur->view_rotation_deg) >= 1e-3f);
                if (pcx.gpu.backend_kind() == GpuBackendKind::D3D11 && cur->gpu_tex.valid()) {
                    // Single-draw-call GPU viewport: arbitrary rotation/flip, drop shadow,
                    // screen-space checkerboard, bilinear/nearest canvas texture, and 0-byte marching ants!
                    D3D11ViewportDrawParams vp{};
                    vp.doc_tex = cur->gpu_tex;
                    vp.doc_width = cur->doc.width();
                    vp.doc_height = cur->doc.height();
                    vp.pan_x = cur->pan.x;
                    vp.pan_y = cur->pan.y;
                    vp.zoom = cur->zoom;
                    vp.rotation_deg = cur->view_rotation_deg;
                    vp.flipped_h = cur->view_flipped_h;
                    vp.flipped_v = cur->view_flipped_v;
                    vp.dpi_scale = pcx.dpi_scale;
                    vp.ants_phase = cur->ants_phase;
                    vp.has_selection = cur->doc.hasActiveSelection();
                    sc.paint_custom_gpu(bounds, [cur, vp](GpuContext& gpu, Rect b_px, Rect c_px) {
                        cur->d3d11_gpu.draw_viewport(gpu, b_px, c_px, vp);
                    });
                } else if (!rotated) {
                    Rect doc_rect{
                        bounds.x + cur->pan.x, bounds.y + cur->pan.y,
                        cur->doc.width() * cur->zoom, cur->doc.height() * cur->zoom
                    };
                    const bool covers_vp = doc_rect.x <= bounds.x && doc_rect.y <= bounds.y &&
                                           doc_rect.right() >= bounds.right() && doc_rect.bottom() >= bounds.bottom();
                    if (!covers_vp) {
                        sc.paint_shadow({doc_rect, Corners::all(1.0f), {{0, 8}, 24.0f, 0.0f, {0, 0, 0, 0.45f}}});
                    }

                    const float u0 = cur->view_flipped_h ? 1.0f : 0.0f;
                    const float uw = cur->view_flipped_h ? -1.0f : 1.0f;
                    const float v0 = cur->view_flipped_v ? 1.0f : 0.0f;
                    const float vh = cur->view_flipped_v ? -1.0f : 1.0f;
                    const Rect uv_doc{u0, v0, uw, vh};

                    Rect vis_doc = doc_rect.intersect(bounds);
                    if (!vis_doc.empty()) {
                        sc.paint_checkerboard(covers_vp ? vis_doc : doc_rect, 10.0f,
                                              rgb(0xCFCFCF), rgb(0xADADAD),
                                              {}, {-doc_rect.x, -doc_rect.y});
                        if (!covers_vp) {
                            sc.paint_quad({doc_rect, Color::transparent(), Color::transparent(),
                                           GradientDirection::None, rgb(0x000000).mul_alpha(0.28f),
                                           1.0f, {}, true});
                        }
                        if (cur->gpu_tex.valid()) {
                            sc.paint_texture(doc_rect, cur->gpu_tex, uv_doc, cur->zoom > 3.0f, rgb(0xFFFFFF), AlphaMode::Premultiplied);
                        }
                        if (cur->selection_tex.valid()) {
                            sc.paint_texture(doc_rect, cur->selection_tex, uv_doc, true, rgb(0xFFFFFF), AlphaMode::Premultiplied);
                        }
                    }
                } else {
                    // Rotated document page shadow + rasterized rotated viewport slice + anti-aliased page outline
                    const float dw = static_cast<float>(cur->doc.width());
                    const float dh = static_cast<float>(cur->doc.height());
                    const Vec2 q[4] = {
                        from_doc({0.0f, 0.0f}),
                        from_doc({dw,   0.0f}),
                        from_doc({dw,   dh}),
                        from_doc({0.0f, dh})
                    };

                    PathBuilder shadow_pb;
                    shadow_pb.move_to({q[0].x, q[0].y + 7.0f});
                    for (int i = 1; i < 4; ++i) shadow_pb.line_to({q[i].x, q[i].y + 7.0f});
                    shadow_pb.close();
                    sc.fill_path(shadow_pb, Color{0.0f, 0.0f, 0.0f, 0.34f});

                    if (pcx.gpu.backend_kind() == GpuBackendKind::Vulkan && cur->gpu_tex.valid()) {
                        PathBuilder bg_pb;
                        bg_pb.move_to(q[0]);
                        for (int i = 1; i < 4; ++i) bg_pb.line_to(q[i]);
                        bg_pb.close();
                        sc.fill_path(bg_pb, rgb(0xBEBEBE));
                        sc.paint_texture_quad(q, cur->gpu_tex, {0.0f, 0.0f, 1.0f, 1.0f},
                                              cur->zoom > 3.0f, rgb(0xFFFFFF), AlphaMode::Premultiplied);
                        if (cur->selection_tex.valid()) {
                            sc.paint_texture_quad(q, cur->selection_tex, {0.0f, 0.0f, 1.0f, 1.0f},
                                                  true, rgb(0xFFFFFF), AlphaMode::Premultiplied);
                        }
                    } else if (cur->rotated_view_tex.valid() && cur->rot_cache_w > 0 && cur->rot_cache_h > 0) {
                        Rect slice_rect{
                            bounds.x + static_cast<float>(cur->rot_cache_x),
                            bounds.y + static_cast<float>(cur->rot_cache_y),
                            static_cast<float>(cur->rot_cache_w),
                            static_cast<float>(cur->rot_cache_h)
                        };
                        sc.paint_texture(slice_rect, cur->rotated_view_tex, {0.0f, 0.0f, 1.0f, 1.0f},
                                         true, rgb(0xFFFFFF), AlphaMode::Straight);
                    }

                    for (int i = 0; i < 4; ++i) {
                        sc.paint_line(q[i], q[(i + 1) % 4], rgb(0x000000).mul_alpha(0.40f), 1.25f);
                    }
                }

                if (st.sel_dragging && st.tool == ActiveTool::SelectLasso && st.lasso_pts.size() >= 4) {
                    for (size_t i = 0; i + 3 < st.lasso_pts.size(); i += 2) {
                        const Vec2 p0 = from_doc({st.lasso_pts[i], st.lasso_pts[i + 1]});
                        const Vec2 p1 = from_doc({st.lasso_pts[i + 2], st.lasso_pts[i + 3]});
                        sc.paint_line(p0, p1, rgb(0x111211), 2.5f);
                        sc.paint_line(p0, p1, pal.accent, 1.3f);
                    }
                }

                if (st.grad_dragging && st.tool == ActiveTool::Gradient) {
                    const Vec2 p0 = from_doc(st.grad_start_doc), p1 = from_doc(st.grad_end_doc);
                    sc.paint_line(p0, p1, rgb(0x000000).mul_alpha(0.7f), 2.5f);
                    sc.paint_line(p0, p1, pal.accent, 1.4f);
                    sc.paint_quad({{p0.x - 4.0f, p0.y - 4.0f, 8.0f, 8.0f}, pal.bg_panel, pal.bg_panel, GradientDirection::None, pal.accent, 1.5f, Corners::all(4.0f), false});
                    sc.paint_quad({{p1.x - 4.0f, p1.y - 4.0f, 8.0f, 8.0f}, pal.accent, pal.accent, GradientDirection::None, rgb(0x111211), 1.2f, Corners::all(4.0f), false});
                }

                if (cur->doc.isTransformActive()) {
                    Vec2 c[4];
                    for (int i = 0; i < 4; ++i) c[i] = from_doc({st.xf_quad[i * 2], st.xf_quad[i * 2 + 1]});
                    for (int i = 0; i < 4; ++i) {
                        sc.paint_line(c[i], c[(i + 1) % 4], rgb(0x000000).mul_alpha(0.65f), 2.4f);
                        sc.paint_line(c[i], c[(i + 1) % 4], pal.accent, 1.25f);
                    }
                    auto draw_handle = [&](Vec2 p, bool hl) {
                        const float hs = hl ? 9.0f : 7.0f;
                        sc.paint_quad({{p.x - hs * 0.5f, p.y - hs * 0.5f, hs, hs},
                                       hl ? pal.accent : pal.bg_panel, hl ? pal.accent : pal.bg_panel,
                                       GradientDirection::None, pal.accent, 1.4f, Corners::all(1.5f), true});
                    };
                    for (int i = 0; i < 4; ++i) {
                        draw_handle(c[i], st.xf_hover_handle == i);
                        draw_handle({(c[i].x + c[(i + 1) % 4].x) * 0.5f, (c[i].y + c[(i + 1) % 4].y) * 0.5f}, st.xf_hover_handle == (4 + i));
                    }
                    // Lollipop rotation handle (#11) above top-center edge
                    const Vec2 top_mid{(c[0].x + c[1].x) * 0.5f, (c[0].y + c[1].y) * 0.5f};
                    const Vec2 bot_mid{(c[3].x + c[2].x) * 0.5f, (c[3].y + c[2].y) * 0.5f};
                    float nx = top_mid.x - bot_mid.x, ny = top_mid.y - bot_mid.y;
                    const float nlen = std::hypot(nx, ny);
                    if (nlen > 1e-3f) { nx /= nlen; ny /= nlen; } else { nx = 0.0f; ny = -1.0f; }
                    const Vec2 lol{top_mid.x + nx * 24.0f, top_mid.y + ny * 24.0f};
                    sc.paint_line(top_mid, lol, pal.accent, 1.3f);
                    const bool lol_hl = (st.xf_hover_handle == 11);
                    const float lr = lol_hl ? 5.5f : 4.5f;
                    sc.paint_quad({{lol.x - lr, lol.y - lr, lr * 2.0f, lr * 2.0f},
                                   lol_hl ? pal.accent : pal.bg_panel, lol_hl ? pal.accent : pal.bg_panel,
                                   GradientDirection::None, pal.accent, 1.5f, Corners::all(lr), false});

                    const Vec2 piv = from_doc({st.xf_pivot_x, st.xf_pivot_y});
                    sc.paint_quad({{piv.x - 5.0f, piv.y - 5.0f, 10.0f, 10.0f}, Color::transparent(), Color::transparent(), GradientDirection::None, pal.accent, 1.4f, Corners::all(5.0f), false});
                    sc.paint_line({piv.x - 8.0f, piv.y}, {piv.x + 8.0f, piv.y}, pal.accent, 1.1f);
                    sc.paint_line({piv.x, piv.y - 8.0f}, {piv.x, piv.y + 8.0f}, pal.accent, 1.1f);
                }

                // Shift straight-line preview guide from last stroke endpoint to current cursor
                const bool show_shift_line = !st.painting && !cur->doc.isTransformActive() &&
                    st.shift_held && st.cursor_in_canvas && cur->has_last_stroke_point &&
                    (st.tool == ActiveTool::Brush || st.tool == ActiveTool::Eraser);
                if (show_shift_line) {
                    const Vec2 a = from_doc(cur->last_stroke_doc);
                    const Vec2 b = st.hover_canvas_pos;
                    sc.paint_line(a, b, rgb(0x000000).mul_alpha(0.65f), 2.4f);
                    sc.paint_line(a, b, pal.accent, 1.3f);
                    sc.paint_quad({{a.x - 3.5f, a.y - 3.5f, 7.0f, 7.0f}, pal.accent, pal.accent,
                                   GradientDirection::None, rgb(0x111211), 1.0f, Corners::all(3.5f), false});
                }

                // R+Drag interactive View Rotation Compass HUD
                if (st.rotating_view) {
                    const Vec2 vc{bounds.x + bounds.w * 0.5f, bounds.y + bounds.h * 0.5f};
                    constexpr float cr = 34.0f;
                    sc.paint_quad({{vc.x - cr, vc.y - cr, cr * 2.0f, cr * 2.0f},
                                   pal.bg_panel.mul_alpha(0.55f), pal.bg_panel.mul_alpha(0.55f),
                                   GradientDirection::None, pal.border_control, 1.4f, Corners::all(cr), false});
                    // North tick (0 deg reference) + rotated needle
                    sc.paint_line({vc.x, vc.y - cr - 4.0f}, {vc.x, vc.y - cr + 5.0f}, pal.text_muted, 1.4f);
                    const float rad = (cur->view_rotation_deg - 90.0f) * (3.1415926535f / 180.0f);
                    const Vec2 tip{vc.x + std::cos(rad) * (cr - 4.0f), vc.y + std::sin(rad) * (cr - 4.0f)};
                    sc.paint_line(vc, tip, pal.accent, 2.0f);
                    sc.paint_quad({{vc.x - 3.0f, vc.y - 3.0f, 6.0f, 6.0f},
                                   pal.accent, pal.accent, GradientDirection::None,
                                   Color::transparent(), 0.0f, Corners::all(3.0f), false});
                }

                const bool show_ring = !(cur->doc.isTransformActive()) &&
                                       !st.scrub_zooming && !st.rotating_view &&
                                       !st.space_held && !st.panning && !st.r_held &&
                                       !(st.alt_held && !st.ctrl_held) && !st.eyedropping &&
                                       (st.cursor_in_canvas || st.resizing_brush) &&
                                       (st.tool == ActiveTool::Brush || st.tool == ActiveTool::Eraser ||
                                        st.tool == ActiveTool::Liquify || st.tool == ActiveTool::MagicFill);
                if (show_ring) {
                    const Vec2 center = st.resizing_brush ? st.resize_anchor : st.hover_canvas_pos;
                    const float doc_r = (st.tool == ActiveTool::Liquify) ? st.liquify_radius
                                      : (st.tool == ActiveTool::MagicFill) ? st.magic_fill_radius
                                      : (st.current_preset().size_px * 0.5f);
                    const float rad = std::max(2.0f, doc_r * cur->zoom);
                    const Color ring_col = (st.resizing_brush || st.tool == ActiveTool::Liquify)
                                               ? pal.accent : rgb(0xE8EAE8).mul_alpha(0.9f);
                    const float outer_r = rad + 1.0f;
                    sc.paint_quad({{center.x - outer_r, center.y - outer_r, outer_r * 2.0f, outer_r * 2.0f},
                                   Color::transparent(), Color::transparent(), GradientDirection::None,
                                   rgb(0x000000).mul_alpha(0.65f), 1.0f, Corners::all(outer_r), false});
                    sc.paint_quad({{center.x - rad, center.y - rad, rad * 2.0f, rad * 2.0f},
                                   Color::transparent(), Color::transparent(), GradientDirection::None,
                                   ring_col, 1.15f, Corners::all(rad), false});
                    if (st.resizing_brush) {
                        sc.paint_line({center.x - 4.0f, center.y}, {center.x + 4.0f, center.y}, pal.accent, 1.2f);
                        sc.paint_line({center.x, center.y - 4.0f}, {center.x, center.y + 4.0f}, pal.accent, 1.2f);
                    }
                }
                const bool show_eyedropper = !cur->doc.isTransformActive() &&
                                             !st.scrub_zooming && !st.rotating_view &&
                                             !st.space_held && !st.panning && !st.r_held &&
                                             st.cursor_in_canvas &&
                                             ((st.alt_held && !st.ctrl_held) || st.eyedropping ||
                                              st.tool == ActiveTool::Eyedropper);
                if (show_eyedropper) {
                    const Vec2 tip = st.hover_canvas_pos;
                    const Color ink_dark = rgb(0x111211).mul_alpha(0.92f);
                    const Color ink_light = rgb(0xFFFFFF).mul_alpha(0.96f);
                    const Vec2 p1{tip.x + 2.5f, tip.y - 2.5f};
                    const Vec2 p2{tip.x + 11.5f, tip.y - 11.5f};
                    const Vec2 c0{tip.x + 8.5f, tip.y - 14.5f};
                    const Vec2 c1{tip.x + 14.5f, tip.y - 8.5f};
                    const Vec2 b0{tip.x + 11.5f, tip.y - 11.5f};
                    const Vec2 b1{tip.x + 16.0f, tip.y - 16.0f};
                    // Dark outline pass
                    sc.paint_line(tip, p1, ink_dark, 3.6f);
                    sc.paint_line(p1, p2, ink_dark, 6.2f);
                    sc.paint_line(c0, c1, ink_dark, 4.4f);
                    sc.paint_line(b0, b1, ink_dark, 7.6f);
                    // Body and collar pass
                    sc.paint_line(tip, p1, ink_light, 1.8f);
                    sc.paint_line(p1, p2, ink_light, 3.8f);
                    sc.paint_line(c0, c1, ink_light, 2.2f);
                    sc.paint_line(b0, b1, ink_dark, 5.2f);
                    // Sampled/active color preview inside the barrel
                    sc.paint_line({tip.x + 4.2f, tip.y - 4.2f}, {tip.x + 9.2f, tip.y - 9.2f},
                                  st.primary_color, 2.0f);
                    // Precise sampling point anchored at the tip
                    sc.paint_quad({{tip.x - 1.5f, tip.y - 1.5f, 3.0f, 3.0f},
                                   ink_light, ink_light, GradientDirection::None,
                                   ink_dark, 1.0f, Corners::all(1.5f), false});
                }
                // Render live remote peer cursors during active multiplayer sessions
                if (st.session_mgr.is_active()) {
                    const uint32_t self_pid = st.session_mgr.local_peer_id();
                    for (const auto& peer : st.session_mgr.peers()) {
                        if (peer.peer_id == self_pid || !peer.cursor_visible) continue;
                        const Vec2 local_pt = cur->doc_to_screen_local({peer.cursor_doc_x, peer.cursor_doc_y});
                        const Vec2 scr{bounds.x + local_pt.x, bounds.y + local_pt.y};
                        const float r = std::max(4.0f, peer.cursor_radius_px * cur->zoom);
                        const Color pcol = rgb(peer.accent_rgb);
                        sc.paint_quad({{scr.x - r, scr.y - r, r * 2.0f, r * 2.0f},
                                       peer.cursor_painting ? pcol.mul_alpha(0.16f) : Color::transparent(),
                                       peer.cursor_painting ? pcol.mul_alpha(0.16f) : Color::transparent(),
                                       GradientDirection::None, pcol, 1.5f, Corners::all(r), false});
                        sc.paint_quad({{scr.x - 2.5f, scr.y - 2.5f, 5.0f, 5.0f},
                                       pcol, pcol, GradientDirection::None,
                                       Color::transparent(), 0.0f, Corners::all(2.5f), false});
                    }
                }
                sc.pop_clip();
            }
        ).on_pre_pass([cur](GpuContext& gpu) {
            cur->run_vulkan_pre_pass(gpu);
        }).flex_1().size_full().into_any();
    }

    auto col = div().flex().flex_col().flex_1().h_full().bg(pal.bg_canvas).overflow_hidden();
    if (st.canvas_focus.valid()) {
        col.track_focus(st.canvas_focus, false);
    }
    if (!st.tabs.empty()) {
        col.child(std::move(tab_bar));
    }
    col.child(std::move(viewport_el));
    return std::move(col).into_any();
}

} // namespace prisma::desktop::panels
