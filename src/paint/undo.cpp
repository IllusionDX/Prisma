#include "paint/undo.h"

#include <algorithm>
#include <utility>

namespace prisma {

namespace {

// The clamp an erase at `index` leaves behind: the layer below becomes active,
// or the one that took its place.
int activeAfterErase(int index, size_t count)
{
    if (count == 0)
        return 0;
    return std::clamp(index - 1, 0, (int)count - 1);
}

// A structural edit, applied to the stack it was recorded against.
void applyLayerEdit(std::vector<Layer>& layers, int& active, LayerEdit& edit)
{
    switch (edit.kind) {
    case LayerEdit::Kind::None:
        return;

    case LayerEdit::Kind::Add:
    case LayerEdit::Kind::Remove:
        // The layer (or folder subtree) is either in the record or in the stack, and the
        // edit moves it to the other side.
        if (edit.held) {
            if (!edit.subtree.empty()) {
                const int n = static_cast<int>(edit.subtree.size());
                layers.insert(layers.begin() + edit.index,
                              std::make_move_iterator(edit.subtree.begin()),
                              std::make_move_iterator(edit.subtree.end()));
                edit.subtree.clear();
                edit.count = n;
                edit.held = false;
                active = edit.index + n - 1; // head of the restored subtree (the folder)
            } else {
                layers.insert(layers.begin() + edit.index, std::move(edit.layer));
                edit.layer = Layer{};
                edit.count = 1;
                edit.held = false;
                active = edit.index;
            }
        } else {
            const int n = std::max(1, edit.count);
            if (n > 1) {
                edit.subtree.clear();
                edit.subtree.reserve(static_cast<size_t>(n));
                for (int k = 0; k < n; ++k)
                    edit.subtree.push_back(std::move(layers[static_cast<size_t>(edit.index + k)]));
                layers.erase(layers.begin() + edit.index, layers.begin() + edit.index + n);
            } else {
                edit.layer = std::move(layers[static_cast<size_t>(edit.index)]);
                layers.erase(layers.begin() + edit.index);
            }
            edit.held = true;
            active = activeAfterErase(edit.index, layers.size());
        }
        return;

    case LayerEdit::Kind::Move:
        // Move a single layer or contiguous folder subtree back from `edit.to` to `edit.index`,
        // swapping its root's `parentId` so undo and redo are symmetric.
        {
            const int n = std::max(1, edit.count);
            if (edit.index != edit.to) {
                std::vector<Layer> moved;
                moved.reserve(static_cast<size_t>(n));
                for (int k = 0; k < n; ++k)
                    moved.push_back(std::move(layers[static_cast<size_t>(edit.to + k)]));
                layers.erase(layers.begin() + edit.to, layers.begin() + edit.to + n);
                layers.insert(layers.begin() + edit.index,
                              std::make_move_iterator(moved.begin()),
                              std::make_move_iterator(moved.end()));
            }
            const int head = edit.index + n - 1;
            if (head >= 0 && head < static_cast<int>(layers.size())) {
                std::swap(layers[static_cast<size_t>(head)].parentId, edit.parentId);
                std::swap(layers[static_cast<size_t>(head)].clipped, edit.clipped);
            }
            std::swap(edit.index, edit.to);
            active = edit.to + n - 1; // keep the moved layer/folder active
        }
        return;

    case LayerEdit::Kind::Visible:
        std::swap(layers[edit.index].visible, edit.visible);
        return;

    case LayerEdit::Kind::Opacity:
        std::swap(layers[edit.index].opacity, edit.opacity);
        return;

    case LayerEdit::Kind::Clip:
        std::swap(layers[edit.index].clipped, edit.clipped);
        return;

    case LayerEdit::Kind::Blend:
        std::swap(layers[edit.index].blend, edit.blend);
        return;

    case LayerEdit::Kind::Rename:
        std::swap(layers[edit.index].name, edit.name);
        return;

    case LayerEdit::Kind::Lock:
        std::swap(layers[edit.index].locked, edit.locked);
        return;

    case LayerEdit::Kind::AlphaLock:
        std::swap(layers[edit.index].alphaLock, edit.alphaLock);
        return;

    case LayerEdit::Kind::Correction:
        std::swap(layers[edit.index].correction, edit.correction);
        return;
    }
}

} // namespace

void swapTile(PixelBuffer& buffer, TileState& state)
{
    std::visit(
        [&](auto& grid) {
            using Grid = std::decay_t<decltype(grid)>;
            using Tile = typename Grid::Tile;
            using Held = TypedTile<Grid::kChannels, typename Grid::Channel>;

            const int tx = keyTileX(state.key), ty = keyTileY(state.key);
            Tile* live = grid.tile(tx, ty);
            // A record is always taken from the document it is applied to, so the
            // two agree on the depth; a mismatch leaves the payload unread rather
            // than throwing out of an undo.
            Held* held = state.present ? std::get_if<Held>(&state.pixels) : nullptr;
            if (live && held) {
                std::swap(*live, held->pixels);
            } else if (live) {                  // the document has it, the record does not
                state.pixels = Held{std::move(*live)};
                grid.dropTile(tx, ty);
                state.present = true;
            } else if (held) {                  // the record has it, the document does not
                grid.tiles()[state.key] = std::move(held->pixels);
                state.pixels = Held{};
                state.present = false;
            }
            // Neither has it: nothing to do.
        },
        buffer.data());
}

void swapMaskTile(MaskBuffer& buffer, MaskTileState& state)
{
    std::visit(
        [&](auto& grid) {
            using Grid = std::decay_t<decltype(grid)>;
            using Tile = typename Grid::Tile;
            using Held = TypedTile<1, typename Grid::Channel>;

            const int tx = keyTileX(state.key);
            const int ty = keyTileY(state.key);
            Tile* live = grid.tile(tx, ty);
            Held* held = state.present ? std::get_if<Held>(&state.pixels) : nullptr;
            if (live && held) {
                std::swap(*live, held->pixels);
            } else if (live) {
                state.pixels = Held{std::move(*live)};
                grid.dropTile(tx, ty);
                state.present = true;
            } else if (held) {
                grid.tiles()[state.key] = std::move(held->pixels);
                state.pixels = Held{};
                state.present = false;
            }
        },
        buffer.data());
}

void applyEdit(std::vector<Layer>& layers, int& active, Step& step)
{
    if (LayerEdit* edit = std::get_if<LayerEdit>(&step)) {
        applyLayerEdit(layers, active, *edit);
        return;
    }
    if (StackReplaceEdit* stack = std::get_if<StackReplaceEdit>(&step)) {
        std::swap(layers, stack->layers);
        std::swap(active, stack->active);
        return;
    }
    if (CanvasGeometryEdit* geo = std::get_if<CanvasGeometryEdit>(&step)) {
        std::swap(layers, geo->layers);
        std::swap(active, geo->active);
        return;
    }
    if (MaskTileEdit* maskEdit = std::get_if<MaskTileEdit>(&step)) {
        if (maskEdit->layer < 0 || maskEdit->layer >= (int)layers.size()) return;
        for (MaskTileState& tile : maskEdit->tiles)
            swapMaskTile(layers[maskEdit->layer].mask, tile);
        return;
    }
    if (MultiTileEdit* multi = std::get_if<MultiTileEdit>(&step)) {
        for (TileEdit& edit : multi->edits) {
            if (edit.layer < 0 || edit.layer >= (int)layers.size()) continue;
            for (TileState& tile : edit.tiles)
                swapTile(layers[edit.layer].pixels, tile);
        }
        return;
    }
    // A pixel edit does not move layers around, so `active` is left alone.
    TileEdit& edit = std::get<TileEdit>(step);
    if (edit.layer < 0 || edit.layer >= (int)layers.size()) return;
    for (TileState& tile : edit.tiles)
        swapTile(layers[edit.layer].pixels, tile);
}

} // namespace prisma
