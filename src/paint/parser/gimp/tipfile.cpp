#include "paint/parser/gimp/tipfile.h"

namespace prisma {

namespace {

// The GIMP formats write their numbers big-endian.
uint32_t be32(const uint8_t *p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

// The magic a version 2 brush header carries: "GIMP".
constexpr uint32_t kGimpMagic = 0x47494d50u;

} // namespace

bool readGimpBrush(const uint8_t *data, size_t size, TipMask &out)
{
    // The version 2 header: header_size, version, width, height, bytes per pixel,
    // magic, spacing, then the name up to header_size, then the pixels. Version 1 is
    // shaped differently and deprecated, so it is not read.
    if (!data || size < 28) return false;
    const uint32_t headerSize = be32(data);
    const uint32_t version = be32(data + 4);
    if (version < 2) return false;
    const uint32_t width = be32(data + 8);
    const uint32_t height = be32(data + 12);
    const uint32_t bpp = be32(data + 16);
    if (be32(data + 20) != kGimpMagic) return false;
    if (width == 0 || height == 0 || (bpp != 1 && bpp != 4)) return false;

    const size_t offset = headerSize;
    const size_t need = size_t(width) * size_t(height) * size_t(bpp);
    if (offset < 28 || offset + need > size) return false;

    out.width = int(width);
    out.height = int(height);
    out.alpha.resize(size_t(width) * size_t(height));
    const uint8_t *src = data + offset;
    for (size_t i = 0; i < out.alpha.size(); ++i)
        out.alpha[i] = bpp == 1 ? src[i] : src[i * 4 + 3];   // gray, or the RGBA alpha
    return true;
}

bool readGimpHose(const uint8_t *data, size_t size, TipMask &out)
{
    if (!data || size == 0) return false;
    // The header is text, one "key: value" per line; the first line that is not one is
    // where the first brush begins. A brush starts with its header_size, whose first
    // byte is not a letter, which is what tells the two apart.
    size_t pos = 0;
    while (pos < size) {
        size_t end = pos;
        while (end < size && data[end] != '\n') ++end;
        bool header = end > pos;
        for (size_t i = pos; i < end && header; ++i) {
            const uint8_t c = data[i];
            if (c == ':') break;
            const bool key = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
                             || (c >= '0' && c <= '9') || c == '_';
            if (!key) {
                header = false;
                break;
            }
        }
        if (!header) break;
        pos = end + 1;
    }
    if (pos >= size) return false;
    return readGimpBrush(data + pos, size - pos, out);
}

} // namespace prisma
