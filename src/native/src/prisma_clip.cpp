#include "prisma_internal.h"

#include "paint/clip/clipreader.h"
#include "paint/pixelops.h"
#include "paint/psdreader.h"
#include "paint/psdwriter.h"

#include <string>
#include <utility>

// The C enum is the contract with the managed side; the engine's enum owns the values.
static_assert(int(prisma::LayerKind::Raster) == PRISMA_LAYER_RASTER, "LayerKind drift");
static_assert(int(prisma::LayerKind::GradientFill) == PRISMA_LAYER_GRADIENT_FILL, "LayerKind drift");
static_assert(int(prisma::LayerKind::ImageMaterial) == PRISMA_LAYER_IMAGE_MATERIAL, "LayerKind drift");
static_assert(int(prisma::LayerKind::VectorStroke) == PRISMA_LAYER_VECTOR_STROKE, "LayerKind drift");
static_assert(int(prisma::LayerKind::VectorFill) == PRISMA_LAYER_VECTOR_FILL, "LayerKind drift");
static_assert(int(prisma::LayerKind::VectorBalloon) == PRISMA_LAYER_VECTOR_BALLOON, "LayerKind drift");
static_assert(int(prisma::LayerKind::Text) == PRISMA_LAYER_TEXT, "LayerKind drift");
static_assert(int(prisma::LayerKind::Correction) == PRISMA_LAYER_CORRECTION, "LayerKind drift");
static_assert(int(prisma::LayerKind::Paper) == PRISMA_LAYER_PAPER, "LayerKind drift");
static_assert(int(prisma::LayerKind::Folder) == PRISMA_LAYER_FOLDER, "LayerKind drift");
static_assert(int(prisma::LayerKind::Unknown) == PRISMA_LAYER_UNKNOWN, "LayerKind drift");
static_assert(int(prisma::LayerSupport::Full) == PRISMA_LAYER_SUPPORT_FULL, "LayerSupport drift");
static_assert(int(prisma::LayerSupport::Partial) == PRISMA_LAYER_SUPPORT_PARTIAL, "LayerSupport drift");
static_assert(int(prisma::LayerSupport::None) == PRISMA_LAYER_SUPPORT_NONE, "LayerSupport drift");

namespace {

// Copies the reason into the caller's buffer so the interface can show it: the result code
// alone does not say what broke.
PrismaResult failLoad(char* errorBuf, int32_t errorLen, const std::string& message) {
    if (errorBuf != nullptr && errorLen > 0) {
        const size_t copyLen = std::min(message.size(), size_t(errorLen - 1));
        std::memcpy(errorBuf, message.data(), copyLen);
        errorBuf[copyLen] = '\0';
    }
    return PRISMA_ERR_IO;
}

// Paints a raster layer's decoded pixels into its tiles: the image is straight RGBA placed at
// (originX, originY) in document coordinates and the buffer lives at the document's own depth,
// so the visitor runs once and the loop works in that depth's channel type. A transparent
// pixel paints nothing.
void paintImage(prisma::Layer& layer, const prisma::ClipLayer& entry) {
    const prisma::ClipImage& image = entry.image;
    if (image.empty()) return;
    std::visit(
        [&](auto& grid) {
            using Grid = std::decay_t<decltype(grid)>;
            using T = typename Grid::Channel;
            constexpr int BPP = Grid::kChannels;
            for (int y = 0; y < image.height; ++y) {
                const uint8_t* line = image.scanLine(y);
                for (int x = 0; x < image.width; ++x) {
                    const uint8_t* pixel = line + size_t(x) * 4;
                    if (pixel[3] == 0) continue;
                    const uint32_t colour = uint32_t(pixel[0]) | (uint32_t(pixel[1]) << 8)
                                            | (uint32_t(pixel[2]) << 16)
                                            | (uint32_t(pixel[3]) << 24);
                    T ink[BPP - 1] = {};
                    const float alpha = prisma::unpackColor<BPP>(colour, ink);
                    T* target = grid.writeAt(entry.originX + x, entry.originY + y);
                    for (int c = 0; c < BPP - 1; ++c) target[c] = ink[c];
                    target[BPP - 1] = prisma::ChannelOps<T>::fromFloat(alpha);
                }
            }
        },
        layer.pixels.data());
}

} // namespace

extern "C" {

PrismaResult prisma_doc_load_clip(PrismaDocument* doc, const char* path_utf8, char* error_buf,
                                  int32_t error_len) {
    if (doc == nullptr || path_utf8 == nullptr || path_utf8[0] == '\0')
        return failLoad(error_buf, error_len, "no document or no path");

    prisma::ClipImport imported;
    std::string error;
    if (!prisma::ClipReader::read(path_utf8, imported, error))
        return failLoad(error_buf, error_len, error);
    if (error_buf != nullptr && error_len > 0) error_buf[0] = '\0';

    // The file owns the document now: its size, its resolution and its stack, with no history
    // behind it - a document being opened was never edited.
    prisma::Document& document = doc->doc;
    document.reset(imported.width, imported.height, prisma::PixelFormat{}, imported.resolution);
    document.layers().clear();
    for (const prisma::ClipLayer& entry : imported.layers) {
        prisma::Layer layer;
        layer.name = entry.name;
        layer.visible = entry.visible;
        layer.opacity = entry.opacity;
        layer.clipped = entry.clipped;
        layer.blend = entry.blend;
        layer.kind = entry.kind;
        layer.support = entry.support;
        layer.supportNote = entry.note;
        layer.sourceType = uint16_t(entry.type);
        prisma::Layer& added = document.appendLayer(std::move(layer));
        paintImage(added, entry);
    }
    if (document.count() == 0) document.addLayer("Layer 1", 0);
    document.setActiveIndex(document.count() - 1);
    document.clearHistory();
    document.markSaved();
    document.markAllDirty();
    doc->pendingDirty.clear();
    if (!(document.gpuCompositor() && document.gpuCompositor()->hasPresentSurface()))
        document.recomposite();
    return PRISMA_OK;
}

PrismaResult prisma_doc_load_psd(PrismaDocument* doc, const char* path_utf8, char* error_buf,
                                 int32_t error_len) {
    if (doc == nullptr || path_utf8 == nullptr || path_utf8[0] == '\0')
        return failLoad(error_buf, error_len, "no document or no path");

    prisma::PsdImport imported;
    std::string error;
    if (!prisma::PsdReader::read(path_utf8, imported, error))
        return failLoad(error_buf, error_len, error);
    if (error_buf != nullptr && error_len > 0) error_buf[0] = '\0';

    prisma::Document& document = doc->doc;
    document.reset(imported.width, imported.height, prisma::PixelFormat{}, imported.dpi);
    document.layers().clear();

    std::vector<uint64_t> assignedIds(imported.layers.size(), 0);
    for (size_t i = 0; i < imported.layers.size(); ++i) {
        const prisma::PsdLayer& entry = imported.layers[i];
        prisma::Layer layer;
        layer.name = entry.name;
        layer.visible = entry.visible;
        layer.opacity = entry.opacity;
        layer.clipped = entry.clipped;
        layer.blend = entry.blend;
        layer.kind = entry.isFolder ? prisma::LayerKind::Folder : prisma::LayerKind::Raster;
        layer.expanded = entry.expanded;
        layer.support = prisma::LayerSupport::Full;

        prisma::Layer& added = document.appendLayer(std::move(layer));
        assignedIds[i] = added.id;

        if (!entry.isFolder && !entry.rgba.empty() && entry.width > 0 && entry.height > 0) {
            auto* grid = std::get_if<prisma::TileGrid<4, uint8_t>>(&added.pixels.data());
            if (grid) {
                const int x0 = std::max(0, entry.left);
                const int y0 = std::max(0, entry.top);
                const int x1 = std::min(imported.width, entry.left + entry.width);
                const int y1 = std::min(imported.height, entry.top + entry.height);
                for (int y = y0; y < y1; ++y) {
                    const int sy = y - entry.top;
                    const uint8_t* srcRow = entry.rgba.data() + static_cast<size_t>(sy) * entry.width * 4u;
                    for (int x = x0; x < x1; ++x) {
                        const int sx = x - entry.left;
                        const uint8_t* s = srcRow + static_cast<size_t>(sx) * 4u;
                        if (s[3] == 0u) continue;
                        auto& tile = grid->ensureTile(x / prisma::kTileSize, y / prisma::kTileSize);
                        uint8_t* d = tile.data() + prisma::TileGrid<4, uint8_t>::tileOffset(x, y);
                        d[0] = s[0];
                        d[1] = s[1];
                        d[2] = s[2];
                        d[3] = s[3];
                    }
                }
            }
        }
    }

    for (size_t i = 0; i < imported.layers.size() && i < document.layers().size(); ++i) {
        const int pIdx = imported.layers[i].parentIndex;
        if (pIdx >= 0 && static_cast<size_t>(pIdx) < assignedIds.size()) {
            document.layers()[i].parentId = assignedIds[static_cast<size_t>(pIdx)];
        }
    }

    if (document.count() == 0) document.addLayer("Layer 1", 0);
    document.setActiveIndex(document.count() - 1);
    document.clearHistory();
    document.markSaved();
    document.markAllDirty();
    doc->pendingDirty.clear();
    if (!(document.gpuCompositor() && document.gpuCompositor()->hasPresentSurface()))
        document.recomposite();
    return PRISMA_OK;
}

int32_t prisma_layer_get_kind(const PrismaDocument* doc, int32_t index) {
    if (!prisma_native::validLayer(doc, index)) return PRISMA_LAYER_UNKNOWN;
    return int32_t(doc->doc.layers()[size_t(index)].kind);
}

int32_t prisma_layer_get_support(const PrismaDocument* doc, int32_t index) {
    if (!prisma_native::validLayer(doc, index)) return PRISMA_LAYER_SUPPORT_NONE;
    return int32_t(doc->doc.layers()[size_t(index)].support);
}

int32_t prisma_layer_get_support_note(const PrismaDocument* doc, int32_t index, char* out_buf,
                                      int32_t buf_len) {
    if (!prisma_native::validLayer(doc, index)) return 0;
    const std::string& note = doc->doc.layers()[size_t(index)].supportNote;
    const int32_t needed = int32_t(note.size());
    if (out_buf != nullptr && buf_len > 0) {
        const int32_t copyLen = std::min(needed, buf_len - 1);
        std::memcpy(out_buf, note.data(), size_t(copyLen));
        out_buf[copyLen] = '\0';
    }
    return needed;
}

PrismaResult prisma_doc_save_psd(PrismaDocument* doc, const char* path_utf8,
                                 int32_t force_8bit, char* error_buf, int32_t error_len) {
    if (doc == nullptr || path_utf8 == nullptr || path_utf8[0] == '\0')
        return failLoad(error_buf, error_len, "no document or no path");
    if (doc->painter.active()) doc->painter.finish();

    std::string error;
    if (!prisma::PsdWriter::write(doc->doc, path_utf8, force_8bit != 0, error))
        return failLoad(error_buf, error_len, error);
    if (error_buf != nullptr && error_len > 0) error_buf[0] = '\0';
    return PRISMA_OK;
}

} // extern "C"
