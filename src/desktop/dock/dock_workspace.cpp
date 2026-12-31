#include "dock/dock_workspace.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <unordered_map>

#include "panels/studio_panels.h"
#include "studio_state.h"

namespace prisma::desktop::dock {

using namespace prismaui;
using namespace prisma::desktop::widgets;

namespace {

constexpr float kOuterEdgeBand = 18.0f;
constexpr float kSplitterPx = 3.0f;
constexpr float kDragHysteresisPx = 6.0f;

struct PanelHasher {
    uint64_t h = 14695981039346656037ULL;
    void u64(uint64_t v) noexcept {
        h ^= v;
        h *= 1099511628211ULL;
    }
    void i32(int32_t v) noexcept { u64(static_cast<uint64_t>(static_cast<uint32_t>(v))); }
    void b(bool v) noexcept { u64(v ? 1ULL : 0ULL); }
    void f32(float v) noexcept {
        uint32_t bits = 0;
        std::memcpy(&bits, &v, sizeof(bits));
        u64(bits);
    }
    void col(Color c) noexcept { f32(c.r); f32(c.g); f32(c.b); f32(c.a); }
    void str(std::string_view s) noexcept {
        u64(s.size());
        for (unsigned char c : s) {
            h ^= c;
            h *= 1099511628211ULL;
        }
    }
};

uint64_t fingerprint_panel(std::string_view pid, StudioAppState& st, DocumentTab* cur, Window& win) {
    PanelHasher fh;
    fh.b(st.dark_theme);
    fh.u64(win.gpu().device_epoch());
    fh.u64(reinterpret_cast<uintptr_t>(cur));
    fh.u64(cur ? cur->id : 0ULL);

    if (pid == panel_id::kToolStrip) {
        fh.i32(static_cast<int32_t>(st.tool));
        fh.b(cur && cur->doc.isTransformActive());
        fh.col(st.primary_color);
        fh.col(st.secondary_color);
        fh.b(st.transparent_color_active);
        return fh.h;
    }
    if (pid == panel_id::kBrushSize) {
        fh.i32(static_cast<int32_t>(st.tool));
        fh.f32(st.current_preset().size_px);
        fh.f32(st.liquify_radius);
        fh.f32(st.magic_fill_radius);
        fh.f32(st.dock_ui.brushsize_scroll_y);
        return fh.h;
    }
    if (pid == panel_id::kColor) {
        fh.f32(st.hue_deg);
        fh.f32(st.sat);
        fh.f32(st.val);
        fh.col(st.primary_color);
        fh.col(st.secondary_color);
        fh.b(st.transparent_color_active);
        fh.i32(st.color_sliders_mode);
        fh.f32(st.dock_ui.color_scroll_y);
        fh.u64(win.focused_id());
        return fh.h;
    }
    if (pid == panel_id::kSubTools) {
        fh.i32(st.active_preset);
        fh.b(st.subtool_favorites_only);
        fh.str(st.renaming_preset_id);
        fh.str(st.renaming_preset_buf);
        fh.str(st.renaming_folder_id);
        fh.str(st.renaming_folder_buf);
        fh.str(st.capturing_preset_shortcut_id);
        fh.str(st.capturing_folder_shortcut_id);
        fh.f32(st.dock_ui.subtools_scroll_y);
        if (!st.renaming_preset_id.empty() || !st.renaming_folder_id.empty()) {
            fh.u64(win.focused_id());
        }
        fh.u64(st.brush_lib.folders.size());
        for (const auto& f : st.brush_lib.folders) {
            fh.str(f.id); fh.str(f.name); fh.b(f.expanded); fh.str(f.shortcut_key);
        }
        fh.u64(st.brush_lib.presets.size());
        for (const auto& p : st.brush_lib.presets) {
            fh.str(p.id); fh.str(p.folder_id); fh.str(p.name);
            fh.b(p.favorite); fh.str(p.shortcut_key); fh.u64(p.preview_hash());
        }
        return fh.h;
    }
    if (pid == panel_id::kToolProperty) {
        fh.i32(static_cast<int32_t>(st.tool));
        fh.i32(st.active_preset);
        fh.b(st.brush_advanced_open);
        fh.b(cur && cur->doc.isTransformActive());
        fh.f32(st.dock_ui.toolprop_scroll_y);
        fh.f32(st.dock_ui.grad_presets_scroll_y);
        fh.col(st.primary_color);
        fh.col(st.secondary_color);
        const auto& p = st.current_preset();
        fh.u64(p.preview_hash());
        fh.str(p.name);
        fh.f32(p.size_px); fh.f32(p.opacity); fh.f32(p.flow); fh.f32(p.hardness);
        fh.f32(p.thickness); fh.f32(p.angle); fh.f32(p.spacing); fh.f32(p.scatter);
        fh.i32(p.stabilizer); fh.i32(p.taper); fh.i32(p.antialias);
        fh.b(p.pressure_size); fh.b(p.pressure_opacity); fh.b(p.speed_opacity);
        fh.b(p.color_mixing); fh.f32(p.amount_of_paint); fh.f32(p.density_of_paint); fh.f32(p.color_stretch);
        fh.b(p.texture_depth > 0.0f); fh.f32(p.texture_depth); fh.f32(p.texture_scale);
        fh.b(p.dual_brush_enabled); fh.b(p.watercolor_edge); fh.b(p.spraying_enabled);
        fh.i32(st.fill_tolerance); fh.i32(st.fill_antialias);
        fh.f32(st.magic_fill_radius); fh.i32(st.magic_fill_tolerance); fh.i32(st.magic_fill_gap);
        fh.i32(st.magic_fill_lines_from); fh.b(st.magic_fill_under_lines); fh.b(st.magic_fill_erase);
        fh.i32(st.grad_selected_stop); fh.i32(st.grad_shape); fh.i32(st.grad_repeat);
        fh.i32(st.grad_space); fh.i32(static_cast<int32_t>(st.grad_blend));
        fh.f32(st.grad_opacity); fh.b(st.grad_reverse); fh.b(st.grad_dither);
        fh.u64(st.grad_stops.size());
        for (const auto& gs : st.grad_stops) { fh.f32(gs.position); fh.col(gs.color); }
        fh.i32(st.liquify_mode); fh.f32(st.liquify_radius); fh.f32(st.liquify_strength);
        fh.f32(st.liquify_hardness); fh.b(st.liquify_multi_layer);
        fh.i32(st.sel_op); fh.i32(st.wand_tolerance); fh.b(st.wand_sample_all);
        fh.i32(st.xf_mode); fh.i32(st.xf_interp);
        // Visibility flags
        const uint8_t* vis_bytes = reinterpret_cast<const uint8_t*>(&p.visibility);
        for (size_t i = 0; i < sizeof(p.visibility); ++i) fh.u64(vis_bytes[i]);
        return fh.h;
    }
    if (pid == panel_id::kLayers) {
        fh.f32(st.layer_scroll_y);
        fh.b(st.blend_dropdown_open);
        fh.i32(st.layer_dnd_target_idx);
        fh.i32(st.layer_dnd_zone);
        fh.u64(st.renaming_layer_id);
        fh.str(st.renaming_layer_buf);
        if (st.renaming_layer_id != 0) fh.u64(win.focused_id());
        if (cur) {
            fh.i32(cur->doc.activeIndex());
            fh.i32(cur->doc.count());
            for (const auto& l : cur->doc.layers()) {
                fh.u64(l.id); fh.u64(l.parentId);
                fh.b(l.visible); fh.b(l.expanded); fh.f32(l.opacity);
                fh.i32(static_cast<int32_t>(l.blend)); fh.b(l.clipped);
                fh.b(l.hasMask); fh.b(l.maskEnabled); fh.b(l.editingMask);
                fh.b(l.alphaLock); fh.b(l.locked); fh.b(l.reference);
                fh.i32(static_cast<int32_t>(l.kind));
                fh.u64(l.pixelRevision); fh.u64(l.maskRevision);
                fh.str(l.name);
            }
        }
        return fh.h;
    }
    return 0ULL;
}

class CachedPanelView final : public RetainedView {
public:
    explicit CachedPanelView(std::string pid) : pid_(std::move(pid)) {}

    void sync_context(StudioAppState* st, DocumentTab* cur, const StudioPalette& pal, uint64_t fp) {
        st_ = st;
        cur_ = cur;
        pal_ = pal;
        if (!has_fp_ || last_fp_ != fp) {
            has_fp_ = true;
            last_fp_ = fp;
            invalidate_subtree();
        }
    }

    ElementPtr render(Window& win) override {
        if (!st_) return div().flex_1().into_any();
        if (pid_ == panel_id::kToolStrip)    return panels::build_tool_strip(*st_, cur_, pal_, win);
        if (pid_ == panel_id::kSubTools)     return panels::build_subtools_panel(*st_, cur_, pal_, win);
        if (pid_ == panel_id::kToolProperty) return panels::build_tool_property_panel(*st_, cur_, pal_, win);
        if (pid_ == panel_id::kBrushSize)    return panels::build_brush_size_panel(*st_, cur_, pal_, win);
        if (pid_ == panel_id::kColor)        return panels::build_color_panel(*st_, cur_, pal_, win);
        if (pid_ == panel_id::kLayers)       return panels::build_layers_panel(*st_, cur_, pal_, win);
        return div().flex_1().bg(pal_.bg_panel).into_any();
    }

private:
    std::string pid_;
    StudioAppState* st_ = nullptr;
    DocumentTab* cur_ = nullptr;
    StudioPalette pal_{};
    uint64_t last_fp_ = 0;
    bool has_fp_ = false;
};

struct DockPanelViewCache {
    std::unordered_map<std::string, ViewHandle<CachedPanelView>> views;
};

std::string path_key(const std::vector<int>& path, int idx) {
    std::string s = "dock-spl";
    for (int p : path) {
        s += "-";
        s += std::to_string(p);
    }
    s += "-" + std::to_string(idx);
    return s;
}

const char* relation_label(DockDropRelation r) {
    switch (r) {
    case DockDropRelation::Center: return "Merge as Tab";
    case DockDropRelation::Left:   return "Dock Left";
    case DockDropRelation::Right:  return "Dock Right";
    case DockDropRelation::Top:    return "Dock Top";
    case DockDropRelation::Bottom: return "Dock Bottom";
    case DockDropRelation::None:   break;
    }
    return "";
}

ElementPtr build_panel_body(std::string_view pid, StudioAppState& st, DocumentTab* cur,
                            const StudioPalette& pal, Window& win) {
    if (pid == panel_id::kCanvas)    return panels::build_canvas_column(st, cur, pal, win);
    if (pid == panel_id::kNavigator) return panels::build_navigator_panel(st, cur, pal, win);

    if (pid == panel_id::kToolStrip || pid == panel_id::kSubTools ||
        pid == panel_id::kToolProperty || pid == panel_id::kBrushSize ||
        pid == panel_id::kColor || pid == panel_id::kLayers) {
        auto& cache = win.use_persisted_state<DockPanelViewCache>(element_id("prisma::dock_panel_views"));
        const std::string key(pid);
        auto& vh = cache.views[key];
        CachedPanelView* view = vh.valid() ? win.get_view(vh) : nullptr;
        if (!view) {
            vh = win.create_view<CachedPanelView>(key);
            view = win.get_view(vh);
        }
        if (view) {
            const uint64_t fp = fingerprint_panel(pid, st, cur, win);
            view->sync_context(&st, cur, pal, fp);
            return win.retained_view(vh).flex_1().size_full().into_any();
        }
    }
    return div().flex_1().bg(pal.bg_panel).into_any();
}

std::string panel_display_title(const DockLayoutModel& model, const StudioAppState& st,
                                const DocumentTab* cur, std::string_view pid) {
    if (pid == panel_id::kToolProperty) {
        if (cur && cur->doc.isTransformActive()) return "Free Transform";
        if (st.tool == ActiveTool::Gradient) return "Gradient";
        if (st.tool == ActiveTool::Liquify) return "Liquify";
        if (st.tool == ActiveTool::Fill) return "Fill Bucket";
        if (st.tool == ActiveTool::MagicFill) return "Magic Fill";
        if (st.tool == ActiveTool::SelectRect || st.tool == ActiveTool::SelectLasso || st.tool == ActiveTool::MagicWand) {
            return "Selection";
        }
        return "Tool Property";
    }
    if (const DockPanelDef* def = model.definition(pid)) {
        return def->title;
    }
    return std::string(pid);
}

void commit_panel_drop(StudioAppState& st, Window& win) {
    auto& ui = st.dock_ui;
    const std::string pid = ui.drag_panel_id;
    const bool was_active = ui.drag_active;
    const std::string anchor = ui.drop_anchor;
    const DockDropRelation rel = ui.drop_relation;
    const Vec2 pt = ui.drag_pointer_pos;
    const Vec2 grab = ui.drag_grab_offset;
    const float w = ui.drag_w;
    const float h = ui.drag_h;

    ui.drag_armed = false;
    ui.drag_active = false;
    ui.drag_panel_id.clear();
    ui.drop_anchor.clear();
    ui.drop_relation = DockDropRelation::None;
    ui.drop_preview_rect = {};

    if (!was_active || pid.empty()) return;

    if (rel != DockDropRelation::None) {
        st.dock_layout.dock_panel(pid, anchor, rel);
    } else {
        const Size vp = win.viewport_size();
        const float fx = std::clamp(pt.x - grab.x, 8.0f, std::max(8.0f, vp.width - std::max(180.0f, w)));
        const float fy = std::clamp(pt.y - grab.y, 36.0f, std::max(36.0f, vp.height - 60.0f));
        st.dock_layout.float_panel(pid, fx, fy, w, h);
    }
    st.settings.dock_layout_json = st.dock_layout.to_json();
    save_studio_settings(st.settings);
    win.notify();
}

void handle_tab_drag_pointer(StudioAppState& st, Window& win, uint64_t capture_id,
                             const std::string& pid, bool from_floating,
                             float panel_w, float panel_h, PointerEvent& ev) {
    auto& ui = st.dock_ui;
    if (ev.action == PointerAction::Down && ev.button == MouseButton::Left) {
        ui.drag_armed = true;
        ui.drag_active = false;
        ui.drag_from_floating = from_floating;
        ui.drag_panel_id = pid;
        ui.drag_start_pos = ev.sample.position;
        ui.drag_pointer_pos = ev.sample.position;
        ui.drag_w = std::clamp(panel_w, 220.0f, 380.0f);
        ui.drag_h = std::clamp(panel_h, 200.0f, 480.0f);
        ui.drag_grab_offset = {std::min(90.0f, ui.drag_w * 0.4f), 12.0f};
        ui.drop_anchor.clear();
        ui.drop_relation = DockDropRelation::None;
        ui.drop_preview_rect = {};
        if (from_floating) {
            st.dock_layout.bring_floating_to_front(pid);
            for (const auto& f : st.dock_layout.floating_panels()) {
                if (f.id == pid) {
                    ui.drag_grab_offset = {
                        std::clamp(ev.sample.position.x - f.x, 12.0f, std::max(12.0f, f.width - 40.0f)),
                        std::clamp(ev.sample.position.y - f.y, 4.0f, 22.0f)
                    };
                    break;
                }
            }
        }
        win.capture_mouse(capture_id);
        ev.handled = true;
        return;
    }

    if (ev.action == PointerAction::Move && ui.drag_armed && ui.drag_panel_id == pid) {
        ui.drag_pointer_pos = ev.sample.position;
        const float dist = std::hypot(ev.sample.position.x - ui.drag_start_pos.x,
                                      ev.sample.position.y - ui.drag_start_pos.y);
        if (!ui.drag_active && dist >= kDragHysteresisPx) {
            ui.drag_active = true;
        }
        if (ui.drag_active) {
            if (from_floating) {
                const Size vp = win.viewport_size();
                const float nx = std::clamp(ev.sample.position.x - ui.drag_grab_offset.x,
                                            0.0f, std::max(0.0f, vp.width - 120.0f));
                const float ny = std::clamp(ev.sample.position.y - ui.drag_grab_offset.y,
                                            32.0f, std::max(32.0f, vp.height - 48.0f));
                st.dock_layout.move_floating(pid, nx, ny);
            }
            const DropTargetResult res = resolve_dock_drop_target(ui, pid, ev.sample.position);
            ui.drop_anchor = res.anchor_id;
            ui.drop_relation = res.relation;
            ui.drop_preview_rect = res.preview_rect;
            win.notify();
        }
        ev.handled = true;
        return;
    }

    if ((ev.action == PointerAction::Up || ev.action == PointerAction::Cancel) &&
        ui.drag_armed && ui.drag_panel_id == pid) {
        win.release_mouse();
        if (ev.action == PointerAction::Cancel) {
            ui.drag_armed = false;
            ui.drag_active = false;
            ui.drag_panel_id.clear();
            ui.drop_relation = DockDropRelation::None;
            win.notify();
        } else if (ui.drag_active) {
            commit_panel_drop(st, win);
        } else {
            // Short click without drag -> activate tab in its group
            ui.drag_armed = false;
            ui.drag_panel_id.clear();
            if (!from_floating) {
                st.dock_layout.activate_panel(pid);
                win.notify();
            }
        }
        ev.handled = true;
    }
}

ElementPtr build_dock_frame(const DockNode& group, StudioAppState& st, DocumentTab* cur,
                            const StudioPalette& pal, Window& win,
                            bool parent_horizontal, bool is_fill, std::optional<float> fixed_sz, float min_sz) {
    const std::string active_id = group.active_panel_id();
    const std::string anchor = group.anchor_id();
    const DockPanelDef* def = st.dock_layout.definition(active_id);
    const bool frameless = (def && def->frameless);

    auto apply_box_sizing = [&](Div& d) {
        if (is_fill) {
            d.flex_1();
        } else if (fixed_sz.has_value()) {
            d.flex_shrink(0.0f);
            if (parent_horizontal) d.w(*fixed_sz);
            else d.h(*fixed_sz);
        }
        if (parent_horizontal) {
            d.h_full();
            if (min_sz > 0.0f) d.min_w(min_sz);
        } else {
            d.w_full();
            if (min_sz > 0.0f) d.min_h(min_sz);
        }
    };

    if (frameless) {
        auto wrap = div().flex().flex_col().overflow_hidden()
            .on_layout([&st, anchor, dockable = (def && def->dockable)](Rect b, float) {
                st.dock_ui.group_rects[anchor] = b;
                st.dock_ui.group_dockable[anchor] = dockable;
            })
            .child(build_panel_body(active_id, st, cur, pal, win));
        apply_box_sizing(wrap);
        return std::move(wrap).into_any();
    }

    // Tabbed / titled DockFrame header (25px)
    auto tabs_row = div().flex().flex_row().flex_1().h_full().items_center().gap(1.0f).overflow_hidden();
    const bool multi_tab = (group.panels.size() > 1);
    for (size_t ti = 0; ti < group.panels.size(); ++ti) {
        const std::string pid = group.panels[ti];
        const bool is_cur = (static_cast<int>(ti) == group.clamped_current());
        const std::string title = panel_display_title(st.dock_layout, st, cur, pid);
        const std::string tab_dom_id = "dock-tab-" + pid;
        const uint64_t tab_cap_id = element_id(tab_dom_id);

        auto tab_el = div().id(tab_dom_id).h_full().px(8.0f)
            .flex().flex_row().items_center().cursor_pointer()
            .bg(is_cur && multi_tab ? pal.bg_panel : Color::transparent())
            .border_b(1.5f, is_cur ? pal.accent : Color::transparent())
            .hover_bg(is_cur && multi_tab ? pal.bg_panel : pal.bg_hover)
            .child(text(title).size(11.5f).color(is_cur ? pal.text : pal.text_muted))
            .on_pointer([&st, &win, tab_cap_id, pid, anchor](PointerEvent& ev) {
                float pw = 260.0f, ph = 300.0f;
                if (auto it = st.dock_ui.group_rects.find(anchor); it != st.dock_ui.group_rects.end()) {
                    pw = it->second.w;
                    ph = it->second.h;
                }
                handle_tab_drag_pointer(st, win, tab_cap_id, pid, false, pw, ph, ev);
            });
        tabs_row.child(std::move(tab_el));
    }

    // Right header actions: Popout/Float & Close
    auto hdr_actions = div().flex().flex_row().items_center().gap(2.0f).pr(4.0f).flex_shrink(0.0f);
    if (active_id == panel_id::kToolProperty) {
        std::string_view wrench_svg = st.icons.get("wrench");
        auto detail_btn = div().id("btn-subtool-detail").size(19).rounded(2.0f)
            .flex().flex_row().items_center().justify_center()
            .hover_bg(pal.bg_hover).cursor_pointer()
            .on_click([&st](ClickEvent&, Window& w) {
                st.dialogs.active = StudioModalKind::SubToolDetail;
                w.notify();
            });
        if (!wrench_svg.empty()) detail_btn.child(svg_string("ico-wrench", wrench_svg).size(11.5f).tint(pal.text_muted));
        else detail_btn.child(text("...").size(10.0f).color(pal.text_muted));
        hdr_actions.child(std::move(detail_btn));
    }
    if (def && def->poppable) {
        hdr_actions.child(
            div().id("dock-pop-" + active_id).size(19).rounded(2.0f)
                .flex().flex_row().items_center().justify_center()
                .hover_bg(pal.bg_hover).cursor_pointer()
                .child(text("^").size(10.5f).color(pal.text_dim))
                .on_click([&st, active_id, anchor](ClickEvent&, Window& w) {
                    float fx = 120.0f, fy = 80.0f, fw = 270.0f, fh = 340.0f;
                    if (auto it = st.dock_ui.group_rects.find(anchor); it != st.dock_ui.group_rects.end()) {
                        fx = it->second.x + 24.0f;
                        fy = std::max(40.0f, it->second.y + 24.0f);
                        fw = std::clamp(it->second.w, 220.0f, 360.0f);
                        fh = std::clamp(it->second.h, 220.0f, 440.0f);
                    }
                    st.dock_layout.float_panel(active_id, fx, fy, fw, fh);
                    st.settings.dock_layout_json = st.dock_layout.to_json();
                    save_studio_settings(st.settings);
                    w.notify();
                })
        );
    }
    if (def && def->closable) {
        hdr_actions.child(
            div().id("dock-cls-" + active_id).size(19).rounded(2.0f)
                .flex().flex_row().items_center().justify_center()
                .hover_bg(pal.bg_hover).cursor_pointer()
                .child(text("x").size(10.5f).color(pal.text_dim))
                .on_click([&st, active_id](ClickEvent&, Window& w) {
                    st.dock_layout.close_panel(active_id);
                    st.settings.dock_layout_json = st.dock_layout.to_json();
                    save_studio_settings(st.settings);
                    w.notify();
                })
        );
    }

    auto header = div().flex().flex_row().w_full().h(25).items_center().justify_between()
        .bg(pal.bg_chrome).border_b(1.0f, pal.border_hairline).flex_shrink(0.0f)
        .child(std::move(tabs_row))
        .child(std::move(hdr_actions));

    auto frame = div().flex().flex_col().bg(pal.bg_panel).overflow_hidden()
        .on_layout([&st, anchor](Rect b, float) {
            st.dock_ui.group_rects[anchor] = b;
            st.dock_ui.group_dockable[anchor] = true;
        })
        .child(std::move(header))
        .child(div().flex().flex_col().flex_1().w_full().overflow_hidden()
                   .child(build_panel_body(active_id, st, cur, pal, win)));

    apply_box_sizing(frame);
    return std::move(frame).into_any();
}

ElementPtr build_dock_node(const DockNode& node, const std::vector<int>& path,
                           bool parent_horizontal,
                           StudioAppState& st, DocumentTab* cur,
                           const StudioPalette& pal, Window& win) {
    if (node.kind == DockNode::Kind::Group) {
        return build_dock_frame(node, st, cur, pal, win, parent_horizontal, node.fill, node.size, node.min_size);
    }

    const bool is_horiz = (node.orientation == DockOrientation::Horizontal);
    auto split_el = div().flex().overflow_hidden();
    if (is_horiz) split_el.flex_row();
    else split_el.flex_col();

    if (node.fill) {
        split_el.flex_1();
    } else if (node.size.has_value()) {
        split_el.flex_shrink(0.0f);
        if (parent_horizontal) split_el.w(*node.size);
        else split_el.h(*node.size);
    }
    if (parent_horizontal) {
        split_el.h_full();
        if (node.min_size > 0.0f) split_el.min_w(node.min_size);
    } else {
        split_el.w_full();
        if (node.min_size > 0.0f) split_el.min_h(node.min_size);
    }

    for (size_t i = 0; i < node.children.size(); ++i) {
        const auto& child = node.children[i];
        if (!child) continue;
        std::vector<int> child_path = path;
        child_path.push_back(static_cast<int>(i));

        if (i > 0) {
            const auto& prev = node.children[i - 1];
            const bool prev_is_toolstrip = (prev->kind == DockNode::Kind::Group &&
                                            !prev->panels.empty() &&
                                            prev->panels[0] == panel_id::kToolStrip);
            if (prev_is_toolstrip) {
                // Non-resizable hairline separator after fixed ToolStrip
                split_el.child(div().w(1).h_full().bg(pal.border_hairline).flex_shrink(0.0f));
            } else {
                const int left_idx = static_cast<int>(i - 1);
                const std::string sid = path_key(path, left_idx);
                const uint64_t cap_id = element_id(sid);
                const bool active_spl = st.dock_ui.splitter_dragging &&
                                        st.dock_ui.splitter_path == path &&
                                        st.dock_ui.splitter_left_idx == left_idx;

                const bool left_fill = prev->fill;
                const bool right_fill = child->fill;
                const float left_sz = prev->size.value_or(240.0f);
                const float right_sz = child->size.value_or(240.0f);
                const float min_l = std::max(80.0f, prev->min_size);
                const float min_r = std::max(80.0f, child->min_size);

                auto spl = div().id(sid).flex_shrink(0.0f)
                    .bg(active_spl ? pal.accent_muted : pal.border_hairline)
                    .hover_bg(pal.accent_muted);
                if (is_horiz) spl.w(kSplitterPx).h_full().cursor_ew_resize();
                else spl.h(kSplitterPx).w_full().cursor_ns_resize();

                spl.on_pointer([&st, &win, path, left_idx, is_horiz, cap_id,
                                left_fill, right_fill, left_sz, right_sz, min_l, min_r](PointerEvent& ev) {
                    auto& ui = st.dock_ui;
                    const float coord = is_horiz ? ev.sample.position.x : ev.sample.position.y;
                    if (ev.action == PointerAction::Down && ev.button == MouseButton::Left) {
                        ui.splitter_dragging = true;
                        ui.splitter_path = path;
                        ui.splitter_left_idx = left_idx;
                        ui.splitter_horizontal = is_horiz;
                        ui.splitter_start_coord = coord;
                        ui.splitter_init_left = left_sz;
                        ui.splitter_init_right = right_sz;
                        ui.splitter_left_fill = left_fill;
                        ui.splitter_right_fill = right_fill;
                        ui.splitter_min_left = min_l;
                        ui.splitter_min_right = min_r;
                        win.capture_mouse(cap_id);
                        ev.handled = true;
                        return;
                    }
                    if (ev.action == PointerAction::Move && ui.splitter_dragging &&
                        ui.splitter_path == path && ui.splitter_left_idx == left_idx) {
                        const float delta = coord - ui.splitter_start_coord;
                        std::vector<int> p_left = path;
                        p_left.push_back(left_idx);
                        std::vector<int> p_right = path;
                        p_right.push_back(left_idx + 1);

                        if (!ui.splitter_left_fill && ui.splitter_right_fill) {
                            st.dock_layout.set_node_size(p_left, std::clamp(ui.splitter_init_left + delta, ui.splitter_min_left, 640.0f));
                        } else if (ui.splitter_left_fill && !ui.splitter_right_fill) {
                            st.dock_layout.set_node_size(p_right, std::clamp(ui.splitter_init_right - delta, ui.splitter_min_right, 640.0f));
                        } else if (!ui.splitter_left_fill && !ui.splitter_right_fill) {
                            const float total = ui.splitter_init_left + ui.splitter_init_right;
                            const float nl = std::clamp(ui.splitter_init_left + delta, ui.splitter_min_left,
                                                        std::max(ui.splitter_min_left, total - ui.splitter_min_right));
                            const float nr = std::max(ui.splitter_min_right, total - nl);
                            st.dock_layout.set_node_size(p_left, nl);
                            st.dock_layout.set_node_size(p_right, nr);
                        }
                        win.notify();
                        ev.handled = true;
                        return;
                    }
                    if ((ev.action == PointerAction::Up || ev.action == PointerAction::Cancel) &&
                        ui.splitter_dragging && ui.splitter_path == path && ui.splitter_left_idx == left_idx) {
                        ui.splitter_dragging = false;
                        win.release_mouse();
                        st.settings.dock_layout_json = st.dock_layout.to_json();
                        save_studio_settings(st.settings);
                        win.notify();
                        ev.handled = true;
                    }
                });
                split_el.child(std::move(spl));
            }
        }

        split_el.child(build_dock_node(*child, child_path, is_horiz, st, cur, pal, win));
    }

    return std::move(split_el).into_any();
}

} // namespace

DropTargetResult resolve_dock_drop_target(const DockInteractionState& ui,
                                          std::string_view dragged_panel_id,
                                          Vec2 pt) {
    DropTargetResult res{};
    const Rect ws = ui.workspace_rect;
    if (ws.empty() || !ws.contains(pt)) return res;

    // 1. Outer workspace edge bands (full-height / full-width edge dock)
    const float left_edge_x = ws.x + 38.0f; // Right of fixed ToolStrip
    if (pt.x >= left_edge_x && pt.x <= left_edge_x + kOuterEdgeBand) {
        res.anchor_id.clear();
        res.relation = DockDropRelation::Left;
        res.preview_rect = {left_edge_x, ws.y, std::min(240.0f, ws.w * 0.25f), ws.h};
        return res;
    }
    if (pt.x >= ws.right() - kOuterEdgeBand) {
        const float w = std::min(250.0f, ws.w * 0.25f);
        res.anchor_id.clear();
        res.relation = DockDropRelation::Right;
        res.preview_rect = {ws.right() - w, ws.y, w, ws.h};
        return res;
    }
    if (pt.y <= ws.y + kOuterEdgeBand) {
        const float h = std::min(180.0f, ws.h * 0.25f);
        res.anchor_id.clear();
        res.relation = DockDropRelation::Top;
        res.preview_rect = {left_edge_x, ws.y, std::max(80.0f, ws.w - 38.0f), h};
        return res;
    }
    if (pt.y >= ws.bottom() - kOuterEdgeBand) {
        const float h = std::min(180.0f, ws.h * 0.25f);
        res.anchor_id.clear();
        res.relation = DockDropRelation::Bottom;
        res.preview_rect = {left_edge_x, ws.bottom() - h, std::max(80.0f, ws.w - 38.0f), h};
        return res;
    }

    // 2. Per-panel drop zones (Left / Right / Top / Bottom / Center tab-merge)
    for (const auto& [anchor, rc] : ui.group_rects) {
        if (anchor == dragged_panel_id || anchor == panel_id::kToolStrip) continue;
        if (rc.empty() || !rc.contains(pt)) continue;

        const bool target_dockable = ui.group_dockable.count(anchor) ? ui.group_dockable.at(anchor) : false;
        const float fx = (pt.x - rc.x) / std::max(1.0f, rc.w);
        const float fy = (pt.y - rc.y) / std::max(1.0f, rc.h);

        // Main canvas only accepts edge docking (never Center tab-merge)
        if (!target_dockable) {
            constexpr float kCanvasEdge = 0.22f;
            if (fx < kCanvasEdge) {
                const float w = std::min(250.0f, rc.w * 0.32f);
                return {anchor, DockDropRelation::Left, {rc.x, rc.y, w, rc.h}};
            }
            if (fx > 1.0f - kCanvasEdge) {
                const float w = std::min(250.0f, rc.w * 0.32f);
                return {anchor, DockDropRelation::Right, {rc.right() - w, rc.y, w, rc.h}};
            }
            if (fy < kCanvasEdge) {
                const float h = std::min(180.0f, rc.h * 0.30f);
                return {anchor, DockDropRelation::Top, {rc.x, rc.y, rc.w, h}};
            }
            if (fy > 1.0f - kCanvasEdge) {
                const float h = std::min(180.0f, rc.h * 0.30f);
                return {anchor, DockDropRelation::Bottom, {rc.x, rc.bottom() - h, rc.w, h}};
            }
            return res;
        }

        // Dockable panel: inner 44% -> Center (merge as tab); outer bands -> directional split
        if (fx >= 0.28f && fx <= 0.72f && fy >= 0.25f && fy <= 0.75f) {
            return {anchor, DockDropRelation::Center, rc};
        }

        const float d_left = fx;
        const float d_right = 1.0f - fx;
        const float d_top = fy;
        const float d_bottom = 1.0f - fy;
        const float m = std::min({d_left, d_right, d_top, d_bottom});
        if (m == d_left)   return {anchor, DockDropRelation::Left,   {rc.x, rc.y, rc.w * 0.5f, rc.h}};
        if (m == d_right)  return {anchor, DockDropRelation::Right,  {rc.x + rc.w * 0.5f, rc.y, rc.w * 0.5f, rc.h}};
        if (m == d_top)    return {anchor, DockDropRelation::Top,    {rc.x, rc.y, rc.w, rc.h * 0.5f}};
        return {anchor, DockDropRelation::Bottom, {rc.x, rc.y + rc.h * 0.5f, rc.w, rc.h * 0.5f}};
    }

    return res;
}

ElementPtr build_dock_workspace(StudioAppState& st, DocumentTab* cur,
                                const StudioPalette& pal, Window& win) {
    auto root_el = div().flex().flex_row().flex_1().w_full().overflow_hidden()
        .on_layout([&st](Rect b, float) {
            st.dock_ui.workspace_rect = b;
        });

    if (const auto& root_node = st.dock_layout.root()) {
        std::vector<int> root_path;
        root_el.child(build_dock_node(*root_node, root_path, true, st, cur, pal, win));
    }

    // Floating palettes rendered above the dock tree via deferred overlays
    for (const auto& fp : st.dock_layout.floating_panels()) {
        const std::string pid = fp.id;
        const std::string title = panel_display_title(st.dock_layout, st, cur, pid);
        const std::string hdr_id_str = "float-hdr-" + pid;
        const uint64_t hdr_cap = element_id(hdr_id_str);
        const std::string rsz_id_str = "float-rsz-" + pid;
        const uint64_t rsz_cap = element_id(rsz_id_str);

        auto hdr = div().id(hdr_id_str).flex().flex_row().w_full().h(26).px(8.0f)
            .items_center().justify_between().cursor_pointer()
            .bg(pal.bg_chrome).border_b(1.0f, pal.border_hairline).flex_shrink(0.0f)
            .on_pointer([&st, &win, hdr_cap, pid, w = fp.width, h = fp.height](PointerEvent& ev) {
                handle_tab_drag_pointer(st, win, hdr_cap, pid, true, w, h, ev);
            })
            .child(text(title).size(11.5f).color(pal.text))
            .child(
                div().flex().flex_row().items_center().gap(3.0f)
                    .child(
                        div().id("float-dock-" + pid).px(5.0f).h(18).rounded(2.0f)
                            .flex().flex_row().items_center().justify_center()
                            .hover_bg(pal.bg_hover).cursor_pointer()
                            .on_mouse_down([](MouseDownEvent& ev) { ev.handled = true; })
                            .child(text("Dock").size(9.5f).color(pal.text_muted))
                            .on_click([&st, pid](ClickEvent&, Window& w) {
                                st.dock_layout.close_panel(pid);
                                st.dock_layout.show_panel(pid);
                                st.settings.dock_layout_json = st.dock_layout.to_json();
                                save_studio_settings(st.settings);
                                w.notify();
                            })
                    )
                    .child(
                        div().id("float-cls-" + pid).size(18).rounded(2.0f)
                            .flex().flex_row().items_center().justify_center()
                            .hover_bg(pal.bg_hover).cursor_pointer()
                            .on_mouse_down([](MouseDownEvent& ev) { ev.handled = true; })
                            .child(text("x").size(10.5f).color(pal.text_dim))
                            .on_click([&st, pid](ClickEvent&, Window& w) {
                                st.dock_layout.close_panel(pid);
                                st.settings.dock_layout_json = st.dock_layout.to_json();
                                save_studio_settings(st.settings);
                                w.notify();
                            })
                    )
            );

        auto resize_grip = div().id(rsz_id_str).size(12).absolute().right(0.0f).bottom(0.0f)
            .cursor_ew_resize()
            .on_pointer([&st, &win, rsz_cap, pid, init_w = fp.width, init_h = fp.height](PointerEvent& ev) {
                auto& ui = st.dock_ui;
                if (ev.action == PointerAction::Down && ev.button == MouseButton::Left) {
                    ui.floating_resizing = true;
                    ui.floating_resize_id = pid;
                    ui.floating_resize_anchor = ev.sample.position;
                    ui.floating_resize_init = {init_w, init_h};
                    st.dock_layout.bring_floating_to_front(pid);
                    win.capture_mouse(rsz_cap);
                    ev.handled = true;
                } else if (ev.action == PointerAction::Move && ui.floating_resizing && ui.floating_resize_id == pid) {
                    const float nw = ui.floating_resize_init.width + (ev.sample.position.x - ui.floating_resize_anchor.x);
                    const float nh = ui.floating_resize_init.height + (ev.sample.position.y - ui.floating_resize_anchor.y);
                    st.dock_layout.resize_floating(pid, nw, nh);
                    win.notify();
                    ev.handled = true;
                } else if ((ev.action == PointerAction::Up || ev.action == PointerAction::Cancel) &&
                           ui.floating_resizing && ui.floating_resize_id == pid) {
                    ui.floating_resizing = false;
                    ui.floating_resize_id.clear();
                    win.release_mouse();
                    st.settings.dock_layout_json = st.dock_layout.to_json();
                    save_studio_settings(st.settings);
                    win.notify();
                    ev.handled = true;
                }
            });

        auto card = div().id("float-card-" + pid).flex().flex_col()
            .absolute().left(fp.x).top(fp.y).w(fp.width).h(fp.height)
            .rounded(4.0f).bg(pal.bg_panel).border_1(pal.border_control).shadow_lg().overflow_hidden()
            .on_mouse_down([&st, pid](MouseDownEvent& ev) {
                st.dock_layout.bring_floating_to_front(pid);
                ev.handled = true;
            })
            .child(std::move(hdr))
            .child(div().flex().flex_col().flex_1().w_full().overflow_hidden()
                       .child(build_panel_body(pid, st, cur, pal, win)))
            .child(std::move(resize_grip));

        root_el.child(deferred(std::move(card)));
    }

    // Live obsidian-purple drop-zone preview + floating drag ghost while dragging a panel/tab
    if (st.dock_ui.drag_active && !st.dock_ui.drag_panel_id.empty()) {
        auto overlay = div().inset_0();
        if (st.dock_ui.drop_relation != DockDropRelation::None && !st.dock_ui.drop_preview_rect.empty()) {
            const Rect pr = st.dock_ui.drop_preview_rect;
            overlay.child(
                div().absolute().left(pr.x).top(pr.y).w(pr.w).h(pr.h).rounded(3.0f)
                    .bg(pal.accent.mul_alpha(0.20f))
                    .border(1.5f, pal.accent)
                    .flex().flex_col().items_center().justify_center()
                    .child(
                        div().px(10.0f).py(4.0f).rounded(3.0f)
                            .bg(pal.bg_chrome.mul_alpha(0.92f))
                            .border_1(pal.accent)
                            .child(text(relation_label(st.dock_ui.drop_relation)).size(11.5f).color(pal.text))
                    )
            );
        }
        if (!st.dock_ui.drag_from_floating) {
            const std::string title = panel_display_title(st.dock_layout, st, cur, st.dock_ui.drag_panel_id);
            const float gx = st.dock_ui.drag_pointer_pos.x - 70.0f;
            const float gy = st.dock_ui.drag_pointer_pos.y - 14.0f;
            overlay.child(
                div().absolute().left(gx).top(gy).w(150.0f).h(28.0f).px(10.0f).rounded(3.0f)
                    .bg(pal.bg_panel.mul_alpha(0.94f)).border_1(pal.accent).shadow_md()
                    .flex().flex_row().items_center().justify_center()
                    .child(text(title).size(11.5f).color(pal.text))
            );
        }
        root_el.child(deferred(std::move(overlay), 50));
    }

    return std::move(root_el).into_any();
}

} // namespace prisma::desktop::dock
