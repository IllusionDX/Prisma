#include "paint/xbmcodec.h"

#include <cctype>
#include <cstdio>
#include <cstring>

namespace prisma {

namespace {

// The number after a `#define <prefix>_width` (or whatever the file calls it): the macro
// name is the file's own, so only the suffix is looked for, and the number has to follow it.
bool macroValue(const char *text, size_t len, const char *suffix, long &value) {
    const size_t suffixLen = std::strlen(suffix);
    for (size_t i = 0; i + suffixLen < len; ++i) {
        if (std::memcmp(text + i, suffix, suffixLen) != 0) continue;
        size_t j = i + suffixLen;
        while (j < len && (text[j] == ' ' || text[j] == '\t')) ++j;
        long parsed = 0;
        bool any = false;
        while (j < len && std::isdigit(static_cast<unsigned char>(text[j]))) {
            parsed = parsed * 10 + (text[j] - '0');
            any = true;
            ++j;
        }
        if (any) {
            value = parsed;
            return true;
        }
        i += suffixLen - 1;
    }
    return false;
}

} // namespace

bool decodeXbm(const char *text, size_t len, Rgba8Image &out, std::string &err) {
    err.clear();
    if (text == nullptr) {
        err = "not an XBM file";
        return false;
    }
    long width = 0, height = 0;
    if (!macroValue(text, len, "_width", width) || !macroValue(text, len, "_height", height)) {
        err = "not an XBM file";
        return false;
    }
    if (width <= 0 || height <= 0 || width > 65536 || height > 65536) {
        err = "the XBM has no size";
        return false;
    }

    // The pixel bytes: the hex numbers inside the array's braces.
    const char *open = nullptr;
    for (size_t i = 0; i < len; ++i)
        if (text[i] == '{') {
            open = text + i + 1;
            break;
        }
    if (open == nullptr) {
        err = "the XBM has no pixel array";
        return false;
    }
    std::vector<uint8_t> bits;
    const char *p = open;
    const char *end = text + len;
    while (p < end) {
        if (*p == '}') break;
        if (*p == '0' && p + 1 < end && (p[1] == 'x' || p[1] == 'X')) {
            unsigned value = 0;
            int digits = 0;
            const char *q = p + 2;
            while (q < end && std::isxdigit(static_cast<unsigned char>(*q))) {
                const char c = *q;
                value = value * 16 + unsigned(c >= '0' && c <= '9' ? c - '0'
                                               : c >= 'a' && c <= 'f' ? c - 'a' + 10
                                                                      : c - 'A' + 10);
                ++digits;
                ++q;
            }
            if (digits > 0) {
                bits.push_back(uint8_t(value & 0xFFu));
                p = q;
                continue;
            }
        }
        ++p;
    }

    const size_t stride = (size_t(width) + 7) / 8;
    if (bits.size() < stride * size_t(height)) {
        err = "the XBM pixels are cut short";
        return false;
    }

    out = Rgba8Image{};
    out.width = int(width);
    out.height = int(height);
    out.alpha = false;
    out.samples.assign(size_t(width) * size_t(height) * 4, 255);
    for (long y = 0; y < height; ++y) {
        const uint8_t *row = bits.data() + size_t(y) * stride;
        uint8_t *dst = out.samples.data() + size_t(y) * size_t(width) * 4;
        for (long x = 0; x < width; ++x) {
            const bool black = ((row[size_t(x) / 8] >> (size_t(x) % 8)) & 1u) != 0;
            const uint8_t value = black ? 0 : 255;
            dst[size_t(x) * 4 + 0] = value;
            dst[size_t(x) * 4 + 1] = value;
            dst[size_t(x) * 4 + 2] = value;
        }
    }
    return true;
}

std::vector<uint8_t> encodeXbm(const Rgba8Image &image, const char *name, std::string &err) {
    err.clear();
    if (image.width <= 0 || image.height <= 0
        || image.samples.size() < size_t(image.width) * size_t(image.height) * 4) {
        err = "the picture is empty";
        return {};
    }

    // The macro name of the array has to be a C identifier: anything else becomes an underscore.
    std::string symbol;
    if (name != nullptr)
        for (const char *c = name; *c != '\0'; ++c)
            symbol.push_back(std::isalnum(static_cast<unsigned char>(*c)) ? *c : '_');
    if (symbol.empty() || std::isdigit(static_cast<unsigned char>(symbol[0]))) symbol = "image_" + symbol;

    const size_t stride = (size_t(image.width) + 7) / 8;
    std::string out = "#define " + symbol + "_width " + std::to_string(image.width) + "\n"
                      "#define " + symbol + "_height " + std::to_string(image.height) + "\n"
                      "static unsigned char " + symbol + "_bits[] = {\n";
    for (int y = 0; y < image.height; ++y) {
        const uint8_t *src = image.samples.data() + size_t(y) * size_t(image.width) * 4;
        std::vector<uint8_t> row(stride, 0);
        for (int x = 0; x < image.width; ++x) {
            const uint8_t *p = src + size_t(x) * 4;
            const int gray = (p[0] * 299 + p[1] * 587 + p[2] * 114 + 500) / 1000;
            if (gray < 128) row[size_t(x) / 8] |= uint8_t(1u << (size_t(x) % 8));
        }
        for (size_t i = 0; i < stride; ++i) {
            char hex[8];
            std::snprintf(hex, sizeof(hex), "0x%02x", row[i]);
            out += "  ";
            out += hex;
            out += ((y == image.height - 1 && i == stride - 1) ? "\n" : ",");
            if ((i + 1) % 12 == 0) out += "\n";
        }
    }
    out += "};\n";
    return std::vector<uint8_t>(out.begin(), out.end());
}

} // namespace prisma
