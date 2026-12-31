#include "paint/icocodec.h"

#ifdef PRISMA_HAVE_PNG
#include "paint/pngcodec.h"
#endif

#include <algorithm>
#include <cstring>

namespace prisma {

namespace {

uint16_t rd16(const uint8_t *p) { return uint16_t(p[0]) | (uint16_t(p[1]) << 8); }

uint32_t rd32(const uint8_t *p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

void wr16(uint8_t *p, uint32_t v) {
    p[0] = uint8_t(v & 0xFFu);
    p[1] = uint8_t((v >> 8) & 0xFFu);
}

void wr32(uint8_t *p, uint32_t v) {
    p[0] = uint8_t(v & 0xFFu);
    p[1] = uint8_t((v >> 8) & 0xFFu);
    p[2] = uint8_t((v >> 16) & 0xFFu);
    p[3] = uint8_t((v >> 24) & 0xFFu);
}

// A PNG stored inside an icon, at whatever depth it is, converted to the eight-bit RGBA the
// icon reader offers. A sixteen-bit sample keeps its top byte.
#ifdef PRISMA_HAVE_PNG
void rgba8FromPng(const PngImage &png, Rgba8Image &out) {
    out.width = png.width;
    out.height = png.height;
    out.alpha = png.alpha;
    out.dpi = 0.0;
    out.samples.resize(size_t(png.width) * size_t(png.height) * 4);
    const int channels = png.alpha ? 4 : 3;
    for (int y = 0; y < png.height; ++y) {
        uint8_t *dst = out.samples.data() + size_t(y) * size_t(png.width) * 4;
        for (int x = 0; x < png.width; ++x) {
            const uint8_t *src = png.samples.data()
                                 + (size_t(y) * size_t(png.width) + size_t(x)) * size_t(channels)
                                       * size_t(png.bytesPerChannel);
            uint8_t *p = dst + size_t(x) * 4;
            if (png.bytesPerChannel == 2) {
                p[0] = src[0 * 2 + 1];
                p[1] = src[1 * 2 + 1];
                p[2] = src[2 * 2 + 1];
                p[3] = png.alpha ? src[3 * 2 + 1] : 255;
            } else {
                p[0] = src[0];
                p[1] = src[1];
                p[2] = src[2];
                p[3] = png.alpha ? src[3] : 255;
            }
        }
    }
}
#endif

// One bitfield channel widened to eight bits.
uint8_t maskChannel(uint32_t value, uint32_t mask) {
    if (mask == 0) return 0;
    int shift = 0;
    while (shift < 32 && ((mask >> shift) & 1u) == 0) ++shift;
    int width = 0;
    while (shift + width < 32 && ((mask >> (shift + width)) & 1u) != 0) ++width;
    if (width <= 0) return 0;
    if (width >= 32) return uint8_t((value >> shift) & 0xFFu);
    const uint32_t maxValue = (1u << width) - 1u;
    const uint32_t channel = (value >> shift) & maxValue;
    return uint8_t((channel * 255u + maxValue / 2u) / maxValue);
}

// An icon entry stored as a DIB: the header, the palette or masks, the XOR bitmap and the AND
// mask after it. The DIB's height is counted twice, the XOR and AND halves stacked.
bool decodeDib(const uint8_t *dib, size_t len, Rgba8Image &out, std::string &err) {
    if (len < 40) {
        err = "the icon's bitmap header is cut short";
        return false;
    }
    const uint32_t headerSize = rd32(dib);
    if (headerSize < 40 || headerSize > len) {
        err = "the icon's bitmap header is unsupported";
        return false;
    }
    const int width = int(rd32(dib + 4));
    const int rawHeight = int(rd32(dib + 8));
    const int height = std::abs(rawHeight) / 2;
    const uint16_t bpp = rd16(dib + 14);
    const uint32_t compression = rd32(dib + 16);
    const uint32_t colorsUsed = rd32(dib + 32);
    if (width <= 0 || height <= 0 || width > 4096 || height > 4096) {
        err = "the icon's bitmap has no size";
        return false;
    }
    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) {
        err = "unsupported icon bitmap depth";
        return false;
    }
    if (compression != 0 && compression != 3) {
        err = "compressed icon bitmaps are not supported";
        return false;
    }

    uint32_t rMask = 0, gMask = 0, bMask = 0, aMask = 0;
    size_t paletteOffset = headerSize;
    if (compression == 3) {
        if (headerSize >= 52) {
            rMask = rd32(dib + 40);
            gMask = rd32(dib + 44);
            bMask = rd32(dib + 48);
            aMask = headerSize >= 56 ? rd32(dib + 52) : 0;
        } else {
            if (len < 40 + 12) {
                err = "the icon's bitfield masks are cut short";
                return false;
            }
            rMask = rd32(dib + 40);
            gMask = rd32(dib + 44);
            bMask = rd32(dib + 48);
            paletteOffset = 40 + 12;
        }
    }
    if (bpp == 16 && compression == 0) {
        rMask = 0x7C00u;
        gMask = 0x03E0u;
        bMask = 0x001Fu;
    }

    uint32_t paletteColors = 0;
    const size_t entrySize = 4;
    if (bpp <= 8) {
        paletteColors = colorsUsed != 0 ? colorsUsed : (1u << bpp);
        paletteColors = std::min(paletteColors, 256u);
        if (paletteOffset + size_t(paletteColors) * entrySize > len) {
            err = "the icon's palette is cut short";
            return false;
        }
    }

    const size_t xorOffset = paletteOffset + size_t(paletteColors) * entrySize;
    const size_t xorRow = ((size_t(width) * bpp + 31) / 32) * 4;
    const size_t andRow = ((size_t(width) + 31) / 32) * 4;
    const size_t andOffset = xorOffset + xorRow * size_t(height);
    if (andOffset + andRow * size_t(height) > len) {
        err = "the icon's pixels are cut short";
        return false;
    }

    const uint8_t *palette = dib + paletteOffset;
    const uint8_t *andMask = dib + andOffset;

    out = Rgba8Image{};
    out.width = width;
    out.height = height;
    out.samples.assign(size_t(width) * size_t(height) * 4, 0);

    bool anyAlphaByte = false;
    if (bpp == 32)
        for (int y = 0; y < height && !anyAlphaByte; ++y) {
            const uint8_t *row = dib + xorOffset + size_t(y) * xorRow;
            for (int x = 0; x < width; ++x)
                if (row[size_t(x) * 4 + 3] != 0) {
                    anyAlphaByte = true;
                    break;
                }
        }
    const bool useAlphaBytes = bpp == 32 && anyAlphaByte;

    bool anyTransparent = false;
    for (int y = 0; y < height; ++y) {
        const size_t dstY = size_t(height - 1 - y);          // DIB rows are bottom-up
        const uint8_t *row = dib + xorOffset + size_t(y) * xorRow;
        const uint8_t *maskRow = andMask + size_t(y) * andRow;
        uint8_t *dst = out.samples.data() + dstY * size_t(width) * 4;
        for (int x = 0; x < width; ++x) {
            uint8_t *p = dst + size_t(x) * 4;
            switch (bpp) {
            case 1:
            case 4:
            case 8: {
                uint32_t index = 0;
                if (bpp == 8) {
                    index = row[x];
                } else {
                    const size_t byteIndex = (size_t(x) * bpp) / 8;
                    const int bitOffset = int((size_t(x) * bpp) % 8);
                    index = (row[byteIndex] >> (8 - bpp - bitOffset)) & ((1u << bpp) - 1u);
                }
                if (index < paletteColors) {
                    p[0] = palette[index * 4 + 2];
                    p[1] = palette[index * 4 + 1];
                    p[2] = palette[index * 4 + 0];
                }
                break;
            }
            case 16: {
                const uint32_t pixel = rd16(row + size_t(x) * 2);
                p[0] = maskChannel(pixel, rMask);
                p[1] = maskChannel(pixel, gMask);
                p[2] = maskChannel(pixel, bMask);
                break;
            }
            case 24: {
                p[0] = row[size_t(x) * 3 + 2];
                p[1] = row[size_t(x) * 3 + 1];
                p[2] = row[size_t(x) * 3 + 0];
                break;
            }
            case 32: {
                p[0] = row[size_t(x) * 4 + 2];
                p[1] = row[size_t(x) * 4 + 1];
                p[2] = row[size_t(x) * 4 + 0];
                p[3] = (aMask != 0) ? maskChannel(rd32(row + size_t(x) * 4), aMask)
                                    : row[size_t(x) * 4 + 3];
                break;
            }
            default:
                break;
            }
            if (useAlphaBytes) {
                // The icon carries its own alpha: the AND mask says nothing more.
            } else {
                const bool masked =
                    (maskRow[size_t(x) / 8] >> (7 - int(size_t(x) % 8)) & 1u) != 0;
                p[3] = masked ? 0 : 255;
            }
            if (p[3] != 255) anyTransparent = true;
        }
    }
    out.alpha = anyTransparent;
    return true;
}

} // namespace

bool decodeIco(const uint8_t *data, size_t len, Rgba8Image &out, std::string &err) {
    err.clear();
    if (data == nullptr || len < 6) {
        err = "not an icon file";
        return false;
    }
    const uint16_t reserved = rd16(data);
    const uint16_t type = rd16(data + 2);
    const uint16_t count = rd16(data + 4);
    if (reserved != 0 || (type != 1 && type != 2) || count == 0 || len < 6 + size_t(count) * 16) {
        err = "not an icon file";
        return false;
    }

    int best = -1;
    size_t bestArea = 0;
    int bestBpp = 0;
    for (int i = 0; i < count; ++i) {
        const uint8_t *entry = data + 6 + size_t(i) * 16;
        const int w = entry[0] == 0 ? 256 : entry[0];
        const int h = entry[1] == 0 ? 256 : entry[1];
        const int bpp = rd16(entry + 6);
        const size_t area = size_t(w) * size_t(h);
        if (best < 0 || area > bestArea || (area == bestArea && bpp > bestBpp)) {
            best = i;
            bestArea = area;
            bestBpp = bpp;
        }
    }
    const uint8_t *entry = data + 6 + size_t(best) * 16;
    const uint32_t size = rd32(entry + 8);
    const uint32_t offset = rd32(entry + 12);
    if (offset > len || size > len - offset) {
        err = "the icon's image is cut short";
        return false;
    }
    const uint8_t *payload = data + offset;
    if (size >= 8 && payload[0] == 0x89 && payload[1] == 'P' && payload[2] == 'N' && payload[3] == 'G') {
#ifdef PRISMA_HAVE_PNG
        PngImage png;
        std::string pngError;
        if (!decodePng(payload, size, png, pngError)) {
            err = "the icon's PNG image could not be read: " + pngError;
            return false;
        }
        rgba8FromPng(png, out);
        return true;
#else
        err = "PNG icons need the PNG codec, which this build does not have";
        return false;
#endif
    }
    return decodeDib(payload, size, out, err);
}

std::vector<uint8_t> encodeIco(const Rgba8Image &image, bool cursor, std::string &err) {
    err.clear();
    if (image.width <= 0 || image.height <= 0 || image.width > 256 || image.height > 256) {
        err = "ICO images are at most 256 x 256 pixels";
        return {};
    }
#ifdef PRISMA_HAVE_PNG
    PngImage png;
    png.width = image.width;
    png.height = image.height;
    png.bytesPerChannel = 1;
    png.alpha = image.alpha;
    const int channels = image.alpha ? 4 : 3;
    png.samples.resize(size_t(image.width) * size_t(image.height) * size_t(channels));
    for (int y = 0; y < image.height; ++y)
        for (int x = 0; x < image.width; ++x) {
            const uint8_t *src = image.samples.data()
                                 + (size_t(y) * size_t(image.width) + size_t(x)) * 4;
            uint8_t *dst = png.samples.data()
                           + (size_t(y) * size_t(image.width) + size_t(x)) * size_t(channels);
            dst[0] = src[0];
            dst[1] = src[1];
            dst[2] = src[2];
            if (image.alpha) dst[3] = src[3];
        }
    PngOptions options;
    options.compression = 6;
    std::string pngError;
    const std::vector<uint8_t> payload = encodePng(png, options, pngError);
    if (payload.empty()) {
        err = "the icon's PNG image could not be written: " + pngError;
        return {};
    }

    std::vector<uint8_t> out(6 + 16 + payload.size(), 0);
    wr16(out.data(), 0);
    wr16(out.data() + 2, cursor ? 2 : 1);
    wr16(out.data() + 4, 1);
    uint8_t *entry = out.data() + 6;
    entry[0] = uint8_t(image.width == 256 ? 0 : image.width);
    entry[1] = uint8_t(image.height == 256 ? 0 : image.height);
    wr16(entry + 4, cursor ? 0 : 1);      // planes, or the cursor's hotspot x
    wr16(entry + 6, cursor ? 0 : 32);     // bit count, or the cursor's hotspot y
    wr32(entry + 8, uint32_t(payload.size()));
    wr32(entry + 12, 6 + 16);
    std::memcpy(out.data() + 6 + 16, payload.data(), payload.size());
    return out;
#else
    (void)cursor;
    err = "writing an icon needs the PNG codec, which this build does not have";
    return {};
#endif
}

} // namespace prisma
