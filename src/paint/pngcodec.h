#ifndef PRISMA_PAINT_PNGCODEC_H
#define PRISMA_PAINT_PNGCODEC_H

#include "paint/metadata.h"

#include <cstdint>
#include <string>
#include <vector>

namespace prisma {

// A picture out of a PNG file, at the depth the file stores: color only, because PNG has
// no inks, and straight alpha, which is what the tiles hold. Three samples per pixel when
// the file carries no alpha and four when it does, at one byte each or at two.
//
// Deliberately not a QImage: this is a codec, and the rest of paint/ knows nothing about
// Qt, so the Qt side wraps the buffer when it hands it to the document.
struct PngImage {
    int width = 0;
    int height = 0;
    int bytesPerChannel = 1;          // 1 or 2: 8 or 16 bits per channel
    bool alpha = true;                // four samples per pixel when it does, three when not
    double dpi = 0.0;                 // 0 when the file does not say
    std::vector<uint8_t> samples;     // row by row, r, g, b and a in that order
    // What the file says its numbers mean, when it says it: the ICC profile out of its
    // iCCP chunk. Empty when it carries none, and a file that only names sRGB in its sRGB
    // chunk leaves it empty too - sRGB is what a file without a profile is taken to be,
    // so there is nothing to say.
    std::vector<uint8_t> profile;
};

// What a save asks for. The compression is zlib's own level, 0 (stored) to 9 (the most),
// which is the number the control shows: libpng sets the level itself, so there is no
// quality to turn around the way Qt's writer makes you - and no setCompression that
// quietly does nothing.
//
// An indexed file is one whose pixels are indices into a palette of at most 256 colors,
// which is what makes a picture of flat colors small. A picture with more colors than
// that is reduced to fit, so the file it writes is always a palette one; the palette is
// exact when the picture already has few enough colors. It needs eight-bit samples: a
// palette holds eight bits a channel, so a deeper picture has nowhere to put them.
struct PngOptions {
    int compression = 6;
    bool interlaced = false;
    bool indexed = false;
    double dpi = 0.0;                 // what goes in the pHYs chunk, 0 to leave it out
    // The ICC profile to write into the file, which is where what the numbers mean travels.
    // Empty writes no profile at all, which is a real choice: some programs and browsers
    // mishandle a profile better left out.
    std::vector<uint8_t> profile;
    // Who made it, when the save says to say. Empty metadata writes nothing.
    Metadata metadata;
};

// Writes the picture, and hands back the file's bytes. An empty vector means it could not
// be written, and `err` says why.
std::vector<uint8_t> encodePng(const PngImage &image, const PngOptions &options,
                               std::string &err);

// Reads one. Every kind a PNG can be is read - grayscale, palette, color, with or without
// alpha, one bit a sample or sixteen, interlaced or not - and what comes back is always
// color at eight or sixteen bits with the alpha the file has, which is the shape the
// document stores. A file it cannot read says so rather than half-reading it.
//
// The file is handed over as bytes rather than as a path, the way the rest of the codecs
// here are, and because libpng is given callbacks to read them from.
bool decodePng(const uint8_t *data, size_t len, PngImage &out, std::string &err);

} // namespace prisma

#endif // PRISMA_PAINT_PNGCODEC_H
