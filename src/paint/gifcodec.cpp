#include "paint/gifcodec.h"

#include <cstring>
#include <vector>

namespace prisma {

namespace {

uint16_t rd16(const uint8_t *p) { return uint16_t(p[0]) | (uint16_t(p[1]) << 8); }

// The sub-blocks a GIF data block is made of: a length byte and that many bytes until a zero
// length. They are put back together here so the LZW reader sees one stream.
bool readSubBlocks(const uint8_t *&p, const uint8_t *end, std::vector<uint8_t> &out,
                   std::string &err) {
    while (true) {
        if (p >= end) {
            err = "the GIF block is cut short";
            return false;
        }
        const uint8_t size = *p++;
        if (size == 0) return true;
        if (size_t(end - p) < size) {
            err = "the GIF block is cut short";
            return false;
        }
        out.insert(out.end(), p, p + size);
        p += size;
    }
}

// GIF's variable-length LZW: codes pack least significant bit first, the code width grows
// with the dictionary up to twelve bits, and a clear code starts over. A code equal to the
// next free entry is the one saying "the previous string plus its own first byte".
bool decodeLzw(const std::vector<uint8_t> &data, int minCodeSize, std::vector<uint8_t> &out,
               std::string &err) {
    const int clearCode = 1 << minCodeSize;
    const int endCode = clearCode + 1;
    if (minCodeSize < 2 || minCodeSize > 11) {
        err = "bad GIF code size";
        return false;
    }

    int codeSize = minCodeSize + 1;
    int next = endCode + 1;
    std::vector<int16_t> prefix(4096, -1);
    std::vector<uint8_t> suffix(4096, 0);
    for (int i = 0; i < clearCode; ++i) suffix[size_t(i)] = uint8_t(i);

    const size_t totalBits = data.size() * 8;
    size_t bitPos = 0;
    auto readCode = [&]() -> int {
        if (bitPos + size_t(codeSize) > totalBits) return -1;
        uint32_t acc = 0;
        for (int i = 0; i < codeSize; ++i) {
            const size_t bit = bitPos + size_t(i);
            acc |= uint32_t((data[bit >> 3] >> (bit & 7)) & 1u) << i;
        }
        bitPos += size_t(codeSize);
        return int(acc);
    };

    std::vector<uint8_t> stack;
    stack.reserve(4096);
    int previous = -1;
    uint8_t firstChar = 0;
    while (true) {
        int code = readCode();
        if (code < 0 || code == endCode) break;
        if (code == clearCode) {
            codeSize = minCodeSize + 1;
            next = endCode + 1;
            previous = -1;
            continue;
        }
        if (code > next || (code == next && previous < 0)) {
            err = "bad GIF LZW code";
            return false;
        }

        stack.clear();
        // The code as read: when it is `next` it is the entry this step defines, and the walk
        // below still starts from the previous string.
        const int entry = code;
        if (code == next) {
            // The entry being defined: the previous string plus its own first byte.
            stack.push_back(firstChar);
            code = previous;
        }
        int current = code;
        while (current >= clearCode) {
            if (current >= 4096 || prefix[size_t(current)] < 0) {
                err = "bad GIF LZW dictionary";
                return false;
            }
            stack.push_back(suffix[size_t(current)]);
            current = prefix[size_t(current)];
        }
        firstChar = suffix[size_t(current)];
        stack.push_back(firstChar);
        for (auto it = stack.rbegin(); it != stack.rend(); ++it) out.push_back(*it);

        if (previous >= 0 && next < 4096) {
            prefix[size_t(next)] = int16_t(previous);
            suffix[size_t(next)] = firstChar;
            ++next;
            if (next == (1 << codeSize) && codeSize < 12) ++codeSize;
        }
        previous = entry;
    }
    return true;
}

} // namespace

bool decodeGif(const uint8_t *data, size_t len, Rgba8Image &out, std::string &err) {
    err.clear();
    if (data == nullptr || len < 13
        || (std::memcmp(data, "GIF87a", 6) != 0 && std::memcmp(data, "GIF89a", 6) != 0)) {
        err = "not a GIF file";
        return false;
    }

    const uint8_t *p = data + 6;
    const uint8_t *end = data + len;
    const int screenW = rd16(p);
    const int screenH = rd16(p + 2);
    const uint8_t packed = p[4];
    p += 7;
    if (screenW <= 0 || screenH <= 0 || screenW > 32768 || screenH > 32768) {
        err = "the GIF screen has no size";
        return false;
    }

    std::vector<uint8_t> globalTable;
    if (packed & 0x80) {
        const int count = 2 << (packed & 7);
        if (size_t(end - p) < size_t(count) * 3) {
            err = "the GIF color table is cut short";
            return false;
        }
        globalTable.assign(p, p + size_t(count) * 3);
        p += size_t(count) * 3;
    }

    int transparentIndex = -1;
    bool haveFrame = false;
    int frameLeft = 0, frameTop = 0, frameW = 0, frameH = 0;
    bool interlaced = false;
    std::vector<uint8_t> palette;
    std::vector<uint8_t> indices;

    while (p < end) {
        const uint8_t block = *p++;
        if (block == 0x3B) break;   // trailer
        if (block == 0x21) {        // extension
            if (p >= end) break;
            const uint8_t label = *p++;
            std::vector<uint8_t> body;
            if (!readSubBlocks(p, end, body, err)) return false;
            // The graphic control extension says which palette entry is transparent.
            if (label == 0xF9 && body.size() >= 4) {
                transparentIndex = (body[0] & 1) != 0 ? int(body[3]) : -1;
            }
            continue;
        }
        if (block == 0x2C) {        // image descriptor
            if (size_t(end - p) < 9) {
                err = "the GIF image descriptor is cut short";
                return false;
            }
            frameLeft = rd16(p);
            frameTop = rd16(p + 2);
            frameW = rd16(p + 4);
            frameH = rd16(p + 6);
            const uint8_t flags = p[8];
            p += 9;
            interlaced = (flags & 0x40) != 0;
            palette = globalTable;
            if (flags & 0x80) {
                const int count = 2 << (flags & 7);
                if (size_t(end - p) < size_t(count) * 3) {
                    err = "the GIF local color table is cut short";
                    return false;
                }
                palette.assign(p, p + size_t(count) * 3);
                p += size_t(count) * 3;
            }
            if (frameW <= 0 || frameH <= 0) {
                err = "the GIF frame has no size";
                return false;
            }
            if (p >= end) {
                err = "the GIF image data is missing";
                return false;
            }
            const int minCodeSize = *p++;
            std::vector<uint8_t> lzw;
            if (!readSubBlocks(p, end, lzw, err)) return false;
            std::vector<uint8_t> decoded;
            if (!decodeLzw(lzw, minCodeSize, decoded, err)) return false;
            if (decoded.size() < size_t(frameW) * size_t(frameH)) {
                err = "the GIF frame is cut short";
                return false;
            }
            indices.swap(decoded);
            haveFrame = true;
            break;   // one picture is the document; the frames after it are animation
        }
        err = "unknown GIF block";
        return false;
    }

    if (!haveFrame || palette.empty()) {
        if (err.empty()) err = "the GIF has no frame";
        return false;
    }

    // Rows of an interlaced frame are stored in four passes, each one starting lower and
    // stepping smaller than the last.
    std::vector<int> rowOrder;
    if (interlaced) {
        rowOrder.reserve(size_t(frameH));
        const int start[4] = {0, 4, 2, 1};
        const int step[4] = {8, 8, 4, 2};
        for (int pass = 0; pass < 4; ++pass)
            for (int y = start[pass]; y < frameH; y += step[pass]) rowOrder.push_back(y);
    }

    out = Rgba8Image{};
    out.width = screenW;
    out.height = screenH;
    out.samples.assign(size_t(screenW) * size_t(screenH) * 4, 0);
    bool anyTransparent = transparentIndex >= 0 || frameLeft > 0 || frameTop > 0
                          || frameW < screenW || frameH < screenH;

    for (int j = 0; j < frameH; ++j) {
        const int frameRow = interlaced ? rowOrder[size_t(j)] : j;
        const int dstY = frameTop + frameRow;
        if (dstY < 0 || dstY >= screenH) continue;
        const size_t srcRow = size_t(j) * size_t(frameW);
        for (int x = 0; x < frameW; ++x) {
            const int dstX = frameLeft + x;
            if (dstX < 0 || dstX >= screenW) continue;
            const int index = indices[srcRow + size_t(x)];
            if (index == transparentIndex) continue;
            if (size_t(index) * 3 + 2 >= palette.size()) continue;
            uint8_t *dst = out.samples.data() + (size_t(dstY) * size_t(screenW) + size_t(dstX)) * 4;
            dst[0] = palette[size_t(index) * 3 + 0];
            dst[1] = palette[size_t(index) * 3 + 1];
            dst[2] = palette[size_t(index) * 3 + 2];
            dst[3] = 255;
        }
    }
    if (!anyTransparent) {
        for (size_t i = 0; i < out.samples.size(); i += 4)
            if (out.samples[i + 3] == 0) out.samples[i + 3] = 255;
    }
    out.alpha = anyTransparent;
    return true;
}

} // namespace prisma
