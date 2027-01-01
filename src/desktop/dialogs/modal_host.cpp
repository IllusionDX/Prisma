#include "dialogs/modal_host.h"

#include <algorithm>

namespace prisma::desktop::dialogs {

using namespace prismaui;
using namespace prisma::desktop::widgets;

Div modal_header(const char* title, const StudioPalette& pal,
                 const std::function<void()>& dismiss,
                 StudioDialogState* drag_dlg, Window* drag_win, float modal_w) {
    auto hdr = div().id("studio-modal-header").flex().flex_row().w_full().h(34).px(12.0f)
        .items_center().justify_between()
        .bg(pal.bg_chrome).border_b(1.0f, pal.border_hairline)
        .child(text(title).size(12.5f).color(pal.text))
        .child(
            div().id("modal-close-x").size(22).rounded(2.0f)
                .flex().flex_row().items_center().justify_center()
                .hover_bg(pal.bg_hover).cursor_pointer()
                .on_mouse_down([](MouseDownEvent& ev) { ev.handled = true; })
                .child(text("x").size(12.0f).color(pal.text_muted))
                .on_click([dismiss](ClickEvent&, Window&) { dismiss(); })
        );

    if (drag_dlg && drag_win) {
        const uint64_t hdr_id = element_id("studio-modal-header");
        hdr.cursor_pointer().on_pointer([drag_dlg, drag_win, hdr_id, modal_w](PointerEvent& ev) {
            if (ev.action == PointerAction::Down && ev.button == MouseButton::Left) {
                drag_dlg->modal_dragging = true;
                drag_dlg->modal_drag_anchor = ev.sample.position;
                drag_dlg->modal_drag_start = {drag_dlg->modal_x, drag_dlg->modal_y};
                drag_win->capture_mouse(hdr_id);
                ev.handled = true;
            } else if (ev.action == PointerAction::Move && drag_dlg->modal_dragging) {
                const Size vp = drag_win->viewport_size();
                const float max_x = std::max(0.0f, vp.width - std::max(120.0f, modal_w));
                const float max_y = std::max(0.0f, vp.height - 60.0f);
                drag_dlg->modal_x = std::clamp(
                    drag_dlg->modal_drag_start.x + (ev.sample.position.x - drag_dlg->modal_drag_anchor.x),
                    0.0f, max_x);
                drag_dlg->modal_y = std::clamp(
                    drag_dlg->modal_drag_start.y + (ev.sample.position.y - drag_dlg->modal_drag_anchor.y),
                    0.0f, max_y);
                drag_win->notify();
                ev.handled = true;
            } else if ((ev.action == PointerAction::Up || ev.action == PointerAction::Cancel) &&
                       drag_dlg->modal_dragging) {
                drag_dlg->modal_dragging = false;
                drag_win->release_mouse();
                ev.handled = true;
            }
        });
    }
    return hdr;
}

Div modal_action_btn(const char* id, const char* label, bool primary,
                     const StudioPalette& pal, std::function<void(Window&)> fn) {
    return div().id(id).h(28).px(14.0f).rounded(2.0f)
        .flex().flex_row().items_center().justify_center().cursor_pointer()
        .bg(primary ? pal.bg_selected : pal.bg_control)
        .border_1(primary ? pal.accent : pal.border_control)
        .hover_bg(primary ? pal.accent_fill : pal.bg_hover)
        .child(text(label).size(12.0f).color(primary ? pal.text : pal.text_muted))
        .on_click([fn = std::move(fn)](ClickEvent&, Window& w) { fn(w); });
}

ElementPtr build_active_modal(StudioAppState& st, DocumentTab* cur,
                              const StudioPalette& pal, Window& win,
                              const ModalActions& actions) {
    auto& dlg = st.dialogs;
    if (dlg.active == StudioModalKind::None) return nullptr;

    auto on_settings_changed = actions.on_settings_changed;
    auto dismiss = [&st, cur, &win, on_settings_changed]() {
        if (st.dialogs.active == StudioModalKind::GaussianBlur && cur && cur->doc.isGaussianBlurActive()) {
            cur->doc.cancelGaussianBlur();
            cur->mark_active_thumb_dirty();
        }
        if (st.dialogs.active == StudioModalKind::SubToolDetail) {
            st.save_brushes();
        }
        if (st.dialogs.active == StudioModalKind::UnsavedChanges) {
            st.dialogs.quit_after_close_sequence = false;
        }
        if (st.dialogs.active == StudioModalKind::Preferences && st.dialogs.pref_backup_valid) {
            st.settings = st.dialogs.pref_backup;
            st.dialogs.pref_backup_valid = false;
            st.dialogs.rebinding_action_id.clear();
            if (on_settings_changed) on_settings_changed();
        }
        st.dialogs.modal_dragging = false;
        st.dialogs.modal_pos_kind = StudioModalKind::None;
        st.dialogs.active = StudioModalKind::None;
        win.notify();
    };

    float modal_w = 410.0f;
    float approx_h = 360.0f;
    if (dlg.active == StudioModalKind::SubToolDetail) { modal_w = 740.0f; approx_h = 560.0f; }
    else if (dlg.active == StudioModalKind::Preferences) { modal_w = 680.0f; approx_h = 520.0f; }
    else if (dlg.active == StudioModalKind::ExportOptions) { modal_w = 440.0f; approx_h = 380.0f; }
    else if (dlg.active == StudioModalKind::Session) { modal_w = 440.0f; approx_h = 380.0f; }

    const bool is_draggable_floating =
        (dlg.active == StudioModalKind::SubToolDetail ||
         dlg.active == StudioModalKind::GaussianBlur ||
         dlg.active == StudioModalKind::CorrectionLayer);

    if (is_draggable_floating && dlg.modal_pos_kind != dlg.active) {
        const Size vp = win.viewport_size();
        dlg.modal_x = std::max(12.0f, (vp.width - modal_w) * 0.5f);
        dlg.modal_y = std::max(36.0f, (vp.height - approx_h) * 0.5f);
        dlg.modal_pos_kind = dlg.active;
        dlg.modal_dragging = false;
    }

    auto card = div().id("studio-modal-card").flex().flex_col()
        .w(modal_w).rounded(4.0f).bg(pal.bg_panel).border_1(pal.border_control).shadow_lg()
        .on_mouse_down([](MouseDownEvent& ev) { ev.handled = true; });

    switch (dlg.active) {
    case StudioModalKind::NewDocument:
    case StudioModalKind::CanvasSize:
    case StudioModalKind::ImageResolution:
    case StudioModalKind::ExportOptions:
    case StudioModalKind::Preferences:
    case StudioModalKind::UnsavedChanges:
        build_document_dialog(card, st, cur, pal, win, dismiss, actions);
        break;
    case StudioModalKind::GaussianBlur:
    case StudioModalKind::CorrectionLayer:
        build_filter_dialog(card, st, cur, pal, win, dismiss);
        break;
    case StudioModalKind::SubToolDetail:
        build_brush_detail_dialog(card, st, pal, win, dismiss);
        break;
    case StudioModalKind::Session:
        build_session_dialog(card, st, cur, pal, win, dismiss);
        break;
    case StudioModalKind::None:
        return nullptr;
    }

    if (is_draggable_floating) {
        card.absolute().left(dlg.modal_x).top(dlg.modal_y);
        auto layer = div().inset_0()
            .on_dismiss(dismiss)
            .child(std::move(card));
        return deferred(std::move(layer)).into_any();
    }

    auto backdrop = div().inset_0().flex().flex_col().items_center().justify_center()
        .bg(Color{0.0f, 0.0f, 0.0f, 0.45f})
        .on_dismiss(dismiss)
        .on_mouse_down([dismiss](MouseDownEvent& ev) {
            ev.handled = true;
            dismiss();
        })
        .child(std::move(card));

    return deferred(std::move(backdrop)).into_any();
}

} // namespace prisma::desktop::dialogs
