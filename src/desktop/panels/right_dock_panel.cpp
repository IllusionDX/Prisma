#include "panels/studio_panels.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace prisma::desktop::panels {

using namespace prismaui;
using namespace prisma::desktop::widgets;

namespace {

bool parse_color_hex(const std::string& raw, Color& out_col) {
    std::string hex;
    for (char c : raw) {
        if (std::isxdigit(static_cast<unsigned char>(c))) hex.push_back(c);
    }
    if (hex.size() == 3) {
        std::string full;
        for (char c : hex) { full.push_back(c); full.push_back(c); }
        hex = full;
    }
    if (hex.size() != 6) return false;
    char* end = nullptr;
    unsigned long val = std::strtoul(hex.c_str(), &end, 16);
    if (!end || *end != '\0') return false;
    out_col = {
        static_cast<float>((val >> 16) & 0xFFu) / 255.0f,
        static_cast<float>((val >> 8) & 0xFFu) / 255.0f,
        static_cast<float>(val & 0xFFu) / 255.0f,
        1.0f
    };
    return true;
}

int resolve_layer_drop_zone(float local_y, bool is_folder) {
    if (is_folder) {
        if (local_y < 8.5f) return 1;  // Above folder
        if (local_y > 25.5f) return 2; // Below folder subtree
        return 3;                      // Into folder
    }
    return (local_y < 17.0f) ? 1 : 2;
}

void execute_layer_drop(prisma::Document& doc, int from, int target_idx, int zone) {
    if (from < 0 || from >= doc.count() || target_idx < 0 || target_idx >= doc.count()) return;
    if (from == target_idx) return;

    const auto& target = doc.layers()[static_cast<size_t>(target_idx)];
    const uint64_t moved_id = doc.layers()[static_cast<size_t>(from)].id;

    int raw_target = target_idx;
    uint64_t new_parent_id = target.parentId;

    if (zone == 3 && target.isFolder()) {
        if (target.id == moved_id || doc.isDescendantOf(target_idx, moved_id)) return;
        new_parent_id = target.id;
        raw_target = target_idx; // Immediately below folder header (top child inside folder)
        if (!target.expanded) doc.setLayerExpanded(target_idx, true);
    } else if (zone == 1) {
        // Visually above target row -> higher stack index (after target)
        raw_target = target_idx + 1;
        new_parent_id = target.parentId;
    } else {
        // Visually below target row -> if expanded folder, top child; else below target's subtree
        if (target.isFolder() && target.expanded) {
            if (target.id == moved_id || doc.isDescendantOf(target_idx, moved_id)) return;
            new_parent_id = target.id;
            raw_target = target_idx;
        } else {
            raw_target = doc.subtreeStart(target_idx);
            new_parent_id = target.parentId;
        }
    }

    if (new_parent_id != 0) {
        const int p_idx = doc.findLayerById(new_parent_id);
        if (p_idx >= 0 && (new_parent_id == moved_id || doc.isDescendantOf(p_idx, moved_id))) return;
    }

    const int start = doc.subtreeStart(from);
    const int sub_count = from - start + 1;
    if (raw_target > start && raw_target <= from) return;
    const int insert_idx = (raw_target > from) ? (raw_target - sub_count) : raw_target;
    doc.moveLayerTo(from, insert_idx, new_parent_id);
}

} // namespace

ElementPtr build_navigator_panel(StudioAppState&, DocumentTab* cur,
                                 const StudioPalette& pal, Window& win) {
    auto nav_btn = [&](const char* id, const char* lbl, bool active, std::function<void(Window&)> fn) {
        return div().id(id).px(5.5f).h(20).rounded(2.0f)
            .flex().flex_row().items_center().justify_center()
            .bg(active ? pal.bg_selected : pal.bg_control)
            .border(1.0f, active ? pal.accent_muted : Color::transparent())
            .hover_bg(active ? pal.bg_selected : pal.bg_hover).cursor_pointer()
            .child(text(lbl).size(10.0f).tabular_nums().color(active ? pal.accent : pal.text_muted))
            .on_click([fn = std::move(fn)](ClickEvent&, Window& w) { fn(w); });
    };

    auto nav = div().flex().flex_col().flex_1().size_full().bg(pal.bg_panel).overflow_hidden();
    nav.child(
        div().flex().flex_col().flex_1().w_full()
            .child(navigator_preview({
                .id = "studio-navigator",
                .doc_tex = cur ? cur->gpu_tex : TextureHandle{},
                .doc_width = cur ? cur->doc.width() : 0,
                .doc_height = cur ? cur->doc.height() : 0,
                .pan = cur ? cur->pan : Vec2{},
                .zoom = cur ? cur->zoom : 1.0f,
                .rotation_deg = cur ? cur->view_rotation_deg : 0.0f,
                .flipped_h = cur ? cur->view_flipped_h : false,
                .flipped_v = cur ? cur->view_flipped_v : false,
                .viewport_size = cur ? cur->last_viewport_size : Size{800.0f, 600.0f},
                .on_center_doc = [cur, &win](Vec2 doc_pt) {
                    if (!cur) return;
                    cur->set_pan_for_doc_at_local(doc_pt,
                        {cur->last_viewport_size.width * 0.5f, cur->last_viewport_size.height * 0.5f});
                    win.notify();
                }
            }, pal))
    );
    nav.child(
        div().flex().flex_row().w_full().h(26).px(5.0f).gap(3.0f).items_center()
            .bg(pal.bg_chrome).border_t(1.0f, pal.border_hairline)
            .child(nav_btn("nav-zout", "-", false, [](Window& w) { w.dispatch_action("view::zoom_out"); }))
            .child(
                div().flex_1().child(scrub_bar({
                    .id = "scrub-nav-zoom", .label = "", .suffix = "%",
                    .value = cur ? (cur->zoom * 100.0f) : 100.0f,
                    .min_value = 8.0f, .max_value = 1600.0f, .step = 5.0f, .decimals = 0, .height = 20.0f,
                    .on_change = [cur, &win](float pct) {
                        if (!cur) return;
                        float old_z = cur->zoom;
                        cur->zoom = std::clamp(pct * 0.01f, 0.08f, 16.0f);
                        Vec2 center{cur->last_viewport_size.width * 0.5f, cur->last_viewport_size.height * 0.5f};
                        cur->pan.x = center.x - (center.x - cur->pan.x) * (cur->zoom / old_z);
                        cur->pan.y = center.y - (center.y - cur->pan.y) * (cur->zoom / old_z);
                        win.notify();
                    }
                }, pal))
            )
            .child(nav_btn("nav-zin",  "+",    false, [](Window& w) { w.dispatch_action("view::zoom_in"); }))
            .child(nav_btn("nav-fit",  "Fit",  false, [](Window& w) { w.dispatch_action("view::fit"); }))
            .child(nav_btn("nav-100",  "100%", false, [](Window& w) { w.dispatch_action("view::actual_size"); }))
    );
    nav.child(
        div().flex().flex_row().w_full().h(26).px(5.0f).gap(3.0f).items_center()
            .bg(pal.bg_chrome).border_t(1.0f, pal.border_hairline)
            .child(nav_btn("nav-rl", "-15", false, [](Window& w) { w.dispatch_action("view::rotate_left"); }))
            .child(
                div().flex_1().child(scrub_bar({
                    .id = "scrub-nav-rot", .label = "", .suffix = " deg",
                    .value = cur ? cur->view_rotation_deg : 0.0f,
                    .min_value = -180.0f, .max_value = 180.0f, .step = 1.0f, .decimals = 1, .height = 20.0f,
                    .on_change = [cur, &win](float deg) {
                        if (!cur) return;
                        cur->rotate_view_around_center(deg);
                        win.notify();
                    }
                }, pal))
            )
            .child(nav_btn("nav-rr",  "+15", false, [](Window& w) { w.dispatch_action("view::rotate_right"); }))
            .child(nav_btn("nav-r0",  "0",   cur && std::fabs(cur->view_rotation_deg) > 0.05f,
                           [](Window& w) { w.dispatch_action("view::reset_rotation"); }))
            .child(nav_btn("nav-fh",  "FH",  cur && cur->view_flipped_h,
                           [](Window& w) { w.dispatch_action("view::flip_h"); }))
            .child(nav_btn("nav-fv",  "FV",  cur && cur->view_flipped_v,
                           [](Window& w) { w.dispatch_action("view::flip_v"); }))
            .child(nav_btn("nav-rst", "Rst", false,
                           [](Window& w) { w.dispatch_action("view::reset_display"); }))
    );
    return std::move(nav).into_any();
}

ElementPtr build_color_panel(StudioAppState& st, DocumentTab*,
                             const StudioPalette& pal, Window& win) {
    auto nav_btn = [&](const char* id, const char* lbl, bool active, std::function<void(Window&)> fn) {
        return div().id(id).px(5.5f).h(20).rounded(2.0f)
            .flex().flex_row().items_center().justify_center()
            .bg(active ? pal.bg_selected : pal.bg_control)
            .border(1.0f, active ? pal.accent_muted : Color::transparent())
            .hover_bg(active ? pal.bg_selected : pal.bg_hover).cursor_pointer()
            .child(text(lbl).size(10.0f).tabular_nums().color(active ? pal.accent : pal.text_muted))
            .on_click([fn = std::move(fn)](ClickEvent&, Window& w) { fn(w); });
    };

    // Color Wheel + Editable #RRGGBB Hex + Transparent Toggle + HSV/RGB Sliders
    char hex_buf[16];
    auto u8 = [](float f) { return static_cast<unsigned>(std::clamp(static_cast<int>(std::lround(f * 255.0f)), 0, 255)); };
    std::snprintf(hex_buf, sizeof(hex_buf), "#%02X%02X%02X",
                  u8(st.primary_color.r), u8(st.primary_color.g), u8(st.primary_color.b));

    auto col_hdr = div().flex().flex_row().w_full().h(24).px(7.0f).items_center().justify_end()
        .bg(pal.bg_panel).border_b(1.0f, pal.border_hairline).flex_shrink(0.0f)
        .child(
            div().flex().flex_row().items_center().gap(3.0f)
                .child(nav_btn("col-m-0", "Wheel", st.color_sliders_mode == 0, [&st](Window& w) { st.color_sliders_mode = 0; w.notify(); }))
                .child(nav_btn("col-m-1", "HSV",   st.color_sliders_mode == 1, [&st](Window& w) { st.color_sliders_mode = 1; w.notify(); }))
                .child(nav_btn("col-m-2", "RGB",   st.color_sliders_mode == 2, [&st](Window& w) { st.color_sliders_mode = 2; w.notify(); }))
        );

    auto color_sec = div().id("dock-color-scroll").flex().flex_col().flex_1().size_full().bg(pal.bg_panel)
        .overflow_y_scroll().scroll_y(st.dock_ui.color_scroll_y)
        .on_layout([&st](Rect b, float content_h) {
            st.dock_ui.color_max_scroll = std::max(0.0f, content_h - b.h);
            st.dock_ui.color_scroll_y = std::clamp(st.dock_ui.color_scroll_y, 0.0f, st.dock_ui.color_max_scroll);
        })
        .on_mouse_wheel([&st](MouseWheelEvent& ev) {
            st.dock_ui.color_scroll_y = std::clamp(st.dock_ui.color_scroll_y - ev.delta_y * 32.0f,
                                                   0.0f, st.dock_ui.color_max_scroll);
            ev.handled = true;
        })
        .child(std::move(col_hdr));

    auto top_col_bar = div().flex().flex_row().w_full().px(7.0f).pt(6.0f).pb(2.0f)
        .items_center().justify_between().gap(5.0f)
        .child(
            div().flex().flex_row().items_center().gap(3.0f)
                .child(
                    div().id("col-pri-sw").size(20).rounded(2.0f).bg(st.primary_color)
                        .border(st.transparent_color_active ? 1.0f : 1.5f,
                                st.transparent_color_active ? pal.border_control : pal.accent)
                        .cursor_pointer()
                        .on_click([&st](ClickEvent&, Window& w) {
                            if (st.transparent_color_active) { st.transparent_color_active = false; w.notify(); }
                            else w.dispatch_action("color::swap");
                        })
                )
                .child(
                    div().id("col-sec-sw").size(16).rounded(2.0f).bg(st.secondary_color)
                        .border_1(pal.border_hairline).cursor_pointer()
                        .on_click([](ClickEvent&, Window& w) { w.dispatch_action("color::swap"); })
                )
                .child(
                    div().id("col-transp-sw").w(18).h(16).rounded(2.0f).cursor_pointer()
                        .checkerboard(3.5f, rgb(0xCFCFCF), rgb(0x8E8E8E))
                        .border(st.transparent_color_active ? 1.5f : 1.0f,
                                st.transparent_color_active ? pal.accent : pal.border_hairline)
                        .on_click([](ClickEvent&, Window& w) { w.dispatch_action("color::toggle_transparent"); })
                )
                .child(nav_btn("col-rst-bw", "D", false, [](Window& w) { w.dispatch_action("color::reset"); }))
        )
        .child(
            div().w(76.0f).child(text_input_box({
                .id = "color-hex-input",
                .value = hex_buf,
                .placeholder = "#RRGGBB",
                .height = 20.0f,
                .font_size = 10.8f,
                .select_all_on_focus = true,
                .on_commit = [&st, &win](const std::string& raw) {
                    Color parsed{};
                    if (parse_color_hex(raw, parsed)) {
                        st.transparent_color_active = false;
                        st.set_primary_color(parsed);
                    }
                    win.notify();
                }
            }, pal, win))
        );
    color_sec.child(std::move(top_col_bar));

    static constexpr uint32_t kSwatches[] = {
        0x111113, 0x5E5E68, 0xA8A8B2, 0xFFFFFF,
        0xD94B4B, 0xE08A3C, 0xD9B93B, 0x4E9E6F,
        0x3D8FA6, 0x5B73B8, 0x9C68B8, 0xC95B8B
    };
    auto mini_sw = div().grid_cols(12).w_full().px(7.0f).py(3.0f).gap(2.0f);
    for (uint32_t hex : kSwatches) {
        Color col = rgb(hex);
        mini_sw.child(
            div().w_full().h(14).rounded(2.0f).bg(col).border_1(pal.border_hairline)
                .hover_border(pal.text).cursor_pointer()
                .on_mouse_down([&st, col](MouseDownEvent&) {
                    st.transparent_color_active = false;
                    st.set_primary_color(col);
                })
        );
    }
    color_sec.child(std::move(mini_sw));

    color_sec.child(
        div().w_full().px(7.0f).pb(5.0f)
            .child(color_wheel(
                "main-color-wheel", st.hue_deg, st.sat, st.val, 166.0f, st.wheel_cache, pal,
                [&st, &win](float nh, float ns, float nv) {
                    st.transparent_color_active = false;
                    st.hue_deg = nh; st.sat = ns; st.val = nv;
                    st.set_primary_from_hsv();
                    win.notify();
                }))
    );

    if (st.color_sliders_mode == 1) {
        color_sec.child(
            div().flex().flex_col().w_full().px(7.0f).pb(6.0f).gap(3.0f)
                .child(scrub_bar({
                    .id = "col-sl-h", .label = "H", .suffix = " deg",
                    .value = st.hue_deg, .min_value = 0.0f, .max_value = 360.0f, .step = 1.0f, .decimals = 0, .height = 19.0f,
                    .on_change = [&st, &win](float v) { st.hue_deg = v; st.set_primary_from_hsv(); win.notify(); }
                }, pal))
                .child(scrub_bar({
                    .id = "col-sl-s", .label = "S", .suffix = "%",
                    .value = st.sat * 100.0f, .min_value = 0.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 19.0f,
                    .on_change = [&st, &win](float v) { st.sat = v * 0.01f; st.set_primary_from_hsv(); win.notify(); }
                }, pal))
                .child(scrub_bar({
                    .id = "col-sl-v", .label = "V", .suffix = "%",
                    .value = st.val * 100.0f, .min_value = 0.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 19.0f,
                    .on_change = [&st, &win](float v) { st.val = v * 0.01f; st.set_primary_from_hsv(); win.notify(); }
                }, pal))
        );
    } else if (st.color_sliders_mode == 2) {
        color_sec.child(
            div().flex().flex_col().w_full().px(7.0f).pb(6.0f).gap(3.0f)
                .child(scrub_bar({
                    .id = "col-sl-r", .label = "R", .suffix = "",
                    .value = st.primary_color.r * 255.0f, .min_value = 0.0f, .max_value = 255.0f, .step = 1.0f, .decimals = 0, .height = 19.0f,
                    .on_change = [&st, &win](float v) { Color c = st.primary_color; c.r = v / 255.0f; st.set_primary_color(c); win.notify(); }
                }, pal))
                .child(scrub_bar({
                    .id = "col-sl-g", .label = "G", .suffix = "",
                    .value = st.primary_color.g * 255.0f, .min_value = 0.0f, .max_value = 255.0f, .step = 1.0f, .decimals = 0, .height = 19.0f,
                    .on_change = [&st, &win](float v) { Color c = st.primary_color; c.g = v / 255.0f; st.set_primary_color(c); win.notify(); }
                }, pal))
                .child(scrub_bar({
                    .id = "col-sl-b", .label = "B", .suffix = "",
                    .value = st.primary_color.b * 255.0f, .min_value = 0.0f, .max_value = 255.0f, .step = 1.0f, .decimals = 0, .height = 19.0f,
                    .on_change = [&st, &win](float v) { Color c = st.primary_color; c.b = v / 255.0f; st.set_primary_color(c); win.notify(); }
                }, pal))
        );
    }

    return std::move(color_sec).into_any();
}

ElementPtr build_layers_panel(StudioAppState& st, DocumentTab* cur,
                              const StudioPalette& pal, Window& win) {
    // Layers Tree (3-zone folder DnD, inline double-click rename, Shift+Click mask, right-click menu)
    auto layer_sec = div().flex().flex_col().flex_1().size_full().bg(pal.bg_panel).overflow_hidden();
    const int act_idx = cur ? cur->doc.activeIndex() : -1;
    const prisma::Layer* act_layer = (cur && act_idx >= 0 && act_idx < cur->doc.count())
                                         ? &cur->doc.layers()[act_idx] : nullptr;

    auto ctrl = div().flex().flex_col().w_full().p(6.0f).gap(5.0f).border_b(1.0f, pal.border_hairline);
    std::string_view chev_svg = st.icons.get("chevron-down");
    auto blend_btn = div().id("layer-blend-btn").flex().flex_row().flex_1().h(23)
        .px(7.0f).items_center().justify_between().rounded(2.0f)
        .bg(pal.bg_recessed).border_1(st.blend_dropdown_open ? pal.accent_muted : pal.border_hairline)
        .hover_bg(pal.bg_control).cursor_pointer()
        .child(text(act_layer ? blend_mode_label(act_layer->blend) : "Normal").size(11.5f).color(pal.text))
        .on_mouse_down([&st](MouseDownEvent& ev) {
            ev.handled = true;
            st.open_menu = -1;
            st.layer_ctx_index = -1;
            st.blend_btn_pos = ev.position;
            st.blend_dropdown_open = !st.blend_dropdown_open;
        });
    if (!chev_svg.empty()) blend_btn.child(svg_string("ico-blend-chev", chev_svg).size(11).tint(pal.text_muted));

    ctrl.child(
        div().flex().flex_row().w_full().items_center().gap(5.0f)
            .child(std::move(blend_btn))
            .child(
                div().w(84).child(scrub_bar({
                    .id = "scrub-layer-opacity", .label = "", .suffix = "%",
                    .value = act_layer ? (act_layer->opacity * 100.0f) : 100.0f,
                    .min_value = 0.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0,
                    .height = 23.0f, .show_checkerboard = true,
                    .on_change = [cur, &win](float pct) {
                        if (cur && cur->doc.activeIndex() >= 0) {
                            cur->doc.setLayerOpacity(cur->doc.activeIndex(), pct * 0.01f, true);
                            win.notify();
                        }
                    },
                    .on_edit_end = [cur]() { if (cur) cur->doc.endEdit(); }
                }, pal))
            )
    );

    auto small_btn = [&](const char* id, const char* ico, const char* fallback,
                         bool active, bool enabled, std::function<void(Window&)> fn) {
        std::string_view m = ico ? st.icons.get(ico) : std::string_view{};
        auto b = div().id(id).size(23).rounded(2.0f)
            .flex().flex_row().items_center().justify_center()
            .bg(active ? pal.bg_selected : Color::transparent())
            .border(1.0f, active ? pal.accent_muted : Color::transparent());
        if (enabled) {
            b.cursor_pointer().hover_bg(active ? pal.bg_selected : pal.bg_hover)
                .on_click([fn = std::move(fn)](ClickEvent&, Window& w) { fn(w); });
        }
        Color fg = active ? pal.accent : (enabled ? pal.text_muted : pal.text_dim.mul_alpha(0.45f));
        if (!m.empty()) b.child(svg_string(std::string("lico-") + ico, m).size(13).tint(fg));
        else b.child(text(fallback).size(11.0f).color(fg));
        return b;
    };

    const bool can_merge = cur && act_idx >= 0 && cur->doc.canMergeDown(act_idx);
    const bool can_clip  = cur && act_idx >= 0 && cur->doc.canClipLayer(act_idx);
    const bool is_clip   = act_layer && act_layer->clipped;
    const bool is_ref    = cur && act_idx >= 0 && cur->doc.layerReference(act_idx);
    const bool is_lock   = cur && act_idx >= 0 && cur->doc.layerLocked(act_idx);
    const bool is_alock  = cur && act_idx >= 0 && cur->doc.layerAlphaLock(act_idx);
    const bool has_mask  = cur && act_idx >= 0 && cur->doc.layerHasMask(act_idx);

    ctrl.child(
        div().flex().flex_row().w_full().items_center().justify_between()
            .child(
                div().flex().flex_row().items_center().gap(1.0f)
                    .child(small_btn("l-add", "plus",   "+", false, cur != nullptr, [](Window& w) { w.dispatch_action("layer::add"); }))
                    .child(small_btn("l-fld", "folder", "F", false, cur != nullptr, [](Window& w) { w.dispatch_action("layer::add_folder"); }))
                    .child(small_btn("l-adj", "adjust", "J", false, cur != nullptr, [](Window& w) { w.dispatch_action("layer::add_correction"); }))
                    .child(small_btn("l-dup", "copy",   "D", false, act_layer != nullptr, [](Window& w) { w.dispatch_action("layer::duplicate"); }))
                    .child(small_btn("l-mrg", "chevron-down", "v", false, can_merge, [](Window& w) { w.dispatch_action("layer::merge_down"); }))
                    .child(small_btn("l-msk", nullptr, "M", has_mask, act_layer != nullptr,
                                     [cur, act_idx, has_mask](Window& w) {
                                         if (!cur || act_idx < 0) return;
                                         if (!has_mask) cur->doc.createLayerMask(act_idx, false);
                                         else cur->doc.deleteLayerMask(act_idx);
                                         w.notify();
                                     }))
                    .child(div().w(1).h(14).mx(2.0f).bg(pal.border_hairline))
                    .child(small_btn("l-clp", nullptr, "C", is_clip, can_clip, [cur, act_idx, is_clip](Window& w) {
                        if (cur && act_idx >= 0) { cur->doc.setLayerClipped(act_idx, !is_clip); w.notify(); }
                    }))
                    .child(small_btn("l-ref", nullptr, "R", is_ref, act_layer != nullptr, [cur, act_idx, is_ref](Window& w) {
                        if (cur && act_idx >= 0) { cur->doc.setLayerReference(act_idx, !is_ref); w.notify(); }
                    }))
                    .child(small_btn("l-lck", nullptr, "L", is_lock, act_layer != nullptr, [cur, act_idx, is_lock](Window& w) {
                        if (cur && act_idx >= 0) { cur->doc.setLayerLocked(act_idx, !is_lock); w.notify(); }
                    }))
                    .child(small_btn("l-alock", "layers-intersect", "A", is_alock, act_layer != nullptr, [cur, act_idx, is_alock](Window& w) {
                        if (cur && act_idx >= 0) { cur->doc.setLayerAlphaLock(act_idx, !is_alock); w.notify(); }
                    }))
            )
            .child(small_btn("l-del", "trash", "X", false, cur && cur->doc.count() > 1,
                             [](Window& w) { w.dispatch_action("layer::delete"); }))
    );
    layer_sec.child(std::move(ctrl));

    auto list = div().id("layer-list").flex().flex_col().flex_1().w_full()
        .overflow_y_scroll().scroll_y(st.layer_scroll_y)
        .on_layout([&st](Rect b, float content_h) {
            st.layer_max_scroll = std::max(0.0f, content_h - b.h);
            st.layer_scroll_y = std::clamp(st.layer_scroll_y, 0.0f, st.layer_max_scroll);
        })
        .on_mouse_wheel([&st](MouseWheelEvent& ev) {
            st.layer_scroll_y = std::clamp(st.layer_scroll_y - ev.delta_y * 34.0f, 0.0f, st.layer_max_scroll);
            ev.handled = true;
        });

    if (cur) {
        auto is_hidden = [&](int idx) -> bool {
            uint64_t pid = cur->doc.layers()[idx].parentId;
            while (pid != 0) {
                int p = cur->doc.findLayerById(pid);
                if (p < 0) break;
                if (!cur->doc.layers()[p].expanded) return true;
                pid = cur->doc.layers()[p].parentId;
            }
            return false;
        };

        for (int i = cur->doc.count() - 1; i >= 0; --i) {
            if (is_hidden(i)) continue;
            const auto& layer = cur->doc.layers()[i];
            const bool sel = (i == cur->doc.activeIndex());
            const bool vis = layer.visible;
            const bool alock = cur->doc.layerAlphaLock(i);
            const bool llock = cur->doc.layerLocked(i);
            const bool lref  = cur->doc.layerReference(i);
            const bool lmask = cur->doc.layerHasMask(i);
            const bool ed_mask = cur->doc.layerEditingMask(i);
            const int depth = cur->doc.layerDepth(i);
            const bool is_folder = layer.isFolder();
            const bool dnd_here = (st.layer_dnd_target_idx == i);
            const int dnd_zone = dnd_here ? st.layer_dnd_zone : 0;

            std::string_view eye_svg = st.icons.get(vis ? "eye" : "eye-off");

            Color row_bg = (dnd_zone == 3) ? pal.accent_fill : (sel ? pal.bg_selected : Color::transparent());
            auto row = div().id("layer-row-" + std::to_string(layer.id)).group("layer-row")
                .flex().flex_row().items_center().justify_between()
                .w_full().h(34).pr(8.0f).gap(4.0f).cursor_pointer()
                .bg(row_bg)
                .hover_bg(sel ? pal.bg_selected : pal.bg_hover);

            if (dnd_zone == 1) {
                row.border_t(2.0f, pal.accent).border_b(1.0f, pal.border_hairline.mul_alpha(0.65f));
            } else if (dnd_zone == 2) {
                row.border_b(2.0f, pal.accent);
            } else if (dnd_zone == 3) {
                row.border_1(pal.accent);
            } else {
                row.border_b(1.0f, pal.border_hairline.mul_alpha(0.65f));
            }

            row.on_mouse_down([&st, cur, i, &win](MouseDownEvent& ev) {
                    if (ev.button == MouseButton::Right) {
                        ev.handled = true;
                        cur->doc.setActiveIndex(i);
                        st.open_menu = -1;
                        st.blend_dropdown_open = false;
                        st.layer_ctx_index = i;
                        st.layer_ctx_pos = ev.position;
                        win.notify();
                    }
                })
                .on_click([&st, cur, i, lid = layer.id, lname = layer.name](ClickEvent& ev, Window& w) {
                    cur->doc.setActiveIndex(i);
                    if (ev.click_count >= 2) {
                        st.renaming_layer_id = lid;
                        st.renaming_layer_buf = lname;
                    }
                    w.notify();
                })
                .on_drag([i, name = layer.name, acc = pal.accent](const DragStartEvent&, Window&) -> std::optional<DragPayload> {
                    return DragPayload::make<int>("prisma::layer", i, name, acc);
                })
                .on_drag_over([&st, i, is_folder](DragOverEvent& ev, Window& w) {
                    if (!ev.payload.is("prisma::layer")) return;
                    ev.accepted = true;
                    const int z = resolve_layer_drop_zone(ev.local_position.y, is_folder);
                    if (st.layer_dnd_target_idx != i || st.layer_dnd_zone != z) {
                        st.layer_dnd_target_idx = i;
                        st.layer_dnd_zone = z;
                        w.notify();
                    }
                })
                .on_drop([&st, cur, i, is_folder](DropEvent& ev, Window& w) {
                    st.layer_dnd_target_idx = -1;
                    st.layer_dnd_zone = 0;
                    if (const int* from = ev.payload.as<int>()) {
                        const int z = resolve_layer_drop_zone(ev.local_position.y, is_folder);
                        execute_layer_drop(cur->doc, *from, i, z);
                        ev.accept();
                        w.notify();
                    }
                });

            auto left_grp = div().flex().flex_row().items_center().h_full().gap(4.0f);
            Color bar_col = layer.clipped ? rgb(0xC96A6A) : ((sel || lref) ? pal.accent : Color::transparent());
            left_grp.child(div().w(2.5f).h_full().bg(bar_col));

            auto eye_btn = div().id("eye-" + std::to_string(layer.id))
                .size(22).flex().flex_row().items_center().justify_center()
                .on_mouse_down([cur, i, vis, &win](MouseDownEvent& ev) {
                    ev.handled = true;
                    cur->doc.setLayerVisible(i, !vis);
                    win.notify();
                });
            if (!eye_svg.empty()) {
                eye_btn.child(svg_string(vis ? "ico-eye" : "ico-eye-off", eye_svg)
                                  .size(13).tint(vis ? pal.text_muted : pal.text_dim.mul_alpha(0.4f)));
            }
            left_grp.child(std::move(eye_btn));

            if (depth > 0) left_grp.child(div().w(static_cast<float>(depth) * 12.0f).h(1));

            if (is_folder) {
                std::string_view fchev = st.icons.get(layer.expanded ? "chevron-down" : "chevron-right");
                auto chev_btn = div().id("fchev-" + std::to_string(layer.id))
                    .size(16).flex().flex_row().items_center().justify_center()
                    .on_mouse_down([cur, i, exp = layer.expanded](MouseDownEvent& ev) {
                        ev.handled = true; cur->doc.setLayerExpanded(i, !exp);
                    });
                if (!fchev.empty()) chev_btn.child(svg_string(layer.expanded ? "ico-cd" : "ico-cr", fchev).size(11).tint(pal.text_muted));
                left_grp.child(std::move(chev_btn));
            } else if (layer.kind == prisma::LayerKind::Correction) {
                std::string_view adj_svg = st.icons.get("adjust");
                auto adj_btn = div().id("ladj-" + std::to_string(layer.id))
                    .w(30).h(22).rounded(2.0f).bg(pal.bg_recessed)
                    .border_1(sel ? pal.accent : pal.border_control)
                    .flex().flex_row().items_center().justify_center().cursor_pointer()
                    .on_mouse_down([&st, cur, i](MouseDownEvent& ev) {
                        ev.handled = true;
                        cur->doc.setActiveIndex(i);
                        st.dialogs.corr_creating_new = false;
                        st.dialogs.corr_layer_index = i;
                        st.dialogs.corr_params = cur->doc.layerCorrectionParams(i);
                        st.dialogs.corr_orig_params = st.dialogs.corr_params;
                        st.dialogs.active = StudioModalKind::CorrectionLayer;
                    });
                if (!adj_svg.empty()) adj_btn.child(svg_string("ico-ladj", adj_svg).size(13).tint(pal.accent));
                left_grp.child(std::move(adj_btn));
            } else {
                left_grp.child(
                    div().id("lthumb-" + std::to_string(layer.id))
                        .on_mouse_down([&st, cur, i, lmask, &win](MouseDownEvent& ev) {
                            if (ev.button == MouseButton::Right) {
                                ev.handled = true;
                                cur->doc.setActiveIndex(i);
                                st.layer_ctx_index = i;
                                st.layer_ctx_pos = ev.position;
                                win.notify();
                                return;
                            }
                            ev.handled = true;
                            cur->doc.setActiveIndex(i);
                            if (lmask) cur->doc.setLayerEditingMask(i, false);
                        })
                        .child(layer_thumbnail(cur->layer_thumb(layer.id), 30.0f, 22.0f, sel && !ed_mask, false, pal))
                );
            }

            if (lmask) {
                left_grp.child(
                    div().id("mask-pill-" + std::to_string(layer.id))
                        .on_mouse_down([&st, cur, i, ed_mask, m_en = layer.maskEnabled, &win](MouseDownEvent& ev) {
                            ev.handled = true;
                            cur->doc.setActiveIndex(i);
                            if (ev.button == MouseButton::Right) {
                                st.open_menu = -1;
                                st.blend_dropdown_open = false;
                                st.layer_ctx_index = i;
                                st.layer_ctx_pos = ev.position;
                                win.notify();
                                return;
                            }
                            if (ev.mods.shift) {
                                cur->doc.setLayerMaskEnabled(i, !m_en);
                            } else {
                                cur->doc.setLayerEditingMask(i, !ed_mask);
                            }
                            win.notify();
                        })
                        .child(layer_thumbnail(cur->layer_mask_thumb(layer.id), 24.0f, 22.0f, sel && ed_mask, !layer.maskEnabled, pal))
                );
            }

            if (st.renaming_layer_id == layer.id) {
                left_grp.child(
                    div().w(118.0f).child(text_input_box({
                        .id = "rename-layer-" + std::to_string(layer.id),
                        .value = st.renaming_layer_buf,
                        .placeholder = "Layer name",
                        .height = 21.0f,
                        .font_size = 11.5f,
                        .auto_focus_once = true,
                        .select_all_on_focus = true,
                        .on_change = [&st](const std::string& v) { st.renaming_layer_buf = v; },
                        .on_commit = [&st, cur, i, &win](const std::string& v) {
                            if (st.renaming_layer_id != 0 && i >= 0 && i < cur->doc.count()) {
                                if (!v.empty()) cur->doc.renameLayer(i, v);
                                st.renaming_layer_id = 0;
                                win.notify();
                            }
                        },
                        .on_cancel = [&st, &win]() {
                            st.renaming_layer_id = 0;
                            win.notify();
                        }
                    }, pal, win))
                );
            } else {
                left_grp.child(text(layer.name).size_rem(0.75f).color(sel ? pal.text : pal.text_muted)
                       .group_hover_color("layer-row", pal.text));
            }
            row.child(std::move(left_grp));

            std::string meta;
            if (layer.blend != prisma::BlendMode::Normal) { meta += blend_mode_label(layer.blend); meta += " "; }
            meta += std::to_string(static_cast<int>(std::lround(layer.opacity * 100.0f))) + "%";
            if (alock) meta = "A " + meta;
            if (llock) meta = "L " + meta;
            row.child(text(meta).size(10.5f).tabular_nums().color(sel ? pal.accent : pal.text_dim));
            list.child(std::move(row));
        }
    }
    layer_sec.child(std::move(list));
    return std::move(layer_sec).into_any();
}

ElementPtr build_right_dock_panel(StudioAppState& st, DocumentTab* cur,
                                  const StudioPalette& pal, Window& win) {
    return div().flex().flex_col().w(st.right_width).h_full().bg(pal.bg_panel).overflow_hidden()
        .child(build_navigator_panel(st, cur, pal, win))
        .child(build_color_panel(st, cur, pal, win))
        .child(build_layers_panel(st, cur, pal, win))
        .into_any();
}

ElementPtr build_blend_mode_dropdown(StudioAppState& st, DocumentTab* cur,
                                     const StudioPalette& pal, Window& win) {
    if (!st.blend_dropdown_open || !cur || cur->doc.activeIndex() < 0) return nullptr;
    const int act_idx = cur->doc.activeIndex();
    const prisma::BlendMode cur_mode = cur->doc.layers()[act_idx].blend;
    auto dismiss = [&st, &win]() { st.blend_dropdown_open = false; win.notify(); };

    const float popup_x = std::clamp(st.blend_btn_pos.x - 16.0f, 8.0f,
                                     std::max(8.0f, win.viewport_size().width - 184.0f));
    const float popup_y = std::clamp(st.blend_btn_pos.y + 14.0f, 36.0f,
                                     std::max(36.0f, win.viewport_size().height - 348.0f));
    auto list = div().id("blend-mode-list").flex().flex_col().w(176).max_h(340)
        .p(4.0f).gap(1.0f).rounded(3.0f).bg(pal.bg_panel).border_1(pal.border_control).shadow_lg()
        .overflow_y_scroll().scroll_y(st.blend_scroll_y)
        .absolute().left(popup_x).top(popup_y).clamp_to_parent(true)
        .on_mouse_down([](MouseDownEvent& ev) { ev.handled = true; })
        .on_layout([&st](Rect b, float content_h) {
            st.blend_max_scroll = std::max(0.0f, content_h - b.h);
            st.blend_scroll_y = std::clamp(st.blend_scroll_y, 0.0f, st.blend_max_scroll);
        })
        .on_mouse_wheel([&st](MouseWheelEvent& ev) {
            st.blend_scroll_y = std::clamp(st.blend_scroll_y - ev.delta_y * 28.0f, 0.0f, st.blend_max_scroll);
            ev.handled = true;
        });

    for (const auto& entry : studio_blend_modes()) {
        if (entry.separator_before) list.child(div().w_full().h(1).my(2.0f).bg(pal.border_hairline));
        const bool sel = (entry.mode == cur_mode);
        list.child(
            div().id(std::string("bm-") + entry.label)
                .flex().flex_row().items_center().justify_between()
                .w_full().h(24).px(8.0f).rounded(2.0f).cursor_pointer()
                .bg(sel ? pal.bg_selected : Color::transparent())
                .hover_bg(pal.bg_selected)
                .child(text(entry.label).size(12.0f).color(sel ? pal.accent : pal.text))
                .on_click([&st, cur, act_idx, mode = entry.mode](ClickEvent&, Window& w) {
                    cur->doc.setLayerBlend(act_idx, mode);
                    st.blend_dropdown_open = false;
                    w.notify();
                })
        );
    }

    return deferred(
        div().inset_0().on_dismiss(dismiss)
            .on_mouse_down([dismiss](MouseDownEvent& ev) { ev.handled = true; dismiss(); })
            .child(std::move(list))
    ).into_any();
}

ElementPtr build_layer_context_menu(StudioAppState& st, DocumentTab* cur,
                                    const StudioPalette& pal, Window& win) {
    if (st.layer_ctx_index < 0 || !cur || st.layer_ctx_index >= cur->doc.count()) return nullptr;
    const int idx = st.layer_ctx_index;
    const auto& layer = cur->doc.layers()[static_cast<size_t>(idx)];
    const bool has_mask = cur->doc.layerHasMask(idx);
    const bool mask_on  = has_mask && cur->doc.layerMaskEnabled(idx);
    const bool ed_mask  = has_mask && cur->doc.layerEditingMask(idx);

    auto dismiss = [&st, &win]() { st.layer_ctx_index = -1; win.notify(); };
    auto row_item = [&](const char* id, const char* label, std::function<void(Window&)> fn) {
        return div().id(id).role(Role::MenuItem).tab_stop(true)
            .flex().flex_row().items_center().w_full().h(24).px(10.0f).rounded(2.0f).cursor_pointer()
            .hover_bg(pal.bg_selected)
            .child(text(label).size(11.6f).color(pal.text))
            .on_click([&st, fn = std::move(fn)](ClickEvent&, Window& w) {
                st.layer_ctx_index = -1;
                fn(w);
                w.notify();
            });
    };
    auto sep = [&]() { return div().w_full().h(1).my(2.0f).bg(pal.border_hairline); };

    auto menu = div().id("layer-ctx-menu").role(Role::Menu).flex().flex_col().w(208)
        .p(4.0f).gap(1.0f).rounded(3.0f).bg(pal.bg_panel).border_1(pal.border_control).shadow_lg()
        .absolute().left(st.layer_ctx_pos.x).top(st.layer_ctx_pos.y).clamp_to_parent(true)
        .on_mouse_down([](MouseDownEvent& ev) { ev.handled = true; });

    menu.child(row_item("lcm-ren", "Rename Layer...", [&st, lid = layer.id, lname = layer.name](Window&) {
            st.renaming_layer_id = lid;
            st.renaming_layer_buf = lname;
        }))
        .child(row_item("lcm-dup", "Duplicate Layer", [cur, idx](Window&) { cur->doc.duplicateLayer(idx); }));

    if (cur->doc.canMergeDown(idx)) {
        menu.child(row_item("lcm-mrg", "Merge Down", [cur, idx](Window&) {
            cur->doc.mergeDown(idx);
            cur->mark_all_thumbs_dirty();
        }));
    }

    menu.child(sep());
    if (cur->doc.canClipLayer(idx)) {
        menu.child(row_item("lcm-clp", layer.clipped ? "[x] Clip to Layer Below" : "[ ] Clip to Layer Below",
            [cur, idx, c = layer.clipped](Window&) { cur->doc.setLayerClipped(idx, !c); }));
    }
    menu.child(row_item("lcm-ref", cur->doc.layerReference(idx) ? "[x] Reference Layer" : "[ ] Reference Layer",
            [cur, idx](Window&) { cur->doc.setLayerReference(idx, !cur->doc.layerReference(idx)); }))
        .child(row_item("lcm-lck", cur->doc.layerLocked(idx) ? "[x] Lock Layer" : "[ ] Lock Layer",
            [cur, idx](Window&) { cur->doc.setLayerLocked(idx, !cur->doc.layerLocked(idx)); }))
        .child(row_item("lcm-alk", cur->doc.layerAlphaLock(idx) ? "[x] Lock Transparent Pixels" : "[ ] Lock Transparent Pixels",
            [cur, idx](Window&) { cur->doc.setLayerAlphaLock(idx, !cur->doc.layerAlphaLock(idx)); }));

    menu.child(sep());
    if (!has_mask) {
        menu.child(row_item("lcm-madd", "Create Layer Mask", [cur, idx](Window&) {
            cur->doc.createLayerMask(idx, false);
            cur->mark_active_thumb_dirty();
        }));
    } else {
        menu.child(row_item("lcm-medt", ed_mask ? "Edit Layer Pixels" : "Edit Layer Mask",
                [cur, idx, ed_mask](Window&) { cur->doc.setLayerEditingMask(idx, !ed_mask); }))
            .child(row_item("lcm-menb", mask_on ? "[x] Enable Layer Mask" : "[ ] Enable Layer Mask",
                [cur, idx, mask_on](Window&) { cur->doc.setLayerMaskEnabled(idx, !mask_on); cur->mark_active_thumb_dirty(); }))
            .child(row_item("lcm-minv", "Invert Layer Mask",
                [cur, idx](Window&) { cur->doc.invertLayerMask(idx); cur->mark_active_thumb_dirty(); }))
            .child(row_item("lcm-mapl", "Apply Layer Mask",
                [cur, idx](Window&) { cur->doc.applyLayerMask(idx); cur->mark_active_thumb_dirty(); }))
            .child(row_item("lcm-mdel", "Delete Layer Mask",
                [cur, idx](Window&) { cur->doc.deleteLayerMask(idx); cur->mark_active_thumb_dirty(); }));
    }

    if (cur->doc.count() > 1) {
        menu.child(sep())
            .child(row_item("lcm-del", "Delete Layer", [cur, idx](Window&) { cur->doc.removeLayer(idx); }));
    }

    return deferred(
        div().inset_0().on_dismiss(dismiss)
            .on_mouse_down([dismiss](MouseDownEvent& ev) { ev.handled = true; dismiss(); })
            .child(std::move(menu))
    ).into_any();
}

} // namespace prisma::desktop::panels
