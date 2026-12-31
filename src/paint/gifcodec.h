#ifndef PRISMA_PAINT_GIFCODEC_H
#define PRISMA_PAINT_GIFCODEC_H

#include "paint/rgba8image.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace prisma {

// Reads the first frame of a GIF at the logical screen's size, with the frame's own
// transparency. The palette may be global or local, the pixels interlaced or not; the frames
// after the first are not read, because a document here is one picture.
bool decodeGif(const uint8_t *data, size_t len, Rgba8Image &out, std::string &err);

} // namespace prisma

#endif // PRISMA_PAINT_GIFCODEC_H
