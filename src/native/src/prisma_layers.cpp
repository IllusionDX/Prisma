#include "prisma_internal.h"

#include <string>

using prisma_native::clampBlend;
using prisma_native::validLayer;

extern "C" {

int32_t prisma_layer_count(const PrismaDocument* doc) {
    return doc ? doc->doc.count() : 0;
}

int32_t prisma_layer_active_index(const PrismaDocument* doc) {
    return doc ? doc->doc.activeIndex() : -1;
}

PrismaResult prisma_layer_set_active_index(PrismaDocument* doc, int32_t index) {
    if (!validLayer(doc, index)) return PRISMA_ERR_OUT_OF_RANGE;
    doc->doc.setActiveIndex(index);
    return PRISMA_OK;
}

int32_t prisma_layer_add(PrismaDocument* doc, const char* name_utf8, int32_t at_index) {
    if (!doc) return -1;
    std::string name = name_utf8 ? std::string(name_utf8) : std::string();
    doc->doc.addLayer(name, at_index);
    return doc->doc.activeIndex();
}

int32_t prisma_layer_add_folder(PrismaDocument* doc, const char* name_utf8, int32_t at_index) {
    if (!doc) return -1;
    std::string name = name_utf8 ? std::string(name_utf8) : std::string();
    doc->doc.addFolder(name, at_index);
    return doc->doc.activeIndex();
}

uint64_t prisma_layer_get_id(const PrismaDocument* doc, int32_t index) {
    if (!validLayer(doc, index)) return 0;
    return doc->doc.layers()[static_cast<size_t>(index)].id;
}

uint64_t prisma_layer_get_parent_id(const PrismaDocument* doc, int32_t index) {
    if (!validLayer(doc, index)) return 0;
    return doc->doc.layers()[static_cast<size_t>(index)].parentId;
}

int32_t prisma_layer_get_depth(const PrismaDocument* doc, int32_t index) {
    if (!validLayer(doc, index)) return 0;
    return doc->doc.layerDepth(index);
}

int32_t prisma_layer_can_clip(const PrismaDocument* doc, int32_t index) {
    if (!validLayer(doc, index)) return 0;
    return doc->doc.canClipLayer(index) ? 1 : 0;
}

int32_t prisma_layer_get_expanded(const PrismaDocument* doc, int32_t index) {
    if (!validLayer(doc, index)) return 1;
    return doc->doc.layers()[static_cast<size_t>(index)].expanded ? 1 : 0;
}

PrismaResult prisma_layer_set_expanded(PrismaDocument* doc, int32_t index, int32_t expanded) {
    if (!validLayer(doc, index)) return PRISMA_ERR_OUT_OF_RANGE;
    doc->doc.setLayerExpanded(index, expanded != 0);
    return PRISMA_OK;
}

PrismaResult prisma_layer_move_to(PrismaDocument* doc, int32_t from_index,
                                  int32_t to_insert_index, uint64_t new_parent_id) {
    if (!validLayer(doc, from_index)) return PRISMA_ERR_OUT_OF_RANGE;
    doc->doc.moveLayerTo(from_index, to_insert_index, new_parent_id);
    return PRISMA_OK;
}

PrismaResult prisma_layer_remove(PrismaDocument* doc, int32_t index) {
    if (!validLayer(doc, index)) return PRISMA_ERR_OUT_OF_RANGE;
    doc->doc.removeLayer(index);
    return PRISMA_OK;
}

PrismaResult prisma_layer_move(PrismaDocument* doc, int32_t from_index, int32_t to_index) {
    if (!validLayer(doc, from_index) || !validLayer(doc, to_index)) return PRISMA_ERR_OUT_OF_RANGE;
    doc->doc.moveLayer(from_index, to_index);
    return PRISMA_OK;
}

PrismaResult prisma_layer_rename(PrismaDocument* doc, int32_t index, const char* name_utf8) {
    if (!validLayer(doc, index) || !name_utf8) return PRISMA_ERR_INVALID_ARG;
    doc->doc.renameLayer(index, name_utf8);
    return PRISMA_OK;
}

int32_t prisma_layer_get_name(const PrismaDocument* doc, int32_t index,
                              char* out_buf, int32_t buf_len) {
    if (!validLayer(doc, index)) return 0;
    const std::string& name = doc->doc.layers()[static_cast<size_t>(index)].name;
    const int32_t needed = static_cast<int32_t>(name.size());
    if (out_buf && buf_len > 0) {
        const int32_t copyLen = std::min(needed, buf_len - 1);
        std::memcpy(out_buf, name.data(), static_cast<size_t>(copyLen));
        out_buf[copyLen] = '\0';
    }
    return needed;
}

int32_t prisma_layer_get_visible(const PrismaDocument* doc, int32_t index) {
    if (!validLayer(doc, index)) return 0;
    return doc->doc.layers()[static_cast<size_t>(index)].visible ? 1 : 0;
}

PrismaResult prisma_layer_set_visible(PrismaDocument* doc, int32_t index, int32_t visible) {
    if (!validLayer(doc, index)) return PRISMA_ERR_OUT_OF_RANGE;
    doc->doc.setLayerVisible(index, visible != 0);
    return PRISMA_OK;
}

float prisma_layer_get_opacity(const PrismaDocument* doc, int32_t index) {
    if (!validLayer(doc, index)) return 0.0f;
    return doc->doc.layers()[static_cast<size_t>(index)].opacity;
}

PrismaResult prisma_layer_set_opacity(PrismaDocument* doc, int32_t index,
                                      float opacity, int32_t mergeable) {
    if (!validLayer(doc, index)) return PRISMA_ERR_OUT_OF_RANGE;
    doc->doc.setLayerOpacity(index, std::clamp(opacity, 0.0f, 1.0f), mergeable != 0);
    return PRISMA_OK;
}

int32_t prisma_layer_get_clipped(const PrismaDocument* doc, int32_t index) {
    if (!validLayer(doc, index)) return 0;
    return doc->doc.layers()[static_cast<size_t>(index)].clipped ? 1 : 0;
}

PrismaResult prisma_layer_set_clipped(PrismaDocument* doc, int32_t index, int32_t clipped) {
    if (!validLayer(doc, index)) return PRISMA_ERR_OUT_OF_RANGE;
    doc->doc.setLayerClipped(index, clipped != 0);
    return PRISMA_OK;
}

int32_t prisma_layer_is_reference(const PrismaDocument* doc, int32_t index) {
    if (!validLayer(doc, index)) return 0;
    return doc->doc.layerReference(index) ? 1 : 0;
}

PrismaResult prisma_layer_set_reference(PrismaDocument* doc, int32_t index, int32_t reference) {
    if (!validLayer(doc, index)) return PRISMA_ERR_OUT_OF_RANGE;
    doc->doc.setLayerReference(index, reference != 0);
    return PRISMA_OK;
}

int32_t prisma_layer_is_locked(const PrismaDocument* doc, int32_t index) {
    if (!validLayer(doc, index)) return 0;
    return doc->doc.layerLocked(index) ? 1 : 0;
}

PrismaResult prisma_layer_set_locked(PrismaDocument* doc, int32_t index, int32_t locked) {
    if (!validLayer(doc, index)) return PRISMA_ERR_OUT_OF_RANGE;
    doc->doc.setLayerLocked(index, locked != 0);
    return PRISMA_OK;
}

int32_t prisma_layer_is_alpha_locked(const PrismaDocument* doc, int32_t index) {
    if (!validLayer(doc, index)) return 0;
    return doc->doc.layerAlphaLock(index) ? 1 : 0;
}

PrismaResult prisma_layer_set_alpha_locked(PrismaDocument* doc, int32_t index, int32_t alpha_locked) {
    if (!validLayer(doc, index)) return PRISMA_ERR_OUT_OF_RANGE;
    doc->doc.setLayerAlphaLock(index, alpha_locked != 0);
    return PRISMA_OK;
}

int32_t prisma_layer_add_correction(PrismaDocument* doc, const PrismaCorrectionParams* params,
                                    const char* name_utf8) {
    if (!doc || !params) return -1;
    prisma::CorrectionParams cp;
    cp.kind = static_cast<prisma::CorrectionKind>(std::clamp(params->kind, 0, 4));
    cp.p0 = params->p0;
    cp.p1 = params->p1;
    cp.p2 = params->p2;
    cp.p3 = params->p3;
    cp.p4 = params->p4;
    std::string name = name_utf8 ? std::string(name_utf8) : std::string();
    return doc->doc.addCorrectionLayer(cp.kind, cp, name);
}

PrismaResult prisma_layer_get_correction(const PrismaDocument* doc, int32_t index,
                                         PrismaCorrectionParams* out_params) {
    if (!validLayer(doc, index) || !out_params) return PRISMA_ERR_INVALID_ARG;
    const prisma::CorrectionParams cp = doc->doc.layerCorrectionParams(index);
    out_params->kind = static_cast<int32_t>(cp.kind);
    out_params->p0 = cp.p0;
    out_params->p1 = cp.p1;
    out_params->p2 = cp.p2;
    out_params->p3 = cp.p3;
    out_params->p4 = cp.p4;
    return PRISMA_OK;
}

PrismaResult prisma_layer_set_correction(PrismaDocument* doc, int32_t index,
                                         const PrismaCorrectionParams* params, int32_t record_undo) {
    if (!validLayer(doc, index) || !params) return PRISMA_ERR_INVALID_ARG;
    prisma::CorrectionParams cp;
    cp.kind = static_cast<prisma::CorrectionKind>(std::clamp(params->kind, 0, 4));
    cp.p0 = params->p0;
    cp.p1 = params->p1;
    cp.p2 = params->p2;
    cp.p3 = params->p3;
    cp.p4 = params->p4;
    doc->doc.setLayerCorrectionParams(index, cp, record_undo != 0);
    return PRISMA_OK;
}

PrismaResult prisma_filter_gaussian_blur_begin(PrismaDocument* doc) {
    if (!doc) return PRISMA_ERR_INVALID_ARG;
    if (doc->painter.active()) doc->painter.finish();
    return doc->doc.beginGaussianBlur() ? PRISMA_OK : PRISMA_ERR_INVALID_ARG;
}

PrismaResult prisma_filter_gaussian_blur_preview(PrismaDocument* doc, float radius_px) {
    if (!doc) return PRISMA_ERR_INVALID_ARG;
    doc->doc.previewGaussianBlur(radius_px);
    return PRISMA_OK;
}

PrismaResult prisma_filter_gaussian_blur_commit(PrismaDocument* doc) {
    if (!doc) return PRISMA_ERR_INVALID_ARG;
    doc->doc.commitGaussianBlur();
    return PRISMA_OK;
}

PrismaResult prisma_filter_gaussian_blur_cancel(PrismaDocument* doc) {
    if (!doc) return PRISMA_ERR_INVALID_ARG;
    doc->doc.cancelGaussianBlur();
    return PRISMA_OK;
}

int32_t prisma_layer_duplicate(PrismaDocument* doc, int32_t index) {
    if (!validLayer(doc, index)) return -1;
    return doc->doc.duplicateLayer(index);
}

int32_t prisma_layer_can_merge_down(const PrismaDocument* doc, int32_t index) {
    if (!validLayer(doc, index)) return 0;
    return doc->doc.canMergeDown(index) ? 1 : 0;
}

PrismaResult prisma_layer_merge_down(PrismaDocument* doc, int32_t index) {
    if (!validLayer(doc, index)) return PRISMA_ERR_OUT_OF_RANGE;
    return doc->doc.mergeDown(index) ? PRISMA_OK : PRISMA_ERR_INVALID_ARG;
}

PrismaResult prisma_layer_merge_visible(PrismaDocument* doc) {
    if (!doc) return PRISMA_ERR_INVALID_ARG;
    return doc->doc.mergeVisible() ? PRISMA_OK : PRISMA_ERR_INVALID_ARG;
}

PrismaResult prisma_layer_flatten(PrismaDocument* doc) {
    if (!doc) return PRISMA_ERR_INVALID_ARG;
    return doc->doc.flattenImage() ? PRISMA_OK : PRISMA_ERR_INVALID_ARG;
}

int32_t prisma_layer_has_mask(const PrismaDocument* doc, int32_t index) {
    if (!validLayer(doc, index)) return 0;
    return doc->doc.layerHasMask(index) ? 1 : 0;
}

int32_t prisma_layer_mask_enabled(const PrismaDocument* doc, int32_t index) {
    if (!validLayer(doc, index)) return 1;
    return doc->doc.layerMaskEnabled(index) ? 1 : 0;
}

PrismaResult prisma_layer_set_mask_enabled(PrismaDocument* doc, int32_t index, int32_t enabled) {
    if (!validLayer(doc, index)) return PRISMA_ERR_OUT_OF_RANGE;
    doc->doc.setLayerMaskEnabled(index, enabled != 0);
    return PRISMA_OK;
}

int32_t prisma_layer_editing_mask(const PrismaDocument* doc, int32_t index) {
    if (!validLayer(doc, index)) return 0;
    return doc->doc.layerEditingMask(index) ? 1 : 0;
}

PrismaResult prisma_layer_set_editing_mask(PrismaDocument* doc, int32_t index, int32_t editing) {
    if (!validLayer(doc, index)) return PRISMA_ERR_OUT_OF_RANGE;
    doc->doc.setLayerEditingMask(index, editing != 0);
    return PRISMA_OK;
}

PrismaResult prisma_layer_create_mask(PrismaDocument* doc, int32_t index, int32_t hide_all) {
    if (!validLayer(doc, index)) return PRISMA_ERR_OUT_OF_RANGE;
    return doc->doc.createLayerMask(index, hide_all != 0) ? PRISMA_OK : PRISMA_ERR_INVALID_ARG;
}

PrismaResult prisma_layer_delete_mask(PrismaDocument* doc, int32_t index) {
    if (!validLayer(doc, index)) return PRISMA_ERR_OUT_OF_RANGE;
    return doc->doc.deleteLayerMask(index) ? PRISMA_OK : PRISMA_ERR_INVALID_ARG;
}

PrismaResult prisma_layer_apply_mask(PrismaDocument* doc, int32_t index) {
    if (!validLayer(doc, index)) return PRISMA_ERR_OUT_OF_RANGE;
    return doc->doc.applyLayerMask(index) ? PRISMA_OK : PRISMA_ERR_INVALID_ARG;
}

PrismaResult prisma_layer_invert_mask(PrismaDocument* doc, int32_t index) {
    if (!validLayer(doc, index)) return PRISMA_ERR_OUT_OF_RANGE;
    return doc->doc.invertLayerMask(index) ? PRISMA_OK : PRISMA_ERR_INVALID_ARG;
}

PrismaResult prisma_layer_mask_thumbnail(const PrismaDocument* doc, int32_t index, int32_t width,
                                         int32_t height, uint8_t* out_rgba) {
    if (!validLayer(doc, index) || !out_rgba) return PRISMA_ERR_INVALID_ARG;
    if (width <= 0 || height <= 0 || width > 512 || height > 512) return PRISMA_ERR_INVALID_ARG;
    const prisma::Layer& layer = doc->doc.layers()[static_cast<size_t>(index)];
    if (!layer.hasMask) return PRISMA_ERR_INVALID_ARG;
    const int docW = doc->doc.width();
    const int docH = doc->doc.height();

    std::visit(
        [&](const auto& maskGrid) {
            using MT = typename std::decay_t<decltype(maskGrid)>::Channel;
            for (int ty = 0; ty < height; ++ty) {
                const int sy0 = static_cast<int>(static_cast<int64_t>(ty) * docH / height);
                int sy1 = static_cast<int>(static_cast<int64_t>(ty + 1) * docH / height);
                if (sy1 <= sy0) sy1 = sy0 + 1;
                const int stepY = std::max(1, (sy1 - sy0 + 7) / 8);
                for (int tx = 0; tx < width; ++tx) {
                    const int sx0 = static_cast<int>(static_cast<int64_t>(tx) * docW / width);
                    int sx1 = static_cast<int>(static_cast<int64_t>(tx + 1) * docW / width);
                    if (sx1 <= sx0) sx1 = sx0 + 1;
                    const int stepX = std::max(1, (sx1 - sx0 + 7) / 8);

                    float sum = 0.0f;
                    uint32_t samples = 0;
                    for (int sy = sy0; sy < sy1; sy += stepY) {
                        const int tileY = sy >> prisma::kTileShift;
                        const int row = sy & prisma::kTileMask;
                        for (int sx = sx0; sx < sx1; sx += stepX) {
                            const auto* tile = maskGrid.tile(sx >> prisma::kTileShift, tileY);
                            const float v = tile
                                ? prisma::ChannelOps<MT>::toFloat(
                                      (*tile)[static_cast<size_t>(row) * prisma::kTileSize + (sx & prisma::kTileMask)])
                                : layer.maskDefault;
                            sum += v;
                            ++samples;
                        }
                    }
                    const float avg = samples > 0 ? (sum / static_cast<float>(samples)) : layer.maskDefault;
                    const uint8_t gray = static_cast<uint8_t>(std::clamp(avg * 255.0f + 0.5f, 0.0f, 255.0f));
                    uint8_t* out = out_rgba + (static_cast<size_t>(ty) * width + tx) * 4;
                    out[0] = gray;
                    out[1] = gray;
                    out[2] = gray;
                    out[3] = 255u;
                }
            }
        },
        layer.mask.data());
    return PRISMA_OK;
}

int32_t prisma_layer_get_blend(const PrismaDocument* doc, int32_t index) {
    if (!validLayer(doc, index)) return 0;
    return static_cast<int32_t>(doc->doc.layers()[static_cast<size_t>(index)].blend);
}

PrismaResult prisma_layer_set_blend(PrismaDocument* doc, int32_t index, int32_t blend_mode) {
    if (!validLayer(doc, index)) return PRISMA_ERR_OUT_OF_RANGE;
    doc->doc.setLayerBlend(index, clampBlend(blend_mode));
    return PRISMA_OK;
}

PrismaResult prisma_layer_fill_rgba(PrismaDocument* doc, int32_t index, uint32_t color_rgba) {
    if (!validLayer(doc, index)) return PRISMA_ERR_OUT_OF_RANGE;
    doc->fillLayerSolid(index, color_rgba);
    return PRISMA_OK;
}

namespace {

// A thumbnail pixel averages an even grid of samples inside its source rectangle: enough to
// keep a line thinner than a thumbnail pixel from vanishing, and a cost that depends on the
// thumbnail instead of on the canvas. Eight samples per axis cap a pixel at 64 reads.
constexpr int kThumbnailSamples = 8;

inline uint8_t thumbnailByte(float v) {
    if (v <= 0.0f) return 0;
    if (v >= 1.0f) return 255;
    return static_cast<uint8_t>(v * 255.0f + 0.5f);
}

} // namespace

PrismaResult prisma_layer_thumbnail(const PrismaDocument* doc, int32_t index, int32_t width,
                                    int32_t height, uint8_t* out_rgba) {
    if (!validLayer(doc, index) || !out_rgba) return PRISMA_ERR_INVALID_ARG;
    if (width <= 0 || height <= 0 || width > 512 || height > 512) return PRISMA_ERR_INVALID_ARG;
    const prisma::Layer& layer = doc->doc.layers()[static_cast<size_t>(index)];
    const int docW = doc->doc.width();
    const int docH = doc->doc.height();

    std::visit(
        [&](const auto& grid) {
            using Grid = std::decay_t<decltype(grid)>;
            using T = typename Grid::Channel;
            constexpr int BPP = Grid::kChannels;

            for (int ty = 0; ty < height; ++ty) {
                const int sy0 = static_cast<int>(static_cast<int64_t>(ty) * docH / height);
                int sy1 = static_cast<int>(static_cast<int64_t>(ty + 1) * docH / height);
                if (sy1 <= sy0) sy1 = sy0 + 1;
                const int stepY = std::max(1, (sy1 - sy0 + kThumbnailSamples - 1) / kThumbnailSamples);
                for (int tx = 0; tx < width; ++tx) {
                    const int sx0 = static_cast<int>(static_cast<int64_t>(tx) * docW / width);
                    int sx1 = static_cast<int>(static_cast<int64_t>(tx + 1) * docW / width);
                    if (sx1 <= sx0) sx1 = sx0 + 1;
                    const int stepX = std::max(1, (sx1 - sx0 + kThumbnailSamples - 1) / kThumbnailSamples);

                    float acc[3] = {0.0f, 0.0f, 0.0f};   // colour, premultiplied by the alpha
                    float sumAlpha = 0.0f;
                    int samples = 0;
                    for (int sy = sy0; sy < sy1; sy += stepY) {
                        const int tileY = sy >> prisma::kTileShift;
                        const int row = sy & prisma::kTileMask;
                        for (int sx = sx0; sx < sx1; sx += stepX) {
                            ++samples;
                            const typename Grid::Tile* tile =
                                grid.tile(sx >> prisma::kTileShift, tileY);
                            if (!tile) continue;
                            const T* p = tile->data() +
                                         (static_cast<size_t>(row) * prisma::kTileSize +
                                          (sx & prisma::kTileMask)) * BPP;
                            float color[BPP - 1] = {};
                            float alpha = 0.0f;
                            prisma::loadPixel<BPP, T>(p, color, alpha);
                            float rgb[3] = {0.0f, 0.0f, 0.0f};
                            if constexpr (BPP == 5) {
                                prisma::cmykToRgb(color, rgb);
                            } else {
                                rgb[0] = color[0];
                                rgb[1] = color[1];
                                rgb[2] = color[2];
                            }
                            acc[0] += rgb[0] * alpha;
                            acc[1] += rgb[1] * alpha;
                            acc[2] += rgb[2] * alpha;
                            sumAlpha += alpha;
                        }
                    }

                    uint8_t* out = out_rgba + (static_cast<size_t>(ty) * width + tx) * 4;
                    if (sumAlpha > 0.0f) {
                        out[0] = thumbnailByte(acc[0] / sumAlpha);
                        out[1] = thumbnailByte(acc[1] / sumAlpha);
                        out[2] = thumbnailByte(acc[2] / sumAlpha);
                        out[3] = thumbnailByte(samples > 0 ? sumAlpha / samples : 0.0f);
                    } else {
                        out[0] = out[1] = out[2] = out[3] = 0;
                    }
                }
            }
        },
        layer.pixels.data());
    return PRISMA_OK;
}

int32_t prisma_blend_mode_count(void) {
    return prisma::kBlendModeCount;
}

const char* prisma_blend_mode_name(int32_t blend_mode) {
    return prisma::blendModeName(clampBlend(blend_mode));
}

} // extern "C"
