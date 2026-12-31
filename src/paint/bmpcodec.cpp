#include "paint/bmpcodec.h"

#include <algorithm>
#include <cmath>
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

// Where a single-bit mask sits in a pixel and how many bits it spans: a bitfield channel is
// any contiguous run of bits, and the header says which with the mask alone.
void maskShiftWidth(uint32_t mask, int &shift, int &width) {
    shift = 0;
    width = 0;
    if (mask == 0) return;
    while (shift < 32 && ((mask >> shift) & 1u) == 0) ++shift;
    while (shift + width < 32 && ((mask >> (shift + width)) & 1u) != 0) ++width;
}

// The masked channel widened to eight bits: the top of the run fills the byte, the rest is
// rounded from the middle rather than truncated.
uint8_t maskChannel(uint32_t pixel, int shift, int width) {
    if (width <= 0) return 0;
    if (width >= 32) return uint8_t((pixel >> shift) & 0xFFu);
    const uint32_t maxValue = (1u << width) - 1u;
    const uint32_t value = (pixel >> shift) & maxValue;
    return uint8_t((value * 255u + maxValue / 2u) / maxValue);
}

} // namespace

bool decodeBmp(const uint8_t *data, size_t len, Rgba8Image &out, std::string &err) {
    if (data == nullptr || len < 26 || data[0] != 'B' || data[1] != 'M') {
        err = "not a BMP file";
        return false;
    }

    const uint32_t pixelOffset = rd32(data + 10);
    const uint32_t dibSize = rd32(data + 14);
    if (14 + size_t(dibSize) > len) {
        err = "the BMP header is cut short";
        return false;
    }

    int width = 0;
    int height = 0;
    bool topDown = false;
    uint16_t bpp = 0;
    uint32_t compression = 0;
    uint32_t paletteOffset = 0;
    size_t paletteEntrySize = 4;
    uint32_t rMask = 0;
    uint32_t gMask = 0;
    uint32_t bMask = 0;
    uint32_t aMask = 0;
    uint32_t colorsUsed = 0;
    double dpi = 0.0;

    if (dibSize == 12) {
        width = rd16(data + 18);
        height = rd16(data + 20);
        bpp = rd16(data + 24);
        paletteOffset = uint32_t(14 + 12);
        paletteEntrySize = 3;
    } else if (dibSize >= 40) {
        width = int32_t(rd32(data + 18));
        const int32_t rawHeight = int32_t(rd32(data + 22));
        topDown = rawHeight < 0;
        height = topDown ? -rawHeight : rawHeight;
        bpp = rd16(data + 28);
        compression = rd32(data + 30);
        colorsUsed = rd32(data + 46);
        const uint32_t pixelsPerMeter = rd32(data + 38);
        if (pixelsPerMeter > 0) dpi = double(pixelsPerMeter) * 0.0254;
        paletteOffset = uint32_t(14 + dibSize);

        if (compression == 3 || compression == 6) {   // BI_BITFIELDS and BI_ALPHABITFIELDS
            if (dibSize >= 52) {
                // V2 and later carry the masks inside the header; the alpha one only from V4 on.
                rMask = rd32(data + 54);
                gMask = rd32(data + 58);
                bMask = rd32(data + 62);
                aMask = dibSize >= 56 ? rd32(data + 66) : 0;
            } else {
                // The masks sit right after a plain BITMAPINFOHEADER.
                const size_t maskBytes = compression == 6 ? 16 : 12;
                if (14 + 40 + maskBytes > len) {
                    err = "the BMP bitfield masks are cut short";
                    return false;
                }
                rMask = rd32(data + 54);
                gMask = rd32(data + 58);
                bMask = rd32(data + 62);
                if (compression == 6) aMask = rd32(data + 66);
                paletteOffset = uint32_t(14 + 40 + maskBytes);
            }
        }
    } else {
        err = "unsupported BMP header size";
        return false;
    }

    if (width <= 0 || height <= 0) {
        err = "the BMP has no pixels";
        return false;
    }
    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) {
        err = "unsupported BMP depth";
        return false;
    }
    if (compression != 0 && compression != 3 && compression != 6) {
        err = "compressed BMP is not supported";
        return false;
    }

    const size_t rowBytes = ((size_t(width) * bpp + 31) / 32) * 4;
    if (size_t(pixelOffset) + rowBytes * size_t(height) > len) {
        err = "the BMP pixel data is cut short";
        return false;
    }

    // The palette an indexed file carries; the header's own count when it gives one.
    const uint8_t *palette = nullptr;
    uint32_t paletteColors = 0;
    bool paletteValid = false;
    if (bpp <= 8) {
        paletteColors = colorsUsed != 0 ? colorsUsed : (1u << bpp);
        paletteColors = std::min(paletteColors, 256u);
        const size_t paletteEnd = size_t(paletteOffset) + size_t(paletteColors) * paletteEntrySize;
        if (paletteEnd > len) {
            err = "the BMP palette is cut short";
            return false;
        }
        palette = data + paletteOffset;
        paletteValid = true;
    }

    int rShift = 0, rWidth = 0, gShift = 0, gWidth = 0, bShift = 0, bWidth = 0, aShift = 0, aWidth = 0;
    if (bpp == 16 && compression == 0) {   // the default 5-5-5 layout
        rMask = 0x7C00u;
        gMask = 0x03E0u;
        bMask = 0x001Fu;
    }
    maskShiftWidth(rMask, rShift, rWidth);
    maskShiftWidth(gMask, gShift, gWidth);
    maskShiftWidth(bMask, bShift, bWidth);
    maskShiftWidth(aMask, aShift, aWidth);

    out = Rgba8Image{};
    out.width = width;
    out.height = height;
    out.dpi = dpi;
    out.samples.assign(size_t(width) * size_t(height) * 4, 255);

    bool sawAlpha = false;
    bool sawTransparent = false;
    for (int y = 0; y < height; ++y) {
        const int dstY = topDown ? y : height - 1 - y;
        const uint8_t *row = data + pixelOffset + size_t(y) * rowBytes;
        uint8_t *dst = out.samples.data() + size_t(dstY) * size_t(width) * 4;
        switch (bpp) {
        case 1:
        case 4:
        case 8: {
            const int bits = bpp;
            for (int x = 0; x < width; ++x) {
                uint32_t index = 0;
                if (bits == 8) {
                    index = row[x];
                } else {
                    const size_t byteIndex = (size_t(x) * bits) / 8;
                    const int bitOffset = int((size_t(x) * bits) % 8);
                    const uint8_t byte = row[byteIndex];
                    const int shift = 8 - bits - bitOffset;
                    index = (byte >> shift) & ((1u << bits) - 1u);
                }
                uint8_t *p = dst + size_t(x) * 4;
                if (paletteValid && index < paletteColors) {
                    const uint8_t *entry = palette + size_t(index) * paletteEntrySize;
                    p[0] = entry[2];
                    p[1] = entry[1];
                    p[2] = entry[0];
                    p[3] = 255;
                }
            }
            break;
        }
        case 16: {
            for (int x = 0; x < width; ++x) {
                const uint32_t pixel = rd16(row + size_t(x) * 2);
                uint8_t *p = dst + size_t(x) * 4;
                p[0] = maskChannel(pixel, rShift, rWidth);
                p[1] = maskChannel(pixel, gShift, gWidth);
                p[2] = maskChannel(pixel, bShift, bWidth);
                p[3] = 255;
            }
            break;
        }
        case 24: {
            for (int x = 0; x < width; ++x) {
                const uint8_t *src = row + size_t(x) * 3;
                uint8_t *p = dst + size_t(x) * 4;
                p[0] = src[2];
                p[1] = src[1];
                p[2] = src[0];
                p[3] = 255;
            }
            break;
        }
        case 32: {
            const bool masked = compression == 3 || compression == 6;
            for (int x = 0; x < width; ++x) {
                const uint32_t pixel = rd32(row + size_t(x) * 4);
                uint8_t *p = dst + size_t(x) * 4;
                if (masked) {
                    p[0] = maskChannel(pixel, rShift, rWidth);
                    p[1] = maskChannel(pixel, gShift, gWidth);
                    p[2] = maskChannel(pixel, bShift, bWidth);
                    p[3] = aWidth > 0 ? maskChannel(pixel, aShift, aWidth) : 255;
                } else {
                    p[0] = row[size_t(x) * 4 + 2];
                    p[1] = row[size_t(x) * 4 + 1];
                    p[2] = row[size_t(x) * 4 + 0];
                    p[3] = row[size_t(x) * 4 + 3];
                }
                if (p[3] != 0) sawAlpha = true;
                if (p[3] != 255) sawTransparent = true;
            }
            break;
        }
        default:
            break;
        }
    }

    // A 32-bit file is the only one that can carry alpha, and only when it says so: through
    // a mask, or through pixels that actually have some transparency.
    out.alpha = bpp == 32 && (aWidth > 0 || sawTransparent);
    if (!out.alpha) {
        for (size_t i = 3; i < out.samples.size(); i += 4) out.samples[i] = 255;
    }
    return true;
}

std::vector<uint8_t> encodeBmp(const Rgba8Image &image, std::string &err) {
    err.clear();
    if (image.width <= 0 || image.height <= 0
        || image.samples.size() < size_t(image.width) * size_t(image.height) * 4) {
        err = "the picture is empty";
        return {};
    }

    const bool useAlpha = image.alpha;
    const uint32_t bpp = useAlpha ? 32u : 24u;
    const size_t rowBytes = ((size_t(image.width) * bpp + 31) / 32) * 4;
    const uint32_t headerSize = useAlpha ? 108u : 40u;   // BITMAPV4HEADER carries the masks
    const uint32_t pixelOffset = 14u + headerSize;
    const size_t fileSize = size_t(pixelOffset) + rowBytes * size_t(image.height);

    std::vector<uint8_t> out(fileSize, 0);
    out[0] = 'B';
    out[1] = 'M';
    wr32(out.data() + 2, uint32_t(fileSize));
    wr32(out.data() + 10, pixelOffset);
    wr32(out.data() + 14, headerSize);
    wr32(out.data() + 18, uint32_t(image.width));
    wr32(out.data() + 22, uint32_t(image.height));
    wr16(out.data() + 26, 1);
    wr16(out.data() + 28, bpp);
    wr32(out.data() + 30, useAlpha ? 3u : 0u);   // BI_BITFIELDS : BI_RGB
    wr32(out.data() + 34, uint32_t(rowBytes * size_t(image.height)));
    const uint32_t pixelsPerMeter = image.dpi > 0.0 ? uint32_t(std::lround(image.dpi / 0.0254)) : 0u;
    wr32(out.data() + 38, pixelsPerMeter);
    wr32(out.data() + 42, pixelsPerMeter);
    if (useAlpha) {
        wr32(out.data() + 54, 0x00FF0000u);
        wr32(out.data() + 58, 0x0000FF00u);
        wr32(out.data() + 62, 0x000000FFu);
        wr32(out.data() + 66, 0xFF000000u);
        wr32(out.data() + 70, 0x73524742u);   // LCS_sRGB
    }

    // Rows go bottom-up, the layout every reader has understood the longest.
    for (int y = 0; y < image.height; ++y) {
        const uint8_t *src = image.samples.data()
                             + size_t(image.height - 1 - y) * size_t(image.width) * 4;
        uint8_t *dst = out.data() + pixelOffset + size_t(y) * rowBytes;
        if (useAlpha) {
            for (int x = 0; x < image.width; ++x) {
                dst[size_t(x) * 4 + 0] = src[size_t(x) * 4 + 2];
                dst[size_t(x) * 4 + 1] = src[size_t(x) * 4 + 1];
                dst[size_t(x) * 4 + 2] = src[size_t(x) * 4 + 0];
                dst[size_t(x) * 4 + 3] = src[size_t(x) * 4 + 3];
            }
        } else {
            for (int x = 0; x < image.width; ++x) {
                dst[size_t(x) * 3 + 0] = src[size_t(x) * 4 + 2];
                dst[size_t(x) * 3 + 1] = src[size_t(x) * 4 + 1];
                dst[size_t(x) * 3 + 2] = src[size_t(x) * 4 + 0];
            }
        }
    }
    return out;
}

} // namespace prisma
