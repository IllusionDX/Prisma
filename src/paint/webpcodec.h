#ifndef PRISMA_PAINT_WEBPCODEC_H
#define PRISMA_PAINT_WEBPCODEC_H

#include "paint/metadata.h"

#include <cstdint>
#include <string>
#include <vector>

namespace prisma {

// A decoded or encodable 8-bit straight-alpha WebP image (RGB or RGBA).
struct WebpImage {
    int width = 0;
    int height = 0;
    bool alpha = true;            // 4 bytes/pixel RGBA when true, 3 bytes/pixel RGB when false
    std::vector<uint8_t> samples; // row-by-row straight R, G, B (, A)
    std::vector<uint8_t> profile; // ICC profile from ICCP chunk, if present
};

struct WebpOptions {
    int quality = 90;             // 0..100 (lossy quality; ignored when lossless is true)
    bool lossless = false;        // VP8L exact lossless encoding
    std::vector<uint8_t> profile; // optional ICC profile written into ICCP chunk
    Metadata metadata;            // optional XMP metadata written into XMP chunk
};

bool decodeWebp(const uint8_t* data, size_t len, WebpImage& out, std::string& err);
std::vector<uint8_t> encodeWebp(const WebpImage& image, const WebpOptions& options, std::string& err);

} // namespace prisma

#endif // PRISMA_PAINT_WEBPCODEC_H
