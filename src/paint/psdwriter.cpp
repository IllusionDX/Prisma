#include "paint/psdwriter.h"

#include "paint/pixelops.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <unordered_map>
#include <vector>

namespace prisma {
namespace {

class ByteWriter {
public:
    std::vector<uint8_t> buf;

    void writeU8(uint8_t v) { buf.push_back(v); }
    void writeI8(int8_t v) { buf.push_back(static_cast<uint8_t>(v)); }

    void writeU16(uint16_t v) {
        buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
        buf.push_back(static_cast<uint8_t>(v & 0xFFu));
    }
    void writeI16(int16_t v) { writeU16(static_cast<uint16_t>(v)); }

    void writeU32(uint32_t v) {
        buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
        buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
        buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
        buf.push_back(static_cast<uint8_t>(v & 0xFFu));
    }
    void writeI32(int32_t v) { writeU32(static_cast<uint32_t>(v)); }

    void writeTag(const char tag[4]) {
        buf.insert(buf.end(), reinterpret_cast<const uint8_t*>(tag),
                   reinterpret_cast<const uint8_t*>(tag) + 4);
    }

    void writeBytes(const void* data, size_t len) {
        if (len == 0) return;
        const auto* p = static_cast<const uint8_t*>(data);
        buf.insert(buf.end(), p, p + len);
    }

    void writeZeros(size_t count) {
        buf.insert(buf.end(), count, 0u);
    }

    void padTo(size_t alignment) {
        if (alignment <= 1) return;
        const size_t rem = buf.size() % alignment;
        if (rem != 0) writeZeros(alignment - rem);
    }
};

const char* blendModeToPsdKey(BlendMode mode) {
    switch (mode) {
    case BlendMode::Normal:             return "norm";
    case BlendMode::Darken:             return "dark";
    case BlendMode::Multiply:           return "mul ";
    case BlendMode::ColorBurn:          return "idiv";
    case BlendMode::LinearBurn:         return "lbrn";
    case BlendMode::DarkerColor:        return "dkCl";
    case BlendMode::Lighten:            return "lite";
    case BlendMode::Screen:             return "scrn";
    case BlendMode::ColorDodge:         return "div ";
    case BlendMode::LuminosityShineSai: return "lddg";
    case BlendMode::LighterColor:       return "lgCl";
    case BlendMode::Overlay:            return "over";
    case BlendMode::SoftLight:          return "sLit";
    case BlendMode::HardLight:          return "hLit";
    case BlendMode::VividLight:         return "vLit";
    case BlendMode::LinearLight:        return "lLit";
    case BlendMode::PinLight:           return "pLit";
    case BlendMode::HardMix:            return "hMix";
    case BlendMode::Difference:         return "diff";
    case BlendMode::Exclusion:          return "smud";
    case BlendMode::Subtract:           return "fsub";
    case BlendMode::Divide:             return "fdiv";
    case BlendMode::Hue:                return "hue ";
    case BlendMode::Saturation:         return "sat ";
    case BlendMode::Color:              return "colr";
    case BlendMode::Luminosity:         return "lum ";
    default:                            return "norm";
    }
}

std::vector<uint16_t> utf8ToUtf16(const std::string& utf8) {
    std::vector<uint16_t> out;
    out.reserve(utf8.size());
    size_t i = 0;
    while (i < utf8.size()) {
        const uint8_t c = static_cast<uint8_t>(utf8[i]);
        uint32_t cp = 0;
        if (c < 0x80) {
            cp = c;
            i += 1;
        } else if ((c & 0xE0) == 0xC0 && i + 1 < utf8.size()) {
            cp = ((c & 0x1Fu) << 6) | (static_cast<uint8_t>(utf8[i + 1]) & 0x3Fu);
            i += 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < utf8.size()) {
            cp = ((c & 0x0Fu) << 12) |
                 ((static_cast<uint8_t>(utf8[i + 1]) & 0x3Fu) << 6) |
                 (static_cast<uint8_t>(utf8[i + 2]) & 0x3Fu);
            i += 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < utf8.size()) {
            cp = ((c & 0x07u) << 18) |
                 ((static_cast<uint8_t>(utf8[i + 1]) & 0x3Fu) << 12) |
                 ((static_cast<uint8_t>(utf8[i + 2]) & 0x3Fu) << 6) |
                 (static_cast<uint8_t>(utf8[i + 3]) & 0x3Fu);
            i += 4;
        } else {
            cp = '?';
            i += 1;
        }
        if (cp <= 0xFFFFu) {
            out.push_back(static_cast<uint16_t>(cp));
        } else {
            cp -= 0x10000u;
            out.push_back(static_cast<uint16_t>(0xD800u | (cp >> 10)));
            out.push_back(static_cast<uint16_t>(0xDC00u | (cp & 0x3FFu)));
        }
    }
    return out;
}

void encodePackBitsRow(const uint8_t* src, size_t len, std::vector<uint8_t>& out) {
    size_t i = 0;
    while (i < len) {
        // Check for a run of >= 3 identical bytes
        size_t run = 1;
        while (i + run < len && run < 128 && src[i + run] == src[i]) ++run;
        if (run >= 3) {
            out.push_back(static_cast<uint8_t>(257u - run)); // -(run - 1)
            out.push_back(src[i]);
            i += run;
            continue;
        }
        // Literal run until a 3-byte repeat or 128 bytes
        const size_t litStart = i;
        while (i < len && (i - litStart) < 128) {
            if (i + 2 < len && src[i] == src[i + 1] && src[i] == src[i + 2]) break;
            ++i;
        }
        const size_t litLen = i - litStart;
        out.push_back(static_cast<uint8_t>(litLen - 1));
        out.insert(out.end(), src + litStart, src + litStart + litLen);
    }
}

// Encodes a single channel plane (width * height samples, 1 or 2 bytes per sample in BE)
// into a PSD channel block (2-byte compression header + payload).
std::vector<uint8_t> encodeChannelPlane(const uint8_t* planeData, int width, int height, int bytesPerSample) {
    ByteWriter w;
    if (width <= 0 || height <= 0) {
        w.writeU16(0); // Raw, empty
        return w.buf;
    }

    const size_t rowBytes = static_cast<size_t>(width) * static_cast<size_t>(bytesPerSample);
    if (bytesPerSample == 1) {
        // PackBits RLE (compression = 1)
        std::vector<uint16_t> rowLengths(static_cast<size_t>(height));
        std::vector<uint8_t> rlePayload;
        rlePayload.reserve(rowBytes * static_cast<size_t>(height) / 2u + 64u);
        for (int y = 0; y < height; ++y) {
            const size_t before = rlePayload.size();
            encodePackBitsRow(planeData + static_cast<size_t>(y) * rowBytes, rowBytes, rlePayload);
            const size_t rowLen = rlePayload.size() - before;
            if (rowLen > 65535u) {
                // Fallback to Raw if a pathological row exceeds 16-bit row count
                ByteWriter raw;
                raw.writeU16(0);
                raw.writeBytes(planeData, rowBytes * static_cast<size_t>(height));
                return raw.buf;
            }
            rowLengths[static_cast<size_t>(y)] = static_cast<uint16_t>(rowLen);
        }
        w.writeU16(1);
        for (uint16_t rl : rowLengths) w.writeU16(rl);
        w.writeBytes(rlePayload.data(), rlePayload.size());
        return w.buf;
    }

    // 16-bit Big-Endian Raw (universal compatibility across Photoshop, CSP, Krita, Live2D)
    w.writeU16(0);
    w.writeBytes(planeData, rowBytes * static_cast<size_t>(height));
    return w.buf;
}

inline uint8_t floatToU8(float v) {
    return static_cast<uint8_t>(std::clamp(v * 255.0f + 0.5f, 0.0f, 255.0f));
}

inline uint16_t floatToU16(float v) {
    return static_cast<uint16_t>(std::clamp(v * 65535.0f + 0.5f, 0.0f, 65535.0f));
}

struct PsdExportRecord {
    bool isDivider = false;
    bool isFolder = false;
    bool expanded = true;
    std::string name;
    bool visible = true;
    bool clipped = false;
    bool alphaLock = false;
    bool locked = false;
    float opacity = 1.0f;
    BlendMode blend = BlendMode::Normal;

    int left = 0, top = 0, right = 0, bottom = 0; // tight pixel bounds
    bool hasMask = false;
    bool maskEnabled = true;
    uint8_t maskDefaultU8 = 255;

    // Channel IDs and encoded channel blocks (matching order)
    std::vector<int16_t> channelIds;
    std::vector<std::vector<uint8_t>> channelData;
};

void extractTightLayerChannels(const Layer& layer, int docW, int docH, int depthBits,
                               PsdExportRecord& rec) {
    const int bps = (depthBits == 16) ? 2 : 1;

    // 1) Find tight non-transparent bounding box within [0..docW, 0..docH)
    int bx0 = docW, by0 = docH, bx1 = -1, by1 = -1;
    std::visit(
        [&](const auto& grid) {
            using Grid = std::decay_t<decltype(grid)>;
            using T = typename Grid::Channel;
            constexpr int BPP = Grid::kChannels;
            constexpr int AlphaIdx = BPP - 1;
            for (const auto& entry : grid.tiles()) {
                const int tx = keyTileX(entry.first);
                const int ty = keyTileY(entry.first);
                const int x0 = tx * kTileSize;
                const int y0 = ty * kTileSize;
                if (x0 >= docW || y0 >= docH || x0 + kTileSize <= 0 || y0 + kTileSize <= 0) continue;
                const int px0 = std::max(0, x0);
                const int py0 = std::max(0, y0);
                const int px1 = std::min(docW, x0 + kTileSize);
                const int py1 = std::min(docH, y0 + kTileSize);
                const T* data = entry.second.data();
                for (int py = py0; py < py1; ++py) {
                    const int ly = py - y0;
                    for (int px = px0; px < px1; ++px) {
                        const int lx = px - x0;
                        const T* p = data + (static_cast<size_t>(ly) * kTileSize + lx) * BPP;
                        if (ChannelOps<T>::toFloat(p[AlphaIdx]) > 1e-5f) {
                            bx0 = std::min(bx0, px);
                            by0 = std::min(by0, py);
                            bx1 = std::max(bx1, px);
                            by1 = std::max(by1, py);
                        }
                    }
                }
            }
        },
        layer.pixels.data());

    const bool hasPixels = (bx1 >= bx0 && by1 >= by0);
    const int rw = hasPixels ? (bx1 - bx0 + 1) : 0;
    const int rh = hasPixels ? (by1 - by0 + 1) : 0;
    rec.left = hasPixels ? bx0 : 0;
    rec.top = hasPixels ? by0 : 0;
    rec.right = hasPixels ? (bx1 + 1) : 0;
    rec.bottom = hasPixels ? (by1 + 1) : 0;

    const size_t planeBytes = static_cast<size_t>(rw) * static_cast<size_t>(rh) * static_cast<size_t>(bps);
    std::vector<uint8_t> planeA(planeBytes, 0u);
    std::vector<uint8_t> planeR(planeBytes, 0u);
    std::vector<uint8_t> planeG(planeBytes, 0u);
    std::vector<uint8_t> planeB(planeBytes, 0u);

    if (hasPixels) {
        std::visit(
            [&](const auto& grid) {
                using Grid = std::decay_t<decltype(grid)>;
                using T = typename Grid::Channel;
                constexpr int BPP = Grid::kChannels;
                constexpr int C = BPP - 1;
                for (int y = 0; y < rh; ++y) {
                    const int sy = by0 + y;
                    for (int x = 0; x < rw; ++x) {
                        const int sx = bx0 + x;
                        const T* p = grid.at(sx, sy);
                        if (!p) continue;
                        float col[C] = {};
                        float a = 0.0f;
                        loadPixel<BPP, T>(p, col, a);
                        if (a <= 0.0f) continue;
                        float rgb[3];
                        if constexpr (C == 3) {
                            rgb[0] = col[0]; rgb[1] = col[1]; rgb[2] = col[2];
                        } else {
                            cmykToRgb(col, rgb);
                        }
                        const size_t idx = static_cast<size_t>(y) * rw + x;
                        if (bps == 1) {
                            planeR[idx] = floatToU8(rgb[0]);
                            planeG[idx] = floatToU8(rgb[1]);
                            planeB[idx] = floatToU8(rgb[2]);
                            planeA[idx] = floatToU8(a);
                        } else {
                            const uint16_t r16 = floatToU16(rgb[0]);
                            const uint16_t g16 = floatToU16(rgb[1]);
                            const uint16_t b16 = floatToU16(rgb[2]);
                            const uint16_t a16 = floatToU16(a);
                            planeR[idx * 2] = static_cast<uint8_t>(r16 >> 8);
                            planeR[idx * 2 + 1] = static_cast<uint8_t>(r16 & 0xFFu);
                            planeG[idx * 2] = static_cast<uint8_t>(g16 >> 8);
                            planeG[idx * 2 + 1] = static_cast<uint8_t>(g16 & 0xFFu);
                            planeB[idx * 2] = static_cast<uint8_t>(b16 >> 8);
                            planeB[idx * 2 + 1] = static_cast<uint8_t>(b16 & 0xFFu);
                            planeA[idx * 2] = static_cast<uint8_t>(a16 >> 8);
                            planeA[idx * 2 + 1] = static_cast<uint8_t>(a16 & 0xFFu);
                        }
                    }
                }
            },
            layer.pixels.data());
    }

    rec.channelIds = {-1, 0, 1, 2};
    rec.channelData.push_back(encodeChannelPlane(planeA.data(), rw, rh, bps));
    rec.channelData.push_back(encodeChannelPlane(planeR.data(), rw, rh, bps));
    rec.channelData.push_back(encodeChannelPlane(planeG.data(), rw, rh, bps));
    rec.channelData.push_back(encodeChannelPlane(planeB.data(), rw, rh, bps));

    // Optional Layer Mask channel (-2) at full document bounds
    if (layer.hasMask) {
        rec.hasMask = true;
        rec.maskEnabled = layer.maskEnabled;
        rec.maskDefaultU8 = floatToU8(layer.maskDefault);
        const size_t maskBytes = static_cast<size_t>(docW) * static_cast<size_t>(docH) * static_cast<size_t>(bps);
        std::vector<uint8_t> planeM(maskBytes, 0u);
        std::visit(
            [&](const auto& maskGrid) {
                using MT = typename std::decay_t<decltype(maskGrid)>::Channel;
                for (int y = 0; y < docH; ++y) {
                    const int ty = y >> kTileShift;
                    const int ly = y & kTileMask;
                    for (int x = 0; x < docW; ++x) {
                        const auto* tile = maskGrid.tile(x >> kTileShift, ty);
                        const float v = tile
                            ? ChannelOps<MT>::toFloat((*tile)[static_cast<size_t>(ly) * kTileSize + (x & kTileMask)])
                            : layer.maskDefault;
                        const size_t idx = static_cast<size_t>(y) * docW + x;
                        if (bps == 1) {
                            planeM[idx] = floatToU8(v);
                        } else {
                            const uint16_t m16 = floatToU16(v);
                            planeM[idx * 2] = static_cast<uint8_t>(m16 >> 8);
                            planeM[idx * 2 + 1] = static_cast<uint8_t>(m16 & 0xFFu);
                        }
                    }
                }
            },
            layer.mask.data());
        rec.channelIds.push_back(-2);
        rec.channelData.push_back(encodeChannelPlane(planeM.data(), docW, docH, bps));
    }
}

void writeAdditionalBlock(ByteWriter& w, const char key[4], const ByteWriter& payload) {
    w.writeTag("8BIM");
    w.writeTag(key);
    const size_t paddedSize = (payload.buf.size() + 1u) & ~size_t(1u);
    w.writeU32(static_cast<uint32_t>(paddedSize));
    w.writeBytes(payload.buf.data(), payload.buf.size());
    if (paddedSize > payload.buf.size()) w.writeU8(0);
}

} // namespace

bool PsdWriter::write(const Document& doc, const std::string& pathUtf8,
                      bool force8Bit, std::string& error) {
    if (pathUtf8.empty()) {
        error = "Empty output path";
        return false;
    }
    if (!doc.valid() || doc.width() > 30000 || doc.height() > 30000) {
        error = "PSD supports canvas dimensions up to 30000 x 30000 px";
        return false;
    }

    const int docW = doc.width();
    const int docH = doc.height();
    const bool use16 = !force8Bit && doc.pixelFormat().depth != ChannelDepth::Int8;
    const int depthBits = use16 ? 16 : 8;
    const int bps = use16 ? 2 : 1;

    // Ensure host composite is fresh for the flattened Image Data section.
    Document& mutableDoc = const_cast<Document&>(doc);
    mutableDoc.syncAllGpuLayersToHost();
    mutableDoc.ensureHostComposite();
    mutableDoc.recomposite();

    // Build PSD bottom-to-top record list, inserting </Layer group> dividers before each folder's subtree.
    const auto& layers = doc.layers();
    const int count = static_cast<int>(layers.size());
    std::unordered_map<int, std::vector<int>> dividersBeforeIndex;
    for (int i = 0; i < count; ++i) {
        if (layers[static_cast<size_t>(i)].isFolder()) {
            const int start = doc.subtreeStart(i);
            dividersBeforeIndex[start].push_back(i);
        }
    }

    std::vector<PsdExportRecord> records;
    records.reserve(static_cast<size_t>(count) + dividersBeforeIndex.size());

    for (int i = 0; i < count; ++i) {
        // Emit folder bounding dividers in reverse (outermost folder divider first).
        auto it = dividersBeforeIndex.find(i);
        if (it != dividersBeforeIndex.end()) {
            auto& folderIndices = it->second;
            std::sort(folderIndices.begin(), folderIndices.end(), std::greater<int>());
            for (int fIdx : folderIndices) {
                (void)fIdx;
                PsdExportRecord div;
                div.isDivider = true;
                div.name = "</Layer group>";
                div.channelIds = {-1, 0, 1, 2};
                for (int c = 0; c < 4; ++c) div.channelData.push_back(encodeChannelPlane(nullptr, 0, 0, bps));
                records.push_back(std::move(div));
            }
        }

        const Layer& l = layers[static_cast<size_t>(i)];
        PsdExportRecord rec;
        rec.name = l.name.empty() ? ("Layer " + std::to_string(i + 1)) : l.name;
        rec.visible = l.visible;
        rec.clipped = l.clipped;
        rec.alphaLock = l.alphaLock;
        rec.locked = l.locked;
        rec.opacity = l.opacity;
        rec.blend = l.blend;

        if (l.isFolder()) {
            rec.isFolder = true;
            rec.expanded = l.expanded;
            rec.channelIds = {-1, 0, 1, 2};
            for (int c = 0; c < 4; ++c) rec.channelData.push_back(encodeChannelPlane(nullptr, 0, 0, bps));
        } else {
            extractTightLayerChannels(l, docW, docH, depthBits, rec);
        }
        records.push_back(std::move(rec));
    }

    // ---- Assemble PSD binary ----
    ByteWriter file;

    // 1. File Header (26 bytes)
    file.writeTag("8BPS");
    file.writeU16(1);                      // Version 1 (PSD)
    file.writeZeros(6);                    // Reserved
    file.writeU16(4);                      // 4 channels (RGBA)
    file.writeU32(static_cast<uint32_t>(docH));
    file.writeU32(static_cast<uint32_t>(docW));
    file.writeU16(static_cast<uint16_t>(depthBits));
    file.writeU16(3);                      // Color Mode: RGB

    // 2. Color Mode Data Section (empty for RGB)
    file.writeU32(0);

    // 3. Image Resources Section (ResolutionInfo 0x03ED)
    {
        ByteWriter res;
        res.writeTag("8BIM");
        res.writeU16(0x03EDu);             // ResolutionInfo
        res.writeU16(0);                   // Empty Pascal name (2 bytes padded)
        res.writeU32(16);                  // Data length
        const uint32_t dpiFixed = static_cast<uint32_t>(std::lround(std::clamp(doc.dpi(), 1.0, 2400.0) * 65536.0));
        res.writeU32(dpiFixed);            // hRes
        res.writeU16(1);                   // hResUnit: pixels per inch
        res.writeU16(2);                   // widthUnit: cm
        res.writeU32(dpiFixed);            // vRes
        res.writeU16(1);                   // vResUnit: pixels per inch
        res.writeU16(2);                   // heightUnit: cm

        file.writeU32(static_cast<uint32_t>(res.buf.size()));
        file.writeBytes(res.buf.data(), res.buf.size());
    }

    // 4. Layer and Mask Information Section
    {
        ByteWriter layerInfo;
        layerInfo.writeI16(static_cast<int16_t>(records.size()));

        for (const PsdExportRecord& rec : records) {
            layerInfo.writeI32(rec.top);
            layerInfo.writeI32(rec.left);
            layerInfo.writeI32(rec.bottom);
            layerInfo.writeI32(rec.right);

            layerInfo.writeU16(static_cast<uint16_t>(rec.channelIds.size()));
            for (size_t ci = 0; ci < rec.channelIds.size(); ++ci) {
                layerInfo.writeI16(rec.channelIds[ci]);
                layerInfo.writeU32(static_cast<uint32_t>(rec.channelData[ci].size()));
            }

            layerInfo.writeTag("8BIM");
            layerInfo.writeTag(rec.isFolder ? "pass" : blendModeToPsdKey(rec.blend));
            layerInfo.writeU8(floatToU8(rec.opacity));
            layerInfo.writeU8(rec.clipped ? 1u : 0u);

            uint8_t flags = 0x08u; // bit 3 = 1 (bit 4 holds useful info)
            if (rec.alphaLock) flags |= 0x01u;
            if (!rec.visible) flags |= 0x02u;
            if (rec.isDivider || rec.isFolder) flags |= 0x10u;
            layerInfo.writeU8(flags);
            layerInfo.writeU8(0); // filler

            // Extra data field
            ByteWriter extra;

            // Layer mask data
            if (rec.hasMask) {
                extra.writeU32(20);
                extra.writeI32(0);        // top
                extra.writeI32(0);        // left
                extra.writeI32(docH);     // bottom
                extra.writeI32(docW);     // right
                extra.writeU8(rec.maskDefaultU8);
                extra.writeU8(rec.maskEnabled ? 0u : 0x02u);
                extra.writeU16(0);        // padding
            } else {
                extra.writeU32(0);
            }

            // Layer blending ranges (empty)
            extra.writeU32(0);

            // Pascal layer name padded to multiple of 4 bytes
            {
                std::string asciiName;
                asciiName.reserve(std::min<size_t>(rec.name.size(), 255));
                for (char ch : rec.name) {
                    if (asciiName.size() >= 255) break;
                    asciiName.push_back((static_cast<unsigned char>(ch) >= 32 && static_cast<unsigned char>(ch) < 127) ? ch : '_');
                }
                const size_t nameStart = extra.buf.size();
                extra.writeU8(static_cast<uint8_t>(asciiName.size()));
                extra.writeBytes(asciiName.data(), asciiName.size());
                while ((extra.buf.size() - nameStart) % 4u != 0u) extra.writeU8(0);
            }

            // Additional Layer Information: 'luni' (Unicode UTF-16BE name)
            {
                const std::vector<uint16_t> u16 = utf8ToUtf16(rec.name);
                ByteWriter luni;
                luni.writeU32(static_cast<uint32_t>(u16.size()));
                for (uint16_t ch : u16) luni.writeU16(ch);
                writeAdditionalBlock(extra, "luni", luni);
            }

            // Additional Layer Information: 'lsct' (Section divider for folders & dividers)
            if (rec.isDivider) {
                ByteWriter lsct;
                lsct.writeU32(3u); // Bounding section divider
                writeAdditionalBlock(extra, "lsct", lsct);
            } else if (rec.isFolder) {
                ByteWriter lsct;
                lsct.writeU32(rec.expanded ? 1u : 2u); // 1=open folder, 2=closed folder
                lsct.writeTag("8BIM");
                lsct.writeTag(blendModeToPsdKey(rec.blend));
                writeAdditionalBlock(extra, "lsct", lsct);
            }

            // Additional Layer Information: 'lspf' (Protection flags: alpha lock / full lock)
            if (rec.alphaLock || rec.locked) {
                ByteWriter lspf;
                uint32_t prot = 0u;
                if (rec.alphaLock) prot |= 0x01u;
                if (rec.locked) prot |= 0x80000000u;
                lspf.writeU32(prot);
                writeAdditionalBlock(extra, "lspf", lspf);
            }

            layerInfo.writeU32(static_cast<uint32_t>(extra.buf.size()));
            layerInfo.writeBytes(extra.buf.data(), extra.buf.size());
        }

        // Channel Image Data for every layer in order
        for (const PsdExportRecord& rec : records) {
            for (const auto& ch : rec.channelData) {
                layerInfo.writeBytes(ch.data(), ch.size());
            }
        }
        layerInfo.padTo(2);

        ByteWriter layerAndMask;
        layerAndMask.writeU32(static_cast<uint32_t>(layerInfo.buf.size()));
        layerAndMask.writeBytes(layerInfo.buf.data(), layerInfo.buf.size());
        layerAndMask.writeU32(0); // Global layer mask info (empty)

        file.writeU32(static_cast<uint32_t>(layerAndMask.buf.size()));
        file.writeBytes(layerAndMask.buf.data(), layerAndMask.buf.size());
    }

    // 5. Image Data Section (Flattened RGBA composite for preview / Maximize Compatibility)
    {
        const size_t planeBytes = static_cast<size_t>(docW) * static_cast<size_t>(docH) * static_cast<size_t>(bps);
        std::vector<uint8_t> compR(planeBytes, 0u);
        std::vector<uint8_t> compG(planeBytes, 0u);
        std::vector<uint8_t> compB(planeBytes, 0u);
        std::vector<uint8_t> compA(planeBytes, 0u);

        doc.visitComposite([&](const auto& grid) {
            using Grid = std::decay_t<decltype(grid)>;
            using T = typename Grid::Channel;
            constexpr int BPP = Grid::kChannels;
            constexpr int C = BPP - 1;
            for (int y = 0; y < docH; ++y) {
                for (int x = 0; x < docW; ++x) {
                    const T* p = grid.at(x, y);
                    if (!p) continue;
                    float col[C] = {};
                    float a = 0.0f;
                    loadPixel<BPP, T>(p, col, a);
                    if (a <= 0.0f) continue;
                    float rgb[3];
                    if constexpr (C == 3) {
                        rgb[0] = col[0]; rgb[1] = col[1]; rgb[2] = col[2];
                    } else {
                        cmykToRgb(col, rgb);
                    }
                    const size_t idx = static_cast<size_t>(y) * docW + x;
                    if (bps == 1) {
                        compR[idx] = floatToU8(rgb[0]);
                        compG[idx] = floatToU8(rgb[1]);
                        compB[idx] = floatToU8(rgb[2]);
                        compA[idx] = floatToU8(a);
                    } else {
                        const uint16_t r16 = floatToU16(rgb[0]);
                        const uint16_t g16 = floatToU16(rgb[1]);
                        const uint16_t b16 = floatToU16(rgb[2]);
                        const uint16_t a16 = floatToU16(a);
                        compR[idx * 2] = static_cast<uint8_t>(r16 >> 8);
                        compR[idx * 2 + 1] = static_cast<uint8_t>(r16 & 0xFFu);
                        compG[idx * 2] = static_cast<uint8_t>(g16 >> 8);
                        compG[idx * 2 + 1] = static_cast<uint8_t>(g16 & 0xFFu);
                        compB[idx * 2] = static_cast<uint8_t>(b16 >> 8);
                        compB[idx * 2 + 1] = static_cast<uint8_t>(b16 & 0xFFu);
                        compA[idx * 2] = static_cast<uint8_t>(a16 >> 8);
                        compA[idx * 2 + 1] = static_cast<uint8_t>(a16 & 0xFFu);
                    }
                }
            }
        });

        const size_t rowBytes = static_cast<size_t>(docW) * static_cast<size_t>(bps);
        if (bps == 1) {
            const uint8_t* planes[4] = { compR.data(), compG.data(), compB.data(), compA.data() };
            std::vector<uint16_t> rowCounts;
            rowCounts.reserve(static_cast<size_t>(docH) * 4u);
            std::vector<uint8_t> rle;
            rle.reserve(planeBytes * 2u);
            bool overflow = false;
            for (int c = 0; c < 4 && !overflow; ++c) {
                for (int y = 0; y < docH; ++y) {
                    const size_t before = rle.size();
                    encodePackBitsRow(planes[c] + static_cast<size_t>(y) * rowBytes, rowBytes, rle);
                    const size_t rl = rle.size() - before;
                    if (rl > 65535u) { overflow = true; break; }
                    rowCounts.push_back(static_cast<uint16_t>(rl));
                }
            }
            if (!overflow) {
                file.writeU16(1); // PackBits RLE
                for (uint16_t rl : rowCounts) file.writeU16(rl);
                file.writeBytes(rle.data(), rle.size());
            } else {
                file.writeU16(0);
                file.writeBytes(compR.data(), compR.size());
                file.writeBytes(compG.data(), compG.size());
                file.writeBytes(compB.data(), compB.size());
                file.writeBytes(compA.data(), compA.size());
            }
        } else {
            file.writeU16(0); // 16-bit BE Raw
            file.writeBytes(compR.data(), compR.size());
            file.writeBytes(compG.data(), compG.size());
            file.writeBytes(compB.data(), compB.size());
            file.writeBytes(compA.data(), compA.size());
        }
    }

    // Atomic write via temp file + rename
    const auto finalPath = std::filesystem::u8path(pathUtf8);
    const auto tempPath = std::filesystem::u8path(pathUtf8 + ".saving");
    {
        std::ofstream out(tempPath, std::ios::binary | std::ios::trunc);
        if (!out) {
            error = "Cannot create PSD file";
            return false;
        }
        out.write(reinterpret_cast<const char*>(file.buf.data()),
                  static_cast<std::streamsize>(file.buf.size()));
        out.flush();
        if (!out.good()) {
            error = "Failed writing PSD file";
            out.close();
            std::error_code ec;
            std::filesystem::remove(tempPath, ec);
            return false;
        }
    }

    std::error_code ec;
    std::filesystem::rename(tempPath, finalPath, ec);
    if (ec) {
        std::error_code ig;
        std::filesystem::remove(finalPath, ig);
        std::filesystem::rename(tempPath, finalPath, ec);
        if (ec) {
            std::filesystem::remove(tempPath, ig);
            error = "Cannot replace PSD file: " + ec.message();
            return false;
        }
    }
    return true;
}

} // namespace prisma
