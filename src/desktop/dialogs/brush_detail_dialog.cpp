#include "dialogs/modal_host.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace prisma::desktop::dialogs {

using namespace prismaui;
using namespace prisma::desktop::widgets;

void build_brush_detail_dialog(Div& card, StudioAppState& st,
                               const StudioPalette& pal, Window& win,
                               const std::function<void()>& dismiss) {
    auto& dlg = st.dialogs;
    auto& bp = st.current_preset();
    auto& vis = bp.visibility;

    auto chip = [&](const char* id, const char* label, bool active, std::function<void(Window&)> fn) {
        return build_chip_button(id, label, active, pal, std::move(fn));
    };

    // Eye-toggle pin button linking any of the 15 pinnable rows directly to the Tool Property dock
    auto eye_pin = [&](const char* id, bool* flag) {
        const bool on = *flag;
        std::string_view ico = st.icons.get(on ? "eye" : "eye-off");
        auto b = div().id(id).size(22).rounded(2.0f).flex_shrink(0.0f)
            .flex().flex_row().items_center().justify_center().cursor_pointer()
            .bg(on ? pal.bg_selected : pal.bg_control)
            .border_1(on ? pal.accent_muted : pal.border_hairline)
            .hover_bg(on ? pal.bg_selected : pal.bg_hover)
            .on_click([&st, flag](ClickEvent&, Window& w) {
                *flag = !(*flag);
                st.save_brushes();
                w.notify();
            });
        if (!ico.empty()) {
            b.child(svg_string(std::string("ico-") + id, ico).size(12.0f).tint(on ? pal.accent : pal.text_dim));
        } else {
            b.child(text(on ? "V" : "-").size(9.5f).color(on ? pal.accent : pal.text_dim));
        }
        return b;
    };

    auto pinned_row = [&](const char* pin_id, bool* pin_flag, ElementPtr control) {
        return div().flex().flex_row().w_full().items_center().gap(5.0f)
            .child(eye_pin(pin_id, pin_flag))
            .child(div().flex_1().child(std::move(control)));
    };

    st.brush_previews.sync_active_previews(win.gpu(), bp, pack_rgba8(st.primary_color), pack_rgba8(st.secondary_color));
    dlg.scratchpad.sync_gpu(win.gpu());

    card.child(modal_header(("Sub Tool Detail — " + bp.name).c_str(), pal, dismiss, &dlg, &win, 740.0f));

    // Top live real-engine preview strip: split light/dark StrokeBanner + 120x64 TipDab stamp preview
    card.child(
        div().flex().flex_row().w_full().px(10.0f).py(7.0f).gap(8.0f).items_center()
            .bg(pal.bg_chrome).border_b(1.0f, pal.border_hairline)
            .child(div().flex_1().child(engine_stroke_banner(st.brush_previews.banner_tex, bp.name, 58.0f, pal)))
            .child(engine_tip_dab_box(st.brush_previews.dab_tex, 110.0f, 58.0f, pal))
    );

    static constexpr const char* kCategories[14] = {
        "Brush Size",
        "Ink",
        "Color Jitter",
        "Anti-aliasing",
        "Brush Tip",
        "Spraying Effect",
        "Stroke",
        "Texture",
        "2 - Brush Shape",
        "Watercolor Edge",
        "Erase",
        "Correction",
        "Starting & Ending",
        "Anti-overflow"
    };

    auto sidebar = div().flex().flex_col().w(148).py(5.0f).px(5.0f).gap(1.5f)
        .bg(pal.bg_chrome).border_r(1.0f, pal.border_hairline);
    for (int i = 0; i < 14; ++i) {
        const bool sel = (dlg.detail_tab == i);
        sidebar.child(
            div().id("std-cat-" + std::to_string(i)).w_full().h(23).px(7.0f).rounded(2.0f)
                .flex().flex_row().items_center().cursor_pointer()
                .bg(sel ? pal.bg_selected : Color::transparent())
                .border(1.0f, sel ? pal.accent_muted : Color::transparent())
                .hover_bg(sel ? pal.bg_selected : pal.bg_hover)
                .child(text(kCategories[i]).size(11.0f).color(sel ? pal.accent : pal.text_muted))
                .on_click([&, i](ClickEvent&, Window& w) {
                    dlg.detail_tab = i;
                    dlg.detail_scroll_y = 0.0f;
                    w.notify();
                })
        );
    }

    auto body = div().id("std-detail-scroll").flex().flex_col().w_full().h(276).p(10.0f).gap(6.0f)
        .overflow_y_scroll().scroll_y(dlg.detail_scroll_y)
        .on_layout([&dlg](Rect b, float content_h) {
            dlg.detail_max_scroll = std::max(0.0f, content_h - b.h);
            dlg.detail_scroll_y = std::clamp(dlg.detail_scroll_y, 0.0f, dlg.detail_max_scroll);
        })
        .on_mouse_wheel([&dlg](MouseWheelEvent& ev) {
            dlg.detail_scroll_y = std::clamp(dlg.detail_scroll_y - ev.delta_y * 34.0f, 0.0f, dlg.detail_max_scroll);
            ev.handled = true;
        });

    switch (dlg.detail_tab) {
    case 0: { // Brush Size & Size Dynamics
        body.child(pinned_row("pin-size", &vis.size, scrub_bar({
            .id = "std-size", .label = "Brush Size", .suffix = " px",
            .value = bp.size_px, .min_value = 1.0f, .max_value = 400.0f, .step = 1.0f, .decimals = 0, .height = 23.0f,
            .on_change = [&](float v) { bp.size_px = v; win.notify(); }
        }, pal)));
        body.child(pinned_row("pin-minsz", &vis.min_size, scrub_bar({
            .id = "std-minsz", .label = "Minimum Size (Full Lift)", .suffix = "%",
            .value = bp.pressure_size_min * 100.0f, .min_value = 0.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 22.0f,
            .on_change = [&](float v) { bp.pressure_size_min = v * 0.01f; win.notify(); }
        }, pal)));
        body.child(
            div().flex().flex_row().w_full().items_center().gap(5.0f).flex_wrap()
                .child(eye_pin("pin-psz", &vis.pressure_size))
                .child(chip("std-psz", "Pen Pressure", bp.pressure_size, [&](Window& w) { bp.pressure_size = !bp.pressure_size; w.notify(); }))
                .child(chip("std-ssz", "Velocity",     bp.speed_size,    [&](Window& w) { bp.speed_size = !bp.speed_size; w.notify(); }))
                .child(chip("std-tsz", "Pen Tilt",     bp.tilt_size,     [&](Window& w) { bp.tilt_size = !bp.tilt_size; w.notify(); }))
                .child(chip("std-1px", "At Least 1 Pixel", bp.at_least_one_pixel, [&](Window& w) { bp.at_least_one_pixel = !bp.at_least_one_pixel; w.notify(); }))
        );
        body.child(scrub_bar({
            .id = "std-szjit", .label = "Random Size Jitter", .suffix = "%",
            .value = bp.size_jitter * 100.0f, .min_value = 0.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 22.0f,
            .on_change = [&](float v) { bp.size_jitter = v * 0.01f; win.notify(); }
        }, pal));
        if (bp.pressure_size) {
            body.child(
                div().flex().flex_row().w_full().items_center().justify_between()
                    .child(text("Size Pressure Response Curve").size(10.5f).color(pal.text_dim))
                    .child(chip("std-szcrv-rst", "Reset Linear", false, [&](Window& w) {
                        bp.pressure_size_curve = prisma::Curve{}; w.notify();
                    }))
            );
            body.child(pressure_curve({
                .id = "std-size-curve", .curve = &bp.pressure_size_curve, .height = 112.0f, .on_change = [&]() {}
            }, pal));
        }
        break;
    }
    case 1: { // Ink, Blend Mode & Wet Color Mixing
        body.child(pinned_row("pin-op", &vis.opacity, scrub_bar({
            .id = "std-op", .label = "Opacity", .suffix = "%",
            .value = bp.opacity * 100.0f, .min_value = 1.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 23.0f, .show_checkerboard = true,
            .on_change = [&](float v) { bp.opacity = v * 0.01f; win.notify(); }
        }, pal)));
        body.child(
            div().flex().flex_row().w_full().items_center().gap(5.0f).flex_wrap()
                .child(eye_pin("pin-pop", &vis.pressure_opacity))
                .child(chip("std-pop", "Opacity Pressure", bp.pressure_opacity, [&](Window& w) { bp.pressure_opacity = !bp.pressure_opacity; w.notify(); }))
                .child(chip("std-sop", "Opacity Velocity", bp.speed_opacity,    [&](Window& w) { bp.speed_opacity = !bp.speed_opacity; w.notify(); }))
        );
        if (bp.pressure_opacity) {
            body.child(scrub_bar({
                .id = "std-minop", .label = "Min Opacity", .suffix = "%",
                .value = bp.pressure_opacity_min * 100.0f, .min_value = 0.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 21.0f,
                .on_change = [&](float v) { bp.pressure_opacity_min = v * 0.01f; win.notify(); }
            }, pal));
            body.child(pressure_curve({
                .id = "std-opacity-curve", .curve = &bp.pressure_opacity_curve, .height = 96.0f, .on_change = [&]() {}
            }, pal));
        }
        body.child(scrub_bar({
            .id = "std-opjit", .label = "Random Opacity Jitter", .suffix = "%",
            .value = bp.opacity_jitter * 100.0f, .min_value = 0.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 21.0f,
            .on_change = [&](float v) { bp.opacity_jitter = v * 0.01f; win.notify(); }
        }, pal));
        body.child(pinned_row("pin-flow", &vis.flow, scrub_bar({
            .id = "std-fl", .label = "Brush Density / Flow", .suffix = "%",
            .value = bp.flow * 100.0f, .min_value = 1.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 22.0f,
            .on_change = [&](float v) { bp.flow = v * 0.01f; win.notify(); }
        }, pal)));

        static constexpr std::pair<prisma::BlendMode, const char*> kInkBlends[] = {
            {prisma::BlendMode::Normal,     "Normal"},
            {prisma::BlendMode::Multiply,   "Multiply"},
            {prisma::BlendMode::Screen,     "Screen"},
            {prisma::BlendMode::Overlay,    "Overlay"},
            {prisma::BlendMode::Darken,     "Darken"},
            {prisma::BlendMode::Lighten,    "Lighten"},
            {prisma::BlendMode::ColorDodge, "Dodge"},
            {prisma::BlendMode::LinearBurn, "Lin Burn"}
        };
        auto bm_row = div().flex().flex_row().w_full().gap(3.0f).flex_wrap();
        for (const auto& [bm, lbl] : kInkBlends) {
            std::string bid = std::string("std-ibm-") + lbl;
            bm_row.child(chip(bid.c_str(), lbl, bp.blend_mode == bm, [&, bm](Window& w) {
                bp.blend_mode = bm; w.notify();
            }));
        }
        body.child(std::move(bm_row));

        body.child(
            div().flex().flex_row().gap(4.0f).flex_wrap().pt(2.0f)
                .child(chip("std-cm",  "Color Mixing", bp.color_mixing,        [&](Window& w) { bp.color_mixing = !bp.color_mixing; w.notify(); }))
                .child(chip("std-cm0", "Blend",        bp.color_mixing_mode == 0, [&](Window& w) { bp.color_mixing_mode = 0; w.notify(); }))
                .child(chip("std-cm1", "Running",      bp.color_mixing_mode == 1, [&](Window& w) { bp.color_mixing_mode = 1; w.notify(); }))
                .child(chip("std-cm2", "Smear",        bp.color_mixing_mode == 2, [&](Window& w) { bp.color_mixing_mode = 2; w.notify(); }))
                .child(chip("std-okl", "Perceptual", bp.perceptual_mixing,  [&](Window& w) { bp.perceptual_mixing = !bp.perceptual_mixing; w.notify(); }))
        );
        if (bp.color_mixing) {
            body.child(scrub_bar({
                .id = "std-amt", .label = "Amount of Paint", .suffix = "%",
                .value = bp.amount_of_paint * 100.0f, .min_value = 0.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 21.0f,
                .on_change = [&](float v) { bp.amount_of_paint = v * 0.01f; win.notify(); }
            }, pal));
            body.child(scrub_bar({
                .id = "std-den", .label = "Density of Paint", .suffix = "%",
                .value = bp.density_of_paint * 100.0f, .min_value = 0.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 21.0f,
                .on_change = [&](float v) { bp.density_of_paint = v * 0.01f; win.notify(); }
            }, pal));
            body.child(scrub_bar({
                .id = "std-str", .label = "Color Stretch", .suffix = "%",
                .value = bp.color_stretch * 100.0f, .min_value = 0.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 21.0f,
                .on_change = [&](float v) { bp.color_stretch = v * 0.01f; win.notify(); }
            }, pal));
        }
        break;
    }
    case 2: { // Color Jitter (Per-Dab & Per-Stroke)
        body.child(chip("std-cj", "Change Brush Tip Color (Per Dab)", bp.color_jitter_per_dab,
                        [&](Window& w) { bp.color_jitter_per_dab = !bp.color_jitter_per_dab; w.notify(); }));
        body.child(scrub_bar({
            .id = "std-jh", .label = "Dab Hue Jitter", .suffix = "%",
            .value = bp.jitter_hue * 100.0f, .min_value = 0.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 21.0f,
            .on_change = [&](float v) { bp.jitter_hue = v * 0.01f; win.notify(); }
        }, pal));
        body.child(scrub_bar({
            .id = "std-js", .label = "Dab Saturation Jitter", .suffix = "%",
            .value = bp.jitter_sat * 100.0f, .min_value = 0.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 21.0f,
            .on_change = [&](float v) { bp.jitter_sat = v * 0.01f; win.notify(); }
        }, pal));
        body.child(scrub_bar({
            .id = "std-jl", .label = "Dab Luminosity Jitter", .suffix = "%",
            .value = bp.jitter_lum * 100.0f, .min_value = 0.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 21.0f,
            .on_change = [&](float v) { bp.jitter_lum = v * 0.01f; win.notify(); }
        }, pal));
        body.child(scrub_bar({
            .id = "std-jsub", .label = "Dab Blend with Sub Color", .suffix = "%",
            .value = bp.jitter_sub * 100.0f, .min_value = 0.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 21.0f,
            .on_change = [&](float v) { bp.jitter_sub = v * 0.01f; win.notify(); }
        }, pal));

        body.child(div().w_full().h(1).my(2.0f).bg(pal.border_hairline));
        body.child(chip("std-scj", "Randomize Per Stroke", bp.color_jitter_per_stroke,
                        [&](Window& w) { bp.color_jitter_per_stroke = !bp.color_jitter_per_stroke; w.notify(); }));
        body.child(scrub_bar({
            .id = "std-sjh", .label = "Stroke Hue Jitter", .suffix = "%",
            .value = bp.stroke_jitter_hue * 100.0f, .min_value = 0.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 21.0f,
            .on_change = [&](float v) { bp.stroke_jitter_hue = v * 0.01f; win.notify(); }
        }, pal));
        body.child(scrub_bar({
            .id = "std-sjs", .label = "Stroke Saturation Jitter", .suffix = "%",
            .value = bp.stroke_jitter_sat * 100.0f, .min_value = 0.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 21.0f,
            .on_change = [&](float v) { bp.stroke_jitter_sat = v * 0.01f; win.notify(); }
        }, pal));
        body.child(scrub_bar({
            .id = "std-sjl", .label = "Stroke Luminosity Jitter", .suffix = "%",
            .value = bp.stroke_jitter_lum * 100.0f, .min_value = 0.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 21.0f,
            .on_change = [&](float v) { bp.stroke_jitter_lum = v * 0.01f; win.notify(); }
        }, pal));
        body.child(scrub_bar({
            .id = "std-sjsub", .label = "Stroke Sub Color Mix", .suffix = "%",
            .value = bp.stroke_jitter_sub * 100.0f, .min_value = 0.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 21.0f,
            .on_change = [&](float v) { bp.stroke_jitter_sub = v * 0.01f; win.notify(); }
        }, pal));
        break;
    }
    case 3: { // Anti-aliasing
        body.child(text("Rim Edge Smoothing Band").size(11.0f).color(pal.text_muted));
        body.child(pinned_row("pin-aa", &vis.antialias,
            antialias_strip("std-aa", bp.antialias, pal, [&](int lvl) { bp.antialias = lvl; win.notify(); })
        ));
        body.child(text("None produces crisp 1-bit pixel art edges; Strong applies a 2.5 px optical AA band independent of brush radius.").size(10.5f).color(pal.text_dim));
        break;
    }
    case 4: { // Brush Tip (Material Grid Picker + Geometry + Angle Dynamics)
        auto tip_hdr = div().flex().flex_row().w_full().items_center().justify_between()
            .child(text("Tip Shape Material").size(11.0f).color(pal.text_muted))
            .child(chip("std-load-tip", "Load PNG Tip...", false, [&](Window& w) {
                FileDialogOptions fopts{};
                fopts.title = "Load Custom Brush Tip (PNG)";
                fopts.filters = {{"PNG Image", "*.png"}};
                const auto files = w.open_files_dialog(fopts);
                if (!files.empty()) {
                    prisma::TipMask loaded{};
                    if (load_tip_mask_from_png_file(files.front(), loaded)) {
                        bp.tip = std::move(loaded);
                        bp.tip_id = "custom:" + bp.id;
                        st.save_brushes();
                        w.notify();
                    }
                }
            }));
        body.child(std::move(tip_hdr));

        auto tip_grid = div().grid_cols(4).w_full().gap(4.0f);
        for (const auto& entry : builtin_brush_tips()) {
            const bool sel = (bp.tip_id == entry.id);
            const std::string tid = entry.id;
            tip_grid.child(
                div().id("tip-pick-" + tid).p(3.0f).gap(2.0f).rounded(2.0f).cursor_pointer()
                    .flex().flex_col().items_center()
                    .bg(sel ? pal.bg_selected : pal.bg_control)
                    .border_1(sel ? pal.accent : pal.border_hairline)
                    .hover_bg(sel ? pal.bg_selected : pal.bg_hover)
                    .child(img_rgba8("tip-thumb-" + tid, entry.preview_w, entry.preview_h, entry.preview_rgba8)
                               .size(34.0f, 34.0f).fit_contain().rounded(2.0f))
                    .child(text(entry.display_name).size(9.5f).color(sel ? pal.accent : pal.text_muted))
                    .on_click([&, tid](ClickEvent&, Window& w) {
                        bp.tip_id = tid;
                        resolve_preset_materials(bp);
                        w.notify();
                    })
            );
        }
        body.child(std::move(tip_grid));
        if (bp.tip.valid() && bp.tip_id.rfind("custom:", 0) == 0) {
            body.child(text("Custom Bitmap Tip Active (" + std::to_string(bp.tip.width) + "x" +
                            std::to_string(bp.tip.height) + " px)").size(10.5f).color(pal.accent));
        }

        body.child(pinned_row("pin-hard", &vis.hardness, scrub_bar({
            .id = "std-hard", .label = "Hardness", .suffix = "%",
            .value = bp.hardness * 100.0f, .min_value = 0.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 22.0f,
            .on_change = [&](float v) { bp.hardness = v * 0.01f; win.notify(); }
        }, pal)));
        body.child(scrub_bar({
            .id = "std-thick", .label = "Thickness", .suffix = "%",
            .value = bp.thickness * 100.0f, .min_value = 5.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 22.0f,
            .on_change = [&](float v) { bp.thickness = v * 0.01f; win.notify(); }
        }, pal));
        body.child(
            div().flex().flex_row().w_full().gap(4.0f).items_center().flex_wrap()
                .child(text("Squeeze:").size(10.5f).color(pal.text_dim))
                .child(chip("std-td0", "Horizontal", bp.thickness_direction == 0, [&](Window& w) { bp.thickness_direction = 0; w.notify(); }))
                .child(chip("std-td1", "Vertical",   bp.thickness_direction == 1, [&](Window& w) { bp.thickness_direction = 1; w.notify(); }))
                .child(text("Flip H:").size(10.5f).color(pal.text_dim))
                .child(chip("std-fh0", "Off", bp.flip_horizontal == 0, [&](Window& w) { bp.flip_horizontal = 0; w.notify(); }))
                .child(chip("std-fh1", "Rnd", bp.flip_horizontal == 1, [&](Window& w) { bp.flip_horizontal = 1; w.notify(); }))
                .child(chip("std-fh2", "Alt", bp.flip_horizontal == 2, [&](Window& w) { bp.flip_horizontal = 2; w.notify(); }))
                .child(text("Flip V:").size(10.5f).color(pal.text_dim))
                .child(chip("std-fv0", "Off", bp.flip_vertical == 0, [&](Window& w) { bp.flip_vertical = 0; w.notify(); }))
                .child(chip("std-fv1", "Rnd", bp.flip_vertical == 1, [&](Window& w) { bp.flip_vertical = 1; w.notify(); }))
                .child(chip("std-fv2", "Alt", bp.flip_vertical == 2, [&](Window& w) { bp.flip_vertical = 2; w.notify(); }))
        );
        body.child(pinned_row("pin-ang", &vis.angle, scrub_bar({
            .id = "std-ang", .label = "Angle", .suffix = " deg",
            .value = bp.angle * 360.0f, .min_value = 0.0f, .max_value = 360.0f, .step = 1.0f, .decimals = 0, .height = 22.0f,
            .on_change = [&](float v) { bp.angle = v / 360.0f; win.notify(); }
        }, pal)));
        body.child(
            div().flex().flex_row().w_full().gap(4.0f).flex_wrap()
                .child(chip("std-adir",  "Direction of Line", bp.angle_follow_direction, [&](Window& w) { bp.angle_follow_direction = !bp.angle_follow_direction; w.notify(); }))
                .child(chip("std-atilt", "Pen Tilt",          bp.angle_tilt,             [&](Window& w) { bp.angle_tilt = !bp.angle_tilt; w.notify(); }))
        );
        body.child(scrub_bar({
            .id = "std-ajit", .label = "Random Angle Jitter", .suffix = "%",
            .value = bp.angle_jitter * 100.0f, .min_value = 0.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 21.0f,
            .on_change = [&](float v) { bp.angle_jitter = v * 0.01f; win.notify(); }
        }, pal));
        break;
    }
    case 5: { // Spraying Effect & Scatter
        body.child(
            div().flex().flex_row().w_full().gap(4.0f).flex_wrap()
                .child(chip("std-spr", "Enable Spraying Effect", bp.spraying_enabled,
                            [&](Window& w) { bp.spraying_enabled = !bp.spraying_enabled; w.notify(); }))
                .child(chip("std-pslnk", "Link Particle to Brush Size", bp.particle_size_link_brush,
                            [&](Window& w) { bp.particle_size_link_brush = !bp.particle_size_link_brush; w.notify(); }))
                .child(chip("std-prnd", "Random Particle Direction", bp.particle_direction_random,
                            [&](Window& w) { bp.particle_direction_random = !bp.particle_direction_random; w.notify(); }))
        );
        body.child(scrub_bar({
            .id = "std-psz-px", .label = "Particle Size", .suffix = " px",
            .value = bp.particle_size, .min_value = 1.0f, .max_value = 80.0f, .step = 1.0f, .decimals = 0, .height = 22.0f,
            .on_change = [&](float v) { bp.particle_size = v; win.notify(); }
        }, pal));
        body.child(scrub_bar({
            .id = "std-pden", .label = "Particle Density", .suffix = "",
            .value = static_cast<float>(bp.particle_density), .min_value = 1.0f, .max_value = 12.0f, .step = 1.0f, .decimals = 0, .height = 22.0f,
            .on_change = [&](float v) { bp.particle_density = static_cast<int>(std::lround(v)); win.notify(); }
        }, pal));
        body.child(scrub_bar({
            .id = "std-pdev", .label = "Spray Deviation", .suffix = "%",
            .value = bp.spray_deviation * 100.0f, .min_value = 0.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 22.0f,
            .on_change = [&](float v) { bp.spray_deviation = v * 0.01f; win.notify(); }
        }, pal));

        body.child(div().w_full().h(1).my(2.0f).bg(pal.border_hairline));
        body.child(pinned_row("pin-scat", &vis.scatter, scrub_bar({
            .id = "std-sc", .label = "Position Scatter", .suffix = "%",
            .value = bp.scatter * 100.0f, .min_value = 0.0f, .max_value = 200.0f, .step = 1.0f, .decimals = 0, .height = 22.0f,
            .on_change = [&](float v) { bp.scatter = v * 0.01f; win.notify(); }
        }, pal)));
        body.child(chip("std-pscat", "Pen Pressure -> Scatter", bp.pressure_scatter,
                        [&](Window& w) { bp.pressure_scatter = !bp.pressure_scatter; w.notify(); }));
        body.child(scrub_bar({
            .id = "std-scjit", .label = "Scatter Random Jitter", .suffix = "%",
            .value = bp.scatter_jitter * 100.0f, .min_value = 0.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 21.0f,
            .on_change = [&](float v) { bp.scatter_jitter = v * 0.01f; win.notify(); }
        }, pal));
        break;
    }
    case 6: { // Stroke (Gap, Spline, Wash vs Build-Up)
        body.child(pinned_row("pin-sp", &vis.spacing, scrub_bar({
            .id = "std-sp", .label = "Gap / Stamp Spacing", .suffix = "%",
            .value = bp.spacing * 100.0f, .min_value = 2.0f, .max_value = 200.0f, .step = 1.0f, .decimals = 0, .height = 23.0f,
            .on_change = [&](float v) { bp.spacing = v * 0.01f; win.notify(); }
        }, pal)));
        body.child(chip("std-adjgap", "Adjust Brush Density by Gap", bp.adjust_density_by_gap,
                        [&](Window& w) { bp.adjust_density_by_gap = !bp.adjust_density_by_gap; w.notify(); }));
        body.child(
            div().flex().flex_row().w_full().items_center().gap(5.0f)
                .child(eye_pin("pin-wash", &vis.blend_tips_darken))
                .child(chip("std-buildup", "Build-Up (Per Dab)", !bp.wash_mode, [&](Window& w) { bp.wash_mode = false; w.notify(); }))
                .child(chip("std-wash",    "Wash (Uniform Ceiling)", bp.wash_mode, [&](Window& w) { bp.wash_mode = true; w.notify(); }))
        );
        body.child(
            div().flex().flex_row().w_full().items_center().gap(5.0f)
                .child(text("Spline Walk:").size(11.0f).color(pal.text_muted))
                .child(chip("std-spl1", "Centripetal Catmull-Rom", bp.spline_kind == 1, [&](Window& w) { bp.spline_kind = 1; w.notify(); }))
                .child(chip("std-spl0", "Uniform Catmull-Rom",     bp.spline_kind == 0, [&](Window& w) { bp.spline_kind = 0; w.notify(); }))
        );
        break;
    }
    case 7: { // Texture (Paper Grain Grid Picker + Modes + Tone)
        auto tex_hdr = div().flex().flex_row().w_full().items_center().justify_between()
            .child(text("Paper & Grain Texture").size(11.0f).color(pal.text_muted))
            .child(chip("std-load-tex", "Load PNG Texture...", false, [&](Window& w) {
                FileDialogOptions fopts{};
                fopts.title = "Load Custom Paper Texture (PNG)";
                fopts.filters = {{"PNG Image", "*.png"}};
                const auto files = w.open_files_dialog(fopts);
                if (!files.empty()) {
                    prisma::TextureMask loaded{};
                    if (load_texture_mask_from_png_file(files.front(), loaded)) {
                        bp.texture = std::move(loaded);
                        bp.texture_id = "custom:" + bp.id;
                        if (bp.texture_depth <= 0.01f) bp.texture_depth = 0.45f;
                        st.save_brushes();
                        w.notify();
                    }
                }
            }));
        body.child(std::move(tex_hdr));

        auto tex_grid = div().grid_cols(3).w_full().gap(4.0f);
        for (const auto& entry : builtin_brush_textures()) {
            const bool sel = (bp.texture_id == entry.id);
            const std::string xid = entry.id;
            tex_grid.child(
                div().id("tex-pick-" + xid).p(4.0f).gap(3.0f).rounded(2.0f).cursor_pointer()
                    .flex().flex_row().items_center()
                    .bg(sel ? pal.bg_selected : pal.bg_control)
                    .border_1(sel ? pal.accent : pal.border_hairline)
                    .hover_bg(sel ? pal.bg_selected : pal.bg_hover)
                    .child(img_rgba8("tex-thumb-" + xid, entry.preview_w, entry.preview_h, entry.preview_rgba8)
                               .size(28.0f, 28.0f).fit_cover().rounded(2.0f))
                    .child(text(entry.display_name).size(10.0f).color(sel ? pal.accent : pal.text_muted))
                    .on_click([&, xid](ClickEvent&, Window& w) {
                        bp.texture_id = xid;
                        if (xid != "none" && bp.texture_depth <= 0.01f) bp.texture_depth = 0.35f;
                        resolve_preset_materials(bp);
                        w.notify();
                    })
            );
        }
        body.child(std::move(tex_grid));

        body.child(scrub_bar({
            .id = "std-texd", .label = "Texture Density / Depth", .suffix = "%",
            .value = bp.texture_depth * 100.0f, .min_value = 0.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 22.0f,
            .on_change = [&](float v) { bp.texture_depth = v * 0.01f; win.notify(); }
        }, pal));
        body.child(scrub_bar({
            .id = "std-texs", .label = "Scale Ratio", .suffix = "%",
            .value = bp.texture_scale * 100.0f, .min_value = 10.0f, .max_value = 400.0f, .step = 5.0f, .decimals = 0, .height = 22.0f,
            .on_change = [&](float v) { bp.texture_scale = v * 0.01f; win.notify(); }
        }, pal));
        body.child(scrub_bar({
            .id = "std-texa", .label = "Rotation Angle", .suffix = " deg",
            .value = bp.texture_angle * 360.0f, .min_value = 0.0f, .max_value = 360.0f, .step = 1.0f, .decimals = 0, .height = 21.0f,
            .on_change = [&](float v) { bp.texture_angle = v / 360.0f; win.notify(); }
        }, pal));
        body.child(scrub_bar({
            .id = "std-texbr", .label = "Brightness", .suffix = "",
            .value = bp.texture_brightness * 100.0f, .min_value = -100.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 21.0f,
            .on_change = [&](float v) { bp.texture_brightness = v * 0.01f; win.notify(); }
        }, pal));
        body.child(scrub_bar({
            .id = "std-texct", .label = "Contrast", .suffix = "",
            .value = bp.texture_contrast * 100.0f, .min_value = -100.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 21.0f,
            .on_change = [&](float v) { bp.texture_contrast = v * 0.01f; win.notify(); }
        }, pal));
        body.child(
            div().flex().flex_row().w_full().gap(3.0f).flex_wrap()
                .child(chip("txm-0", "Normal",    bp.texture_mode == 0, [&](Window& w) { bp.texture_mode = 0; w.notify(); }))
                .child(chip("txm-1", "Multiply",  bp.texture_mode == 1, [&](Window& w) { bp.texture_mode = 1; w.notify(); }))
                .child(chip("txm-2", "Subtract",  bp.texture_mode == 2, [&](Window& w) { bp.texture_mode = 2; w.notify(); }))
                .child(chip("txm-3", "Compare",   bp.texture_mode == 3, [&](Window& w) { bp.texture_mode = 3; w.notify(); }))
                .child(chip("txm-4", "Outline",   bp.texture_mode == 4, [&](Window& w) { bp.texture_mode = 4; w.notify(); }))
                .child(chip("txm-5", "Overlay",   bp.texture_mode == 5, [&](Window& w) { bp.texture_mode = 5; w.notify(); }))
                .child(chip("txm-6", "Color dodge", bp.texture_mode == 6, [&](Window& w) { bp.texture_mode = 6; w.notify(); }))
                .child(chip("txm-7", "Color burn", bp.texture_mode == 7, [&](Window& w) { bp.texture_mode = 7; w.notify(); }))
                .child(chip("txm-8", "Hard mix",  bp.texture_mode == 8, [&](Window& w) { bp.texture_mode = 8; w.notify(); }))
                .child(chip("txm-9", "Height",    bp.texture_mode == 9, [&](Window& w) { bp.texture_mode = 9; w.notify(); }))
        );
        body.child(
            div().flex().flex_row().w_full().gap(4.0f).flex_wrap()
                .child(chip("tx-inv", "Invert Pattern", bp.texture_invert, [&](Window& w) {
                    bp.texture_invert = !bp.texture_invert;
                    resolve_preset_materials(bp);
                    w.notify();
                }))
                .child(chip("tx-emp", "Emphasize Density", bp.texture_emphasize_density, [&](Window& w) { bp.texture_emphasize_density = !bp.texture_emphasize_density; w.notify(); }))
                .child(chip("tx-plt", "Apply Each Plot",   bp.texture_apply_per_plot,    [&](Window& w) { bp.texture_apply_per_plot = !bp.texture_apply_per_plot; w.notify(); }))
        );
        break;
    }
    case 8: { // 2 - Brush Shape (Dual Brush)
        body.child(
            div().flex().flex_row().w_full().gap(4.0f).flex_wrap()
                .child(chip("std-db", "Enable 2 - Brush Shape (Dual Brush)", bp.dual_brush_enabled,
                            [&](Window& w) { bp.dual_brush_enabled = !bp.dual_brush_enabled; w.notify(); }))
                .child(chip("std-dblnk", "Link to Main Size", bp.dual_link_main_size,
                            [&](Window& w) { bp.dual_link_main_size = !bp.dual_link_main_size; w.notify(); }))
        );
        body.child(
            div().flex().flex_row().gap(3.0f).flex_wrap()
                .child(chip("db-0", "Multiply", bp.dual_brush_mode == 0, [&](Window& w) { bp.dual_brush_mode = 0; w.notify(); }))
                .child(chip("db-1", "Darken",   bp.dual_brush_mode == 1, [&](Window& w) { bp.dual_brush_mode = 1; w.notify(); }))
                .child(chip("db-2", "Subtract", bp.dual_brush_mode == 2, [&](Window& w) { bp.dual_brush_mode = 2; w.notify(); }))
                .child(chip("db-3", "Height",   bp.dual_brush_mode == 3, [&](Window& w) { bp.dual_brush_mode = 3; w.notify(); }))
                .child(chip("db-4", "Overlay",  bp.dual_brush_mode == 4, [&](Window& w) { bp.dual_brush_mode = 4; w.notify(); }))
        );
        auto dtip_grid = div().grid_cols(4).w_full().gap(3.0f);
        for (const auto& entry : builtin_brush_tips()) {
            const bool sel = (bp.dual_tip_id == entry.id);
            const std::string dtid = entry.id;
            dtip_grid.child(
                div().id("dtip-pick-" + dtid).p(2.5f).gap(2.0f).rounded(2.0f).cursor_pointer()
                    .flex().flex_col().items_center()
                    .bg(sel ? pal.bg_selected : pal.bg_control)
                    .border_1(sel ? pal.accent : pal.border_hairline)
                    .hover_bg(sel ? pal.bg_selected : pal.bg_hover)
                    .child(img_rgba8("tip-thumb-" + dtid, entry.preview_w, entry.preview_h, entry.preview_rgba8)
                               .size(28.0f, 28.0f).fit_contain().rounded(2.0f))
                    .child(text(entry.display_name).size(9.0f).color(sel ? pal.accent : pal.text_muted))
                    .on_click([&, dtid](ClickEvent&, Window& w) {
                        bp.dual_tip_id = dtid;
                        resolve_preset_materials(bp);
                        w.notify();
                    })
            );
        }
        body.child(std::move(dtip_grid));
        body.child(scrub_bar({
            .id = "std-dbsz", .label = "Dual Size", .suffix = " px",
            .value = bp.dual_brush_size, .min_value = 2.0f, .max_value = 200.0f, .step = 1.0f, .decimals = 0, .height = 21.0f,
            .on_change = [&](float v) { bp.dual_brush_size = v; win.notify(); }
        }, pal));
        body.child(scrub_bar({
            .id = "std-dbhd", .label = "Dual Hardness", .suffix = "%",
            .value = bp.dual_hardness * 100.0f, .min_value = 0.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 21.0f,
            .on_change = [&](float v) { bp.dual_hardness = v * 0.01f; win.notify(); }
        }, pal));
        body.child(scrub_bar({
            .id = "std-dbth", .label = "Dual Thickness", .suffix = "%",
            .value = bp.dual_thickness * 100.0f, .min_value = 5.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 21.0f,
            .on_change = [&](float v) { bp.dual_thickness = v * 0.01f; win.notify(); }
        }, pal));
        body.child(scrub_bar({
            .id = "std-dban", .label = "Dual Angle", .suffix = " deg",
            .value = bp.dual_angle * 360.0f, .min_value = 0.0f, .max_value = 360.0f, .step = 1.0f, .decimals = 0, .height = 21.0f,
            .on_change = [&](float v) { bp.dual_angle = v / 360.0f; win.notify(); }
        }, pal));
        body.child(scrub_bar({
            .id = "std-dbsp", .label = "Dual Spacing", .suffix = "%",
            .value = bp.dual_spacing * 100.0f, .min_value = 5.0f, .max_value = 200.0f, .step = 1.0f, .decimals = 0, .height = 21.0f,
            .on_change = [&](float v) { bp.dual_spacing = v * 0.01f; win.notify(); }
        }, pal));
        body.child(scrub_bar({
            .id = "std-dbsc", .label = "Dual Scatter", .suffix = "%",
            .value = bp.dual_scatter * 100.0f, .min_value = 0.0f, .max_value = 200.0f, .step = 1.0f, .decimals = 0, .height = 21.0f,
            .on_change = [&](float v) { bp.dual_scatter = v * 0.01f; win.notify(); }
        }, pal));
        break;
    }
    case 9: { // Watercolor Edge
        body.child(chip("std-wce", "Enable Watercolor Edge Rim", bp.watercolor_edge,
                        [&](Window& w) { bp.watercolor_edge = !bp.watercolor_edge; w.notify(); }));
        body.child(scrub_bar({
            .id = "std-wcr", .label = "Process After Brush (Range)", .suffix = " px",
            .value = bp.watercolor_range, .min_value = 1.0f, .max_value = 12.0f, .step = 0.5f, .decimals = 1, .height = 23.0f,
            .on_change = [&](float v) { bp.watercolor_range = v; win.notify(); }
        }, pal));
        body.child(scrub_bar({
            .id = "std-wco", .label = "Opacity Impact", .suffix = "%",
            .value = bp.watercolor_opacity * 100.0f, .min_value = 0.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 23.0f,
            .on_change = [&](float v) { bp.watercolor_opacity = v * 0.01f; win.notify(); }
        }, pal));
        body.child(scrub_bar({
            .id = "std-wcd", .label = "Darkness Impact", .suffix = "%",
            .value = bp.watercolor_darkness * 100.0f, .min_value = 0.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 23.0f,
            .on_change = [&](float v) { bp.watercolor_darkness = v * 0.01f; win.notify(); }
        }, pal));
        break;
    }
    case 10: { // Erase
        body.child(chip("std-iser", "Sub Tool Removes Alpha (Eraser Mode)", bp.is_eraser, [&](Window& w) {
            bp.is_eraser = !bp.is_eraser;
            st.tool = bp.is_eraser ? ActiveTool::Eraser : ActiveTool::Brush;
            w.notify();
        }));
        body.child(chip("std-eal", "Erase on All Visible Raster Layers", bp.erase_all_layers,
                        [&](Window& w) { bp.erase_all_layers = !bp.erase_all_layers; w.notify(); }));
        break;
    }
    case 11: { // Correction
        body.child(pinned_row("pin-stab", &vis.stabilizer, scrub_bar({
            .id = "std-stab", .label = "Stabilization", .suffix = "",
            .value = static_cast<float>(bp.stabilizer), .min_value = 0.0f, .max_value = 15.0f, .step = 1.0f, .decimals = 0, .height = 23.0f,
            .on_change = [&](float v) { bp.stabilizer = static_cast<int>(std::lround(v)); win.notify(); }
        }, pal)));
        body.child(
            div().flex().flex_row().w_full().items_center().gap(5.0f)
                .child(eye_pin("pin-spd", &vis.adjust_by_speed))
                .child(chip("std-abspd", "Adjust Stabilization by Speed", bp.adjust_by_speed,
                            [&](Window& w) { bp.adjust_by_speed = !bp.adjust_by_speed; w.notify(); }))
                .child(chip("std-shpang", "Sharp Angles", bp.sharp_angles,
                            [&](Window& w) { bp.sharp_angles = !bp.sharp_angles; w.notify(); }))
        );
        body.child(pinned_row("pin-taper", &vis.taper, scrub_bar({
            .id = "std-taper", .label = "Tail Taper", .suffix = "",
            .value = static_cast<float>(bp.taper), .min_value = 0.0f, .max_value = 8.0f, .step = 2.0f, .decimals = 0, .height = 23.0f,
            .on_change = [&](float v) { bp.taper = static_cast<int>(std::lround(v / 2.0f)) * 2; win.notify(); }
        }, pal)));
        body.child(chip("std-pc", "Enable Post-Correction", bp.post_correction,
                        [&](Window& w) { bp.post_correction = !bp.post_correction; w.notify(); }));
        if (bp.post_correction) {
            body.child(scrub_bar({
                .id = "std-pcstr", .label = "Post-Correction Level", .suffix = "",
                .value = static_cast<float>(bp.post_correction_strength), .min_value = 1.0f, .max_value = 5.0f, .step = 1.0f, .decimals = 0, .height = 22.0f,
                .on_change = [&](float v) { bp.post_correction_strength = static_cast<int>(std::lround(v)); win.notify(); }
            }, pal));
        }
        break;
    }
    case 12: { // Starting & Ending
        body.child(
            div().flex().flex_row().gap(4.0f).flex_wrap()
                .child(chip("se-0", "Off",            bp.start_end_target == 0, [&](Window& w) { bp.start_end_target = 0; w.notify(); }))
                .child(chip("se-1", "Brush Size",     bp.start_end_target == 1, [&](Window& w) { bp.start_end_target = 1; w.notify(); }))
                .child(chip("se-2", "Brush Density",  bp.start_end_target == 2, [&](Window& w) { bp.start_end_target = 2; w.notify(); }))
                .child(chip("se-3", "Size & Density", bp.start_end_target == 3, [&](Window& w) { bp.start_end_target = 3; w.notify(); }))
        );
        body.child(
            div().flex().flex_row().gap(4.0f).flex_wrap()
                .child(chip("se-st",  "Starting Fade", bp.start_enabled,      [&](Window& w) { bp.start_enabled = !bp.start_enabled; w.notify(); }))
                .child(chip("se-en",  "Ending Fade",   bp.end_enabled,        [&](Window& w) { bp.end_enabled = !bp.end_enabled; w.notify(); }))
                .child(chip("se-spd", "How to Specify: By Speed", bp.start_end_by_speed, [&](Window& w) { bp.start_end_by_speed = !bp.start_end_by_speed; w.notify(); }))
        );
        body.child(scrub_bar({
            .id = "std-stl", .label = "Starting Length", .suffix = " px",
            .value = bp.start_length, .min_value = 5.0f, .max_value = 250.0f, .step = 2.0f, .decimals = 0, .height = 23.0f,
            .on_change = [&](float v) { bp.start_length = v; win.notify(); }
        }, pal));
        body.child(scrub_bar({
            .id = "std-enl", .label = "Ending Length", .suffix = " px",
            .value = bp.end_length, .min_value = 5.0f, .max_value = 250.0f, .step = 2.0f, .decimals = 0, .height = 23.0f,
            .on_change = [&](float v) { bp.end_length = v; win.notify(); }
        }, pal));
        break;
    }
    case 13:
    default: { // Anti-overflow
        body.child(chip("std-ao", "Do Not Cross Lines of Reference Layer (Anti-overflow)", bp.anti_overflow,
                        [&](Window& w) { bp.anti_overflow = !bp.anti_overflow; w.notify(); }));
        body.child(scrub_bar({
            .id = "std-aotol", .label = "Color Margin / Tolerance", .suffix = "",
            .value = static_cast<float>(bp.anti_overflow_tolerance), .min_value = 1.0f, .max_value = 128.0f, .step = 1.0f, .decimals = 0, .height = 23.0f,
            .on_change = [&](float v) { bp.anti_overflow_tolerance = static_cast<int>(std::lround(v)); win.notify(); }
        }, pal));
        body.child(text("Mark any line-art layer as Reference in the Layers panel so strokes stop cleanly at closed ink boundaries.").size(10.5f).color(pal.text_dim));
        break;
    }
    }

    // Live GPU-backed BrushScratchpad at the bottom of the right pane
    const uint64_t pad_id = element_id("brush-scratchpad-canvas");
    auto scratch_el = canvas(
        [&st, pad_id](Rect b, Window& w, PrepaintContext& cx) {
            Hitbox hb{};
            hb.id = pad_id;
            hb.bounds = b.intersect(cx.clip_rect);
            hb.cursor = CursorKind::Hidden;
            auto to_pad = [b](Vec2 p) -> Vec2 {
                return {
                    std::clamp((p.x - b.x) / std::max(1.0f, b.w) * 420.0f, 0.0f, 420.0f),
                    std::clamp((p.y - b.y) / std::max(1.0f, b.h) * 120.0f, 0.0f, 120.0f)
                };
            };
            auto& cb = hb.ensure_callbacks();
            cb.on_mouse_leave = [&st, &w]() {
                st.dialogs.scratchpad_cursor_in = false;
                w.notify();
            };
            cb.on_pointer = [&st, pad_id, to_pad, &w](PointerEvent& ev) {
                auto& sp = st.dialogs.scratchpad;
                st.dialogs.scratchpad_hover_pos = ev.sample.position;
                st.dialogs.scratchpad_cursor_in = true;
                if (ev.action == PointerAction::Down && ev.button == MouseButton::Left) {
                    st.sync_painter_from_preset(sp.painter);
                    sp.painter.setStylusPose(ev.sample.tilt_x, ev.sample.tilt_y);
                    Vec2 dp = to_pad(ev.sample.position);
                    const bool is_pen = (ev.pointer_type == PointerType::Pen || ev.pointer_type == PointerType::Eraser);
                    float p = is_pen ? std::clamp(ev.sample.pressure, 0.01f, 1.0f) : 1.0f;
                    sp.painter.begin(sp.doc, dp.x, dp.y, p, pack_rgba8(st.primary_color), st.current_preset().is_eraser, 0.0f);
                    sp.painting = true;
                    w.capture_mouse(pad_id);
                    w.notify();
                    ev.handled = true;
                } else if (ev.action == PointerAction::Move && sp.painting) {
                    const bool is_pen = (ev.pointer_type == PointerType::Pen || ev.pointer_type == PointerType::Eraser);
                    if (!ev.coalesced.empty()) {
                        for (const auto& s : ev.coalesced) {
                            sp.painter.setStylusPose(s.tilt_x, s.tilt_y);
                            Vec2 dp = to_pad(s.position);
                            float p = is_pen ? std::clamp(s.pressure, 0.01f, 1.0f) : 1.0f;
                            sp.painter.move(dp.x, dp.y, p, 0.0f);
                        }
                    } else {
                        sp.painter.setStylusPose(ev.sample.tilt_x, ev.sample.tilt_y);
                        Vec2 dp = to_pad(ev.sample.position);
                        float p = is_pen ? std::clamp(ev.sample.pressure, 0.01f, 1.0f) : 1.0f;
                        sp.painter.move(dp.x, dp.y, p, 0.0f);
                    }
                    w.notify();
                    ev.handled = true;
                } else if ((ev.action == PointerAction::Up || ev.action == PointerAction::Cancel) && sp.painting) {
                    sp.painter.end();
                    sp.painting = false;
                    w.release_mouse();
                    w.notify();
                    ev.handled = true;
                } else if (ev.action == PointerAction::Move) {
                    w.notify();
                }
            };
            cx.hitboxes.insert(std::move(hb));
        },
        [&st, pal](Rect b, Scene& sc, PaintContext&) {
            const int mode = st.dialogs.scratchpad.backdrop_mode;
            if (mode == 2) {
                sc.paint_checkerboard(b, 8.0f, rgb(0xCFCFCF), rgb(0xADADAD), Corners::all(2.0f));
            } else {
                const Color bg_c = (mode == 1) ? rgb(0xF2F2F5) : rgb(0x141418);
                sc.paint_quad({b, bg_c, bg_c, GradientDirection::None,
                               Color::transparent(), 0.0f, Corners::all(2.0f), true});
            }
            if (st.dialogs.scratchpad.tex.valid()) {
                sc.paint_texture(b, st.dialogs.scratchpad.tex, {0, 0, 1, 1}, false, rgb(0xFFFFFF), AlphaMode::Premultiplied);
            }
            if (st.dialogs.scratchpad_cursor_in) {
                sc.push_clip(b, Corners::all(2.0f));
                const float scale = b.w / 420.0f;
                const float rad = std::clamp(st.current_preset().size_px * 0.5f * scale, 2.0f, 80.0f);
                const Vec2 c = st.dialogs.scratchpad_hover_pos;
                sc.paint_quad({{c.x - rad - 1.0f, c.y - rad - 1.0f, (rad + 1.0f) * 2.0f, (rad + 1.0f) * 2.0f},
                               Color::transparent(), Color::transparent(), GradientDirection::None,
                               rgb(0x000000).mul_alpha(0.65f), 1.0f, Corners::all(rad + 1.0f), false});
                sc.paint_quad({{c.x - rad, c.y - rad, rad * 2.0f, rad * 2.0f},
                               Color::transparent(), Color::transparent(), GradientDirection::None,
                               rgb(0xE8EAE8).mul_alpha(0.9f), 1.15f, Corners::all(rad), false});
                sc.pop_clip();
            }
            sc.paint_quad({b, Color::transparent(), Color::transparent(), GradientDirection::None,
                           pal.border_control, 1.0f, Corners::all(2.0f), true});
        }
    ).w_full().h(118).into_any();

    auto right_pane = div().flex().flex_col().flex_1()
        .child(std::move(body))
        .child(
            div().flex().flex_col().w_full().px(10.0f).py(6.0f).gap(4.0f).border_t(1.0f, pal.border_hairline)
                .child(
                    div().flex().flex_row().w_full().items_center().justify_between()
                        .child(text("Live Brush Scratchpad (Eye icon pins controls to Tool Property)").size_rem(0.65f).color(pal.text_dim))
                        .child(
                            div().flex().flex_row().items_center().gap(3.0f)
                                .child(chip("sp-bg-dark", "Dark",    dlg.scratchpad.backdrop_mode == 0, [&](Window& w) { dlg.scratchpad.backdrop_mode = 0; w.notify(); }))
                                .child(chip("sp-bg-lgt",  "Light",   dlg.scratchpad.backdrop_mode == 1, [&](Window& w) { dlg.scratchpad.backdrop_mode = 1; w.notify(); }))
                                .child(chip("sp-bg-chk",  "Checker", dlg.scratchpad.backdrop_mode == 2, [&](Window& w) { dlg.scratchpad.backdrop_mode = 2; w.notify(); }))
                                .child(chip("std-clr-pad", "Clear",  false, [&](Window& w) { dlg.scratchpad.init_or_clear(); w.notify(); }))
                        )
                )
                .child(std::move(scratch_el))
        );

    card.child(
        div().flex().flex_row().w_full()
            .child(std::move(sidebar))
            .child(std::move(right_pane))
    );

    auto footer = div().flex().flex_row().w_full().px(10.0f).py(8.0f).gap(6.0f).items_center().justify_between()
        .bg(pal.bg_chrome).border_t(1.0f, pal.border_hairline);
    auto footer_left = div().flex().flex_row().gap(6.0f);
    if (bp.is_builtin) {
        footer_left.child(modal_action_btn("std-rst-factory", "Reset All Settings to Default", false, pal, [&](Window& w) {
            reset_preset_to_factory(st.current_preset());
            st.save_brushes();
            w.notify();
        }));
    }
    footer_left.child(modal_action_btn("std-dup-preset", "Duplicate Sub Tool", false, pal, [&](Window& w) {
        st.duplicate_preset(st.active_preset);
        w.notify();
    }));
    footer.child(std::move(footer_left))
        .child(modal_action_btn("std-done", "Done", true, pal, [dismiss](Window&) { dismiss(); }));
    card.child(std::move(footer));
}

} // namespace prisma::desktop::dialogs
