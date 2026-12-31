#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "paint/blend.h"
#include "paint/curve.h"
#include "prismaui/prismaui.h"

namespace prisma::desktop::widgets {

// Minimalist, low-glare neutral carbon-gray studio palette with obsidian-purple highlights.
struct StudioPalette {
    prismaui::Color bg_canvas;       // Neutral carbon surround behind the document page
    prismaui::Color bg_chrome;       // Titlebar, toolstrip, statusbar, dock chrome
    prismaui::Color bg_panel;        // Flush panel interior
    prismaui::Color bg_recessed;     // Deep wells (scrub track, navigator well, tab strip, dropdowns)
    prismaui::Color bg_control;      // Subtle flat control fill
    prismaui::Color bg_hover;        // Quiet carbon hover fill
    prismaui::Color bg_selected;     // Deep obsidian-purple selected row / toggle fill
    prismaui::Color border_hairline; // 1px flat neutral carbon divider
    prismaui::Color border_control;  // 1px subtle control outline
    prismaui::Color accent;          // Refined obsidian-purple accent
    prismaui::Color accent_fill;     // Soft obsidian-purple bar/track fill
    prismaui::Color accent_muted;    // Subtle obsidian-purple selected outline
    prismaui::Color text;            // Low-glare neutral off-white primary text
    prismaui::Color text_muted;      // Secondary labels & icons
    prismaui::Color text_dim;        // Dimmed metadata / disabled
    prismaui::Color checker_a;       // Neutral carbon checkerboard A
    prismaui::Color checker_b;       // Neutral carbon checkerboard B
    prismaui::Color danger_hover;    // Window close button hover
    bool is_dark = true;

    static StudioPalette obsidian() noexcept {
        using prismaui::rgb;
        return {
            rgb(0x18181B), // bg_canvas (pure neutral carbon)
            rgb(0x111113), // bg_chrome
            rgb(0x151518), // bg_panel
            rgb(0x0D0D10), // bg_recessed
            rgb(0x1C1C20), // bg_control
            rgb(0x24242A), // bg_hover
            rgb(0x251E36), // bg_selected (obsidian purple)
            rgb(0x242429), // border_hairline
            rgb(0x303038), // border_control
            rgb(0x9A7CE8), // accent (obsidian purple highlight)
            rgb(0x3B2B63), // accent_fill
            rgb(0x634BA3), // accent_muted
            rgb(0xE2E2E8), // text
            rgb(0x8E8E99), // text_muted
            rgb(0x5E5E68), // text_dim
            rgb(0x1E1E23), // checker_a
            rgb(0x141418), // checker_b
            rgb(0x9E2A2B), // danger_hover
            true
        };
    }

    static StudioPalette light() noexcept {
        using prismaui::rgb;
        return {
            rgb(0xD8D8DC), // bg_canvas
            rgb(0xE8E8EC), // bg_chrome
            rgb(0xF1F1F4), // bg_panel
            rgb(0xE1E1E6), // bg_recessed
            rgb(0xE5E5EA), // bg_control
            rgb(0xDADAE0), // bg_hover
            rgb(0xE6DFFA), // bg_selected (soft obsidian lavender)
            rgb(0xCECED4), // border_hairline
            rgb(0xBEBEC6), // border_control
            rgb(0x6D4BC4), // accent (obsidian purple)
            rgb(0xD4C5F5), // accent_fill
            rgb(0x8C6FD6), // accent_muted
            rgb(0x1D1D21), // text
            rgb(0x5A5A63), // text_muted
            rgb(0x888892), // text_dim
            rgb(0xD6D6DC), // checker_a
            rgb(0xEAEAEF), // checker_b
            rgb(0xC42B1C), // danger_hover
            false
        };
    }
};

// Persistent GPU-backed cache for the supersampled HSV hue ring texture.
struct ColorWheelCache {
    prismaui::TextureHandle ring_tex{};
    int cached_px = 0;
    uint32_t cached_epoch = 0;
    enum class DragTarget : uint8_t { None = 0, Ring, Square };
    DragTarget drag_target = DragTarget::None;

    void destroy(prismaui::GpuContext& gpu) {
        if (ring_tex.valid()) gpu.destroy_texture(ring_tex);
        cached_px = 0;
        cached_epoch = 0;
    }
};

// Persistent drag state for a ScrubBar instance (stored in Window::use_state).
struct ScrubBarState {
    bool dragging = false;
    bool hovered = false;
    float drag_start_x = 0.0f;
    float drag_start_val = 0.0f;
};

struct ScrubBarProps {
    std::string id;
    std::string label;
    std::string suffix;
    float value = 0.0f;
    float min_value = 0.0f;
    float max_value = 100.0f;
    float step = 1.0f;
    int decimals = 0;
    float height = 18.0f;
    bool show_checkerboard = false;
    std::function<void(float)> on_change{};
    std::function<void()> on_edit_end{};
};

// Compact flat scrubbable value bar (horizontal drag, Shift 0.1x precision, wheel stepping).
prismaui::ElementPtr scrub_bar(const ScrubBarProps& props, const StudioPalette& pal);

// Compact single-line editable text box backed by TextBufferInputHandler + KeyContext("TextInput").
struct TextInputProps {
    std::string id;
    std::string value;
    std::string placeholder;
    float height = 23.0f;
    float font_size = 11.5f;
    bool auto_focus_once = false;
    bool select_all_on_focus = false;
    std::function<void(const std::string&)> on_change{};
    std::function<void(const std::string&)> on_commit{};
    std::function<void()> on_cancel{};
};

prismaui::ElementPtr text_input_box(const TextInputProps& props, const StudioPalette& pal, prismaui::Window& win);

// Supersampled HSV Color Wheel (sleek Hue ring + Saturation/Value square with dual-contrast markers).
prismaui::ElementPtr color_wheel(
    std::string id,
    float hue_deg,
    float sat,
    float val,
    float height_px,
    ColorWheelCache& cache,
    const StudioPalette& pal,
    std::function<void(float new_h_deg, float new_s, float new_v)> on_change);

// Compact 5x3 proportional brush diameter preset dot grid (1..400 px, log-scaled circles).
prismaui::ElementPtr brush_size_grid(
    std::string id,
    float selected_size_px,
    const StudioPalette& pal,
    std::function<void(float)> on_select);

// Compact 4-step Antialias segmented selector (0=None, 1=Weak, 2=Medium, 3=Strong).
prismaui::ElementPtr antialias_strip(
    std::string id,
    int level,
    const StudioPalette& pal,
    std::function<void(int)> on_change);

struct StrokePreviewProps {
    float size_px = 14.0f;
    float hardness = 0.9f;
    float opacity = 1.0f;
    bool pressure_taper = true;
    float min_size_frac = 0.10f;
    bool show_frame = true;
    float height = 28.0f;
};

// Fast procedural S-curve fallback preview.
prismaui::ElementPtr stroke_preview(const StrokePreviewProps& props, const StudioPalette& pal);

// Authentic offscreen C++ engine-rendered S-curve stroke banner over a split light/dark backdrop.
prismaui::ElementPtr engine_stroke_banner(prismaui::TextureHandle tex,
                                          std::string subtool_label,
                                          float height_px,
                                          const StudioPalette& pal);

// Authentic offscreen C++ engine-rendered single-dab tip box (120x96).
prismaui::ElementPtr engine_tip_dab_box(prismaui::TextureHandle tex,
                                        float width_px,
                                        float height_px,
                                        const StudioPalette& pal);

struct NavigatorProps {
    std::string id;
    prismaui::TextureHandle doc_tex{};
    int doc_width = 0;
    int doc_height = 0;
    prismaui::Vec2 pan{};
    float zoom = 1.0f;
    float rotation_deg = 0.0f;
    bool flipped_h = false;
    bool flipped_v = false;
    prismaui::Size viewport_size{};
    std::function<void(prismaui::Vec2 new_pan)> on_pan{};
    std::function<void(prismaui::Vec2 doc_center)> on_center_doc{};
};

// Zero-copy miniature canvas preview with live viewport box and click/drag pan navigation.
prismaui::ElementPtr navigator_preview(const NavigatorProps& props, const StudioPalette& pal);

// Compact layer or mask preview thumbnail with subtle dark transparency checkerboard.
prismaui::ElementPtr layer_thumbnail(
    prismaui::TextureHandle tex,
    float width_px,
    float height_px,
    bool active_border,
    bool show_disabled_x,
    const StudioPalette& pal);

// Multi-stop gradient editor bar (checkerboard ramp + draggable/addable/removable stop handles).
struct GradientStopUi {
    float position = 0.0f; // 0..1
    prismaui::Color color{0.0f, 0.0f, 0.0f, 1.0f};
};

struct GradientBarProps {
    std::string id;
    std::vector<GradientStopUi>* stops = nullptr;
    int selected_index = 0;
    float height = 38.0f;
    std::function<void(int new_selected)> on_select{};
    std::function<void()> on_change{};
};

prismaui::ElementPtr gradient_bar(const GradientBarProps& props, const StudioPalette& pal);

// Interactive monotone-cubic pressure curve widget backed directly by prisma::Curve.
struct PressureCurveProps {
    std::string id;
    prisma::Curve* curve = nullptr;
    float height = 112.0f;
    std::function<void()> on_change{};
};

prismaui::ElementPtr pressure_curve(const PressureCurveProps& props, const StudioPalette& pal);

// Human-readable studio label for prisma::BlendMode.
const char* blend_mode_label(prisma::BlendMode mode);

struct BlendModeEntry {
    prisma::BlendMode mode;
    const char* label;
    bool separator_before = false;
};

const std::vector<BlendModeEntry>& studio_blend_modes();

} // namespace prisma::desktop::widgets
