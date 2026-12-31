#include "dialogs/modal_host.h"

namespace prisma::desktop::dialogs {

using namespace prismaui;
using namespace prisma::desktop::widgets;

void build_filter_dialog(Div& card, StudioAppState& st, DocumentTab* cur,
                         const StudioPalette& pal, Window& win,
                         const std::function<void()>& dismiss) {
    if (!cur) return;
    auto& dlg = st.dialogs;
    auto chip = [&](const char* id, const char* label, bool active, std::function<void(Window&)> fn) {
        return build_chip_button(id, label, active, pal, std::move(fn));
    };

    if (dlg.active == StudioModalKind::GaussianBlur) {
        card.child(modal_header("Gaussian Blur", pal, dismiss, &dlg, &win, 410.0f));
        auto body = div().flex().flex_col().w_full().p(12.0f).gap(8.0f);
        body.child(scrub_bar({
            .id = "dlg-blur-rad", .label = "Radius", .suffix = " px",
            .value = dlg.blur_radius, .min_value = 0.5f, .max_value = 100.0f,
            .step = 0.5f, .decimals = 1, .height = 24.0f,
            .on_change = [&, cur](float v) {
                dlg.blur_radius = std::clamp(v, 0.5f, 100.0f);
                if (cur->doc.isGaussianBlurActive() && dlg.blur_preview) {
                    cur->doc.previewGaussianBlur(dlg.blur_radius);
                }
                win.notify();
            }
        }, pal));
        body.child(
            div().flex().flex_row().w_full().items_center().justify_between()
                .child(chip("dlg-blur-prev", "Live Preview", dlg.blur_preview, [&, cur](Window& w) {
                    dlg.blur_preview = !dlg.blur_preview;
                    if (cur->doc.isGaussianBlurActive()) {
                        cur->doc.previewGaussianBlur(dlg.blur_preview ? dlg.blur_radius : 0.0f);
                    }
                    w.notify();
                }))
                .child(chip("dlg-blur-rst", "Reset (6 px)", false, [&, cur](Window& w) {
                    dlg.blur_radius = 6.0f;
                    if (cur->doc.isGaussianBlurActive() && dlg.blur_preview) {
                        cur->doc.previewGaussianBlur(dlg.blur_radius);
                    }
                    w.notify();
                }))
        );
        card.child(std::move(body));
        card.child(
            div().flex().flex_row().w_full().p(10.0f).gap(6.0f).justify_end()
                .bg(pal.bg_chrome).border_t(1.0f, pal.border_hairline)
                .child(modal_action_btn("dlg-blur-cancel", "Cancel", false, pal, [dismiss](Window&) { dismiss(); }))
                .child(modal_action_btn("dlg-blur-ok", "Apply", true, pal, [&, cur](Window& w) {
                    if (cur->doc.isGaussianBlurActive()) {
                        if (!dlg.blur_preview) {
                            cur->doc.previewGaussianBlur(dlg.blur_radius);
                        }
                        cur->doc.commitGaussianBlur();
                        cur->mark_active_thumb_dirty();
                        st.status_message = "Applied Gaussian Blur (" +
                            std::to_string(static_cast<int>(std::lround(dlg.blur_radius))) + " px)";
                    }
                    dlg.active = StudioModalKind::None;
                    w.notify();
                }))
        );
    } else if (dlg.active == StudioModalKind::CorrectionLayer) {
        auto cancel_corr = [&st, cur, &win]() {
            if (!st.dialogs.corr_creating_new &&
                st.dialogs.corr_layer_index >= 0 &&
                st.dialogs.corr_layer_index < cur->doc.count()) {
                cur->doc.setLayerCorrectionParams(st.dialogs.corr_layer_index, st.dialogs.corr_orig_params, false);
            }
            st.dialogs.active = StudioModalKind::None;
            win.notify();
        };

        card.child(modal_header(dlg.corr_creating_new ? "New Adjustment Layer" : "Edit Adjustment Layer", pal, cancel_corr));
        auto body = div().flex().flex_col().w_full().p(12.0f).gap(8.0f);

        auto apply_live = [&, cur]() {
            if (!dlg.corr_creating_new && dlg.corr_layer_index >= 0 && dlg.corr_layer_index < cur->doc.count()) {
                cur->doc.setLayerCorrectionParams(dlg.corr_layer_index, dlg.corr_params, false);
            }
        };
        auto reset_defaults = [&, apply_live]() {
            const auto kind = dlg.corr_params.kind;
            if (kind == prisma::CorrectionKind::Levels) {
                dlg.corr_params = {prisma::CorrectionKind::Levels, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
            } else {
                dlg.corr_params = {};
                dlg.corr_params.kind = kind;
            }
            apply_live();
        };

        if (dlg.corr_creating_new) {
            body.child(
                div().flex().flex_row().w_full().gap(4.0f).flex_wrap()
                    .child(chip("ck-hsl", "Hue / Sat", dlg.corr_params.kind == prisma::CorrectionKind::HueSaturation,
                                [&](Window& w) { dlg.corr_params = {}; dlg.corr_params.kind = prisma::CorrectionKind::HueSaturation; w.notify(); }))
                    .child(chip("ck-bc", "Bright / Contr", dlg.corr_params.kind == prisma::CorrectionKind::BrightnessContrast,
                                [&](Window& w) { dlg.corr_params = {}; dlg.corr_params.kind = prisma::CorrectionKind::BrightnessContrast; w.notify(); }))
                    .child(chip("ck-lvl", "Levels", dlg.corr_params.kind == prisma::CorrectionKind::Levels,
                                [&](Window& w) { dlg.corr_params = {prisma::CorrectionKind::Levels, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f}; w.notify(); }))
                    .child(chip("ck-inv", "Invert", dlg.corr_params.kind == prisma::CorrectionKind::Invert,
                                [&](Window& w) { dlg.corr_params = {}; dlg.corr_params.kind = prisma::CorrectionKind::Invert; w.notify(); }))
            );
        }

        if (dlg.corr_params.kind == prisma::CorrectionKind::HueSaturation) {
            body.child(scrub_bar({
                .id = "corr-hue", .label = "Hue", .suffix = " deg",
                .value = dlg.corr_params.p0, .min_value = -180.0f, .max_value = 180.0f, .step = 1.0f, .decimals = 0, .height = 24.0f,
                .on_change = [&, apply_live](float v) { dlg.corr_params.p0 = v; apply_live(); win.notify(); }
            }, pal));
            body.child(scrub_bar({
                .id = "corr-sat", .label = "Saturation", .suffix = "",
                .value = dlg.corr_params.p1, .min_value = -100.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 24.0f,
                .on_change = [&, apply_live](float v) { dlg.corr_params.p1 = v; apply_live(); win.notify(); }
            }, pal));
            body.child(scrub_bar({
                .id = "corr-lum", .label = "Luminosity", .suffix = "",
                .value = dlg.corr_params.p2, .min_value = -100.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 24.0f,
                .on_change = [&, apply_live](float v) { dlg.corr_params.p2 = v; apply_live(); win.notify(); }
            }, pal));
        } else if (dlg.corr_params.kind == prisma::CorrectionKind::BrightnessContrast) {
            body.child(scrub_bar({
                .id = "corr-br", .label = "Brightness", .suffix = "",
                .value = dlg.corr_params.p0, .min_value = -100.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 24.0f,
                .on_change = [&, apply_live](float v) { dlg.corr_params.p0 = v; apply_live(); win.notify(); }
            }, pal));
            body.child(scrub_bar({
                .id = "corr-ct", .label = "Contrast", .suffix = "",
                .value = dlg.corr_params.p1, .min_value = -100.0f, .max_value = 100.0f, .step = 1.0f, .decimals = 0, .height = 24.0f,
                .on_change = [&, apply_live](float v) { dlg.corr_params.p1 = v; apply_live(); win.notify(); }
            }, pal));
        } else if (dlg.corr_params.kind == prisma::CorrectionKind::Levels) {
            body.child(scrub_bar({
                .id = "corr-inb", .label = "Input Black", .suffix = "",
                .value = dlg.corr_params.p0, .min_value = 0.0f, .max_value = 0.98f, .step = 0.01f, .decimals = 2, .height = 24.0f,
                .on_change = [&, apply_live](float v) { dlg.corr_params.p0 = std::min(v, dlg.corr_params.p2 - 0.01f); apply_live(); win.notify(); }
            }, pal));
            body.child(scrub_bar({
                .id = "corr-gam", .label = "Gamma", .suffix = "",
                .value = dlg.corr_params.p1, .min_value = 0.1f, .max_value = 4.0f, .step = 0.05f, .decimals = 2, .height = 24.0f,
                .on_change = [&, apply_live](float v) { dlg.corr_params.p1 = v; apply_live(); win.notify(); }
            }, pal));
            body.child(scrub_bar({
                .id = "corr-inw", .label = "Input White", .suffix = "",
                .value = dlg.corr_params.p2, .min_value = 0.02f, .max_value = 1.0f, .step = 0.01f, .decimals = 2, .height = 24.0f,
                .on_change = [&, apply_live](float v) { dlg.corr_params.p2 = std::max(v, dlg.corr_params.p0 + 0.01f); apply_live(); win.notify(); }
            }, pal));
            body.child(scrub_bar({
                .id = "corr-outb", .label = "Output Black", .suffix = "",
                .value = dlg.corr_params.p3, .min_value = 0.0f, .max_value = 1.0f, .step = 0.01f, .decimals = 2, .height = 24.0f,
                .on_change = [&, apply_live](float v) { dlg.corr_params.p3 = v; apply_live(); win.notify(); }
            }, pal));
            body.child(scrub_bar({
                .id = "corr-outw", .label = "Output White", .suffix = "",
                .value = dlg.corr_params.p4, .min_value = 0.0f, .max_value = 1.0f, .step = 0.01f, .decimals = 2, .height = 24.0f,
                .on_change = [&, apply_live](float v) { dlg.corr_params.p4 = v; apply_live(); win.notify(); }
            }, pal));
        } else {
            body.child(text("Inverts RGB channels of all layers below.").size(11.5f).color(pal.text_muted));
        }

        card.child(std::move(body));
        card.child(
            div().flex().flex_row().w_full().p(10.0f).gap(6.0f).items_center().justify_between()
                .bg(pal.bg_chrome).border_t(1.0f, pal.border_hairline)
                .child(modal_action_btn("dlg-corr-reset", "Reset", false, pal, [reset_defaults](Window& w) {
                    reset_defaults();
                    w.notify();
                }))
                .child(
                    div().flex().flex_row().gap(6.0f)
                        .child(modal_action_btn("dlg-corr-cancel", "Cancel", false, pal, [cancel_corr](Window&) { cancel_corr(); }))
                        .child(modal_action_btn("dlg-corr-ok", dlg.corr_creating_new ? "Add Layer" : "Apply", true, pal, [&, cur](Window& w) {
                            if (dlg.corr_creating_new) {
                                const char* name = "Adjustment";
                                if (dlg.corr_params.kind == prisma::CorrectionKind::HueSaturation) name = "Hue / Saturation";
                                else if (dlg.corr_params.kind == prisma::CorrectionKind::BrightnessContrast) name = "Brightness / Contrast";
                                else if (dlg.corr_params.kind == prisma::CorrectionKind::Levels) name = "Levels";
                                else if (dlg.corr_params.kind == prisma::CorrectionKind::Invert) name = "Invert";
                                cur->doc.addCorrectionLayer(dlg.corr_params.kind, dlg.corr_params, name);
                                st.status_message = std::string("Added ") + name + " layer";
                            } else if (dlg.corr_layer_index >= 0 && dlg.corr_layer_index < cur->doc.count()) {
                                cur->doc.setLayerCorrectionParams(dlg.corr_layer_index, dlg.corr_params, true);
                                st.status_message = "Updated adjustment layer";
                            }
                            dlg.active = StudioModalKind::None;
                            w.notify();
                        }))
                )
        );
    }
}

} // namespace prisma::desktop::dialogs
