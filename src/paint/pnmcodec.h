#ifndef PRISMA_PAINT_PNMCODEC_H
#define PRISMA_PAINT_PNMCODEC_H

#include "paint/rgba8image.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace prisma {

// The three Netpbm formats: black and white (PBM), gray (PGM) and color (PPM). All six
// spellings are read, the plain ones written with ASCII numbers and the raw ones with the
// bytes; the binary spellings are what a save writes.
enum class PnmKind { Pbm, Pgm, Ppm };

bool decodePnm(const uint8_t *data, size_t len, Rgba8Image &out, std::string &err);

std::vector<uint8_t> encodePnm(const Rgba8Image &image, PnmKind kind, std::string &err);

} // namespace prisma

#endif // PRISMA_PAINT_PNMCODEC_H
