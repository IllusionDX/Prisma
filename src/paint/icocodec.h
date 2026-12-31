#ifndef PRISMA_PAINT_ICOCODEC_H
#define PRISMA_PAINT_ICOCODEC_H

#include "paint/rgba8image.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace prisma {

// Reads an icon or a cursor: the largest image the file holds, which is where its detail is.
// An entry stored as a PNG comes through the PNG codec; one stored as a DIB is read here,
// with its palette, its bitfield masks and the AND mask that says what is see-through.
bool decodeIco(const uint8_t *data, size_t len, Rgba8Image &out, std::string &err);

// Writes a single-image icon (or cursor, for the `.cur` name): the picture stored as a PNG
// inside the icon, which is the form every reader has understood since Vista. An icon holds
// at most 256 by 256 pixels, so anything larger is refused rather than scaled here.
std::vector<uint8_t> encodeIco(const Rgba8Image &image, bool cursor, std::string &err);

} // namespace prisma

#endif // PRISMA_PAINT_ICOCODEC_H
