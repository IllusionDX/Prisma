#ifndef PRISMA_PAINT_XPMCODEC_H
#define PRISMA_PAINT_XPMCODEC_H

#include "paint/rgba8image.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace prisma {

// An X pixmap is a C source file: the dimensions and the palette as quoted strings, then one
// string per row with a palette key a pixel. A key whose color is `None` is transparency;
// anything else is a `#` color (three, six or twelve hex digits) or a common color name.
bool decodeXpm(const char *text, size_t len, Rgba8Image &out, std::string &err);

// Writes the picture with a palette of at most 256 entries; transparency rides as `None`.
std::vector<uint8_t> encodeXpm(const Rgba8Image &image, const char *name, std::string &err);

} // namespace prisma

#endif // PRISMA_PAINT_XPMCODEC_H
