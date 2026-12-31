#ifndef PRISMA_PAINT_TIPFILE_H
#define PRISMA_PAINT_TIPFILE_H

#include "paint/tipmask.h"

#include <cstddef>
#include <cstdint>

namespace prisma {

// A GIMP brush (.gbr), read into the shape the engine stamps: version 2, a gray or
// RGBA bitmap with the brush's own name and spacing in its header. False when the
// bytes are not one, or are a version this does not read.
bool readGimpBrush(const uint8_t *data, size_t size, TipMask &out);

// A GIMP image hose (.gih): a text header and a series of brushes concatenated. The
// first brush is the one taken; a hose that cycles several is a feature of its own.
bool readGimpHose(const uint8_t *data, size_t size, TipMask &out);

} // namespace prisma

#endif // PRISMA_PAINT_TIPFILE_H
