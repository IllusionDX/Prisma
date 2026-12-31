#ifndef PRISMA_PAINT_UNDO_H
#define PRISMA_PAINT_UNDO_H

#include "paint/layer.h"
#include "paint/pixelbuffer.h"
#include "paint/tilegrid.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <variant>
#include <vector>

namespace prisma {

// The history is measured in bytes, not in steps. A step that removed a painted
// layer holds megabytes, and dropping ten steps that cost nothing frees nothing.
// This is the default; the Performance page is what sets the budget a run uses.
constexpr size_t kHistoryBudgetBytes = 256u << 20;

// One structural change to the layer stack, kept so that applying it again
// reverses it. Every kind is a swap between what the record holds and what the
// document holds, so undo and redo are the same call and there is no second path
// to get wrong: the record always ends up holding the state the document just
// left, ready to be applied again.
struct LayerEdit {
    enum class Kind { None, Add, Remove, Move, Visible, Opacity, Rename, Clip, Blend, Lock, AlphaLock, Correction };

    Kind kind = Kind::None;
    int index = 0;              // start index of the layer or subtree
    int count = 1;              // number of contiguous layers (1 for a layer, >1 for a folder subtree)
    int to = 0;                 // Move: destination start index in the state on screen
    uint64_t parentId = 0;      // Move: previous parentId of the moved root layer
    bool held = false;          // Add / Remove: whether the record holds the layer(s)
    Layer layer;                // single-layer payload (kept for compatibility)
    std::vector<Layer> subtree; // multi-layer payload when removing/adding a folder with descendants
    // Add the value the document had, which is what applying the edit puts back.
    bool visible = false;
    float opacity = 1.0f;
    bool clipped = false;
    bool locked = false;
    bool alphaLock = false;
    CorrectionParams correction;
    BlendMode blend = BlendMode::Normal;
    std::string name;
};

// What the record is keeping alive, for the budget above.
inline size_t heldBytes(const LayerEdit& edit)
{
    if (!edit.held) return 0;
    size_t total = layerBytes(edit.layer);
    for (const Layer& l : edit.subtree)
        total += layerBytes(l);
    return total;
}

// One tile of a layer as an edit found it. "It was not there" is a state of its
// own: a tile the layer did not have before the edit has to go back to not being
// there, which is not the same as a tile full of zeroes, because that one the layer
// would be paying for.
struct TileState {
    uint64_t key = 0;
    bool present = false;
    PixelTile pixels;            // empty when !present
};

// The pixels one edit touched, on one layer, taken before it wrote them. The set
// is exact rather than a rectangle: the coverage a stroke or a fill applies is the
// set of tiles it can change, and the tiles it cannot change are not its business.
struct TileEdit {
    int layer = 0;
    std::vector<TileState> tiles;
};

// Atomic multi-layer pixel edit (e.g. Multi-Layer Liquify): one Ctrl+Z undoes every
// affected layer together.
struct MultiTileEdit {
    std::vector<TileEdit> edits;
};

// One tile of a layer mask before an edit, at the document's channel depth.
struct MaskTileState {
    uint64_t key = 0;
    bool present = false;
    MaskTile pixels;
};

// Atomic pixel edit on a layer's mask.
struct MaskTileEdit {
    int layer = 0;
    std::vector<MaskTileState> tiles;
};

// Atomic full-stack swap (e.g. Merge Down, Merge Visible, Flatten Image):
// one Ctrl+Z restores the exact previous layer hierarchy, pixels, flags and active index.
struct StackReplaceEdit {
    std::vector<Layer> layers;
    int active = 0;
};

// Atomic full-canvas geometry + stack swap (Resize Image, Resize Canvas, Crop,
// Rotate/Flip Canvas): one Ctrl+Z restores dimensions, DPI, and every layer & mask.
struct CanvasGeometryEdit {
    int width = 0;
    int height = 0;
    double dpi = 300.0;
    std::vector<Layer> layers;
    int active = 0;
};

// One step of history. A structural edit and a pixel edit share the stack, which is
// what lets one undo walk back through both in the order they happened.
using Step = std::variant<LayerEdit, TileEdit, MultiTileEdit, StackReplaceEdit, MaskTileEdit, CanvasGeometryEdit>;

// What a step is keeping alive, for the budget above.
inline size_t heldBytes(const Step& step)
{
    if (const LayerEdit* edit = std::get_if<LayerEdit>(&step))
        return heldBytes(*edit);
    if (const StackReplaceEdit* stack = std::get_if<StackReplaceEdit>(&step)) {
        size_t total = 0;
        for (const Layer& l : stack->layers)
            total += layerBytes(l);
        return total;
    }
    if (const CanvasGeometryEdit* geo = std::get_if<CanvasGeometryEdit>(&step)) {
        size_t total = 0;
        for (const Layer& l : geo->layers)
            total += layerBytes(l);
        return total;
    }
    if (const MaskTileEdit* maskEdit = std::get_if<MaskTileEdit>(&step)) {
        size_t total = 0;
        for (const MaskTileState& tile : maskEdit->tiles)
            if (tile.present)
                total += maskTileBytes(tile.pixels);
        return total;
    }
    if (const MultiTileEdit* multi = std::get_if<MultiTileEdit>(&step)) {
        size_t total = 0;
        for (const TileEdit& sub : multi->edits)
            for (const TileState& tile : sub.tiles)
                if (tile.present)
                    total += tileBytes(tile.pixels);
        return total;
    }
    size_t total = 0;
    for (const TileState& tile : std::get<TileEdit>(step).tiles)
        if (tile.present)
            total += tileBytes(tile.pixels);
    return total;
}

// The swap that makes a pixel edit reversible: the record and the document exchange
// what they hold, whichever of the two is the empty one. Both are stored at the
// document's format, so the tile travels as the depth it was taken from.
void swapTile(PixelBuffer& grid, TileState& state);
void swapMaskTile(MaskBuffer& grid, MaskTileState& state);

// Applies an edit in either direction: undo runs it once, redo runs it again.
//
// It is called with the layer stack of the state on screen, and it leaves that
// stack in the state the edit's record was holding. The layer indices a record
// refers to are therefore always valid: a step is only ever applied when the
// stack is exactly as it was just after that step, which the LIFO order
// guarantees. `active` follows the layer the edit moved, clamped into range.
void applyEdit(std::vector<Layer>& layers, int& active, Step& step);

} // namespace prisma

#endif // PRISMA_PAINT_UNDO_H
