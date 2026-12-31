#ifndef PRISMA_PAINT_JXLCODEC_H
#define PRISMA_PAINT_JXLCODEC_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace prisma {

// A picture out of a JPEG XL file, in the depth the file itself stores: straight
// alpha and 8 or 16 bits per channel. Deliberately not a QImage: this is a codec, and
// the rest of paint/ knows nothing about Qt, so the Qt side wraps the buffer when it
// hands it to the document.
struct JxlImage {
    int width = 0;
    int height = 0;
    int bytesPerChannel = 1;      // 1, 2 or 4
    // A floating-point sample rather than a whole number, which is what a 16F or a 32F
    // document stores and what a JPEG XL file can hold without converting it.
    bool floating = false;
    // Whether the samples carry an alpha channel: four of them per pixel when they
    // do, three when they do not, and this goes both ways. A file that stores no alpha
    // is decoded with three channels rather than with an opaque fourth that this codec
    // invented, and only a file that asks for an alpha channel is given one.
    bool alpha = true;
    std::vector<uint8_t> samples;
    // The ICC profile the file carries, empty when it carries none: libjxl can also invent
    // one out of the color encoding it stores, and either way it is what the pixels mean.
    std::vector<uint8_t> profile;
};

// True when the buffer is JPEG XL. The library's own signature check rather than a look
// at the file name: it covers both the container and a bare codestream.
bool isJxl(const uint8_t *data, size_t len);

// Decodes the first frame of a JPEG XL image at the depth the file is at. Handles
// whatever the file stores - 8 or 16 bit, gray or color, with or without alpha - and
// asks the decoder for the same depth the file has, so a 16-bit file becomes a 16-bit
// document rather than being flattened on the way in. Color values come through as
// they are stored, the way the PNG and JPEG paths in Qt leave them.
bool decodeJxl(const uint8_t *data, size_t len, JxlImage &out, std::string &err);

// Lossless JPEG XL, so a save and an open again is byte-exact.
std::vector<uint8_t> encodeJxlLossless(const JxlImage &image, std::string &err);

} // namespace prisma

#endif // PRISMA_PAINT_JXLCODEC_H
