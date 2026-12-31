#ifndef PRISMA_PAINT_PSDREADER_H
#define PRISMA_PAINT_PSDREADER_H

#include "paint/blend.h"
#include "paint/layer.h"

#include <cstdint>
#include <string>
#include <vector>

namespace prisma {

class Document;

struct PsdLayer {
    std::string name;
    int left = 0;
    int top = 0;
    int width = 0;
    int height = 0;
    bool visible = true;
    bool clipped = false;
    bool isFolder = false;
    bool expanded = true;
    bool isDivider = false;     // lsct type 3 (bounding section divider)
    float opacity = 1.0f;
    BlendMode blend = BlendMode::Normal;
    int parentIndex = -1;       // index into PsdImport::layers of parent folder, or -1 for root
    // Straight RGBA8 pixels (width * height * 4), empty for folders / empty layers.
    std::vector<uint8_t> rgba;
};

struct PsdImport {
    int width = 0;
    int height = 0;
    double dpi = 72.0;
    std::vector<PsdLayer> layers; // bottom-to-top, folders sit above their descendants (matching Document)
};

class PsdReader {
public:
    static bool read(const std::string& pathUtf8, PsdImport& out, std::string& error);
    // Fast multi-threaded direct import: decodes PSD/PSB layers in parallel straight into
    // Document's sparse 64x64 TileGrid layers without allocating flat RGBA buffers.
    static bool readIntoDocument(const std::string& pathUtf8, Document& doc, std::string& error);
};

} // namespace prisma

#endif // PRISMA_PAINT_PSDREADER_H
