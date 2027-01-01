#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

#include "dialogs/modal_host.h"
#include "panels/panels.h"
#include "app_actions.h"
#include "document_io.h"
#include "app_settings.h"
#include "app_state.h"

using namespace prismaui;
using namespace prisma::desktop;
using namespace prisma::desktop::widgets;

namespace {


bool save_tab_as_dialog(StudioAppState& st, DocumentTab& tab, Window& w, bool native_default) {
    const ExportOptionsConfig eo = st.effective_export_options();
    const int fi = native_default ? 10 : std::clamp(eo.format_index, 0, 10);

    std::string stem = tab.file_path.empty()
        ? tab.title
        : std::filesystem::path(tab.file_path).stem().string();
    if (stem.empty()) stem = "Untitled";

    FileDialogOptions fopts{};
    fopts.title = native_default ? "Save Document As" : "Export Document";
    fopts.default_name = stem + export_format_default_ext(fi);
    fopts.filters = {
        {"Prisma Document", "*.prisma"},
        {"Photoshop Document", "*.psd"},
        {"PNG Image", "*.png"},
        {"JPEG Image", "*.jpg"},
#ifdef PRISMA_HAVE_WEBP
        {"WebP Image", "*.webp"},
#endif
        {"TIFF Image", "*.tif"},
#ifdef PRISMA_HAVE_JXL
        {"JPEG XL Image", "*.jxl"},
#endif
        {"BMP Image", "*.bmp"},
        {"Windows Icon / Cursor", "*.ico;*.cur"},
        {"Portable Pixmap", "*.ppm;*.pgm;*.pbm"},
        {"X11 Bitmap / Pixmap", "*.xbm;*.xpm"}
    };
    if (auto path = w.save_file_dialog(fopts)) {
        if (export_document_file(tab, *path, eo)) {
            st.settings.push_recent(*path);
            save_studio_settings(st.settings);
            st.status_message = "Saved " + *path;
            return true;
        }
        st.status_message = "Failed to save " + *path;
    }
    return false;
}

bool save_tab_in_place_or_prompt(StudioAppState& st, DocumentTab& tab, Window& w) {
    if (is_in_place_writable_path(tab.file_path)) {
        const ExportOptionsConfig eo = st.effective_export_options();
        if (export_document_file(tab, tab.file_path, eo)) {
            tab.doc.markSaved();
            st.settings.push_recent(tab.file_path);
            save_studio_settings(st.settings);
            st.status_message = "Saved " + tab.file_path;
            return true;
        }
        st.status_message = "Failed to save " + tab.file_path;
        return false;
    }
    return save_tab_as_dialog(st, tab, w, true);
}

int import_brush_path(StudioAppState& st, const std::string& path) {
    std::string ext = std::filesystem::path(path).extension().string();
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    std::string err;
    auto finalize_imported = [&](BrushPreset& bp) {
        bp.id = st.brush_lib.make_unique_preset_id("imported");
        if (bp.tip.valid()) bp.tip_id = "custom:" + bp.id;
        if (bp.texture.valid()) bp.texture_id = "custom:" + bp.id;
        if (const int fi = st.brush_lib.find_folder_index(bp.folder_id); fi >= 0) {
            st.brush_lib.folders[static_cast<size_t>(fi)].expanded = true;
        }
    };
    if (ext == ".sut") {
        BrushPreset bp{};
        if (import_sut_brush(path, bp, err)) {
            finalize_imported(bp);
            st.brush_lib.presets.push_back(std::move(bp));
            st.select_preset(static_cast<int>(st.brush_lib.presets.size()) - 1);
            st.save_brushes();
            return 1;
        }
    } else if (ext == ".abr") {
        std::vector<BrushPreset> batch;
        int n = import_abr_brushes(path, batch, err);
        if (n > 0) {
            const int first_idx = static_cast<int>(st.brush_lib.presets.size());
            for (auto& bp : batch) {
                finalize_imported(bp);
                st.brush_lib.presets.push_back(std::move(bp));
            }
            st.select_preset(first_idx);
            st.save_brushes();
            return n;
        }
    }
    return 0;
}

void register_studio_actions(StudioAppState& st, Window& win) {
    apply_studio_key_bindings(win, st.settings.key_bindings);

    win.on_close_requested([&st](Window& w) -> bool {
        return st.try_request_app_close(w);
    });

    win.on_action("app::quit", [&st](Window& w) {
        st.open_menu = -1;
        if (st.try_request_app_close(w)) {
            w.quit();
        }
    });
    win.on_action("app::preferences", [&st](Window& w) {
        st.open_menu = -1;
        st.dialogs.pref_backup = st.settings;
        st.dialogs.pref_backup_valid = true;
        st.dialogs.active = StudioModalKind::Preferences;
        w.notify();
    });
    win.on_action("file::new_dialog", [&st](Window& w) {
        st.open_menu = -1;
        st.dialogs.new_width = st.settings.default_new_width;
        st.dialogs.new_height = st.settings.default_new_height;
        st.dialogs.new_dpi = st.settings.default_new_dpi;
        st.dialogs.new_color_mode = st.settings.default_color_mode;
        st.dialogs.new_depth = st.settings.default_depth;
        st.dialogs.active = StudioModalKind::NewDocument;
        w.notify();
    });
    win.on_action("file::close_tab", [&st](Window& w) {
        st.open_menu = -1;
        if (st.active_tab >= 0) st.request_close_tab(st.active_tab, w.gpu());
        w.notify();
    });
    win.on_action("window::next_tab", [&st](Window& w) {
        st.open_menu = -1;
        if (st.tabs.size() > 1) {
            st.active_tab = (st.active_tab + 1) % static_cast<int>(st.tabs.size());
        }
        w.notify();
    });
    win.on_action("window::prev_tab", [&st](Window& w) {
        st.open_menu = -1;
        if (st.tabs.size() > 1) {
            const int n = static_cast<int>(st.tabs.size());
            st.active_tab = (st.active_tab - 1 + n) % n;
        }
        w.notify();
    });
    win.on_action("file::open", [&st](Window& w) {
        st.open_menu = -1;
        FileDialogOptions fopts{};
        fopts.title = "Open Image or Document";
        fopts.filters = {
            {"Supported Documents & Images",
             "*.prisma;*.clip;*.psd;*.psb;*.png;*.jpg;*.jpeg;*.webp;*.tif;*.tiff;*.jxl;*.bmp;*.gif;*.ico;*.cur;*.ppm;*.pgm;*.pbm;*.xbm;*.xpm"},
            {"All Files", "*.*"}
        };
        for (const auto& path : w.open_files_dialog(fopts)) {
            if (is_supported_brush_extension_io(path)) {
                int n = import_brush_path(st, path);
                if (n > 0) st.status_message = "Imported " + std::to_string(n) + " brush preset(s)";
                continue;
            }
            if (auto tab = open_document_file(st.next_doc_id++, path)) {
                st.adopt_opened_tab(std::move(tab));
                st.settings.push_recent(path);
                save_studio_settings(st.settings);
                st.status_message = "Opened " + path;
            }
        }
        w.notify();
    });
    win.on_action("file::save", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* tab = st.current_tab()) {
            st.finish_active_sessions(tab, true);
            save_tab_in_place_or_prompt(st, *tab, w);
        }
        w.notify();
    });
    win.on_action("file::save_as", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* tab = st.current_tab()) {
            st.finish_active_sessions(tab, true);
            save_tab_as_dialog(st, *tab, w, true);
        }
        w.notify();
    });
    win.on_action("file::export_options", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* tab = st.current_tab()) {
            st.finish_active_sessions(tab, true);
            st.dialogs.active = StudioModalKind::ExportOptions;
        }
        w.notify();
    });
    win.on_action("brush::import", [&st](Window& w) {
        st.open_menu = -1;
        FileDialogOptions fopts{};
        fopts.title = "Import Brushes (.sut / .abr)";
        fopts.filters = {
            {"Brush Files", "*.sut;*.abr"},
            {"Sub Tool (.sut)", "*.sut"},
            {"Photoshop Brushes (.abr)", "*.abr"}
        };
        int imported_count = 0;
        for (const auto& path : w.open_files_dialog(fopts)) {
            imported_count += import_brush_path(st, path);
        }
        if (imported_count > 0) {
            st.status_message = "Imported " + std::to_string(imported_count) + " brush preset(s)";
        }
        w.notify();
    });

    auto do_redo = [&st](Window& w) {
        st.open_menu = -1;
        if (auto* tab = st.current_tab(); tab && tab->doc.canRedo()) {
            st.finish_active_sessions(tab, false);
            tab->doc.redo();
            st.status_message = "Redo";
        }
        w.notify();
    };
    win.on_action("edit::undo", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* tab = st.current_tab(); tab && tab->doc.canUndo()) {
            st.finish_active_sessions(tab, false);
            tab->doc.undo();
            st.status_message = "Undo";
        }
        w.notify();
    });
    win.on_action("edit::redo", do_redo);
    win.on_action("edit::redo_alt", do_redo);

    win.on_action("edit::copy", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* tab = st.current_tab(); tab && tab->doc.copySelectionToClipboard()) st.status_message = "Copied selection";
        w.notify();
    });
    win.on_action("edit::cut", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* tab = st.current_tab(); tab && tab->doc.cutSelectionToClipboard()) {
            tab->mark_active_thumb_dirty();
            st.status_message = "Cut selection";
        }
        w.notify();
    });
    win.on_action("edit::paste", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* tab = st.current_tab(); tab && prisma::Document::hasClipboardImage()) {
            if (tab->doc.pasteClipboardToNewLayer()) {
                tab->mark_all_thumbs_dirty();
                st.status_message = "Pasted selection to new layer";
                w.notify();
                return;
            }
        }
        if (auto img = w.clipboard_image_rgba8(); img && img->valid()) {
            auto tab = std::make_unique<DocumentTab>();
            tab->id = st.next_doc_id++;
            tab->title = "Clipboard " + std::to_string(tab->id);
            tab->doc.reset(img->width, img->height);
            prisma::Layer& layer = tab->doc.addLayer("Pasted Image", 0);
            write_rgba8_to_layer(layer, 0, 0, img->width, img->height, img->rgba8.data(), 4);
            tab->doc.setActiveIndex(0);
            tab->doc.clearHistory();
            tab->doc.markAllDirty();
            st.adopt_opened_tab(std::move(tab));
            st.status_message = "Pasted clipboard image";
        }
        w.notify();
    });
    win.on_action("edit::clear_layer", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* tab = st.current_tab(); tab && tab->doc.activeIndex() >= 0) {
            tab->doc.clearLayer(tab->doc.activeIndex());
            tab->mark_active_thumb_dirty();
            st.status_message = "Cleared active layer";
        }
        w.notify();
    });
    win.on_action("edit::transform", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* tab = st.current_tab()) {
            if (tab->doc.isTransformActive()) {
                tab->doc.commitTransform();
                tab->mark_active_thumb_dirty();
                st.status_message = "Committed transform";
            } else {
                st.start_transform(*tab);
            }
        }
        w.notify();
    });
    win.on_action("edit::canvas_size", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* tab = st.current_tab()) {
            st.finish_active_sessions(tab, true);
            st.dialogs.canvas_w = tab->doc.width();
            st.dialogs.canvas_h = tab->doc.height();
            st.dialogs.canvas_orig_w = tab->doc.width();
            st.dialogs.canvas_orig_h = tab->doc.height();
            st.dialogs.canvas_anchor_x = 1;
            st.dialogs.canvas_anchor_y = 1;
            st.dialogs.active = StudioModalKind::CanvasSize;
        }
        w.notify();
    });
    win.on_action("edit::image_resolution", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* tab = st.current_tab()) {
            st.finish_active_sessions(tab, true);
            st.dialogs.img_w = tab->doc.width();
            st.dialogs.img_h = tab->doc.height();
            st.dialogs.img_orig_w = tab->doc.width();
            st.dialogs.img_orig_h = tab->doc.height();
            st.dialogs.img_dpi = static_cast<float>(tab->doc.dpi());
            st.dialogs.img_aspect = static_cast<float>(tab->doc.width()) / std::max(1.0f, static_cast<float>(tab->doc.height()));
            st.dialogs.active = StudioModalKind::ImageResolution;
        }
        w.notify();
    });
    win.on_action("edit::rot_90_cw", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* tab = st.current_tab(); tab && tab->doc.transformCanvas(prisma::Document::CanvasTransformOp::Rotate90CW)) {
            tab->needs_full_upload = true; tab->pan_initialized = false; tab->mark_all_thumbs_dirty();
        }
        w.notify();
    });
    win.on_action("edit::rot_180", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* tab = st.current_tab(); tab && tab->doc.transformCanvas(prisma::Document::CanvasTransformOp::Rotate180)) {
            tab->needs_full_upload = true; tab->mark_all_thumbs_dirty();
        }
        w.notify();
    });
    win.on_action("edit::rot_90_ccw", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* tab = st.current_tab(); tab && tab->doc.transformCanvas(prisma::Document::CanvasTransformOp::Rotate90CCW)) {
            tab->needs_full_upload = true; tab->pan_initialized = false; tab->mark_all_thumbs_dirty();
        }
        w.notify();
    });
    win.on_action("edit::flip_canvas_h", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* tab = st.current_tab(); tab && tab->doc.transformCanvas(prisma::Document::CanvasTransformOp::FlipHorizontal)) {
            tab->needs_full_upload = true; tab->mark_all_thumbs_dirty();
        }
        w.notify();
    });
    win.on_action("edit::flip_canvas_v", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* tab = st.current_tab(); tab && tab->doc.transformCanvas(prisma::Document::CanvasTransformOp::FlipVertical)) {
            tab->needs_full_upload = true; tab->mark_all_thumbs_dirty();
        }
        w.notify();
    });
    win.on_action("select::all",      [&st](Window& w) { st.open_menu = -1; if (auto* t = st.current_tab()) t->doc.selectAll(); w.notify(); });
    win.on_action("select::deselect", [&st](Window& w) { st.open_menu = -1; if (auto* t = st.current_tab()) t->doc.clearSelection(); w.notify(); });
    win.on_action("select::invert",   [&st](Window& w) { st.open_menu = -1; if (auto* t = st.current_tab()) t->doc.invertSelection(); w.notify(); });
    win.on_action("select::expand",   [&st](Window& w) { st.open_menu = -1; if (auto* t = st.current_tab(); t && t->doc.hasSelection()) t->doc.expandSelection(2); w.notify(); });
    win.on_action("select::contract", [&st](Window& w) { st.open_menu = -1; if (auto* t = st.current_tab(); t && t->doc.hasSelection()) t->doc.expandSelection(-2); w.notify(); });
    win.on_action("select::feather",  [&st](Window& w) { st.open_menu = -1; if (auto* t = st.current_tab(); t && t->doc.hasSelection()) t->doc.featherSelection(4); w.notify(); });
    win.on_action("select::fill",     [&st](Window& w) {
        st.open_menu = -1;
        if (auto* t = st.current_tab(); t && t->doc.activeIndex() >= 0) {
            t->doc.fillSelection(t->doc.activeIndex(), pack_rgba8(st.primary_color));
            t->mark_active_thumb_dirty();
        }
        w.notify();
    });
    win.on_action("select::crop", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* t = st.current_tab(); t && t->doc.hasSelection() && t->doc.cropToSelection()) {
            t->needs_full_upload = true; t->pan_initialized = false; t->mark_all_thumbs_dirty();
        }
        w.notify();
    });
    win.on_action("session::commit", [&st](Window& w) {
        if (auto* t = st.current_tab()) {
            if (t->doc.isTransformActive()) { t->doc.commitTransform(); t->mark_active_thumb_dirty(); }
            else if (t->doc.isLiquifyActive()) { t->doc.endLiquify(); t->mark_all_thumbs_dirty(); }
        }
        w.notify();
    });
    win.on_action("session::cancel", [&st](Window& w) {
        if (st.dialogs.active != StudioModalKind::None) {
            if (st.dialogs.active == StudioModalKind::GaussianBlur) {
                if (auto* t = st.current_tab(); t && t->doc.isGaussianBlurActive()) { t->doc.cancelGaussianBlur(); t->mark_active_thumb_dirty(); }
            }
            if (st.dialogs.active == StudioModalKind::CorrectionLayer && !st.dialogs.corr_creating_new) {
                if (auto* t = st.current_tab(); t && st.dialogs.corr_layer_index >= 0 && st.dialogs.corr_layer_index < t->doc.count()) {
                    t->doc.setLayerCorrectionParams(st.dialogs.corr_layer_index, st.dialogs.corr_orig_params, false);
                }
            }
            if (st.dialogs.active == StudioModalKind::UnsavedChanges) {
                st.dialogs.quit_after_close_sequence = false;
            }
            if (st.dialogs.active == StudioModalKind::Preferences && st.dialogs.pref_backup_valid) {
                st.settings = st.dialogs.pref_backup;
                st.dialogs.pref_backup_valid = false;
                st.dark_theme = st.settings.dark_theme;
                w.set_root_font_size(16.0f * st.settings.ui_scale);
            }
            st.dialogs.active = StudioModalKind::None;
        } else if (auto* t = st.current_tab()) {
            st.finish_active_sessions(t, false);
        }
        st.open_menu = -1;
        st.blend_dropdown_open = false;
        st.layer_ctx_index = -1;
        w.notify();
    });

    auto open_new_correction = [&st](prisma::CorrectionKind kind, Window& w) {
        st.open_menu = -1;
        if (auto* t = st.current_tab()) {
            st.finish_active_sessions(t, true);
            if (kind == prisma::CorrectionKind::Invert) {
                prisma::CorrectionParams cp{};
                cp.kind = kind;
                t->doc.addCorrectionLayer(kind, cp, "Invert");
            } else {
                st.dialogs.corr_creating_new = true;
                st.dialogs.corr_layer_index = -1;
                st.dialogs.corr_params = {};
                st.dialogs.corr_params.kind = kind;
                st.dialogs.active = StudioModalKind::CorrectionLayer;
            }
        }
        w.notify();
    };
    win.on_action("layer::add", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* t = st.current_tab()) t->doc.addLayer("Layer " + std::to_string(t->doc.count() + 1));
        w.notify();
    });
    win.on_action("layer::add_folder", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* t = st.current_tab()) t->doc.addFolder("Folder " + std::to_string(t->doc.count() + 1));
        w.notify();
    });
    win.on_action("layer::add_correction",     [open_new_correction](Window& w) { open_new_correction(prisma::CorrectionKind::HueSaturation, w); });
    win.on_action("layer::add_correction_bc",  [open_new_correction](Window& w) { open_new_correction(prisma::CorrectionKind::BrightnessContrast, w); });
    win.on_action("layer::add_correction_lvl", [open_new_correction](Window& w) { open_new_correction(prisma::CorrectionKind::Levels, w); });
    win.on_action("layer::add_correction_inv", [open_new_correction](Window& w) { open_new_correction(prisma::CorrectionKind::Invert, w); });
    win.on_action("layer::duplicate",     [&st](Window& w) { st.open_menu = -1; if (auto* t = st.current_tab(); t && t->doc.activeIndex() >= 0) t->doc.duplicateLayer(t->doc.activeIndex()); w.notify(); });
    win.on_action("layer::merge_down",    [&st](Window& w) { st.open_menu = -1; if (auto* t = st.current_tab(); t && t->doc.canMergeDown(t->doc.activeIndex())) { t->doc.mergeDown(t->doc.activeIndex()); t->mark_all_thumbs_dirty(); } w.notify(); });
    win.on_action("layer::merge_visible", [&st](Window& w) { st.open_menu = -1; if (auto* t = st.current_tab(); t && t->doc.mergeVisible()) t->mark_all_thumbs_dirty(); w.notify(); });
    win.on_action("layer::flatten",       [&st](Window& w) { st.open_menu = -1; if (auto* t = st.current_tab(); t && t->doc.flattenImage()) t->mark_all_thumbs_dirty(); w.notify(); });
    win.on_action("layer::delete",        [&st](Window& w) { st.open_menu = -1; if (auto* t = st.current_tab(); t && t->doc.count() > 1 && t->doc.activeIndex() >= 0) t->doc.removeLayer(t->doc.activeIndex()); w.notify(); });

    win.on_action("layer::toggle_clip", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* t = st.current_tab(); t && t->doc.activeIndex() >= 0 && t->doc.canClipLayer(t->doc.activeIndex())) {
            int idx = t->doc.activeIndex();
            t->doc.setLayerClipped(idx, !t->doc.layers()[idx].clipped);
        }
        w.notify();
    });
    win.on_action("layer::toggle_reference", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* t = st.current_tab(); t && t->doc.activeIndex() >= 0) {
            int idx = t->doc.activeIndex();
            t->doc.setLayerReference(idx, !t->doc.layerReference(idx));
        }
        w.notify();
    });
    win.on_action("layer::toggle_lock", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* t = st.current_tab(); t && t->doc.activeIndex() >= 0) {
            int idx = t->doc.activeIndex();
            t->doc.setLayerLocked(idx, !t->doc.layerLocked(idx));
        }
        w.notify();
    });
    win.on_action("layer::toggle_alpha_lock", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* t = st.current_tab(); t && t->doc.activeIndex() >= 0) {
            int idx = t->doc.activeIndex();
            t->doc.setLayerAlphaLock(idx, !t->doc.layerAlphaLock(idx));
        }
        w.notify();
    });
    win.on_action("layer::create_mask", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* t = st.current_tab(); t && t->doc.activeIndex() >= 0 && !t->doc.layerHasMask(t->doc.activeIndex())) {
            t->doc.createLayerMask(t->doc.activeIndex(), false);
            t->mark_active_thumb_dirty();
        }
        w.notify();
    });
    win.on_action("layer::apply_mask", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* t = st.current_tab(); t && t->doc.activeIndex() >= 0 && t->doc.layerHasMask(t->doc.activeIndex())) {
            t->doc.applyLayerMask(t->doc.activeIndex());
            t->mark_active_thumb_dirty();
        }
        w.notify();
    });
    win.on_action("layer::invert_mask", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* t = st.current_tab(); t && t->doc.activeIndex() >= 0 && t->doc.layerHasMask(t->doc.activeIndex())) {
            t->doc.invertLayerMask(t->doc.activeIndex());
            t->mark_active_thumb_dirty();
        }
        w.notify();
    });
    win.on_action("layer::toggle_mask_enabled", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* t = st.current_tab(); t && t->doc.activeIndex() >= 0 && t->doc.layerHasMask(t->doc.activeIndex())) {
            int idx = t->doc.activeIndex();
            t->doc.setLayerMaskEnabled(idx, !t->doc.layerMaskEnabled(idx));
            t->mark_active_thumb_dirty();
        }
        w.notify();
    });
    win.on_action("layer::delete_mask", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* t = st.current_tab(); t && t->doc.activeIndex() >= 0 && t->doc.layerHasMask(t->doc.activeIndex())) {
            t->doc.deleteLayerMask(t->doc.activeIndex());
            t->mark_active_thumb_dirty();
        }
        w.notify();
    });

    win.on_action("filter::gaussian_blur", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* t = st.current_tab()) {
            st.finish_active_sessions(t, true);
            if (t->doc.beginGaussianBlur()) {
                st.dialogs.blur_radius = 6.0f;
                st.dialogs.blur_preview = true;
                t->doc.previewGaussianBlur(st.dialogs.blur_radius);
                st.dialogs.active = StudioModalKind::GaussianBlur;
            }
        }
        w.notify();
    });

    auto zoom_around_center = [](DocumentTab& t, float new_zoom) {
        const float old_z = t.zoom;
        t.zoom = std::clamp(new_zoom, 0.08f, 16.0f);
        const Vec2 c{t.last_viewport_size.width * 0.5f, t.last_viewport_size.height * 0.5f};
        t.pan.x = c.x - (c.x - t.pan.x) * (t.zoom / old_z);
        t.pan.y = c.y - (c.y - t.pan.y) * (t.zoom / old_z);
    };
    win.on_action("view::zoom_in", [&st, zoom_around_center](Window& w) {
        st.open_menu = -1;
        if (auto* t = st.current_tab()) zoom_around_center(*t, t->zoom * 1.25f);
        w.notify();
    });
    win.on_action("view::zoom_out", [&st, zoom_around_center](Window& w) {
        st.open_menu = -1;
        if (auto* t = st.current_tab()) zoom_around_center(*t, t->zoom / 1.25f);
        w.notify();
    });
    win.on_action("view::fit", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* t = st.current_tab()) t->fit_to_viewport();
        w.notify();
    });
    auto set_zoom_exact = [&st](float z, Window& w) {
        st.open_menu = -1;
        if (auto* t = st.current_tab()) {
            t->zoom = z;
            t->pan = {
                (t->last_viewport_size.width - static_cast<float>(t->doc.width()) * z) * 0.5f,
                (t->last_viewport_size.height - static_cast<float>(t->doc.height()) * z) * 0.5f
            };
        }
        w.notify();
    };
    win.on_action("view::actual_size",     [set_zoom_exact](Window& w) { set_zoom_exact(1.0f, w); });
    win.on_action("view::actual_size_alt", [set_zoom_exact](Window& w) { set_zoom_exact(1.0f, w); });
    win.on_action("view::zoom_200",        [set_zoom_exact](Window& w) { set_zoom_exact(2.0f, w); });
    win.on_action("view::reset_display", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* t = st.current_tab()) {
            t->view_rotation_deg = 0.0f;
            t->view_flipped_h = false;
            t->view_flipped_v = false;
            t->fit_to_viewport();
        }
        w.notify();
    });
    auto add_view_rot = [&st](float delta_deg, bool absolute, Window& w) {
        st.open_menu = -1;
        if (auto* t = st.current_tab()) {
            const float deg = absolute ? delta_deg : (t->view_rotation_deg + delta_deg);
            t->rotate_view_around_center(deg);
        }
        w.notify();
    };
    win.on_action("view::rotate_left",    [add_view_rot](Window& w) { add_view_rot(-15.0f, false, w); });
    win.on_action("view::rotate_right",   [add_view_rot](Window& w) { add_view_rot(15.0f, false, w); });
    win.on_action("view::rotate_90",      [add_view_rot](Window& w) { add_view_rot(90.0f, true, w); });
    win.on_action("view::rotate_180",     [add_view_rot](Window& w) { add_view_rot(180.0f, true, w); });
    win.on_action("view::reset_rotation", [add_view_rot](Window& w) { add_view_rot(0.0f, true, w); });
    win.on_action("view::flip_h", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* t = st.current_tab()) {
            t->flip_view_around_center(true);
            st.status_message = t->view_flipped_h ? "View flipped horizontally" : "View unflipped";
        }
        w.notify();
    });
    win.on_action("view::flip_v", [&st](Window& w) {
        st.open_menu = -1;
        if (auto* t = st.current_tab()) {
            t->flip_view_around_center(false);
            st.status_message = t->view_flipped_v ? "View flipped vertically" : "View unflipped";
        }
        w.notify();
    });
    win.on_action("view::toggle_theme", [&st](Window& w) {
        st.open_menu = -1;
        st.dark_theme = !st.dark_theme;
        st.settings.dark_theme = st.dark_theme;
        save_studio_settings(st.settings);
        w.notify();
    });

    auto select_tool = [&st](ActiveTool t, Window& w) {
        if (auto* tab = st.current_tab()) st.finish_active_sessions(tab, true);
        st.tool = t;
        w.notify();
    };
    win.on_action("tool::brush",        [select_tool](Window& w) { select_tool(ActiveTool::Brush, w); });
    win.on_action("tool::eraser", [&st](Window& w) {
        if (auto* tab = st.current_tab()) st.finish_active_sessions(tab, true);
        if (st.tool == ActiveTool::Eraser) {
            st.tool = ActiveTool::Brush;
            st.status_message = "Brush: " + st.current_preset().name;
        } else {
            st.tool = ActiveTool::Eraser;
            st.status_message = "Eraser Mode: " + st.current_preset().name;
        }
        w.notify();
    });
    win.on_action("tool::fill", [&st](Window& w) {
        if (auto* tab = st.current_tab()) st.finish_active_sessions(tab, true);
        if (st.tool == ActiveTool::Fill) {
            if (st.fill_tolerance <= 2 && st.fill_antialias == 0) {
                st.tool = ActiveTool::MagicFill;
                st.status_message = "Fill: Magic Fill";
            } else {
                st.fill_tolerance = 2;
                st.fill_antialias = 0;
                st.status_message = "Fill: Exact Match";
            }
        } else if (st.tool == ActiveTool::MagicFill) {
            st.tool = ActiveTool::Fill;
            st.fill_tolerance = 32;
            st.fill_antialias = 2;
            st.status_message = "Fill: Bucket";
        } else {
            st.tool = ActiveTool::Fill;
            st.status_message = (st.fill_tolerance <= 2 && st.fill_antialias == 0)
                                    ? "Fill: Exact Match"
                                    : "Fill: Bucket";
        }
        w.notify();
    });
    win.on_action("tool::magic_fill",   [select_tool](Window& w) { select_tool(ActiveTool::MagicFill, w); });
    win.on_action("tool::gradient",     [select_tool](Window& w) { select_tool(ActiveTool::Gradient, w); });
    win.on_action("tool::liquify",      [select_tool](Window& w) { select_tool(ActiveTool::Liquify, w); });
    win.on_action("tool::select_rect",  [select_tool](Window& w) { select_tool(ActiveTool::SelectRect, w); });
    win.on_action("tool::select_lasso", [select_tool](Window& w) { select_tool(ActiveTool::SelectLasso, w); });
    win.on_action("tool::magic_wand",   [select_tool](Window& w) { select_tool(ActiveTool::MagicWand, w); });
    win.on_action("tool::eyedropper",   [select_tool](Window& w) { select_tool(ActiveTool::Eyedropper, w); });
    win.on_action("tool::hand",         [select_tool](Window& w) { select_tool(ActiveTool::Hand, w); });

    win.on_action("color::swap", [&st](Window& w) {
        Color tmp = st.primary_color;
        st.set_primary_color(st.secondary_color);
        st.secondary_color = tmp;
        w.notify();
    });
    win.on_action("color::reset", [&st](Window& w) {
        st.transparent_color_active = false;
        st.set_primary_color(rgb(0x000000));
        st.secondary_color = rgb(0xFFFFFF);
        w.notify();
    });
    win.on_action("color::toggle_transparent", [&st](Window& w) {
        st.transparent_color_active = !st.transparent_color_active;
        st.status_message = st.transparent_color_active
            ? "Transparent drawing color active (C)"
            : "Opaque drawing color active";
        w.notify();
    });

    auto step_active_tool_size = [&st](float factor, float min_delta, Window& w) {
        auto step_val = [factor, min_delta](float v, float lo, float hi) {
            float next = v * factor;
            if (std::fabs(next - v) < std::fabs(min_delta)) next = v + min_delta;
            return std::clamp(std::round(next), lo, hi);
        };
        if (st.tool == ActiveTool::Liquify) {
            st.liquify_radius = step_val(st.liquify_radius, 8.0f, 600.0f);
        } else if (st.tool == ActiveTool::MagicFill) {
            st.magic_fill_radius = step_val(st.magic_fill_radius, 4.0f, 300.0f);
        } else {
            st.current_preset().size_px = step_val(st.current_preset().size_px, 1.0f, 400.0f);
        }
        w.notify();
    };
    win.on_action("brush::size_down", [step_active_tool_size](Window& w) { step_active_tool_size(0.86f, -1.0f, w); });
    win.on_action("brush::size_up",   [step_active_tool_size](Window& w) { step_active_tool_size(1.16f,  1.0f, w); });

    win.on_file_drop([&st](const std::vector<std::string>& paths, Window& w) {
        int imported_brushes = 0;
        for (const auto& p : paths) {
            if (is_supported_brush_extension_io(p)) {
                imported_brushes += import_brush_path(st, p);
                continue;
            }
            if (!is_supported_image_extension_io(p)) continue;
            if (auto tab = open_document_file(st.next_doc_id++, p)) {
                st.adopt_opened_tab(std::move(tab));
                st.settings.push_recent(p);
                save_studio_settings(st.settings);
                st.status_message = "Opened " + p;
            }
        }
        if (imported_brushes > 0) {
            st.status_message = "Imported " + std::to_string(imported_brushes) + " brush preset(s)";
        }
        w.notify();
    });
}

struct SharedChordCycle {
    std::string chord;
    size_t index = 0;
};

struct ChordTarget {
    enum class Kind : uint8_t { Preset, Folder, ToolAction };
    Kind kind = Kind::Preset;
    int index = -1;
    const char* action_id = nullptr;
};

int run_prisma_desktop(PreferredBackend backend) {
    StudioAppState st;
    load_studio_settings(st.settings);
    load_brush_library(st.brush_lib);
    if (const int pidx = st.brush_lib.find_preset_index(st.brush_lib.active_preset_id); pidx >= 0) {
        st.select_preset(pidx);
    }
    st.dark_theme = st.settings.dark_theme;
    st.left_width = st.settings.left_width;
    st.right_width = st.settings.right_width;
    if (st.settings.dock_layout_json.is_object()) {
        st.dock_layout.from_json(st.settings.dock_layout_json);
    }

    const prisma::PixelFormat def_fmt{
        st.settings.default_color_mode == 1 ? prisma::ColorMode::CMYK : prisma::ColorMode::RGB,
        static_cast<prisma::ChannelDepth>(std::clamp(st.settings.default_depth, 0, 3))
    };
    st.create_new_document(st.settings.default_new_width, st.settings.default_new_height,
                           static_cast<double>(st.settings.default_new_dpi), 0xFFFFFFFFu, def_fmt);

    WindowOptions opts{};
    opts.title = "Prisma";
    opts.width = 1440;
    opts.height = 900;
    opts.min_size = Size{860.0f, 560.0f};
    opts.decorations = WindowDecorations::ClientSide;
    opts.clear_color = StudioPalette::obsidian().bg_chrome;
    opts.backend = backend;
    opts.enable_wintab = st.settings.enable_wintab;
    opts.root_font_size = 16.0f * st.settings.ui_scale;

    bool initialized = false;
    std::thread prewarm_thread;

    const int rc = run_app(opts, [&](Window& win) -> ElementPtr {
        if (!initialized) {
            initialized = true;
            st.canvas_focus = win.create_focus_handle();
            st.canvas_focus.focus(win);
            win.on_window_focus([&st](bool active, Window& w) {
                if (!active) {
                    if (st.painting) {
                        if (DocumentTab* cur = st.current_tab()) {
                            cur->painter.flushBatch();
                            cur->painter.end();
                            cur->mark_active_thumb_dirty();
                        }
                        if (st.recording_net_stroke) {
                            st.session_mgr.submit_local_op(st.active_net_stroke);
                            st.recording_net_stroke = false;
                            st.active_net_stroke.stroke.samples.clear();
                        }
                        st.painting = false;
                    }
                    st.resizing_brush = false;
                    st.panning = false;
                    st.rotating_view = false;
                    st.scrub_zooming = false;
                    st.space_held = false;
                    st.ctrl_held = false;
                    st.alt_held = false;
                    st.r_held = false;
                    st.shift_held = false;
                    st.eyedropping = false;
                    st.cursor_in_canvas = false;
                    w.release_mouse();
                    w.notify();
                }
            });
            register_studio_actions(st, win);

            // Poll active multiplayer session at ~60 Hz (no-op when offline)
            win.set_interval(16, [&st](Window& w) {
                if (!st.session_mgr.is_active()) return;
                DocumentTab* tab = st.current_tab();
                if (!tab) return;
                const auto res = st.session_mgr.poll(tab->doc);
                bool ui_dirty = res.document_replaced || res.document_mutated || res.peers_changed ||
                                res.cursors_changed || res.brush_status_changed || res.disconnected ||
                                st.dialogs.active == StudioModalKind::Session;
                if (res.document_replaced) {
                    tab->doc.markAllDirty();
                    tab->needs_full_upload = true;
                    tab->mark_all_thumbs_dirty();
                } else if (res.document_mutated) {
                    tab->mark_active_thumb_dirty();
                }
                if (res.disconnected) {
                    st.cleanup_transient_brushes();
                } else if (st.session_mgr.is_active()) {
                    const std::string cur_name = st.current_preset().name;
                    if (res.document_replaced || res.peers_changed ||
                        cur_name != st.last_broadcast_brush_name ||
                        st.share_allow_borrow != st.last_broadcast_allow_borrow ||
                        st.share_allow_copy != st.last_broadcast_allow_copy) {
                        st.session_mgr.send_brush_status(cur_name, st.share_allow_borrow,
                                                         st.share_allow_copy);
                        st.last_broadcast_brush_name = cur_name;
                        st.last_broadcast_allow_borrow = st.share_allow_borrow;
                        st.last_broadcast_allow_copy = st.share_allow_copy;
                    }
                    for (const auto& req : res.brush_requests) {
                        prisma::net::BrushResponseMessage resp{};
                        resp.request_id = req.request_id;
                        resp.target_peer_id = req.from_peer_id;
                        resp.mode = req.mode;
                        const bool allowed = (req.mode == prisma::net::BrushShareMode::Borrow)
                                                 ? st.share_allow_borrow
                                                 : st.share_allow_copy;
                        if (!allowed) {
                            resp.accepted = false;
                            resp.reason = (req.mode == prisma::net::BrushShareMode::Borrow)
                                              ? "Peer disabled brush borrowing"
                                              : "Peer disabled brush copying";
                        } else {
                            const auto& cur_bp = st.current_preset();
                            resp.brush_name = cur_bp.name;
                            prisma::desktop::PtlMetadata meta{};
                            meta.author = st.settings.author;
                            if (export_brush_ptl_bytes(cur_bp, resp.ptl_bytes, meta)) {
                                resp.accepted = true;
                            } else {
                                resp.accepted = false;
                                resp.reason = "Failed to export brush";
                            }
                        }
                        st.session_mgr.send_brush_response(resp);
                    }
                    for (const auto& resp : res.brush_responses) {
                        if (!resp.accepted) {
                            st.status_message = resp.reason.empty()
                                                    ? "Brush request declined"
                                                    : resp.reason;
                            ui_dirty = true;
                            continue;
                        }
                        const bool is_borrow = (resp.mode == prisma::net::BrushShareMode::Borrow);
                        std::vector<std::string> added_ids;
                        PtlLoadResult rep{};
                        if (import_ptl_bytes_into_library(resp.ptl_bytes, st.brush_lib, is_borrow,
                                                          &added_ids, &rep) &&
                            !added_ids.empty()) {
                            const int idx = st.brush_lib.find_preset_index(added_ids.front());
                            if (idx >= 0) {
                                st.select_preset(idx);
                                if (!is_borrow) st.save_brushes();
                                const std::string bname = st.brush_lib.presets[static_cast<size_t>(idx)].name;
                                st.status_message = is_borrow
                                                        ? ("Borrowed brush (temporary): " + bname)
                                                        : ("Copied brush to library: " + bname);
                            }
                            ui_dirty = true;
                        } else {
                            st.status_message = "Failed to import received brush";
                            ui_dirty = true;
                        }
                    }
                }
                if (!res.status_notice.empty()) {
                    st.status_message = res.status_notice;
                }
                if (ui_dirty) {
                    w.notify();
                }
            });

            // Warm up VulkanCompute device & compute pipelines off the UI thread shortly after
            // the first frame paints so startup stays instant and the very first stroke has zero hitch.
            const prisma::RasterBackendKind rk = st.configured_raster_backend();
            if (rk == prisma::RasterBackendKind::VulkanCompute || rk == prisma::RasterBackendKind::Auto) {
                win.set_timeout(60, [&prewarm_thread, rk](Window&) {
                    if (!prewarm_thread.joinable()) {
                        prewarm_thread = std::thread([rk]() {
                            (void)prisma::RasterBackendRegistry::create(rk);
                        });
                    }
                });
            }
        }
        if (win.focused_id() == 0 && st.canvas_focus.valid()) {
            win.set_focus(st.canvas_focus.id);
        }

        const StudioPalette pal = st.dark_theme ? StudioPalette::obsidian() : StudioPalette::light();
        const bool win_focused = win.is_window_focused();
        const bool is_max = win.is_maximized();
        DocumentTab* cur = st.current_tab();

        if (!win.drag_controller().is_dragging() && st.layer_dnd_target_idx >= 0) {
            st.layer_dnd_target_idx = -1;
            st.layer_dnd_zone = 0;
        }

        // 30Hz animated selection marching ants timer (active strictly while a selection exists; 0% idle CPU otherwise)
        const bool need_ants_timer = (cur != nullptr && cur->doc.hasActiveSelection());
        if (need_ants_timer && st.ants_timer_id == 0) {
            st.ants_timer_id = win.set_interval(33, [&st](Window& w) {
                if (auto* t = st.current_tab(); t && t->doc.hasActiveSelection()) {
                    t->ants_phase = (t->ants_phase + 1u) & 7u;
                    w.notify();
                } else if (st.ants_timer_id != 0) {
                    w.cancel_timer(st.ants_timer_id);
                    st.ants_timer_id = 0;
                }
            });
        } else if (!need_ants_timer && st.ants_timer_id != 0) {
            win.cancel_timer(st.ants_timer_id);
            st.ants_timer_id = 0;
        }

        if (cur) {
            if (st.painting) {
                cur->painter.flushBatch();
                cur->painter.beginBatch();
            }
            cur->sync_gpu_texture(win.gpu());
        }

        auto mid_row = dock::build_dock_workspace(st, cur, pal, win);

        auto root = div()
            .flex().flex_col().size_full().bg(pal.bg_chrome)
            .on_key_capture([&st](KeyEvent& ev, Window& w) {
                st.shift_held = ev.mods.shift || (ev.key_code == 0x10u && ev.pressed);

                if (ev.pressed && (!st.capturing_preset_shortcut_id.empty() || !st.capturing_folder_shortcut_id.empty())) {
                    if (ev.key_code == key::Escape) {
                        st.capturing_preset_shortcut_id.clear();
                        st.capturing_folder_shortcut_id.clear();
                        ev.handled = true;
                        w.notify();
                        return;
                    }
                    const std::string chord = key_event_to_chord_spec(ev);
                    if (!chord.empty()) {
                        auto find_shared_owner = [&](const std::string& skip_preset_id,
                                                     const std::string& skip_folder_id) -> std::string {
                            for (const auto& s : studio_action_specs()) {
                                if (resolve_action_chord(s.id, st.settings.key_bindings) == chord) {
                                    return s.display_name;
                                }
                            }
                            for (const auto& pr : st.brush_lib.presets) {
                                if (pr.id != skip_preset_id && pr.shortcut_key == chord) return pr.name;
                            }
                            for (const auto& fl : st.brush_lib.folders) {
                                if (fl.id != skip_folder_id && fl.shortcut_key == chord) return "group " + fl.name;
                            }
                            return {};
                        };
                        if (!st.capturing_preset_shortcut_id.empty()) {
                            if (const int pi = st.brush_lib.find_preset_index(st.capturing_preset_shortcut_id); pi >= 0) {
                                auto& pr = st.brush_lib.presets[static_cast<size_t>(pi)];
                                pr.shortcut_key = chord;
                                const std::string shared = find_shared_owner(pr.id, "");
                                st.status_message = "Bound " + format_chord_label(chord) + " to " + pr.name +
                                                    (shared.empty() ? "" : " (shared with " + shared + " — press to cycle)");
                                st.save_brushes();
                            }
                            st.capturing_preset_shortcut_id.clear();
                        } else if (!st.capturing_folder_shortcut_id.empty()) {
                            if (const int fi = st.brush_lib.find_folder_index(st.capturing_folder_shortcut_id); fi >= 0) {
                                auto& fl = st.brush_lib.folders[static_cast<size_t>(fi)];
                                fl.shortcut_key = chord;
                                const std::string shared = find_shared_owner("", fl.id);
                                st.status_message = "Bound " + format_chord_label(chord) + " to group " + fl.name +
                                                    (shared.empty() ? "" : " (shared with " + shared + " — press to cycle)");
                                st.save_brushes();
                            }
                            st.capturing_folder_shortcut_id.clear();
                        }
                        ev.handled = true;
                        w.notify();
                        return;
                    }
                }

                const bool on_canvas_focus = (!st.canvas_focus.valid() || w.focused_id() == st.canvas_focus.id);
                if (!on_canvas_focus) return;
                if (st.ctrl_held != ev.mods.ctrl) {
                    st.ctrl_held = ev.mods.ctrl;
                    if (st.space_held || st.alt_held) w.notify();
                }
                const bool next_alt = (ev.key_code == 0x12u) ? ev.pressed : ev.mods.alt;
                if (st.alt_held != next_alt) {
                    st.alt_held = next_alt;
                    if (!st.alt_held) st.eyedropping = false;
                    w.notify();
                }
                if (ev.key_code == 0x12u) {
                    ev.handled = true;
                    return;
                }
                if (ev.key_code == key::Space) {
                    if (st.space_held != ev.pressed || st.ctrl_held != ev.mods.ctrl) {
                        st.space_held = ev.pressed;
                        st.ctrl_held = ev.mods.ctrl;
                        w.notify();
                    }
                    ev.handled = true;
                    return;
                }
                if (ev.key_code == 'R' && !ev.mods.ctrl && !ev.mods.alt && !ev.mods.super) {
                    if (st.r_held != ev.pressed) {
                        st.r_held = ev.pressed;
                        w.notify();
                    }
                    ev.handled = true;
                    return;
                }

                if (ev.pressed && st.dialogs.active == StudioModalKind::None) {
                    const std::string chord = key_event_to_chord_spec(ev);
                    if (!chord.empty()) {
                        std::vector<ChordTarget> targets;
                        bool has_brush_target = false;
                        for (int pi = 0; pi < static_cast<int>(st.brush_lib.presets.size()); ++pi) {
                            if (st.brush_lib.presets[static_cast<size_t>(pi)].shortcut_key == chord) {
                                targets.push_back({ChordTarget::Kind::Preset, pi, nullptr});
                                has_brush_target = true;
                            }
                        }
                        for (int fi = 0; fi < static_cast<int>(st.brush_lib.folders.size()); ++fi) {
                            const auto& fl = st.brush_lib.folders[static_cast<size_t>(fi)];
                            if (fl.shortcut_key != chord) continue;
                            bool non_empty = false;
                            for (const auto& pr : st.brush_lib.presets) {
                                if (pr.folder_id == fl.id) { non_empty = true; break; }
                            }
                            if (non_empty) {
                                targets.push_back({ChordTarget::Kind::Folder, fi, nullptr});
                                has_brush_target = true;
                            }
                        }
                        if (has_brush_target) {
                            for (const auto& s : studio_action_specs()) {
                                if (std::string_view(s.id).rfind("tool::", 0) == 0 &&
                                    resolve_action_chord(s.id, st.settings.key_bindings) == chord) {
                                    targets.push_back({ChordTarget::Kind::ToolAction, -1, s.id});
                                }
                            }

                            auto activate_folder = [&](int fi, bool cycle_within) {
                                auto& fl = st.brush_lib.folders[static_cast<size_t>(fi)];
                                std::vector<int> members;
                                for (int pi = 0; pi < static_cast<int>(st.brush_lib.presets.size()); ++pi) {
                                    if (st.brush_lib.presets[static_cast<size_t>(pi)].folder_id == fl.id) {
                                        members.push_back(pi);
                                    }
                                }
                                if (members.empty()) return;
                                fl.expanded = true;
                                int pick = members.front();
                                const auto& cur_bp = st.current_preset();
                                if (cycle_within && cur_bp.folder_id == fl.id &&
                                    (st.tool == ActiveTool::Brush || st.tool == ActiveTool::Eraser)) {
                                    for (size_t k = 0; k < members.size(); ++k) {
                                        if (members[k] == st.active_preset) {
                                            pick = members[(k + 1) % members.size()];
                                            break;
                                        }
                                    }
                                } else if (!fl.last_brush_id.empty()) {
                                    const int last_i = st.brush_lib.find_preset_index(fl.last_brush_id);
                                    if (last_i >= 0 && st.brush_lib.presets[static_cast<size_t>(last_i)].folder_id == fl.id) {
                                        pick = last_i;
                                    }
                                }
                                st.select_preset(pick);
                                st.status_message = fl.name + ": " + st.current_preset().name;
                                st.save_brushes();
                            };

                            auto& cyc = w.use_persisted_state<SharedChordCycle>(element_id("prisma::shared_chord_cycle"));

                            size_t chosen_idx = 0;
                            if (targets.size() > 1) {
                                if (cyc.chord == chord) {
                                    cyc.index = (cyc.index + 1) % targets.size();
                                } else {
                                    cyc.chord = chord;
                                    cyc.index = 0;
                                }
                                chosen_idx = cyc.index;
                            } else {
                                cyc.chord = chord;
                                cyc.index = 0;
                            }

                            const ChordTarget& chosen = targets[chosen_idx];
                            if (chosen.kind == ChordTarget::Kind::Preset) {
                                st.select_preset(chosen.index);
                                st.status_message = "Sub Tool: " + st.brush_lib.presets[static_cast<size_t>(chosen.index)].name;
                            } else if (chosen.kind == ChordTarget::Kind::Folder) {
                                activate_folder(chosen.index, targets.size() == 1);
                            } else if (chosen.kind == ChordTarget::Kind::ToolAction && chosen.action_id) {
                                w.dispatch_action(chosen.action_id);
                            }
                            ev.handled = true;
                            w.notify();
                            return;
                        }
                    }
                }
            })
            .border(is_max ? 0.0f : 1.0f, win_focused ? pal.border_control : pal.border_hairline)
            .child(panels::build_titlebar_panel(st, cur, pal, win))
            .child(std::move(mid_row));

        if (st.settings.show_status_bar) {
            root.child(panels::build_status_bar(st, cur, pal, win));
        }

        if (auto menu = panels::build_menu_dropdown(st, pal, win)) root.child(std::move(menu));
        if (auto bm = panels::build_blend_mode_dropdown(st, cur, pal, win)) root.child(std::move(bm));
        if (auto lcm = panels::build_layer_context_menu(st, cur, pal, win)) root.child(std::move(lcm));
        if (auto scm = panels::build_subtool_context_menu(st, pal, win)) root.child(std::move(scm));

        dialogs::ModalActions m_acts{
            .on_export_now = [&st, &win]() {
                if (auto* t = st.current_tab()) save_tab_as_dialog(st, *t, win, false);
            },
            .on_settings_changed = [&st, &win]() {
                st.dark_theme = st.settings.dark_theme;
                st.left_width = st.settings.left_width;
                st.right_width = st.settings.right_width;
                win.set_root_font_size(16.0f * st.settings.ui_scale);
                save_studio_settings(st.settings);
            },
            .on_confirm_close_tab = [&st, &win](int idx, bool save_first) {
                if (idx < 0 || idx >= static_cast<int>(st.tabs.size())) return;
                if (save_first) {
                    if (!save_tab_in_place_or_prompt(st, *st.tabs[idx], win)) {
                        // User cancelled Save As dialog; abort closing/quitting.
                        st.dialogs.quit_after_close_sequence = false;
                        return;
                    }
                }
                if (st.dialogs.quit_after_close_sequence) {
                    // Check if any OTHER modified tab remains before tearing down current tab buffers.
                    int next_dirty = -1;
                    for (int i = 0; i < static_cast<int>(st.tabs.size()); ++i) {
                        if (i != idx && st.tabs[i] && st.tabs[i]->doc.isModified()) {
                            next_dirty = i;
                            break;
                        }
                    }
                    if (next_dirty < 0) {
                        // Last dirty tab resolved while quitting: hide & exit immediately; settings
                        // are flushed right after run_app() returns so the window never lags on disk I/O.
                        st.dialogs.quit_after_close_sequence = false;
                        st.settings.dark_theme = st.dark_theme;
                        st.settings.left_width = st.left_width;
                        st.settings.right_width = st.right_width;
                        st.allow_immediate_quit = true;
                        win.quit();
                        return;
                    }
                }
                st.close_tab_immediate(idx, win.gpu());
                if (st.dialogs.quit_after_close_sequence) {
                    const int next_dirty = st.first_modified_tab_index();
                    if (next_dirty >= 0) {
                        st.active_tab = next_dirty;
                        st.dialogs.pending_close_tab = next_dirty;
                        st.dialogs.pending_close_title = st.tabs[next_dirty]->title;
                        st.dialogs.active = StudioModalKind::UnsavedChanges;
                    }
                }
            }
        };
        if (auto modal = dialogs::build_active_modal(st, cur, pal, win, m_acts)) {
            root.child(std::move(modal));
        }

        return std::move(root).into_any();
    });

    // Persist workspace settings, dock tree & brushes after the OS window has already hidden and exited.
    st.session_mgr.stop();
    if (prewarm_thread.joinable()) {
        prewarm_thread.join();
    }
    st.settings.dark_theme = st.dark_theme;
    st.settings.left_width = st.left_width;
    st.settings.right_width = st.right_width;
    st.settings.dock_layout_json = st.dock_layout.to_json();
    save_studio_settings(st.settings);
    st.save_brushes();
    return rc;
}

} // namespace

#ifdef _WIN32
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR lpCmdLine, int) {
    PreferredBackend b = PreferredBackend::Auto;
    if (lpCmdLine && std::strstr(lpCmdLine, "--software")) b = PreferredBackend::Software;
    else if (lpCmdLine && std::strstr(lpCmdLine, "--vulkan")) b = PreferredBackend::Vulkan;
    else if (lpCmdLine && std::strstr(lpCmdLine, "--gl")) b = PreferredBackend::OpenGL3;
    return run_prisma_desktop(b);
}
#else
int main(int argc, char** argv) {
    PreferredBackend b = PreferredBackend::Auto;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--software") == 0) b = PreferredBackend::Software;
        else if (std::strcmp(argv[i], "--vulkan") == 0) b = PreferredBackend::Vulkan;
        else if (std::strcmp(argv[i], "--gl") == 0) b = PreferredBackend::OpenGL3;
    }
    return run_prisma_desktop(b);
}
#endif
