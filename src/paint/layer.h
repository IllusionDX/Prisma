#ifndef PRISMA_PAINT_LAYER_H
#define PRISMA_PAINT_LAYER_H

#include "paint/blend.h"
#include "paint/pixelbuffer.h"
#include "paint/pixelformat.h"
#include "paint/tilegrid.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace prisma {

// What a layer is, as opposed to what it holds: the file stores a kind word per row
// (LayerType) and the reader turns it into this, which is what decides who draws the layer.
enum class LayerKind : uint8_t {
    Raster,        // pixels, the common case
    GradientFill,  // a gradient's coverage: the pixels are an alpha plane, not a colour
    ImageMaterial, // a placed, repeated texture
    VectorStroke,  // a vector object list of strokes
    VectorFill,    // a vector object list of fills
    VectorBalloon, // vector balloons, with the text runs they carry
    Text,          // a text run laid out in its box
    Correction,    // a filter that acts on what is under it
    Paper,         // the blank page
    Folder,        // a grouping row: no content of its own
    Unknown,       // a kind this build does not know (the raw word is in sourceType)
};

// How much of a layer this build reproduces, which the reader fills in when it knows the
// kind and the layer's own properties: the interface says what is missing instead of
// pretending the stack is complete.
enum class LayerSupport : uint8_t {
    Full,    // drawn the way the product draws it
    Partial, // drawn, with the gaps named in supportNote
    None,    // left out of the render, for the reason in supportNote
};

// Non-destructive tonal correction layer parameters (CSP / Photoshop style).
enum class CorrectionKind : uint8_t {
    None = 0,
    HueSaturation = 1,      // p0=hue(-180..180), p1=sat(-100..100), p2=lum(-100..100)
    BrightnessContrast = 2, // p0=brightness(-100..100), p1=contrast(-100..100)
    Levels = 3,             // p0=inBlack(0..1), p1=gamma(0.1..5), p2=inWhite(0..1), p3=outBlack(0..1), p4=outWhite(0..1)
    Invert = 4              // Reverse Gradient (invert RGB)
};

struct CorrectionParams {
    CorrectionKind kind = CorrectionKind::None;
    float p0 = 0.0f;
    float p1 = 0.0f;
    float p2 = 0.0f;
    float p3 = 0.0f;
    float p4 = 1.0f;
};

// One entry in the stack: sparse tiles, so a clean layer costs nothing, plus the
// things the compositor reads besides the pixels. The pixels carry the
// document's format, whichever depth that is.
struct Layer {
    uint64_t id = 0;
    // Parent folder id (0 = top-level root). In Document::layers_ (bottom-to-top), a folder
    // sits directly above a contiguous range of all its descendants.
    uint64_t parentId = 0;
    std::string name;
    PixelBuffer pixels;
    bool visible = true;
    // UI fold state for LayerKind::Folder (does not affect compositing or undo history).
    bool expanded = true;
    float opacity = 1.0f;
    // Clip to layer below: this layer only shows where the one under it does.
    bool clipped = false;
    // Reference layer flag: used by Anti-overflow ("Do not cross lines of reference layer").
    bool reference = false;
    // Lock layer flag: prevents pixel edits, fills, transforms, and destructive merges.
    bool locked = false;
    // Lock transparent pixels (Alpha Lock): preserves existing per-pixel alpha on edits.
    bool alphaLock = false;
    // Non-destructive correction parameters when kind == LayerKind::Correction.
    CorrectionParams correction;
    // Layer mask (Photoshop / CSP style): sparse single-channel mask matching document depth
    // (8-bit, 16-bit, Half float, or 32-bit float; 1.0 = visible, 0.0 = hidden).
    bool hasMask = false;
    bool maskEnabled = true;
    bool editingMask = false;
    float maskDefault = 1.0f;
    MaskBuffer mask;
    // How it meets everything under it.
    BlendMode blend = BlendMode::Normal;
    // What the layer is. A layer made here is a plain raster one.
    LayerKind kind = LayerKind::Raster;
    LayerSupport support = LayerSupport::Full;
    // Why the support is not Full, in words the interface can show as they are.
    std::string supportNote;
    // The file's own kind word, kept as read; 0 on a layer made here.
    uint16_t sourceType = 0;

    // Monotonic content revisions bumped strictly when pixel or mask data changes
    // (untouched by visibility, opacity, blend, clip, or stack reorder).
    uint64_t pixelRevision = 1;
    uint64_t maskRevision = 1;

    bool isFolder() const { return kind == LayerKind::Folder; }
};

// What a layer's pixels cost. The history is measured in bytes rather than in
// steps, because ten edits that removed a painted layer and ten that removed an
// empty one are not comparable, and only the ones that hold pixels can be worth
// discarding. A deeper document costs more per tile, and this is where that is
// counted.
inline size_t layerBytes(const Layer& layer)
{
    size_t bytes = layer.pixels.tileCount() * layer.pixels.bytesPerTile();
    if (layer.hasMask)
        bytes += layer.mask.tileCount() * layer.mask.bytesPerTile();
    return bytes;
}

} // namespace prisma

#endif // PRISMA_PAINT_LAYER_H
