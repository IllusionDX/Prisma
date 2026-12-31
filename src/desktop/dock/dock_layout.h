#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>

namespace prisma::desktop::dock {

enum class DockOrientation : uint8_t {
    Horizontal = 0,
    Vertical = 1
};

enum class DockDropRelation : uint8_t {
    None = 0,
    Center = 1, // Merge as a tab inside the target group
    Left = 2,
    Right = 3,
    Top = 4,
    Bottom = 5
};

namespace panel_id {
inline constexpr const char* kToolStrip    = "toolstrip";
inline constexpr const char* kSubTools     = "subtools";
inline constexpr const char* kToolProperty = "toolproperty";
inline constexpr const char* kBrushSize    = "brushsize";
inline constexpr const char* kCanvas       = "canvas";
inline constexpr const char* kNavigator    = "navigator";
inline constexpr const char* kColor        = "color";
inline constexpr const char* kLayers       = "layers";
} // namespace panel_id

struct DockPanelDef {
    std::string id;
    std::string title;
    bool frameless = false;
    bool closable = true;
    bool dockable = true;
    bool poppable = true;
    bool is_main_surface = false;
    float min_size = 120.0f;
    float default_size = 220.0f;
};

struct DockNode {
    enum class Kind : uint8_t {
        Split = 0,
        Group = 1
    };

    Kind kind = Kind::Group;
    DockOrientation orientation = DockOrientation::Horizontal;
    std::vector<std::shared_ptr<DockNode>> children; // Split only
    std::vector<std::string> panels;                 // Group only
    int current = 0;                                 // Group active tab index
    std::optional<float> size;                       // Fixed span along parent's split axis
    bool fill = false;                               // Claims remaining space in parent split
    float min_size = 0.0f;

    int clamped_current() const noexcept {
        if (panels.empty()) return 0;
        if (current < 0) return 0;
        if (current >= static_cast<int>(panels.size())) return static_cast<int>(panels.size()) - 1;
        return current;
    }

    std::string active_panel_id() const {
        if (panels.empty()) return {};
        return panels[static_cast<size_t>(clamped_current())];
    }

    std::string anchor_id() const {
        if (panels.empty()) return {};
        return panels.front();
    }

    static std::shared_ptr<DockNode> make_group(std::vector<std::string> panel_ids,
                                                int active_idx = 0,
                                                std::optional<float> fixed_size = std::nullopt,
                                                bool is_fill = false,
                                                float min_sz = 0.0f) {
        auto n = std::make_shared<DockNode>();
        n->kind = Kind::Group;
        n->panels = std::move(panel_ids);
        n->current = active_idx;
        n->size = fixed_size;
        n->fill = is_fill;
        n->min_size = min_sz;
        return n;
    }

    static std::shared_ptr<DockNode> make_split(DockOrientation orient,
                                                std::vector<std::shared_ptr<DockNode>> kids,
                                                std::optional<float> fixed_size = std::nullopt,
                                                bool is_fill = false,
                                                float min_sz = 0.0f) {
        auto n = std::make_shared<DockNode>();
        n->kind = Kind::Split;
        n->orientation = orient;
        n->children = std::move(kids);
        n->size = fixed_size;
        n->fill = is_fill;
        n->min_size = min_sz;
        return n;
    }

    std::shared_ptr<DockNode> clone() const {
        auto copy = std::make_shared<DockNode>(*this);
        copy->children.clear();
        copy->children.reserve(children.size());
        for (const auto& c : children) {
            copy->children.push_back(c ? c->clone() : nullptr);
        }
        return copy;
    }

    std::shared_ptr<DockNode> with_placement(std::optional<float> new_size, bool new_fill, float new_min) const {
        auto copy = clone();
        copy->size = new_size;
        copy->fill = new_fill;
        copy->min_size = new_min;
        return copy;
    }
};

struct FloatingPanelState {
    std::string id;
    float x = 120.0f;
    float y = 80.0f;
    float width = 260.0f;
    float height = 340.0f;
};

// Recursive tree-based docking model supporting arbitrary horizontal/vertical splits,
// tabbed panel groups, floating palettes, outer-edge docking, splitter resizing,
// automatic split normalization, and JSON persistence.
class DockLayoutModel {
public:
    static constexpr float kMinSpan = 100.0f;
    static constexpr float kMinFloatingWidth = 180.0f;
    static constexpr float kMinFloatingHeight = 140.0f;

    DockLayoutModel();

    void register_panel(DockPanelDef def);
    const DockPanelDef* definition(std::string_view id) const;
    bool is_main_surface(std::string_view id) const;

    const std::shared_ptr<DockNode>& root() const noexcept { return root_; }
    const std::vector<FloatingPanelState>& floating_panels() const noexcept { return floating_; }
    const std::vector<std::string>& toggleable_panel_ids() const noexcept { return toggleable_ids_; }
    uint64_t revision() const noexcept { return revision_; }

    static std::shared_ptr<DockNode> create_default_root();
    void reset_default();

    // Queries
    bool is_docked(std::string_view id) const;
    bool is_floating(std::string_view id) const;
    bool is_visible(std::string_view id) const;
    const DockNode* find_group_of(std::string_view id) const;
    bool holds_main_surface(const DockNode* node) const;
    std::vector<const DockNode*> all_groups() const;

    // Mutations
    bool dock_panel(std::string_view panel_id,
                    std::string_view anchor_id,
                    DockDropRelation relation,
                    float span = 0.0f);
    bool set_group_active_tab(std::string_view anchor_id, int index);
    bool activate_panel(std::string_view panel_id);
    bool float_panel(std::string_view panel_id, float x, float y, float width, float height);
    bool move_floating(std::string_view panel_id, float x, float y);
    bool resize_floating(std::string_view panel_id, float width, float height);
    bool bring_floating_to_front(std::string_view panel_id);
    bool close_panel(std::string_view panel_id);
    bool show_panel(std::string_view panel_id);
    bool toggle_panel(std::string_view panel_id);

    // Resizes child at `child_path` in the tree to `new_size` (non-fill nodes only).
    bool set_node_size(const std::vector<int>& path, float new_size);

    // Persistence
    nlohmann::json to_json() const;
    bool from_json(const nlohmann::json& j);

private:
    void register_defaults();
    std::shared_ptr<DockNode> normalize(const std::shared_ptr<DockNode>& node) const;
    float default_size_for(const DockNode& node) const;
    std::shared_ptr<DockNode> without(const std::shared_ptr<DockNode>& node, std::string_view id) const;
    std::shared_ptr<DockNode> insert(const std::shared_ptr<DockNode>& node,
                                     std::string_view anchor_id,
                                     std::string_view panel_id,
                                     DockDropRelation rel,
                                     float span) const;
    std::shared_ptr<DockNode> surround(const std::shared_ptr<DockNode>& node,
                                       std::string_view panel_id,
                                       DockDropRelation rel,
                                       float span) const;
    std::pair<std::string, DockDropRelation> natural_placement_for(std::string_view id) const;
    std::string find_main_surface_anchor() const;
    std::string first_dockable_panel() const;
    void remove_floating(std::string_view id);

    std::unordered_map<std::string, DockPanelDef> defs_;
    std::vector<std::string> toggleable_ids_;
    std::shared_ptr<DockNode> root_;
    std::vector<FloatingPanelState> floating_;
    uint64_t revision_ = 0;
};

} // namespace prisma::desktop::dock
