#include "paint/psdreader.h"
#include "paint/document.h"
#include "paint/threadpool.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <variant>
#include <vector>

namespace prisma {

namespace {

class ByteReader {
public:
    ByteReader(const uint8_t* data, size_t size) : data_(data), size_(size) {}

    size_t pos() const { return pos_; }
    size_t size() const { return size_; }
    size_t remaining() const { return pos_ <= size_ ? size_ - pos_ : 0; }
    bool seek(size_t p) {
        if (p > size_) return false;
        pos_ = p;
        return true;
    }
    bool skip(size_t n) {
        if (n > remaining()) return false;
        pos_ += n;
        return true;
    }

    bool readBytes(void* dst, size_t n) {
        if (n > remaining()) return false;
        if (n > 0) std::memcpy(dst, data_ + pos_, n);
        pos_ += n;
        return true;
    }

    bool readU8(uint8_t& out) {
        if (remaining() < 1) return false;
        out = data_[pos_++];
        return true;
    }

    bool readU16(uint16_t& out) {
        if (remaining() < 2) return false;
        out = static_cast<uint16_t>((uint16_t(data_[pos_]) << 8) | uint16_t(data_[pos_ + 1]));
        pos_ += 2;
        return true;
    }

    bool readI16(int16_t& out) {
        uint16_t u = 0;
        if (!readU16(u)) return false;
        out = static_cast<int16_t>(u);
        return true;
    }

    bool readU32(uint32_t& out) {
        if (remaining() < 4) return false;
        out = (uint32_t(data_[pos_]) << 24) |
              (uint32_t(data_[pos_ + 1]) << 16) |
              (uint32_t(data_[pos_ + 2]) << 8) |
              uint32_t(data_[pos_ + 3]);
        pos_ += 4;
        return true;
    }

    bool readI32(int32_t& out) {
        uint32_t u = 0;
        if (!readU32(u)) return false;
        out = static_cast<int32_t>(u);
        return true;
    }

    bool readU64(uint64_t& out) {
        uint32_t hi = 0, lo = 0;
        if (!readU32(hi) || !readU32(lo)) return false;
        out = (uint64_t(hi) << 32) | uint64_t(lo);
        return true;
    }

    bool readLen(bool psb, uint64_t& out) {
        if (psb) return readU64(out);
        uint32_t u = 0;
        if (!readU32(u)) return false;
        out = u;
        return true;
    }

    const uint8_t* ptr() const { return data_ + pos_; }

private:
    const uint8_t* data_ = nullptr;
    size_t size_ = 0;
    size_t pos_ = 0;
};

BlendMode mapPsdBlend(const char key[4]) {
    auto eq = [&](const char* k) { return std::memcmp(key, k, 4) == 0; };
    if (eq("norm") || eq("pass")) return BlendMode::Normal;
    if (eq("dark")) return BlendMode::Darken;
    if (eq("mul ")) return BlendMode::Multiply;
    if (eq("idiv")) return BlendMode::ColorBurn;
    if (eq("lbrn")) return BlendMode::LinearBurn;
    if (eq("dkCl")) return BlendMode::DarkerColor;
    if (eq("lite")) return BlendMode::Lighten;
    if (eq("scrn")) return BlendMode::Screen;
    if (eq("div ")) return BlendMode::ColorDodge;
    if (eq("lddg")) return BlendMode::LuminosityShineSai;
    if (eq("lgCl")) return BlendMode::LighterColor;
    if (eq("over")) return BlendMode::Overlay;
    if (eq("sLit")) return BlendMode::SoftLight;
    if (eq("hLit")) return BlendMode::HardLight;
    if (eq("vLit")) return BlendMode::VividLight;
    if (eq("lLit")) return BlendMode::LinearLight;
    if (eq("pLit")) return BlendMode::PinLight;
    if (eq("hMix")) return BlendMode::HardMix;
    if (eq("diff")) return BlendMode::Difference;
    if (eq("smud")) return BlendMode::Exclusion;
    if (eq("fsub")) return BlendMode::Subtract;
    if (eq("fdiv")) return BlendMode::Divide;
    if (eq("hue ")) return BlendMode::Hue;
    if (eq("sat ")) return BlendMode::Saturation;
    if (eq("colr")) return BlendMode::Color;
    if (eq("lum ")) return BlendMode::Luminosity;
    return BlendMode::Normal;
}

std::string utf16BeToUtf8(const uint8_t* data, uint32_t charCount) {
    std::string out;
    out.reserve(charCount);
    for (uint32_t i = 0; i < charCount; ++i) {
        uint16_t ch = static_cast<uint16_t>((uint16_t(data[i * 2]) << 8) | uint16_t(data[i * 2 + 1]));
        if (ch == 0) break;
        if (ch < 0x80) {
            out.push_back(static_cast<char>(ch));
        } else if (ch < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (ch >> 6)));
            out.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xE0 | (ch >> 12)));
            out.push_back(static_cast<char>(0x80 | ((ch >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
        }
    }
    return out;
}

bool decodePackBitsRow(const uint8_t* src, size_t srcLen, uint8_t* dst, size_t dstLen) {
    size_t sp = 0;
    size_t dp = 0;
    while (sp < srcLen && dp < dstLen) {
        const int8_t n = static_cast<int8_t>(src[sp++]);
        if (n >= 0) {
            const size_t count = static_cast<size_t>(n) + 1;
            const size_t avail = std::min(count, std::min(srcLen - sp, dstLen - dp));
            std::memcpy(dst + dp, src + sp, avail);
            sp += avail;
            dp += avail;
        } else if (n != -128) {
            if (sp >= srcLen) break;
            const uint8_t val = src[sp++];
            const size_t count = static_cast<size_t>(1 - static_cast<int>(n));
            const size_t avail = std::min(count, dstLen - dp);
            std::memset(dst + dp, val, avail);
            dp += avail;
        }
    }
    if (dp < dstLen) {
        std::memset(dst + dp, 0, dstLen - dp);
    }
    return true;
}

bool decodeChannelPlane(const uint8_t* payload, size_t payloadLen,
                        int w, int h, int depthBits, bool psb,
                        std::vector<uint8_t>& out8) {
    out8.assign(static_cast<size_t>(w) * static_cast<size_t>(h), 0u);
    if (w <= 0 || h <= 0 || payloadLen < 2) return true;

    ByteReader r(payload, payloadLen);
    uint16_t compression = 0;
    if (!r.readU16(compression)) return false;

    const size_t bytesPerSample = (depthBits == 16) ? 2u : 1u;
    const size_t rowBytes = static_cast<size_t>(w) * bytesPerSample;
    const size_t totalBytes = rowBytes * static_cast<size_t>(h);

    std::vector<uint8_t> raw;
    if (compression == 0) {
        raw.assign(totalBytes, 0u);
        const size_t avail = std::min(totalBytes, r.remaining());
        if (avail > 0) std::memcpy(raw.data(), r.ptr(), avail);
    } else if (compression == 1) {
        // PackBits RLE: row byte counts followed by RLE rows.
        std::vector<uint32_t> rowCounts(static_cast<size_t>(h), 0u);
        for (int y = 0; y < h; ++y) {
            if (psb) {
                uint32_t c = 0;
                if (!r.readU32(c)) return false;
                rowCounts[static_cast<size_t>(y)] = c;
            } else {
                uint16_t c = 0;
                if (!r.readU16(c)) return false;
                rowCounts[static_cast<size_t>(y)] = c;
            }
        }
        raw.assign(totalBytes, 0u);
        for (int y = 0; y < h; ++y) {
            const uint32_t rc = rowCounts[static_cast<size_t>(y)];
            if (rc > r.remaining()) break;
            decodePackBitsRow(r.ptr(), rc, raw.data() + static_cast<size_t>(y) * rowBytes, rowBytes);
            r.skip(rc);
        }
    } else {
        // Unsupported compression (e.g., ZIP without zlib decoder path): leave transparent.
        return true;
    }

    if (depthBits == 8) {
        out8 = std::move(raw);
    } else if (depthBits == 16) {
        // Big-endian 16-bit -> 8-bit high byte.
        const size_t pxCount = static_cast<size_t>(w) * static_cast<size_t>(h);
        for (size_t i = 0; i < pxCount; ++i) {
            out8[i] = raw[i * 2];
        }
    }
    return true;
}

void assembleRgba(int w, int h, uint16_t colorMode,
                  const std::vector<uint8_t>* chR,
                  const std::vector<uint8_t>* chG,
                  const std::vector<uint8_t>* chB,
                  const std::vector<uint8_t>* chK,
                  const std::vector<uint8_t>* chA,
                  std::vector<uint8_t>& outRgba) {
    const size_t pxCount = static_cast<size_t>(w) * static_cast<size_t>(h);
    outRgba.resize(pxCount * 4u);

    for (size_t i = 0; i < pxCount; ++i) {
        uint8_t r = 0, g = 0, b = 0, a = 255;
        if (colorMode == 1) { // Grayscale
            const uint8_t v = (chR && i < chR->size()) ? (*chR)[i] : 0u;
            r = g = b = v;
        } else if (colorMode == 4) { // CMYK (PSD stores inverted 255 - C/M/Y/K)
            const float c = 1.0f - ((chR && i < chR->size()) ? (*chR)[i] : 255u) / 255.0f;
            const float m = 1.0f - ((chG && i < chG->size()) ? (*chG)[i] : 255u) / 255.0f;
            const float y = 1.0f - ((chB && i < chB->size()) ? (*chB)[i] : 255u) / 255.0f;
            const float k = 1.0f - ((chK && i < chK->size()) ? (*chK)[i] : 255u) / 255.0f;
            r = static_cast<uint8_t>(std::clamp(static_cast<int>(255.0f * (1.0f - c) * (1.0f - k) + 0.5f), 0, 255));
            g = static_cast<uint8_t>(std::clamp(static_cast<int>(255.0f * (1.0f - m) * (1.0f - k) + 0.5f), 0, 255));
            b = static_cast<uint8_t>(std::clamp(static_cast<int>(255.0f * (1.0f - y) * (1.0f - k) + 0.5f), 0, 255));
        } else { // RGB
            r = (chR && i < chR->size()) ? (*chR)[i] : 0u;
            g = (chG && i < chG->size()) ? (*chG)[i] : 0u;
            b = (chB && i < chB->size()) ? (*chB)[i] : 0u;
        }
        if (chA && i < chA->size()) a = (*chA)[i];

        outRgba[i * 4 + 0] = r;
        outRgba[i * 4 + 1] = g;
        outRgba[i * 4 + 2] = b;
        outRgba[i * 4 + 3] = a;
    }
}

bool decodeMergedImageSection(ByteReader& r, int w, int h, int channels, int depthBits,
                              uint16_t colorMode, bool psb, std::vector<uint8_t>& outRgba) {
    if (r.remaining() < 2 || w <= 0 || h <= 0 || channels <= 0) return false;
    uint16_t compression = 0;
    if (!r.readU16(compression)) return false;

    const size_t bytesPerSample = (depthBits == 16) ? 2u : 1u;
    const size_t rowBytes = static_cast<size_t>(w) * bytesPerSample;
    const size_t planeBytes = rowBytes * static_cast<size_t>(h);
    const int readCh = std::min(channels, 5);

    std::vector<std::vector<uint8_t>> planes(static_cast<size_t>(readCh));
    if (compression == 0) {
        for (int c = 0; c < readCh; ++c) {
            std::vector<uint8_t> raw(planeBytes, 0u);
            const size_t avail = std::min(planeBytes, r.remaining());
            if (avail > 0) std::memcpy(raw.data(), r.ptr(), avail);
            r.skip(avail);

            if (depthBits == 8) {
                planes[static_cast<size_t>(c)] = std::move(raw);
            } else {
                const size_t pxCount = static_cast<size_t>(w) * static_cast<size_t>(h);
                planes[static_cast<size_t>(c)].resize(pxCount);
                for (size_t i = 0; i < pxCount; ++i) planes[static_cast<size_t>(c)][i] = raw[i * 2];
            }
        }
    } else if (compression == 1) {
        // PackBits: all channel row lengths first (channels * h), then channel data.
        const size_t totalRows = static_cast<size_t>(channels) * static_cast<size_t>(h);
        std::vector<uint32_t> rowCounts(totalRows, 0u);
        for (size_t i = 0; i < totalRows; ++i) {
            if (psb) {
                uint32_t rc = 0;
                if (!r.readU32(rc)) return false;
                rowCounts[i] = rc;
            } else {
                uint16_t rc = 0;
                if (!r.readU16(rc)) return false;
                rowCounts[i] = rc;
            }
        }
        for (int c = 0; c < channels; ++c) {
            std::vector<uint8_t> raw;
            if (c < readCh) raw.assign(planeBytes, 0u);
            for (int y = 0; y < h; ++y) {
                const uint32_t rc = rowCounts[static_cast<size_t>(c) * h + y];
                if (rc > r.remaining()) break;
                if (c < readCh) {
                    decodePackBitsRow(r.ptr(), rc, raw.data() + static_cast<size_t>(y) * rowBytes, rowBytes);
                }
                r.skip(rc);
            }
            if (c < readCh) {
                if (depthBits == 8) {
                    planes[static_cast<size_t>(c)] = std::move(raw);
                } else {
                    const size_t pxCount = static_cast<size_t>(w) * static_cast<size_t>(h);
                    planes[static_cast<size_t>(c)].resize(pxCount);
                    for (size_t i = 0; i < pxCount; ++i) planes[static_cast<size_t>(c)][i] = raw[i * 2];
                }
            }
        }
    } else {
        return false;
    }

    const std::vector<uint8_t>* chR = planes.size() > 0 ? &planes[0] : nullptr;
    const std::vector<uint8_t>* chG = planes.size() > 1 ? &planes[1] : nullptr;
    const std::vector<uint8_t>* chB = planes.size() > 2 ? &planes[2] : nullptr;
    const std::vector<uint8_t>* chK = (colorMode == 4 && planes.size() > 3) ? &planes[3] : nullptr;
    const std::vector<uint8_t>* chA = nullptr;
    if (colorMode == 1 && planes.size() > 1) chA = &planes[1];
    else if (colorMode == 3 && planes.size() > 3) chA = &planes[3];
    else if (colorMode == 4 && planes.size() > 4) chA = &planes[4];

    assembleRgba(w, h, colorMode, chR, chG, chB, chK, chA, outRgba);
    return true;
}

void assemblePlanesToTileGrid(int ox, int oy, int w, int h, uint16_t colorMode,
                              const std::vector<uint8_t>* chR,
                              const std::vector<uint8_t>* chG,
                              const std::vector<uint8_t>* chB,
                              const std::vector<uint8_t>* chK,
                              const std::vector<uint8_t>* chA,
                              TileGrid<4, uint8_t>& grid) {
    if (w <= 0 || h <= 0) return;
    constexpr int TS = kTileSize;
    const int tx0 = tileOf(ox);
    const int tx1 = tileOf(ox + w - 1);
    const int ty0 = tileOf(oy);
    const int ty1 = tileOf(oy + h - 1);

    const uint8_t* pR = (chR && chR->size() >= static_cast<size_t>(w) * static_cast<size_t>(h)) ? chR->data() : nullptr;
    const uint8_t* pG = (chG && chG->size() >= static_cast<size_t>(w) * static_cast<size_t>(h)) ? chG->data() : nullptr;
    const uint8_t* pB = (chB && chB->size() >= static_cast<size_t>(w) * static_cast<size_t>(h)) ? chB->data() : nullptr;
    const uint8_t* pK = (chK && chK->size() >= static_cast<size_t>(w) * static_cast<size_t>(h)) ? chK->data() : nullptr;
    const uint8_t* pA = (chA && chA->size() >= static_cast<size_t>(w) * static_cast<size_t>(h)) ? chA->data() : nullptr;

    for (int ty = ty0; ty <= ty1; ++ty) {
        const int py0 = std::max(oy, ty * TS);
        const int py1 = std::min(oy + h, (ty + 1) * TS);
        for (int tx = tx0; tx <= tx1; ++tx) {
            const int px0 = std::max(ox, tx * TS);
            const int px1 = std::min(ox + w, (tx + 1) * TS);
            const int span = px1 - px0;

            // Fast alpha scan: skip completely transparent 64x64 tiles without allocating!
            if (pA) {
                bool anyOpaque = false;
                for (int y = py0; y < py1 && !anyOpaque; ++y) {
                    const uint8_t* aRow = pA + static_cast<size_t>(y - oy) * static_cast<size_t>(w) +
                                          static_cast<size_t>(px0 - ox);
                    int x = 0;
                    for (; x + 8 <= span; x += 8) {
                        uint64_t chunk = 0;
                        std::memcpy(&chunk, aRow + x, sizeof(chunk));
                        if (chunk != 0ull) { anyOpaque = true; break; }
                    }
                    for (; x < span && !anyOpaque; ++x) {
                        if (aRow[x] != 0u) { anyOpaque = true; break; }
                    }
                }
                if (!anyOpaque) continue;
            }

            grid.include(px0, py0);
            grid.include(px1 - 1, py1 - 1);
            uint8_t* tileData = grid.ensureTile(tx, ty).data();
            const int dstX0 = px0 - tx * TS;

            if (colorMode == 3) { // RGB fast path
                for (int y = py0; y < py1; ++y) {
                    const size_t srcOff = static_cast<size_t>(y - oy) * static_cast<size_t>(w) +
                                          static_cast<size_t>(px0 - ox);
                    uint8_t* dst = tileData + (static_cast<size_t>(y - ty * TS) * TS + static_cast<size_t>(dstX0)) * 4u;
                    const uint8_t* sR = pR ? (pR + srcOff) : nullptr;
                    const uint8_t* sG = pG ? (pG + srcOff) : nullptr;
                    const uint8_t* sB = pB ? (pB + srcOff) : nullptr;
                    const uint8_t* sA = pA ? (pA + srcOff) : nullptr;
                    for (int x = 0; x < span; ++x) {
                        const uint8_t a = sA ? sA[x] : 255u;
                        if (a == 0u) continue;
                        uint8_t* dp = dst + static_cast<size_t>(x) * 4u;
                        dp[0] = sR ? sR[x] : 0u;
                        dp[1] = sG ? sG[x] : 0u;
                        dp[2] = sB ? sB[x] : 0u;
                        dp[3] = a;
                    }
                }
            } else if (colorMode == 1) { // Grayscale
                for (int y = py0; y < py1; ++y) {
                    const size_t srcOff = static_cast<size_t>(y - oy) * static_cast<size_t>(w) +
                                          static_cast<size_t>(px0 - ox);
                    uint8_t* dst = tileData + (static_cast<size_t>(y - ty * TS) * TS + static_cast<size_t>(dstX0)) * 4u;
                    const uint8_t* sR = pR ? (pR + srcOff) : nullptr;
                    const uint8_t* sA = pA ? (pA + srcOff) : nullptr;
                    for (int x = 0; x < span; ++x) {
                        const uint8_t a = sA ? sA[x] : 255u;
                        if (a == 0u) continue;
                        const uint8_t v = sR ? sR[x] : 0u;
                        uint8_t* dp = dst + static_cast<size_t>(x) * 4u;
                        dp[0] = v; dp[1] = v; dp[2] = v; dp[3] = a;
                    }
                }
            } else { // CMYK (PSD stores inverted 255 - C/M/Y/K)
                for (int y = py0; y < py1; ++y) {
                    const size_t srcOff = static_cast<size_t>(y - oy) * static_cast<size_t>(w) +
                                          static_cast<size_t>(px0 - ox);
                    uint8_t* dst = tileData + (static_cast<size_t>(y - ty * TS) * TS + static_cast<size_t>(dstX0)) * 4u;
                    for (int x = 0; x < span; ++x) {
                        const size_t si = srcOff + static_cast<size_t>(x);
                        const uint8_t a = pA ? pA[si] : 255u;
                        if (a == 0u) continue;
                        const float c = 1.0f - (pR ? pR[si] : 255u) / 255.0f;
                        const float m = 1.0f - (pG ? pG[si] : 255u) / 255.0f;
                        const float yv = 1.0f - (pB ? pB[si] : 255u) / 255.0f;
                        const float k = 1.0f - (pK ? pK[si] : 255u) / 255.0f;
                        uint8_t* dp = dst + static_cast<size_t>(x) * 4u;
                        dp[0] = static_cast<uint8_t>(std::clamp(static_cast<int>(255.0f * (1.0f - c) * (1.0f - k) + 0.5f), 0, 255));
                        dp[1] = static_cast<uint8_t>(std::clamp(static_cast<int>(255.0f * (1.0f - m) * (1.0f - k) + 0.5f), 0, 255));
                        dp[2] = static_cast<uint8_t>(std::clamp(static_cast<int>(255.0f * (1.0f - yv) * (1.0f - k) + 0.5f), 0, 255));
                        dp[3] = a;
                    }
                }
            }
        }
    }
}

struct ParsedChannelSlice {
    int16_t id = 0;
    const uint8_t* payload = nullptr;
    size_t length = 0;
};

struct ParsedLayerRec {
    PsdLayer layer;
    std::vector<ParsedChannelSlice> channels;
};

struct ParsedPsdFile {
    std::vector<uint8_t> bytes;
    int width = 0;
    int height = 0;
    double dpi = 72.0;
    uint16_t channels = 0;
    uint16_t depth = 8;
    uint16_t colorMode = 3;
    bool psb = false;
    size_t mergedSectionOffset = 0;
    std::vector<ParsedLayerRec> rawLayers;
};

bool parsePsdStructure(const std::string& pathUtf8, ParsedPsdFile& pf, std::string& error) {
    std::ifstream fs(pathUtf8, std::ios::binary | std::ios::ate);
    if (!fs) {
        error = "could not open PSD file";
        return false;
    }
    const std::streamsize fileSize = fs.tellg();
    if (fileSize < 26) {
        error = "file is too small to be a PSD";
        return false;
    }
    fs.seekg(0, std::ios::beg);
    pf.bytes.resize(static_cast<size_t>(fileSize));
    if (!fs.read(reinterpret_cast<char*>(pf.bytes.data()), fileSize)) {
        error = "failed to read PSD file bytes";
        return false;
    }

    ByteReader r(pf.bytes.data(), pf.bytes.size());

    // 1) File Header Section (26 bytes)
    char sig[4]{};
    uint16_t version = 0;
    uint32_t height = 0;
    uint32_t width = 0;
    if (!r.readBytes(sig, 4) || std::memcmp(sig, "8BPS", 4) != 0) {
        error = "not a valid PSD file (missing 8BPS signature)";
        return false;
    }
    if (!r.readU16(version) || (version != 1 && version != 2)) {
        error = "unsupported PSD version";
        return false;
    }
    pf.psb = (version == 2);
    if (!r.skip(6) || !r.readU16(pf.channels) || !r.readU32(height) || !r.readU32(width) ||
        !r.readU16(pf.depth) || !r.readU16(pf.colorMode)) {
        error = "truncated PSD header";
        return false;
    }
    if (width == 0 || height == 0 || width > 32768 || height > 32768) {
        error = "unsupported PSD dimensions";
        return false;
    }
    if (pf.depth != 8 && pf.depth != 16) {
        error = "only 8-bit and 16-bit PSD files are supported";
        return false;
    }
    if (pf.colorMode != 1 && pf.colorMode != 3 && pf.colorMode != 4) {
        error = "only RGB, Grayscale, and CMYK PSD color modes are supported";
        return false;
    }
    pf.width = static_cast<int>(width);
    pf.height = static_cast<int>(height);
    pf.dpi = 72.0;

    // 2) Color Mode Data Section (skip)
    uint32_t colorModeLen = 0;
    if (!r.readU32(colorModeLen) || !r.skip(colorModeLen)) {
        error = "truncated PSD color mode data";
        return false;
    }

    // 3) Image Resources Section (parse 1005 ResolutionInfo for DPI)
    uint32_t resLen = 0;
    if (!r.readU32(resLen) || resLen > r.remaining()) {
        error = "truncated PSD image resources";
        return false;
    }
    const size_t resEnd = r.pos() + resLen;
    while (r.pos() + 12 <= resEnd) {
        char rSig[4]{};
        uint16_t resId = 0;
        uint8_t nameLen = 0;
        if (!r.readBytes(rSig, 4) || std::memcmp(rSig, "8BIM", 4) != 0) break;
        if (!r.readU16(resId) || !r.readU8(nameLen)) break;
        const size_t namePad = ((size_t(nameLen) + 1) & 1u) ? 1u : 0u;
        if (!r.skip(nameLen + namePad)) break;
        uint32_t blockLen = 0;
        if (!r.readU32(blockLen)) break;
        const size_t blockStart = r.pos();
        if (resId == 1005 && blockLen >= 8 && blockStart + blockLen <= resEnd) {
            uint32_t hResFixed = 0;
            if (r.readU32(hResFixed) && hResFixed > 0) {
                const double dpi = static_cast<double>(hResFixed) / 65536.0;
                if (dpi >= 1.0 && dpi <= 2400.0) pf.dpi = dpi;
            }
        }
        const size_t paddedLen = blockLen + (blockLen & 1u);
        if (!r.seek(blockStart + paddedLen)) break;
    }
    r.seek(resEnd);

    // 4) Layer and Mask Information Section
    uint64_t layerMaskLen = 0;
    if (!r.readLen(pf.psb, layerMaskLen) || layerMaskLen > r.remaining()) {
        error = "truncated PSD layer and mask section";
        return false;
    }
    const size_t layerMaskEnd = r.pos() + static_cast<size_t>(layerMaskLen);

    if (layerMaskLen > 0) {
        uint64_t layerInfoLen = 0;
        if (r.readLen(pf.psb, layerInfoLen) && layerInfoLen > 0 && r.pos() + layerInfoLen <= layerMaskEnd) {
            const size_t layerInfoEnd = r.pos() + static_cast<size_t>(layerInfoLen);
            int16_t layerCountSigned = 0;
            if (r.readI16(layerCountSigned)) {
                const int layerCount = std::abs(static_cast<int>(layerCountSigned));
                pf.rawLayers.reserve(static_cast<size_t>(layerCount));

                for (int i = 0; i < layerCount; ++i) {
                    int32_t top = 0, left = 0, bottom = 0, right = 0;
                    uint16_t chCount = 0;
                    if (!r.readI32(top) || !r.readI32(left) || !r.readI32(bottom) || !r.readI32(right) ||
                        !r.readU16(chCount)) {
                        break;
                    }

                    ParsedLayerRec rec;
                    rec.layer.left = left;
                    rec.layer.top = top;
                    rec.layer.width = std::max(0, right - left);
                    rec.layer.height = std::max(0, bottom - top);
                    rec.channels.resize(chCount);
                    for (uint16_t c = 0; c < chCount; ++c) {
                        uint64_t clen = 0;
                        if (!r.readI16(rec.channels[c].id) || !r.readLen(pf.psb, clen)) {
                            error = "truncated PSD channel record";
                            return false;
                        }
                        rec.channels[c].length = static_cast<size_t>(clen);
                    }

                    char blendSig[4]{};
                    char blendKey[4]{};
                    uint8_t opacity = 255;
                    uint8_t clipping = 0;
                    uint8_t flags = 0;
                    uint8_t filler = 0;
                    uint32_t extraLen = 0;
                    if (!r.readBytes(blendSig, 4) || !r.readBytes(blendKey, 4) ||
                        !r.readU8(opacity) || !r.readU8(clipping) || !r.readU8(flags) ||
                        !r.readU8(filler) || !r.readU32(extraLen)) {
                        error = "truncated PSD layer attributes";
                        return false;
                    }

                    rec.layer.blend = mapPsdBlend(blendKey);
                    rec.layer.opacity = opacity / 255.0f;
                    rec.layer.clipped = (clipping != 0);
                    rec.layer.visible = ((flags & 0x02u) == 0u);

                    const size_t extraEnd = r.pos() + extraLen;
                    if (extraEnd > layerInfoEnd) {
                        error = "PSD layer extra data out of bounds";
                        return false;
                    }

                    uint32_t maskDataLen = 0;
                    if (r.readU32(maskDataLen)) r.skip(maskDataLen);
                    uint32_t blendRangeLen = 0;
                    if (r.readU32(blendRangeLen)) r.skip(blendRangeLen);

                    uint8_t nameLen = 0;
                    if (r.readU8(nameLen) && r.pos() + nameLen <= extraEnd) {
                        rec.layer.name.assign(reinterpret_cast<const char*>(r.ptr()), nameLen);
                        r.skip(nameLen);
                        const size_t totalName = size_t(nameLen) + 1;
                        const size_t pad = (4u - (totalName & 3u)) & 3u;
                        r.skip(pad);
                    }

                    while (r.pos() + 12 <= extraEnd) {
                        char aSig[4]{};
                        char aKey[4]{};
                        if (!r.readBytes(aSig, 4) || !r.readBytes(aKey, 4)) break;
                        if (std::memcmp(aSig, "8BIM", 4) != 0 && std::memcmp(aSig, "8B64", 4) != 0) break;

                        bool isLong = false;
                        if (pf.psb) {
                            auto eq = [&](const char* k) { return std::memcmp(aKey, k, 4) == 0; };
                            isLong = eq("LMsk") || eq("Lr16") || eq("Lr32") || eq("Layr") || eq("Mt16") ||
                                     eq("Mt32") || eq("Mtrn") || eq("Alph") || eq("FMsk") || eq("lnk2") ||
                                     eq("FEid") || eq("FXid") || eq("PxSD");
                        }
                        uint64_t aLen = 0;
                        if (!r.readLen(isLong, aLen)) break;
                        const size_t aStart = r.pos();
                        if (aStart + aLen > extraEnd) break;

                        if (std::memcmp(aKey, "luni", 4) == 0 && aLen >= 4) {
                            uint32_t uChars = 0;
                            if (r.readU32(uChars) && r.pos() + size_t(uChars) * 2 <= aStart + aLen) {
                                std::string uName = utf16BeToUtf8(r.ptr(), uChars);
                                if (!uName.empty()) rec.layer.name = std::move(uName);
                            }
                        } else if ((std::memcmp(aKey, "lsct", 4) == 0 || std::memcmp(aKey, "lsdk", 4) == 0) &&
                                   aLen >= 4) {
                            uint32_t secType = 0;
                            if (r.readU32(secType)) {
                                if (secType == 1 || secType == 2) {
                                    rec.layer.isFolder = true;
                                    rec.layer.expanded = (secType == 1);
                                } else if (secType == 3) {
                                    rec.layer.isDivider = true;
                                }
                            }
                            if (aLen >= 12) {
                                char sSig[4]{};
                                char sBlend[4]{};
                                if (r.readBytes(sSig, 4) && std::memcmp(sSig, "8BIM", 4) == 0 &&
                                    r.readBytes(sBlend, 4)) {
                                    rec.layer.blend = mapPsdBlend(sBlend);
                                }
                            }
                        }

                        const size_t paddedALen = static_cast<size_t>(aLen) + ((aLen & 1u) ? 1u : 0u);
                        r.seek(std::min(extraEnd, aStart + paddedALen));
                    }

                    r.seek(extraEnd);
                    if (rec.layer.name.empty()) {
                        rec.layer.name = rec.layer.isFolder ? "Folder" : ("Layer " + std::to_string(i + 1));
                    }
                    pf.rawLayers.push_back(std::move(rec));
                }

                // Record byte-slice pointers for every layer's channels so decoding can run in parallel.
                for (ParsedLayerRec& rec : pf.rawLayers) {
                    for (ParsedChannelSlice& ch : rec.channels) {
                        if (ch.length > r.remaining()) {
                            ch.payload = nullptr;
                            ch.length = 0;
                            r.seek(layerInfoEnd);
                            break;
                        }
                        ch.payload = r.ptr();
                        r.skip(ch.length);
                    }
                }
            }
        }
    }

    pf.mergedSectionOffset = layerMaskEnd;
    return true;
}

} // namespace

bool PsdReader::read(const std::string& pathUtf8, PsdImport& out, std::string& error) {
    out = PsdImport{};
    ParsedPsdFile pf;
    if (!parsePsdStructure(pathUtf8, pf, error)) return false;

    out.width = pf.width;
    out.height = pf.height;
    out.dpi = pf.dpi;

    // Decode all raster layers concurrently across CPU cores.
    if (!pf.rawLayers.empty()) {
        PaintThreadPool::instance().parallelFor(pf.rawLayers.size(), 1, [&](size_t li) {
            ParsedLayerRec& rec = pf.rawLayers[li];
            const int lw = rec.layer.width;
            const int lh = rec.layer.height;
            if (rec.layer.isFolder || rec.layer.isDivider || lw <= 0 || lh <= 0) return;

            std::vector<uint8_t> chR, chG, chB, chK, chA;
            bool hasR = false, hasG = false, hasB = false, hasK = false, hasA = false;
            for (const ParsedChannelSlice& ch : rec.channels) {
                if (!ch.payload || ch.length == 0) continue;
                if (ch.id == 0)       { hasR = decodeChannelPlane(ch.payload, ch.length, lw, lh, pf.depth, pf.psb, chR); }
                else if (ch.id == 1)  { hasG = decodeChannelPlane(ch.payload, ch.length, lw, lh, pf.depth, pf.psb, chG); }
                else if (ch.id == 2)  { hasB = decodeChannelPlane(ch.payload, ch.length, lw, lh, pf.depth, pf.psb, chB); }
                else if (ch.id == 3)  { hasK = decodeChannelPlane(ch.payload, ch.length, lw, lh, pf.depth, pf.psb, chK); }
                else if (ch.id == -1) { hasA = decodeChannelPlane(ch.payload, ch.length, lw, lh, pf.depth, pf.psb, chA); }
            }
            assembleRgba(lw, lh, pf.colorMode,
                         hasR ? &chR : nullptr,
                         hasG ? &chG : nullptr,
                         hasB ? &chB : nullptr,
                         hasK ? &chK : nullptr,
                         hasA ? &chA : nullptr,
                         rec.layer.rgba);
        });

        // Reconstruct Prisma folder parent indices (walk top-to-bottom, strip lsct divider=3 rows).
        std::vector<int> rawToOut(pf.rawLayers.size(), -1);
        for (size_t i = 0; i < pf.rawLayers.size(); ++i) {
            if (pf.rawLayers[i].layer.isDivider) continue;
            rawToOut[i] = static_cast<int>(out.layers.size());
            out.layers.push_back(std::move(pf.rawLayers[i].layer));
        }
        std::vector<int> folderStack;
        for (int i = static_cast<int>(pf.rawLayers.size()) - 1; i >= 0; --i) {
            if (pf.rawLayers[static_cast<size_t>(i)].layer.isDivider) {
                if (!folderStack.empty()) folderStack.pop_back();
                continue;
            }
            const int outIdx = rawToOut[static_cast<size_t>(i)];
            if (outIdx < 0) continue;
            out.layers[static_cast<size_t>(outIdx)].parentIndex = folderStack.empty() ? -1 : folderStack.back();
            if (out.layers[static_cast<size_t>(outIdx)].isFolder) {
                folderStack.push_back(outIdx);
            }
        }
    }

    // 5) Fallback to Merged Image Data Section when PSD has 0 layers (flat PSD).
    if (out.layers.empty()) {
        ByteReader r(pf.bytes.data(), pf.bytes.size());
        r.seek(pf.mergedSectionOffset);
        PsdLayer bg;
        bg.name = "Background";
        bg.left = 0;
        bg.top = 0;
        bg.width = out.width;
        bg.height = out.height;
        if (decodeMergedImageSection(r, out.width, out.height, pf.channels, pf.depth, pf.colorMode, pf.psb, bg.rgba)) {
            out.layers.push_back(std::move(bg));
        }
    }

    return true;
}

bool PsdReader::readIntoDocument(const std::string& pathUtf8, Document& doc, std::string& error) {
    ParsedPsdFile pf;
    if (!parsePsdStructure(pathUtf8, pf, error)) return false;

    doc.reset(pf.width, pf.height, PixelFormat{}, pf.dpi > 0.0 ? pf.dpi : kDefaultDpi);
    doc.layers().clear();

    if (!pf.rawLayers.empty()) {
        std::vector<int> rawToDoc(pf.rawLayers.size(), -1);
        std::vector<size_t> docToRaw;
        docToRaw.reserve(pf.rawLayers.size());

        for (size_t i = 0; i < pf.rawLayers.size(); ++i) {
            const auto& pl = pf.rawLayers[i].layer;
            if (pl.isDivider) continue;
            Layer layer;
            layer.name = pl.name.empty() ? (pl.isFolder ? "Folder" : "Layer") : pl.name;
            layer.visible = pl.visible;
            layer.opacity = pl.opacity;
            layer.blend = pl.blend;
            layer.clipped = pl.clipped;
            layer.kind = pl.isFolder ? LayerKind::Folder : LayerKind::Raster;
            layer.expanded = pl.expanded;
            layer.support = LayerSupport::Full;

            rawToDoc[i] = static_cast<int>(docToRaw.size());
            docToRaw.push_back(i);
            doc.appendLayer(std::move(layer));
        }

        // Reconstruct folder parentId hierarchy (walk top-to-bottom).
        std::vector<uint64_t> folderIdStack;
        for (int i = static_cast<int>(pf.rawLayers.size()) - 1; i >= 0; --i) {
            if (pf.rawLayers[static_cast<size_t>(i)].layer.isDivider) {
                if (!folderIdStack.empty()) folderIdStack.pop_back();
                continue;
            }
            const int dIdx = rawToDoc[static_cast<size_t>(i)];
            if (dIdx < 0) continue;
            Layer& l = doc.layers()[static_cast<size_t>(dIdx)];
            l.parentId = folderIdStack.empty() ? 0 : folderIdStack.back();
            if (l.isFolder()) {
                folderIdStack.push_back(l.id);
            }
        }

        // Decode every raster layer in parallel directly into its own sparse 64x64 TileGrid
        // (zero giant intermediate RGBA buffers, zero per-pixel hash lookups!).
        PaintThreadPool::instance().parallelFor(docToRaw.size(), 1, [&](size_t di) {
            const ParsedLayerRec& rec = pf.rawLayers[docToRaw[di]];
            Layer& dstLayer = doc.layers()[di];
            if (dstLayer.isFolder() || rec.layer.width <= 0 || rec.layer.height <= 0) return;
            auto* grid = std::get_if<TileGrid<4, uint8_t>>(&dstLayer.pixels.data());
            if (!grid) return;

            const int lw = rec.layer.width;
            const int lh = rec.layer.height;
            std::vector<uint8_t> chR, chG, chB, chK, chA;
            bool hasR = false, hasG = false, hasB = false, hasK = false, hasA = false;
            for (const ParsedChannelSlice& ch : rec.channels) {
                if (!ch.payload || ch.length == 0) continue;
                if (ch.id == 0)       { hasR = decodeChannelPlane(ch.payload, ch.length, lw, lh, pf.depth, pf.psb, chR); }
                else if (ch.id == 1)  { hasG = decodeChannelPlane(ch.payload, ch.length, lw, lh, pf.depth, pf.psb, chG); }
                else if (ch.id == 2)  { hasB = decodeChannelPlane(ch.payload, ch.length, lw, lh, pf.depth, pf.psb, chB); }
                else if (ch.id == 3)  { hasK = decodeChannelPlane(ch.payload, ch.length, lw, lh, pf.depth, pf.psb, chK); }
                else if (ch.id == -1) { hasA = decodeChannelPlane(ch.payload, ch.length, lw, lh, pf.depth, pf.psb, chA); }
            }

            assemblePlanesToTileGrid(rec.layer.left, rec.layer.top, lw, lh, pf.colorMode,
                                     hasR ? &chR : nullptr,
                                     hasG ? &chG : nullptr,
                                     hasB ? &chB : nullptr,
                                     hasK ? &chK : nullptr,
                                     hasA ? &chA : nullptr,
                                     *grid);
            ++dstLayer.pixelRevision;
        });
    }

    // Flat PSD fallback (0 layers -> decode Merged Image Data section into Background layer).
    if (doc.count() == 0) {
        Layer& bg = doc.addLayer("Background", 0);
        ByteReader r(pf.bytes.data(), pf.bytes.size());
        r.seek(pf.mergedSectionOffset);
        std::vector<uint8_t> merged;
        if (decodeMergedImageSection(r, pf.width, pf.height, pf.channels, pf.depth, pf.colorMode, pf.psb, merged)) {
            if (auto* grid = std::get_if<TileGrid<4, uint8_t>>(&bg.pixels.data())) {
                const int tilesX = (pf.width + kTileSize - 1) / kTileSize;
                const int tilesY = (pf.height + kTileSize - 1) / kTileSize;
                grid->include(0, 0);
                grid->include(pf.width - 1, pf.height - 1);
                for (int ty = 0; ty < tilesY; ++ty) {
                    const int y0 = ty * kTileSize;
                    const int rows = std::min(kTileSize, pf.height - y0);
                    for (int tx = 0; tx < tilesX; ++tx) {
                        const int x0 = tx * kTileSize;
                        const int cols = std::min(kTileSize, pf.width - x0);
                        uint8_t* dst = grid->ensureTile(tx, ty).data();
                        for (int ry = 0; ry < rows; ++ry) {
                            std::memcpy(dst + static_cast<size_t>(ry) * kTileSize * 4u,
                                        merged.data() + (static_cast<size_t>(y0 + ry) * static_cast<size_t>(pf.width) +
                                                         static_cast<size_t>(x0)) * 4u,
                                        static_cast<size_t>(cols) * 4u);
                        }
                    }
                }
                ++bg.pixelRevision;
            }
        }
    }

    doc.setActiveIndex(doc.count() - 1);
    return true;
}

} // namespace prisma
