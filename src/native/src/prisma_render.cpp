#include "prisma_internal.h"
#include "paint/raster/vulkancompositor.h"

#include <variant>

namespace {

inline void straightRgbaToPremulBgra(uint8_t r, uint8_t g, uint8_t b, uint8_t a, uint8_t* dst) {
    if (a == 255) {
        dst[0] = b;
        dst[1] = g;
        dst[2] = r;
        dst[3] = 255;
    } else if (a == 0) {
        dst[0] = dst[1] = dst[2] = dst[3] = 0;
    } else {
        dst[0] = static_cast<uint8_t>((b * a + 127) / 255);
        dst[1] = static_cast<uint8_t>((g * a + 127) / 255);
        dst[2] = static_cast<uint8_t>((r * a + 127) / 255);
        dst[3] = a;
    }
}

template <bool PremulBgra>
PrismaResult readCompositeImpl(PrismaDocument* d,
                               int32_t x, int32_t y, int32_t width, int32_t height,
                               uint8_t* outBuf, int32_t outStride) {
    if (!d || !outBuf || width <= 0 || height <= 0 || outStride < width * 4) {
        return PRISMA_ERR_INVALID_ARG;
    }

    if (!d->doc.willUseGpuCompositorForPreview()) {
        d->painter.syncMaskToHost();
    }
    d->doc.ensureHostComposite();
    d->doc.recomposite();
    d->collectDirty();

    const int docW = d->doc.width();
    const int docH = d->doc.height();
    const auto* rgba8 = std::get_if<prisma::TileGrid<4, uint8_t>>(&d->doc.composite().data());

    for (int32_t row = 0; row < height; ++row) {
        uint8_t* dstRow = outBuf + static_cast<size_t>(row) * static_cast<size_t>(outStride);
        const int py = y + row;
        if (py < 0 || py >= docH) {
            std::memset(dstRow, 0, static_cast<size_t>(width) * 4);
            continue;
        }

        if (rgba8) {
            const int ty = prisma::tileOf(py);
            const size_t tileRowOffset = static_cast<size_t>(py & prisma::kTileMask) * prisma::kTileSize;
            int32_t col = 0;
            while (col < width) {
                const int px = x + col;
                if (px < 0 || px >= docW) {
                    std::memset(dstRow + static_cast<size_t>(col) * 4, 0, 4);
                    ++col;
                    continue;
                }

                const int run = std::min({width - col,
                                          prisma::kTileSize - (px & prisma::kTileMask),
                                          docW - px});
                const auto* tile = rgba8->tile(prisma::tileOf(px), ty);
                uint8_t* dst = dstRow + static_cast<size_t>(col) * 4;
                if (!tile) {
                    std::memset(dst, 0, static_cast<size_t>(run) * 4);
                } else {
                    const uint8_t* src = tile->data() +
                                         (tileRowOffset + static_cast<size_t>(px & prisma::kTileMask)) * 4;
                    if constexpr (!PremulBgra) {
                        std::memcpy(dst, src, static_cast<size_t>(run) * 4);
                    } else {
                        for (int i = 0; i < run; ++i) {
                            straightRgbaToPremulBgra(src[i * 4 + 0], src[i * 4 + 1],
                                                     src[i * 4 + 2], src[i * 4 + 3],
                                                     dst + i * 4);
                        }
                    }
                }
                col += run;
            }
        } else {
            for (int32_t col = 0; col < width; ++col) {
                const int px = x + col;
                uint8_t* dst = dstRow + static_cast<size_t>(col) * 4;
                if (px < 0 || px >= docW) {
                    dst[0] = dst[1] = dst[2] = dst[3] = 0;
                    continue;
                }
                const uint32_t rgba = d->doc.compositePixel8(px, py);
                const uint8_t r = static_cast<uint8_t>(rgba & 0xFFu);
                const uint8_t g = static_cast<uint8_t>((rgba >> 8) & 0xFFu);
                const uint8_t b = static_cast<uint8_t>((rgba >> 16) & 0xFFu);
                const uint8_t a = static_cast<uint8_t>((rgba >> 24) & 0xFFu);
                if constexpr (PremulBgra) {
                    straightRgbaToPremulBgra(r, g, b, a, dst);
                } else {
                    dst[0] = r;
                    dst[1] = g;
                    dst[2] = b;
                    dst[3] = a;
                }
            }
        }
    }
    return PRISMA_OK;
}

} // namespace

namespace prisma_native {

PrismaResult readCompositeRect(PrismaDocument* d,
                               int32_t x, int32_t y, int32_t width, int32_t height,
                               uint8_t* outBuf, int32_t outStride,
                               bool premulBgra) {
    return premulBgra ? readCompositeImpl<true>(d, x, y, width, height, outBuf, outStride)
                      : readCompositeImpl<false>(d, x, y, width, height, outBuf, outStride);
}

} // namespace prisma_native

extern "C" {

void prisma_doc_recomposite(PrismaDocument* doc) {
    if (!doc) return;
    if (!doc->doc.willUseGpuCompositorForPreview()) {
        doc->painter.syncMaskToHost();
    }
    doc->doc.recomposite();
    doc->collectDirty();
}

int32_t prisma_doc_take_dirty_rects(PrismaDocument* doc,
                                    PrismaDirtyRect* out_rects,
                                    int32_t max_rects) {
    if (!doc) return 0;
    if (!doc->doc.willUseGpuCompositorForPreview()) {
        doc->painter.syncMaskToHost();
    }
    doc->doc.recomposite();
    doc->collectDirty();

    const int32_t total = static_cast<int32_t>(doc->pendingDirty.size());
    if (!out_rects || max_rects <= 0) {
        return total;
    }

    const int32_t count = std::min(total, max_rects);
    const int docW = doc->doc.width();
    const int docH = doc->doc.height();
    int32_t written = 0;

    for (int32_t i = 0; i < count; ++i) {
        const auto& c = doc->pendingDirty[static_cast<size_t>(i)];
        const int x0 = std::max(0, c.x * prisma::kTileSize);
        const int y0 = std::max(0, c.y * prisma::kTileSize);
        const int x1 = std::min(docW, (c.x + 1) * prisma::kTileSize);
        const int y1 = std::min(docH, (c.y + 1) * prisma::kTileSize);
        if (x1 > x0 && y1 > y0) {
            out_rects[written++] = PrismaDirtyRect{x0, y0, x1 - x0, y1 - y0};
        }
    }

    doc->pendingDirty.erase(doc->pendingDirty.begin(), doc->pendingDirty.begin() + count);
    return written;
}

PrismaResult prisma_doc_read_rgba8(PrismaDocument* doc,
                                   int32_t x, int32_t y, int32_t width, int32_t height,
                                   uint8_t* out_buf, int32_t out_stride_bytes) {
    return prisma_native::readCompositeRect(doc, x, y, width, height, out_buf, out_stride_bytes, false);
}

PrismaResult prisma_doc_read_bgra8_premul(PrismaDocument* doc,
                                          int32_t x, int32_t y, int32_t width, int32_t height,
                                          uint8_t* out_buf, int32_t out_stride_bytes) {
    return prisma_native::readCompositeRect(doc, x, y, width, height, out_buf, out_stride_bytes, true);
}

int32_t prisma_gpu_present_supported(void) {
    return prisma::VulkanLayerCompositor::supportsDirectPresent() ? 1 : 0;
}

PrismaResult prisma_doc_gpu_present_acquire_slot(PrismaDocument* doc,
                                                 int32_t slot_index,
                                                 PrismaGpuPresentInfo* out_info) {
    if (!doc || !out_info) return PRISMA_ERR_INVALID_ARG;
    std::memset(out_info, 0, sizeof(*out_info));
    prisma::GpuPresentSurfaceInfo info{};
    if (!doc->doc.ensureGpuPresentSurface(info, slot_index)) {
        return PRISMA_ERR_UNSUPPORTED;
    }
    out_info->handle_kind = static_cast<int32_t>(info.handleKind);
    out_info->width = info.width;
    out_info->height = info.height;
    out_info->vk_image_layout = info.vkImageLayout;
    out_info->is_dedicated = info.isDedicatedAllocation ? 1 : 0;
    out_info->memory_size = info.memorySize;
    out_info->image_handle = info.imageHandle;
    out_info->render_complete_sem = info.renderCompleteSem;
    out_info->present_done_sem = info.presentDoneSem;
    std::memcpy(out_info->device_uuid, info.deviceUuid, sizeof(out_info->device_uuid));
    return PRISMA_OK;
}

PrismaResult prisma_doc_gpu_present_acquire(PrismaDocument* doc,
                                            PrismaGpuPresentInfo* out_info) {
    return prisma_doc_gpu_present_acquire_slot(doc, 0, out_info);
}

PrismaResult prisma_doc_gpu_present_flush_slot(PrismaDocument* doc,
                                               int32_t slot_index,
                                               int32_t wait_for_present_done,
                                               int32_t* out_presented_tiles) {
    if (!doc) return PRISMA_ERR_INVALID_ARG;
    if (!doc->doc.willUseGpuCompositorForPreview()) {
        doc->painter.syncMaskToHost();
    }
    int presented = 0;
    if (!doc->doc.recompositeToGpuPresentSurface(wait_for_present_done != 0, &presented, slot_index)) {
        return PRISMA_ERR_UNSUPPORTED;
    }
    doc->collectDirty();
    doc->pendingDirty.clear();
    if (out_presented_tiles) *out_presented_tiles = presented;
    return PRISMA_OK;
}

PrismaResult prisma_doc_gpu_present_flush(PrismaDocument* doc,
                                          int32_t wait_for_present_done,
                                          int32_t* out_presented_tiles) {
    return prisma_doc_gpu_present_flush_slot(doc, 0, wait_for_present_done, out_presented_tiles);
}

void prisma_doc_gpu_present_release(PrismaDocument* doc) {
    if (doc) doc->doc.releaseGpuPresentSurface();
}

} // extern "C"
