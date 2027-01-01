#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "dock/dock_workspace.h"
#include "icons.h"
#include "prismaui/prismaui.h"
#include "net/session_manager.h"
#include "app_actions.h"
#include "brush_library.h"
#include "app_settings.h"
#include "document_session.h"
#include "widgets/widgets.h"

namespace prisma::desktop {

enum class StudioModalKind : uint8_t {
    None = 0,
    NewDocument = 1,
    GaussianBlur = 2,
    CorrectionLayer = 3,
    CanvasSize = 4,
    ImageResolution = 5,
    SubToolDetail = 6,
    ExportOptions = 7,
    Preferences = 8,
    UnsavedChanges = 9,
    Session = 10
};

// Physical measurement unit used in NewDocument, CanvasSize, and ImageResolution dialogs.
enum class MeasureUnit : uint8_t {
    Pixels = 0,
    Centimeters = 1,
    Millimeters = 2,
    Inches = 3
};

inline const char* measure_unit_suffix(MeasureUnit u) {
    switch (u) {
    case MeasureUnit::Centimeters: return " cm";
    case MeasureUnit::Millimeters: return " mm";
    case MeasureUnit::Inches:      return " in";
    case MeasureUnit::Pixels:      break;
    }
    return " px";
}

inline int measure_unit_decimals(MeasureUnit u) {
    return (u == MeasureUnit::Pixels) ? 0 : 2;
}

inline float px_to_unit(int px, float dpi, MeasureUnit u) {
    const float safe_dpi = std::max(1.0f, dpi);
    switch (u) {
    case MeasureUnit::Inches:      return static_cast<float>(px) / safe_dpi;
    case MeasureUnit::Centimeters: return (static_cast<float>(px) / safe_dpi) * 2.54f;
    case MeasureUnit::Millimeters: return (static_cast<float>(px) / safe_dpi) * 25.4f;
    case MeasureUnit::Pixels:      break;
    }
    return static_cast<float>(px);
}

inline int unit_to_px(float val, float dpi, MeasureUnit u, int min_px, int max_px) {
    const float safe_dpi = std::max(1.0f, dpi);
    float px = val;
    switch (u) {
    case MeasureUnit::Inches:      px = val * safe_dpi; break;
    case MeasureUnit::Centimeters: px = (val / 2.54f) * safe_dpi; break;
    case MeasureUnit::Millimeters: px = (val / 25.4f) * safe_dpi; break;
    case MeasureUnit::Pixels:      break;
    }
    return std::clamp(static_cast<int>(std::lround(px)), min_px, max_px);
}

struct BrushScratchpad {
    prisma::Document doc;
    prisma::Painter painter;
    prismaui::TextureHandle tex{};
    bool initialized = false;
    bool needs_full_upload = true;
    bool painting = false;
    int backdrop_mode = 0; // 0 = Dark Slate, 1 = Light Paper, 2 = Checkerboard

    void init_or_clear() {
        doc.reset(420, 120, prisma::PixelFormat{}, 72.0);
        doc.addLayer("Stroke", 0);
        doc.setActiveIndex(0);
        doc.clearHistory();
        doc.markAllDirty();
        painter.setRasterBackend(prisma::RasterBackendKind::Avx2);
        initialized = true;
        needs_full_upload = true;
    }

    void sync_gpu(prismaui::GpuContext& gpu) {
        if (!initialized) init_or_clear();
        const int w = doc.width(), h = doc.height();
        if (!tex.valid() || tex.width != w || tex.height != h || tex.device_epoch != gpu.device_epoch()) {
            if (tex.valid()) gpu.destroy_texture(tex);
            tex = gpu.create_rgba8_texture(w, h, nullptr);
            needs_full_upload = true;
        }
        if (!tex.valid()) return;
        struct UploadCtx { prismaui::GpuContext* gpu; prismaui::TextureHandle tex; } uctx{&gpu, tex};
        auto cb = [](void* user, int x, int y, int tw, int th, const uint8_t* data, int pitch) {
            auto* c = static_cast<UploadCtx*>(user);
            c->gpu->update_rgba8_texture(c->tex, x, y, tw, th, data, pitch);
        };
        if (needs_full_upload || doc.hasPendingDirtyTiles()) {
            painter.syncMaskToHost();
            doc.consumeViewportDirtyTilesPremulRgba8(needs_full_upload, cb, &uctx);
            needs_full_upload = false;
        }
    }

    void destroy_gpu(prismaui::GpuContext& gpu) {
        if (tex.valid()) gpu.destroy_texture(tex);
    }
};

struct StudioDialogState {
    StudioModalKind active = StudioModalKind::None;

    // New Document options
    int new_width = 1920;
    int new_height = 1080;
    float new_dpi = 300.0f;
    MeasureUnit new_unit = MeasureUnit::Pixels;
    bool new_dpi_per_cm = false;
    int new_bg_kind = 0;        // 0=White, 1=Dark, 2=Transparent
    int new_color_mode = 0;     // 0=RGB, 1=CMYK
    int new_depth = 0;          // 0=Int8, 1=Int16, 2=Half, 3=Float

    // Gaussian Blur live preview
    float blur_radius = 6.0f;
    bool blur_preview = true;

    // Correction Layer editor
    int corr_layer_index = -1;
    bool corr_creating_new = false;
    prisma::CorrectionParams corr_params{};
    prisma::CorrectionParams corr_orig_params{};

    // Canvas Size
    int canvas_w = 1600;
    int canvas_h = 1200;
    int canvas_orig_w = 1600;
    int canvas_orig_h = 1200;
    MeasureUnit canvas_unit = MeasureUnit::Pixels;
    bool canvas_relative = false;
    int canvas_ext_kind = 0; // 0=Transparent, 1=White, 2=Secondary
    int canvas_anchor_x = 1;
    int canvas_anchor_y = 1;

    // Image Resolution
    int img_w = 1600;
    int img_h = 1200;
    int img_orig_w = 1600;
    int img_orig_h = 1200;
    float img_dpi = 300.0f;
    float img_aspect = 1600.0f / 1200.0f;
    MeasureUnit img_unit = MeasureUnit::Pixels;
    bool img_lock_aspect = true;
    bool img_resample = true;
    int img_interp = 3;

    // Preferences dialog
    int pref_tab = 0; // 0=Interface, 1=Tablet & Stylus, 2=Performance, 3=Author & Metadata
    StudioSettings pref_backup{};
    bool pref_backup_valid = false;
    std::string rebinding_action_id;

    // Sub Tool Detail modal (14 categories + scroll + live BrushScratchpad)
    int detail_tab = 0;
    float detail_scroll_y = 0.0f;
    float detail_max_scroll = 0.0f;
    BrushScratchpad scratchpad{};
    prismaui::Vec2 scratchpad_hover_pos{};
    bool scratchpad_cursor_in = false;

    // Floating modal drag state (SubToolDetail, GaussianBlur, CorrectionLayer)
    StudioModalKind modal_pos_kind = StudioModalKind::None;
    float modal_x = 0.0f;
    float modal_y = 0.0f;
    bool modal_dragging = false;
    prismaui::Vec2 modal_drag_anchor{};
    prismaui::Vec2 modal_drag_start{};

    // Unsaved Changes prompt & OS window close veto chain
    int pending_close_tab = -1;
    std::string pending_close_title;
    bool quit_after_close_sequence = false;

    // Live multiplayer session dialog
    int session_tab = 0; // 0 = Host, 1 = Join
    std::string session_display_name = "Artist";
    std::string session_port_buf = "7777";
    std::string session_join_code_buf;
    bool session_use_cloudflare = true;
    std::string session_error_msg;
};

struct StudioAppState {
    IconLibrary icons;
    StudioSettings settings{};
    BrushLibrary brush_lib{};
    EngineBrushPreviewCache brush_previews{};

    std::vector<std::unique_ptr<DocumentTab>> tabs;
    int active_tab = -1;
    uint64_t next_doc_id = 1;
    bool allow_immediate_quit = false;

    // Authoritative multiplayer session manager (Host P2P / Dedicated Server / Client)
    prisma::net::SessionManager session_mgr{};
    prisma::net::SessionOp active_net_stroke{};
    bool recording_net_stroke = false;
    bool share_allow_borrow = true;
    bool share_allow_copy = true;
    std::string last_broadcast_brush_name;
    bool last_broadcast_allow_borrow = true;
    bool last_broadcast_allow_copy = true;

    // Layout geometry & recursive dock workspace state
    dock::DockLayoutModel dock_layout{};
    dock::DockInteractionState dock_ui{};
    float left_width = 256.0f;
    float right_width = 268.0f;
    bool dragging_left = false;
    bool dragging_right = false;
    prismaui::Vec2 blend_btn_pos{800.0f, 460.0f};

    // Active tool & brush library UI state
    ActiveTool tool = ActiveTool::Brush;
    int active_preset = 0;
    bool brush_advanced_open = false;
    bool subtool_favorites_only = false;
    int subtool_ctx_preset = -1;
    int subtool_ctx_folder = -1;
    prismaui::Vec2 subtool_ctx_pos{};
    std::string renaming_preset_id;
    std::string renaming_preset_buf;
    std::string renaming_folder_id;
    std::string renaming_folder_buf;
    std::string capturing_preset_shortcut_id;
    std::string capturing_folder_shortcut_id;

    // Fill Bucket settings
    int fill_tolerance = 24;
    int fill_antialias = 2;

    // Magic Fill settings
    float magic_fill_radius = 28.0f;
    int magic_fill_tolerance = 24;
    int magic_fill_gap = 2;
    int magic_fill_lines_from = 0;
    bool magic_fill_under_lines = true;
    bool magic_fill_erase = false;
    bool magic_filling = false;
    prismaui::Vec2 magic_fill_prev{};

    // Gradient settings
    std::vector<widgets::GradientStopUi> grad_stops = {
        {0.0f, prismaui::rgb(0x1D1A28)},
        {1.0f, prismaui::rgb(0x9A7CE8)}
    };
    int grad_selected_stop = 0;
    int grad_shape = 0;
    int grad_repeat = 0;
    int grad_space = 1;
    prisma::BlendMode grad_blend = prisma::BlendMode::Normal;
    float grad_opacity = 1.0f;
    bool grad_reverse = false;
    bool grad_dither = true;
    bool grad_dragging = false;
    prismaui::Vec2 grad_start_doc{};
    prismaui::Vec2 grad_end_doc{};

    // Liquify settings & interactive state
    int liquify_mode = 0;
    float liquify_radius = 60.0f;
    float liquify_strength = 0.55f;
    float liquify_hardness = 0.45f;
    bool liquify_multi_layer = false;
    bool liquify_dragging = false;
    prismaui::Vec2 liquify_prev_doc{};

    // Selection settings & drag state
    int sel_op = 0;
    int wand_tolerance = 24;
    bool wand_sample_all = true;
    bool sel_dragging = false;
    prismaui::Vec2 sel_start_doc{};
    prismaui::Vec2 sel_cur_doc{};
    std::vector<float> lasso_pts;

    // Free Transform interactive state
    float xf_quad[8] = {};
    float xf_orig_quad[8] = {};
    float xf_pivot_x = 0.0f;
    float xf_pivot_y = 0.0f;
    float xf_orig_pivot_x = 0.0f;
    float xf_orig_pivot_y = 0.0f;
    int xf_mode = 0; // 0=Free, 1=Scale/Rotate, 2=Skew, 3=Perspective
    int xf_interp = 1;
    int xf_hover_handle = -1;
    int xf_drag_mode = -1;
    float xf_init_quad[8] = {};
    prismaui::Vec2 xf_drag_start_doc{};

    // Modal dialogs state
    StudioDialogState dialogs{};

    // Color state
    float hue_deg = 215.0f;
    float sat = 0.72f;
    float val = 0.92f;
    prismaui::Color primary_color = hsv_to_rgb(215.0f, 0.72f, 0.92f);
    prismaui::Color secondary_color = prismaui::rgb(0xFFFFFF);
    bool transparent_color_active = false;
    int color_sliders_mode = 0; // 0=Compact, 1=HSV, 2=RGB
    widgets::ColorWheelCache wheel_cache{};

    // Interactive canvas state & temporary hold modifiers
    prismaui::FocusHandle canvas_focus{};
    bool space_held = false;
    bool ctrl_held = false;
    bool alt_held = false;
    bool r_held = false;
    bool shift_held = false;
    bool eyedropping = false;
    bool painting = false;
    bool panning = false;
    prismaui::Vec2 pan_last_pos{};
    bool scrub_zooming = false;
    bool scrub_zoom_out = false;
    prismaui::Vec2 scrub_zoom_anchor{};
    float scrub_zoom_start_z = 1.0f;
    bool rotating_view = false;
    float rotate_start_pointer_rad = 0.0f;
    float rotate_start_view_deg = 0.0f;
    bool resizing_brush = false;
    prismaui::Vec2 resize_anchor{};
    float resize_start_px = 14.0f;
    prismaui::Vec2 hover_canvas_pos{};
    prismaui::Vec2 hover_doc_pos{};
    bool cursor_in_canvas = false;
    float last_pressure = 0.0f;
    float last_raw_pressure = 0.0f;
    float last_tilt_x = 0.0f;
    float last_tilt_y = 0.0f;
    bool last_input_stylus = false;
    std::chrono::steady_clock::time_point stroke_start_time{};

    // Menus, popups, layer DnD/context/rename & timer handles
    prismaui::TimerId ants_timer_id = 0;
    bool dark_theme = true;
    int open_menu = -1;
    bool blend_dropdown_open = false;
    int layer_ctx_index = -1;
    prismaui::Vec2 layer_ctx_pos{};
    uint64_t renaming_layer_id = 0;
    std::string renaming_layer_buf;
    int layer_dnd_target_idx = -1;
    int layer_dnd_zone = 0; // 0=None, 1=Above, 2=Below, 3=IntoFolder
    float left_scroll_y = 0.0f;
    float left_max_scroll = 0.0f;
    float layer_scroll_y = 0.0f;
    float layer_max_scroll = 0.0f;
    float blend_scroll_y = 0.0f;
    float blend_max_scroll = 0.0f;
    std::string status_message = "Ready";

    StudioAppState() {
        build_default_brush_library(brush_lib);
    }

    DocumentTab* current_tab() {
        if (active_tab < 0 || active_tab >= static_cast<int>(tabs.size())) return nullptr;
        return tabs[active_tab].get();
    }

    std::vector<BrushPreset>& presets() { return brush_lib.presets; }
    const std::vector<BrushPreset>& presets() const { return brush_lib.presets; }

    BrushPreset& current_preset() {
        if (brush_lib.presets.empty()) build_default_brush_library(brush_lib);
        active_preset = std::clamp(active_preset, 0, static_cast<int>(brush_lib.presets.size()) - 1);
        brush_lib.active_preset_id = brush_lib.presets[static_cast<size_t>(active_preset)].id;
        return brush_lib.presets[static_cast<size_t>(active_preset)];
    }

    void select_preset(int idx) {
        if (brush_lib.presets.empty()) return;
        active_preset = std::clamp(idx, 0, static_cast<int>(brush_lib.presets.size()) - 1);
        const auto& bp = brush_lib.presets[static_cast<size_t>(active_preset)];
        brush_lib.active_preset_id = bp.id;
        if (const int fi = brush_lib.find_folder_index(bp.folder_id); fi >= 0) {
            brush_lib.folders[static_cast<size_t>(fi)].last_brush_id = bp.id;
        }
        if (bp.is_fill_preset) {
            tool = ActiveTool::Fill;
            fill_tolerance = bp.fill_tolerance;
            fill_antialias = bp.antialias;
        } else if (bp.is_eraser) {
            tool = ActiveTool::Eraser;
        } else {
            tool = ActiveTool::Brush;
        }
    }

    void save_brushes() const {
        save_brush_library(brush_lib);
    }

    int duplicate_preset(int idx) {
        if (idx < 0 || idx >= static_cast<int>(brush_lib.presets.size())) return active_preset;
        BrushPreset copy = brush_lib.presets[static_cast<size_t>(idx)];
        copy.id = brush_lib.make_unique_preset_id("custom");
        copy.name += " Copy";
        copy.is_builtin = false;
        copy.shortcut_key.clear();
        if (copy.tip.valid() && copy.tip_id.rfind("custom:", 0) == 0) {
            copy.tip_id = "custom:" + copy.id;
        }
        if (copy.texture.valid() && copy.texture_id.rfind("custom:", 0) == 0) {
            copy.texture_id = "custom:" + copy.id;
        }
        const int insert_at = idx + 1;
        brush_lib.presets.insert(brush_lib.presets.begin() + insert_at, std::move(copy));
        select_preset(insert_at);
        save_brushes();
        return insert_at;
    }

    bool delete_preset(int idx) {
        if (idx < 0 || idx >= static_cast<int>(brush_lib.presets.size())) return false;
        if (brush_lib.presets.size() <= 1 || brush_lib.presets[static_cast<size_t>(idx)].is_builtin) return false;
        brush_lib.presets.erase(brush_lib.presets.begin() + idx);
        select_preset(std::clamp(active_preset >= idx ? active_preset - 1 : active_preset,
                                 0, static_cast<int>(brush_lib.presets.size()) - 1));
        save_brushes();
        return true;
    }

    void cleanup_transient_brushes() {
        const std::string cur_id =
            (active_preset >= 0 && active_preset < static_cast<int>(brush_lib.presets.size()))
                ? brush_lib.presets[static_cast<size_t>(active_preset)].id
                : std::string();
        brush_lib.presets.erase(
            std::remove_if(brush_lib.presets.begin(), brush_lib.presets.end(),
                           [](const BrushPreset& p) { return p.is_transient; }),
            brush_lib.presets.end());
        if (brush_lib.presets.empty()) build_default_brush_library(brush_lib);
        int idx = brush_lib.find_preset_index(cur_id);
        if (idx < 0) idx = 0;
        select_preset(idx);
        last_broadcast_brush_name.clear();
    }

    prisma::RasterBackendKind configured_raster_backend() const {
        switch (settings.raster_backend) {
        case 0: return prisma::RasterBackendKind::Auto;
        case 1: return prisma::RasterBackendKind::Scalar;
        case 3: return prisma::RasterBackendKind::VulkanCompute;
        case 2:
        default: return prisma::RasterBackendKind::Avx2;
        }
    }

    void apply_performance_settings_to_tab(DocumentTab& tab) const {
        const size_t budget_bytes = static_cast<size_t>(std::clamp(settings.undo_budget_mb, 64, 2048)) * 1024ULL * 1024ULL;
        tab.doc.setHistoryBudget(budget_bytes);
        tab.painter.setRasterBackend(configured_raster_backend());
    }

    void apply_performance_settings_all_tabs() {
        for (auto& t : tabs) {
            if (t) apply_performance_settings_to_tab(*t);
        }
    }

    ExportOptionsConfig effective_export_options() const {
        ExportOptionsConfig eo = settings.export_opts;
        eo.author = settings.author;
        eo.copyright = settings.copyright;
        eo.license = settings.license;
        return eo;
    }

    void create_new_document(int w = 1600, int h = 1200, double dpi = prisma::kDefaultDpi,
                             uint32_t bg_rgba = 0xFFFFFFFFu,
                             prisma::PixelFormat fmt = prisma::PixelFormat{}) {
        auto tab = std::make_unique<DocumentTab>();
        tab->id = next_doc_id++;
        tab->title = "Untitled " + std::to_string(tab->id);
        tab->init_blank(w, h, dpi, bg_rgba, fmt);
        tab->fit_on_next_layout = settings.fit_on_open;
        apply_performance_settings_to_tab(*tab);
        tabs.push_back(std::move(tab));
        active_tab = static_cast<int>(tabs.size()) - 1;
        status_message = "Created " + std::to_string(w) + "x" + std::to_string(h) + " (" +
                         prisma::namesOf(fmt).name + ") canvas";
    }

    void adopt_opened_tab(std::unique_ptr<DocumentTab> tab) {
        if (!tab) return;
        tab->fit_on_next_layout = settings.fit_on_open;
        apply_performance_settings_to_tab(*tab);
        tabs.push_back(std::move(tab));
        active_tab = static_cast<int>(tabs.size()) - 1;
    }

    void close_tab_immediate(int idx, prismaui::GpuContext& gpu) {
        if (idx < 0 || idx >= static_cast<int>(tabs.size())) return;
        tabs[idx]->destroy_gpu(gpu);
        tabs.erase(tabs.begin() + idx);
        active_tab = tabs.empty() ? -1 : std::clamp(active_tab, 0, static_cast<int>(tabs.size()) - 1);
    }

    void request_close_tab(int idx, prismaui::GpuContext& gpu) {
        if (idx < 0 || idx >= static_cast<int>(tabs.size())) return;
        if (tabs[idx]->doc.isModified()) {
            dialogs.quit_after_close_sequence = false;
            dialogs.pending_close_tab = idx;
            dialogs.pending_close_title = tabs[idx]->title;
            dialogs.active = StudioModalKind::UnsavedChanges;
            return;
        }
        close_tab_immediate(idx, gpu);
    }

    int first_modified_tab_index() const {
        for (int i = 0; i < static_cast<int>(tabs.size()); ++i) {
            if (tabs[i] && tabs[i]->doc.isModified()) return i;
        }
        return -1;
    }

    // Returns true if the application has zero dirty tabs and may close immediately;
    // otherwise opens UnsavedChanges for the first modified tab and returns false (vetoing OS close).
    bool try_request_app_close(prismaui::Window& w) {
        if (allow_immediate_quit) return true;
        for (auto& t : tabs) {
            if (t) finish_active_sessions(t.get(), true);
        }
        const int dirty_idx = first_modified_tab_index();
        if (dirty_idx >= 0) {
            active_tab = dirty_idx;
            dialogs.quit_after_close_sequence = true;
            dialogs.pending_close_tab = dirty_idx;
            dialogs.pending_close_title = tabs[dirty_idx]->title;
            dialogs.active = StudioModalKind::UnsavedChanges;
            w.notify();
            return false;
        }
        settings.dark_theme = dark_theme;
        settings.left_width = left_width;
        settings.right_width = right_width;
        allow_immediate_quit = true;
        return true;
    }

    void finish_active_sessions(DocumentTab* tab, bool commit = true) {
        if (!tab) return;
        if (tab->doc.isLiquifyActive()) {
            if (commit) tab->doc.endLiquify();
            else tab->doc.cancelLiquify();
            tab->mark_all_thumbs_dirty();
        }
        if (tab->doc.isTransformActive()) {
            if (commit) tab->doc.commitTransform();
            else tab->doc.cancelTransform();
            tab->mark_active_thumb_dirty();
        }
        xf_drag_mode = -1;
        liquify_dragging = false;
    }

    void start_transform(DocumentTab& tab) {
        if (tab.doc.isLiquifyActive()) tab.doc.endLiquify();
        if (tab.doc.isTransformActive()) return;
        int32_t b[4] = {};
        if (!tab.doc.beginTransform(b)) {
            status_message = "Nothing to transform on active layer";
            return;
        }
        const float x0 = static_cast<float>(b[0]);
        const float y0 = static_cast<float>(b[1]);
        const float x1 = x0 + static_cast<float>(std::max(1, b[2]));
        const float y1 = y0 + static_cast<float>(std::max(1, b[3]));
        xf_quad[0] = x0; xf_quad[1] = y0;
        xf_quad[2] = x1; xf_quad[3] = y0;
        xf_quad[4] = x1; xf_quad[5] = y1;
        xf_quad[6] = x0; xf_quad[7] = y1;
        std::memcpy(xf_init_quad, xf_quad, sizeof(xf_quad));
        xf_pivot_x = (x0 + x1) * 0.5f;
        xf_pivot_y = (y0 + y1) * 0.5f;
        xf_hover_handle = -1;
        xf_drag_mode = -1;
        tab.doc.setTransformOverlay(xf_quad, xf_pivot_x, xf_pivot_y, -1);
        status_message = "Free Transform: drag corners/edges, Ctrl+corner perspective, Enter to apply";
    }

    void sync_painter_from_preset(prisma::Painter& painter) {
        apply_preset_to_painter(current_preset(), pack_rgba8(secondary_color), painter);
    }

    void sync_painter_settings(DocumentTab& tab) {
        sync_painter_from_preset(tab.painter);
    }

    void set_primary_from_hsv() {
        primary_color = hsv_to_rgb(hue_deg, sat, val);
    }

    void set_primary_color(prismaui::Color c) {
        primary_color = c;
        rgb_to_hsv(c, hue_deg, sat, val);
    }
};

// Shared compact UI helper used by panels and dialogs, with optional click-to-collapse toggle.
inline prismaui::Div build_section_header(const char* title, const std::string& right_note,
                                          const widgets::StudioPalette& pal,
                                          bool* toggle_flag = nullptr,
                                          const char* toggle_id = nullptr) {
    using namespace prismaui;
    auto left = div().flex().flex_row().items_center().gap_rem(0.35f);
    if (toggle_flag != nullptr) {
        left.child(text(*toggle_flag ? "v" : ">").size_rem(0.65f).color(pal.text_dim));
    }
    left.child(text(title).size_rem(0.75f).color(pal.text_muted));

    auto h = div().flex().flex_row().w_full().h_rem(1.625f).px_rem(0.5f).items_center().justify_between()
        .bg(pal.bg_chrome).border_b(1.0f, pal.border_hairline)
        .child(std::move(left));
    if (!right_note.empty()) {
        h.child(text(right_note).size_rem(0.66f).tabular_nums().color(pal.text_dim));
    }
    if (toggle_flag != nullptr) {
        if (toggle_id) h.id(toggle_id);
        h.cursor_pointer().hover_bg(pal.bg_hover)
            .on_click([toggle_flag](ClickEvent&, Window& w) {
                *toggle_flag = !(*toggle_flag);
                w.notify();
            });
    }
    return h;
}

inline prismaui::Div build_chip_button(const char* id, const char* label, bool active,
                                       const widgets::StudioPalette& pal,
                                       std::function<void(prismaui::Window&)> fn) {
    using namespace prismaui;
    return div().id(id).h_rem(1.375f).px_rem(0.44f).rounded(2.0f)
        .flex().flex_row().items_center().justify_center().cursor_pointer()
        .bg(active ? pal.bg_selected : pal.bg_control)
        .border_1(active ? pal.accent_muted : pal.border_hairline)
        .hover_bg(active ? pal.bg_selected : pal.bg_hover)
        .child(text(label).size_rem(0.69f).color(active ? pal.accent : pal.text_muted))
        .on_click([fn = std::move(fn)](ClickEvent&, Window& w) { fn(w); });
}

} // namespace prisma::desktop
