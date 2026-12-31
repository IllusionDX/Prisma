#include "prisma_internal.h"
#include "paint/raster/vulkandevice.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

extern "C" BOOL WINAPI DllMain(HINSTANCE, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_DETACH && reserved != nullptr) {
        prisma::markVulkanProcessTerminating();
    }
    return TRUE;
}
#endif

namespace {

// The format an ABI color mode and depth name, or false when they name none the storage can
// take: what a reset or a query hands in is checked here once instead of in each caller.
bool formatFromAbi(int32_t mode, int32_t depth, prisma::PixelFormat& out) {
    if (mode < 0 || mode > int32_t(prisma::ColorMode::CMYK)) return false;
    if (depth < 0 || depth > int32_t(prisma::ChannelDepth::Float)) return false;
    out = prisma::PixelFormat{prisma::ColorMode(mode), prisma::ChannelDepth(depth)};
    return prisma::bufferSupports(out);
}

// Fills a text buffer the way the layer name getters do: the needed length is returned
// whether or not the buffer was large enough, and the copy is always terminated.
int32_t copyText(const char* text, char* out_buf, int32_t buf_len) {
    const int32_t needed = static_cast<int32_t>(std::strlen(text));
    if (out_buf && buf_len > 0) {
        const int32_t copyLen = std::min(needed, buf_len - 1);
        std::memcpy(out_buf, text, static_cast<size_t>(copyLen));
        out_buf[copyLen] = '\0';
    }
    return needed;
}

} // namespace

extern "C" {

uint32_t prisma_abi_version(void) {
    return 1u;
}

void prisma_engine_shutdown(void) {
    prisma::shutdownVulkanComputeEngine();
}

PrismaDocument* prisma_doc_create(int32_t width, int32_t height, double dpi) {
    if (width <= 0 || height <= 0) return nullptr;
    auto* d = new PrismaDocument();
    d->initDefault(width, height, dpi);
    return d;
}

void prisma_doc_destroy(PrismaDocument* doc) {
    delete doc;
}

PrismaResult prisma_doc_reset(PrismaDocument* doc, int32_t width, int32_t height, double dpi) {
    if (!doc || width <= 0 || height <= 0) return PRISMA_ERR_INVALID_ARG;
    doc->initDefault(width, height, dpi);
    return PRISMA_OK;
}

PrismaResult prisma_doc_reset_with_background(PrismaDocument* doc, int32_t width, int32_t height,
                                              double dpi, uint32_t background_rgba) {
    if (!doc || width <= 0 || height <= 0) return PRISMA_ERR_INVALID_ARG;
    doc->initDefault(width, height, dpi, background_rgba);
    return PRISMA_OK;
}

PrismaResult prisma_doc_reset_with_format(PrismaDocument* doc, int32_t width, int32_t height,
                                          double dpi, int32_t mode, int32_t depth,
                                          uint32_t background_rgba) {
    if (!doc || width <= 0 || height <= 0) return PRISMA_ERR_INVALID_ARG;
    prisma::PixelFormat format;
    if (!formatFromAbi(mode, depth, format)) return PRISMA_ERR_UNSUPPORTED;
    doc->initDefault(width, height, dpi, background_rgba, format);
    return PRISMA_OK;
}

PrismaResult prisma_doc_pixel_format(const PrismaDocument* doc, int32_t* out_mode,
                                     int32_t* out_depth) {
    if (!doc) return PRISMA_ERR_INVALID_ARG;
    const prisma::PixelFormat format = doc->doc.pixelFormat();
    if (out_mode) *out_mode = int32_t(format.mode);
    if (out_depth) *out_depth = int32_t(format.depth);
    return PRISMA_OK;
}

int32_t prisma_color_mode_count(void) {
    return 2;
}

const char* prisma_color_mode_name(int32_t mode) {
    if (mode < 0 || mode > int32_t(prisma::ColorMode::CMYK)) return "";
    return prisma::modeName(prisma::ColorMode(mode));
}

const char* prisma_color_mode_id(int32_t mode) {
    if (mode < 0 || mode > int32_t(prisma::ColorMode::CMYK)) return "";
    return prisma::modeId(prisma::ColorMode(mode));
}

int32_t prisma_channel_depth_count(void) {
    return 4;
}

const char* prisma_channel_depth_name(int32_t depth) {
    if (depth < 0 || depth > int32_t(prisma::ChannelDepth::Float)) return "";
    return prisma::depthName(prisma::ChannelDepth(depth));
}

const char* prisma_channel_depth_id(int32_t depth) {
    if (depth < 0 || depth > int32_t(prisma::ChannelDepth::Float)) return "";
    return prisma::depthId(prisma::ChannelDepth(depth));
}

int32_t prisma_pixel_format_supported(int32_t mode, int32_t depth) {
    prisma::PixelFormat format;
    return formatFromAbi(mode, depth, format) ? 1 : 0;
}

int32_t prisma_pixel_format_name(int32_t mode, int32_t depth, char* out_buf, int32_t buf_len) {
    prisma::PixelFormat format;
    if (!formatFromAbi(mode, depth, format)) return copyText("", out_buf, buf_len);
    return copyText(prisma::namesOf(format).name, out_buf, buf_len);
}

int32_t prisma_pixel_format_id(int32_t mode, int32_t depth, char* out_buf, int32_t buf_len) {
    prisma::PixelFormat format;
    if (!formatFromAbi(mode, depth, format)) return copyText("", out_buf, buf_len);
    return copyText(prisma::namesOf(format).id, out_buf, buf_len);
}

int32_t prisma_doc_width(const PrismaDocument* doc) {
    return doc ? doc->doc.width() : 0;
}

int32_t prisma_doc_height(const PrismaDocument* doc) {
    return doc ? doc->doc.height() : 0;
}

double prisma_doc_dpi(const PrismaDocument* doc) {
    return doc ? doc->doc.dpi() : prisma::kDefaultDpi;
}

int32_t prisma_doc_is_modified(const PrismaDocument* doc) {
    return (doc && doc->doc.isModified()) ? 1 : 0;
}

void prisma_doc_mark_saved(PrismaDocument* doc) {
    if (doc) doc->doc.markSaved();
}

int32_t prisma_doc_can_undo(const PrismaDocument* doc) {
    return (doc && doc->doc.canUndo()) ? 1 : 0;
}

int32_t prisma_doc_can_redo(const PrismaDocument* doc) {
    return (doc && doc->doc.canRedo()) ? 1 : 0;
}

void prisma_doc_undo(PrismaDocument* doc) {
    if (!doc) return;
    if (doc->painter.active())
        doc->painter.finish();
    doc->doc.undo();
}

void prisma_doc_redo(PrismaDocument* doc) {
    if (!doc) return;
    if (doc->painter.active())
        doc->painter.finish();
    doc->doc.redo();
}

void prisma_doc_end_edit(PrismaDocument* doc) {
    if (doc) doc->doc.endEdit();
}

uint64_t prisma_doc_history_bytes(const PrismaDocument* doc) {
    return doc ? static_cast<uint64_t>(doc->doc.historyBytes()) : 0ull;
}

uint64_t prisma_doc_get_history_budget(const PrismaDocument* doc) {
    return doc ? static_cast<uint64_t>(doc->doc.historyBudget()) : 0ull;
}

void prisma_doc_set_history_budget(PrismaDocument* doc, uint64_t bytes) {
    if (doc) doc->doc.setHistoryBudget(static_cast<size_t>(bytes));
}

PrismaResult prisma_doc_resize_image(PrismaDocument* doc, int32_t new_w, int32_t new_h,
                                     double new_dpi, int32_t interp, int32_t resample_pixels) {
    if (!doc) return PRISMA_ERR_INVALID_ARG;
    if (doc->painter.active()) doc->painter.finish();
    const auto clamped = static_cast<prisma::Document::ResizeInterpolation>(std::clamp(interp, 0, 3));
    return doc->doc.resizeImage(new_w, new_h, new_dpi, clamped, resample_pixels != 0)
               ? PRISMA_OK
               : PRISMA_ERR_INVALID_ARG;
}

PrismaResult prisma_doc_resize_canvas(PrismaDocument* doc, int32_t new_w, int32_t new_h,
                                      int32_t offset_x, int32_t offset_y) {
    if (!doc) return PRISMA_ERR_INVALID_ARG;
    if (doc->painter.active()) doc->painter.finish();
    return doc->doc.resizeCanvas(new_w, new_h, offset_x, offset_y)
               ? PRISMA_OK
               : PRISMA_ERR_INVALID_ARG;
}

PrismaResult prisma_doc_crop_to_selection(PrismaDocument* doc) {
    if (!doc) return PRISMA_ERR_INVALID_ARG;
    if (doc->painter.active()) doc->painter.finish();
    return doc->doc.cropToSelection() ? PRISMA_OK : PRISMA_ERR_INVALID_ARG;
}

PrismaResult prisma_doc_transform_canvas(PrismaDocument* doc, int32_t op) {
    if (!doc) return PRISMA_ERR_INVALID_ARG;
    if (doc->painter.active()) doc->painter.finish();
    const auto clamped = static_cast<prisma::Document::CanvasTransformOp>(std::clamp(op, 0, 4));
    return doc->doc.transformCanvas(clamped) ? PRISMA_OK : PRISMA_ERR_INVALID_ARG;
}

} // extern "C"
