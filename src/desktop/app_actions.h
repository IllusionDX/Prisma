#pragma once

#include <cctype>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "prismaui/prismaui.h"

namespace prisma::desktop {

struct StudioActionSpec {
    const char* id;
    const char* category;
    const char* display_name;
    const char* default_chord; // PrismaUI KeyChord spec (e.g. "secondary-shift-s", "w", "[")
};

// Complete canonical studio command table (64 actions covering all 56+ shortcuts & menu operations).
inline const std::vector<StudioActionSpec>& studio_action_specs() {
    static const std::vector<StudioActionSpec> kSpecs = {
        // File & Tabs
        {"file::new_dialog",           "File",   "New Document...",                 "secondary-n"},
        {"file::open",                 "File",   "Open...",                         "secondary-o"},
        {"file::save",                 "File",   "Save",                            "secondary-s"},
        {"file::save_as",              "File",   "Save As...",                      "secondary-shift-s"},
        {"file::export_options",       "File",   "Export...",                       "secondary-shift-e"},
        {"brush::import",              "File",   "Import Brush (.sut / .abr)...",   ""},
        {"file::close_tab",            "File",   "Close Tab",                       "secondary-w"},
        {"app::quit",                  "File",   "Quit",                            "secondary-q"},
        {"window::next_tab",           "Window", "Next Document Tab",               "secondary-tab"},
        {"window::prev_tab",           "Window", "Previous Document Tab",           "secondary-shift-tab"},

        // Edit & Canvas Geometry
        {"edit::undo",                 "Edit",   "Undo",                            "secondary-z"},
        {"edit::redo",                 "Edit",   "Redo",                            "secondary-y"},
        {"edit::redo_alt",             "Edit",   "Redo (Alternate)",                "secondary-shift-z"},
        {"edit::cut",                  "Edit",   "Cut Selection",                   "secondary-x"},
        {"edit::copy",                 "Edit",   "Copy Selection",                  "secondary-c"},
        {"edit::paste",                "Edit",   "Paste to New Layer",              "secondary-v"},
        {"edit::clear_layer",          "Edit",   "Clear Layer",                     "delete"},
        {"select::fill",               "Edit",   "Fill Selection",                  "alt-backspace"},
        {"edit::transform",            "Edit",   "Free Transform",                  "secondary-t"},
        {"edit::canvas_size",          "Edit",   "Canvas Size...",                  ""},
        {"edit::image_resolution",     "Edit",   "Image Resolution...",             ""},
        {"select::crop",               "Edit",   "Crop to Selection",               ""},
        {"edit::rot_90_cw",            "Edit",   "Rotate Canvas 90 CW",             ""},
        {"edit::rot_180",              "Edit",   "Rotate Canvas 180",               ""},
        {"edit::rot_90_ccw",           "Edit",   "Rotate Canvas 90 CCW",            ""},
        {"edit::flip_canvas_h",        "Edit",   "Flip Canvas Horizontal",          ""},
        {"edit::flip_canvas_v",        "Edit",   "Flip Canvas Vertical",            ""},
        {"app::preferences",           "Edit",   "Preferences...",                  "secondary-,"},

        // Selection
        {"select::all",                "Select", "Select All",                      "secondary-a"},
        {"select::deselect",           "Select", "Deselect",                        "secondary-d"},
        {"select::invert",             "Select", "Invert Selection",                "secondary-shift-i"},
        {"select::expand",             "Select", "Expand Selection (+2 px)",        ""},
        {"select::contract",           "Select", "Contract Selection (-2 px)",      ""},
        {"select::feather",            "Select", "Feather Selection (4 px)",        ""},

        // Layer & Adjustment
        {"layer::add",                 "Layer",  "New Raster Layer",                ""},
        {"layer::add_folder",          "Layer",  "New Folder",                      ""},
        {"layer::add_correction",      "Layer",  "New Hue/Saturation Layer...",     "secondary-u"},
        {"layer::add_correction_bc",   "Layer",  "New Brightness/Contrast Layer...", ""},
        {"layer::add_correction_lvl",  "Layer",  "New Level Correction Layer...",   ""},
        {"layer::add_correction_inv",  "Layer",  "New Invert Layer",                ""},
        {"layer::duplicate",           "Layer",  "Duplicate Layer",                 "secondary-j"},
        {"layer::merge_down",          "Layer",  "Merge Down",                      "secondary-e"},
        {"layer::merge_visible",       "Layer",  "Merge Visible",                   ""},
        {"layer::flatten",             "Layer",  "Flatten Image",                   ""},
        {"layer::toggle_clip",         "Layer",  "Clip to Layer Below",             ""},
        {"layer::toggle_reference",    "Layer",  "Toggle Reference Layer",          ""},
        {"layer::toggle_lock",         "Layer",  "Lock / Unlock Layer",             ""},
        {"layer::toggle_alpha_lock",   "Layer",  "Lock Transparent Pixels",         ""},
        {"layer::create_mask",         "Layer",  "Create Layer Mask",               ""},
        {"layer::apply_mask",          "Layer",  "Apply Layer Mask",                ""},
        {"layer::invert_mask",         "Layer",  "Invert Layer Mask",               ""},
        {"layer::toggle_mask_enabled", "Layer",  "Enable / Disable Layer Mask",     ""},
        {"layer::delete_mask",         "Layer",  "Delete Layer Mask",               ""},
        {"layer::delete",              "Layer",  "Delete Layer",                    ""},

        // Filter
        {"filter::gaussian_blur",      "Filter", "Gaussian Blur...",                ""},

        // View
        {"view::zoom_in",              "View",   "Zoom In",                         "secondary-="},
        {"view::zoom_out",             "View",   "Zoom Out",                        "secondary--"},
        {"view::fit",                  "View",   "Fit to Window",                   "secondary-0"},
        {"view::actual_size",          "View",   "Actual Size (100%)",              "secondary-1"},
        {"view::actual_size_alt",      "View",   "Actual Size (Alt)",               "secondary-alt-0"},
        {"view::zoom_200",             "View",   "Zoom 200%",                       ""},
        {"view::reset_display",        "View",   "Reset Display",                   "secondary-shift-0"},
        {"view::rotate_left",          "View",   "Rotate View Left (-15 deg)",      "-"},
        {"view::rotate_right",         "View",   "Rotate View Right (+15 deg)",     "="},
        {"view::rotate_90",            "View",   "Rotate View 90 deg",              ""},
        {"view::rotate_180",           "View",   "Rotate View 180 deg",             ""},
        {"view::reset_rotation",       "View",   "Reset View Rotation",             ""},
        {"view::flip_h",               "View",   "Flip View Horizontal",            "shift-h"},
        {"view::flip_v",               "View",   "Flip View Vertical",              "shift-v"},
        {"view::toggle_theme",         "View",   "Toggle Dark / Light Theme",       "secondary-shift-t"},

        // Interactive sessions
        {"session::commit",            "Edit",   "Apply Active Session",            "enter"},
        {"session::cancel",            "Edit",   "Cancel Active Session",           "escape"},

        // Tools, Colors & Brush Sizing
        {"tool::brush",                "Tools",  "Brush Tool",                      "b"},
        {"tool::eraser",               "Tools",  "Eraser Tool",                     "e"},
        {"tool::fill",                 "Tools",  "Fill Bucket",                     "g"},
        {"tool::gradient",             "Tools",  "Gradient Tool",                   "shift-g"},
        {"tool::magic_fill",           "Tools",  "Magic Fill Brush",                "w"},
        {"tool::liquify",              "Tools",  "Liquify Tool",                    "j"},
        {"tool::select_rect",          "Tools",  "Rectangle Select",                "m"},
        {"tool::select_lasso",         "Tools",  "Lasso Select",                    "l"},
        {"tool::magic_wand",           "Tools",  "Magic Wand",                      "shift-w"},
        {"tool::eyedropper",           "Tools",  "Eyedropper",                      "i"},
        {"tool::hand",                 "Tools",  "Hand / Pan Tool",                 "h"},
        {"color::swap",                "Color",  "Swap Foreground / Background",    "x"},
        {"color::reset",               "Color",  "Reset Default Colors",            "d"},
        {"color::toggle_transparent",  "Color",  "Toggle Transparent Color",        "c"},
        {"brush::size_down",           "Brush",  "Decrease Tool Size",              "["},
        {"brush::size_up",             "Brush",  "Increase Tool Size",              "]"}
    };
    return kSpecs;
}

inline std::string resolve_action_chord(std::string_view action_id,
                                        const std::unordered_map<std::string, std::string>& overrides) {
    auto it = overrides.find(std::string(action_id));
    if (it != overrides.end()) return it->second;
    for (const auto& s : studio_action_specs()) {
        if (action_id == s.id) return s.default_chord;
    }
    return {};
}

// Formats a PrismaUI KeyChord spec (e.g. "secondary-shift-s", "alt-backspace") for menus & tooltips.
inline std::string format_chord_label(std::string_view spec) {
    if (spec.empty()) return {};
    if (spec == "-") return "-";

    std::string out;
    auto append = [&](std::string_view part) {
        if (!out.empty()) out.push_back('+');
        out.append(part);
    };

    size_t pos = 0;
    while (pos < spec.size()) {
        std::string_view tok;
        if (spec[pos] == '-' && pos + 1 == spec.size()) {
            tok = spec.substr(pos, 1);
            pos = spec.size();
        } else {
            size_t dash = spec.find('-', pos);
            if (dash == std::string_view::npos) {
                tok = spec.substr(pos);
                pos = spec.size();
            } else {
                tok = spec.substr(pos, dash - pos);
                pos = dash + 1;
            }
        }
        if (tok.empty()) continue;

        std::string low;
        low.reserve(tok.size());
        for (char c : tok) low.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));

        if (low == "secondary" || low == "ctrl" || low == "control") {
#ifdef __APPLE__
            append("Cmd");
#else
            append("Ctrl");
#endif
        } else if (low == "shift") {
            append("Shift");
        } else if (low == "alt" || low == "option") {
            append("Alt");
        } else if (low == "backspace") {
            append("Bksp");
        } else if (low == "delete" || low == "del") {
            append("Del");
        } else if (low == "escape" || low == "esc") {
            append("Esc");
        } else if (low == "enter" || low == "return") {
            append("Enter");
        } else if (low == "tab") {
            append("Tab");
        } else if (low == "space") {
            append("Space");
        } else if (low.size() == 1) {
            char up = static_cast<char>(std::toupper(static_cast<unsigned char>(low[0])));
            append(std::string_view(&up, 1));
        } else {
            low[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(low[0])));
            append(low);
        }
    }
    return out;
}

inline std::string format_shortcut_display(std::string_view spec) {
    return format_chord_label(spec);
}

inline std::string key_event_to_chord_spec(const prismaui::KeyEvent& ev) {
    const uint32_t kc = ev.key_code;
    // Ignore bare modifier key-downs
    if (kc == 0 || kc == 0x10u || kc == 0x11u || kc == 0x12u || kc == 0x5Bu || kc == 0x5Cu ||
        kc == 0xFFE1u || kc == 0xFFE2u || kc == 0xFFE3u || kc == 0xFFE4u || kc == 0xFFE9u || kc == 0xFFEAu) {
        return {};
    }
    std::string key_tok;
    if (kc >= 'A' && kc <= 'Z') {
        key_tok.push_back(static_cast<char>(kc - 'A' + 'a'));
    } else if (kc >= 'a' && kc <= 'z') {
        key_tok.push_back(static_cast<char>(kc));
    } else if (kc >= '0' && kc <= '9') {
        key_tok.push_back(static_cast<char>(kc));
    } else if (kc == '[' || kc == ']' || kc == '-' || kc == '=' || kc == ',' || kc == '.' || kc == '/' || kc == ';') {
        key_tok.push_back(static_cast<char>(kc));
    } else if (kc >= 0x70u && kc <= 0x7Bu) {
        key_tok = "f" + std::to_string(kc - 0x70u + 1u);
    } else {
        return {};
    }
    std::string out;
    if (ev.mods.ctrl || ev.mods.super) out += "secondary-";
    if (ev.mods.alt) out += "alt-";
    if (ev.mods.shift) out += "shift-";
    out += key_tok;
    return out;
}

inline std::string action_shortcut_label(std::string_view action_id,
                                         const std::unordered_map<std::string, std::string>& overrides) {
    return format_chord_label(resolve_action_chord(action_id, overrides));
}

// Applies all studio default + user-overridden key bindings onto `win`, isolating single-key
// tool/view chords behind `!TextInput` so typing into text boxes never triggers canvas tools.
inline void apply_studio_key_bindings(prismaui::Window& win,
                                      const std::unordered_map<std::string, std::string>& overrides) {
    for (const auto& spec : studio_action_specs()) {
        // Unbind previous default if overridden or cleared
        if (spec.default_chord[0] != '\0') {
            win.unbind_key(spec.default_chord);
            win.unbind_key(spec.default_chord, "!TextInput");
        }
    }
    for (const auto& [act, ch] : overrides) {
        if (!ch.empty()) {
            win.unbind_key(ch);
            win.unbind_key(ch, "!TextInput");
        }
    }
    for (const auto& spec : studio_action_specs()) {
        std::string chord = resolve_action_chord(spec.id, overrides);
        if (chord.empty()) continue;
        const bool has_primary_mod =
            chord.find("secondary-") != std::string::npos ||
            chord.find("ctrl-") != std::string::npos ||
            chord.find("alt-") != std::string::npos;
        const std::string_view ctx = has_primary_mod ? std::string_view{} : std::string_view{"!TextInput"};
        win.bind_key(prismaui::KeyBinding(chord, spec.id, ctx));
    }
}

} // namespace prisma::desktop
