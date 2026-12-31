#include "paint/clip/clipreader.h"

#include "paint/clip/clipcontainer.h"
#include "paint/clip/clipdatabase.h"

#include <sqlite3.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <unordered_map>
#include <unordered_set>

namespace prisma {
namespace {

// LayerType words this reader names: the findings inventory (CLIP-CLASSES.md §2) has the
// measured value of every one of them.
constexpr int kTypeRaster = 1;
constexpr int kTypeGradientFill = 3;
constexpr int kTypePaper = 1584;
constexpr int kTypeCorrectionBit = 0x1000;   // 4098 on the corpus
constexpr int kImageMaterialBytes = 184;     // the placement blob's stored size
constexpr int kMaxFolderDepth = 64;

// One row of the Layer table, as far as the tree and the classification need it.
struct LayerRow {
    int64_t mainId = 0;
    std::string name;
    int type = 0;
    int visibility = 0;
    int opacity = 256;
    int composite = 0;
    int clip = 0;
    int masking = 0;
    int folder = 0;
    int64_t nextIndex = 0;
    int64_t firstChild = 0;
    int64_t maskMipmap = 0;
    int64_t renderMipmap = 0;
    int offsetX = 0;
    int offsetY = 0;
    int renderOffsetX = 0;
    int renderOffsetY = 0;
    bool vectorFields = false;
    int vectorType = 0;
    int64_t strokeIndex = 0;
    int64_t fillIndex = 0;
    int64_t balloonIndex = 0;
    bool imageMaterial = false;

    // A folder is never told by the type word - an inner folder carries type 0, the same as a
    // text layer - so what identifies one is its folder word or its child index.
    bool isFolder() const { return folder != 0 || firstChild != 0; }
    // The mask is on when its enable bit is set and there is a mask chain to draw.
    bool hasMask() const { return (masking & 1) != 0 && maskMipmap != 0; }
};

// The stored composite word is Clip Studio's own mode numbering and Prisma numbers its modes
// differently, so every word is mapped here. False when this build has no mode with that
// arithmetic: the layer lands on Normal and its note says so.
bool mapBlend(int composite, BlendMode& out) {
    switch (composite) {
    case 0: out = BlendMode::Normal; return true;
    case 1: out = BlendMode::Darken; return true;
    case 2: out = BlendMode::Multiply; return true;
    case 3: out = BlendMode::ColorBurn; return true;
    case 4: out = BlendMode::LinearBurn; return true;
    case 5: out = BlendMode::Subtract; return true;
    case 6: out = BlendMode::DarkerColor; return true;
    case 7: out = BlendMode::Lighten; return true;
    case 8: out = BlendMode::Screen; return true;
    case 9: out = BlendMode::ColorDodge; return true;
    case 11: out = BlendMode::LuminosityShineSai; return true;   // CSP "Add": the pixel Shine draws
    case 13: out = BlendMode::LighterColor; return true;
    case 14: out = BlendMode::Overlay; return true;
    case 15: out = BlendMode::SoftLight; return true;
    case 16: out = BlendMode::HardLight; return true;
    case 17: out = BlendMode::VividLight; return true;
    case 18: out = BlendMode::LinearLight; return true;
    case 19: out = BlendMode::PinLight; return true;
    case 20: out = BlendMode::HardMix; return true;
    case 21: out = BlendMode::Difference; return true;
    case 22: out = BlendMode::Exclusion; return true;
    case 23: out = BlendMode::Hue; return true;
    case 24: out = BlendMode::Saturation; return true;
    case 25: out = BlendMode::Color; return true;
    case 36: out = BlendMode::Divide; return true;
    default: out = BlendMode::Normal; return false;   // 10 GlowDodge, 12 AddGlow, 26 Brightness, and newer
    }
}

std::string joinGaps(const std::vector<std::string>& gaps) {
    std::string text;
    for (const std::string& gap : gaps) {
        if (!text.empty()) text += "; ";
        text += gap;
    }
    return text;
}

// The first word of FilterLayerInfo is the correction's kind (1 brightness/contrast, 2 levels,
// 3 tone curve, 4 hue/saturation, 5 colour balance, 6 reverse gradient, 7 posterize,
// 8 binarization, 9 gradient map); zero when the blob is missing.
int correctionKind(ClipDatabase& database, int64_t mainId) {
    const std::vector<uint8_t> info =
        database.blob("select FilterLayerInfo from Layer where MainId = ?1", {mainId});
    if (info.size() < 4) return 0;
    return int((uint32_t(info[0]) << 24) | (uint32_t(info[1]) << 16) | (uint32_t(info[2]) << 8)
               | uint32_t(info[3]));
}

LayerKind vectorKind(const LayerRow& row) {
    if (row.vectorType == 1) return LayerKind::VectorBalloon;
    if (row.strokeIndex == 0 && row.fillIndex != 0) return LayerKind::VectorFill;
    return LayerKind::VectorStroke;
}

const char* vectorKindNoun(LayerKind kind) {
    switch (kind) {
    case LayerKind::VectorBalloon: return "vector balloon";
    case LayerKind::VectorFill: return "vector fill";
    default: return "vector stroke";
    }
}

// What the reader says about one layer: the kind it is, how much of it this build reproduces
// and, when that is not everything, the gaps that make it so.
void classify(ClipDatabase& database, const LayerRow& row, ClipLayer& layer) {
    std::vector<std::string> gaps;
    const bool blendExact = mapBlend(row.composite, layer.blend);

    if (row.isFolder()) {
        layer.kind = LayerKind::Folder;
        gaps.push_back("grouping is flattened");
        if (row.opacity != 256) gaps.push_back("opacity not applied");
        if (row.composite != 0) gaps.push_back("blend mode not applied");
        if (row.hasMask()) gaps.push_back("mask not applied");
    } else {
        if ((row.type & kTypeCorrectionBit) != 0) {
            layer.kind = LayerKind::Correction;
            gaps.push_back("correction kind " + std::to_string(correctionKind(database, row.mainId))
                           + " not implemented");
        } else if (row.type == kTypePaper) {
            layer.kind = LayerKind::Paper;
            gaps.push_back("paper not implemented");
        } else if (row.imageMaterial) {
            layer.kind = LayerKind::ImageMaterial;
            gaps.push_back("image material not implemented");
        } else if (row.vectorFields) {
            layer.kind = vectorKind(row);
            gaps.push_back(std::string(vectorKindNoun(layer.kind)) + " not implemented");
        } else if (row.type == kTypeGradientFill) {
            layer.kind = LayerKind::GradientFill;
            gaps.push_back("gradient fill not implemented");
        } else if (row.type == kTypeRaster) {
            layer.kind = LayerKind::Raster;
        } else if (row.type == 0) {
            layer.kind = LayerKind::Text;
            gaps.push_back("text not implemented");
        } else {
            layer.kind = LayerKind::Unknown;
            gaps.push_back("unknown layer type " + std::to_string(row.type));
        }
    }
    if (!blendExact)
        gaps.push_back("blend mode " + std::to_string(row.composite) + " has no equivalent");
    if (!row.isFolder() && row.hasMask()) gaps.push_back("mask not implemented");

    // Folders and raster layers are the kinds this build represents: a folder keeps its
    // children in the stack and a raster layer's pixels are read from its offscreen. Every
    // other content kind is pending until its renderer lands, so its support is None.
    const bool represented =
        layer.kind == LayerKind::Folder || layer.kind == LayerKind::Raster;
    layer.note = joinGaps(gaps);
    layer.support = !represented ? LayerSupport::None
                                  : (gaps.empty() ? LayerSupport::Full : LayerSupport::Partial);
}

// The offscreen behind a layer's render mipmap: the mipmap names its base, the base names the
// level, the level names the offscreen. False when the chain stops early.
bool offscreenOf(const ClipDatabase& database, int64_t mipmapId, int64_t& offscreenId) {
    offscreenId = 0;
    if (mipmapId == 0) return false;
    const int64_t base =
        database.integer("select BaseMipmapInfo from Mipmap where MainId = ?1", {mipmapId});
    if (base == 0) return false;
    offscreenId = database.integer("select Offscreen from MipmapInfo where MainId = ?1", {base});
    return offscreenId != 0;
}

ClipLayer toLayer(const ClipContainer& container, ClipDatabase& database, const LayerRow& row) {
    ClipLayer layer;
    layer.mainId = row.mainId;
    layer.name = row.name;
    layer.type = row.type;
    layer.visible = (row.visibility & 1) != 0;   // the product's setter only ever touches bit 0
    layer.opacity = float(row.opacity) / 256.0f;
    layer.clipped = row.clip != 0;
    classify(database, row, layer);
    if (layer.kind == LayerKind::Raster) {
        int64_t offscreenId = 0;
        if (offscreenOf(database, row.renderMipmap, offscreenId)) {
            std::string imageError;
            if (!readOffscreenImage(container, database, offscreenId, layer.image, imageError)) {
                // Pixels that cannot be read leave the layer with nothing to paint.
                const std::string gap = "cannot read the layer's pixels: " + imageError;
                layer.note = layer.note.empty() ? gap : layer.note + "; " + gap;
                layer.support = LayerSupport::None;
                layer.image = ClipImage();
            } else {
                // Where the product paints the offscreen: where the layer sits plus where the
                // offscreen sits inside the layer, both in document coordinates.
                layer.originX = row.offsetX + row.renderOffsetX;
                layer.originY = row.offsetY + row.renderOffsetY;
            }
        }
    }
    return layer;
}

// Reads the whole Layer table, keyed by MainId; every optional column is asked for only when the
// schema has it, because the column set changes between Clip Studio versions.
bool loadRows(ClipDatabase& database, std::unordered_map<int64_t, LayerRow>& rows,
              std::string& error) {
    if (!database.hasTable("Layer")) {
        error = "the document database has no Layer table";
        return false;
    }
    const bool hasMaterial = database.hasColumn("Layer", "ResizableImageInfo");
    const bool hasVector = database.hasColumn("Layer", "VectorNormalType");
    const bool hasRenderOffset = database.hasColumn("Layer", "LayerRenderOffscrOffsetX")
                                 && database.hasColumn("Layer", "LayerRenderOffscrOffsetY");

    std::string sql =
        "select MainId, LayerName, LayerType, LayerVisibility, LayerOpacity, LayerComposite, "
        "LayerClip, LayerMasking, LayerFolder, LayerNextIndex, LayerFirstChildIndex, "
        "LayerLayerMaskMipmap, LayerRenderMipmap, LayerOffsetX, LayerOffsetY";
    int nextColumn = 15;
    const int renderOffsetColumn = hasRenderOffset ? nextColumn : -1;
    if (hasRenderOffset) {
        sql += ", LayerRenderOffscrOffsetX, LayerRenderOffscrOffsetY";
        nextColumn += 2;
    }
    const int materialColumn = hasMaterial ? nextColumn : -1;
    if (hasMaterial) {
        sql += ", case when ResizableImageInfo is null then 0 else length(ResizableImageInfo) end";
        ++nextColumn;
    }
    const int vectorColumn = hasVector ? nextColumn : -1;
    if (hasVector)
        sql += ", VectorNormalType, VectorNormalStrokeIndex, VectorNormalFillIndex, "
               "VectorNormalBalloonIndex";
    sql += " from Layer";

    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database.handle(), sql.c_str(), -1, &statement, nullptr) != SQLITE_OK) {
        error = std::string("cannot read the Layer table: ") + sqlite3_errmsg(database.handle());
        return false;
    }
    while (sqlite3_step(statement) == SQLITE_ROW) {
        LayerRow row;
        row.mainId = sqlite3_column_int64(statement, 0);
        const auto* name = reinterpret_cast<const char*>(sqlite3_column_text(statement, 1));
        const int nameBytes = sqlite3_column_bytes(statement, 1);
        if (name != nullptr && nameBytes > 0) row.name.assign(name, size_t(nameBytes));
        row.type = sqlite3_column_int(statement, 2);
        row.visibility = sqlite3_column_int(statement, 3);
        row.opacity = sqlite3_column_int(statement, 4);
        row.composite = sqlite3_column_int(statement, 5);
        row.clip = sqlite3_column_int(statement, 6);
        row.masking = sqlite3_column_int(statement, 7);
        row.folder = sqlite3_column_int(statement, 8);
        row.nextIndex = sqlite3_column_int64(statement, 9);
        row.firstChild = sqlite3_column_int64(statement, 10);
        row.maskMipmap = sqlite3_column_int64(statement, 11);
        row.renderMipmap = sqlite3_column_int64(statement, 12);
        row.offsetX = sqlite3_column_int(statement, 13);
        row.offsetY = sqlite3_column_int(statement, 14);
        if (renderOffsetColumn >= 0) {
            row.renderOffsetX = sqlite3_column_int(statement, renderOffsetColumn);
            row.renderOffsetY = sqlite3_column_int(statement, renderOffsetColumn + 1);
        }
        if (materialColumn >= 0)
            row.imageMaterial = sqlite3_column_int64(statement, materialColumn) >= kImageMaterialBytes;
        if (vectorColumn >= 0) {
            row.vectorFields = sqlite3_column_type(statement, vectorColumn) != SQLITE_NULL;
            row.vectorType = sqlite3_column_int(statement, vectorColumn);
            row.strokeIndex = sqlite3_column_int64(statement, vectorColumn + 1);
            row.fillIndex = sqlite3_column_int64(statement, vectorColumn + 2);
            row.balloonIndex = sqlite3_column_int64(statement, vectorColumn + 3);
        }
        rows.emplace(row.mainId, std::move(row));
    }
    sqlite3_finalize(statement);
    return true;
}

bool readImport(const ClipContainer& container, ClipDatabase& database, ClipImport& out,
                std::string& error) {
    if (!database.hasTable("Canvas")) {
        error = "the document database has no Canvas table";
        return false;
    }
    out.width = int(database.integer("select CanvasWidth from Canvas limit 1"));
    out.height = int(database.integer("select CanvasHeight from Canvas limit 1"));
    const double resolution =
        database.number("select CanvasResolution from Canvas limit 1", {}, 72.0);
    out.resolution = resolution > 0.0 ? resolution : 72.0;
    const int64_t rootFolderId = database.integer("select CanvasRootFolder from Canvas limit 1");
    if (database.hasTable("Project"))
        out.version = database.text("select ProjectInternalVersion from Project limit 1");
    if (out.width <= 0 || out.height <= 0) {
        error = "the canvas is " + std::to_string(out.width) + "x" + std::to_string(out.height);
        return false;
    }

    std::unordered_map<int64_t, LayerRow> rows;
    if (!loadRows(database, rows, error)) return false;
    const auto root = rows.find(rootFolderId);
    if (root == rows.end()) {
        error = "the root folder row " + std::to_string(rootFolderId) + " is not in the Layer table";
        return false;
    }

    // The child chain runs upward, bottom-most first, and a folder's children are emitted before
    // the folder itself, whose row paints nothing. A seen-id set breaks a chain that loops back.
    std::unordered_set<int64_t> seen;
    std::function<void(int64_t, int, std::vector<size_t>&)> walk =
        [&](int64_t firstChild, int depth, std::vector<size_t>& directChildren) {
            int64_t id = firstChild;
            while (id != 0 && depth <= kMaxFolderDepth && seen.insert(id).second) {
                const auto found = rows.find(id);
                if (found == rows.end()) break;
                const LayerRow& row = found->second;
                std::vector<size_t> subChildren;
                if (row.isFolder()) walk(row.firstChild, depth + 1, subChildren);
                const size_t myIdx = out.layers.size();
                out.layers.push_back(toLayer(container, database, row));
                for (size_t childIdx : subChildren) {
                    out.layers[childIdx].parentIndex = static_cast<int>(myIdx);
                }
                directChildren.push_back(myIdx);
                id = row.nextIndex;
            }
        };
    std::vector<size_t> rootChildren;
    walk(root->second.firstChild, 0, rootChildren);

    for (const ClipLayer& layer : out.layers) {
        ++out.report.layers;
        switch (layer.support) {
        case LayerSupport::Full: ++out.report.full; break;
        case LayerSupport::Partial: ++out.report.partial; break;
        case LayerSupport::None: ++out.report.unsupported; break;
        }
        if (layer.support != LayerSupport::Full)
            out.report.notes.push_back(layer.name + ": " + layer.note);
    }
    return true;
}

// SQLite reads files, not memory: the database chunk is written to a temporary file that goes
// away with the read, named per clock and counter so two readers never share one.
bool spillDatabase(const std::vector<uint8_t>& bytes, std::string& path, std::string& error) {
    std::error_code code;
    const std::filesystem::path directory = std::filesystem::temp_directory_path(code);
    if (code) {
        error = "no temporary directory: " + code.message();
        return false;
    }
    static unsigned counter = 0;
    const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path file =
        directory / ("prisma_clip_" + std::to_string(tick) + "_" + std::to_string(counter++)
                     + ".sqlite");
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out) {
        error = "cannot write " + file.string();
        return false;
    }
    out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    if (!out) {
        error = "cannot write " + file.string();
        return false;
    }
    path = file.string();
    return true;
}

} // namespace

bool ClipReader::read(const std::string& path, ClipImport& out, std::string& error) {
    out = ClipImport();
    ClipContainer container;
    if (!container.open(path, error)) return false;
    const ClipChunk* databaseChunk = container.find("CHNKSQLi");
    if (databaseChunk == nullptr) {
        error = "the container has no CHNKSQLi chunk";
        return false;
    }
    std::vector<uint8_t> databaseBytes;
    if (!container.payload(*databaseChunk, databaseBytes, error)) return false;

    std::string spilled;
    if (!spillDatabase(databaseBytes, spilled, error)) return false;

    ClipDatabase database;
    bool ok = database.open(spilled, error);
    if (ok) ok = readImport(container, database, out, error);
    database.close();
    std::error_code ignored;
    std::filesystem::remove(spilled, ignored);
    if (!ok) out = ClipImport();
    return ok;
}

} // namespace prisma
