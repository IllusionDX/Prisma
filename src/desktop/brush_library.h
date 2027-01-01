#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

#include "paint/blend.h"
#include "paint/curve.h"
#include "paint/painter.h"
#include "paint/texturemask.h"
#include "paint/tipmask.h"
#include "prismaui/prismaui.h"

namespace prisma::desktop {

// Per-SubTool eye-toggle pin flags controlling which controls appear on the Tool Property dock.
struct SubToolVisibility {
    bool size = true;
    bool opacity = true;
    bool antialias = true;
    bool hardness = false;
    bool flow = false;
    bool spacing = false;
    bool stabilizer = true;
    bool adjust_by_speed = true;
    bool taper = false;
    bool pressure_size = false;
    bool min_size = false;
    bool pressure_opacity = false;
    bool blend_tips_darken = false;
    bool angle = false;
    bool scatter = false;

    static SubToolVisibility pen_default() noexcept {
        SubToolVisibility v{};
        v.size = true; v.opacity = true; v.antialias = true;
        v.stabilizer = true; v.adjust_by_speed = true;
        return v;
    }

    static SubToolVisibility tapered_pen_default() noexcept {
        SubToolVisibility v = pen_default();
        v.taper = true;
        return v;
    }

    static SubToolVisibility pencil_default() noexcept {
        SubToolVisibility v{};
        v.size = true; v.opacity = true; v.hardness = true; v.antialias = true;
        v.stabilizer = true; v.adjust_by_speed = true; v.taper = true;
        return v;
    }

    static SubToolVisibility brush_default() noexcept {
        SubToolVisibility v{};
        v.size = true; v.opacity = true; v.hardness = true; v.flow = true;
        v.antialias = true; v.stabilizer = true; v.adjust_by_speed = true;
        return v;
    }

    static SubToolVisibility eraser_default() noexcept {
        SubToolVisibility v{};
        v.size = true; v.opacity = true; v.hardness = true; v.antialias = true;
        v.stabilizer = true; v.adjust_by_speed = true;
        return v;
    }

    bool operator==(const SubToolVisibility&) const noexcept = default;
};

struct BuiltInBrushTipEntry {
    std::string id;
    std::string display_name;
    prisma::TipMask mask;
    int preview_w = 48;
    int preview_h = 48;
    std::vector<uint8_t> preview_rgba8;
};

struct BuiltInBrushTextureEntry {
    std::string id;
    std::string display_name;
    prisma::TextureMask mask;
    int preview_w = 48;
    int preview_h = 48;
    std::vector<uint8_t> preview_rgba8;
};

const std::vector<BuiltInBrushTipEntry>& builtin_brush_tips();
const BuiltInBrushTipEntry* find_builtin_brush_tip(const std::string& id);

const std::vector<BuiltInBrushTextureEntry>& builtin_brush_textures();
const BuiltInBrushTextureEntry* find_builtin_brush_texture(const std::string& id);

struct BrushPreset {
    // Identity, engine metadata & folder organization
    std::string id;
    std::string name;
    std::string folder_id = "brush";
    std::string shortcut_key;
    bool favorite = false;
    bool is_builtin = false;
    bool is_transient = false; // Session-borrowed brush; kept in memory and not saved to prisma.db
    bool is_fill_preset = false;
    int fill_tolerance = 32;
    std::string engine_id = "prisma.classic";
    int engine_version = 1;
    // Serialized JSON carrying unknown envelope/common/params/extensions keys (or full params
    // for an unrecognized engine_id) so load/save round-trips never strip newer fields.
    std::string preserved_extra_json;

    // 1. Brush Size & Dynamics
    float size_px = 18.0f;
    bool at_least_one_pixel = false;
    bool pressure_size = true;
    float pressure_size_min = 0.0f;
    prisma::Curve pressure_size_curve{};
    bool speed_size = false;
    float speed_size_min = 0.35f;
    bool tilt_size = false;
    float size_jitter = 0.0f;

    // 2. Ink & Color Mixing
    float opacity = 1.0f;
    bool pressure_opacity = false;
    float pressure_opacity_min = 0.10f;
    prisma::Curve pressure_opacity_curve{};
    bool speed_opacity = false;
    float speed_opacity_min = 0.40f;
    float opacity_jitter = 0.0f;
    prisma::Curve pressure_stroke_opacity_curve;
    prisma::Curve pressure_interval_curve;
    prisma::Curve pressure_thickness_curve;
    float flow = 1.0f;
    prisma::BlendMode blend_mode = prisma::BlendMode::Normal;
    bool wash_mode = false;
    bool color_mixing = false;
    int color_mixing_mode = 0; // 0=Blend, 1=Running, 2=Smear
    float amount_of_paint = 0.75f;
    float density_of_paint = 0.50f;
    float color_stretch = 0.35f;
    bool perceptual_mixing = true;
    int lms_linearity = 0;       // 0..4 strength of the mixing space's transfer curve
    float blur = 0.0f;           // radius of the pickup blur when linked to the value
    bool blur_link_size = false;
    // The mixture answers to the pen too: a light touch can carry less paint or a thinner
    // mixture. Empty is no shaping, which is what a preset written before this reads as.
    prisma::Curve pressure_mix_color_curve{};
    prisma::Curve pressure_mix_alpha_curve{};
    prisma::Curve pressure_mix_blur_curve{};
    // The texture's depth through the pen: a light touch can show more of the pattern.
    prisma::Curve pressure_texture_curve{};

    // 3. Color Jitter (per-dab & per-stroke)
    bool color_jitter_per_dab = false;
    float jitter_hue = 0.0f;
    float jitter_sat = 0.0f;
    float jitter_lum = 0.0f;
    float jitter_sub = 0.0f;
    bool color_jitter_per_stroke = false;
    float stroke_jitter_hue = 0.0f;
    float stroke_jitter_sat = 0.0f;
    float stroke_jitter_lum = 0.0f;
    float stroke_jitter_sub = 0.0f;

    // 4. Anti-aliasing
    int antialias = 2;

    // 5. Brush Tip & Angle Dynamics
    std::string tip_id = "circle";
    float hardness = 0.85f;
    float thickness = 1.0f;
    int thickness_direction = 0; // 0=Horizontal, 1=Vertical
    float angle = 0.0f;          // 0..1 turns
    bool angle_follow_direction = false;
    bool angle_tilt = false;
    float angle_jitter = 0.0f;
    // The span of the random per-dab turn, in turns of a circle, centred on zero: the tip
    // spins within plus or minus half of it from dab to dab.
    float rotation_random = 0.0f;
    // The brush tips layer by darken (the strongest coverage wins) instead of building up.
    bool blend_pattern_by_darken = false;
    int flip_horizontal = 0;     // 0=Off, 1=Random, 2=Alternate, 3=Always
    int flip_vertical = 0;       // 0=Off, 1=Random, 2=Alternate, 3=Always
    int pattern_order = 0;       // 0=Repeat, 1=Reverse, 2=NoRepeat, 3=Random, 4=Once
    bool ribbon = false;
    prisma::TipMask tip{};
    std::vector<prisma::TipMask> extra_tips{};

    // 6. Spraying & Scatter
    bool spraying_enabled = false;
    float particle_size = 8.0f;
    bool particle_size_link_brush = false;
    int particle_density = 3;
    float spray_deviation = 0.5f;
    bool particle_direction_random = true;
    float scatter = 0.0f;
    bool pressure_scatter = false;
    float scatter_jitter = 0.0f;

    // 7. Stroke
    float spacing = 0.10f;
    bool adjust_density_by_gap = false;
    int spline_kind = 1; // 0=Uniform, 1=Centripetal

    // 8. Texture
    std::string texture_id = "none";
    float texture_scale = 1.0f;
    float texture_angle = 0.0f;
    float texture_depth = 0.0f;
    bool texture_invert = false;
    float texture_brightness = 0.0f;
    float texture_contrast = 0.0f;
    bool texture_emphasize_density = false;
    int texture_mode = 1; // 0=Normal, 1=Multiply, 2=Subtract, 3=Compare, 4=Outline, 5=Overlay,
                          // 6=ColorDodge, 7=ColorBurn, 8=HardMix, 9=Height
    bool texture_apply_per_plot = false;
    prisma::TextureMask texture{};

    // 9. Dual Brush (2 - Brush Shape)
    bool dual_brush_enabled = false;
    int dual_brush_mode = 0; // 0=Multiply, 1=Darken, 2=Subtract, 3=Height, 4=Overlay
    std::string dual_tip_id = "circle";
    float dual_brush_size = 24.0f;
    bool dual_link_main_size = true;
    float dual_hardness = 0.8f;
    float dual_thickness = 1.0f;
    float dual_angle = 0.0f;
    float dual_spacing = 0.25f;
    float dual_scatter = 0.0f;
    prisma::TipMask dual_tip{};

    // 10. Watercolor Edge
    bool watercolor_edge = false;
    float watercolor_range = 3.0f;
    float watercolor_opacity = 0.55f;
    float watercolor_darkness = 0.45f;

    // 11. Erase
    bool is_eraser = false;
    bool erase_all_layers = false;

    // 12. Correction
    int stabilizer = 2;
    bool adjust_by_speed = true;
    int taper = 0; // 0, 2, 4, 6, 8
    bool sharp_angles = false;
    bool post_correction = false;
    int post_correction_strength = 2;

    // 13. Starting & Ending
    int start_end_target = 0; // bitmask: 1=Size, 2=Flow, 3=Both
    int start_end_type = 0;   // 0=Length (px), 1=Ratio (0..1), 2=Fade
    bool start_enabled = false;
    float start_length = 40.0f;
    float start_ratio = 0.0f;
    bool end_enabled = false;
    float end_length = 40.0f;
    float end_ratio = 0.0f;
    bool start_end_by_speed = false;
    float start_end_size_min = 0.0f;
    float start_end_flow_min = 0.0f;

    // 14. Anti-overflow
    bool anti_overflow = false;
    int anti_overflow_tolerance = 32;

    // Tool Property visibility eye pins
    SubToolVisibility visibility = SubToolVisibility::brush_default();

    uint64_t preview_hash() const noexcept;
};

struct BrushFolder {
    std::string id;
    std::string name;
    bool expanded = true;
    std::string shortcut_key;
    std::string last_brush_id;
};

struct BrushLibrary {
    std::vector<BrushFolder> folders;
    std::vector<BrushPreset> presets;
    std::string active_preset_id = "pen.gpen";
    uint32_t next_custom_seq = 1;

    int find_preset_index(const std::string& id) const;
    int find_folder_index(const std::string& id) const;
    std::string make_unique_preset_id(const std::string& prefix);
    std::string make_unique_folder_id(const std::string& prefix);
};

// Initializes `lib` with the complete bundled studio folders and 15 factory presets.
void build_default_brush_library(BrushLibrary& out);
const std::vector<BrushPreset>& factory_brush_presets();

// Finds the pristine factory baseline for a built-in preset ID (nullptr if custom).
const BrushPreset* find_factory_brush_preset(const std::string& id);

// Resets a built-in preset in-place to its factory parameters while keeping folder/shortcut/favorite.
bool reset_preset_to_factory(BrushPreset& bp);

// Resolves `tip`, `dual_tip`, and `texture` masks when `tip_id`/`texture_id` reference built-in materials.
void resolve_preset_materials(BrushPreset& bp);

// Applies every BrushPreset parameter, material mask, and dynamic curve to `painter`.
void apply_preset_to_painter(const BrushPreset& bp, uint32_t sub_color_rgba, prisma::Painter& painter);

// Persistence to/from SQLite prisma.db (default) or legacy .json paths.
std::filesystem::path default_brush_library_path();
bool save_brush_library(const BrushLibrary& lib, const std::filesystem::path& path = default_brush_library_path());
bool load_brush_library(BrushLibrary& out, const std::filesystem::path& path = default_brush_library_path());

// Decodes a custom tip or texture mask from an external PNG file on disk.
bool load_tip_mask_from_png_file(const std::string& png_path, prisma::TipMask& out_tip);
bool load_texture_mask_from_png_file(const std::string& png_path, prisma::TextureMask& out_tex);

// Authentic offscreen C++ paint engine stroke & single-dab preview rasterizers (straight RGBA8).
void render_engine_stroke_preview_rgba8(const BrushPreset& bp, uint32_t ink_rgba, uint32_t sub_rgba,
                                        int width, int height, std::vector<uint8_t>& out_rgba8);
void render_engine_tip_dab_rgba8(const BrushPreset& bp, int width, int height,
                                 std::vector<uint8_t>& out_rgba8);

// Cached GPU/CPU preview manager for zero-overhead per-frame rendering in Tool Property, SubTool Detail & SubTool rows.
struct MiniStrokeThumb {
    uint64_t hash = 0;
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgba8;
    std::string cache_key;
    prismaui::TextureHandle tex{};
    uint32_t tex_epoch = 0;
};

struct EngineBrushPreviewCache {
    prismaui::TextureHandle banner_tex{};
    uint64_t banner_hash = 0;
    uint32_t banner_ink = 0;
    uint32_t banner_epoch = 0;

    prismaui::TextureHandle dab_tex{};
    uint64_t dab_hash = 0;
    uint32_t dab_epoch = 0;

    std::unordered_map<std::string, MiniStrokeThumb> row_thumbs;

    void sync_active_previews(prismaui::GpuContext& gpu, const BrushPreset& bp,
                              uint32_t ink_rgba, uint32_t sub_rgba);
    void prewarm_row_thumbs_parallel(const std::vector<BrushPreset>& presets, bool dark_theme);
    const MiniStrokeThumb& ensure_row_thumb(const BrushPreset& bp, bool dark_theme);
    prismaui::TextureHandle ensure_row_thumb_tex(prismaui::GpuContext& gpu,
                                                 const BrushPreset& bp, bool dark_theme);
    void destroy_gpu(prismaui::GpuContext& gpu);
};

} // namespace prisma::desktop
