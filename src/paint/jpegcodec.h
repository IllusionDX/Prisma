#ifndef PRISMA_PAINT_JPEGCODEC_H
#define PRISMA_PAINT_JPEGCODEC_H

#include "paint/metadata.h"

#include <cstdint>
#include <string>
#include <vector>

namespace prisma {

// A picture out of a JPEG file: color or inks, one byte per channel and no alpha, which
// is what the format is. Deliberately not a QImage: this is a codec, and the rest of
// paint/ knows nothing about Qt.
struct JpegImage {
    int width = 0;
    int height = 0;
    bool cmyk = false;
    double dpi = 0.0;
    std::vector<uint8_t> samples;     // r, g, b or c, m, y, k, row by row
    // The ICC profile the file carries in its APP2 markers, empty when it carries none. A
    // profile bigger than one marker is split across several, and this is the whole of it
    // put back together.
    std::vector<uint8_t> profile;
};

// How much the color is subsampled. Less of it keeps more color detail and costs more
// bytes: a quarter is what a camera writes, and full is what a picture with sharp color
// edges wants.
enum class JpegSubsampling { Full, Half, Quarter };   // 4:4:4, 4:2:2, 4:2:0

struct JpegOptions {
    int quality = 90;                     // the usual 0..100 reading, 100 the best
    bool progressive = false;
    bool optimized = false;               // huffman tables written for this picture
    JpegSubsampling subsampling = JpegSubsampling::Quarter;
    double dpi = 0.0;
    // The ICC profile to write in the file's APP2 markers, split across as many as it needs.
    // Empty writes none, which is what a file for something that mishandles profiles wants.
    std::vector<uint8_t> profile;
    // Who made it, when the save says to say. Empty writes no metadata.
    Metadata metadata;
};

// Reads a JPEG, whether it holds color or inks: a CMYK one stays ink rather than being
// turned into color on the way in, which is what Qt does with them. An empty picture and a
// message means it could not be read.
bool decodeJpeg(const uint8_t *data, size_t len, JpegImage &out, std::string &err);

// Writes one, lossily, with the options the export dialog asks for. Inks go out as a CMYK
// JPEG, which is the only way a document of inks keeps them in a lossy file.
std::vector<uint8_t> encodeJpeg(const JpegImage &image, const JpegOptions &options,
                                std::string &err);

} // namespace prisma

#endif // PRISMA_PAINT_JPEGCODEC_H
