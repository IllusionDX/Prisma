#ifndef PRISMA_PAINT_FILL_H
#define PRISMA_PAINT_FILL_H

#include "paint/tilegrid.h"

namespace prisma {

// Scanline flood fill. The region is found in `sample` - the composite, which is
// what the user sees - and comes back as coverage: 255 inside it, and part covered
// on the pixels it cuts diagonally, so a fill does not creep over the line it
// stopped against. `tolerance` is the allowed per-channel distance in the
// interface's 8-bit units, and the sample carries the depth, so the same 4 means
// the same distance on a 16-bit document as on an 8-bit one.
//
// Coverage rather than painted pixels, which is where this parts from the
// reference: the caller commits it through the document, and committing it there is
// what records the tiles it changes and makes the fill undoable like a stroke.
template <int BPP, typename T>
TileGrid<1> floodFillRegion(const TileGrid<BPP, T>& sample, int x, int y, int tolerance = 0,
                            float antialias = 0.0f);

} // namespace prisma

#endif // PRISMA_PAINT_FILL_H
