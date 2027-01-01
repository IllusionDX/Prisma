#pragma once

#include <functional>
#include <string>

#include "prismaui/prismaui.h"
#include "studio_state.h"

namespace prisma::desktop::dialogs {

struct ModalActions {
    std::function<void()> on_export_now;
    std::function<void()> on_settings_changed;
    std::function<void(int tab_idx, bool save_first)> on_confirm_close_tab;
};

// Shared modal chrome helpers (pass drag_dlg + win to make the dialog titlebar draggable)
prismaui::Div modal_header(const char* title, const widgets::StudioPalette& pal,
                           const std::function<void()>& dismiss,
                           StudioDialogState* drag_dlg = nullptr,
                           prismaui::Window* drag_win = nullptr,
                           float modal_w = 0.0f);
prismaui::Div modal_action_btn(const char* id, const char* label, bool primary,
                               const widgets::StudioPalette& pal,
                               std::function<void(prismaui::Window&)> fn);

// Individual dialog body builders
void build_document_dialog(prismaui::Div& card, StudioAppState& st, DocumentTab* cur,
                           const widgets::StudioPalette& pal, prismaui::Window& win,
                           const std::function<void()>& dismiss, const ModalActions& actions);
void build_filter_dialog(prismaui::Div& card, StudioAppState& st, DocumentTab* cur,
                         const widgets::StudioPalette& pal, prismaui::Window& win,
                         const std::function<void()>& dismiss);
void build_brush_detail_dialog(prismaui::Div& card, StudioAppState& st,
                               const widgets::StudioPalette& pal, prismaui::Window& win,
                               const std::function<void()>& dismiss);
void build_session_dialog(prismaui::Div& card, StudioAppState& st, DocumentTab* cur,
                          const widgets::StudioPalette& pal, prismaui::Window& win,
                          const std::function<void()>& dismiss);

// Top-level modal dispatcher (returns nullptr when no modal is open)
prismaui::ElementPtr build_active_modal(StudioAppState& st, DocumentTab* cur,
                                        const widgets::StudioPalette& pal,
                                        prismaui::Window& win,
                                        const ModalActions& actions);

} // namespace prisma::desktop::dialogs
