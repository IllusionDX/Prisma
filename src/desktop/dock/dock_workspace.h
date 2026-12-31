#pragma once

#include <string>
#include <unordered_map>
#include <vector>

#include "dock/dock_layout.h"
#include "prismaui/prismaui.h"
#include "widgets/studio_widgets.h"

namespace prisma::desktop {
struct StudioAppState;
struct DocumentTab;
}

namespace prisma::desktop::dock {

struct DockInteractionState {
    // Recorded per-frame panel rects (for drop-zone hit-testing during panel drag)
    prismaui::Rect workspace_rect{};
    std::unordered_map<std::string, prismaui::Rect> group_rects; // keyed by group anchor_id
    std::unordered_map<std::string, bool> group_dockable;        // keyed by group anchor_id

    // Active splitter drag state (works for both horizontal & vertical splits at any tree depth)
    bool splitter_dragging = false;
    std::vector<int> splitter_path; // Path to the split node
    int splitter_left_idx = -1;     // Index of the child before the splitter
    bool splitter_horizontal = true;
    float splitter_start_coord = 0.0f;
    float splitter_init_left = 0.0f;
    float splitter_init_right = 0.0f;
    bool splitter_left_fill = false;
    bool splitter_right_fill = false;
    float splitter_min_left = 100.0f;
    float splitter_min_right = 100.0f;

    // Active panel/tab drag-and-drop state (docked or floating -> redock / tab-merge / float)
    bool drag_armed = false;
    bool drag_active = false;
    bool drag_from_floating = false;
    std::string drag_panel_id;
    prismaui::Vec2 drag_start_pos{};
    prismaui::Vec2 drag_pointer_pos{};
    prismaui::Vec2 drag_grab_offset{80.0f, 12.0f};
    float drag_w = 250.0f;
    float drag_h = 300.0f;

    // Resolved live drop target while dragging
    std::string drop_anchor;
    DockDropRelation drop_relation = DockDropRelation::None;
    prismaui::Rect drop_preview_rect{};

    // Active floating palette resize state (bottom-right handle)
    bool floating_resizing = false;
    std::string floating_resize_id;
    prismaui::Vec2 floating_resize_anchor{};
    prismaui::Size floating_resize_init{};

    // Per-panel independent scroll offsets
    float subtools_scroll_y = 0.0f;
    float subtools_max_scroll = 0.0f;
    float toolprop_scroll_y = 0.0f;
    float toolprop_max_scroll = 0.0f;
    float brushsize_scroll_y = 0.0f;
    float brushsize_max_scroll = 0.0f;
    float color_scroll_y = 0.0f;
    float color_max_scroll = 0.0f;
    float grad_presets_scroll_y = 0.0f;
    float grad_presets_max_scroll = 0.0f;
};

// Resolves the dock drop zone (`Center`, `Left`, `Right`, `Top`, `Bottom`, or `None`)
// for pointer position `pt` over the recorded workspace and group bounds.
struct DropTargetResult {
    std::string anchor_id;
    DockDropRelation relation = DockDropRelation::None;
    prismaui::Rect preview_rect{};
};

DropTargetResult resolve_dock_drop_target(const DockInteractionState& ui,
                                          std::string_view dragged_panel_id,
                                          prismaui::Vec2 pt);

// Renders the complete recursive dock workspace (splits, splitters, tabbed panel frames,
// floating palettes, and live obsidian-purple drop-zone preview overlays).
prismaui::ElementPtr build_dock_workspace(StudioAppState& st, DocumentTab* cur,
                                          const widgets::StudioPalette& pal,
                                          prismaui::Window& win);

} // namespace prisma::desktop::dock
