#ifndef PRISMA_PAINT_XBMCODEC_H
#define PRISMA_PAINT_XBMCODEC_H

#include "paint/rgba8image.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace prisma {

// An X bitmap is a C source file with the size in two lines and the pixels in a byte array,
// one bit a pixel, least significant bit first and black where the bit is set. It holds no
// color and no transparency.
bool decodeXbm(const char *text, size_t len, Rgba8Image &out, std::string &err);

std::vector<uint8_t> encodeXbm(const Rgba8Image &image, const char *name, std::string &err);

} // namespace prisma

#endif // PRISMA_PAINT_XBMCODEC_H
