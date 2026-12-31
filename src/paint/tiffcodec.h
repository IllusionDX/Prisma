#ifndef PRISMA_PAINT_TIFFCODEC_H
#define PRISMA_PAINT_TIFFCODEC_H

#include "paint/metadata.h"

#include <cstdint>
#include <string>
#include <vector>

namespace prisma {

// A picture out of a TIFF file, in the depth the file stores and in the mode it was
// written in: straight alpha, and inks rather than color when the file holds inks.
//
// Three samples per pixel is color without alpha, four is color with it or inks
// without, and five is inks with it - which is what `cmyk` and `alpha` say between
// them. The samples are whole numbers at one or two bytes each, or IEEE floating point
// at two (a half) or four (a float), which is what `floating` says. Deliberately not a
// QImage: this is a codec, and the rest of paint/ knows nothing about Qt, so the Qt
// side wraps the buffer when it hands it to the document.
struct TiffImage {
    int width = 0;
    int height = 0;
    int bytesPerChannel = 1;          // 1 or 2 whole, 2 or 4 floating
    bool floating = false;            // IEEE samples rather than whole numbers
    bool alpha = true;
    bool cmyk = false;
    double dpi = 0.0;                 // 0 when the file does not say
    std::vector<uint8_t> samples;
    // The ICC profile the file carries in its tag for one, empty when it carries none: what
    // the numbers mean, which travels with the file rather than being assumed.
    std::vector<uint8_t> profile;
    // Who made it, when a save says so. Empty writes no metadata.
    Metadata metadata;
};

// The compressions this offers: the ones that come with the library, with nothing
// behind them.
enum class TiffCompression { None, Lzw, PackBits };

// Reads the first image of a TIFF file. Color and inks, 8 and 16 bits of whole numbers
// or 16 and 32 bits of floating point, with or without alpha, compressed or not; a file
// it cannot read says so rather than half-reading it. libtiff is given the file itself,
// because a TIFF is a file and the library reads it a strip at a time. The name is in
// the local encoding, which is what the library takes; the Qt side hands it over with
// QFile::encodeName.
bool decodeTiff(const char *path, TiffImage &out, std::string &err);

// Writes one, losslessly, with the compression the caller chose. The resolution goes in
// as the file's own, so a picture meant for paper keeps the size it was meant to be
// printed at, and floating point is written as IEEE samples, which is how a TIFF of one
// stays the picture it was rather than landing on whole numbers.
bool encodeTiff(const char *path, const TiffImage &image, TiffCompression compression,
                std::string &err);

} // namespace prisma

#endif // PRISMA_PAINT_TIFFCODEC_H
