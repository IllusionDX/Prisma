#include "paint/pnmcodec.h"

#include <cstdlib>
#include <cstring>

namespace prisma {

namespace {

bool isSpace(uint8_t c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
}

// The header's tokens: whitespace separates them and a `#` runs to the end of the line.
struct Tokenizer {
    const uint8_t *p = nullptr;
    const uint8_t *end = nullptr;

    bool next(std::string &token) {
        while (p < end) {
            if (*p == '#') {
                while (p < end && *p != '\n') ++p;
                continue;
            }
            if (isSpace(*p)) {
                ++p;
                continue;
            }
            break;
        }
        if (p >= end) return false;
        const uint8_t *start = p;
        while (p < end && !isSpace(*p) && *p != '#') ++p;
        token.assign(reinterpret_cast<const char *>(start), size_t(p - start));
        return true;
    }

    bool integer(long &value) {
        std::string token;
        if (!next(token)) return false;
        char *endPtr = nullptr;
        const long parsed = std::strtol(token.c_str(), &endPtr, 10);
        if (endPtr == token.c_str()) return false;
        value = parsed;
        return true;
    }

    // The single whitespace byte that parts the header from the raw samples.
    void skipSeparator() {
        if (p < end && *p == '\r') ++p;
        if (p < end && isSpace(*p)) ++p;
    }
};

uint8_t scaleToEight(long value, long maxValue) {
    if (value < 0) value = 0;
    if (value > maxValue) value = maxValue;
    if (maxValue == 255) return uint8_t(value);
    return uint8_t((value * 255 + maxValue / 2) / maxValue);
}

uint8_t luma(const uint8_t *rgb) {
    return uint8_t((rgb[0] * 299 + rgb[1] * 587 + rgb[2] * 114 + 500) / 1000);
}

} // namespace

bool decodePnm(const uint8_t *data, size_t len, Rgba8Image &out, std::string &err) {
    err.clear();
    if (data == nullptr || len < 2 || data[0] != 'P' || data[1] < '1' || data[1] > '6') {
        err = "not a PNM file";
        return false;
    }
    const int kind = data[1] - '0';

    Tokenizer t;
    t.p = data + 2;
    t.end = data + len;

    long width = 0, height = 0, maxValue = 1;
    if (!t.integer(width) || !t.integer(height)) {
        err = "the PNM header is cut short";
        return false;
    }
    if (kind != 1 && kind != 4) {
        if (!t.integer(maxValue)) {
            err = "the PNM header is cut short";
            return false;
        }
        if (maxValue < 1 || maxValue > 65535) {
            err = "the PNM says no usable maximum";
            return false;
        }
    }
    if (width <= 0 || height <= 0 || width > 65536 || height > 65536) {
        err = "the PNM has no size";
        return false;
    }
    const size_t pixelCount = size_t(width) * size_t(height);
    if (pixelCount > (size_t(1) << 31)) {
        err = "the PNM is too large";
        return false;
    }

    out = Rgba8Image{};
    out.width = int(width);
    out.height = int(height);
    out.alpha = false;
    out.samples.assign(pixelCount * 4, 255);

    const int bytesPerSample = maxValue > 255 ? 2 : 1;

    if (kind == 1 || kind == 2 || kind == 3) {
        // The plain spellings: every sample is an ASCII number.
        for (size_t i = 0; i < pixelCount; ++i) {
            uint8_t *p = out.samples.data() + i * 4;
            if (kind == 1) {
                long v = 0;
                if (!t.integer(v)) {
                    err = "the PNM is cut short";
                    return false;
                }
                const uint8_t gray = v != 0 ? 0 : 255;
                p[0] = p[1] = p[2] = gray;
            } else if (kind == 2) {
                long v = 0;
                if (!t.integer(v)) {
                    err = "the PNM is cut short";
                    return false;
                }
                p[0] = p[1] = p[2] = scaleToEight(v, maxValue);
            } else {
                long r = 0, g = 0, b = 0;
                if (!t.integer(r) || !t.integer(g) || !t.integer(b)) {
                    err = "the PNM is cut short";
                    return false;
                }
                p[0] = scaleToEight(r, maxValue);
                p[1] = scaleToEight(g, maxValue);
                p[2] = scaleToEight(b, maxValue);
            }
        }
        return true;
    }

    // The raw spellings: one whitespace byte after the header, then the samples.
    t.skipSeparator();
    const uint8_t *p = t.p;
    const uint8_t *end = t.end;

    if (kind == 4) {
        const size_t rowBytes = (size_t(width) + 7) / 8;
        if (size_t(end - p) < rowBytes * size_t(height)) {
            err = "the PNM is cut short";
            return false;
        }
        for (long y = 0; y < height; ++y) {
            const uint8_t *row = p + size_t(y) * rowBytes;
            for (long x = 0; x < width; ++x) {
                const bool black = ((row[size_t(x) / 8] >> (7 - int(size_t(x) % 8))) & 1u) != 0;
                uint8_t *dst = out.samples.data() + (size_t(y) * size_t(width) + size_t(x)) * 4;
                dst[0] = dst[1] = dst[2] = black ? 0 : 255;
            }
        }
        return true;
    }

    const int channels = kind == 5 ? 1 : 3;
    const size_t needed = pixelCount * size_t(channels) * size_t(bytesPerSample);
    if (size_t(end - p) < needed) {
        err = "the PNM is cut short";
        return false;
    }
    const bool twoBytes = bytesPerSample == 2;
    for (size_t i = 0; i < pixelCount; ++i) {
        uint8_t *dst = out.samples.data() + i * 4;
        const uint8_t *src = p + i * size_t(channels) * size_t(bytesPerSample);
        for (int c = 0; c < channels; ++c) {
            long v = 0;
            if (twoBytes)
                v = long(src[c * 2] << 8) | long(src[c * 2 + 1]);
            else
                v = long(src[c]);
            const uint8_t eight = scaleToEight(v, maxValue);
            if (channels == 1)
                dst[0] = dst[1] = dst[2] = eight;
            else
                dst[c] = eight;
        }
    }
    return true;
}

std::vector<uint8_t> encodePnm(const Rgba8Image &image, PnmKind kind, std::string &err) {
    err.clear();
    if (image.width <= 0 || image.height <= 0
        || image.samples.size() < size_t(image.width) * size_t(image.height) * 4) {
        err = "the picture is empty";
        return {};
    }

    std::vector<uint8_t> out;
    if (kind == PnmKind::Pbm) {
        const size_t rowBytes = (size_t(image.width) + 7) / 8;
        out.resize(rowBytes * size_t(image.height));
        for (int y = 0; y < image.height; ++y) {
            const uint8_t *src = image.samples.data() + size_t(y) * size_t(image.width) * 4;
            uint8_t *dst = out.data() + size_t(y) * rowBytes;
            for (int x = 0; x < image.width; ++x) {
                if (luma(src + size_t(x) * 4) < 128)
                    dst[size_t(x) / 8] |= uint8_t(0x80u >> (size_t(x) % 8));
            }
        }
        std::string header = "P4\n" + std::to_string(image.width) + " " + std::to_string(image.height)
                             + "\n";
        out.insert(out.begin(), header.begin(), header.end());
        return out;
    }

    const int channels = kind == PnmKind::Pgm ? 1 : 3;
    out.resize(size_t(image.width) * size_t(image.height) * size_t(channels));
    for (int y = 0; y < image.height; ++y) {
        const uint8_t *src = image.samples.data() + size_t(y) * size_t(image.width) * 4;
        uint8_t *dst = out.data() + size_t(y) * size_t(image.width) * size_t(channels);
        for (int x = 0; x < image.width; ++x) {
            const uint8_t *p = src + size_t(x) * 4;
            if (channels == 1) {
                dst[size_t(x)] = luma(p);
            } else {
                dst[size_t(x) * 3 + 0] = p[0];
                dst[size_t(x) * 3 + 1] = p[1];
                dst[size_t(x) * 3 + 2] = p[2];
            }
        }
    }
    std::string header = std::string(kind == PnmKind::Pgm ? "P5\n" : "P6\n")
                         + std::to_string(image.width) + " " + std::to_string(image.height)
                         + "\n255\n";
    out.insert(out.begin(), header.begin(), header.end());
    return out;
}

} // namespace prisma
