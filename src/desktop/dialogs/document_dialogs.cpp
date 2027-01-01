#include "dialogs/modal_host.h"
#include "document_io.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace prisma::desktop::dialogs {

using namespace prismaui;
using namespace prisma::desktop::widgets;

namespace {

std::string rgba_to_hex6(uint32_t rgba) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%02X%02X%02X",
                  static_cast<unsigned>(rgba & 0xFFu),
                  static_cast<unsigned>((rgba >> 8) & 0xFFu),
                  static_cast<unsigned>((rgba >> 16) & 0xFFu));
    return buf;
}

bool parse_hex6_rgba(const std::string& raw, uint32_t& out_rgba) {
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
    const uint32_t r = static_cast<uint32_t>((val >> 16) & 0xFFu);
    const uint32_t g = static_cast<uint32_t>((val >> 8) & 0xFFu);
    const uint32_t b = static_cast<uint32_t>(val & 0xFFu);
    out_rgba = r | (g << 8) | (b << 16) | 0xFF000000u;
    return true;
}

prisma::Curve make_preset_curve(int kind) {
    prisma::Curve c{};
    if (kind == 1) {
        c.setPoints({{0.0f, 0.0f}, {0.35f, 0.62f}, {1.0f, 1.0f}});
    } else if (kind == 2) {
        c.setPoints({{0.0f, 0.0f}, {0.65f, 0.32f}, {1.0f, 1.0f}});
    } else if (kind == 3) {
        c.setPoints({{0.0f, 0.0f}, {0.25f, 0.12f}, {0.75f, 0.88f}, {1.0f, 1.0f}});
    } else {
        c.setPoints({{0.0f, 0.0f}, {1.0f, 1.0f}});
    }
    return c;
}

} // namespace

void build_document_dialog(Div& card, StudioAppState& st, DocumentTab* cur,
                           const StudioPalette& pal, Window& win,
                           const std::function<void()>& dismiss, const ModalActions& actions) {
    auto& dlg = st.dialogs;
    auto chip = [&](const char* id, const char* label, bool active, std::function<void(Window&)> fn) {
        return build_chip_button(id, label, active, pal, std::move(fn));
    };

    auto build_unit_chips = [&](const char* prefix, MeasureUnit active_u, std::function<void(MeasureUnit, Window&)> fn) {
        static constexpr std::pair<MeasureUnit, const char*> kUnits[] = {
            {MeasureUnit::Pixels, "px"},
            {MeasureUnit::Centimeters, "cm"},
            {MeasureUnit::Millimeters, "mm"},
            {MeasureUnit::Inches, "in"}
        };
        auto row = div().flex().flex_row().gap(3.0f);
        for (const auto& [u, lbl] : kUnits) {
            std::string cid = std::string(prefix) + "-" + lbl;
            row.child(chip(cid.c_str(), lbl, active_u == u, [fn, u](Window& w) { fn(u, w); }));
        }
        return row;
    };

    if (dlg.active == StudioModalKind::NewDocument) {
        card.child(modal_header("New Canvas", pal, dismiss));
        auto body = div().flex().flex_col().w_full().p(12.0f).gap(8.0f);

        struct DocPreset { const char* id; const char* label; int w; int h; float dpi; };
        static constexpr DocPreset kPresets[] = {
            {"np-1080", "1920x1080", 1920, 1080, 144.0f},
            {"np-sq2k", "2048x2048", 2048, 2048, 300.0f},
            {"np-a4",   "A4 300dpi", 2480, 3508, 300.0f},
            {"np-b5",   "B5 350dpi", 2508, 3541, 350.0f},
            {"np-4k",   "3840x2160", 3840, 2160, 300.0f},
        };
        auto pr_row = div().flex().flex_row().w_full().gap(4.0f).flex_wrap();
        for (const auto& p : kPresets) {
            const bool sel = (dlg.new_width == p.w && dlg.new_height == p.h);
            pr_row.child(chip(p.id, p.label, sel, [&dlg, p](Window& w) {
                dlg.new_width = p.w; dlg.new_height = p.h; dlg.new_dpi = p.dpi; w.notify();
            }));
        }
        body.child(std::move(pr_row));

        body.child(
            div().flex().flex_row().w_full().items_center().justify_between()
                .child(text("Units & Orientation").size(11.5f).color(pal.text_muted))
                .child(
                    div().flex().flex_row().items_center().gap(6.0f)
                        .child(chip("np-swap", "Swap W/H", false, [&dlg](Window& w) {
                            std::swap(dlg.new_width, dlg.new_height);
                            w.notify();
                        }))
                        .child(build_unit_chips("np-u", dlg.new_unit, [&dlg](MeasureUnit u, Window& w) {
                            dlg.new_unit = u;
                            w.notify();
                        }))
                )
        );

        const float min_u = px_to_unit(16, dlg.new_dpi, dlg.new_unit);
        const float max_u = px_to_unit(16384, dlg.new_dpi, dlg.new_unit);
        const float step_u = (dlg.new_unit == MeasureUnit::Pixels) ? 16.0f : 0.25f;
        const int dec_u = measure_unit_decimals(dlg.new_unit);
        const char* suf_u = measure_unit_suffix(dlg.new_unit);

        body.child(scrub_bar({
            .id = "dlg-new-w", .label = "Width", .suffix = suf_u,
            .value = px_to_unit(dlg.new_width, dlg.new_dpi, dlg.new_unit),
            .min_value = min_u, .max_value = max_u, .step = step_u, .decimals = dec_u, .height = 24.0f,
            .on_change = [&](float v) {
                dlg.new_width = unit_to_px(v, dlg.new_dpi, dlg.new_unit, 16, 16384);
                win.notify();
            }
        }, pal));
        body.child(scrub_bar({
            .id = "dlg-new-h", .label = "Height", .suffix = suf_u,
            .value = px_to_unit(dlg.new_height, dlg.new_dpi, dlg.new_unit),
            .min_value = min_u, .max_value = max_u, .step = step_u, .decimals = dec_u, .height = 24.0f,
            .on_change = [&](float v) {
                dlg.new_height = unit_to_px(v, dlg.new_dpi, dlg.new_unit, 16, 16384);
                win.notify();
            }
        }, pal));

        const float disp_res = dlg.new_dpi_per_cm ? (dlg.new_dpi / 2.54f) : dlg.new_dpi;
        body.child(
            div().flex().flex_row().w_full().items_center().gap(6.0f)
                .child(div().flex_1().child(scrub_bar({
                    .id = "dlg-new-dpi", .label = "Resolution",
                    .suffix = dlg.new_dpi_per_cm ? " px/cm" : " dpi",
                    .value = disp_res,
                    .min_value = dlg.new_dpi_per_cm ? 14.0f : 36.0f,
                    .max_value = dlg.new_dpi_per_cm ? 472.0f : 1200.0f,
                    .step = dlg.new_dpi_per_cm ? 5.0f : 12.0f,
                    .decimals = dlg.new_dpi_per_cm ? 1 : 0, .height = 24.0f,
                    .on_change = [&](float v) {
                        dlg.new_dpi = std::clamp(dlg.new_dpi_per_cm ? (v * 2.54f) : v, 36.0f, 1200.0f);
                        win.notify();
                    }
                }, pal)))
                .child(chip("np-dpicm", dlg.new_dpi_per_cm ? "px/cm" : "px/in", dlg.new_dpi_per_cm,
                            [&dlg](Window& w) { dlg.new_dpi_per_cm = !dlg.new_dpi_per_cm; w.notify(); }))
        );

        body.child(
            div().flex().flex_row().w_full().items_center().justify_between().pt(2.0f)
                .child(text("Color Mode").size(11.5f).color(pal.text_muted))
                .child(
                    div().flex().flex_row().gap(4.0f)
                        .child(chip("cm-rgb",  "RGB",  dlg.new_color_mode == 0, [&](Window& w) { dlg.new_color_mode = 0; w.notify(); }))
                        .child(chip("cm-cmyk", "CMYK", dlg.new_color_mode == 1, [&](Window& w) { dlg.new_color_mode = 1; w.notify(); }))
                )
        );
        body.child(
            div().flex().flex_row().w_full().items_center().justify_between()
                .child(text("Bit Depth").size(11.5f).color(pal.text_muted))
                .child(
                    div().flex().flex_row().gap(4.0f).flex_wrap()
                        .child(chip("bd-8",   "8-bit",  dlg.new_depth == 0, [&](Window& w) { dlg.new_depth = 0; w.notify(); }))
                        .child(chip("bd-16",  "16-bit", dlg.new_depth == 1, [&](Window& w) { dlg.new_depth = 1; w.notify(); }))
                        .child(chip("bd-16f", "16F",    dlg.new_depth == 2, [&](Window& w) { dlg.new_depth = 2; w.notify(); }))
                        .child(chip("bd-32f", "32F",    dlg.new_depth == 3, [&](Window& w) { dlg.new_depth = 3; w.notify(); }))
                )
        );
        body.child(
            div().flex().flex_row().w_full().items_center().justify_between()
                .child(text("Background").size(11.5f).color(pal.text_muted))
                .child(
                    div().flex().flex_row().gap(4.0f)
                        .child(chip("bg-white", "White",       dlg.new_bg_kind == 0, [&](Window& w) { dlg.new_bg_kind = 0; w.notify(); }))
                        .child(chip("bg-dark",  "Dark",        dlg.new_bg_kind == 1, [&](Window& w) { dlg.new_bg_kind = 1; w.notify(); }))
                        .child(chip("bg-trans", "Transparent", dlg.new_bg_kind == 2, [&](Window& w) { dlg.new_bg_kind = 2; w.notify(); }))
                )
        );
        body.child(text(std::to_string(dlg.new_width) + " x " + std::to_string(dlg.new_height) + " px  ·  " +
                        prisma::namesOf(prisma::PixelFormat{
                            dlg.new_color_mode == 1 ? prisma::ColorMode::CMYK : prisma::ColorMode::RGB,
                            static_cast<prisma::ChannelDepth>(std::clamp(dlg.new_depth, 0, 3))
                        }).name)
                       .size(11.0f).tabular_nums().color(pal.text_dim));

        card.child(std::move(body));
        card.child(
            div().flex().flex_row().w_full().p(10.0f).gap(6.0f).justify_end()
                .bg(pal.bg_chrome).border_t(1.0f, pal.border_hairline)
                .child(modal_action_btn("dlg-new-cancel", "Cancel", false, pal, [dismiss](Window&) { dismiss(); }))
                .child(modal_action_btn("dlg-new-ok", "Create", true, pal, [&](Window& w) {
                    const uint32_t bg = (dlg.new_bg_kind == 1) ? 0xFF1A1C1Au
                                      : (dlg.new_bg_kind == 2) ? 0x00000000u : 0xFFFFFFFFu;
                    const prisma::PixelFormat fmt{
                        dlg.new_color_mode == 1 ? prisma::ColorMode::CMYK : prisma::ColorMode::RGB,
                        static_cast<prisma::ChannelDepth>(std::clamp(dlg.new_depth, 0, 3))
                    };
                    st.create_new_document(dlg.new_width, dlg.new_height, static_cast<double>(dlg.new_dpi), bg, fmt);
                    dlg.active = StudioModalKind::None;
                    w.notify();
                }))
        );
    } else if (dlg.active == StudioModalKind::CanvasSize && cur) {
        card.child(modal_header("Change Canvas Size", pal, dismiss));
        auto body = div().flex().flex_col().w_full().p(12.0f).gap(8.0f);
        const float doc_dpi = static_cast<float>(cur->doc.dpi());

        body.child(
            div().flex().flex_row().w_full().items_center().justify_between()
                .child(chip("cs-rel", "Relative Delta", dlg.canvas_relative, [&dlg](Window& w) {
                    dlg.canvas_relative = !dlg.canvas_relative;
                    w.notify();
                }))
                .child(build_unit_chips("cs-u", dlg.canvas_unit, [&dlg](MeasureUnit u, Window& w) {
                    dlg.canvas_unit = u;
                    w.notify();
                }))
        );

        const int disp_px_w = dlg.canvas_relative ? (dlg.canvas_w - dlg.canvas_orig_w) : dlg.canvas_w;
        const int disp_px_h = dlg.canvas_relative ? (dlg.canvas_h - dlg.canvas_orig_h) : dlg.canvas_h;
        const float min_px = dlg.canvas_relative ? static_cast<float>(16 - dlg.canvas_orig_w) : 16.0f;
        const float min_py = dlg.canvas_relative ? static_cast<float>(16 - dlg.canvas_orig_h) : 16.0f;
        const float max_px = dlg.canvas_relative ? static_cast<float>(16384 - dlg.canvas_orig_w) : 16384.0f;
        const float max_py = dlg.canvas_relative ? static_cast<float>(16384 - dlg.canvas_orig_h) : 16384.0f;

        body.child(scrub_bar({
            .id = "dlg-cs-w", .label = dlg.canvas_relative ? "Delta W" : "Width",
            .suffix = measure_unit_suffix(dlg.canvas_unit),
            .value = px_to_unit(disp_px_w, doc_dpi, dlg.canvas_unit),
            .min_value = px_to_unit(static_cast<int>(min_px), doc_dpi, dlg.canvas_unit),
            .max_value = px_to_unit(static_cast<int>(max_px), doc_dpi, dlg.canvas_unit),
            .step = (dlg.canvas_unit == MeasureUnit::Pixels) ? 16.0f : 0.25f,
            .decimals = measure_unit_decimals(dlg.canvas_unit), .height = 24.0f,
            .on_change = [&, doc_dpi](float v) {
                const int raw_px = unit_to_px(v, doc_dpi, dlg.canvas_unit, -16384, 16384);
                dlg.canvas_w = std::clamp(dlg.canvas_relative ? (dlg.canvas_orig_w + raw_px) : raw_px, 16, 16384);
                win.notify();
            }
        }, pal));
        body.child(scrub_bar({
            .id = "dlg-cs-h", .label = dlg.canvas_relative ? "Delta H" : "Height",
            .suffix = measure_unit_suffix(dlg.canvas_unit),
            .value = px_to_unit(disp_px_h, doc_dpi, dlg.canvas_unit),
            .min_value = px_to_unit(static_cast<int>(min_py), doc_dpi, dlg.canvas_unit),
            .max_value = px_to_unit(static_cast<int>(max_py), doc_dpi, dlg.canvas_unit),
            .step = (dlg.canvas_unit == MeasureUnit::Pixels) ? 16.0f : 0.25f,
            .decimals = measure_unit_decimals(dlg.canvas_unit), .height = 24.0f,
            .on_change = [&, doc_dpi](float v) {
                const int raw_px = unit_to_px(v, doc_dpi, dlg.canvas_unit, -16384, 16384);
                dlg.canvas_h = std::clamp(dlg.canvas_relative ? (dlg.canvas_orig_h + raw_px) : raw_px, 16, 16384);
                win.notify();
            }
        }, pal));

        auto anchor_box = div().grid_cols(3).w(72.0f).gap(3.0f);
        for (int ay = 0; ay < 3; ++ay) {
            for (int ax = 0; ax < 3; ++ax) {
                const bool sel = (dlg.canvas_anchor_x == ax && dlg.canvas_anchor_y == ay);
                anchor_box.child(
                    div().id("anc-" + std::to_string(ax) + "-" + std::to_string(ay))
                        .w_full().h(22).rounded(2.0f).cursor_pointer()
                        .bg(sel ? pal.bg_selected : pal.bg_control)
                        .border_1(sel ? pal.accent : pal.border_hairline)
                        .hover_bg(pal.bg_hover)
                        .flex().flex_row().items_center().justify_center()
                        .child(div().size(sel ? 6.0f : 3.5f).rounded_full().bg(sel ? pal.accent : pal.text_dim))
                        .on_click([&, ax, ay](ClickEvent&, Window& w) {
                            dlg.canvas_anchor_x = ax; dlg.canvas_anchor_y = ay; w.notify();
                        })
                );
            }
        }
        body.child(
            div().flex().flex_row().w_full().items_center().justify_between().pt(2.0f)
                .child(text("Reference Point").size(11.5f).color(pal.text_muted))
                .child(std::move(anchor_box))
        );
        body.child(
            div().flex().flex_row().w_full().items_center().justify_between()
                .child(text("Extension Fill").size(11.5f).color(pal.text_muted))
                .child(
                    div().flex().flex_row().gap(4.0f)
                        .child(chip("cs-ext0", "Transparent", dlg.canvas_ext_kind == 0, [&](Window& w) { dlg.canvas_ext_kind = 0; w.notify(); }))
                        .child(chip("cs-ext1", "White",       dlg.canvas_ext_kind == 1, [&](Window& w) { dlg.canvas_ext_kind = 1; w.notify(); }))
                        .child(chip("cs-ext2", "Secondary",   dlg.canvas_ext_kind == 2, [&](Window& w) { dlg.canvas_ext_kind = 2; w.notify(); }))
                )
        );
        card.child(std::move(body));
        card.child(
            div().flex().flex_row().w_full().p(10.0f).gap(6.0f).items_center().justify_between()
                .bg(pal.bg_chrome).border_t(1.0f, pal.border_hairline)
                .child(modal_action_btn("dlg-cs-reset", "Reset", false, pal, [&dlg](Window& w) {
                    dlg.canvas_w = dlg.canvas_orig_w;
                    dlg.canvas_h = dlg.canvas_orig_h;
                    dlg.canvas_anchor_x = 1;
                    dlg.canvas_anchor_y = 1;
                    w.notify();
                }))
                .child(
                    div().flex().flex_row().gap(6.0f)
                        .child(modal_action_btn("dlg-cs-cancel", "Cancel", false, pal, [dismiss](Window&) { dismiss(); }))
                        .child(modal_action_btn("dlg-cs-ok", "Resize Canvas", true, pal, [&, cur](Window& w) {
                            const int old_w = cur->doc.width();
                            const int old_h = cur->doc.height();
                            const int dx = dlg.canvas_w - old_w;
                            const int dy = dlg.canvas_h - old_h;
                            const int ox = (dlg.canvas_anchor_x == 0) ? 0 : (dlg.canvas_anchor_x == 1 ? dx / 2 : dx);
                            const int oy = (dlg.canvas_anchor_y == 0) ? 0 : (dlg.canvas_anchor_y == 1 ? dy / 2 : dy);
                            if (cur->doc.resizeCanvas(dlg.canvas_w, dlg.canvas_h, ox, oy)) {
                                if (dlg.canvas_ext_kind != 0 && cur->doc.count() > 0 && (dx > 0 || dy > 0)) {
                                    const uint32_t fill_c = (dlg.canvas_ext_kind == 1) ? 0xFFFFFFFFu : pack_rgba8(st.secondary_color);
                                    auto& bottom = cur->doc.layers().front();
                                    if (!bottom.isFolder() && bottom.name == "Paper") {
                                        fill_layer_solid_rgba8(bottom, dlg.canvas_w, dlg.canvas_h, fill_c);
                                        cur->doc.markAllDirty();
                                    }
                                }
                                cur->needs_full_upload = true; cur->pan_initialized = false; cur->mark_all_thumbs_dirty();
                                st.status_message = "Resized canvas to " + std::to_string(dlg.canvas_w) + "x" + std::to_string(dlg.canvas_h);
                            }
                            dlg.active = StudioModalKind::None;
                            w.notify();
                        }))
                )
        );
    } else if (dlg.active == StudioModalKind::ImageResolution && cur) {
        card.child(modal_header("Change Image Resolution", pal, dismiss));
        auto body = div().flex().flex_col().w_full().p(12.0f).gap(8.0f);

        body.child(
            div().flex().flex_row().w_full().items_center().justify_between()
                .child(text("Units").size(11.5f).color(pal.text_muted))
                .child(build_unit_chips("ir-u", dlg.img_unit, [&dlg](MeasureUnit u, Window& w) {
                    dlg.img_unit = u;
                    w.notify();
                }))
        );

        const float scale_pct = (dlg.img_orig_w > 0)
            ? (static_cast<float>(dlg.img_w) * 100.0f / static_cast<float>(dlg.img_orig_w))
            : 100.0f;
        body.child(scrub_bar({
            .id = "dlg-ir-scale", .label = "Scale", .suffix = "%",
            .value = scale_pct, .min_value = 5.0f, .max_value = 400.0f,
            .step = 5.0f, .decimals = 0, .height = 24.0f,
            .on_change = [&](float pct) {
                const float f = std::clamp(pct * 0.01f, 0.05f, 4.0f);
                dlg.img_w = std::clamp(static_cast<int>(std::lround(dlg.img_orig_w * f)), 16, 16384);
                dlg.img_h = std::clamp(static_cast<int>(std::lround(dlg.img_orig_h * f)), 16, 16384);
                win.notify();
            }
        }, pal));

        body.child(scrub_bar({
            .id = "dlg-ir-w", .label = "Width", .suffix = measure_unit_suffix(dlg.img_unit),
            .value = px_to_unit(dlg.img_w, dlg.img_dpi, dlg.img_unit),
            .min_value = px_to_unit(16, dlg.img_dpi, dlg.img_unit),
            .max_value = px_to_unit(16384, dlg.img_dpi, dlg.img_unit),
            .step = (dlg.img_unit == MeasureUnit::Pixels) ? 16.0f : 0.25f,
            .decimals = measure_unit_decimals(dlg.img_unit), .height = 24.0f,
            .on_change = [&](float v) {
                dlg.img_w = unit_to_px(v, dlg.img_dpi, dlg.img_unit, 16, 16384);
                if (dlg.img_lock_aspect && dlg.img_aspect > 1e-4f)
                    dlg.img_h = std::clamp(static_cast<int>(std::lround(dlg.img_w / dlg.img_aspect)), 16, 16384);
                win.notify();
            }
        }, pal));
        body.child(scrub_bar({
            .id = "dlg-ir-h", .label = "Height", .suffix = measure_unit_suffix(dlg.img_unit),
            .value = px_to_unit(dlg.img_h, dlg.img_dpi, dlg.img_unit),
            .min_value = px_to_unit(16, dlg.img_dpi, dlg.img_unit),
            .max_value = px_to_unit(16384, dlg.img_dpi, dlg.img_unit),
            .step = (dlg.img_unit == MeasureUnit::Pixels) ? 16.0f : 0.25f,
            .decimals = measure_unit_decimals(dlg.img_unit), .height = 24.0f,
            .on_change = [&](float v) {
                dlg.img_h = unit_to_px(v, dlg.img_dpi, dlg.img_unit, 16, 16384);
                if (dlg.img_lock_aspect && dlg.img_aspect > 1e-4f)
                    dlg.img_w = std::clamp(static_cast<int>(std::lround(dlg.img_h * dlg.img_aspect)), 16, 16384);
                win.notify();
            }
        }, pal));
        body.child(scrub_bar({
            .id = "dlg-ir-dpi", .label = "DPI", .suffix = " dpi",
            .value = dlg.img_dpi, .min_value = 36.0f, .max_value = 1200.0f,
            .step = 12.0f, .decimals = 0, .height = 24.0f,
            .on_change = [&](float v) { dlg.img_dpi = std::clamp(v, 36.0f, 1200.0f); win.notify(); }
        }, pal));

        auto dpi_presets = div().flex().flex_row().w_full().gap(4.0f);
        for (int dp : {72, 150, 300, 600}) {
            std::string pid = "ir-dp-" + std::to_string(dp);
            std::string plb = std::to_string(dp) + " dpi";
            dpi_presets.child(chip(pid.c_str(), plb.c_str(), std::fabs(dlg.img_dpi - dp) < 0.5f,
                                   [&dlg, dp](Window& w) { dlg.img_dpi = static_cast<float>(dp); w.notify(); }));
        }
        body.child(std::move(dpi_presets));

        body.child(
            div().flex().flex_row().w_full().gap(4.0f)
                .child(chip("ir-lock",   "Lock Aspect",     dlg.img_lock_aspect, [&](Window& w) { dlg.img_lock_aspect = !dlg.img_lock_aspect; w.notify(); }))
                .child(chip("ir-resamp", "Resample Pixels", dlg.img_resample,    [&](Window& w) { dlg.img_resample = !dlg.img_resample; w.notify(); }))
        );
        body.child(
            div().flex().flex_row().w_full().gap(4.0f)
                .child(chip("ir-l3", "Lanczos3", dlg.img_interp == 3, [&](Window& w) { dlg.img_interp = 3; w.notify(); }))
                .child(chip("ir-bc", "Bicubic",  dlg.img_interp == 2, [&](Window& w) { dlg.img_interp = 2; w.notify(); }))
                .child(chip("ir-bl", "Bilinear", dlg.img_interp == 1, [&](Window& w) { dlg.img_interp = 1; w.notify(); }))
                .child(chip("ir-nn", "Nearest",  dlg.img_interp == 0, [&](Window& w) { dlg.img_interp = 0; w.notify(); }))
        );
        card.child(std::move(body));
        card.child(
            div().flex().flex_row().w_full().p(10.0f).gap(6.0f).justify_end()
                .bg(pal.bg_chrome).border_t(1.0f, pal.border_hairline)
                .child(modal_action_btn("dlg-ir-cancel", "Cancel", false, pal, [dismiss](Window&) { dismiss(); }))
                .child(modal_action_btn("dlg-ir-ok", "Resize Image", true, pal, [&, cur](Window& w) {
                    const auto interp = static_cast<prisma::Document::ResizeInterpolation>(dlg.img_interp);
                    if (cur->doc.resizeImage(dlg.img_w, dlg.img_h, static_cast<double>(dlg.img_dpi), interp, dlg.img_resample)) {
                        cur->needs_full_upload = true; cur->pan_initialized = false; cur->mark_all_thumbs_dirty();
                        st.status_message = "Resized image to " + std::to_string(dlg.img_w) + "x" + std::to_string(dlg.img_h);
                    }
                    dlg.active = StudioModalKind::None;
                    w.notify();
                }))
        );
    } else if (dlg.active == StudioModalKind::ExportOptions && cur) {
        card.child(modal_header("Export Options", pal, dismiss));
        auto body = div().flex().flex_col().w_full().p(12.0f).gap(8.0f);
        auto& eo = st.settings.export_opts;

        auto fmt_row = div().flex().flex_row().w_full().gap(4.0f).flex_wrap();
        for (int i = 0; i <= 11; ++i) {
#ifndef PRISMA_HAVE_JXL
            if (i == 3) continue;
#endif
#ifndef PRISMA_HAVE_WEBP
            if (i == 11) continue;
#endif
            std::string fid = "ef-" + std::to_string(i);
            fmt_row.child(chip(fid.c_str(), export_format_label(i), eo.format_index == i, [&, i](Window& w) {
                eo.format_index = i;
                w.notify();
            }));
        }
        body.child(std::move(fmt_row));

        const std::string notice = export_conversion_notice(cur->doc, eo.format_index, eo);
        if (!notice.empty()) {
            body.child(
                div().w_full().p(7.0f).rounded(3.0f).bg(pal.bg_recessed).border_1(pal.border_hairline)
                    .child(text(notice).size(11.0f).wrap(400.0f).color(pal.text_muted))
            );
        }

        if (eo.format_index == 0) { // PNG
            body.child(scrub_bar({
                .id = "exp-png-comp", .label = "Compression", .suffix = "",
                .value = static_cast<float>(eo.png_compression), .min_value = 0.0f, .max_value = 9.0f,
                .step = 1.0f, .decimals = 0, .height = 24.0f,
                .on_change = [&](float v) { eo.png_compression = static_cast<int>(std::lround(v)); win.notify(); }
            }, pal));
            body.child(
                div().flex().flex_row().w_full().gap(4.0f).flex_wrap()
                    .child(chip("exp-png-int", "Interlaced", eo.png_interlaced, [&](Window& w) { eo.png_interlaced = !eo.png_interlaced; w.notify(); }))
                    .child(chip("exp-png-idx", "Indexed (8-bit)", eo.png_indexed, [&](Window& w) { eo.png_indexed = !eo.png_indexed; w.notify(); }))
            );
        } else if (eo.format_index == 1) { // JPEG
            body.child(scrub_bar({
                .id = "exp-jpg-q", .label = "JPEG Quality", .suffix = "%",
                .value = static_cast<float>(eo.jpeg_quality), .min_value = 10.0f, .max_value = 100.0f,
                .step = 1.0f, .decimals = 0, .height = 24.0f,
                .on_change = [&](float v) { eo.jpeg_quality = static_cast<int>(std::lround(v)); win.notify(); }
            }, pal));
            body.child(
                div().flex().flex_row().w_full().gap(4.0f).flex_wrap()
                    .child(chip("exp-sub0", "4:4:4 Best",  eo.jpeg_subsampling == 0, [&](Window& w) { eo.jpeg_subsampling = 0; w.notify(); }))
                    .child(chip("exp-sub1", "4:2:2",       eo.jpeg_subsampling == 1, [&](Window& w) { eo.jpeg_subsampling = 1; w.notify(); }))
                    .child(chip("exp-sub2", "4:2:0 Small", eo.jpeg_subsampling == 2, [&](Window& w) { eo.jpeg_subsampling = 2; w.notify(); }))
                    .child(chip("exp-prog", "Progressive", eo.jpeg_progressive,      [&](Window& w) { eo.jpeg_progressive = !eo.jpeg_progressive; w.notify(); }))
                    .child(chip("exp-opt",  "Optimize",    eo.jpeg_optimized,        [&](Window& w) { eo.jpeg_optimized = !eo.jpeg_optimized; w.notify(); }))
            );
        } else if (eo.format_index == 2) { // TIFF
            body.child(
                div().flex().flex_row().w_full().gap(4.0f)
                    .child(chip("exp-t0", "None",     eo.tiff_compression == 0, [&](Window& w) { eo.tiff_compression = 0; w.notify(); }))
                    .child(chip("exp-t1", "LZW",      eo.tiff_compression == 1, [&](Window& w) { eo.tiff_compression = 1; w.notify(); }))
                    .child(chip("exp-t2", "PackBits", eo.tiff_compression == 2, [&](Window& w) { eo.tiff_compression = 2; w.notify(); }))
            );
        } else if (eo.format_index == 11) { // WEBP
            body.child(
                div().flex().flex_row().w_full().gap(4.0f)
                    .child(chip("exp-webp-lossless", "Lossless", eo.webp_lossless, [&](Window& w) {
                        eo.webp_lossless = !eo.webp_lossless;
                        w.notify();
                    }))
            );
            if (!eo.webp_lossless) {
                body.child(scrub_bar({
                    .id = "exp-webp-q", .label = "WebP Quality", .suffix = "%",
                    .value = static_cast<float>(eo.webp_quality), .min_value = 10.0f, .max_value = 100.0f,
                    .step = 1.0f, .decimals = 0, .height = 24.0f,
                    .on_change = [&](float v) { eo.webp_quality = static_cast<int>(std::lround(v)); win.notify(); }
                }, pal));
            }
        }

        if (eo.format_index < 9 || eo.format_index == 11) {
            const bool can_alpha = export_format_carries_alpha(eo.format_index);
            auto alpha_row = div().flex().flex_row().w_full().items_center().justify_between().gap(6.0f);
            if (can_alpha) {
                alpha_row.child(chip("exp-alpha", "Store Alpha Channel", eo.keep_alpha, [&](Window& w) {
                    eo.keep_alpha = !eo.keep_alpha; w.notify();
                }));
            } else {
                alpha_row.child(text("Matte Color (no alpha)").size(11.0f).color(pal.text_muted));
            }
            if (!can_alpha || !eo.keep_alpha) {
                alpha_row.child(
                    div().flex().flex_row().items_center().gap(5.0f)
                        .child(div().w(78.0f).child(text_input_box({
                            .id = "exp-matte-hex",
                            .value = rgba_to_hex6(eo.alpha_fill_rgba),
                            .placeholder = "#FFFFFF",
                            .height = 22.0f,
                            .on_commit = [&eo, &win](const std::string& txt) {
                                uint32_t parsed = 0;
                                if (parse_hex6_rgba(txt, parsed)) eo.alpha_fill_rgba = parsed;
                                win.notify();
                            }
                        }, pal, win)))
                        .child(div().w(20).h(20).rounded(2.0f).bg(unpack_rgba8(eo.alpha_fill_rgba)).border_1(pal.border_control))
                );
            }
            body.child(std::move(alpha_row));
        }

        if (eo.format_index <= 9) {
            auto flags = div().flex().flex_row().w_full().gap(4.0f).flex_wrap();
            if (cur->doc.pixelFormat().depth != prisma::ChannelDepth::Int8) {
                flags.child(chip("exp-f8", "Force 8-bit", eo.force_8bit, [&](Window& w) { eo.force_8bit = !eo.force_8bit; w.notify(); }));
            }
            if (eo.format_index <= 3) {
                flags.child(chip("exp-icc",  "Embed ICC Profile", eo.embed_profile,   [&](Window& w) { eo.embed_profile = !eo.embed_profile; w.notify(); }));
                flags.child(chip("exp-srgb", "Convert to sRGB",   eo.convert_to_srgb, [&](Window& w) { eo.convert_to_srgb = !eo.convert_to_srgb; w.notify(); }));
            }
            if (eo.format_index <= 2) {
                flags.child(chip("exp-meta", "Store XMP Metadata", eo.store_metadata, [&](Window& w) { eo.store_metadata = !eo.store_metadata; w.notify(); }));
            }
            flags.child(chip("exp-rem", "Remember Options", eo.remember_options, [&](Window& w) { eo.remember_options = !eo.remember_options; w.notify(); }));
            body.child(std::move(flags));
        }

        card.child(std::move(body));
        card.child(
            div().flex().flex_row().w_full().p(10.0f).gap(6.0f).justify_end()
                .bg(pal.bg_chrome).border_t(1.0f, pal.border_hairline)
                .child(modal_action_btn("exp-cancel", "Cancel", false, pal, [dismiss](Window&) { dismiss(); }))
                .child(modal_action_btn("exp-go", "Export...", true, pal, [&dlg, &eo, on_settings = actions.on_settings_changed, on_export = actions.on_export_now](Window& w) {
                    if (eo.remember_options && on_settings) on_settings();
                    dlg.active = StudioModalKind::None;
                    if (on_export) on_export();
                    w.notify();
                }))
        );
    } else if (dlg.active == StudioModalKind::Preferences) {
        if (!dlg.pref_backup_valid) {
            dlg.pref_backup = st.settings;
            dlg.pref_backup_valid = true;
        }
        card.child(modal_header("Preferences", pal, dismiss));

        auto& s = st.settings;
        static constexpr const char* kNavNames[] = {
            "Interface", "Tablet & Stylus", "Performance", "Author & Shortcuts"
        };

        auto sidebar = div().flex().flex_col().w(166.0f).p(8.0f).gap(3.0f)
            .bg(pal.bg_chrome).border_r(1.0f, pal.border_hairline);
        for (int i = 0; i < 4; ++i) {
            const bool active = (dlg.pref_tab == i);
            sidebar.child(
                div().id("pref-nav-" + std::to_string(i))
                    .flex().flex_row().items_center().w_full().h(28).px(10.0f).rounded(2.0f).cursor_pointer()
                    .bg(active ? pal.bg_selected : Color::transparent())
                    .border(1.0f, active ? pal.accent_muted : Color::transparent())
                    .hover_bg(active ? pal.bg_selected : pal.bg_hover)
                    .child(text(kNavNames[i]).size(12.0f).color(active ? pal.accent : pal.text_muted))
                    .on_click([&dlg, i](ClickEvent&, Window& w) {
                        dlg.pref_tab = i;
                        dlg.rebinding_action_id.clear();
                        w.notify();
                    })
            );
        }

        auto page = div().flex().flex_col().flex_1().p(14.0f).gap(9.0f);

        if (dlg.pref_tab == 0) {
            page.child(
                div().flex().flex_row().w_full().items_center().justify_between()
                    .child(text("Color Theme").size(11.5f).color(pal.text_muted))
                    .child(
                        div().flex().flex_row().gap(4.0f)
                            .child(chip("pref-dark", "Obsidian", s.dark_theme, [&](Window& w) {
                                s.dark_theme = true; st.dark_theme = true; w.notify();
                            }))
                            .child(chip("pref-light", "Light", !s.dark_theme, [&](Window& w) {
                                s.dark_theme = false; st.dark_theme = false; w.notify();
                            }))
                    )
            );
            auto scale_chip = [&](const char* cid, const char* lbl, float sc_val) {
                const bool active = std::fabs(s.ui_scale - sc_val) < 0.03f;
                return chip(cid, lbl, active, [&, sc_val](Window& w) {
                    s.ui_scale = sc_val;
                    w.set_root_font_size(16.0f * s.ui_scale);
                    w.notify();
                });
            };
            page.child(
                div().flex().flex_row().w_full().items_center().justify_between()
                    .child(text("UI Scale").size(11.5f).color(pal.text_muted))
                    .child(
                        div().flex().flex_row().gap(4.0f)
                            .child(scale_chip("pref-sc-90",  "90%",  0.90f))
                            .child(scale_chip("pref-sc-100", "100%", 1.00f))
                            .child(scale_chip("pref-sc-115", "115%", 1.15f))
                            .child(scale_chip("pref-sc-125", "125%", 1.25f))
                    )
            );
            page.child(
                div().flex().flex_row().w_full().gap(6.0f).flex_wrap()
                    .child(chip("pref-sbar", "Show Bottom Status Bar", s.show_status_bar,
                                [&](Window& w) { s.show_status_bar = !s.show_status_bar; w.notify(); }))
                    .child(chip("pref-fit",  "Fit Canvas on Open / Create", s.fit_on_open,
                                [&](Window& w) { s.fit_on_open = !s.fit_on_open; w.notify(); }))
            );
            page.child(scrub_bar({
                .id = "pref-def-w", .label = "Default Width", .suffix = " px",
                .value = static_cast<float>(s.default_new_width), .min_value = 64.0f, .max_value = 16384.0f,
                .step = 16.0f, .decimals = 0, .height = 23.0f,
                .on_change = [&](float v) { s.default_new_width = static_cast<int>(std::lround(v)); win.notify(); }
            }, pal));
            page.child(scrub_bar({
                .id = "pref-def-h", .label = "Default Height", .suffix = " px",
                .value = static_cast<float>(s.default_new_height), .min_value = 64.0f, .max_value = 16384.0f,
                .step = 16.0f, .decimals = 0, .height = 23.0f,
                .on_change = [&](float v) { s.default_new_height = static_cast<int>(std::lround(v)); win.notify(); }
            }, pal));
            page.child(scrub_bar({
                .id = "pref-def-dpi", .label = "Default DPI", .suffix = " dpi",
                .value = s.default_new_dpi, .min_value = 36.0f, .max_value = 1200.0f,
                .step = 12.0f, .decimals = 0, .height = 23.0f,
                .on_change = [&](float v) { s.default_new_dpi = v; win.notify(); }
            }, pal));
            page.child(
                div().flex().flex_row().w_full().items_center().justify_between()
                    .child(text("Recent Files (" + std::to_string(s.recent_files.size()) + " / 10)").size(11.5f).color(pal.text_muted))
                    .child(chip("pref-clr-rec", "Clear History", false, [&](Window& w) {
                        s.recent_files.clear(); w.notify();
                    }))
            );
        } else if (dlg.pref_tab == 1) {
            page.child(
                div().flex().flex_row().w_full().items_center().justify_between()
                    .child(text("Global Pen Pressure Curve").size(12.0f).color(pal.text))
                    .child(
                        div().flex().flex_row().gap(4.0f)
                            .child(chip("gpc-0", "Linear",  false, [&](Window& w) { s.global_pressure_curve = make_preset_curve(0); w.notify(); }))
                            .child(chip("gpc-1", "Soft",    false, [&](Window& w) { s.global_pressure_curve = make_preset_curve(1); w.notify(); }))
                            .child(chip("gpc-2", "Firm",    false, [&](Window& w) { s.global_pressure_curve = make_preset_curve(2); w.notify(); }))
                            .child(chip("gpc-3", "S-Curve", false, [&](Window& w) { s.global_pressure_curve = make_preset_curve(3); w.notify(); }))
                    )
            );
            page.child(pressure_curve({
                .id = "global-pressure-curve",
                .curve = &s.global_pressure_curve,
                .height = 148.0f,
                .on_change = [&]() { win.notify(); }
            }, pal));

            const float raw_p = st.last_raw_pressure;
            const float out_p = std::clamp(s.global_pressure_curve.value(raw_p), 0.0f, 1.0f);
            char probe_lbl[64];
            std::snprintf(probe_lbl, sizeof(probe_lbl), "Raw: %.0f%%   ->   Mapped: %.0f%%",
                          static_cast<double>(raw_p * 100.0f), static_cast<double>(out_p * 100.0f));

            page.child(
                div().flex().flex_col().w_full().p(8.0f).gap(5.0f).rounded(3.0f)
                    .bg(pal.bg_recessed).border_1(pal.border_hairline)
                    .on_pointer([&st, &s, &win](PointerEvent& ev) {
                        st.last_input_stylus = (ev.pointer_type == PointerType::Pen || ev.pointer_type == PointerType::Eraser);
                        if (ev.action == PointerAction::Down || ev.action == PointerAction::Move) {
                            const float rp = st.last_input_stylus
                                ? std::clamp(ev.sample.pressure, 0.0f, 1.0f)
                                : (ev.button == MouseButton::Left ? 0.65f : 0.0f);
                            st.last_raw_pressure = rp;
                            st.last_pressure = std::clamp(s.global_pressure_curve.value(rp), 0.0f, 1.0f);
                            win.notify();
                        }
                    })
                    .child(
                        div().flex().flex_row().w_full().items_center().justify_between()
                            .child(text("Live Stylus Probe (press pen here to test curve)").size(11.0f).color(pal.text_muted))
                            .child(text(probe_lbl).size(11.0f).tabular_nums().color(pal.accent))
                    )
                    .child(
                        div().w_full().h(10).rounded(2.0f).bg(pal.bg_control).overflow_hidden()
                            .child(div().w_pct(out_p * 100.0f).h_full().bg(pal.accent))
                    )
            );
            page.child(chip("pref-wintab", "Enable High-Frequency Tablet Coalescing (WinTab / Ink)", s.enable_wintab,
                            [&](Window& w) { s.enable_wintab = !s.enable_wintab; w.notify(); }));
        } else if (dlg.pref_tab == 2) {
            double used_mb = 0.0;
            if (cur) used_mb = static_cast<double>(cur->doc.historyBytes()) / (1024.0 * 1024.0);
            char hist_buf[96];
            std::snprintf(hist_buf, sizeof(hist_buf), "Active document undo usage: %.1f MB / %d MB",
                          used_mb, s.undo_budget_mb);

            page.child(text("Undo History Memory Budget").size(12.0f).color(pal.text));
            page.child(scrub_bar({
                .id = "pref-undo-mb", .label = "Maximum RAM", .suffix = " MB",
                .value = static_cast<float>(s.undo_budget_mb), .min_value = 64.0f, .max_value = 2048.0f,
                .step = 32.0f, .decimals = 0, .height = 24.0f,
                .on_change = [&](float v) {
                    s.undo_budget_mb = std::clamp(static_cast<int>(std::lround(v)), 64, 2048);
                    st.apply_performance_settings_all_tabs();
                    win.notify();
                }
            }, pal));
            page.child(text(hist_buf).size(11.0f).tabular_nums().color(pal.text_muted));

            page.child(div().w_full().h(1).my(2.0f).bg(pal.border_hairline));
            page.child(text("Brush Rasterization Engine").size(12.0f).color(pal.text));
            page.child(
                div().flex().flex_row().w_full().gap(4.0f).flex_wrap()
                    .child(chip("rb-auto", "Auto Hybrid",    s.raster_backend == 0, [&](Window& w) { s.raster_backend = 0; st.apply_performance_settings_all_tabs(); w.notify(); }))
                    .child(chip("rb-avx2", "AVX2 SIMD",      s.raster_backend == 2, [&](Window& w) { s.raster_backend = 2; st.apply_performance_settings_all_tabs(); w.notify(); }))
                    .child(chip("rb-vk",   "Vulkan Compute", s.raster_backend == 3, [&](Window& w) { s.raster_backend = 3; st.apply_performance_settings_all_tabs(); w.notify(); }))
                    .child(chip("rb-scal", "Scalar Ref",     s.raster_backend == 1, [&](Window& w) { s.raster_backend = 1; st.apply_performance_settings_all_tabs(); w.notify(); }))
            );

            std::string dev_info = std::string("Viewport GPU Presenter: ") + std::string(win.gpu().backend_name());
            if (cur) dev_info += "  ·  Active Dab Device: " + cur->painter.activeRasterDeviceName();
            page.child(text(dev_info).size(11.0f).color(pal.text_dim));
        } else {
            page.child(text("Default Document Metadata (XMP)").size(12.0f).color(pal.text));
            auto meta_row = [&](const char* lbl, const char* id, std::string& field, const char* ph) {
                return div().flex().flex_row().w_full().items_center().gap(8.0f)
                    .child(div().w(76.0f).child(text(lbl).size(11.5f).color(pal.text_muted)))
                    .child(div().flex_1().child(text_input_box({
                        .id = id, .value = field, .placeholder = ph, .height = 24.0f,
                        .on_change = [&field](const std::string& v) { field = v; },
                        .on_commit = [&field, &win](const std::string& v) { field = v; win.notify(); }
                    }, pal, win)));
            };
            page.child(meta_row("Author",    "pref-meta-author", s.author,    "Artist or studio name"));
            page.child(meta_row("Copyright", "pref-meta-copy",   s.copyright, "(c) 2026 Studio"));
            page.child(meta_row("License",   "pref-meta-lic",    s.license,   "All Rights Reserved / CC-BY-4.0"));

            page.child(div().w_full().h(1).my(2.0f).bg(pal.border_hairline));
            page.child(
                div().flex().flex_row().w_full().items_center().justify_between()
                    .child(text("Keyboard Shortcuts (" + std::to_string(studio_action_specs().size()) + " actions, " +
                                std::to_string(s.key_bindings.size()) + " custom in settings.json)")
                               .size(11.5f).color(pal.text_muted))
                    .child(chip("pref-rst-keys", "Reset Shortcuts", false, [&](Window& w) {
                        s.key_bindings.clear();
                        apply_studio_key_bindings(w, s.key_bindings);
                        w.notify();
                    }))
            );
            // Quick-rebind strip for primary tool & file chords
            static constexpr const char* kQuickActions[] = {
                "tool::brush", "tool::eraser", "tool::magic_fill", "tool::liquify", "tool::magic_wand", "file::export_options"
            };
            auto kb_grid = div().grid_cols(2).w_full().gap(4.0f);
            for (const char* aid : kQuickActions) {
                std::string cur_ch = resolve_action_chord(aid, s.key_bindings);
                std::string disp = format_chord_label(cur_ch);
                if (disp.empty()) disp = "Unbound";
                std::string aname = aid;
                for (const auto& sp : studio_action_specs()) {
                    if (aname == sp.id) { aname = sp.display_name; break; }
                }
                kb_grid.child(
                    div().flex().flex_row().w_full().items_center().justify_between().gap(4.0f)
                        .px(6.0f).h(24).rounded(2.0f).bg(pal.bg_recessed).border_1(pal.border_hairline)
                        .child(text(aname).size(10.8f).color(pal.text_muted))
                        .child(div().w(84.0f).child(text_input_box({
                            .id = std::string("kb-") + aid,
                            .value = cur_ch,
                            .placeholder = "chord",
                            .height = 19.0f,
                            .font_size = 10.5f,
                            .select_all_on_focus = true,
                            .on_commit = [&s, aid](const std::string& next_spec) {
                                s.key_bindings[aid] = next_spec;
                            }
                        }, pal, win)))
                );
            }
            page.child(std::move(kb_grid));
        }

        card.child(
            div().flex().flex_row().w_full().min_h(290.0f)
                .child(std::move(sidebar))
                .child(std::move(page))
        );
        card.child(
            div().flex().flex_row().w_full().p(10.0f).gap(6.0f).items_center().justify_between()
                .bg(pal.bg_chrome).border_t(1.0f, pal.border_hairline)
                .child(modal_action_btn("pref-restore", "Restore Defaults", false, pal, [&](Window& w) {
                    std::vector<std::string> keep_rec = s.recent_files;
                    s = StudioSettings{};
                    s.recent_files = std::move(keep_rec);
                    st.dark_theme = s.dark_theme;
                    st.left_width = s.left_width;
                    st.right_width = s.right_width;
                    st.apply_performance_settings_all_tabs();
                    apply_studio_key_bindings(w, s.key_bindings);
                    w.set_root_font_size(16.0f * s.ui_scale);
                    w.notify();
                }))
                .child(
                    div().flex().flex_row().gap(6.0f)
                        .child(modal_action_btn("pref-cancel", "Cancel", false, pal, [dismiss](Window&) { dismiss(); }))
                        .child(modal_action_btn("pref-apply", "Apply", false, pal, [&st, &dlg, on_settings = actions.on_settings_changed](Window& w) {
                            dlg.pref_backup = st.settings;
                            apply_studio_key_bindings(w, st.settings.key_bindings);
                            st.apply_performance_settings_all_tabs();
                            if (on_settings) on_settings();
                            w.notify();
                        }))
                        .child(modal_action_btn("pref-ok", "OK", true, pal, [&st, &dlg, on_settings = actions.on_settings_changed](Window& w) {
                            dlg.pref_backup_valid = false;
                            apply_studio_key_bindings(w, st.settings.key_bindings);
                            st.apply_performance_settings_all_tabs();
                            if (on_settings) on_settings();
                            dlg.active = StudioModalKind::None;
                            w.notify();
                        }))
                )
        );
    } else if (dlg.active == StudioModalKind::UnsavedChanges) {
        card.child(modal_header("Unsaved Changes", pal, dismiss));
        auto body = div().flex().flex_col().w_full().p(12.0f).gap(6.0f)
            .child(text("Save changes to \"" + dlg.pending_close_title + "\" before closing?").size(12.0f).color(pal.text))
            .child(text("Your unsaved edits will be lost if you close without saving.").size(11.0f).color(pal.text_muted));
        card.child(std::move(body));
        card.child(
            div().flex().flex_row().w_full().p(10.0f).gap(6.0f).justify_end()
                .bg(pal.bg_chrome).border_t(1.0f, pal.border_hairline)
                .child(modal_action_btn("uns-cancel", "Cancel", false, pal, [dismiss](Window&) { dismiss(); }))
                .child(modal_action_btn("uns-nosave", "Don't Save", false, pal, [&st, &dlg, on_confirm = actions.on_confirm_close_tab](Window& w) {
                    int idx = dlg.pending_close_tab;
                    dlg.active = StudioModalKind::None;
                    if (on_confirm) on_confirm(idx, false);
                    if (!st.allow_immediate_quit) w.notify();
                }))
                .child(modal_action_btn("uns-save", "Save & Close", true, pal, [&st, &dlg, on_confirm = actions.on_confirm_close_tab](Window& w) {
                    int idx = dlg.pending_close_tab;
                    dlg.active = StudioModalKind::None;
                    if (on_confirm) on_confirm(idx, true);
                    if (!st.allow_immediate_quit) w.notify();
                }))
        );
    }
}

} // namespace prisma::desktop::dialogs
