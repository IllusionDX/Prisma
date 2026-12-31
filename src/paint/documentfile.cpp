#include "paint/documentfile.h"

#include "paint/blend.h"
#include "paint/colorspace.h"
#include "paint/intrect.h"
#include "paint/pixelformat.h"
#include "paint/raster/vulkancompositor.h"
#include "paint/tilegrid.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <unordered_set>
#include <vector>

#if defined(PRISMA_HAVE_ZLIB)
#include <zlib.h>
#endif

namespace prisma {
namespace {

// The file begins with this eight byte word and the four byte length of the manifest, both
// little-endian. The CR LF at the end is what makes a copy that went through a text mode
// fail here, as a file that is not a document, instead of halfway through its JSON.
constexpr uint8_t kMagic[8] = {'P', 'R', 'I', 'S', 'M', 'A', '\r', '\n'};
constexpr uint64_t kHeaderBytes = 8 + 4;
// A manifest lists every tile of every layer; a hundred MB of text is far past any real one
// and keeps a damaged length from asking for an allocation the file cannot back.
constexpr uint32_t kMaxManifestBytes = 256u << 20;

std::filesystem::path nativePath(const std::string& utf8) {
    // u8path is what makes a path with characters outside ASCII survive on Windows, where the
    // narrow encoding is the machine's code page and not UTF-8.
    return std::filesystem::u8path(utf8);
}

uint32_t crc32Of(const uint8_t* data, size_t size) {
    static const std::array<uint32_t, 256> table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            t[i] = c;
        }
        return t;
    }();
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; ++i) crc = table[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

// The stable word each layer kind and support level is written as: the same idea as a
// format's id, so that rewording a label never changes what a file says.
struct KindWord {
    LayerKind kind;
    const char* word;
};
constexpr KindWord kKindWords[] = {
    {LayerKind::Raster, "raster"},
    {LayerKind::GradientFill, "gradient_fill"},
    {LayerKind::ImageMaterial, "image_material"},
    {LayerKind::VectorStroke, "vector_stroke"},
    {LayerKind::VectorFill, "vector_fill"},
    {LayerKind::VectorBalloon, "vector_balloon"},
    {LayerKind::Text, "text"},
    {LayerKind::Correction, "correction"},
    {LayerKind::Paper, "paper"},
    {LayerKind::Folder, "folder"},
    {LayerKind::Unknown, "unknown"},
};

const char* kindWord(LayerKind kind) {
    for (const KindWord& entry : kKindWords)
        if (entry.kind == kind) return entry.word;
    return "raster";
}

bool kindFromWord(const std::string& word, LayerKind& out) {
    for (const KindWord& entry : kKindWords)
        if (word == entry.word) {
            out = entry.kind;
            return true;
        }
    return false;
}

const char* supportWord(LayerSupport support) {
    switch (support) {
    case LayerSupport::Partial: return "partial";
    case LayerSupport::None: return "none";
    case LayerSupport::Full: break;
    }
    return "full";
}

bool supportFromWord(const std::string& word, LayerSupport& out) {
    if (word == "full") { out = LayerSupport::Full; return true; }
    if (word == "partial") { out = LayerSupport::Partial; return true; }
    if (word == "none") { out = LayerSupport::None; return true; }
    return false;
}

bool formatFromWord(const std::string& word, PixelFormat& out) {
    for (size_t m = 0; m < 2; ++m)
        for (size_t d = 0; d < 4; ++d) {
            const PixelFormat candidate{ColorMode(m), ChannelDepth(d)};
            if (word == namesOf(candidate).id) {
                out = candidate;
                return true;
            }
        }
    return false;
}

struct PlannedTile {
    int x = 0;
    int y = 0;
    bool deflate = false;
    uint64_t offset = 0;
    uint64_t size = 0;
    uint32_t crc = 0;
};

struct PlannedLayer {
    uint64_t id = 0;
    uint64_t parentId = 0;
    std::string name;
    bool visible = true;
    bool expanded = true;
    float opacity = 1.0f;
    BlendMode blend = BlendMode::Normal;
    bool clipped = false;
    bool reference = false;
    bool locked = false;
    bool alphaLock = false;
    CorrectionParams correction;
    bool hasMask = false;
    bool maskEnabled = true;
    float maskDefault = 1.0f;
    std::vector<PlannedTile> maskTiles;
    LayerKind kind = LayerKind::Raster;
    LayerSupport support = LayerSupport::Full;
    std::string supportNote;
    uint16_t sourceType = 0;
    bool hasExtent = false;
    IntRect extent{0, 0, 0, 0};
    std::vector<PlannedTile> tiles;
};

} // namespace

bool saveDocumentFile(const Document& doc, const std::string& path, std::string& error) {
    if (path.empty()) {
        error = "there is no file name";
        return false;
    }
    if (!doc.valid()) {
        error = "there is no document to write";
        return false;
    }

    const PixelFormat format = doc.pixelFormat();
    const FormatTraits traits = traitsOf(format);
    const size_t rawTileBytes =
        size_t(kTileSize) * size_t(kTileSize) * size_t(traits.channels) * size_t(traits.bytesPerChannel);

    nlohmann::ordered_json manifest;
    manifest["width"] = doc.width();
    manifest["height"] = doc.height();
    manifest["dpi"] = doc.dpi();
    manifest["format"] = namesOf(format).id;

    // The space travels by name when it is one this knows by heart and as its profile when it
    // is anything else; a document of inks with no profile at all says none.
    const ColorSpace& space = doc.colorSpace();
    std::vector<uint8_t> profileBlob;
    if (space.profile.empty()) {
        manifest["space"] = "none";
    } else {
        bool known = false;
        for (const WellKnownSpace which : wellKnownSpaces()) {
            if (wellKnownSpace(which).profile == space.profile) {
                manifest["space"] = spaceId(which);
                known = true;
                break;
            }
        }
        if (!known) {
            manifest["space"] = "profile";
            profileBlob = space.profile;
        }
    }

    // The payload is gathered in memory first because every tile's offset is written in the
    // manifest, which goes in front of it. The blobs are handed to the writer in the same
    // order the offsets were handed out.
    uint64_t cursor = 0;
    std::vector<std::vector<uint8_t>> blobs;
    if (!profileBlob.empty()) {
        manifest["profile"] = {{"offset", cursor}, {"size", uint64_t(profileBlob.size())}};
        cursor += profileBlob.size();
        blobs.push_back(std::move(profileBlob));
    }

    manifest["active"] = doc.activeIndex();
    manifest["layers"] = nlohmann::ordered_json::array();
    for (const Layer& layer : doc.layers()) {
        nlohmann::ordered_json entry;
        entry["id"] = layer.id;
        if (layer.parentId != 0) entry["parentId"] = layer.parentId;
        entry["name"] = layer.name;
        entry["visible"] = layer.visible;
        if (layer.isFolder()) entry["expanded"] = layer.expanded;
        entry["opacity"] = double(layer.opacity);
        entry["blend"] = blendModeName(layer.blend);
        entry["clipped"] = layer.clipped;
        if (layer.reference) entry["reference"] = true;
        if (layer.locked) entry["locked"] = true;
        if (layer.alphaLock) entry["alphaLock"] = true;
        if (layer.kind == LayerKind::Correction && layer.correction.kind != CorrectionKind::None) {
            entry["correction"] = {
                {"kind", static_cast<int>(layer.correction.kind)},
                {"p0", double(layer.correction.p0)},
                {"p1", double(layer.correction.p1)},
                {"p2", double(layer.correction.p2)},
                {"p3", double(layer.correction.p3)},
                {"p4", double(layer.correction.p4)}
            };
        }
        entry["kind"] = kindWord(layer.kind);
        entry["support"] = supportWord(layer.support);
        entry["supportNote"] = layer.supportNote;
        entry["sourceType"] = layer.sourceType;

        nlohmann::ordered_json tilesJson = nlohmann::ordered_json::array();
        std::visit(
            [&](const auto& grid) {
                using Grid = std::decay_t<decltype(grid)>;
                using T = typename Grid::Channel;
                // The extent is only written when it is no longer the page: a layer that never
                // went past the canvas edge says nothing about it.
                const IntRect ex = grid.extent();
                if (ex.x0 != 0 || ex.y0 != 0 || ex.x1 != grid.width() || ex.y1 != grid.height())
                    entry["extent"] = {ex.x0, ex.y0, ex.x1, ex.y1};

                // Sorted so the same document writes the same bytes every time: the tile map
                // is unordered and would otherwise visit them in whatever order it likes.
                std::vector<uint64_t> keys;
                keys.reserve(grid.tiles().size());
                for (const auto& pair : grid.tiles()) keys.push_back(pair.first);
                std::sort(keys.begin(), keys.end());
                for (const uint64_t key : keys) {
                    const auto found = grid.tiles().find(key);
                    if (found == grid.tiles().end()) continue;
                    const typename Grid::Tile& tile = found->second;
                    // Sparse, like in memory: a tile of zeroes is no tile at all.
                    if (Grid::tileIsZero(tile)) continue;

                    const uint8_t* raw = reinterpret_cast<const uint8_t*>(tile.data());
                    const size_t rawSize = tile.size() * sizeof(T);
                    nlohmann::ordered_json tileJson;
                    tileJson["x"] = keyTileX(key);
                    tileJson["y"] = keyTileY(key);
                    tileJson["crc"] = crc32Of(raw, rawSize);

                    std::vector<uint8_t> packed;
                    const char* codec = "raw";
#if defined(PRISMA_HAVE_ZLIB)
                    uLongf bound = compressBound(uLong(rawSize));
                    packed.resize(size_t(bound));
                    if (compress2(packed.data(), &bound, raw, uLong(rawSize), Z_DEFAULT_COMPRESSION) ==
                            Z_OK &&
                        size_t(bound) < rawSize) {
                        packed.resize(size_t(bound));
                        codec = "deflate";
                    } else {
                        packed.clear();
                    }
#endif
                    if (packed.empty()) packed.assign(raw, raw + rawSize);
                    tileJson["codec"] = codec;
                    tileJson["offset"] = cursor;
                    tileJson["size"] = uint64_t(packed.size());
                    cursor += packed.size();
                    blobs.push_back(std::move(packed));
                    tilesJson.push_back(std::move(tileJson));
                }
            },
            layer.pixels.data());
        entry["tiles"] = std::move(tilesJson);

        if (layer.hasMask) {
            nlohmann::ordered_json maskJson;
            maskJson["enabled"] = layer.maskEnabled;
            maskJson["default"] = double(layer.maskDefault);
            nlohmann::ordered_json maskTilesJson = nlohmann::ordered_json::array();
            std::visit(
                [&](const auto& maskGrid) {
                    using MaskGrid = std::decay_t<decltype(maskGrid)>;
                    using MT = typename MaskGrid::Channel;
                    std::vector<uint64_t> mkeys;
                    mkeys.reserve(maskGrid.tiles().size());
                    for (const auto& pair : maskGrid.tiles()) mkeys.push_back(pair.first);
                    std::sort(mkeys.begin(), mkeys.end());
                    for (const uint64_t key : mkeys) {
                        const auto found = maskGrid.tiles().find(key);
                        if (found == maskGrid.tiles().end()) continue;
                        const typename MaskGrid::Tile& tile = found->second;
                        const uint8_t* raw = reinterpret_cast<const uint8_t*>(tile.data());
                        const size_t rawSize = tile.size() * sizeof(MT);
                        nlohmann::ordered_json tileJson;
                        tileJson["x"] = keyTileX(key);
                        tileJson["y"] = keyTileY(key);
                        tileJson["crc"] = crc32Of(raw, rawSize);

                        std::vector<uint8_t> packed;
                        const char* codec = "raw";
#if defined(PRISMA_HAVE_ZLIB)
                        uLongf bound = compressBound(uLong(rawSize));
                        packed.resize(size_t(bound));
                        if (compress2(packed.data(), &bound, raw, uLong(rawSize), Z_DEFAULT_COMPRESSION) ==
                                Z_OK &&
                            size_t(bound) < rawSize) {
                            packed.resize(size_t(bound));
                            codec = "deflate";
                        } else {
                            packed.clear();
                        }
#endif
                        if (packed.empty()) packed.assign(raw, raw + rawSize);
                        tileJson["codec"] = codec;
                        tileJson["offset"] = cursor;
                        tileJson["size"] = uint64_t(packed.size());
                        cursor += packed.size();
                        blobs.push_back(std::move(packed));
                        maskTilesJson.push_back(std::move(tileJson));
                    }
                },
                layer.mask.data());
            maskJson["tiles"] = std::move(maskTilesJson);
            entry["mask"] = std::move(maskJson);
        }

        manifest["layers"].push_back(std::move(entry));
    }

    // Names come from files that may hold bytes that are not UTF-8; replacing them keeps the
    // manifest valid JSON instead of refusing to save the document over a name.
    std::string text = manifest.dump(2, ' ', false, nlohmann::ordered_json::error_handler_t::replace);
    if (uint64_t(text.size()) > 0xFFFFFFFFull) {
        error = "the manifest is too large";
        return false;
    }

    const std::string tempPath = path + ".saving";
    {
        std::ofstream out(nativePath(tempPath), std::ios::binary | std::ios::trunc);
        if (!out) {
            error = "the file cannot be created";
            return false;
        }
        const uint32_t manifestSize = uint32_t(text.size());
        const uint8_t length[4] = {uint8_t(manifestSize & 0xFF), uint8_t((manifestSize >> 8) & 0xFF),
                                   uint8_t((manifestSize >> 16) & 0xFF),
                                   uint8_t((manifestSize >> 24) & 0xFF)};
        out.write(reinterpret_cast<const char*>(kMagic), 8);
        out.write(reinterpret_cast<const char*>(length), 4);
        out.write(text.data(), std::streamsize(text.size()));
        for (const std::vector<uint8_t>& blob : blobs)
            if (!blob.empty()) out.write(reinterpret_cast<const char*>(blob.data()),
                                         std::streamsize(blob.size()));
        out.flush();
        if (!out.good()) {
            error = "the file could not be written";
            out.close();
            std::error_code ignored;
            std::filesystem::remove(nativePath(tempPath), ignored);
            return false;
        }
    }

    std::error_code ec;
    std::filesystem::rename(nativePath(tempPath), nativePath(path), ec);
    if (ec) {
        // Windows refuses to rename onto a file that is there: take the old one out and put
        // the new one in its place. The document is only ever complete or replaced, not mixed.
        std::error_code ignored;
        std::filesystem::remove(nativePath(path), ignored);
        std::filesystem::rename(nativePath(tempPath), nativePath(path), ec);
        if (ec) {
            std::filesystem::remove(nativePath(tempPath), ignored);
            error = "the file cannot be replaced: " + ec.message();
            return false;
        }
    }
    return true;
}

bool loadDocumentFile(Document& doc, const std::string& path, std::string& error) {
    if (path.empty()) {
        error = "there is no file name";
        return false;
    }
    std::ifstream in(nativePath(path), std::ios::binary);
    if (!in) {
        error = "the file cannot be opened";
        return false;
    }

    uint8_t header[kHeaderBytes];
    in.read(reinterpret_cast<char*>(header), std::streamsize(kHeaderBytes));
    if (in.gcount() != std::streamsize(kHeaderBytes) || std::memcmp(header, kMagic, 8) != 0) {
        error = "not a Prisma document";
        return false;
    }
    const uint32_t manifestSize = uint32_t(header[8]) | (uint32_t(header[9]) << 8) |
                                  (uint32_t(header[10]) << 16) | (uint32_t(header[11]) << 24);
    in.seekg(0, std::ios::end);
    const std::streamoff end = in.tellg();
    const uint64_t fileSize = end >= 0 ? uint64_t(end) : 0;
    const uint64_t payloadBase = kHeaderBytes + uint64_t(manifestSize);
    if (manifestSize == 0 || manifestSize > kMaxManifestBytes || payloadBase > fileSize) {
        error = "the file is cut short";
        return false;
    }

    std::string manifestText(manifestSize, '\0');
    in.seekg(std::streamoff(kHeaderBytes));
    in.read(manifestText.data(), std::streamsize(manifestSize));
    if (in.gcount() != std::streamsize(manifestSize)) {
        error = "the file is cut short";
        return false;
    }

    nlohmann::json manifest;
    try {
        manifest = nlohmann::json::parse(manifestText);
    } catch (const std::exception& e) {
        error = std::string("the manifest is not valid JSON: ") + e.what();
        return false;
    }
    if (!manifest.is_object()) {
        error = "the manifest is not an object";
        return false;
    }

    int width = 0;
    int height = 0;
    double dpi = kDefaultDpi;
    PixelFormat format;
    int active = -1;
    std::string spaceText = "none";
    std::vector<PlannedLayer> layers;
    try {
        width = manifest.at("width").get<int>();
        height = manifest.at("height").get<int>();
        dpi = manifest.value("dpi", kDefaultDpi);
        formatFromWord(manifest.at("format").get<std::string>(), format);
        spaceText = manifest.value("space", std::string("none"));
        active = manifest.value("active", -1);
        if (manifest.contains("layers")) {
            for (const auto& item : manifest.at("layers")) {
                PlannedLayer planned;
                planned.id = item.value("id", uint64_t(0));
                planned.parentId = item.value("parentId", uint64_t(0));
                planned.name = item.value("name", std::string());
                planned.visible = item.value("visible", true);
                planned.expanded = item.value("expanded", true);
                planned.opacity = float(std::clamp(item.value("opacity", 1.0), 0.0, 1.0));
                planned.clipped = item.value("clipped", false);
                planned.reference = item.value("reference", false);
                planned.locked = item.value("locked", false);
                planned.alphaLock = item.value("alphaLock", false);
                if (item.contains("correction") && item.at("correction").is_object()) {
                    const auto& c = item.at("correction");
                    planned.correction.kind = static_cast<CorrectionKind>(std::clamp(c.value("kind", 0), 0, 4));
                    planned.correction.p0 = float(c.value("p0", 0.0));
                    planned.correction.p1 = float(c.value("p1", 0.0));
                    planned.correction.p2 = float(c.value("p2", 0.0));
                    planned.correction.p3 = float(c.value("p3", 0.0));
                    planned.correction.p4 = float(c.value("p4", 1.0));
                }
                const std::string blendText = item.value("blend", std::string("normal"));
                if (!blendModeFromName(blendText, planned.blend)) {
                    error = "unknown blend mode \"" + blendText + "\"";
                    return false;
                }
                const std::string kindText = item.value("kind", std::string("raster"));
                const std::string supportText = item.value("support", std::string("full"));
                planned.supportNote = item.value("supportNote", std::string());
                planned.sourceType = uint16_t(std::clamp(item.value("sourceType", 0), 0, 65535));
                if (!kindFromWord(kindText, planned.kind)) {
                    // A kind a newer build wrote: the layer opens marked as not reproduced
                    // instead of the whole document refusing to open, as the .clip reader does.
                    planned.kind = LayerKind::Unknown;
                    planned.support = LayerSupport::None;
                    planned.supportNote = "layer kind \"" + kindText + "\" is not known to this build";
                } else if (!supportFromWord(supportText, planned.support)) {
                    error = "unknown layer support \"" + supportText + "\"";
                    return false;
                }
                if (item.contains("extent")) {
                    const auto& e = item.at("extent");
                    if (!e.is_array() || e.size() != 4) {
                        error = "a layer's extent is not four numbers";
                        return false;
                    }
                    planned.extent = IntRect{e.at(0).get<int>(), e.at(1).get<int>(),
                                             e.at(2).get<int>(), e.at(3).get<int>()};
                    if (planned.extent.x1 <= planned.extent.x0 ||
                        planned.extent.y1 <= planned.extent.y0) {
                        error = "a layer's extent is empty";
                        return false;
                    }
                    planned.hasExtent = true;
                }
                if (item.contains("tiles")) {
                    for (const auto& tileItem : item.at("tiles")) {
                        PlannedTile tile;
                        tile.x = tileItem.at("x").get<int>();
                        tile.y = tileItem.at("y").get<int>();
                        const std::string codec = tileItem.at("codec").get<std::string>();
                        if (codec == "deflate") tile.deflate = true;
                        else if (codec != "raw") {
                            error = "unknown tile codec \"" + codec + "\"";
                            return false;
                        }
                        tile.offset = tileItem.at("offset").get<uint64_t>();
                        tile.size = tileItem.at("size").get<uint64_t>();
                        tile.crc = tileItem.at("crc").get<uint32_t>();
                        planned.tiles.push_back(tile);
                    }
                }
                if (item.contains("mask") && item.at("mask").is_object()) {
                    const auto& maskItem = item.at("mask");
                    planned.hasMask = true;
                    planned.maskEnabled = maskItem.value("enabled", true);
                    planned.maskDefault = float(std::clamp(maskItem.value("default", 1.0), 0.0, 1.0));
                    if (maskItem.contains("tiles")) {
                        for (const auto& tileItem : maskItem.at("tiles")) {
                            PlannedTile tile;
                            tile.x = tileItem.at("x").get<int>();
                            tile.y = tileItem.at("y").get<int>();
                            const std::string codec = tileItem.at("codec").get<std::string>();
                            if (codec == "deflate") tile.deflate = true;
                            else if (codec != "raw") {
                                error = "unknown mask tile codec \"" + codec + "\"";
                                return false;
                            }
                            tile.offset = tileItem.at("offset").get<uint64_t>();
                            tile.size = tileItem.at("size").get<uint64_t>();
                            tile.crc = tileItem.at("crc").get<uint32_t>();
                            planned.maskTiles.push_back(tile);
                        }
                    }
                }
                layers.push_back(std::move(planned));
            }
        }
    } catch (const nlohmann::json::exception& e) {
        error = std::string("the manifest is malformed: ") + e.what();
        return false;
    }

    if (width <= 0 || height <= 0) {
        error = "the canvas size is not valid";
        return false;
    }
    if (dpi <= 0.0) dpi = kDefaultDpi;
    if (namesOf(format).id != manifest.at("format").get<std::string>()) {
        error = "unknown document format \"" + manifest.at("format").get<std::string>() + "\"";
        return false;
    }

    // The space: one this knows by name, the profile carried inside the file, or none.
    ColorSpace space;
    if (spaceText == "none") {
        // Leaves the space empty: the document has none until a profile says which it is.
    } else {
        WellKnownSpace which;
        if (spaceFromId(spaceText.c_str(), which)) {
            space = wellKnownSpace(which);
        } else if (spaceText == "profile") {
            try {
                const auto& p = manifest.at("profile");
                const uint64_t offset = p.at("offset").get<uint64_t>();
                const uint64_t size = p.at("size").get<uint64_t>();
                if (offset > fileSize - payloadBase || size > fileSize - payloadBase - offset || size == 0) {
                    error = "the profile lies outside the file";
                    return false;
                }
                std::vector<uint8_t> profile(size_t(size), uint8_t{0});
                in.seekg(std::streamoff(payloadBase + offset));
                in.read(reinterpret_cast<char*>(profile.data()), std::streamsize(size));
                if (in.gcount() != std::streamsize(size)) {
                    error = "the profile is cut short";
                    return false;
                }
                std::string why;
                if (!colorSpaceFromProfile(std::move(profile), space, why)) {
                    error = why;
                    return false;
                }
            } catch (const nlohmann::json::exception& e) {
                error = std::string("the profile entry is malformed: ") + e.what();
                return false;
            }
        } else {
            error = "unknown color space \"" + spaceText + "\"";
            return false;
        }
    }

    // Every tile is checked before the document is touched: its bytes are inside the payload,
    // it decompresses to exactly one tile of the document's format, and its checksum agrees.
    const FormatTraits traits = traitsOf(format);
    const size_t rawTileBytes =
        size_t(kTileSize) * size_t(kTileSize) * size_t(traits.channels) * size_t(traits.bytesPerChannel);
    const size_t rawMaskTileBytes =
        size_t(kTileSize) * size_t(kTileSize) * size_t(traits.bytesPerChannel);
    std::vector<uint8_t> scratchRaw(rawTileBytes);
    std::vector<uint8_t> scratchMaskRaw(rawMaskTileBytes);
#if defined(PRISMA_HAVE_ZLIB)
    std::vector<uint8_t> scratchPacked;
#endif
    const uint64_t payloadBytes = fileSize - payloadBase;
    const auto verifyTileList = [&](const std::vector<PlannedTile>& tileList, size_t expectedBytes,
                                    std::vector<uint8_t>& rawBuf) -> bool {
        std::unordered_set<uint64_t> seen;
        for (const PlannedTile& tile : tileList) {
            if (!seen.insert(tileKey(tile.x, tile.y)).second) {
                error = "a layer holds the same tile twice";
                return false;
            }
            if (tile.offset > payloadBytes || tile.size > payloadBytes - tile.offset) {
                error = "a tile lies outside the file";
                return false;
            }
            if (tile.size == 0) {
                error = "a tile has no data";
                return false;
            }
            if (!tile.deflate && tile.size != expectedBytes) {
                error = "a tile's data is not the size of a tile";
                return false;
            }
            in.clear();
            in.seekg(std::streamoff(payloadBase + tile.offset));
            if (tile.deflate) {
#if defined(PRISMA_HAVE_ZLIB)
                scratchPacked.resize(size_t(tile.size));
                in.read(reinterpret_cast<char*>(scratchPacked.data()), std::streamsize(tile.size));
                if (in.gcount() != std::streamsize(tile.size)) {
                    error = "the tile data is cut short";
                    return false;
                }
                uLongf destLen = uLongf(expectedBytes);
                if (uncompress(rawBuf.data(), &destLen, scratchPacked.data(), uLong(tile.size)) !=
                        Z_OK ||
                    destLen != uLongf(expectedBytes)) {
                    error = "a tile does not decompress to the size of a tile";
                    return false;
                }
#else
                error = "this build cannot decompress tiles";
                return false;
#endif
            } else {
                in.read(reinterpret_cast<char*>(rawBuf.data()), std::streamsize(expectedBytes));
                if (in.gcount() != std::streamsize(expectedBytes)) {
                    error = "the tile data is cut short";
                    return false;
                }
            }
            if (crc32Of(rawBuf.data(), expectedBytes) != tile.crc) {
                error = "a tile is damaged: its checksum does not match";
                return false;
            }
        }
        return true;
    };
    for (PlannedLayer& layer : layers) {
        if (!verifyTileList(layer.tiles, rawTileBytes, scratchRaw)) return false;
        if (layer.hasMask && !verifyTileList(layer.maskTiles, rawMaskTileBytes, scratchMaskRaw)) return false;
    }

    // The file checked out: it owns the document now, with no history behind it - a document
    // being opened was never edited.
    doc.reset(width, height, format, dpi);
    doc.setColorSpace(space);
    doc.layers().clear();
    bool failed = false;
    for (const PlannedLayer& planned : layers) {
        Layer layer;
        layer.id = planned.id;
        layer.parentId = planned.parentId;
        layer.name = planned.name.empty()
                         ? "Layer " + std::to_string(doc.count() + 1)
                         : planned.name;
        layer.visible = planned.visible;
        layer.expanded = planned.expanded;
        layer.opacity = planned.opacity;
        layer.blend = planned.blend;
        layer.clipped = planned.clipped;
        layer.reference = planned.reference;
        layer.locked = planned.locked;
        layer.alphaLock = planned.alphaLock;
        layer.correction = planned.correction;
        layer.hasMask = planned.hasMask;
        layer.maskEnabled = planned.maskEnabled;
        layer.maskDefault = planned.maskDefault;
        if (planned.hasMask) {
            layer.mask = makeMaskBuffer(format);
            layer.mask.resize(width, height);
        }
        layer.kind = planned.kind;
        layer.support = planned.support;
        layer.supportNote = planned.supportNote;
        layer.sourceType = planned.sourceType;
        Layer& added = doc.appendLayer(std::move(layer));

        std::visit(
            [&](auto& grid) {
                using Grid = std::decay_t<decltype(grid)>;
                // An extent that went past the page goes back to where it was, corner to
                // corner, before the tiles are put in: the tiles outside the page need it.
                if (planned.hasExtent) grid.include(planned.extent);
                for (const PlannedTile& tile : planned.tiles) {
                    in.clear();
                    in.seekg(std::streamoff(payloadBase + tile.offset));
                    if (tile.deflate) {
#if defined(PRISMA_HAVE_ZLIB)
                        scratchPacked.resize(size_t(tile.size));
                        in.read(reinterpret_cast<char*>(scratchPacked.data()),
                                std::streamsize(tile.size));
                        uLongf destLen = uLongf(rawTileBytes);
                        uncompress(scratchRaw.data(), &destLen, scratchPacked.data(),
                                   uLong(tile.size));
#endif
                    } else {
                        in.read(reinterpret_cast<char*>(scratchRaw.data()),
                                std::streamsize(rawTileBytes));
                    }
                    if (!in) {
                        error = "the tile data could not be read back";
                        failed = true;
                        return;
                    }
                    // The bytes are the tile's samples in their own order, little-endian: the
                    // same layout the tile has in memory, copied whole.
                    std::memcpy(grid.ensureTile(tile.x, tile.y).data(), scratchRaw.data(),
                                rawTileBytes);
                }
            },
            added.pixels.data());
        if (failed) return false;

        if (planned.hasMask && !planned.maskTiles.empty()) {
            std::visit(
                [&](auto& maskGrid) {
                    for (const PlannedTile& tile : planned.maskTiles) {
                        in.clear();
                        in.seekg(std::streamoff(payloadBase + tile.offset));
                        if (tile.deflate) {
#if defined(PRISMA_HAVE_ZLIB)
                            scratchPacked.resize(size_t(tile.size));
                            in.read(reinterpret_cast<char*>(scratchPacked.data()),
                                    std::streamsize(tile.size));
                            uLongf destLen = uLongf(rawMaskTileBytes);
                            uncompress(scratchMaskRaw.data(), &destLen, scratchPacked.data(),
                                       uLong(tile.size));
#endif
                        } else {
                            in.read(reinterpret_cast<char*>(scratchMaskRaw.data()),
                                    std::streamsize(rawMaskTileBytes));
                        }
                        if (!in) {
                            error = "the mask tile data could not be read back";
                            failed = true;
                            return;
                        }
                        std::memcpy(maskGrid.ensureTile(tile.x, tile.y).data(), scratchMaskRaw.data(),
                                    rawMaskTileBytes);
                    }
                },
                added.mask.data());
            if (failed) return false;
        }
    }

    if (doc.count() == 0) doc.addLayer("Layer 1", 0);
    if (active < 0 || active >= doc.count()) active = doc.count() - 1;
    doc.setActiveIndex(active);
    doc.clearHistory();
    doc.markSaved();
    doc.markAllDirty();
    if (!(doc.gpuCompositor() && doc.gpuCompositor()->hasPresentSurface())) doc.recomposite();
    return true;
}

} // namespace prisma
