#include "prisma_internal.h"

#include "paint/fill.h"

using prisma_native::clampBlend;

namespace {

prisma::Curve buildCurve(const float* xyPairs, int32_t pointCount) {
    prisma::Curve curve;
    if (!xyPairs || pointCount < 2) return curve;
    std::vector<prisma::CurvePoint> pts;
    pts.reserve(static_cast<size_t>(pointCount));
    for (int32_t i = 0; i < pointCount; ++i) {
        pts.push_back(prisma::CurvePoint{xyPairs[i * 2], xyPairs[i * 2 + 1]});
    }
    curve.setPoints(pts);
    return curve;
}

inline float applyGlobalPressure(const PrismaDocument* doc, float raw) {
    const float clamped = std::clamp(raw, 0.0f, 1.0f);
    return doc->pressureCurve.identity() ? clamped : doc->pressureCurve.value(clamped);
}

} // namespace

extern "C" {

PrismaResult prisma_doc_set_brush(PrismaDocument* doc, const PrismaBrushParams* params) {
    if (!doc || !params) return PRISMA_ERR_INVALID_ARG;
    auto& b = doc->painter.brush;
    b.size = std::max(0.5f, params->size);
    b.hardness = std::clamp(params->hardness, 0.0f, 1.0f);
    b.opacity = std::clamp(params->opacity, 0.0f, 1.0f);
    b.flow = std::clamp(params->flow, 0.0f, 1.0f);
    b.spacing = std::max(0.01f, params->spacing);
    b.antialias = prisma::antialiasLevel(params->antialias);
    b.blend = clampBlend(params->blend_mode);
    b.accumulation = params->wash_mode ? prisma::StrokeAccumulation::Wash
                                       : prisma::StrokeAccumulation::BuildUp;
    b.angle = params->angle;
    b.scatter = std::max(0.0f, params->scatter);

    doc->painter.stabilizer = std::clamp(params->stabilizer, 0, 15);
    doc->painter.taper = std::clamp(params->taper, 0, 8);
    doc->painter.adjustBySpeed = params->adjust_by_speed != 0;
    doc->painter.spline = params->spline_kind == 0 ? prisma::SplineKind::Uniform
                                                   : prisma::SplineKind::Centripetal;
    doc->colorRgba = params->color_rgba;
    doc->erase = params->erase != 0;

    doc->painter.dynamics.clear();
    if (params->pressure_size != 0) {
        const float minFrac = std::clamp(params->pressure_size_min, 0.0f, 1.0f);
        prisma::Curve curve;
        curve.setPoints({{0.0f, minFrac}, {1.0f, 1.0f}});
        doc->painter.dynamics.add(prisma::DynParam::Size, prisma::Sensor::Pressure, curve);
    }
    if (params->pressure_opacity != 0) {
        const float minFrac = std::clamp(params->pressure_opacity_min, 0.0f, 1.0f);
        prisma::Curve curve;
        curve.setPoints({{0.0f, minFrac}, {1.0f, 1.0f}});
        doc->painter.dynamics.add(prisma::DynParam::Opacity, prisma::Sensor::Pressure, curve);
    }
    return PRISMA_OK;
}

PrismaResult prisma_doc_set_brush_classic_extras(PrismaDocument* doc,
                                                  const PrismaBrushClassicExtras* e) {
    if (!doc || !e) return PRISMA_ERR_INVALID_ARG;
    auto& b = doc->painter.brush;
    b.atLeastOnePixel = e->at_least_one_pixel != 0;
    b.thickness = std::clamp(e->thickness, 0.05f, 1.0f);
    b.thicknessDirection = e->thickness_direction != 0 ? 1 : 0;
    b.flipHorizontal = std::clamp(e->flip_horizontal, 0, 2);
    b.flipVertical = std::clamp(e->flip_vertical, 0, 2);
    b.adjustDensityByGap = e->adjust_density_by_gap != 0;

    doc->painter.subColor = e->sub_color_rgba;
    b.colorJitterPerDab = e->color_jitter_per_dab != 0;
    b.jitterHue = std::clamp(e->jitter_hue, 0.0f, 1.0f);
    b.jitterSaturation = std::clamp(e->jitter_saturation, 0.0f, 1.0f);
    b.jitterLuminosity = std::clamp(e->jitter_luminosity, 0.0f, 1.0f);
    b.jitterSubColor = std::clamp(e->jitter_sub_color, 0.0f, 1.0f);
    b.colorJitterPerStroke = e->color_jitter_per_stroke != 0;
    b.strokeJitterHue = std::clamp(e->stroke_jitter_hue, 0.0f, 1.0f);
    b.strokeJitterSaturation = std::clamp(e->stroke_jitter_saturation, 0.0f, 1.0f);
    b.strokeJitterLuminosity = std::clamp(e->stroke_jitter_luminosity, 0.0f, 1.0f);
    b.strokeJitterSubColor = std::clamp(e->stroke_jitter_sub_color, 0.0f, 1.0f);

    b.startEndTarget = std::clamp(e->start_end_target, 0, 3);
    b.startEnabled = e->start_enabled != 0;
    b.startLength = std::max(0.0f, e->start_length);
    b.endEnabled = e->end_enabled != 0;
    b.endLength = std::max(0.0f, e->end_length);
    b.startEndBySpeed = e->start_end_by_speed != 0;

    b.textureBrightness = std::clamp(e->texture_brightness, -1.0f, 1.0f);
    b.textureContrast = std::clamp(e->texture_contrast, -1.0f, 1.0f);
    b.textureEmphasizeDensity = e->texture_emphasize_density != 0;
    b.textureMode = static_cast<prisma::TextureBlendMode>(std::clamp(e->texture_mode, 0, 9));
    b.textureApplyPerPlot = e->texture_apply_per_plot != 0;

    b.colorMixing = e->color_mixing != 0;
    b.colorMixingMode = std::clamp(e->color_mixing_mode, 0, 2);
    b.amountOfPaint = std::clamp(e->amount_of_paint, 0.0f, 1.0f);
    b.densityOfPaint = std::clamp(e->density_of_paint, 0.02f, 1.0f);
    b.colorStretch = std::clamp(e->color_stretch, 0.0f, 0.98f);
    b.perceptualMixing = e->perceptual_mixing != 0;

    b.sprayingEnabled = e->spraying_enabled != 0;
    b.particleSize = std::max(1.0f, e->particle_size);
    b.particleSizeLinkBrush = e->particle_size_link_brush != 0;
    b.particleDensity = std::clamp(e->particle_density, 1, 12);
    b.sprayDeviation = std::clamp(e->spray_deviation, 0.0f, 1.0f);
    b.particleDirectionRandom = e->particle_direction_random != 0;

    b.watercolorEdge = e->watercolor_edge != 0;
    b.watercolorRange = std::clamp(e->watercolor_range, 1.0f, 12.0f);
    b.watercolorOpacity = std::clamp(e->watercolor_opacity, 0.0f, 1.0f);
    b.watercolorDarkness = std::clamp(e->watercolor_darkness, 0.0f, 1.0f);

    b.dualBrushEnabled = e->dual_brush_enabled != 0;
    b.dualBrushMode = std::clamp(e->dual_brush_mode, 0, 4);
    b.dualBrushSize = std::max(1.0f, e->dual_brush_size);
    b.dualLinkMainSize = e->dual_link_main_size != 0;
    b.dualHardness = std::clamp(e->dual_hardness, 0.0f, 1.0f);
    b.dualThickness = std::clamp(e->dual_thickness, 0.05f, 1.0f);
    b.dualAngle = e->dual_angle;
    b.dualSpacing = std::max(0.02f, e->dual_spacing);
    b.dualScatter = std::max(0.0f, e->dual_scatter);

    b.eraseAllLayers = e->erase_all_layers != 0;
    b.antiOverflow = e->anti_overflow != 0;
    b.antiOverflowTolerance = std::clamp(e->anti_overflow_tolerance, 0, 255);
    b.sharpAngles = e->sharp_angles != 0;
    b.postCorrection = e->post_correction != 0;
    b.postCorrectionStrength = std::clamp(e->post_correction_strength, 1, 5);
    return PRISMA_OK;
}

PrismaResult prisma_doc_set_brush_tip(PrismaDocument* doc,
                                      const uint8_t* alpha_bytes,
                                      int32_t width, int32_t height) {
    if (!doc) return PRISMA_ERR_INVALID_ARG;
    if (!alpha_bytes || width <= 1 || height <= 1) {
        doc->painter.tip = prisma::TipMask{};
        return PRISMA_OK;
    }
    const size_t count = static_cast<size_t>(width) * static_cast<size_t>(height);
    doc->painter.tip.width = width;
    doc->painter.tip.height = height;
    doc->painter.tip.alpha.assign(alpha_bytes, alpha_bytes + count);
    return PRISMA_OK;
}

PrismaResult prisma_doc_set_dual_brush_tip(PrismaDocument* doc,
                                           const uint8_t* alpha_bytes,
                                           int32_t width, int32_t height) {
    if (!doc) return PRISMA_ERR_INVALID_ARG;
    if (!alpha_bytes || width <= 1 || height <= 1) {
        doc->painter.dualTip = prisma::TipMask{};
        return PRISMA_OK;
    }
    const size_t count = static_cast<size_t>(width) * static_cast<size_t>(height);
    doc->painter.dualTip.width = width;
    doc->painter.dualTip.height = height;
    doc->painter.dualTip.alpha.assign(alpha_bytes, alpha_bytes + count);
    return PRISMA_OK;
}

PrismaResult prisma_doc_set_brush_texture(PrismaDocument* doc,
                                          const uint8_t* alpha_bytes,
                                          int32_t width, int32_t height,
                                          float scale, float angle, float depth,
                                          int32_t invert) {
    if (!doc) return PRISMA_ERR_INVALID_ARG;
    auto& b = doc->painter.brush;
    if (!alpha_bytes || width <= 0 || height <= 0 || depth <= 0.0f) {
        b.texture = prisma::TextureMask{};
        b.textureScale = 1.0f;
        b.textureAngle = 0.0f;
        b.textureDepth = 0.0f;
        return PRISMA_OK;
    }
    const size_t count = static_cast<size_t>(width) * static_cast<size_t>(height);
    b.texture.width = width;
    b.texture.height = height;
    b.texture.level.resize(count);
    if (invert != 0) {
        for (size_t i = 0; i < count; ++i)
            b.texture.level[i] = static_cast<uint8_t>(255u - alpha_bytes[i]);
    } else {
        std::memcpy(b.texture.level.data(), alpha_bytes, count);
    }
    b.textureScale = std::max(0.05f, scale);
    b.textureAngle = angle;
    b.textureDepth = std::clamp(depth, 0.0f, 1.0f);
    return PRISMA_OK;
}

PrismaResult prisma_doc_dynamics_clear(PrismaDocument* doc) {
    if (!doc) return PRISMA_ERR_INVALID_ARG;
    doc->painter.dynamics.clear();
    return PRISMA_OK;
}

PrismaResult prisma_doc_dynamics_add_curve(PrismaDocument* doc,
                                           int32_t dyn_param, int32_t sensor,
                                           const float* xy_pairs, int32_t point_count,
                                           float range) {
    if (!doc || !xy_pairs || point_count < 2) return PRISMA_ERR_INVALID_ARG;
    if (dyn_param < 0 || dyn_param >= static_cast<int32_t>(prisma::DynParam::Count))
        return PRISMA_ERR_OUT_OF_RANGE;
    if (sensor < 0 || sensor > static_cast<int32_t>(prisma::Sensor::Random))
        return PRISMA_ERR_OUT_OF_RANGE;

    doc->painter.dynamics.add(static_cast<prisma::DynParam>(dyn_param),
                              static_cast<prisma::Sensor>(sensor),
                              buildCurve(xy_pairs, point_count),
                              range);
    return PRISMA_OK;
}

PrismaResult prisma_doc_set_pressure_curve(PrismaDocument* doc,
                                           const float* xy_pairs, int32_t point_count) {
    if (!doc) return PRISMA_ERR_INVALID_ARG;
    if (!xy_pairs || point_count < 2) {
        doc->pressureCurve = prisma::Curve{};
        return PRISMA_OK;
    }
    doc->pressureCurve = buildCurve(xy_pairs, point_count);
    return PRISMA_OK;
}

void prisma_stroke_begin(PrismaDocument* doc, float x, float y, float pressure, float time_ms) {
    if (!doc) return;
    if (doc->painter.active())
        doc->painter.finish();
    doc->painter.begin(doc->doc, x, y, applyGlobalPressure(doc, pressure),
                       doc->colorRgba, doc->erase, time_ms);
}

void prisma_stroke_move(PrismaDocument* doc, float x, float y, float pressure, float time_ms) {
    if (!doc) return;
    doc->painter.move(x, y, applyGlobalPressure(doc, pressure), time_ms);
}

void prisma_stroke_move_batch(PrismaDocument* doc, const PrismaStrokeSample* samples, int32_t count) {
    if (!doc || !samples || count <= 0) return;
    doc->painter.beginBatch();
    for (int32_t i = 0; i < count; ++i) {
        doc->painter.move(samples[i].x, samples[i].y,
                          applyGlobalPressure(doc, samples[i].pressure),
                          samples[i].time_ms);
    }
    doc->painter.flushBatch();
}

void prisma_stroke_lift(PrismaDocument* doc) {
    if (!doc) return;
    doc->painter.lift();
}

int32_t prisma_stroke_is_releasing(const PrismaDocument* doc) {
    return (doc && doc->painter.releasing()) ? 1 : 0;
}

void prisma_stroke_finish(PrismaDocument* doc) {
    if (!doc) return;
    doc->painter.finish();
}

void prisma_stroke_end(PrismaDocument* doc) {
    if (!doc) return;
    doc->painter.end();
}

PrismaResult prisma_flood_fill(PrismaDocument* doc, int32_t x, int32_t y,
                               int32_t tolerance, float antialias, uint32_t color_rgba) {
    if (!doc) return PRISMA_ERR_INVALID_ARG;
    if (x < 0 || y < 0 || x >= doc->doc.width() || y >= doc->doc.height()) {
        return PRISMA_ERR_OUT_OF_RANGE;
    }
    doc->doc.ensureHostComposite();
    doc->doc.recomposite();
    prisma::TileGrid<1> region;
    doc->doc.visitComposite([&](const auto& grid) {
        region = prisma::floodFillRegion(grid, x, y, tolerance, antialias);
    });
    if (!region.bounds().empty()) {
        doc->doc.applyFill(doc->doc.activeIndex(), region, color_rgba);
    }
    return PRISMA_OK;
}

PrismaResult prisma_paint_gradient(PrismaDocument* doc, float x0, float y0, float x1, float y1,
                                   const PrismaGradientStop* stops, int32_t stop_count,
                                   int32_t shape, int32_t repeat,
                                   int32_t blend_mode, int32_t color_space,
                                   float opacity, int32_t reverse, int32_t dither) {
    if (!doc || !stops || stop_count < 2) return PRISMA_ERR_INVALID_ARG;
    if (doc->painter.active()) doc->painter.finish();
    const int n = std::min(stop_count, 64);
    std::vector<prisma::Document::GradientStop> nativeStops(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        nativeStops[static_cast<size_t>(i)].position = stops[i].position;
        nativeStops[static_cast<size_t>(i)].rgba = stops[i].color_rgba;
    }
    const auto clampedShape = static_cast<prisma::Document::GradientShape>(std::clamp(shape, 0, 3));
    const auto clampedRepeat = static_cast<prisma::Document::GradientRepeat>(std::clamp(repeat, 0, 2));
    const auto clampedBlend = prisma_native::clampBlend(blend_mode);
    const auto clampedSpace = static_cast<prisma::Document::GradientColorSpace>(std::clamp(color_space, 0, 1));
    return doc->doc.applyGradient(doc->doc.activeIndex(), x0, y0, x1, y1,
                                  nativeStops.data(), n,
                                  clampedShape, clampedRepeat, clampedBlend, clampedSpace,
                                  opacity, reverse != 0, dither != 0)
               ? PRISMA_OK
               : PRISMA_ERR_INVALID_ARG;
}

uint32_t prisma_doc_pick_pixel_rgba(const PrismaDocument* doc, int32_t x, int32_t y) {
    if (!doc) return 0u;
    if (x < 0 || y < 0 || x >= doc->doc.width() || y >= doc->doc.height()) return 0u;
    const_cast<PrismaDocument*>(doc)->doc.ensureHostComposite();
    return doc->doc.compositePixel8(x, y);
}

PrismaResult prisma_doc_set_raster_backend(PrismaDocument* doc, int32_t backend_kind) {
    if (!doc) return PRISMA_ERR_INVALID_ARG;
    if (backend_kind < 0 || backend_kind > 5) return PRISMA_ERR_OUT_OF_RANGE;
    doc->painter.setRasterBackend(static_cast<prisma::RasterBackendKind>(backend_kind));
    return PRISMA_OK;
}

int32_t prisma_doc_get_raster_backend(PrismaDocument* doc) {
    if (!doc) return 1;
    return static_cast<int32_t>(doc->painter.activeRasterBackendKind());
}

int32_t prisma_doc_get_raster_backend_name(PrismaDocument* doc,
                                           char* out_buf, int32_t buf_len) {
    if (!doc) return 0;
    const std::string name = doc->painter.activeRasterDeviceName();
    const int32_t needed = static_cast<int32_t>(name.size());
    if (out_buf && buf_len > 0) {
        const int32_t copyLen = std::min(needed, buf_len - 1);
        if (copyLen > 0) std::memcpy(out_buf, name.data(), static_cast<size_t>(copyLen));
        out_buf[copyLen] = '\0';
    }
    return needed;
}

int32_t prisma_raster_backend_supported(int32_t backend_kind) {
    const auto caps = prisma::RasterBackendRegistry::detectCapabilities();
    switch (static_cast<prisma::RasterBackendKind>(backend_kind)) {
    case prisma::RasterBackendKind::Auto:
    case prisma::RasterBackendKind::Scalar:
        return 1;
    case prisma::RasterBackendKind::Avx2:
        return caps.avx2Supported ? 1 : 0;
    case prisma::RasterBackendKind::VulkanCompute:
        return caps.gpuComputeSupported ? 1 : 0;
    case prisma::RasterBackendKind::D3D11Compute:
        return caps.d3d11ComputeSupported ? 1 : 0;
    case prisma::RasterBackendKind::Sse2:
        return caps.sse2Supported ? 1 : 0;
    }
    return 0;
}

int32_t prisma_selection_has(const PrismaDocument* doc) {
    return (doc && doc->doc.hasSelection()) ? 1 : 0;
}

int32_t prisma_selection_has_active(const PrismaDocument* doc) {
    return (doc && doc->doc.hasActiveSelection()) ? 1 : 0;
}

void prisma_selection_rect(PrismaDocument* doc, int32_t x, int32_t y, int32_t w, int32_t h, int32_t op) {
    if (!doc) return;
    doc->doc.selectRect(x, y, w, h, static_cast<prisma::Document::SelectionOp>(std::clamp(op, 0, 3)));
}

void prisma_selection_lasso(PrismaDocument* doc, const float* xy_points, int32_t point_count, int32_t op) {
    if (!doc) return;
    doc->doc.selectLasso(xy_points, point_count, static_cast<prisma::Document::SelectionOp>(std::clamp(op, 0, 3)));
}

void prisma_selection_preview_rect(PrismaDocument* doc, int32_t x, int32_t y, int32_t w, int32_t h, int32_t op) {
    if (!doc) return;
    doc->doc.setSelectionPreviewRect(x, y, w, h, static_cast<prisma::Document::SelectionOp>(std::clamp(op, 0, 3)));
}

void prisma_selection_preview_lasso(PrismaDocument* doc, const float* xy_points, int32_t point_count, int32_t op) {
    if (!doc) return;
    doc->doc.setSelectionPreviewLasso(xy_points, point_count, static_cast<prisma::Document::SelectionOp>(std::clamp(op, 0, 3)));
}

void prisma_selection_clear_preview(PrismaDocument* doc) {
    if (!doc) return;
    doc->doc.clearSelectionPreview();
}

void prisma_selection_all(PrismaDocument* doc) {
    if (!doc) return;
    doc->doc.selectAll();
}

void prisma_selection_clear(PrismaDocument* doc) {
    if (!doc) return;
    doc->doc.clearSelection();
}

void prisma_selection_invert(PrismaDocument* doc) {
    if (!doc) return;
    doc->doc.invertSelection();
}

void prisma_selection_fill(PrismaDocument* doc, uint32_t color_rgba) {
    if (!doc) return;
    doc->doc.fillSelection(doc->doc.activeIndex(), color_rgba);
}

void prisma_selection_wand(PrismaDocument* doc, int32_t x, int32_t y,
                           int32_t tolerance, int32_t sample_all_layers, int32_t op) {
    if (!doc) return;
    doc->doc.selectMagicWand(x, y, tolerance, sample_all_layers != 0,
                             static_cast<prisma::Document::SelectionOp>(std::clamp(op, 0, 3)));
}

void prisma_selection_expand(PrismaDocument* doc, int32_t delta_px) {
    if (!doc) return;
    doc->doc.expandSelection(delta_px);
}

void prisma_selection_feather(PrismaDocument* doc, int32_t radius_px) {
    if (!doc) return;
    doc->doc.featherSelection(radius_px);
}

int32_t prisma_clipboard_copy(PrismaDocument* doc) {
    return (doc && doc->doc.copySelectionToClipboard()) ? 1 : 0;
}

int32_t prisma_clipboard_cut(PrismaDocument* doc) {
    return (doc && doc->doc.cutSelectionToClipboard()) ? 1 : 0;
}

int32_t prisma_clipboard_paste(PrismaDocument* doc) {
    return (doc && doc->doc.pasteClipboardToNewLayer()) ? 1 : 0;
}

int32_t prisma_clipboard_has_data(void) {
    return prisma::Document::hasClipboardImage() ? 1 : 0;
}

void prisma_liquify_begin(PrismaDocument* doc, int32_t multi_layer) {
    if (!doc) return;
    if (doc->painter.active()) doc->painter.finish();
    doc->doc.beginLiquify(multi_layer != 0);
}

void prisma_liquify_dab(PrismaDocument* doc, float x, float y, float prev_x, float prev_y,
                        float radius, float strength, float hardness,
                        int32_t mode, float pressure) {
    if (!doc) return;
    doc->doc.dabLiquify(x, y, prev_x, prev_y, radius, strength, hardness,
                        static_cast<prisma::Document::LiquifyMode>(std::clamp(mode, 0, 5)),
                        pressure);
}

void prisma_liquify_end(PrismaDocument* doc) {
    if (!doc) return;
    doc->doc.endLiquify();
}

int32_t prisma_transform_begin(PrismaDocument* doc, int32_t* out_bounds_xywh) {
    if (!doc) return 0;
    if (doc->painter.active()) doc->painter.finish();
    return doc->doc.beginTransform(out_bounds_xywh) ? 1 : 0;
}

void prisma_transform_update(PrismaDocument* doc, const float* quad_xy8,
                             int32_t interp_mode, float pivot_x, float pivot_y,
                             int32_t hover_handle) {
    if (!doc || !quad_xy8) return;
    doc->doc.updateTransform(quad_xy8, std::clamp(interp_mode, 0, 2), pivot_x, pivot_y, hover_handle);
}

void prisma_transform_set_overlay(PrismaDocument* doc, const float* quad_xy8,
                                  float pivot_x, float pivot_y, int32_t hover_handle) {
    if (!doc || !quad_xy8) return;
    doc->doc.setTransformOverlay(quad_xy8, pivot_x, pivot_y, hover_handle);
}

void prisma_transform_commit(PrismaDocument* doc) {
    if (!doc) return;
    doc->doc.commitTransform();
}

void prisma_transform_cancel(PrismaDocument* doc) {
    if (!doc) return;
    doc->doc.cancelTransform();
}

int32_t prisma_transform_is_active(const PrismaDocument* doc) {
    return (doc && doc->doc.isTransformActive()) ? 1 : 0;
}

void prisma_magic_fill_begin(PrismaDocument* doc, int32_t lines_from,
                             int32_t tolerance, int32_t gap_closing,
                             int32_t under_lines, int32_t erase_mode,
                             uint32_t color_rgba) {
    if (!doc) return;
    if (doc->painter.active()) doc->painter.finish();
    doc->doc.beginMagicFill(std::clamp(lines_from, 0, 3), tolerance, gap_closing,
                            under_lines != 0, erase_mode != 0, color_rgba);
}

void prisma_magic_fill_dab(PrismaDocument* doc, float x, float y,
                           float prev_x, float prev_y, float radius) {
    if (!doc) return;
    doc->doc.dabMagicFill(x, y, prev_x, prev_y, radius);
}

void prisma_magic_fill_end(PrismaDocument* doc) {
    if (!doc) return;
    doc->doc.endMagicFill();
}

} // extern "C"
