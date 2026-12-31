#ifndef PRISMA_PAINT_CLIP_CLIPREADER_H
#define PRISMA_PAINT_CLIP_CLIPREADER_H

#include "paint/blend.h"
#include "paint/clip/clipraster.h"
#include "paint/layer.h"

#include <cstdint>
#include <string>
#include <vector>

namespace prisma {

// One layer of the file, resolved to the document model's terms plus what the reader found out
// about it: what kind it is, how much of it this build reproduces, and what is missing.
struct ClipLayer {
    int64_t mainId = 0;
    int parentIndex = -1;         // index of enclosing folder in ClipImport::layers, or -1 at root
    std::string name;
    int type = 0;                 // the file's LayerType word, as stored
    bool visible = true;
    float opacity = 1.0f;
    BlendMode blend = BlendMode::Normal;
    bool clipped = false;
    LayerKind kind = LayerKind::Unknown;
    LayerSupport support = LayerSupport::None;
    std::string note;
    // A raster layer's pixels, read from its render offscreen, placed at (originX, originY) in
    // document coordinates; empty for every other kind and for a layer with nothing painted.
    ClipImage image;
    int originX = 0;
    int originY = 0;
};

// What opening a document has to say about the layers it could not take whole.
struct ClipImportReport {
    int layers = 0;
    int full = 0;
    int partial = 0;
    int unsupported = 0;
    // One line per layer that is not Full: "Name: note".
    std::vector<std::string> notes;
};

// The reader's result: the canvas and the layer stack bottom-most first, with a folder placed
// after its own children (its chain runs upward, like the stack).
struct ClipImport {
    int width = 0;
    int height = 0;
    double resolution = 72.0;
    std::string version;          // ProjectInternalVersion, as stored
    std::vector<ClipLayer> layers;
    ClipImportReport report;
};

// Reads a .clip file: the CSFCHUNK container, the embedded database, the layer tree and the
// pixels of its raster layers. The reader classifies every layer and says what this build can
// honour of it - it reads the pixels, it does not draw them.
class ClipReader {
public:
    static bool read(const std::string& path, ClipImport& out, std::string& error);
};

} // namespace prisma

#endif // PRISMA_PAINT_CLIP_CLIPREADER_H
