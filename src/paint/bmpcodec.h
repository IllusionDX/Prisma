#ifndef PRISMA_PAINT_BMPCODEC_H
#define PRISMA_PAINT_BMPCODEC_H

#include "paint/rgba8image.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace prisma {

// Reads a BMP file's bytes: the uncompressed depths a BMP stores a picture at (1, 4, 8, 16,
// 24 and 32 bits) and the bitfield masks a 16- or 32-bit one declares. A 32-bit file whose
// pixels carry alpha keeps it; one with none comes back opaque.
bool decodeBmp(const uint8_t *data, size_t len, Rgba8Image &out, std::string &err);

// Writes the picture: 32 bits with an alpha mask when it carries transparency, 24 bits
// otherwise. The resolution goes in as the header's pixels per metre.
std::vector<uint8_t> encodeBmp(const Rgba8Image &image, std::string &err);

} // namespace prisma

#endif // PRISMA_PAINT_BMPCODEC_H
