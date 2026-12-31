#include "panels/studio_panels.h"

#include <algorithm>
#include <cmath>

namespace prisma::desktop::panels {

using namespace prismaui;
using namespace prisma::desktop::widgets;

ElementPtr build_tool_strip(StudioAppState& st, DocumentTab* cur,
                            const StudioPalette& pal, Window&) {
    auto tool_btn = [&](ActiveTool t, const char* id, const char* icon_name, const char* label) {
        const bool sel = (st.tool == t) && !(cur && cur->doc.isTransformActive());
        std::string_view markup = st.icons.get(icon_name);
        auto b = div().id(id).role(Role::Button).aria_label(label).tab_stop(true)
            .size(30).rounded(2.0f).flex().flex_row().items_center().justify_center()
            .cursor_pointer()
            .bg(sel ? pal.bg_selected : Color::transparent())
            .border(1.0f, sel ? pal.accent_muted : Color::transparent())
            .hover_bg(sel ? pal.bg_selected : pal.bg_hover)
            .on_click([&st, t](ClickEvent&, Window& w) {
                if (t == ActiveTool::Eraser) {
                    w.dispatch_action("tool::eraser");
                    return;
                }
                if (auto* tab = st.current_tab()) st.finish_active_sessions(tab, true);
                st.tool = t;
                w.notify();
            });
        if (!markup.empty()) {
            b.child(svg_string(std::string("ico-") + icon_name, markup).size(16)
                        .tint(sel ? pal.accent : pal.text_muted));
        } else {
            b.child(text(label).size(10).color(sel ? pal.accent : pal.text_muted));
        }
        return b;
    };

    const bool xf_on = cur && cur->doc.isTransformActive();
    std::string_view xf_svg = st.icons.get("transform");
    auto xf_btn = div().id("t-transform").role(Role::Button).aria_label("Free Transform (Ctrl+T)")
        .size(30).rounded(2.0f).flex().flex_row().items_center().justify_center()
        .cursor_pointer()
        .bg(xf_on ? pal.bg_selected : Color::transparent())
        .border(1.0f, xf_on ? pal.accent_muted : Color::transparent())
        .hover_bg(xf_on ? pal.bg_selected : pal.bg_hover)
        .on_click([](ClickEvent&, Window& w) { w.dispatch_action("edit::transform"); });
    if (!xf_svg.empty()) xf_btn.child(svg_string("ico-transform", xf_svg).size(16).tint(xf_on ? pal.accent : pal.text_muted));
    else xf_btn.child(text("T").size(11).color(xf_on ? pal.accent : pal.text_muted));

    return div().flex().flex_col().w(38).h_full().py(6.0f).gap(3.0f).items_center()
        .bg(pal.bg_chrome).border_r(1.0f, pal.border_hairline)
        .child(tool_btn(ActiveTool::Brush,       "t-brush",   "brush",        "Brush (B)"))
        .child(tool_btn(ActiveTool::Eraser,      "t-eraser",  "eraser",       "Eraser (E)"))
        .child(tool_btn(ActiveTool::Fill,        "t-fill",    "paint-bucket", "Fill Bucket (G)"))
        .child(tool_btn(ActiveTool::MagicFill,   "t-mfill",   "magic-fill",   "Magic Fill (W)"))
        .child(tool_btn(ActiveTool::Gradient,    "t-grad",    "gradient",     "Gradient (Shift+G)"))
        .child(tool_btn(ActiveTool::Liquify,     "t-liquify", "liquify",      "Liquify (J)"))
        .child(div().w(20).h(1).my(2.0f).bg(pal.border_hairline))
        .child(tool_btn(ActiveTool::SelectRect,  "t-srect",   "select-rect",  "Rect Select (M)"))
        .child(tool_btn(ActiveTool::SelectLasso, "t-slasso",  "select-lasso", "Lasso Select (L)"))
        .child(tool_btn(ActiveTool::MagicWand,   "t-wand",    "magic-wand",   "Magic Wand (Shift+W)"))
        .child(std::move(xf_btn))
        .child(div().w(20).h(1).my(2.0f).bg(pal.border_hairline))
        .child(tool_btn(ActiveTool::Eyedropper,  "t-drop",    "pipette",      "Eyedropper (I)"))
        .child(tool_btn(ActiveTool::Hand,        "t-hand",    "maximize",     "Pan (H)"))
        .child(div().flex_1())
        .child(
            div().id("color-swap-btn").size(22).rounded(2.0f).cursor_pointer()
                .bg(st.primary_color).border_1(!st.transparent_color_active ? pal.accent : pal.border_control)
                .on_click([&st](ClickEvent&, Window& w) {
                    if (st.transparent_color_active) { st.transparent_color_active = false; w.notify(); }
                    else w.dispatch_action("color::swap");
                })
        )
        .child(
            div().id("color-sec-strip").size(16).rounded(2.0f).cursor_pointer()
                .bg(st.secondary_color).border_1(pal.border_hairline)
                .on_click([](ClickEvent&, Window& w) { w.dispatch_action("color::swap"); })
        )
        .child(
            div().id("color-transp-strip").w(22).h(14).rounded(2.0f).cursor_pointer()
                .checkerboard(3.5f, rgb(0xCFCFCF), rgb(0x8E8E8E))
                .border(st.transparent_color_active ? 1.5f : 1.0f,
                        st.transparent_color_active ? pal.accent : pal.border_hairline)
                .on_click([](ClickEvent&, Window& w) { w.dispatch_action("color::toggle_transparent"); })
        )
        .into_any();
}

ElementPtr build_subtools_panel(StudioAppState& st, DocumentTab*,
                                const StudioPalette& pal, Window& win) {
    // Rasterize any missing brush row previews across all CPU cores in parallel (eliminates frame-1 stall).
    st.brush_previews.prewarm_row_thumbs_parallel(st.brush_lib.presets, st.dark_theme);

    // Sub Tool toolbar: Favorites filter, +Folder, and +Import (.sut/.abr)
    auto sub_hdr = div().flex().flex_row().w_full().h(25).px(7.0f).items_center().justify_end()
        .bg(pal.bg_panel).border_b(1.0f, pal.border_hairline).flex_shrink(0.0f)
        .child(
            div().flex().flex_row().items_center().gap(3.0f)
                .child(
                    div().id("btn-subtool-favs").px(5.0f).h(19).rounded(2.0f)
                        .flex().flex_row().items_center().justify_center().cursor_pointer()
                        .bg(st.subtool_favorites_only ? pal.bg_selected : pal.bg_control)
                        .border_1(st.subtool_favorites_only ? pal.accent_muted : pal.border_hairline)
                        .hover_bg(st.subtool_favorites_only ? pal.bg_selected : pal.bg_hover)
                        .child(text("* Fav").size(9.5f).color(st.subtool_favorites_only ? pal.accent : pal.text_muted))
                        .on_click([&st](ClickEvent&, Window& w) {
                            st.subtool_favorites_only = !st.subtool_favorites_only;
                            w.notify();
                        })
                )
                .child(
                    div().id("btn-new-brush-folder").px(5.0f).h(19).rounded(2.0f)
                        .flex().flex_row().items_center().justify_center().cursor_pointer()
                        .bg(pal.bg_control).border_1(pal.border_hairline).hover_bg(pal.bg_hover)
                        .child(text("+Grp").size(9.5f).color(pal.text_muted))
                        .on_click([&st](ClickEvent&, Window& w) {
                            BrushFolder bf{};
                            bf.id = st.brush_lib.make_unique_folder_id("folder");
                            bf.name = "Custom Group";
                            bf.expanded = true;
                            st.brush_lib.folders.push_back(bf);
                            st.renaming_folder_id = bf.id;
                            st.renaming_folder_buf = bf.name;
                            st.save_brushes();
                            w.notify();
                        })
                )
                .child(
                    div().id("btn-import-brush").px(5.0f).h(19).rounded(2.0f)
                        .flex().flex_row().items_center().justify_center().cursor_pointer()
                        .bg(pal.bg_control).border_1(pal.border_hairline).hover_bg(pal.bg_hover)
                        .child(text("+Import").size(9.5f).color(pal.text_muted))
                        .on_click([](ClickEvent&, Window& w) { w.dispatch_action("brush::import"); })
                )
        );

    auto append_preset_row = [&](Div& container, int i) {
        const bool sel = (i == st.active_preset);
        auto& p = st.brush_lib.presets[static_cast<size_t>(i)];

        auto star_btn = div().id("preset-fav-" + std::to_string(i))
            .size(16).rounded(2.0f).flex().flex_row().items_center().justify_center()
            .cursor_pointer().hover_bg(pal.bg_control)
            .child(text("*").size(12.0f).color(p.favorite ? pal.accent : pal.text_dim))
            .on_mouse_down([&st, &win, i](MouseDownEvent& ev) {
                ev.handled = true;
                auto& pr = st.brush_lib.presets[static_cast<size_t>(i)];
                pr.favorite = !pr.favorite;
                st.save_brushes();
                win.notify();
            });

        std::string_view row_wrench = st.icons.get("wrench");
        auto quick_edit = div().id("preset-edit-" + std::to_string(i))
            .size(17).rounded(2.0f).flex().flex_row().items_center().justify_center()
            .opacity(sel ? 0.85f : 0.0f).group_hover_opacity("preset-row", 1.0f)
            .hover_bg(pal.bg_control)
            .on_mouse_down([&st, &win, i](MouseDownEvent& ev) {
                ev.handled = true;
                st.select_preset(i);
                st.dialogs.active = StudioModalKind::SubToolDetail;
                win.notify();
            });
        if (!row_wrench.empty()) {
            quick_edit.child(svg_string("ico-pw-" + std::to_string(i), row_wrench).size(10.5f).tint(pal.text_muted));
        } else {
            quick_edit.child(text("...").size(10.0f).color(pal.text_muted));
        }

        auto left_cluster = div().flex().flex_row().items_center().gap(4.0f).flex_1().overflow_hidden()
            .child(std::move(star_btn));

        if (st.renaming_preset_id == p.id) {
            left_cluster.child(
                div().flex_1().on_mouse_down([](MouseDownEvent& ev) { ev.handled = true; })
                    .child(text_input_box({
                        .id = "rename-preset-" + p.id,
                        .value = st.renaming_preset_buf,
                        .placeholder = "Sub Tool Name",
                        .height = 20.0f,
                        .font_size = 11.0f,
                        .auto_focus_once = true,
                        .select_all_on_focus = true,
                        .on_change = [&st](const std::string& v) { st.renaming_preset_buf = v; },
                        .on_commit = [&st, &win, i](const std::string& v) {
                            if (!v.empty()) {
                                st.brush_lib.presets[static_cast<size_t>(i)].name = v;
                                st.save_brushes();
                            }
                            st.renaming_preset_id.clear();
                            if (st.canvas_focus.valid()) win.set_focus(st.canvas_focus.id);
                            win.notify();
                        },
                        .on_cancel = [&st, &win]() {
                            st.renaming_preset_id.clear();
                            if (st.canvas_focus.valid()) win.set_focus(st.canvas_focus.id);
                            win.notify();
                        }
                    }, pal, win))
            );
        } else {
            left_cluster.child(
                text(p.name).size_rem(0.73f).color(sel ? pal.text : pal.text_muted)
                    .group_hover_color("preset-row", pal.text)
            );
        }

        auto right_cluster = div().flex().flex_row().items_center().gap(3.0f);
        if (st.capturing_preset_shortcut_id == p.id) {
            right_cluster.child(
                div().px(4.0f).h(15).rounded(2.0f).bg(pal.bg_selected).border_1(pal.accent)
                    .flex().flex_row().items_center()
                    .child(text("Key...").size(9.0f).color(pal.accent))
            );
        } else if (!p.shortcut_key.empty()) {
            right_cluster.child(
                div().px(3.5f).h(15).rounded(2.0f).bg(pal.bg_recessed).border_1(pal.border_hairline)
                    .flex().flex_row().items_center()
                    .child(text(format_shortcut_display(p.shortcut_key)).size(9.0f).color(pal.text_dim))
            );
        }
        right_cluster.child(std::move(quick_edit));

        const TextureHandle thumb_tex = st.brush_previews.ensure_row_thumb_tex(win.gpu(), p, st.dark_theme);
        if (thumb_tex.valid()) {
            right_cluster.child(
                img_texture(thumb_tex, thumb_tex.width, thumb_tex.height)
                    .size(56.0f, 16.0f).fit_fill().rounded(2.0f)
            );
        }

        container.child(
            div().id("preset-" + std::to_string(i)).group("preset-row")
                .flex().flex_row().items_center().justify_between()
                .w_full().h_rem(1.68f).px(5.0f).gap(4.0f).rounded(2.0f).cursor_pointer()
                .bg(sel ? pal.bg_selected : Color::transparent())
                .border(1.0f, sel ? pal.accent_muted : Color::transparent())
                .hover_bg(sel ? pal.bg_selected : pal.bg_hover)
                .child(std::move(left_cluster))
                .child(std::move(right_cluster))
                .on_mouse_down([&st, &win, i](MouseDownEvent& ev) {
                    if (ev.button == MouseButton::Right) {
                        ev.handled = true;
                        st.subtool_ctx_preset = i;
                        st.subtool_ctx_folder = -1;
                        st.subtool_ctx_pos = ev.position;
                        win.notify();
                    }
                })
                .on_click([&st, i](ClickEvent& ev, Window& w) {
                    st.select_preset(i);
                    if (ev.click_count >= 2) {
                        st.renaming_preset_id = st.brush_lib.presets[static_cast<size_t>(i)].id;
                        st.renaming_preset_buf = st.brush_lib.presets[static_cast<size_t>(i)].name;
                    }
                    w.notify();
                })
        );
    };

    auto sub_list = div().flex().flex_col().w_full().py(4.0f).px(5.0f).gap(2.0f);
    std::vector<uint8_t> rendered_preset(st.brush_lib.presets.size(), 0u);

    for (int fi = 0; fi < static_cast<int>(st.brush_lib.folders.size()); ++fi) {
        auto& folder = st.brush_lib.folders[static_cast<size_t>(fi)];
        std::vector<int> indices;
        for (int pi = 0; pi < static_cast<int>(st.brush_lib.presets.size()); ++pi) {
            const auto& pr = st.brush_lib.presets[static_cast<size_t>(pi)];
            if (pr.folder_id == folder.id) {
                rendered_preset[static_cast<size_t>(pi)] = 1u;
                if (!st.subtool_favorites_only || pr.favorite) {
                    indices.push_back(pi);
                }
            }
        }
        if (indices.empty() && st.subtool_favorites_only) {
            continue;
        }

        const bool open = folder.expanded || st.subtool_favorites_only;
        std::string_view chev = st.icons.get(open ? "chevron-down" : "chevron-right");
        auto f_left = div().flex().flex_row().items_center().gap(4.0f).flex_1().overflow_hidden();
        if (!chev.empty()) {
            f_left.child(svg_string("ico-fchev-" + folder.id, chev).size(11.0f).tint(pal.text_dim));
        } else {
            f_left.child(text(open ? "v" : ">").size(10.0f).color(pal.text_dim));
        }

        if (st.renaming_folder_id == folder.id) {
            f_left.child(
                div().flex_1().on_mouse_down([](MouseDownEvent& ev) { ev.handled = true; })
                    .child(text_input_box({
                        .id = "rename-folder-" + folder.id,
                        .value = st.renaming_folder_buf,
                        .placeholder = "Folder Name",
                        .height = 19.0f,
                        .font_size = 10.5f,
                        .auto_focus_once = true,
                        .select_all_on_focus = true,
                        .on_change = [&st](const std::string& v) { st.renaming_folder_buf = v; },
                        .on_commit = [&st, &win, fi](const std::string& v) {
                            if (!v.empty()) {
                                st.brush_lib.folders[static_cast<size_t>(fi)].name = v;
                                st.save_brushes();
                            }
                            st.renaming_folder_id.clear();
                            if (st.canvas_focus.valid()) win.set_focus(st.canvas_focus.id);
                            win.notify();
                        },
                        .on_cancel = [&st, &win]() {
                            st.renaming_folder_id.clear();
                            if (st.canvas_focus.valid()) win.set_focus(st.canvas_focus.id);
                            win.notify();
                        }
                    }, pal, win))
            );
        } else {
            f_left.child(text(folder.name).size(11.0f).color(pal.text_muted));
        }

        auto f_right = div().flex().flex_row().items_center().gap(4.0f);
        if (st.capturing_folder_shortcut_id == folder.id) {
            f_right.child(text("Key...").size(9.5f).color(pal.accent));
        } else if (!folder.shortcut_key.empty()) {
            f_right.child(
                div().px(3.5f).h(14).rounded(2.0f).bg(pal.bg_recessed).border_1(pal.border_hairline)
                    .flex().flex_row().items_center()
                    .child(text(format_shortcut_display(folder.shortcut_key)).size(9.0f).color(pal.text_dim))
            );
        }
        f_right.child(text(std::to_string(indices.size())).size(9.5f).tabular_nums().color(pal.text_dim));

        sub_list.child(
            div().id("bfolder-" + folder.id)
                .flex().flex_row().w_full().h(22).px(5.0f).mt(fi > 0 ? 2.0f : 0.0f)
                .items_center().justify_between().rounded(2.0f).cursor_pointer()
                .bg(pal.bg_control).hover_bg(pal.bg_hover)
                .child(std::move(f_left))
                .child(std::move(f_right))
                .on_mouse_down([&st, &win, fi](MouseDownEvent& ev) {
                    if (ev.button == MouseButton::Right) {
                        ev.handled = true;
                        st.subtool_ctx_folder = fi;
                        st.subtool_ctx_preset = -1;
                        st.subtool_ctx_pos = ev.position;
                        win.notify();
                    }
                })
                .on_click([&st, fi](ClickEvent& ev, Window& w) {
                    auto& fl = st.brush_lib.folders[static_cast<size_t>(fi)];
                    if (ev.click_count >= 2) {
                        st.renaming_folder_id = fl.id;
                        st.renaming_folder_buf = fl.name;
                    } else {
                        fl.expanded = !fl.expanded;
                        st.save_brushes();
                    }
                    w.notify();
                })
        );

        if (open) {
            auto folder_col = div().flex().flex_col().w_full().pl(5.0f).gap(1.5f);
            for (int pi : indices) append_preset_row(folder_col, pi);
            sub_list.child(std::move(folder_col));
        }
    }

    // Fallback for any preset whose folder_id does not match a registered folder
    for (int pi = 0; pi < static_cast<int>(st.brush_lib.presets.size()); ++pi) {
        if (!rendered_preset[static_cast<size_t>(pi)]) {
            const auto& pr = st.brush_lib.presets[static_cast<size_t>(pi)];
            if (!st.subtool_favorites_only || pr.favorite) {
                append_preset_row(sub_list, pi);
            }
        }
    }

    auto scroll_wrap = div().id("dock-subtools-scroll").flex().flex_col().flex_1().w_full()
        .overflow_y_scroll().scroll_y(st.dock_ui.subtools_scroll_y)
        .on_layout([&st](Rect b, float content_h) {
            st.dock_ui.subtools_max_scroll = std::max(0.0f, content_h - b.h);
            st.dock_ui.subtools_scroll_y = std::clamp(st.dock_ui.subtools_scroll_y, 0.0f, st.dock_ui.subtools_max_scroll);
        })
        .on_mouse_wheel([&st](MouseWheelEvent& ev) {
            st.dock_ui.subtools_scroll_y = std::clamp(st.dock_ui.subtools_scroll_y - ev.delta_y * 34.0f,
                                                      0.0f, st.dock_ui.subtools_max_scroll);
            ev.handled = true;
        })
        .child(std::move(sub_list));

    return div().flex().flex_col().flex_1().size_full().bg(pal.bg_panel).overflow_hidden()
        .child(std::move(sub_hdr))
        .child(std::move(scroll_wrap))
        .into_any();
}

ElementPtr build_tool_property_panel(StudioAppState& st, DocumentTab* cur,
                                     const StudioPalette& pal, Window& win) {
    auto prop_chip = [&](const char* id, const char* label, bool active, std::function<void(Window&)> fn) {
        return build_chip_button(id, label, active, pal, std::move(fn));
    };

    auto sec = div().flex().flex_col().w_full().p(7.0f).gap(5.0f);

    if (cur && cur->doc.isTransformActive()) {
        sec.child(
            div().grid_cols(4).w_full().gap(3.0f)
                .child(prop_chip("xfm-0", "Free",      st.xf_mode == 0, [&](Window& w) { st.xf_mode = 0; w.notify(); }))
                .child(prop_chip("xfm-1", "Scale/Rot", st.xf_mode == 1, [&](Window& w) { st.xf_mode = 1; w.notify(); }))
                .child(prop_chip("xfm-2", "Skew",      st.xf_mode == 2, [&](Window& w) { st.xf_mode = 2; w.notify(); }))
                .child(prop_chip("xfm-3", "Persp",     st.xf_mode == 3, [&](Window& w) { st.xf_mode = 3; w.notify(); }))
        );
        sec.child(text("Top handle rotates (+Shift 15 deg), Alt scales from pivot, Ctrl+edge skews.").size(10.5f).color(pal.text_dim));
        sec.child(
            div().flex().flex_row().w_full().gap(4.0f)
                .child(prop_chip("xf-nn", "Nearest",  st.xf_interp == 0, [&](Window& w) { st.xf_interp = 0; cur->doc.updateTransform(st.xf_quad, 0, st.xf_pivot_x, st.xf_pivot_y, -1); w.notify(); }))
                .child(prop_chip("xf-bl", "Bilinear", st.xf_interp == 1, [&](Window& w) { st.xf_interp = 1; cur->doc.updateTransform(st.xf_quad, 1, st.xf_pivot_x, st.xf_pivot_y, -1); w.notify(); }))
                .child(prop_chip("xf-bc", "Bicubic",  st.xf_interp == 2, [&](Window& w) { st.xf_interp = 2; cur->doc.updateTransform(st.xf_quad, 2, st.xf_pivot_x, st.xf_pivot_y, -1); w.notify(); }))
        );
        sec.child(
            div().flex().flex_row().w_full().gap(4.0f).pt(2.0f)
                .child(prop_chip("xf-reset", "Reset", false, [&, cur](Window& w) {
                    std::memcpy(st.xf_quad, st.xf_init_quad, sizeof(st.xf_quad));
                    st.xf_pivot_x = (st.xf_quad[0] + st.xf_quad[2]) * 0.5f;
                    st.xf_pivot_y = (st.xf_quad[1] + st.xf_quad[5]) * 0.5f;
                    cur->doc.updateTransform(st.xf_quad, st.xf_interp, st.xf_pivot_x, st.xf_pivot_y, -1);
                    w.notify();
                }))
                .child(prop_chip("xf-apply",  "Apply (Enter)", true,  [](Window& w) { w.dispatch_action("session::commit"); }))
                .child(prop_chip("xf-cancel", "Cancel (Esc)",  false, [](Window& w) { w.dispatch_action("session::cancel"); }))
        );
    } else if (st.tool == ActiveTool::Fill) {
        const bool is_bucket = (st.fill_tolerance == 32 && st.fill_antialias == 2);
        const bool is_exact  = (st.fill_tolerance <= 2 && st.fill_antialias == 0);
        sec.child(
            div().flex().flex_row().w_full().gap(4.0f).flex_wrap()
                .child(prop_chip("fill-p-bucket", "Bucket", is_bucket, [&](Window& w) {
                    st.tool = ActiveTool::Fill;
                    st.fill_tolerance = 32;
                    st.fill_antialias = 2;
                    w.notify();
                }))
                .child(prop_chip("fill-p-exact", "Exact Match", is_exact, [&](Window& w) {
                    st.tool = ActiveTool::Fill;
                    st.fill_tolerance = 2;
                    st.fill_antialias = 0;
                    w.notify();
                }))
                .child(prop_chip("fill-p-magic", "Magic Fill", false, [&](Window& w) {
                    st.tool = ActiveTool::MagicFill;
                    w.notify();
                }))
        );
        sec.child(scrub_bar({
            .id = "scrub-fill-tol", .label = "Tolerance", .suffix = "",
            .value = static_cast<float>(st.fill_tolerance), .min_value = 0.0f, .max_value = 255.0f,
            .step = 1.0f, .decimals = 0, .height = 22.0f,
            .on_change = [&](float v) {
                st.fill_tolerance = static_cast<int>(std::lround(v));
                win.notify();
            }
        }, pal));
        sec.child(
            div().flex().flex_row().w_full().items_center().justify_between().gap(8.0f)
                .child(text("Antialias").size(11.5f).color(pal.text_muted))
                .child(div().flex_1().child(antialias_strip("fill-aa", st.fill_antialias, pal, [&](int lvl) {
                    st.fill_antialias = lvl;
                    win.notify();
                })))
        );
    } else if (st.tool == ActiveTool::MagicFill) {
        sec.child(
            div().flex().flex_row().w_full().gap(4.0f).flex_wrap()
                .child(prop_chip("mf-p-bucket", "Bucket", false, [&](Window& w) {
                    st.tool = ActiveTool::Fill;
                    st.fill_tolerance = 32;
                    st.fill_antialias = 2;
                    w.notify();
                }))
                .child(prop_chip("mf-p-exact", "Exact Match", false, [&](Window& w) {
                    st.tool = ActiveTool::Fill;
                    st.fill_tolerance = 2;
                    st.fill_antialias = 0;
                    w.notify();
                }))
                .child(prop_chip("mf-p-magic", "Magic Fill", true, [&](Window& w) {
                    st.tool = ActiveTool::MagicFill;
                    w.notify();
                }))
        );
        sec.child(scrub_bar({
            .id = "scrub-mf-rad", .label = "Brush Size", .suffix = " px",
            .value = st.magic_fill_radius, .min_value = 4.0f, .max_value = 200.0f, .step = 2.0f, .decimals = 0, .height = 22.0f,
            .on_change = [&](float v) { st.magic_fill_radius = v; win.notify(); }
        }, pal));
        sec.child(scrub_bar({
            .id = "scrub-mf-tol", .label = "Tolerance", .suffix = "",
            .value = static_cast<float>(st.magic_fill_tolerance), .min_value = 0.0f, .max_value = 128.0f, .step = 1.0f, .decimals = 0, .height = 22.0f,
            .on_change = [&](float v) { st.magic_fill_tolerance = static_cast<int>(std::lround(v)); win.notify(); }
        }, pal));
        sec.child(scrub_bar({
            .id = "scrub-mf-gap", .label = "Close Gap", .suffix = " px",
            .value = static_cast<float>(st.magic_fill_gap), .min_value = 0.0f, .max_value = 16.0f, .step = 1.0f, .decimals = 0, .height = 22.0f,
            .on_change = [&](float v) { st.magic_fill_gap = static_cast<int>(std::lround(v)); win.notify(); }
        }, pal));
        sec.child(
            div().flex().flex_row().w_full().gap(4.0f).flex_wrap()
                .child(prop_chip("mf-all", "All Layers",  st.magic_fill_lines_from == 0, [&](Window& w) { st.magic_fill_lines_from = 0; w.notify(); }))
                .child(prop_chip("mf-ref", "Reference",   st.magic_fill_lines_from == 1, [&](Window& w) { st.magic_fill_lines_from = 1; w.notify(); }))
                .child(prop_chip("mf-und", "Under Lines", st.magic_fill_under_lines,     [&](Window& w) { st.magic_fill_under_lines = !st.magic_fill_under_lines; w.notify(); }))
                .child(prop_chip("mf-era", "Erase",       st.magic_fill_erase,           [&](Window& w) { st.magic_fill_erase = !st.magic_fill_erase; w.notify(); }))
        );
    } else if (st.tool == ActiveTool::Gradient) {
        // 1) Top segmented bar: Gradient Shape (Linear / Radial / Reflected / Conical)
        auto seg_btn = [&](const char* id, const char* lbl, bool active, std::function<void(Window&)> fn) {
            return div().id(id).h(21).rounded(2.0f)
                .flex().flex_row().items_center().justify_center()
                .bg(active ? pal.bg_selected : Color::transparent())
                .border(1.0f, active ? pal.accent_muted : Color::transparent())
                .hover_bg(active ? pal.bg_selected : pal.bg_hover)
                .cursor_pointer()
                .child(text(lbl).size(10.5f).color(active ? pal.text : pal.text_muted))
                .on_click([fn = std::move(fn)](ClickEvent&, Window& w) { fn(w); });
        };

        sec.child(
            div().grid_cols(4).w_full().p(2.0f).gap(2.0f).rounded(3.0f)
                .bg(pal.bg_recessed).border_1(pal.border_hairline)
                .child(seg_btn("gs-lin", "Linear",    st.grad_shape == 0, [&](Window& w) { st.grad_shape = 0; w.notify(); }))
                .child(seg_btn("gs-rad", "Radial",    st.grad_shape == 1, [&](Window& w) { st.grad_shape = 1; w.notify(); }))
                .child(seg_btn("gs-ref", "Reflected", st.grad_shape == 2, [&](Window& w) { st.grad_shape = 2; w.notify(); }))
                .child(seg_btn("gs-con", "Conical",   st.grad_shape == 3, [&](Window& w) { st.grad_shape = 3; w.notify(); }))
        );

        // 2) Interactive Gradient Ramp + Stop color / opacity controls
        sec.child(gradient_bar({
            .id = "studio-grad-bar", .stops = &st.grad_stops, .selected_index = st.grad_selected_stop, .height = 34.0f,
            .on_select = [&](int idx) { st.grad_selected_stop = idx; }, .on_change = [&]() {}
        }, pal));

        const int sidx = std::clamp(st.grad_selected_stop, 0, std::max(0, static_cast<int>(st.grad_stops.size()) - 1));
        const float stop_alpha = (!st.grad_stops.empty()) ? (st.grad_stops[static_cast<size_t>(sidx)].color.a * 100.0f) : 100.0f;
        sec.child(
            div().flex().flex_row().w_full().items_center().gap(4.0f)
                .child(prop_chip("gr-setc", "Set Stop Color", false, [&, sidx](Window& w) {
                    if (sidx >= 0 && sidx < static_cast<int>(st.grad_stops.size())) {
                        float keep_a = st.grad_stops[static_cast<size_t>(sidx)].color.a;
                        st.grad_stops[static_cast<size_t>(sidx)].color = st.primary_color.with_alpha(keep_a);
                    }
                    w.notify();
                }))
                .child(div().flex_1().child(scrub_bar({
                    .id = "scrub-grad-stop-a", .label = "Stop A", .suffix = "%",
                    .value = stop_alpha, .min_value = 0.0f, .max_value = 100.0f,
                    .step = 1.0f, .decimals = 0, .height = 22.0f, .show_checkerboard = true,
                    .on_change = [&, sidx](float v) {
                        if (sidx >= 0 && sidx < static_cast<int>(st.grad_stops.size())) {
                            st.grad_stops[static_cast<size_t>(sidx)].color.a = std::clamp(v * 0.01f, 0.0f, 1.0f);
                            win.notify();
                        }
                    }
                }, pal)))
        );

        // 3) Scrollable Presets List Box (each row shows mini gradient swatch + name + scrollbar track)
        struct GradPresetDef {
            const char* id;
            const char* name;
            std::vector<GradientStopUi> stops;
        };
        const std::vector<GradPresetDef> presets = {
            {"gr-fgbg", "Foreground to Background",  {{0.0f, st.primary_color}, {1.0f, st.secondary_color}}},
            {"gr-fgtr", "Foreground to Transparent", {{0.0f, st.primary_color}, {1.0f, st.primary_color.with_alpha(0.0f)}}},
            {"gr-sun",  "Sunset",                    {{0.0f, rgb(0x2B1B4E)}, {0.48f, rgb(0xD94E5A)}, {1.0f, rgb(0xF5B65B)}}},
            {"gr-sky",  "Sky",                       {{0.0f, rgb(0x1C4578)}, {0.55f, rgb(0x5B98C9)}, {1.0f, rgb(0xE8F3FA)}}},
            {"gr-chr",  "Chrome",                    {{0.0f, rgb(0x262B2E)}, {0.45f, rgb(0xEEF2F5)}, {0.52f, rgb(0x495156)}, {1.0f, rgb(0xD2D8DC)}}},
            {"gr-pst",  "Pastel",                    {{0.0f, rgb(0xF2B8C6)}, {0.5f, rgb(0xF5E3B3)}, {1.0f, rgb(0xB3DFD1)}}},
            {"gr-spc",  "Spectrum",                  {{0.0f, rgb(0xE5484D)}, {0.25f, rgb(0xF5D90A)}, {0.5f, rgb(0x30A46C)}, {0.75f, rgb(0x0091FF)}, {1.0f, rgb(0xAB4ABA)}}},
            {"gr-ngt",  "Night Sky",                 {{0.0f, rgb(0x0B1026)}, {0.55f, rgb(0x1E2F5A)}, {1.0f, rgb(0x6D597A)}}}
        };

        auto preset_list = div().id("grad-preset-scroll")
            .flex().flex_col().flex_1().h_full().p(3.0f).gap(2.0f)
            .overflow_y_scroll().scroll_y(st.dock_ui.grad_presets_scroll_y)
            .on_layout([&st](Rect b, float content_h) {
                st.dock_ui.grad_presets_max_scroll = std::max(0.0f, content_h - b.h);
                st.dock_ui.grad_presets_scroll_y = std::clamp(st.dock_ui.grad_presets_scroll_y, 0.0f,
                                                              st.dock_ui.grad_presets_max_scroll);
            })
            .on_mouse_wheel([&st](MouseWheelEvent& ev) {
                if (st.dock_ui.grad_presets_max_scroll > 0.5f) {
                    st.dock_ui.grad_presets_scroll_y = std::clamp(
                        st.dock_ui.grad_presets_scroll_y - ev.delta_y * 24.0f,
                        0.0f, st.dock_ui.grad_presets_max_scroll);
                    ev.handled = true;
                }
            });

        for (const auto& pr : presets) {
            const auto stops_copy = pr.stops;
            auto swatch = canvas(nullptr, [stops_copy, pal](Rect b, Scene& sc, PaintContext&) {
                sc.push_clip(b, Corners::all(2.0f));
                sc.paint_checkerboard(b, 3.5f, rgb(0xC8C8C8), rgb(0x8A8A8A));
                if (stops_copy.size() >= 2) {
                    for (size_t i = 0; i + 1 < stops_copy.size(); ++i) {
                        const float x0 = b.x + stops_copy[i].position * b.w;
                        const float x1 = b.x + stops_copy[i + 1].position * b.w;
                        if (x1 > x0) {
                            sc.paint_quad({{x0, b.y, x1 - x0, b.h}, stops_copy[i].color, stops_copy[i + 1].color,
                                           GradientDirection::Horizontal, Color::transparent(), 0.0f, {}, false});
                        }
                    }
                }
                sc.pop_clip();
                sc.paint_quad({b, Color::transparent(), Color::transparent(), GradientDirection::None,
                               pal.border_hairline, 1.0f, Corners::all(2.0f), true});
            }).w(34.0f).h(14.0f).flex_shrink(0.0f);

            preset_list.child(
                div().id(pr.id).flex().flex_row().w_full().h(22).px(5.0f).gap(6.0f).items_center()
                    .rounded(2.0f).bg(pal.bg_control).hover_bg(pal.bg_hover)
                    .border_1(pal.border_hairline).hover_border(pal.accent_muted)
                    .cursor_pointer().flex_shrink(0.0f).overflow_hidden()
                    .child(std::move(swatch))
                    .child(text(pr.name).size(10.8f).color(pal.text))
                    .on_click([&st, stops_copy](ClickEvent&, Window& w) {
                        st.grad_stops = stops_copy;
                        st.grad_selected_stop = 0;
                        w.notify();
                    })
            );
        }

        // Dynamic scrollbar: only rendered when presets overflow the visible box height
        const float box_h = 106.0f;
        const float max_sc = st.dock_ui.grad_presets_max_scroll;
        auto preset_box = div().flex().flex_row().w_full().h(box_h).rounded(3.0f)
            .bg(pal.bg_recessed).border_1(pal.border_hairline).overflow_hidden()
            .child(std::move(preset_list));
        if (max_sc > 0.5f) {
            const float total_h = box_h + max_sc;
            const float thumb_h = std::max(18.0f, (box_h / std::max(1.0f, total_h)) * (box_h - 6.0f));
            const float thumb_y = (st.dock_ui.grad_presets_scroll_y / max_sc) * std::max(0.0f, (box_h - 6.0f) - thumb_h);
            preset_box.child(
                div().w(6.0f).h_full().py(3.0f).pr(2.0f).flex_shrink(0.0f).child(
                    div().w_full().h_full().rounded(2.0f).bg(pal.bg_canvas).child(
                        div().w_full().h(thumb_h).mt(thumb_y).rounded(2.0f).bg(pal.border_control)
                    )
                )
            );
        }
        sec.child(std::move(preset_box));

        // 4) Repeat / Options / Opacity / Blend Mode (ordered cleanly below presets)
        sec.child(
            div().flex().flex_row().w_full().items_center().justify_between().gap(6.0f)
                .child(text("Repeat").size(11.0f).color(pal.text_muted))
                .child(
                    div().grid_cols(3).flex_1().p(2.0f).gap(2.0f).rounded(3.0f)
                        .bg(pal.bg_recessed).border_1(pal.border_hairline)
                        .child(seg_btn("gp-none", "None",   st.grad_repeat == 0, [&](Window& w) { st.grad_repeat = 0; w.notify(); }))
                        .child(seg_btn("gp-rep",  "Repeat", st.grad_repeat == 1, [&](Window& w) { st.grad_repeat = 1; w.notify(); }))
                        .child(seg_btn("gp-mir",  "Mirror", st.grad_repeat == 2, [&](Window& w) { st.grad_repeat = 2; w.notify(); }))
                )
        );
        sec.child(
            div().grid_cols(3).w_full().gap(4.0f)
                .child(prop_chip("gp-okl", "OKLab",   st.grad_space == 1, [&](Window& w) { st.grad_space = (st.grad_space == 1 ? 0 : 1); w.notify(); }))
                .child(prop_chip("gp-rev", "Reverse", st.grad_reverse,    [&](Window& w) { st.grad_reverse = !st.grad_reverse; w.notify(); }))
                .child(prop_chip("gp-dth", "Dither",  st.grad_dither,     [&](Window& w) { st.grad_dither = !st.grad_dither; w.notify(); }))
        );
        sec.child(scrub_bar({
            .id = "scrub-grad-op", .label = "Opacity", .suffix = "%",
            .value = st.grad_opacity * 100.0f, .min_value = 1.0f, .max_value = 100.0f,
            .step = 1.0f, .decimals = 0, .height = 22.0f, .show_checkerboard = true,
            .on_change = [&](float v) { st.grad_opacity = v * 0.01f; win.notify(); }
        }, pal));

        static constexpr std::pair<prisma::BlendMode, const char*> kGradBlends[] = {
            {prisma::BlendMode::Normal,     "Normal"},
            {prisma::BlendMode::Multiply,   "Multiply"},
            {prisma::BlendMode::Screen,     "Screen"},
            {prisma::BlendMode::Overlay,    "Overlay"},
            {prisma::BlendMode::SoftLight,  "Soft Light"},
            {prisma::BlendMode::ColorDodge, "Dodge"}
        };
        auto gb_grid = div().grid_cols(3).w_full().gap(3.0f);
        for (const auto& [bm, lbl] : kGradBlends) {
            std::string bid = std::string("gbm-") + lbl;
            gb_grid.child(prop_chip(bid.c_str(), lbl, st.grad_blend == bm, [&st, bm](Window& w) {
                st.grad_blend = bm; w.notify();
            }));
        }
        sec.child(std::move(gb_grid));
    } else if (st.tool == ActiveTool::Liquify) {
        sec.child(
            div().flex().flex_row().w_full().gap(4.0f).flex_wrap()
                .child(prop_chip("lq-0", "Push",        st.liquify_mode == 0, [&](Window& w) { st.liquify_mode = 0; w.notify(); }))
                .child(prop_chip("lq-1", "Expand",      st.liquify_mode == 1, [&](Window& w) { st.liquify_mode = 1; w.notify(); }))
                .child(prop_chip("lq-2", "Pinch",       st.liquify_mode == 2, [&](Window& w) { st.liquify_mode = 2; w.notify(); }))
                .child(prop_chip("lq-3", "Twirl CW",    st.liquify_mode == 3, [&](Window& w) { st.liquify_mode = 3; w.notify(); }))
                .child(prop_chip("lq-4", "Twirl CCW",   st.liquify_mode == 4, [&](Window& w) { st.liquify_mode = 4; w.notify(); }))
                .child(prop_chip("lq-5", "Reconstruct", st.liquify_mode == 5, [&](Window& w) { st.liquify_mode = 5; w.notify(); }))
        );
        sec.child(scrub_bar({
            .id = "scrub-lq-rad", .label = "Radius", .suffix = " px",
            .value = st.liquify_radius, .min_value = 8.0f, .max_value = 300.0f, .step = 2.0f, .decimals = 0, .height = 22.0f,
            .on_change = [&](float v) { st.liquify_radius = v; win.notify(); }
        }, pal));
        sec.child(scrub_bar({
            .id = "scrub-lq-str", .label = "Strength", .suffix = "%",
            .value = st.liquify_strength * 100.0f, .min_value = 5.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 22.0f,
            .on_change = [&](float v) { st.liquify_strength = v * 0.01f; win.notify(); }
        }, pal));
        sec.child(scrub_bar({
            .id = "scrub-lq-hrd", .label = "Hardness", .suffix = "%",
            .value = st.liquify_hardness * 100.0f, .min_value = 0.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 22.0f,
            .on_change = [&](float v) { st.liquify_hardness = v * 0.01f; win.notify(); }
        }, pal));
        sec.child(prop_chip("lq-multi", "Affect All Visible Layers", st.liquify_multi_layer, [&](Window& w) {
            st.liquify_multi_layer = !st.liquify_multi_layer; w.notify();
        }));
        if (cur && cur->doc.isLiquifyActive()) {
            sec.child(
                div().flex().flex_row().w_full().gap(5.0f).pt(2.0f)
                    .child(prop_chip("lq-ok",     "Apply (Enter)", true,  [](Window& w) { w.dispatch_action("session::commit"); }))
                    .child(prop_chip("lq-cancel", "Cancel (Esc)",  false, [](Window& w) { w.dispatch_action("session::cancel"); }))
            );
        }
    } else if (st.tool == ActiveTool::SelectRect || st.tool == ActiveTool::SelectLasso || st.tool == ActiveTool::MagicWand) {
        sec.child(
            div().flex().flex_row().w_full().gap(4.0f).flex_wrap()
                .child(prop_chip("so-0", "New",       st.sel_op == 0, [&](Window& w) { st.sel_op = 0; w.notify(); }))
                .child(prop_chip("so-1", "Add",       st.sel_op == 1, [&](Window& w) { st.sel_op = 1; w.notify(); }))
                .child(prop_chip("so-2", "Subtract",  st.sel_op == 2, [&](Window& w) { st.sel_op = 2; w.notify(); }))
                .child(prop_chip("so-3", "Intersect", st.sel_op == 3, [&](Window& w) { st.sel_op = 3; w.notify(); }))
        );
        if (st.tool == ActiveTool::MagicWand) {
            sec.child(scrub_bar({
                .id = "scrub-wand-tol", .label = "Tolerance", .suffix = "",
                .value = static_cast<float>(st.wand_tolerance), .min_value = 0.0f, .max_value = 255.0f, .step = 1.0f, .decimals = 0, .height = 22.0f,
                .on_change = [&](float v) { st.wand_tolerance = static_cast<int>(std::lround(v)); win.notify(); }
            }, pal));
            sec.child(prop_chip("wand-all", "Sample All Layers", st.wand_sample_all, [&](Window& w) {
                st.wand_sample_all = !st.wand_sample_all; w.notify();
            }));
        }
        sec.child(
            div().flex().flex_row().w_full().gap(4.0f).flex_wrap().pt(2.0f)
                .child(prop_chip("sa-all",  "All",      false, [](Window& w) { w.dispatch_action("select::all"); }))
                .child(prop_chip("sa-clr",  "Deselect", false, [](Window& w) { w.dispatch_action("select::deselect"); }))
                .child(prop_chip("sa-inv",  "Invert",   false, [](Window& w) { w.dispatch_action("select::invert"); }))
                .child(prop_chip("sa-exp",  "+2px",     false, [](Window& w) { w.dispatch_action("select::expand"); }))
                .child(prop_chip("sa-cnt",  "-2px",     false, [](Window& w) { w.dispatch_action("select::contract"); }))
                .child(prop_chip("sa-fth",  "Feather",  false, [](Window& w) { w.dispatch_action("select::feather"); }))
                .child(prop_chip("sa-fill", "Fill",     false, [](Window& w) { w.dispatch_action("select::fill"); }))
                .child(prop_chip("sa-crop", "Crop",     false, [](Window& w) { w.dispatch_action("select::crop"); }))
        );
    } else {
        auto& bp = st.current_preset();
        const auto& vis = bp.visibility;
        st.brush_previews.sync_active_previews(win.gpu(), bp, pack_rgba8(st.primary_color), pack_rgba8(st.secondary_color));

        sec.child(engine_stroke_banner(st.brush_previews.banner_tex, bp.name, 52.0f, pal));

        if (vis.size) {
            sec.child(scrub_bar({
                .id = "scrub-brush-size", .label = "Size", .suffix = " px",
                .value = bp.size_px, .min_value = 1.0f, .max_value = 400.0f, .step = 1.0f, .decimals = 0, .height = 22.0f,
                .on_change = [&](float v) { st.current_preset().size_px = v; win.notify(); },
                .on_edit_end = [&]() { st.save_brushes(); }
            }, pal));
        }
        if (vis.min_size) {
            sec.child(scrub_bar({
                .id = "scrub-brush-minsz", .label = "Min Size", .suffix = "%",
                .value = bp.pressure_size_min * 100.0f, .min_value = 0.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 22.0f,
                .on_change = [&](float v) { st.current_preset().pressure_size_min = v * 0.01f; win.notify(); },
                .on_edit_end = [&]() { st.save_brushes(); }
            }, pal));
        }
        if (vis.opacity) {
            sec.child(scrub_bar({
                .id = "scrub-brush-opacity", .label = "Opacity", .suffix = "%",
                .value = bp.opacity * 100.0f, .min_value = 1.0f, .max_value = 100.0f,
                .step = 1.0f, .decimals = 0, .height = 22.0f, .show_checkerboard = true,
                .on_change = [&](float v) { st.current_preset().opacity = v * 0.01f; win.notify(); },
                .on_edit_end = [&]() { st.save_brushes(); }
            }, pal));
        }
        if (vis.flow) {
            sec.child(scrub_bar({
                .id = "scrub-brush-flow", .label = "Flow", .suffix = "%",
                .value = bp.flow * 100.0f, .min_value = 1.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 22.0f,
                .on_change = [&](float v) { st.current_preset().flow = v * 0.01f; win.notify(); },
                .on_edit_end = [&]() { st.save_brushes(); }
            }, pal));
        }
        if (vis.hardness) {
            sec.child(scrub_bar({
                .id = "scrub-brush-hardness", .label = "Hardness", .suffix = "%",
                .value = bp.hardness * 100.0f, .min_value = 0.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 22.0f,
                .on_change = [&](float v) { st.current_preset().hardness = v * 0.01f; win.notify(); },
                .on_edit_end = [&]() { st.save_brushes(); }
            }, pal));
        }
        if (vis.spacing) {
            sec.child(scrub_bar({
                .id = "scrub-brush-spacing", .label = "Spacing", .suffix = "%",
                .value = bp.spacing * 100.0f, .min_value = 2.0f, .max_value = 200.0f, .step = 1.0f, .decimals = 0, .height = 22.0f,
                .on_change = [&](float v) { st.current_preset().spacing = v * 0.01f; win.notify(); },
                .on_edit_end = [&]() { st.save_brushes(); }
            }, pal));
        }
        if (vis.angle) {
            sec.child(scrub_bar({
                .id = "scrub-brush-angle", .label = "Angle", .suffix = " deg",
                .value = bp.angle * 360.0f, .min_value = 0.0f, .max_value = 360.0f, .step = 1.0f, .decimals = 0, .height = 22.0f,
                .on_change = [&](float v) { st.current_preset().angle = v / 360.0f; win.notify(); },
                .on_edit_end = [&]() { st.save_brushes(); }
            }, pal));
        }
        if (vis.scatter) {
            sec.child(scrub_bar({
                .id = "scrub-brush-scatter", .label = "Scatter", .suffix = "%",
                .value = bp.scatter * 100.0f, .min_value = 0.0f, .max_value = 200.0f, .step = 1.0f, .decimals = 0, .height = 22.0f,
                .on_change = [&](float v) { st.current_preset().scatter = v * 0.01f; win.notify(); },
                .on_edit_end = [&]() { st.save_brushes(); }
            }, pal));
        }
        if (vis.stabilizer) {
            sec.child(scrub_bar({
                .id = "scrub-brush-stabilizer", .label = "Stabilizer", .suffix = "",
                .value = static_cast<float>(bp.stabilizer), .min_value = 0.0f, .max_value = 15.0f, .step = 1.0f, .decimals = 0, .height = 22.0f,
                .on_change = [&](float v) { st.current_preset().stabilizer = static_cast<int>(std::lround(v)); win.notify(); },
                .on_edit_end = [&]() { st.save_brushes(); }
            }, pal));
        }
        if (vis.taper) {
            sec.child(scrub_bar({
                .id = "scrub-brush-taper", .label = "Taper", .suffix = "",
                .value = static_cast<float>(bp.taper), .min_value = 0.0f, .max_value = 8.0f, .step = 2.0f, .decimals = 0, .height = 22.0f,
                .on_change = [&](float v) { st.current_preset().taper = static_cast<int>(std::lround(v / 2.0f)) * 2; win.notify(); },
                .on_edit_end = [&]() { st.save_brushes(); }
            }, pal));
        }
        if (vis.antialias) {
            sec.child(
                div().flex().flex_row().w_full().items_center().justify_between().gap(8.0f).mt(2.0f)
                    .child(text("Antialias").size(11.5f).color(pal.text_muted))
                    .child(div().flex_1().child(antialias_strip("aa-strip", bp.antialias, pal, [&](int lvl) {
                        st.current_preset().antialias = lvl;
                        st.save_brushes();
                    })))
            );
        }

        if (vis.pressure_size || vis.pressure_opacity || vis.adjust_by_speed || vis.blend_tips_darken) {
            auto pinned_toggles = div().flex().flex_row().w_full().gap(3.0f).flex_wrap().mt(1.0f);
            if (vis.pressure_size) {
                pinned_toggles.child(prop_chip("tp-psz", "P->Size", bp.pressure_size, [&](Window& w) {
                    st.current_preset().pressure_size = !st.current_preset().pressure_size;
                    st.save_brushes(); w.notify();
                }));
            }
            if (vis.pressure_opacity) {
                pinned_toggles.child(prop_chip("tp-pop", "P->Opacity", bp.pressure_opacity, [&](Window& w) {
                    st.current_preset().pressure_opacity = !st.current_preset().pressure_opacity;
                    st.save_brushes(); w.notify();
                }));
            }
            if (vis.adjust_by_speed) {
                pinned_toggles.child(prop_chip("tp-spd", "By Speed", bp.adjust_by_speed, [&](Window& w) {
                    st.current_preset().adjust_by_speed = !st.current_preset().adjust_by_speed;
                    st.save_brushes(); w.notify();
                }));
            }
            if (vis.blend_tips_darken) {
                pinned_toggles.child(prop_chip("tp-wash", "Wash Mode", bp.wash_mode, [&](Window& w) {
                    st.current_preset().wash_mode = !st.current_preset().wash_mode;
                    st.save_brushes(); w.notify();
                }));
            }
            sec.child(std::move(pinned_toggles));
        }

        sec.child(
            div().id("brush-adv-toggle").flex().flex_row().w_full().h(23).px(6.0f).mt(2.0f)
                .items_center().justify_between().rounded(2.0f).cursor_pointer()
                .bg(pal.bg_control).hover_bg(pal.bg_hover)
                .child(text("Pressure Curve & Sub Tool Detail").size(10.5f).color(pal.text_muted))
                .child(text(st.brush_advanced_open ? "v" : ">").size(10.0f).color(pal.text_dim))
                .on_click([&st](ClickEvent&, Window& w) { st.brush_advanced_open = !st.brush_advanced_open; w.notify(); })
        );
        if (st.brush_advanced_open) {
            sec.child(
                div().flex().flex_row().w_full().items_center().justify_between()
                    .child(text("Size Pressure Curve").size(10.5f).color(pal.text_dim))
                    .child(prop_chip("pc-reset", "Linear", false, [&](Window& w) {
                        st.current_preset().pressure_size_curve = prisma::Curve{};
                        st.save_brushes();
                        w.notify();
                    }))
            );
            sec.child(pressure_curve({
                .id = "brush-pressure-curve", .curve = &bp.pressure_size_curve, .height = 100.0f,
                .on_change = [&]() { st.save_brushes(); }
            }, pal));
            auto action_row = div().flex().flex_row().w_full().gap(4.0f);
            if (bp.is_builtin) {
                action_row.child(prop_chip("tp-reset-def", "Reset Default", false, [&](Window& w) {
                    reset_preset_to_factory(st.current_preset());
                    st.save_brushes();
                    w.notify();
                }));
            }
            action_row.child(div().flex_1().child(prop_chip("open-detail-btn", "Sub Tool Detail...", true, [&st](Window& w) {
                st.dialogs.active = StudioModalKind::SubToolDetail;
                w.notify();
            })));
            sec.child(std::move(action_row));
        }
    }

    return div().id("dock-toolprop-scroll").flex().flex_col().flex_1().size_full().bg(pal.bg_panel)
        .overflow_y_scroll().scroll_y(st.dock_ui.toolprop_scroll_y)
        .on_layout([&st](Rect b, float content_h) {
            st.dock_ui.toolprop_max_scroll = std::max(0.0f, content_h - b.h);
            st.dock_ui.toolprop_scroll_y = std::clamp(st.dock_ui.toolprop_scroll_y, 0.0f, st.dock_ui.toolprop_max_scroll);
        })
        .on_mouse_wheel([&st](MouseWheelEvent& ev) {
            st.dock_ui.toolprop_scroll_y = std::clamp(st.dock_ui.toolprop_scroll_y - ev.delta_y * 36.0f,
                                                      0.0f, st.dock_ui.toolprop_max_scroll);
            ev.handled = true;
        })
        .child(std::move(sec))
        .into_any();
}

ElementPtr build_brush_size_panel(StudioAppState& st, DocumentTab*,
                                  const StudioPalette& pal, Window&) {
    return div().id("dock-brushsize-scroll").flex().flex_col().flex_1().size_full().bg(pal.bg_panel)
        .overflow_y_scroll().scroll_y(st.dock_ui.brushsize_scroll_y)
        .on_layout([&st](Rect b, float content_h) {
            st.dock_ui.brushsize_max_scroll = std::max(0.0f, content_h - b.h);
            st.dock_ui.brushsize_scroll_y = std::clamp(st.dock_ui.brushsize_scroll_y, 0.0f, st.dock_ui.brushsize_max_scroll);
        })
        .on_mouse_wheel([&st](MouseWheelEvent& ev) {
            st.dock_ui.brushsize_scroll_y = std::clamp(st.dock_ui.brushsize_scroll_y - ev.delta_y * 32.0f,
                                                       0.0f, st.dock_ui.brushsize_max_scroll);
            ev.handled = true;
        })
        .child(
            div().flex().flex_col().w_full().p(5.0f)
                .child(brush_size_grid("brush-size-grid", st.current_preset().size_px, pal, [&st](float sz) {
                    st.current_preset().size_px = sz;
                    st.save_brushes();
                }))
        )
        .into_any();
}

ElementPtr build_left_dock_panel(StudioAppState& st, DocumentTab* cur,
                                 const StudioPalette& pal, Window& win) {
    return div().flex().flex_col().w(st.left_width).h_full().bg(pal.bg_panel)
        .child(build_subtools_panel(st, cur, pal, win))
        .child(build_tool_property_panel(st, cur, pal, win))
        .child(build_brush_size_panel(st, cur, pal, win))
        .into_any();
}

ElementPtr build_subtool_context_menu(StudioAppState& st, const StudioPalette& pal, Window& win) {
    const int pidx = st.subtool_ctx_preset;
    const int fidx = st.subtool_ctx_folder;
    const bool valid_preset = (pidx >= 0 && pidx < static_cast<int>(st.brush_lib.presets.size()));
    const bool valid_folder = (!valid_preset && fidx >= 0 && fidx < static_cast<int>(st.brush_lib.folders.size()));
    if (!valid_preset && !valid_folder) return nullptr;

    auto close_ctx = [&st, &win]() {
        st.subtool_ctx_preset = -1;
        st.subtool_ctx_folder = -1;
        win.notify();
    };

    auto item = [&](const std::string& id, const std::string& label, std::function<void()> fn) {
        return div().id(id).flex().flex_row().w_full().h(24).px(10.0f).items_center()
            .cursor_pointer().hover_bg(pal.bg_hover)
            .child(text(label).size(11.5f).color(pal.text))
            .on_click([fn = std::move(fn), close_ctx](ClickEvent&, Window&) {
                fn();
                close_ctx();
            });
    };

    const Size vp = win.viewport_size();
    const float mx = std::clamp(st.subtool_ctx_pos.x, 6.0f, std::max(10.0f, vp.width - 210.0f));
    const float my = std::clamp(st.subtool_ctx_pos.y, 6.0f, std::max(10.0f, vp.height - 290.0f));

    auto card = div().id("subtool-ctx-card").absolute().left(mx).top(my).w(200).py(4.0f)
        .flex().flex_col().rounded(3.0f).bg(pal.bg_panel).border_1(pal.border_control).shadow_lg()
        .on_mouse_down([](MouseDownEvent& ev) { ev.handled = true; });

    if (valid_preset) {
        auto& bp = st.brush_lib.presets[static_cast<size_t>(pidx)];
        card.child(item("stctx-detail", "Sub Tool Detail...", [&st, pidx]() {
            st.select_preset(pidx);
            st.dialogs.active = StudioModalKind::SubToolDetail;
        }));
        card.child(item("stctx-fav", bp.favorite ? "Remove from Favorites" : "Add to Favorites", [&st, pidx]() {
            st.brush_lib.presets[static_cast<size_t>(pidx)].favorite =
                !st.brush_lib.presets[static_cast<size_t>(pidx)].favorite;
            st.save_brushes();
        }));
        card.child(item("stctx-rename", "Rename Sub Tool", [&st, pidx]() {
            const auto& pr = st.brush_lib.presets[static_cast<size_t>(pidx)];
            st.renaming_preset_id = pr.id;
            st.renaming_preset_buf = pr.name;
        }));
        card.child(item("stctx-bind", "Assign Shortcut Key...", [&st, pidx]() {
            st.capturing_preset_shortcut_id = st.brush_lib.presets[static_cast<size_t>(pidx)].id;
            st.capturing_folder_shortcut_id.clear();
        }));
        if (!bp.shortcut_key.empty()) {
            card.child(item("stctx-unbind", "Clear Shortcut (" + format_shortcut_display(bp.shortcut_key) + ")", [&st, pidx]() {
                st.brush_lib.presets[static_cast<size_t>(pidx)].shortcut_key.clear();
                st.save_brushes();
            }));
        }
        card.child(item("stctx-dup", "Duplicate Sub Tool", [&st, pidx]() {
            st.duplicate_preset(pidx);
        }));

        card.child(div().w_full().h(1).my(3.0f).bg(pal.border_hairline));
        card.child(div().px(10.0f).py(2.0f).child(text("Move to Group").size(10.0f).color(pal.text_dim)));
        for (size_t fi = 0; fi < st.brush_lib.folders.size(); ++fi) {
            const auto& fl = st.brush_lib.folders[fi];
            if (fl.id == bp.folder_id) continue;
            const std::string fid = fl.id;
            card.child(item("stctx-mv-" + fid, "  -> " + fl.name, [&st, pidx, fid]() {
                st.brush_lib.presets[static_cast<size_t>(pidx)].folder_id = fid;
                if (const int tfi = st.brush_lib.find_folder_index(fid); tfi >= 0) {
                    st.brush_lib.folders[static_cast<size_t>(tfi)].expanded = true;
                }
                st.save_brushes();
            }));
        }

        card.child(div().w_full().h(1).my(3.0f).bg(pal.border_hairline));
        if (bp.is_builtin) {
            card.child(item("stctx-reset", "Reset to Factory Default", [&st, pidx]() {
                reset_preset_to_factory(st.brush_lib.presets[static_cast<size_t>(pidx)]);
                st.save_brushes();
            }));
        } else {
            card.child(item("stctx-del", "Delete Sub Tool", [&st, pidx]() {
                st.delete_preset(pidx);
            }));
        }
    } else if (valid_folder) {
        auto& fl = st.brush_lib.folders[static_cast<size_t>(fidx)];
        card.child(item("fctx-rename", "Rename Group", [&st, fidx]() {
            const auto& f = st.brush_lib.folders[static_cast<size_t>(fidx)];
            st.renaming_folder_id = f.id;
            st.renaming_folder_buf = f.name;
        }));
        card.child(item("fctx-bind", "Assign Group Shortcut...", [&st, fidx]() {
            st.capturing_folder_shortcut_id = st.brush_lib.folders[static_cast<size_t>(fidx)].id;
            st.capturing_preset_shortcut_id.clear();
        }));
        if (!fl.shortcut_key.empty()) {
            card.child(item("fctx-unbind", "Clear Group Shortcut", [&st, fidx]() {
                st.brush_lib.folders[static_cast<size_t>(fidx)].shortcut_key.clear();
                st.save_brushes();
            }));
        }
        card.child(item("fctx-dup-here", "Duplicate Active Brush Here", [&st, fidx]() {
            const std::string fid = st.brush_lib.folders[static_cast<size_t>(fidx)].id;
            const int ni = st.duplicate_preset(st.active_preset);
            if (ni >= 0 && ni < static_cast<int>(st.brush_lib.presets.size())) {
                st.brush_lib.presets[static_cast<size_t>(ni)].folder_id = fid;
                st.brush_lib.folders[static_cast<size_t>(fidx)].expanded = true;
                st.save_brushes();
            }
        }));
        bool has_brushes = false;
        for (const auto& pr : st.brush_lib.presets) {
            if (pr.folder_id == fl.id) { has_brushes = true; break; }
        }
        if (!has_brushes && fl.id != "pen" && fl.id != "pencil" && fl.id != "brush" && fl.id != "eraser") {
            card.child(div().w_full().h(1).my(3.0f).bg(pal.border_hairline));
            card.child(item("fctx-del", "Delete Empty Group", [&st, fidx]() {
                st.brush_lib.folders.erase(st.brush_lib.folders.begin() + fidx);
                st.save_brushes();
            }));
        }
    }

    auto backdrop = div().inset_0()
        .on_dismiss(close_ctx)
        .on_mouse_down([close_ctx](MouseDownEvent& ev) { ev.handled = true; close_ctx(); })
        .child(std::move(card));
    return deferred(std::move(backdrop)).into_any();
}

} // namespace prisma::desktop::panels
