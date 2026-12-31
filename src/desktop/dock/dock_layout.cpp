#include "dock/dock_layout.h"

#include <algorithm>
#include <cmath>

namespace prisma::desktop::dock {

namespace {

int index_of(const std::vector<std::string>& list, std::string_view target) {
    for (size_t i = 0; i < list.size(); ++i) {
        if (list[i] == target) return static_cast<int>(i);
    }
    return -1;
}

const DockNode* find_group_rec(const DockNode* node, std::string_view id) {
    if (!node) return nullptr;
    if (node->kind == DockNode::Kind::Group) {
        return index_of(node->panels, id) >= 0 ? node : nullptr;
    }
    for (const auto& c : node->children) {
        if (const DockNode* hit = find_group_rec(c.get(), id)) return hit;
    }
    return nullptr;
}

void collect_groups_rec(const DockNode* node, std::vector<const DockNode*>& out) {
    if (!node) return;
    if (node->kind == DockNode::Kind::Group) {
        out.push_back(node);
        return;
    }
    for (const auto& c : node->children) {
        collect_groups_rec(c.get(), out);
    }
}

std::shared_ptr<DockNode> with_current_rec(const std::shared_ptr<DockNode>& node,
                                           std::string_view anchor_id,
                                           int next_current) {
    if (!node) return nullptr;
    if (node->kind == DockNode::Kind::Group) {
        if (index_of(node->panels, anchor_id) < 0) return node;
        auto copy = node->clone();
        const int max_i = std::max(0, static_cast<int>(copy->panels.size()) - 1);
        copy->current = std::clamp(next_current, 0, max_i);
        return copy;
    }
    auto copy = std::make_shared<DockNode>(*node);
    copy->children.clear();
    copy->children.reserve(node->children.size());
    for (const auto& c : node->children) {
        copy->children.push_back(with_current_rec(c, anchor_id, next_current));
    }
    return copy;
}

std::shared_ptr<DockNode> replace_size_at(const std::shared_ptr<DockNode>& node,
                                          const std::vector<int>& path,
                                          size_t depth,
                                          float new_size) {
    if (!node) return nullptr;
    if (depth >= path.size()) {
        if (node->fill) return node;
        const float clamped = std::max(std::max(node->min_size, 32.0f), new_size);
        return node->with_placement(clamped, false, node->min_size);
    }
    if (node->kind != DockNode::Kind::Split) return node;
    const int idx = path[depth];
    if (idx < 0 || idx >= static_cast<int>(node->children.size())) return node;
    auto copy = std::make_shared<DockNode>(*node);
    copy->children[static_cast<size_t>(idx)] =
        replace_size_at(node->children[static_cast<size_t>(idx)], path, depth + 1, new_size);
    return copy;
}

nlohmann::json node_to_json(const DockNode* node) {
    if (!node) return nullptr;
    nlohmann::json j = nlohmann::json::object();
    j["kind"] = (node->kind == DockNode::Kind::Split) ? "split" : "group";
    j["fill"] = node->fill;
    j["min"] = node->min_size;
    if (node->size.has_value()) j["size"] = *node->size;
    if (node->kind == DockNode::Kind::Split) {
        j["orientation"] = (node->orientation == DockOrientation::Horizontal) ? "horizontal" : "vertical";
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& c : node->children) {
            if (c) arr.push_back(node_to_json(c.get()));
        }
        j["children"] = std::move(arr);
    } else {
        j["panels"] = node->panels;
        j["current"] = node->clamped_current();
    }
    return j;
}

std::shared_ptr<DockNode> node_from_json(const nlohmann::json& j,
                                         const DockLayoutModel& model) {
    if (!j.is_object()) return nullptr;
    const std::string kind_str = j.value("kind", "");
    const bool fill = j.value("fill", false);
    const float min_sz = std::max(0.0f, j.value("min", 0.0f));
    std::optional<float> sz;
    if (j.contains("size") && j["size"].is_number()) {
        sz = std::max(28.0f, j["size"].get<float>());
    }
    if (kind_str == "group") {
        std::vector<std::string> panels;
        if (j.contains("panels") && j["panels"].is_array()) {
            for (const auto& item : j["panels"]) {
                if (item.is_string()) {
                    const std::string pid = item.get<std::string>();
                    if (model.definition(pid) != nullptr && index_of(panels, pid) < 0) {
                        panels.push_back(pid);
                    }
                }
            }
        }
        if (panels.empty()) return nullptr;
        const int cur = std::clamp(j.value("current", 0), 0, static_cast<int>(panels.size()) - 1);
        return DockNode::make_group(std::move(panels), cur, sz, fill, min_sz);
    }
    if (kind_str == "split") {
        const std::string orient_str = j.value("orientation", "horizontal");
        const DockOrientation orient = (orient_str == "vertical")
            ? DockOrientation::Vertical : DockOrientation::Horizontal;
        std::vector<std::shared_ptr<DockNode>> kids;
        if (j.contains("children") && j["children"].is_array()) {
            for (const auto& child_j : j["children"]) {
                if (auto c = node_from_json(child_j, model)) {
                    kids.push_back(std::move(c));
                }
            }
        }
        if (kids.empty()) return nullptr;
        if (kids.size() == 1) return kids[0]->with_placement(sz, fill, std::max(min_sz, kids[0]->min_size));
        return DockNode::make_split(orient, std::move(kids), sz, fill, min_sz);
    }
    return nullptr;
}

} // namespace

DockLayoutModel::DockLayoutModel() {
    toggleable_ids_ = {
        panel_id::kSubTools,
        panel_id::kToolProperty,
        panel_id::kBrushSize,
        panel_id::kNavigator,
        panel_id::kColor,
        panel_id::kLayers
    };
    register_defaults();
    root_ = normalize(create_default_root());
}

void DockLayoutModel::register_defaults() {
    register_panel({panel_id::kToolStrip, "", true, false, false, false, false, 38.0f, 38.0f});
    register_panel({panel_id::kSubTools, "Sub Tool", false, true, true, true, false, 100.0f, 190.0f});
    register_panel({panel_id::kToolProperty, "Tool Property", false, true, true, true, false, 140.0f, 280.0f});
    register_panel({panel_id::kBrushSize, "Brush Size", false, true, true, true, false, 96.0f, 150.0f});
    register_panel({panel_id::kCanvas, "", true, false, false, false, true, 220.0f, 640.0f});
    register_panel({panel_id::kNavigator, "Navigator", false, true, true, true, false, 130.0f, 190.0f});
    register_panel({panel_id::kColor, "Color", false, true, true, true, false, 190.0f, 260.0f});
    register_panel({panel_id::kLayers, "Layers", false, true, true, true, false, 150.0f, 280.0f});
}

void DockLayoutModel::register_panel(DockPanelDef def) {
    defs_[def.id] = std::move(def);
}

const DockPanelDef* DockLayoutModel::definition(std::string_view id) const {
    auto it = defs_.find(std::string(id));
    return (it != defs_.end()) ? &it->second : nullptr;
}

bool DockLayoutModel::is_main_surface(std::string_view id) const {
    const DockPanelDef* d = definition(id);
    return d && d->is_main_surface;
}

std::shared_ptr<DockNode> DockLayoutModel::create_default_root() {
    auto left_col = DockNode::make_split(
        DockOrientation::Vertical,
        {
            DockNode::make_group({panel_id::kSubTools}, 0, 210.0f, false, 100.0f),
            DockNode::make_group({panel_id::kToolProperty}, 0, std::nullopt, true, 140.0f),
            DockNode::make_group({panel_id::kBrushSize}, 0, 152.0f, false, 96.0f),
        },
        256.0f, false, 190.0f);

    auto right_col = DockNode::make_split(
        DockOrientation::Vertical,
        {
            DockNode::make_group({panel_id::kNavigator}, 0, 192.0f, false, 130.0f),
            DockNode::make_group({panel_id::kColor}, 0, 276.0f, false, 190.0f),
            DockNode::make_group({panel_id::kLayers}, 0, std::nullopt, true, 150.0f),
        },
        268.0f, false, 200.0f);

    return DockNode::make_split(
        DockOrientation::Horizontal,
        {
            DockNode::make_group({panel_id::kToolStrip}, 0, 38.0f, false, 38.0f),
            std::move(left_col),
            DockNode::make_group({panel_id::kCanvas}, 0, std::nullopt, true, 220.0f),
            std::move(right_col),
        },
        std::nullopt, true, 0.0f);
}

void DockLayoutModel::reset_default() {
    floating_.clear();
    root_ = normalize(create_default_root());
    ++revision_;
}

bool DockLayoutModel::is_docked(std::string_view id) const {
    return find_group_of(id) != nullptr;
}

bool DockLayoutModel::is_floating(std::string_view id) const {
    for (const auto& f : floating_) {
        if (f.id == id) return true;
    }
    return false;
}

bool DockLayoutModel::is_visible(std::string_view id) const {
    return is_docked(id) || is_floating(id);
}

const DockNode* DockLayoutModel::find_group_of(std::string_view id) const {
    return find_group_rec(root_.get(), id);
}

bool DockLayoutModel::holds_main_surface(const DockNode* node) const {
    if (!node) return false;
    if (node->kind == DockNode::Kind::Group) {
        for (const auto& pid : node->panels) {
            if (is_main_surface(pid)) return true;
        }
        return false;
    }
    for (const auto& c : node->children) {
        if (holds_main_surface(c.get())) return true;
    }
    return false;
}

std::vector<const DockNode*> DockLayoutModel::all_groups() const {
    std::vector<const DockNode*> out;
    collect_groups_rec(root_.get(), out);
    return out;
}

float DockLayoutModel::default_size_for(const DockNode& node) const {
    if (node.kind == DockNode::Kind::Group && !node.panels.empty()) {
        if (const DockPanelDef* def = definition(node.panels.front())) {
            return def->default_size;
        }
    }
    return 240.0f;
}

std::shared_ptr<DockNode> DockLayoutModel::normalize(const std::shared_ptr<DockNode>& node) const {
    if (!node || node->kind != DockNode::Kind::Split) return node;

    std::vector<std::shared_ptr<DockNode>> kids;
    kids.reserve(node->children.size());
    for (const auto& c : node->children) {
        if (!c) continue;
        auto nc = normalize(c);
        if (!nc) continue;
        // Flatten nested splits of the same orientation to keep the tree compact
        if (nc->kind == DockNode::Kind::Split && nc->orientation == node->orientation) {
            for (const auto& gc : nc->children) {
                if (gc) kids.push_back(gc);
            }
        } else {
            kids.push_back(std::move(nc));
        }
    }
    if (kids.empty()) return nullptr;
    if (kids.size() == 1) {
        return kids[0]->with_placement(node->size, node->fill, std::max(node->min_size, kids[0]->min_size));
    }

    int canvas_idx = -1;
    int first_fill_idx = -1;
    for (int i = 0; i < static_cast<int>(kids.size()); ++i) {
        if (canvas_idx < 0 && holds_main_surface(kids[static_cast<size_t>(i)].get())) {
            canvas_idx = i;
        }
        if (first_fill_idx < 0 && kids[static_cast<size_t>(i)]->fill) {
            first_fill_idx = i;
        }
    }

    const int keeper = (canvas_idx >= 0) ? canvas_idx
                     : (first_fill_idx >= 0 ? first_fill_idx : static_cast<int>(kids.size()) - 1);

    for (int i = 0; i < static_cast<int>(kids.size()); ++i) {
        auto& ch = kids[static_cast<size_t>(i)];
        if (i == keeper) {
            if (!ch->fill || ch->size.has_value()) {
                ch = ch->with_placement(std::nullopt, true, ch->min_size);
            }
        } else {
            const float sz = ch->size.value_or(default_size_for(*ch));
            if (ch->fill || !ch->size.has_value()) {
                ch = ch->with_placement(sz, false, ch->min_size);
            }
        }
    }

    auto out = std::make_shared<DockNode>(*node);
    out->children = std::move(kids);
    return out;
}

std::shared_ptr<DockNode> DockLayoutModel::without(const std::shared_ptr<DockNode>& node,
                                                   std::string_view id) const {
    if (!node) return nullptr;
    if (node->kind == DockNode::Kind::Group) {
        const int idx = index_of(node->panels, id);
        if (idx < 0) return node;
        if (node->panels.size() <= 1) return nullptr;
        auto copy = node->clone();
        copy->panels.erase(copy->panels.begin() + idx);
        copy->current = std::clamp(copy->current, 0, static_cast<int>(copy->panels.size()) - 1);
        return copy;
    }

    std::vector<std::shared_ptr<DockNode>> kept;
    kept.reserve(node->children.size());
    for (const auto& c : node->children) {
        if (auto rem = without(c, id)) {
            kept.push_back(std::move(rem));
        }
    }
    if (kept.empty()) return nullptr;
    if (kept.size() == 1) {
        return kept[0]->with_placement(node->size, node->fill, std::max(node->min_size, kept[0]->min_size));
    }
    auto copy = std::make_shared<DockNode>(*node);
    copy->children = std::move(kept);
    return copy;
}

std::shared_ptr<DockNode> DockLayoutModel::insert(const std::shared_ptr<DockNode>& node,
                                                  std::string_view anchor_id,
                                                  std::string_view pid,
                                                  DockDropRelation rel,
                                                  float span) const {
    if (!node) return nullptr;
    const DockPanelDef* def = definition(pid);
    const float def_sz = (span > 20.0f) ? span : (def ? def->default_size : 220.0f);
    const float def_min = def ? def->min_size : kMinSpan;

    if (node->kind == DockNode::Kind::Group) {
        if (index_of(node->panels, anchor_id) < 0) return node;

        if (rel == DockDropRelation::Center) {
            auto copy = node->clone();
            if (index_of(copy->panels, pid) < 0) {
                copy->panels.push_back(std::string(pid));
            }
            copy->current = index_of(copy->panels, pid);
            return copy;
        }

        const DockOrientation orient =
            (rel == DockDropRelation::Left || rel == DockDropRelation::Right)
                ? DockOrientation::Horizontal
                : DockOrientation::Vertical;
        const bool before = (rel == DockDropRelation::Left || rel == DockDropRelation::Top);
        auto added = DockNode::make_group({std::string(pid)}, 0, def_sz, false, def_min);
        auto existing = node->with_placement(std::nullopt, true, node->min_size);
        std::vector<std::shared_ptr<DockNode>> pair;
        if (before) {
            pair = {std::move(added), std::move(existing)};
        } else {
            pair = {std::move(existing), std::move(added)};
        }
        return DockNode::make_split(orient, std::move(pair), node->size, node->fill, node->min_size);
    }

    // Split node: check if one of the direct children is the target group and shares orientation
    const DockOrientation rel_orient =
        (rel == DockDropRelation::Left || rel == DockDropRelation::Right)
            ? DockOrientation::Horizontal
            : DockOrientation::Vertical;
    const bool before = (rel == DockDropRelation::Left || rel == DockDropRelation::Top);

    if (rel != DockDropRelation::Center && node->orientation == rel_orient) {
        for (size_t i = 0; i < node->children.size(); ++i) {
            const auto& ch = node->children[i];
            if (ch && ch->kind == DockNode::Kind::Group && index_of(ch->panels, anchor_id) >= 0) {
                auto copy = std::make_shared<DockNode>(*node);
                auto added = DockNode::make_group({std::string(pid)}, 0, def_sz, false, def_min);
                const size_t pos = before ? i : (i + 1);
                copy->children.insert(copy->children.begin() + static_cast<ptrdiff_t>(pos), std::move(added));
                return copy;
            }
        }
    }

    auto copy = std::make_shared<DockNode>(*node);
    copy->children.clear();
    copy->children.reserve(node->children.size());
    for (const auto& ch : node->children) {
        copy->children.push_back(insert(ch, anchor_id, pid, rel, span));
    }
    return copy;
}

std::shared_ptr<DockNode> DockLayoutModel::surround(const std::shared_ptr<DockNode>& node,
                                                    std::string_view pid,
                                                    DockDropRelation rel,
                                                    float span) const {
    const DockPanelDef* def = definition(pid);
    const float def_sz = (span > 20.0f) ? span : (def ? def->default_size : 240.0f);
    const float def_min = def ? def->min_size : kMinSpan;
    auto added = DockNode::make_group({std::string(pid)}, 0, def_sz, false, def_min);
    if (!node) return added;

    const DockOrientation orient =
        (rel == DockDropRelation::Left || rel == DockDropRelation::Right)
            ? DockOrientation::Horizontal
            : DockOrientation::Vertical;
    const bool before = (rel == DockDropRelation::Left || rel == DockDropRelation::Top);

    // Keep toolstrip pinned on the far left when docking on the outer left edge
    if (orient == DockOrientation::Horizontal && before &&
        node->kind == DockNode::Kind::Split && node->orientation == DockOrientation::Horizontal &&
        !node->children.empty() && node->children[0]->kind == DockNode::Kind::Group &&
        index_of(node->children[0]->panels, panel_id::kToolStrip) >= 0) {
        auto copy = std::make_shared<DockNode>(*node);
        copy->children.insert(copy->children.begin() + 1, std::move(added));
        return copy;
    }

    if (node->kind == DockNode::Kind::Split && node->orientation == orient) {
        auto copy = std::make_shared<DockNode>(*node);
        if (before) copy->children.insert(copy->children.begin(), std::move(added));
        else copy->children.push_back(std::move(added));
        return copy;
    }

    auto existing = node->with_placement(std::nullopt, true, node->min_size);
    std::vector<std::shared_ptr<DockNode>> pair;
    if (before) pair = {std::move(added), std::move(existing)};
    else pair = {std::move(existing), std::move(added)};
    return DockNode::make_split(orient, std::move(pair), std::nullopt, true, 0.0f);
}

bool DockLayoutModel::dock_panel(std::string_view pid,
                                 std::string_view anchor_id,
                                 DockDropRelation relation,
                                 float span) {
    if (relation == DockDropRelation::None) return false;
    const DockPanelDef* def = definition(pid);
    if (!def || !def->dockable) return false;
    if (!anchor_id.empty() && anchor_id == pid) return false;

    // Never allow merging a dockable panel as a tab onto frameless main canvas or toolstrip
    if (relation == DockDropRelation::Center && !anchor_id.empty()) {
        if (const DockPanelDef* adef = definition(anchor_id); !adef || !adef->dockable) {
            return false;
        }
    }

    remove_floating(pid);
    auto stripped = without(root_, pid);
    std::shared_ptr<DockNode> updated;
    if (!anchor_id.empty() && find_group_rec(stripped.get(), anchor_id) != nullptr) {
        updated = insert(stripped, anchor_id, pid, relation, span);
    } else if (relation != DockDropRelation::Center) {
        updated = surround(stripped, pid, relation, span);
    } else {
        auto [nat_anchor, nat_rel] = natural_placement_for(pid);
        updated = !nat_anchor.empty()
            ? insert(stripped, nat_anchor, pid, nat_rel, span)
            : surround(stripped, pid, DockDropRelation::Right, span);
    }
    root_ = normalize(updated);
    ++revision_;
    return true;
}

bool DockLayoutModel::set_group_active_tab(std::string_view anchor_id, int index) {
    if (!find_group_of(anchor_id)) return false;
    root_ = with_current_rec(root_, anchor_id, index);
    ++revision_;
    return true;
}

bool DockLayoutModel::activate_panel(std::string_view pid) {
    const DockNode* g = find_group_of(pid);
    if (!g) return false;
    const int idx = index_of(g->panels, pid);
    if (idx < 0) return false;
    return set_group_active_tab(pid, idx);
}

bool DockLayoutModel::float_panel(std::string_view pid, float x, float y, float width, float height) {
    const DockPanelDef* def = definition(pid);
    if (!def || !def->poppable) return false;

    root_ = normalize(without(root_, pid));
    remove_floating(pid);
    FloatingPanelState fp{};
    fp.id = std::string(pid);
    fp.x = x;
    fp.y = y;
    fp.width = std::max(kMinFloatingWidth, width);
    fp.height = std::max(kMinFloatingHeight, height);
    floating_.push_back(std::move(fp));
    ++revision_;
    return true;
}

bool DockLayoutModel::move_floating(std::string_view pid, float x, float y) {
    for (auto& f : floating_) {
        if (f.id == pid) {
            f.x = x;
            f.y = y;
            return true;
        }
    }
    return false;
}

bool DockLayoutModel::resize_floating(std::string_view pid, float width, float height) {
    for (auto& f : floating_) {
        if (f.id == pid) {
            f.width = std::max(kMinFloatingWidth, width);
            f.height = std::max(kMinFloatingHeight, height);
            return true;
        }
    }
    return false;
}

bool DockLayoutModel::bring_floating_to_front(std::string_view pid) {
    for (size_t i = 0; i < floating_.size(); ++i) {
        if (floating_[i].id == pid) {
            if (i + 1 < floating_.size()) {
                FloatingPanelState tmp = std::move(floating_[i]);
                floating_.erase(floating_.begin() + static_cast<ptrdiff_t>(i));
                floating_.push_back(std::move(tmp));
            }
            return true;
        }
    }
    return false;
}

bool DockLayoutModel::close_panel(std::string_view pid) {
    const DockPanelDef* def = definition(pid);
    if (!def || !def->closable) return false;
    if (!is_visible(pid)) return false;

    remove_floating(pid);
    root_ = normalize(without(root_, pid));
    ++revision_;
    return true;
}

std::pair<std::string, DockDropRelation> DockLayoutModel::natural_placement_for(std::string_view pid) const {
    const std::string main_id = find_main_surface_anchor();
    const std::string first_id = first_dockable_panel();

    if (pid == panel_id::kSubTools) {
        if (is_docked(panel_id::kToolProperty)) return {panel_id::kToolProperty, DockDropRelation::Top};
        if (is_docked(panel_id::kBrushSize))    return {panel_id::kBrushSize, DockDropRelation::Top};
        if (!main_id.empty())                   return {main_id, DockDropRelation::Left};
    } else if (pid == panel_id::kToolProperty) {
        if (is_docked(panel_id::kSubTools))     return {panel_id::kSubTools, DockDropRelation::Bottom};
        if (is_docked(panel_id::kBrushSize))    return {panel_id::kBrushSize, DockDropRelation::Top};
        if (!main_id.empty())                   return {main_id, DockDropRelation::Left};
    } else if (pid == panel_id::kBrushSize) {
        if (is_docked(panel_id::kToolProperty)) return {panel_id::kToolProperty, DockDropRelation::Bottom};
        if (is_docked(panel_id::kSubTools))     return {panel_id::kSubTools, DockDropRelation::Bottom};
        if (!main_id.empty())                   return {main_id, DockDropRelation::Left};
    } else if (pid == panel_id::kNavigator) {
        if (is_docked(panel_id::kColor))        return {panel_id::kColor, DockDropRelation::Top};
        if (is_docked(panel_id::kLayers))       return {panel_id::kLayers, DockDropRelation::Top};
        if (!main_id.empty())                   return {main_id, DockDropRelation::Right};
    } else if (pid == panel_id::kColor) {
        if (is_docked(panel_id::kNavigator))    return {panel_id::kNavigator, DockDropRelation::Bottom};
        if (is_docked(panel_id::kLayers))       return {panel_id::kLayers, DockDropRelation::Top};
        if (!main_id.empty())                   return {main_id, DockDropRelation::Right};
    } else if (pid == panel_id::kLayers) {
        if (is_docked(panel_id::kColor))        return {panel_id::kColor, DockDropRelation::Bottom};
        if (is_docked(panel_id::kNavigator))    return {panel_id::kNavigator, DockDropRelation::Bottom};
        if (!main_id.empty())                   return {main_id, DockDropRelation::Right};
    }
    return {!first_id.empty() ? first_id : main_id, DockDropRelation::Right};
}

std::string DockLayoutModel::find_main_surface_anchor() const {
    for (const DockNode* g : all_groups()) {
        for (const auto& pid : g->panels) {
            if (is_main_surface(pid)) return pid;
        }
    }
    return {};
}

std::string DockLayoutModel::first_dockable_panel() const {
    for (const DockNode* g : all_groups()) {
        for (const auto& pid : g->panels) {
            if (const DockPanelDef* def = definition(pid); def && def->dockable) {
                return pid;
            }
        }
    }
    return {};
}

void DockLayoutModel::remove_floating(std::string_view id) {
    floating_.erase(
        std::remove_if(floating_.begin(), floating_.end(),
                       [id](const FloatingPanelState& f) { return f.id == id; }),
        floating_.end());
}

bool DockLayoutModel::show_panel(std::string_view pid) {
    if (is_docked(pid)) return activate_panel(pid);
    if (is_floating(pid)) return bring_floating_to_front(pid);
    const DockPanelDef* def = definition(pid);
    if (!def || !def->dockable) return false;

    auto [anchor, rel] = natural_placement_for(pid);
    return dock_panel(pid, anchor, rel, def->default_size);
}

bool DockLayoutModel::toggle_panel(std::string_view pid) {
    return is_visible(pid) ? close_panel(pid) : show_panel(pid);
}

bool DockLayoutModel::set_node_size(const std::vector<int>& path, float new_size) {
    if (!root_) return false;
    root_ = replace_size_at(root_, path, 0, new_size);
    ++revision_;
    return true;
}

nlohmann::json DockLayoutModel::to_json() const {
    nlohmann::json j = nlohmann::json::object();
    j["version"] = 1;
    j["root"] = node_to_json(root_.get());
    nlohmann::json fl = nlohmann::json::array();
    for (const auto& f : floating_) {
        fl.push_back({
            {"id", f.id},
            {"x", f.x},
            {"y", f.y},
            {"width", f.width},
            {"height", f.height}
        });
    }
    j["floating"] = std::move(fl);
    return j;
}

bool DockLayoutModel::from_json(const nlohmann::json& j) {
    if (!j.is_object() || !j.contains("root")) return false;
    auto parsed = node_from_json(j["root"], *this);
    if (!parsed || !holds_main_surface(parsed.get())) return false;

    std::vector<FloatingPanelState> parsed_fl;
    if (j.contains("floating") && j["floating"].is_array()) {
        for (const auto& item : j["floating"]) {
            if (!item.is_object() || !item.contains("id") || !item["id"].is_string()) continue;
            const std::string pid = item["id"].get<std::string>();
            const DockPanelDef* def = definition(pid);
            if (!def || !def->poppable) continue;
            if (find_group_rec(parsed.get(), pid) != nullptr) continue;
            FloatingPanelState fp{};
            fp.id = pid;
            fp.x = item.value("x", 120.0f);
            fp.y = item.value("y", 80.0f);
            fp.width = std::max(kMinFloatingWidth, item.value("width", 260.0f));
            fp.height = std::max(kMinFloatingHeight, item.value("height", 340.0f));
            parsed_fl.push_back(std::move(fp));
        }
    }

    // Ensure toolstrip is always present
    if (find_group_rec(parsed.get(), panel_id::kToolStrip) == nullptr) {
        auto ts = DockNode::make_group({panel_id::kToolStrip}, 0, 38.0f, false, 38.0f);
        parsed = DockNode::make_split(DockOrientation::Horizontal, {std::move(ts), std::move(parsed)},
                                      std::nullopt, true, 0.0f);
    }

    root_ = normalize(parsed);
    floating_ = std::move(parsed_fl);
    ++revision_;
    return true;
}

} // namespace prisma::desktop::dock
