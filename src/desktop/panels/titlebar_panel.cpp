#include "panels/studio_panels.h"
#include "studio_io.h"

#include <cmath>
#include <cstdio>
#include <filesystem>

namespace prisma::desktop::panels {

using namespace prismaui;
using namespace prisma::desktop::widgets;

namespace {

static constexpr std::string_view kPrismaLogoSvg =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">)"
    R"(<polygon points="12,2.5 21.5,19 2.5,19" fill="none" stroke="#E2E2E8" stroke-width="1.6" stroke-linejoin="round"/>)"
    R"(<polygon points="12,7.5 17.5,17 6.5,17" fill="#9A7CE8" fill-opacity="0.78"/>)"
    R"(</svg>)";

static constexpr std::string_view kMinSvg =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 12 12"><rect x="1.5" y="6" width="9" height="1" fill="#FFFFFF"/></svg>)";
static constexpr std::string_view kMaxSvg =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 12 12"><rect x="2" y="2" width="8" height="8" fill="none" stroke="#FFFFFF" stroke-width="1.1"/></svg>)";
static constexpr std::string_view kRestoreSvg =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 12 12"><rect x="3.5" y="1.6" width="6.8" height="6.8" fill="none" stroke="#FFFFFF" stroke-width="1.05"/><rect x="1.6" y="3.6" width="6.8" height="6.8" fill="#111211" stroke="#FFFFFF" stroke-width="1.05"/></svg>)";
static constexpr std::string_view kCloseSvg =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 12 12"><path d="M2.2 2.2 L9.8 9.8 M9.8 2.2 L2.2 9.8" stroke="#FFFFFF" stroke-width="1.15" stroke-linecap="round"/></svg>)";

} // namespace

ElementPtr build_titlebar_panel(StudioAppState& st, DocumentTab* cur,
                                const StudioPalette& pal, Window& win) {
    const bool win_focused = win.is_window_focused();
    const bool is_max = win.is_maximized();
    const Color caption_col = win_focused ? pal.text : pal.text_dim;

    auto menu_btn = [&](int idx, const char* label) {
        const bool active = (st.open_menu == idx);
        return div().id(std::string("menu-btn-") + label).px(7.0f).h(24).rounded(2.0f)
            .flex().flex_row().items_center().justify_center().cursor_pointer()
            .bg(active ? pal.bg_hover : Color::transparent())
            .hover_bg(pal.bg_hover)
            .child(text(label).size(12.5f).color(active ? pal.text : pal.text_muted))
            .on_mouse_down([&st, idx](MouseDownEvent& ev) {
                ev.handled = true;
                st.blend_dropdown_open = false;
                st.open_menu = (st.open_menu == idx) ? -1 : idx;
            });
    };

    return div().flex().flex_row().w_full().h(32)
        .bg(pal.bg_chrome)
        .border_b(1.0f, pal.border_hairline)
        .pl(10.0f).items_center().gap(2.0f)
        .child(
            div().flex().flex_row().items_center().gap(6.0f).mr(8.0f).h_full()
                .window_control(WindowControlArea::Drag)
                .child(svg_string("prisma-logo", kPrismaLogoSvg).size(15))
                .child(text("Prisma").size(13.0f).color(caption_col))
        )
        .child(menu_btn(0, "File"))
        .child(menu_btn(1, "Edit"))
        .child(menu_btn(2, "Select"))
        .child(menu_btn(3, "Layer"))
        .child(menu_btn(4, "Filter"))
        .child(menu_btn(5, "View"))
        .child(menu_btn(6, "Window"))
        .child(div().flex_1().h_full().window_control(WindowControlArea::Drag))
        .child(
            div().flex().flex_row().items_center().gap(5.0f).mr(8.0f)
                .child(
                    div().id("tb-undo").size(24).rounded(2.0f)
                        .flex().flex_row().items_center().justify_center()
                        .hover_bg(pal.bg_hover).cursor_pointer()
                        .on_click([](ClickEvent&, Window& w) { w.dispatch_action("edit::undo"); })
                        .child([&]() {
                            std::string_view u = st.icons.get("undo-2");
                            return !u.empty()
                                ? svg_string("ico-tb-undo", u).size(14).tint(pal.text_muted).into_any()
                                : text("U").size(11).color(pal.text_muted).into_any();
                        }())
                )
                .child(
                    div().id("tb-redo").size(24).rounded(2.0f)
                        .flex().flex_row().items_center().justify_center()
                        .hover_bg(pal.bg_hover).cursor_pointer()
                        .on_click([](ClickEvent&, Window& w) { w.dispatch_action("edit::redo"); })
                        .child([&]() {
                            std::string_view r = st.icons.get("redo-2");
                            return !r.empty()
                                ? svg_string("ico-tb-redo", r).size(14).tint(pal.text_muted).into_any()
                                : text("R").size(11).color(pal.text_muted).into_any();
                        }())
                )
                .child([&]() {
                    const bool live = st.session_mgr.is_active();
                    const std::string lbl = live
                        ? ("Live (" + std::to_string(std::max<size_t>(1, st.session_mgr.peers().size())) + ")")
                        : "Session";
                    auto btn = div().id("tb-session-btn").h(21).px(7.0f).rounded(2.0f)
                        .flex().flex_row().items_center().gap(4.0f).cursor_pointer()
                        .bg(live ? pal.bg_selected : pal.bg_control)
                        .border_1(live ? rgb(0x30A46C) : pal.border_hairline)
                        .hover_bg(live ? pal.bg_selected : pal.bg_hover)
                        .on_click([&st](ClickEvent&, Window& w) {
                            st.dialogs.session_error_msg.clear();
                            st.dialogs.active = StudioModalKind::Session;
                            w.notify();
                        });
                    if (live) {
                        btn.child(div().size(6).rounded(3.0f).bg(rgb(0x30A46C)));
                    }
                    btn.child(text(lbl).size(10.5f).color(live ? pal.text : pal.text_muted));
                    return btn;
                }())
                .child(
                    div().px(7.0f).h(21).rounded(2.0f).bg(pal.bg_recessed).border_1(pal.border_hairline)
                        .flex().flex_row().items_center().justify_center()
                        .child(text(cur ? (std::to_string(static_cast<int>(std::lround(cur->zoom * 100.0f))) + "%") : "--")
                                   .size(11.0f).tabular_nums().color(pal.text_muted))
                )
        )
        .child(
            div().id("cap-min-btn").role(Role::Button).aria_label("Minimize")
                .w(40).h_full().flex().flex_row().items_center().justify_center()
                .hover_bg(pal.bg_hover)
                .child(svg_string("cap-min", kMinSvg).size(11).tint(pal.text_muted))
                .on_click([](ClickEvent&, Window& w) { w.minimize_window(); })
        )
        .child(
            div().id("cap-max-btn").role(Role::Button).aria_label(is_max ? "Restore" : "Maximize")
                .window_control(WindowControlArea::Maximize)
                .w(40).h_full().flex().flex_row().items_center().justify_center()
                .hover_bg(pal.bg_hover)
                .child(svg_string(is_max ? "cap-restore" : "cap-max", is_max ? kRestoreSvg : kMaxSvg)
                           .size(11).tint(pal.text_muted))
                .on_click([](ClickEvent&, Window& w) { w.toggle_maximize_window(); })
        )
        .child(
            div().id("cap-close-btn").role(Role::Button).aria_label("Close")
                .w(42).h_full().flex().flex_row().items_center().justify_center()
                .hover_bg(pal.danger_hover)
                .child(svg_string("cap-close", kCloseSvg).size(11).tint(pal.text_muted))
                .on_click([](ClickEvent&, Window& w) { w.dispatch_action("app::quit"); })
        )
        .into_any();
}

ElementPtr build_status_bar(StudioAppState& st, DocumentTab* cur,
                            const StudioPalette& pal, Window& win) {
    auto sep = [&]() { return div().w(1).h(11).bg(pal.border_hairline); };

    std::string doc_info = "No Document";
    std::string layer_info = "--";
    std::string rot_info = "0 deg";
    std::string zoom_info = "--";
    if (cur && cur->doc.valid()) {
        char dbuf[128];
        std::snprintf(dbuf, sizeof(dbuf), "%dx%d px  %d dpi  %s",
                      cur->doc.width(), cur->doc.height(),
                      static_cast<int>(std::lround(cur->doc.dpi())),
                      prisma::namesOf(cur->doc.pixelFormat()).name);
        doc_info = dbuf;

        const int aidx = cur->doc.activeIndex();
        if (aidx >= 0 && aidx < cur->doc.count()) {
            layer_info = cur->doc.layers()[aidx].name;
            if (cur->doc.layerEditingMask(aidx)) layer_info += " [Mask]";
        }
        char rbuf[32];
        std::snprintf(rbuf, sizeof(rbuf), "%.1f deg", static_cast<double>(cur->view_rotation_deg));
        rot_info = rbuf;
        zoom_info = "Zoom: " + std::to_string(static_cast<int>(std::lround(cur->zoom * 100.0f))) + "%";
    }

    char pos_buf[48];
    if (cur && st.cursor_in_canvas) {
        std::snprintf(pos_buf, sizeof(pos_buf), "Pos: %d, %d",
                      static_cast<int>(std::floor(st.hover_doc_pos.x)),
                      static_cast<int>(std::floor(st.hover_doc_pos.y)));
    } else {
        std::snprintf(pos_buf, sizeof(pos_buf), "Pos: --, --");
    }

    char pen_buf[32];
    if (st.last_input_stylus) {
        std::snprintf(pen_buf, sizeof(pen_buf), "Pressure: %.2f", static_cast<double>(st.last_pressure));
    } else {
        std::snprintf(pen_buf, sizeof(pen_buf), "Mouse");
    }

    const char* raster_lbl = prisma::rasterBackendName(st.configured_raster_backend());

    return div().flex().flex_row().w_full().h(23).px(10.0f).items_center().justify_between()
        .bg(pal.bg_chrome).border_t(1.0f, pal.border_hairline)
        .child(
            div().flex().flex_row().items_center().gap(9.0f)
                .child(text(st.last_input_stylus ? "Stylus" : "Mouse")
                           .size(10.5f).color(st.last_input_stylus ? pal.accent : pal.text_muted))
                .child(sep())
                .child(text(doc_info).size(10.5f).tabular_nums().color(pal.text_muted))
                .child(sep())
                .child(text(layer_info).size(10.5f).color(pal.text_muted))
                .child(sep())
                .child(
                    div().id("sb-cycle-raster").px(5.0f).h(16).rounded(2.0f).cursor_pointer()
                        .flex().flex_row().items_center().justify_center()
                        .bg(pal.bg_control).border_1(pal.border_hairline).hover_bg(pal.bg_hover)
                        .child(text(std::string("Raster: ") + raster_lbl).size(10.0f).color(pal.accent))
                        .on_click([&st](ClickEvent&, Window& w) {
                            st.settings.raster_backend = (st.settings.raster_backend + 1) % 4;
                            st.apply_performance_settings_all_tabs();
                            save_studio_settings(st.settings);
                            st.status_message = std::string("Raster backend: ") +
                                                prisma::rasterBackendName(st.configured_raster_backend());
                            w.notify();
                        })
                )
                .child(text(win.gpu().backend_name()).size(10.5f).color(pal.text_dim))
                .child(sep())
                .child(text(st.status_message).size(10.5f).color(pal.text_dim))
        )
        .child(
            div().flex().flex_row().items_center().gap(9.0f)
                .child(text(pos_buf).size(10.5f).tabular_nums().color(pal.text_muted))
                .child(sep())
                .child(text(pen_buf).size(10.5f).tabular_nums().color(st.last_input_stylus ? pal.accent : pal.text_dim))
                .child(sep())
                .child(text(rot_info).size(10.5f).tabular_nums().color(pal.text_muted))
                .child(sep())
                .child(text(zoom_info).size(10.5f).tabular_nums().color(pal.text))
        )
        .into_any();
}

ElementPtr build_menu_dropdown(StudioAppState& st, const StudioPalette& pal, Window& win) {
    if (st.open_menu < 0) return nullptr;

    DocumentTab* cur = st.current_tab();
    const int act_idx = (cur && cur->doc.valid()) ? cur->doc.activeIndex() : -1;
    const prisma::Layer* act_layer = (cur && act_idx >= 0 && act_idx < cur->doc.count())
                                         ? &cur->doc.layers()[act_idx] : nullptr;

    auto dismiss = [&st, &win]() { st.open_menu = -1; win.notify(); };
    auto sc = [&](std::string_view action_id) -> std::string {
        return action_shortcut_label(action_id, st.settings.key_bindings);
    };

    auto item = [&](const char* id, const std::string& label, const char* action) {
        std::string shortcut = sc(action);
        return div().id(id).role(Role::MenuItem).tab_stop(true)
            .flex().flex_row().items_center().justify_between()
            .w_full().h(25).px(10.0f).gap(14.0f).rounded(2.0f).cursor_pointer()
            .hover_bg(pal.bg_selected)
            .on_click([action](ClickEvent&, Window& w) { w.dispatch_action(action); })
            .child(text(label).size(11.8f).color(pal.text))
            .child(text(shortcut).size(10.5f).tabular_nums().color(pal.text_dim));
    };

    auto check_item = [&](const char* id, const char* label, bool checked,
                          std::function<void(Window&)> fn, const char* action_for_sc = "") {
        std::string prefix = checked ? "[x]  " : "[ ]  ";
        std::string shortcut = (action_for_sc && action_for_sc[0]) ? sc(action_for_sc) : std::string{};
        return div().id(id).role(Role::MenuItem).tab_stop(true)
            .flex().flex_row().items_center().justify_between()
            .w_full().h(24).px(10.0f).gap(12.0f).rounded(2.0f).cursor_pointer()
            .hover_bg(pal.bg_selected)
            .on_click([fn = std::move(fn)](ClickEvent&, Window& w) { fn(w); })
            .child(text(prefix + label).size(11.5f).color(checked ? pal.accent : pal.text))
            .child(text(shortcut).size(10.5f).tabular_nums().color(pal.text_dim));
    };

    auto divider = [&]() { return div().w_full().h(1).my(2.0f).bg(pal.border_hairline); };

    const float anchor_x = 88.0f + static_cast<float>(st.open_menu) * 44.0f;
    auto card = div().id("dropdown-menu").role(Role::Menu).absolute().left(anchor_x).top(32.0f)
        .clamp_to_parent(true).w(268).p(4.0f).gap(1.0f).rounded(3.0f)
        .bg(pal.bg_panel).border_1(pal.border_control).shadow_lg()
        .on_mouse_down([](MouseDownEvent& ev) { ev.handled = true; });

    if (st.open_menu == 0) {
        card.child(item("m-new",    "New Canvas...",            "file::new_dialog"))
            .child(item("m-open",   "Open...",                  "file::open"))
            .child(divider())
            .child(item("m-save",   "Save",                     "file::save"))
            .child(item("m-saveas", "Save As...",               "file::save_as"))
            .child(item("m-exp",    "Export...",                "file::export_options"))
            .child(divider())
            .child(item("m-impbr",  "Import Brush (.sut/.abr)", "brush::import"))
            .child(divider());

        if (!st.settings.recent_files.empty()) {
            const int max_r = std::min(10, static_cast<int>(st.settings.recent_files.size()));
            for (int i = 0; i < max_r; ++i) {
                const std::string p = st.settings.recent_files[static_cast<size_t>(i)];
                std::string fname = std::filesystem::path(p).filename().string();
                if (fname.empty()) fname = p;
                card.child(
                    div().id("m-rec-" + std::to_string(i)).role(Role::MenuItem)
                        .flex().flex_row().items_center().justify_between()
                        .w_full().h(23).px(10.0f).rounded(2.0f).cursor_pointer()
                        .hover_bg(pal.bg_selected)
                        .child(text(std::to_string(i + 1) + ". " + fname).size(11.3f).color(pal.text_muted))
                        .on_click([&st, p](ClickEvent&, Window& w) {
                            st.open_menu = -1;
                            if (auto tab = open_document_file(st.next_doc_id++, p)) {
                                st.adopt_opened_tab(std::move(tab));
                                st.settings.push_recent(p);
                                save_studio_settings(st.settings);
                                st.status_message = "Opened " + p;
                            } else {
                                st.settings.remove_recent(p);
                                save_studio_settings(st.settings);
                                st.status_message = "Removed missing recent file: " + p;
                            }
                            w.notify();
                        })
                );
            }
            card.child(divider());
        }

        card.child(item("m-close",  "Close Tab",                "file::close_tab"))
            .child(item("m-quit",   "Quit",                     "app::quit"));
    } else if (st.open_menu == 1) {
        card.child(item("m-undo",   "Undo",                     "edit::undo"))
            .child(item("m-redo",   "Redo",                     "edit::redo"))
            .child(divider())
            .child(item("m-cut",    "Cut Selection",            "edit::cut"))
            .child(item("m-copy",   "Copy Selection",           "edit::copy"))
            .child(item("m-paste",  "Paste to New Layer",       "edit::paste"))
            .child(item("m-fill",   "Fill Selection",           "select::fill"))
            .child(item("m-clr",    "Clear Layer",              "edit::clear_layer"))
            .child(divider())
            .child(item("m-xf",     "Free Transform",           "edit::transform"))
            .child(item("m-csz",    "Canvas Size...",           "edit::canvas_size"))
            .child(item("m-ires",   "Image Resolution...",      "edit::image_resolution"))
            .child(item("m-ecrp",   "Crop to Selection",        "select::crop"))
            .child(divider())
            .child(item("m-rcw",    "Rotate Canvas 90 CW",      "edit::rot_90_cw"))
            .child(item("m-r180",   "Rotate Canvas 180",        "edit::rot_180"))
            .child(item("m-rccw",   "Rotate Canvas 90 CCW",     "edit::rot_90_ccw"))
            .child(item("m-flch",   "Flip Canvas Horizontal",   "edit::flip_canvas_h"))
            .child(item("m-flcv",   "Flip Canvas Vertical",     "edit::flip_canvas_v"))
            .child(divider())
            .child(item("m-prefs",  "Preferences...",           "app::preferences"));
    } else if (st.open_menu == 2) {
        card.child(item("m-sall",   "Select All",               "select::all"))
            .child(item("m-sdes",   "Deselect",                 "select::deselect"))
            .child(item("m-sinv",   "Invert Selection",         "select::invert"))
            .child(divider())
            .child(item("m-sexp",   "Expand (+2 px)",           "select::expand"))
            .child(item("m-scnt",   "Contract (-2 px)",         "select::contract"))
            .child(item("m-sfth",   "Feather (4 px)",           "select::feather"))
            .child(item("m-sfil",   "Fill Selection",           "select::fill"))
            .child(divider())
            .child(item("m-scrp",   "Crop to Selection",        "select::crop"));
    } else if (st.open_menu == 3) {
        const bool is_clip  = act_layer && act_layer->clipped;
        const bool is_ref   = cur && act_idx >= 0 && cur->doc.layerReference(act_idx);
        const bool is_lock  = cur && act_idx >= 0 && cur->doc.layerLocked(act_idx);
        const bool is_alock = cur && act_idx >= 0 && cur->doc.layerAlphaLock(act_idx);
        const bool has_mask = cur && act_idx >= 0 && cur->doc.layerHasMask(act_idx);
        const bool mask_on  = has_mask && cur->doc.layerMaskEnabled(act_idx);

        card.child(item("m-ladd",    "New Raster Layer",                "layer::add"))
            .child(item("m-lfld",    "New Folder",                      "layer::add_folder"))
            .child(item("m-ladj-hs", "New Hue/Saturation Layer...",     "layer::add_correction"))
            .child(item("m-ladj-bc", "New Brightness/Contrast Layer...", "layer::add_correction_bc"))
            .child(item("m-ladj-lv", "New Level Correction Layer...",   "layer::add_correction_lvl"))
            .child(item("m-ladj-iv", "New Invert Layer",                "layer::add_correction_inv"))
            .child(divider())
            .child(item("m-ldup",    "Duplicate Layer",                 "layer::duplicate"))
            .child(item("m-lmrg",    "Merge Down",                      "layer::merge_down"))
            .child(item("m-lmv",     "Merge Visible",                   "layer::merge_visible"))
            .child(item("m-lflt",    "Flatten Image",                   "layer::flatten"))
            .child(divider())
            .child(check_item("m-lclp",  "Clip to Layer Below",     is_clip,  [](Window& w) { w.dispatch_action("layer::toggle_clip"); },       "layer::toggle_clip"))
            .child(check_item("m-lref",  "Reference Layer",         is_ref,   [](Window& w) { w.dispatch_action("layer::toggle_reference"); },  "layer::toggle_reference"))
            .child(check_item("m-llck",  "Lock Layer",              is_lock,  [](Window& w) { w.dispatch_action("layer::toggle_lock"); },       "layer::toggle_lock"))
            .child(check_item("m-lalck", "Lock Transparent Pixels", is_alock, [](Window& w) { w.dispatch_action("layer::toggle_alpha_lock"); }, "layer::toggle_alpha_lock"))
            .child(divider())
            .child(item("m-mcrt",    "Create Layer Mask",               "layer::create_mask"))
            .child(item("m-mapl",    "Apply Layer Mask",                "layer::apply_mask"))
            .child(item("m-minv",    "Invert Layer Mask",               "layer::invert_mask"))
            .child(check_item("m-menb",  "Enable Layer Mask",       mask_on,  [](Window& w) { w.dispatch_action("layer::toggle_mask_enabled"); }, "layer::toggle_mask_enabled"))
            .child(item("m-mdel",    "Delete Layer Mask",               "layer::delete_mask"))
            .child(divider())
            .child(item("m-ldel",    "Delete Layer",                    "layer::delete"));
    } else if (st.open_menu == 4) {
        card.child(item("m-blur",   "Gaussian Blur...",         "filter::gaussian_blur"));
    } else if (st.open_menu == 5) {
        card.child(item("m-zmin",   "Zoom In",                  "view::zoom_in"))
            .child(item("m-zmout",  "Zoom Out",                 "view::zoom_out"))
            .child(item("m-vfit",   "Fit to Window",            "view::fit"))
            .child(item("m-v100",   "Actual Size (100%)",       "view::actual_size"))
            .child(item("m-v200",   "Zoom 200%",                "view::zoom_200"))
            .child(item("m-vrst",   "Reset Display",            "view::reset_display"))
            .child(divider())
            .child(item("m-rotl",   "Rotate View Left (-15)",   "view::rotate_left"))
            .child(item("m-rotr",   "Rotate View Right (+15)",  "view::rotate_right"))
            .child(item("m-rot90",  "Rotate View 90",           "view::rotate_90"))
            .child(item("m-rot180", "Rotate View 180",          "view::rotate_180"))
            .child(item("m-rotrst", "Reset Rotation",           "view::reset_rotation"))
            .child(divider())
            .child(check_item("m-fliph", "Flip View Horizontal", cur && cur->view_flipped_h,
                              [](Window& w) { w.dispatch_action("view::flip_h"); }, "view::flip_h"))
            .child(check_item("m-flipv", "Flip View Vertical",   cur && cur->view_flipped_v,
                              [](Window& w) { w.dispatch_action("view::flip_v"); }, "view::flip_v"))
            .child(divider())
            .child(item("m-theme",  "Toggle Dark/Light Theme",  "view::toggle_theme"));
    } else if (st.open_menu == 6) {
        auto& s = st.settings;
        auto toggle_dock = [&](const char* pid) {
            return [&st, pid](Window& w) {
                st.dock_layout.toggle_panel(pid);
                st.settings.dock_layout_json = st.dock_layout.to_json();
                save_studio_settings(st.settings);
                w.notify();
            };
        };
        card.child(item("m-wnext",  "Next Document Tab",        "window::next_tab"))
            .child(item("m-wprev",  "Previous Document Tab",    "window::prev_tab"))
            .child(divider())
            .child(check_item("m-wsub",   "Sub Tool",       st.dock_layout.is_visible(dock::panel_id::kSubTools),     toggle_dock(dock::panel_id::kSubTools)))
            .child(check_item("m-wprop",  "Tool Property",  st.dock_layout.is_visible(dock::panel_id::kToolProperty), toggle_dock(dock::panel_id::kToolProperty)))
            .child(check_item("m-wbsz",   "Brush Size",     st.dock_layout.is_visible(dock::panel_id::kBrushSize),    toggle_dock(dock::panel_id::kBrushSize)))
            .child(check_item("m-wnav",   "Navigator",      st.dock_layout.is_visible(dock::panel_id::kNavigator),    toggle_dock(dock::panel_id::kNavigator)))
            .child(check_item("m-wcol",   "Color",          st.dock_layout.is_visible(dock::panel_id::kColor),        toggle_dock(dock::panel_id::kColor)))
            .child(check_item("m-wlay",   "Layers",         st.dock_layout.is_visible(dock::panel_id::kLayers),       toggle_dock(dock::panel_id::kLayers)))
            .child(divider())
            .child(check_item("m-wsbar",  "Status Bar",     s.show_status_bar, [&st](Window& w) {
                st.settings.show_status_bar = !st.settings.show_status_bar;
                save_studio_settings(st.settings);
                w.notify();
            }))
            .child(divider())
            .child(
                div().id("m-wrst").role(Role::MenuItem).tab_stop(true)
                    .flex().flex_row().items_center().w_full().h(25).px(10.0f).rounded(2.0f).cursor_pointer()
                    .hover_bg(pal.bg_selected)
                    .child(text("Reset Workspace Layout").size(11.8f).color(pal.text))
                    .on_click([&st](ClickEvent&, Window& w) {
                        st.open_menu = -1;
                        st.settings.reset_workspace_layout();
                        st.dock_layout.reset_default();
                        st.settings.dock_layout_json = st.dock_layout.to_json();
                        save_studio_settings(st.settings);
                        w.notify();
                    })
            );
    }

    return deferred(
        div().inset_0().on_dismiss(dismiss)
            .on_mouse_down([dismiss](MouseDownEvent& ev) { ev.handled = true; dismiss(); })
            .child(std::move(card))
    ).into_any();
}

} // namespace prisma::desktop::panels
