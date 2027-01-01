#ifndef PRISMA_ENGINE_C_ABI_H
#define PRISMA_ENGINE_C_ABI_H

#include <stdint.h>

#if defined(_WIN32)
#  if defined(PRISMA_NATIVE_EXPORTS)
#    define PRISMA_API __declspec(dllexport)
#  else
#    define PRISMA_API __declspec(dllimport)
#  endif
#elif defined(__GNUC__) || defined(__clang__)
#  define PRISMA_API __attribute__((visibility("default")))
#else
#  define PRISMA_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct PrismaDocument PrismaDocument;

typedef enum PrismaResult {
    PRISMA_OK = 0,
    PRISMA_ERR_INVALID_ARG = -1,
    PRISMA_ERR_OUT_OF_RANGE = -2,
    PRISMA_ERR_IO = -3,
    PRISMA_ERR_UNSUPPORTED = -4,
    PRISMA_ERR_INTERNAL = -5
} PrismaResult;

typedef struct PrismaBrushParams {
    float size;
    float hardness;
    float opacity;
    float flow;
    float spacing;
    int32_t antialias;      /* 0..3 */
    int32_t stabilizer;     /* 0..15 */
    int32_t taper;          /* 0, 2, 4, 6 or 8 */
    int32_t adjust_by_speed;
    int32_t blend_mode;     /* prisma::BlendMode */
    int32_t erase;          /* 0 = paint, non-zero = erase */
    int32_t wash_mode;      /* 0 = BuildUp, non-zero = Wash */
    uint32_t color_rgba;    /* r | (g << 8) | (b << 16) | (a << 24) */
    int32_t pressure_size;          /* non-zero: pressure modulates size */
    float pressure_size_min;        /* minimum size fraction at 0 pressure (0..1) */
    int32_t pressure_opacity;       /* non-zero: pressure modulates opacity */
    float pressure_opacity_min;     /* minimum opacity fraction at 0 pressure (0..1) */
    int32_t spline_kind;            /* 0 = Uniform, 1 = Centripetal Catmull-Rom */
    float angle;                    /* tip base rotation in turns */
    float scatter;                  /* position scatter fraction */
} PrismaBrushParams;

typedef struct PrismaDirtyRect {
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
} PrismaDirtyRect;

typedef struct PrismaStrokeSample {
    float x;
    float y;
    float pressure;
    float time_ms;
} PrismaStrokeSample;

typedef enum PrismaGpuHandleKind {
    PRISMA_GPU_HANDLE_NONE = 0,
    PRISMA_GPU_HANDLE_VULKAN_WIN32_NT = 1,
    PRISMA_GPU_HANDLE_VULKAN_POSIX_FD = 2
} PrismaGpuHandleKind;

typedef struct PrismaGpuPresentInfo {
    int32_t handle_kind;           /* PrismaGpuHandleKind */
    int32_t width;
    int32_t height;
    int32_t vk_image_layout;       /* VkImageLayout (5 = SHADER_READ_ONLY_OPTIMAL) */
    int32_t is_dedicated;          /* non-zero when allocated with VkMemoryDedicatedAllocateInfo */
    int32_t reserved0;
    uint64_t memory_size;
    int64_t image_handle;          /* exported Win32 HANDLE or POSIX fd (caller owns/closes) */
    int64_t render_complete_sem;   /* signaled by Vulkan compute when image write completes */
    int64_t present_done_sem;      /* signaled by host UI compositor after reading image */
    uint8_t device_uuid[16];       /* VkPhysicalDeviceIDProperties::deviceUUID */
} PrismaGpuPresentInfo;

/* ---- Core & document lifecycle ---- */
PRISMA_API uint32_t prisma_abi_version(void);
PRISMA_API void prisma_engine_shutdown(void);
PRISMA_API PrismaDocument* prisma_doc_create(int32_t width, int32_t height, double dpi);
PRISMA_API void prisma_doc_destroy(PrismaDocument* doc);
PRISMA_API PrismaResult prisma_doc_reset(PrismaDocument* doc, int32_t width, int32_t height, double dpi);
/* Resets like prisma_doc_reset and paints the bottom layer with background_rgba: 0 leaves it
   transparent, 0xFFFFFFFF is a white page. */
PRISMA_API PrismaResult prisma_doc_reset_with_background(PrismaDocument* doc, int32_t width,
                                                          int32_t height, double dpi,
                                                          uint32_t background_rgba);
PRISMA_API int32_t prisma_doc_width(const PrismaDocument* doc);
PRISMA_API int32_t prisma_doc_height(const PrismaDocument* doc);
PRISMA_API double prisma_doc_dpi(const PrismaDocument* doc);
PRISMA_API int32_t prisma_doc_is_modified(const PrismaDocument* doc);
PRISMA_API void prisma_doc_mark_saved(PrismaDocument* doc);

/* ---- Document format: color mode and depth per channel ---- */
typedef enum PrismaColorMode {
    PRISMA_COLOR_MODE_RGB = 0,
    PRISMA_COLOR_MODE_CMYK = 1
} PrismaColorMode;

typedef enum PrismaChannelDepth {
    PRISMA_DEPTH_INT8 = 0,
    PRISMA_DEPTH_INT16 = 1,
    PRISMA_DEPTH_HALF = 2,
    PRISMA_DEPTH_FLOAT = 3
} PrismaChannelDepth;

PRISMA_API int32_t prisma_color_mode_count(void);
PRISMA_API const char* prisma_color_mode_name(int32_t mode);
PRISMA_API const char* prisma_color_mode_id(int32_t mode);
PRISMA_API int32_t prisma_channel_depth_count(void);
PRISMA_API const char* prisma_channel_depth_name(int32_t depth);
PRISMA_API const char* prisma_channel_depth_id(int32_t depth);
PRISMA_API int32_t prisma_pixel_format_supported(int32_t mode, int32_t depth);

/* The format's name as a status bar shows it ("RGB 16") and its stable id ("rgb16"), like
   the layer getters: fills out_buf and returns the length needed. */
PRISMA_API int32_t prisma_pixel_format_name(int32_t mode, int32_t depth, char* out_buf,
                                            int32_t buf_len);
PRISMA_API int32_t prisma_pixel_format_id(int32_t mode, int32_t depth, char* out_buf,
                                          int32_t buf_len);

/* Resets with a format: the mode and the depth every layer's pixels are stored in. */
PRISMA_API PrismaResult prisma_doc_reset_with_format(PrismaDocument* doc, int32_t width,
                                                     int32_t height, double dpi, int32_t mode,
                                                     int32_t depth, uint32_t background_rgba);
PRISMA_API PrismaResult prisma_doc_pixel_format(const PrismaDocument* doc, int32_t* out_mode,
                                                int32_t* out_depth);

/* ---- History ---- */
PRISMA_API int32_t prisma_doc_can_undo(const PrismaDocument* doc);
PRISMA_API int32_t prisma_doc_can_redo(const PrismaDocument* doc);
PRISMA_API void prisma_doc_undo(PrismaDocument* doc);
PRISMA_API void prisma_doc_redo(PrismaDocument* doc);
PRISMA_API void prisma_doc_end_edit(PrismaDocument* doc);
PRISMA_API uint64_t prisma_doc_history_bytes(const PrismaDocument* doc);
PRISMA_API uint64_t prisma_doc_get_history_budget(const PrismaDocument* doc);
PRISMA_API void prisma_doc_set_history_budget(PrismaDocument* doc, uint64_t bytes);

/* ---- Canvas / Image geometry ---- */
/* interp: 0=Nearest, 1=Bilinear, 2=Bicubic, 3=Lanczos3 */
PRISMA_API PrismaResult prisma_doc_resize_image(PrismaDocument* doc, int32_t new_w, int32_t new_h,
                                                double new_dpi, int32_t interp, int32_t resample_pixels);
PRISMA_API PrismaResult prisma_doc_resize_canvas(PrismaDocument* doc, int32_t new_w, int32_t new_h,
                                                 int32_t offset_x, int32_t offset_y);
PRISMA_API PrismaResult prisma_doc_crop_to_selection(PrismaDocument* doc);
/* op: 0=Rotate90CW, 1=Rotate180, 2=Rotate90CCW, 3=FlipHorizontal, 4=FlipVertical */
PRISMA_API PrismaResult prisma_doc_transform_canvas(PrismaDocument* doc, int32_t op);

/* ---- Layers ---- */
PRISMA_API int32_t prisma_layer_count(const PrismaDocument* doc);
PRISMA_API int32_t prisma_layer_active_index(const PrismaDocument* doc);
PRISMA_API PrismaResult prisma_layer_set_active_index(PrismaDocument* doc, int32_t index);
PRISMA_API int32_t prisma_layer_add(PrismaDocument* doc, const char* name_utf8, int32_t at_index);
PRISMA_API PrismaResult prisma_layer_remove(PrismaDocument* doc, int32_t index);
PRISMA_API PrismaResult prisma_layer_move(PrismaDocument* doc, int32_t from_index, int32_t to_index);
PRISMA_API PrismaResult prisma_layer_rename(PrismaDocument* doc, int32_t index, const char* name_utf8);
PRISMA_API int32_t prisma_layer_get_name(const PrismaDocument* doc, int32_t index,
                                         char* out_buf, int32_t buf_len);
PRISMA_API int32_t prisma_layer_get_visible(const PrismaDocument* doc, int32_t index);
PRISMA_API PrismaResult prisma_layer_set_visible(PrismaDocument* doc, int32_t index, int32_t visible);
PRISMA_API float prisma_layer_get_opacity(const PrismaDocument* doc, int32_t index);
PRISMA_API PrismaResult prisma_layer_set_opacity(PrismaDocument* doc, int32_t index,
                                                 float opacity, int32_t mergeable);
PRISMA_API int32_t prisma_layer_get_clipped(const PrismaDocument* doc, int32_t index);
PRISMA_API PrismaResult prisma_layer_set_clipped(PrismaDocument* doc, int32_t index, int32_t clipped);
PRISMA_API int32_t prisma_layer_get_blend(const PrismaDocument* doc, int32_t index);
PRISMA_API PrismaResult prisma_layer_set_blend(PrismaDocument* doc, int32_t index, int32_t blend_mode);
PRISMA_API PrismaResult prisma_layer_fill_rgba(PrismaDocument* doc, int32_t index, uint32_t color_rgba);
/* Writes a preview of one layer's pixels: the canvas scaled into width x height straight
   RGBA8888 pixels (row-major, width * height * 4 bytes). Each thumbnail pixel averages an
   even sample grid of its source rectangle, so a thin stroke still shows; a pixel with no
   ink comes out transparent. width and height are 1..512. */
PRISMA_API PrismaResult prisma_layer_thumbnail(const PrismaDocument* doc, int32_t index,
                                               int32_t width, int32_t height, uint8_t* out_rgba);
PRISMA_API int32_t prisma_blend_mode_count(void);
PRISMA_API const char* prisma_blend_mode_name(int32_t blend_mode);

/* What the reader found out about a layer: its kind, how much of it this build reproduces, and
   the note the interface shows when that is not everything. */
typedef enum PrismaLayerKind {
    PRISMA_LAYER_RASTER = 0,
    PRISMA_LAYER_GRADIENT_FILL = 1,
    PRISMA_LAYER_IMAGE_MATERIAL = 2,
    PRISMA_LAYER_VECTOR_STROKE = 3,
    PRISMA_LAYER_VECTOR_FILL = 4,
    PRISMA_LAYER_VECTOR_BALLOON = 5,
    PRISMA_LAYER_TEXT = 6,
    PRISMA_LAYER_CORRECTION = 7,
    PRISMA_LAYER_PAPER = 8,
    PRISMA_LAYER_FOLDER = 9,
    PRISMA_LAYER_UNKNOWN = 10
} PrismaLayerKind;

typedef enum PrismaLayerSupport {
    PRISMA_LAYER_SUPPORT_FULL = 0,
    PRISMA_LAYER_SUPPORT_PARTIAL = 1,
    PRISMA_LAYER_SUPPORT_NONE = 2
} PrismaLayerSupport;

PRISMA_API int32_t prisma_layer_get_kind(const PrismaDocument* doc, int32_t index);
PRISMA_API int32_t prisma_layer_get_support(const PrismaDocument* doc, int32_t index);
PRISMA_API int32_t prisma_layer_get_support_note(const PrismaDocument* doc, int32_t index,
                                                 char* out_buf, int32_t buf_len);

/* ---- Folders & layer hierarchy ---- */
PRISMA_API int32_t prisma_layer_add_folder(PrismaDocument* doc, const char* name_utf8, int32_t at_index);
PRISMA_API uint64_t prisma_layer_get_id(const PrismaDocument* doc, int32_t index);
PRISMA_API uint64_t prisma_layer_get_parent_id(const PrismaDocument* doc, int32_t index);
PRISMA_API int32_t prisma_layer_get_depth(const PrismaDocument* doc, int32_t index);
PRISMA_API int32_t prisma_layer_can_clip(const PrismaDocument* doc, int32_t index);
PRISMA_API int32_t prisma_layer_get_expanded(const PrismaDocument* doc, int32_t index);
PRISMA_API PrismaResult prisma_layer_set_expanded(PrismaDocument* doc, int32_t index, int32_t expanded);
PRISMA_API int32_t prisma_layer_is_reference(const PrismaDocument* doc, int32_t index);
PRISMA_API PrismaResult prisma_layer_set_reference(PrismaDocument* doc, int32_t index, int32_t reference);
PRISMA_API int32_t prisma_layer_is_locked(const PrismaDocument* doc, int32_t index);
PRISMA_API PrismaResult prisma_layer_set_locked(PrismaDocument* doc, int32_t index, int32_t locked);
PRISMA_API int32_t prisma_layer_is_alpha_locked(const PrismaDocument* doc, int32_t index);
PRISMA_API PrismaResult prisma_layer_set_alpha_locked(PrismaDocument* doc, int32_t index, int32_t alpha_locked);

/* Non-destructive Correction Layers (kind: 1=HSL, 2=Brightness/Contrast, 3=Levels, 4=Invert) */
typedef struct PrismaCorrectionParams {
    int32_t kind;
    float p0;
    float p1;
    float p2;
    float p3;
    float p4;
} PrismaCorrectionParams;

PRISMA_API int32_t prisma_layer_add_correction(PrismaDocument* doc, const PrismaCorrectionParams* params,
                                               const char* name_utf8);
PRISMA_API PrismaResult prisma_layer_get_correction(const PrismaDocument* doc, int32_t index,
                                                    PrismaCorrectionParams* out_params);
PRISMA_API PrismaResult prisma_layer_set_correction(PrismaDocument* doc, int32_t index,
                                                    const PrismaCorrectionParams* params, int32_t record_undo);

/* Destructive Filters: Gaussian Blur (interactive live preview session) */
PRISMA_API PrismaResult prisma_filter_gaussian_blur_begin(PrismaDocument* doc);
PRISMA_API PrismaResult prisma_filter_gaussian_blur_preview(PrismaDocument* doc, float radius_px);
PRISMA_API PrismaResult prisma_filter_gaussian_blur_commit(PrismaDocument* doc);
PRISMA_API PrismaResult prisma_filter_gaussian_blur_cancel(PrismaDocument* doc);
PRISMA_API int32_t prisma_layer_duplicate(PrismaDocument* doc, int32_t index);
PRISMA_API int32_t prisma_layer_can_merge_down(const PrismaDocument* doc, int32_t index);
PRISMA_API PrismaResult prisma_layer_merge_down(PrismaDocument* doc, int32_t index);
PRISMA_API PrismaResult prisma_layer_merge_visible(PrismaDocument* doc);
PRISMA_API PrismaResult prisma_layer_flatten(PrismaDocument* doc);
PRISMA_API int32_t prisma_layer_has_mask(const PrismaDocument* doc, int32_t index);
PRISMA_API int32_t prisma_layer_mask_enabled(const PrismaDocument* doc, int32_t index);
PRISMA_API PrismaResult prisma_layer_set_mask_enabled(PrismaDocument* doc, int32_t index, int32_t enabled);
PRISMA_API int32_t prisma_layer_editing_mask(const PrismaDocument* doc, int32_t index);
PRISMA_API PrismaResult prisma_layer_set_editing_mask(PrismaDocument* doc, int32_t index, int32_t editing);
PRISMA_API PrismaResult prisma_layer_create_mask(PrismaDocument* doc, int32_t index, int32_t hide_all);
PRISMA_API PrismaResult prisma_layer_delete_mask(PrismaDocument* doc, int32_t index);
PRISMA_API PrismaResult prisma_layer_apply_mask(PrismaDocument* doc, int32_t index);
PRISMA_API PrismaResult prisma_layer_invert_mask(PrismaDocument* doc, int32_t index);
PRISMA_API PrismaResult prisma_layer_mask_thumbnail(const PrismaDocument* doc, int32_t index,
                                                    int32_t width, int32_t height, uint8_t* out_rgba);
PRISMA_API PrismaResult prisma_layer_move_to(PrismaDocument* doc, int32_t from_index,
                                             int32_t to_insert_index, uint64_t new_parent_id);

/* ---- Loading ---- */
/* Replaces the document with a .clip file: canvas size and resolution come from the file and
   the layer stack is rebuilt from its Layer table. `error_buf` (optional) receives the reason
   when the file cannot be read. */
PRISMA_API PrismaResult prisma_doc_load_clip(PrismaDocument* doc, const char* path_utf8,
                                             char* error_buf, int32_t error_len);
PRISMA_API PrismaResult prisma_doc_load_psd(PrismaDocument* doc, const char* path_utf8,
                                            char* error_buf, int32_t error_len);
PRISMA_API PrismaResult prisma_doc_save_psd(PrismaDocument* doc, const char* path_utf8,
                                            int32_t force_8bit,
                                            char* error_buf, int32_t error_len);

/* ---- Clip Studio Paint .sut brush import ---- */
typedef struct PrismaSutBrushData {
    char* name_utf8;
    int32_t tool_op;                 /* 10=Pen, 11=Brush, 12=Eraser */
    float size;
    float hardness;
    float opacity;
    float flow;
    float spacing;
    int32_t antialias;
    float angle;                     /* turns (0..1) */
    int32_t blend_mode;

    int32_t use_in;
    float in_length;
    int32_t use_out;
    float out_length;

    int32_t pressure_size;
    float pressure_size_min;
    float* size_curve_xy;
    int32_t size_curve_points;
    int32_t speed_size;
    float size_jitter;

    int32_t pressure_opacity;
    float pressure_opacity_min;
    float* opacity_curve_xy;
    int32_t opacity_curve_points;
    int32_t speed_opacity;
    float opacity_jitter;

    int32_t angle_follow_direction;
    float angle_jitter;
    float scatter_percent;

    uint8_t* tip_alpha;
    int32_t tip_width;
    int32_t tip_height;

    int32_t has_texture;
    uint8_t* texture_alpha;
    int32_t texture_width;
    int32_t texture_height;
    float texture_scale;
    float texture_angle;
    float texture_density;
    float texture_brightness;
    float texture_contrast;
    int32_t texture_mode;
} PrismaSutBrushData;

PRISMA_API PrismaResult prisma_sut_import(const char* path_utf8,
                                          PrismaSutBrushData* out_data,
                                          char* error_buf, int32_t error_len);
PRISMA_API void prisma_sut_free(PrismaSutBrushData* data);

/* ---- Painting & tools ---- */
typedef struct PrismaBrushClassicExtras {
    int32_t at_least_one_pixel;
    float thickness;                 /* 0.05..1.0 */
    int32_t thickness_direction;     /* 0 = horizontal, 1 = vertical */
    int32_t flip_horizontal;         /* 0 = off, 1 = random, 2 = reverse */
    int32_t flip_vertical;           /* 0 = off, 1 = random, 2 = reverse */
    int32_t adjust_density_by_gap;

    uint32_t sub_color_rgba;
    int32_t color_jitter_per_dab;
    float jitter_hue;                /* 0..1 */
    float jitter_saturation;         /* 0..1 */
    float jitter_luminosity;         /* 0..1 */
    float jitter_sub_color;          /* 0..1 */
    int32_t color_jitter_per_stroke;
    float stroke_jitter_hue;
    float stroke_jitter_saturation;
    float stroke_jitter_luminosity;
    float stroke_jitter_sub_color;

    int32_t start_end_target;        /* 0 = none, 1 = size, 2 = opacity, 3 = both */
    int32_t start_enabled;
    float start_length;              /* pixels */
    int32_t end_enabled;
    float end_length;                /* pixels */
    int32_t start_end_by_speed;

    float texture_brightness;        /* -1..+1 */
    float texture_contrast;          /* -1..+1 */
    int32_t texture_emphasize_density;
    int32_t texture_mode;            /* 0=Normal, 1=Multiply, 2=Subtract, 3=Compare, 4=Outline,
                                        5=Overlay, 6=ColorDodge, 7=ColorBurn, 8=HardMix, 9=Height */
    int32_t texture_apply_per_plot;

    /* Block 2: Ink Color Mixing */
    int32_t color_mixing;
    int32_t color_mixing_mode;       /* 0=Blend, 1=Running color, 2=Smear */
    float amount_of_paint;           /* 0..1 */
    float density_of_paint;          /* 0..1 */
    float color_stretch;             /* 0..1 */
    int32_t perceptual_mixing;       /* 1=mixing space (perceptual), 0=Standard sRGB */

    /* Block 2: Multi-particle Spraying Effect */
    int32_t spraying_enabled;
    float particle_size;             /* px */
    int32_t particle_size_link_brush;
    int32_t particle_density;        /* 1..12 */
    float spray_deviation;           /* 0..1 */
    int32_t particle_direction_random;

    /* Block 2: Watercolor Edge */
    int32_t watercolor_edge;
    float watercolor_range;          /* 1..12 px */
    float watercolor_opacity;        /* 0..1 */
    float watercolor_darkness;       /* 0..1 */

    /* Block 3: 2 - Brush shape (Dual Brush) */
    int32_t dual_brush_enabled;
    int32_t dual_brush_mode;         /* 0=Multiply, 1=Darken, 2=Subtract, 3=Height, 4=Overlay */
    float dual_brush_size;
    int32_t dual_link_main_size;
    float dual_hardness;
    float dual_thickness;
    float dual_angle;                /* turns */
    float dual_spacing;
    float dual_scatter;

    /* Block 3: Erase, Anti-overflow, Correction */
    int32_t erase_all_layers;
    int32_t anti_overflow;
    int32_t anti_overflow_tolerance;
    int32_t sharp_angles;
    int32_t post_correction;
    int32_t post_correction_strength;
} PrismaBrushClassicExtras;

PRISMA_API PrismaResult prisma_doc_set_brush(PrismaDocument* doc, const PrismaBrushParams* params);
PRISMA_API PrismaResult prisma_doc_set_brush_classic_extras(PrismaDocument* doc,
                                                            const PrismaBrushClassicExtras* extras);
PRISMA_API PrismaResult prisma_doc_set_brush_tip(PrismaDocument* doc,
                                                 const uint8_t* alpha_bytes,
                                                 int32_t width, int32_t height);
PRISMA_API PrismaResult prisma_doc_set_dual_brush_tip(PrismaDocument* doc,
                                                      const uint8_t* alpha_bytes,
                                                      int32_t width, int32_t height);
PRISMA_API PrismaResult prisma_doc_set_brush_texture(PrismaDocument* doc,
                                                     const uint8_t* alpha_bytes,
                                                     int32_t width, int32_t height,
                                                     float scale, float angle, float depth,
                                                     int32_t invert);
PRISMA_API PrismaResult prisma_doc_dynamics_clear(PrismaDocument* doc);
PRISMA_API PrismaResult prisma_doc_dynamics_add_curve(PrismaDocument* doc,
                                                      int32_t dyn_param, int32_t sensor,
                                                      const float* xy_pairs, int32_t point_count,
                                                      float range);
PRISMA_API PrismaResult prisma_doc_set_pressure_curve(PrismaDocument* doc,
                                                      const float* xy_pairs, int32_t point_count);
PRISMA_API void prisma_stroke_begin(PrismaDocument* doc, float x, float y, float pressure, float time_ms);
PRISMA_API void prisma_stroke_move(PrismaDocument* doc, float x, float y, float pressure, float time_ms);
PRISMA_API void prisma_stroke_move_batch(PrismaDocument* doc, const PrismaStrokeSample* samples, int32_t count);
PRISMA_API void prisma_stroke_lift(PrismaDocument* doc);
PRISMA_API int32_t prisma_stroke_is_releasing(const PrismaDocument* doc);
PRISMA_API void prisma_stroke_finish(PrismaDocument* doc);
PRISMA_API void prisma_stroke_end(PrismaDocument* doc);
PRISMA_API PrismaResult prisma_flood_fill(PrismaDocument* doc, int32_t x, int32_t y,
                                          int32_t tolerance, float antialias, uint32_t color_rgba);
/* Gradient Tool: multi-stop ramp; shape 0=Linear,1=Radial,2=Reflected,3=Conical;
   repeat 0=None,1=Repeat,2=Mirror; color_space 0=RGB,1=Oklab */
typedef struct PrismaGradientStop {
    float position;
    uint32_t color_rgba;
} PrismaGradientStop;

PRISMA_API PrismaResult prisma_paint_gradient(PrismaDocument* doc, float x0, float y0,
                                              float x1, float y1,
                                              const PrismaGradientStop* stops, int32_t stop_count,
                                              int32_t shape, int32_t repeat,
                                              int32_t blend_mode, int32_t color_space,
                                              float opacity, int32_t reverse, int32_t dither);
PRISMA_API uint32_t prisma_doc_pick_pixel_rgba(const PrismaDocument* doc, int32_t x, int32_t y);

/* ---- Interchangeable deterministic raster backend (0=Auto, 1=Scalar, 2=AVX2, 3=Vulkan Compute, 4=D3D11 Compute, 5=SSE2) ---- */
PRISMA_API PrismaResult prisma_doc_set_raster_backend(PrismaDocument* doc, int32_t backend_kind);
PRISMA_API int32_t prisma_doc_get_raster_backend(PrismaDocument* doc);
PRISMA_API int32_t prisma_doc_get_raster_backend_name(PrismaDocument* doc,
                                                      char* out_buf, int32_t buf_len);
PRISMA_API int32_t prisma_raster_backend_supported(int32_t backend_kind);

/* ---- Compositing & readback ---- */
PRISMA_API void prisma_doc_recomposite(PrismaDocument* doc);
PRISMA_API int32_t prisma_doc_take_dirty_rects(PrismaDocument* doc,
                                               PrismaDirtyRect* out_rects,
                                               int32_t max_rects);
PRISMA_API PrismaResult prisma_doc_read_rgba8(PrismaDocument* doc,
                                              int32_t x, int32_t y, int32_t width, int32_t height,
                                              uint8_t* out_buf, int32_t out_stride_bytes);
PRISMA_API PrismaResult prisma_doc_read_bgra8_premul(PrismaDocument* doc,
                                                     int32_t x, int32_t y,
                                                     int32_t width, int32_t height,
                                                     uint8_t* out_buf, int32_t out_stride_bytes);

/* ---- Zero-copy direct GPU presentation (external Vulkan VkImage + binary semaphores) ---- */
PRISMA_API int32_t prisma_gpu_present_supported(void);
PRISMA_API PrismaResult prisma_doc_gpu_present_acquire(PrismaDocument* doc,
                                                       PrismaGpuPresentInfo* out_info);
PRISMA_API PrismaResult prisma_doc_gpu_present_acquire_slot(PrismaDocument* doc,
                                                            int32_t slot_index,
                                                            PrismaGpuPresentInfo* out_info);
PRISMA_API PrismaResult prisma_doc_gpu_present_flush(PrismaDocument* doc,
                                                     int32_t wait_for_present_done,
                                                     int32_t* out_presented_tiles);
PRISMA_API PrismaResult prisma_doc_gpu_present_flush_slot(PrismaDocument* doc,
                                                          int32_t slot_index,
                                                          int32_t wait_for_present_done,
                                                          int32_t* out_presented_tiles);
PRISMA_API void prisma_doc_gpu_present_release(PrismaDocument* doc);

/* ---- Native Canvas Viewport (decoupled swapchain: Vulkan 1.1 / D3D11 / OpenGL 3) ---- */
typedef struct PrismaViewport PrismaViewport;

typedef enum PrismaViewportBackend {
    PRISMA_VIEWPORT_AUTO = 0,
    PRISMA_VIEWPORT_VULKAN = 1,
    PRISMA_VIEWPORT_D3D11 = 2,
    PRISMA_VIEWPORT_OPENGL3 = 3
} PrismaViewportBackend;

typedef struct PrismaViewportCamera {
    float pan_x;
    float pan_y;
    float zoom;
    float rotation_rad;
    float dpr;
    int32_t flip_flags; /* bit 0 = FlipH, bit 1 = FlipV */
} PrismaViewportCamera;

typedef struct PrismaViewportCursor {
    float x;
    float y;
    float radius_px;
    int32_t kind; /* 0=none, 1=brush ring, 2=zoom in, 3=zoom out */
    float line_guide_x0;
    float line_guide_y0;
    float line_guide_x1;
    float line_guide_y1;
} PrismaViewportCursor;

PRISMA_API int32_t prisma_viewport_backend_supported(int32_t backend_kind);
PRISMA_API PrismaViewport* prisma_viewport_create(PrismaDocument* doc,
                                                  void* native_window_handle,
                                                  void* native_display_handle,
                                                  int32_t width,
                                                  int32_t height,
                                                  int32_t preferred_backend);
PRISMA_API void prisma_viewport_destroy(PrismaViewport* vp);
PRISMA_API void prisma_viewport_resize(PrismaViewport* vp, int32_t width, int32_t height);
PRISMA_API void prisma_viewport_invalidate(PrismaViewport* vp);
PRISMA_API int32_t prisma_viewport_present(PrismaViewport* vp,
                                           const PrismaViewportCamera* camera,
                                           const PrismaViewportCursor* cursor);
PRISMA_API int32_t prisma_viewport_backend_kind(const PrismaViewport* vp);
PRISMA_API int32_t prisma_viewport_backend_name(const PrismaViewport* vp, char* out_buf, int32_t buf_len);

/* ---- Image files ---- */
/* The image formats this build reads and writes, as ';'-separated UTF-8 suffix lists (e.g.
   "bmp;gif;..."). Both fill out_buf (NUL-terminated) and return the length the whole list
   needs, like the layer getters. */
PRISMA_API int32_t prisma_image_readable_formats(char* out_buf, int32_t buf_len);
PRISMA_API int32_t prisma_image_writable_formats(char* out_buf, int32_t buf_len);

/* What a writable format's writer takes: a mask of PrismaImageOption, or 0 for a format
   that takes none of them (it still honours the options every export shares). */
typedef enum PrismaImageOption {
    PRISMA_IMAGE_OPT_COMPRESSION = 1 << 0,        /* PNG zlib level 0..9 */
    PRISMA_IMAGE_OPT_COMPRESSION_CHOICE = 1 << 1, /* TIFF codec: none, lzw, packbits */
    PRISMA_IMAGE_OPT_QUALITY = 1 << 2,            /* 0..100 */
    PRISMA_IMAGE_OPT_PROGRESSIVE = 1 << 3,        /* JPEG progressive scan */
    PRISMA_IMAGE_OPT_OPTIMIZED = 1 << 4,          /* JPEG tables fitted to the picture */
    PRISMA_IMAGE_OPT_SUBSAMPLING = 1 << 5,        /* JPEG: 4:4:4, 4:2:2 or 4:2:0 */
    PRISMA_IMAGE_OPT_INDEXED = 1 << 6,            /* PNG palette, eight bits only */
    PRISMA_IMAGE_OPT_INTERLACED = 1 << 7,         /* PNG interlaced */
    PRISMA_IMAGE_OPT_EMBED_PROFILE = 1 << 8,      /* carry the document's ICC profile */
    PRISMA_IMAGE_OPT_CONVERT_TO_SRGB = 1 << 9,    /* convert to sRGB on the way out */
    PRISMA_IMAGE_OPT_METADATA = 1 << 10           /* title and author metadata */
} PrismaImageOption;

PRISMA_API int32_t prisma_image_format_options(const char* format_utf8);

typedef enum PrismaJpegSubsampling {
    PRISMA_JPEG_FULL = 0,     /* 4:4:4 */
    PRISMA_JPEG_HALF = 1,     /* 4:2:2 */
    PRISMA_JPEG_QUARTER = 2   /* 4:2:0 */
} PrismaJpegSubsampling;

typedef enum PrismaTiffCompression {
    PRISMA_TIFF_NONE = 0,
    PRISMA_TIFF_LZW = 1,
    PRISMA_TIFF_PACKBITS = 2
} PrismaTiffCompression;

/* How an image is written; the defaults are the ones the export dialog opens on. */
typedef struct PrismaImageExportOptions {
    int32_t quality;            /* 0..100, JPEG */
    int32_t compression;        /* 0..9, PNG zlib level: more is a smaller file */
    int32_t progressive;        /* JPEG */
    int32_t optimized;          /* JPEG */
    int32_t subsampling;        /* PrismaJpegSubsampling */
    int32_t tiff_compression;   /* PrismaTiffCompression */
    int32_t indexed;            /* PNG */
    int32_t interlaced;         /* PNG */
    int32_t keep_alpha;         /* 0: composite over alpha_fill_rgba, write no alpha channel */
    uint32_t alpha_fill_rgba;   /* what goes under transparency: r | g<<8 | b<<16 | a<<24 */
    int32_t embed_profile;
    int32_t convert_to_srgb;
    int32_t metadata;
    int32_t force_8bit;         /* write eight bits a channel even from a deeper document */
} PrismaImageExportOptions;

PRISMA_API void prisma_image_export_defaults(PrismaImageExportOptions* out);

/* What a format's writer can keep of the document it is handed. What it cannot keep is
   converted on the way out (inks to RGB, a deeper picture to whole numbers), and the export
   dialog says so before the file is written. */
typedef enum PrismaImageKeep {
    PRISMA_IMAGE_KEEP_INKS = 1 << 0,    /* CMYK stays inks (TIFF, JPEG) */
    PRISMA_IMAGE_KEEP_INT16 = 1 << 1,   /* sixteen-bit whole numbers (PNG, TIFF, JPEG XL) */
    PRISMA_IMAGE_KEEP_FLOAT = 1 << 2    /* half or full floats (TIFF, JPEG XL) */
} PrismaImageKeep;

PRISMA_API int32_t prisma_image_format_keeps(const char* format_utf8);

/* Decodes an image file (the format is sniffed from the bytes, whatever the name says) and
   adopts it as the whole document: the canvas takes the file's size, resolution and format
   (its color mode and its depth), and one "Background" layer holds the picture with its
   transparency. The document's color space becomes the file's profile, or sRGB when it has
   none. */
PRISMA_API PrismaResult prisma_doc_load_image(PrismaDocument* doc, const char* path_utf8,
                                              char* error_buf, int32_t error_len);

/* Writes the flattened composite to an image file, at the document's own color mode and
   depth as far as the format's writer takes them. The format is the suffix of the path, or
   `format_utf8` when that is non-empty; `options` may be null for the defaults. */
PRISMA_API PrismaResult prisma_doc_export_image(PrismaDocument* doc, const char* path_utf8,
                                                const char* format_utf8,
                                                const PrismaImageExportOptions* options,
                                                char* error_buf, int32_t error_len);

/* ---- The document's own file (`.prisma`) ---- */
/* Writes the whole document as a .prisma file: the canvas, its format, its resolution and its
   color space, and the layer stack with each layer's tiles. What is derived or transient (the
   composite, the undo history) is not written. The bytes go to a file beside the destination
   and are moved over it when complete. `error_buf` (optional) receives the reason on failure. */
PRISMA_API PrismaResult prisma_doc_save_native(const PrismaDocument* doc, const char* path_utf8,
                                               char* error_buf, int32_t error_len);

/* Replaces the document with a .prisma file: canvas, format, resolution, color space and layer
   stack come from the file. The file is checked before the document is touched: a file that
   cannot be taken leaves it as it was and `error_buf` (optional) receives the reason. */
PRISMA_API PrismaResult prisma_doc_load_native(PrismaDocument* doc, const char* path_utf8,
                                               char* error_buf, int32_t error_len);

/* ---- Selection Mask (0=Replace, 1=Add, 2=Subtract, 3=Intersect) ---- */
PRISMA_API int32_t prisma_selection_has(const PrismaDocument* doc);
PRISMA_API int32_t prisma_selection_has_active(const PrismaDocument* doc);
PRISMA_API void prisma_selection_rect(PrismaDocument* doc, int32_t x, int32_t y, int32_t w, int32_t h, int32_t op);
PRISMA_API void prisma_selection_lasso(PrismaDocument* doc, const float* xy_points, int32_t point_count, int32_t op);
PRISMA_API void prisma_selection_preview_rect(PrismaDocument* doc, int32_t x, int32_t y, int32_t w, int32_t h, int32_t op);
PRISMA_API void prisma_selection_preview_lasso(PrismaDocument* doc, const float* xy_points, int32_t point_count, int32_t op);
PRISMA_API void prisma_selection_clear_preview(PrismaDocument* doc);
PRISMA_API void prisma_selection_all(PrismaDocument* doc);
PRISMA_API void prisma_selection_clear(PrismaDocument* doc);
PRISMA_API void prisma_selection_invert(PrismaDocument* doc);
PRISMA_API void prisma_selection_fill(PrismaDocument* doc, uint32_t color_rgba);
PRISMA_API void prisma_selection_wand(PrismaDocument* doc, int32_t x, int32_t y,
                                      int32_t tolerance, int32_t sample_all_layers, int32_t op);
PRISMA_API void prisma_selection_expand(PrismaDocument* doc, int32_t delta_px);
PRISMA_API void prisma_selection_feather(PrismaDocument* doc, int32_t radius_px);
PRISMA_API int32_t prisma_clipboard_copy(PrismaDocument* doc);
PRISMA_API int32_t prisma_clipboard_cut(PrismaDocument* doc);
PRISMA_API int32_t prisma_clipboard_paste(PrismaDocument* doc);
PRISMA_API int32_t prisma_clipboard_has_data(void);

/* ---- Displacement-Field Multi-Layer Liquify (0=Push, 1=Expand, 2=Pinch, 3=TwirlCW, 4=TwirlCCW, 5=Reconstruct) ---- */
PRISMA_API void prisma_liquify_begin(PrismaDocument* doc, int32_t multi_layer);
PRISMA_API void prisma_liquify_dab(PrismaDocument* doc, float x, float y, float prev_x, float prev_y,
                                   float radius, float strength, float hardness,
                                   int32_t mode, float pressure);
PRISMA_API void prisma_liquify_end(PrismaDocument* doc);

/* ---- Projective Free Transform (interp_mode: 0=Bilinear, 1=Bicubic, 2=Nearest) ---- */
PRISMA_API int32_t prisma_transform_begin(PrismaDocument* doc, int32_t* out_bounds_xywh);
PRISMA_API void prisma_transform_update(PrismaDocument* doc, const float* quad_xy8,
                                        int32_t interp_mode, float pivot_x, float pivot_y,
                                        int32_t hover_handle);
PRISMA_API void prisma_transform_set_overlay(PrismaDocument* doc, const float* quad_xy8,
                                             float pivot_x, float pivot_y, int32_t hover_handle);
PRISMA_API void prisma_transform_commit(PrismaDocument* doc);
PRISMA_API void prisma_transform_cancel(PrismaDocument* doc);
PRISMA_API int32_t prisma_transform_is_active(const PrismaDocument* doc);

/* ---- Magic Fill Brush (lines_from: 0=Auto, 1=Reference, 2=All, 3=LayerAbove) ---- */
PRISMA_API void prisma_magic_fill_begin(PrismaDocument* doc, int32_t lines_from,
                                        int32_t tolerance, int32_t gap_closing,
                                        int32_t under_lines, int32_t erase_mode,
                                        uint32_t color_rgba);
PRISMA_API void prisma_magic_fill_dab(PrismaDocument* doc, float x, float y,
                                      float prev_x, float prev_y, float radius);
PRISMA_API void prisma_magic_fill_end(PrismaDocument* doc);

/* ---- I/O ---- */
PRISMA_API PrismaResult prisma_doc_export_png(PrismaDocument* doc, const char* path_utf8);

#ifdef __cplusplus
}
#endif

#endif /* PRISMA_ENGINE_C_ABI_H */
