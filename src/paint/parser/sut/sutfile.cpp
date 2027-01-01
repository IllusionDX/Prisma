#include "paint/parser/sut/sutfile.h"

#include "paint/curve.h"

#include <sqlite3.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace prisma {
namespace {

// ---- the database ----

// The column names of a table, with the index each one has. Every reader here goes by
// name: Clip Studio's column set changes between versions, so the positions cannot be
// trusted, and a parameter that is not there is simply not there.
bool columnIndexes(sqlite3 *db, const char *table, std::map<std::string, int> &out)
{
    out.clear();
    const std::string sql = "PRAGMA table_info('" + std::string(table) + "')";
    sqlite3_stmt *statement = nullptr;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &statement, nullptr) != SQLITE_OK)
        return false;
    while (sqlite3_step(statement) == SQLITE_ROW) {
        const unsigned char *name = sqlite3_column_text(statement, 1);
        if (name != nullptr)
            out[reinterpret_cast<const char *>(name)] = sqlite3_column_int(statement, 0);
    }
    sqlite3_finalize(statement);
    return !out.empty();
}

// One column of the first row of a one-row table, by name.
double scalarNumber(sqlite3 *db, const char *table, const char *column, double fallback)
{
    const std::string sql =
        "SELECT " + std::string(column) + " FROM " + std::string(table) + " LIMIT 1";
    sqlite3_stmt *statement = nullptr;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &statement, nullptr) != SQLITE_OK)
        return fallback;
    double value = fallback;
    if (sqlite3_step(statement) == SQLITE_ROW && sqlite3_column_type(statement, 0) != SQLITE_NULL)
        value = sqlite3_column_double(statement, 0);
    sqlite3_finalize(statement);
    return value;
}

std::string scalarText(sqlite3 *db, const char *table, const char *column)
{
    const std::string sql =
        "SELECT " + std::string(column) + " FROM " + std::string(table) + " LIMIT 1";
    sqlite3_stmt *statement = nullptr;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &statement, nullptr) != SQLITE_OK)
        return std::string();
    std::string value;
    if (sqlite3_step(statement) == SQLITE_ROW) {
        const unsigned char *text = sqlite3_column_text(statement, 0);
        if (text != nullptr) value = reinterpret_cast<const char *>(text);
    }
    sqlite3_finalize(statement);
    return value;
}

// The variant that is live: the one the Node points at, or the first there is. A variant
// is one row with one column per parameter, so it is read on the row itself and asked
// for by name.
class VariantRow {
public:
    ~VariantRow() { close(); }

    bool open(sqlite3 *db, long long variantId)
    {
        close();
        if (!columnIndexes(db, "Variant", columns_)) return false;
        if (variantId >= 0) {
            if (sqlite3_prepare_v2(db, "SELECT * FROM Variant WHERE VariantID = ?", -1,
                                   &statement_, nullptr) == SQLITE_OK) {
                sqlite3_bind_int64(statement_, 1, variantId);
                if (sqlite3_step(statement_) == SQLITE_ROW) return true;
            }
            close();
        }
        if (sqlite3_prepare_v2(db, "SELECT * FROM Variant LIMIT 1", -1, &statement_, nullptr)
            != SQLITE_OK)
            return false;
        return sqlite3_step(statement_) == SQLITE_ROW;
    }

    double number(const char *column, double fallback) const
    {
        const int at = indexOf(column);
        if (at < 0 || sqlite3_column_type(statement_, at) == SQLITE_NULL) return fallback;
        return sqlite3_column_double(statement_, at);
    }

    std::vector<uint8_t> blob(const char *column) const
    {
        std::vector<uint8_t> out;
        const int at = indexOf(column);
        if (at < 0 || sqlite3_column_type(statement_, at) != SQLITE_BLOB) return out;
        const void *data = sqlite3_column_blob(statement_, at);
        const int size = sqlite3_column_bytes(statement_, at);
        if (data != nullptr && size > 0) {
            const auto *bytes = static_cast<const uint8_t *>(data);
            out.assign(bytes, bytes + size);
        }
        return out;
    }

private:
    int indexOf(const char *column) const
    {
        if (statement_ == nullptr) return -1;
        const auto it = columns_.find(column);
        return it == columns_.end() ? -1 : it->second;
    }

    void close()
    {
        if (statement_ != nullptr) sqlite3_finalize(statement_);
        statement_ = nullptr;
        columns_.clear();
    }

    sqlite3_stmt *statement_ = nullptr;
    std::map<std::string, int> columns_;
};

// ---- the dynamics ----

uint32_t bigEndian32(const uint8_t *data)
{
    return (uint32_t(data[0]) << 24) | (uint32_t(data[1]) << 16) | (uint32_t(data[2]) << 8)
           | uint32_t(data[3]);
}

double bigEndianDouble(const uint8_t *data)
{
    uint64_t bits = 0;
    for (int i = 0; i < 8; ++i) bits = (bits << 8) | uint64_t(data[i]);
    double value = 0.0;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

// One input as the file writes it: the flag that says it is on, the sensor here that
// answers to it, and where its minimum and maximum sit among the header's words. The
// words are per input type, and only the tilt has a maximum; a word of -1 means 100%,
// which is what every input but the tilt tops out at.
//
// The curve blocks sit in the same order, one per active input, so every input has to be
// walked - even one that is not mapped - or the block of the next one would be read as
// its own.
struct InputSpec {
    uint32_t flag;
    Sensor sensor;
    int minimumWord;
    int maximumWord;
    bool mapped;
};

constexpr InputSpec kInputs[] = {
    {0x10, Sensor::Pressure, 3, -1, true},
    {0x20, Sensor::TiltX, 4, 10, false},   // the canvas does not hand the pen's tilt over yet
    {0x40, Sensor::Speed, 5, -1, true},
    {0x80, Sensor::Random, 6, -1, true},
};

// One curve block: [12, count, 16] and count points of two big-endian doubles, x and y.
bool readCurveBlock(const std::vector<uint8_t> &blob, size_t at,
                    std::vector<CurvePoint> &points, size_t &next)
{
    if (at + 12 > blob.size()) return false;
    if (bigEndian32(&blob[at]) != 12 || bigEndian32(&blob[at + 8]) != 16) return false;
    const uint32_t count = bigEndian32(&blob[at + 4]);
    if (count < 2 || at + 12 + size_t(count) * 16 > blob.size()) return false;
    points.clear();
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t *point = &blob[at + 12 + size_t(i) * 16];
        points.push_back({float(bigEndianDouble(point)), float(bigEndianDouble(point + 8))});
    }
    next = at + 12 + size_t(count) * 16;
    return true;
}

// What one effector column holds, added to the dynamics under `param`. False when the
// record shapes nothing: no input is on (a curve left behind is not one being applied),
// or the record is too short to read.
bool addEffector(const std::vector<uint8_t> &blob, DynParam param, Dynamics &dynamics)
{
    if (blob.size() < 44) return false;
    const uint32_t flags = bigEndian32(&blob[8]);
    if (flags == 0) return false;
    bool added = false;
    size_t at = 44;
    for (const InputSpec &input : kInputs) {
        if ((flags & input.flag) == 0) continue;
        std::vector<CurvePoint> points;
        size_t next = at;
        const bool hasBlock = readCurveBlock(blob, at, points, next);
        if (!hasBlock) {
            // Speed and random inputs may store only a minimum floor in the header with no
            // trailing curve block: speed falls from 1.0 (slow) to min (fast), while random
            // spans from min to 1.0.
            if ((input.flag == 0x40 || input.flag == 0x80) && input.mapped) {
                const double minimum =
                    double(int32_t(bigEndian32(&blob[size_t(input.minimumWord) * 4]))) / 100.0;
                const float lo = float(std::clamp(minimum, 0.0, 1.0));
                Curve curve;
                if (input.flag == 0x40)
                    curve.setPoints({{0.0f, 1.0f}, {1.0f, lo}});
                else
                    curve.setPoints({{0.0f, lo}, {1.0f, 1.0f}});
                curve.setInterpolation(CurveInterp::QuadBSpline);
                dynamics.add(param, input.sensor, curve);
                added = true;
                continue;
            }
            return added;
        }
        at = next;
        if (!input.mapped) continue;
        const double minimum = double(int32_t(bigEndian32(&blob[size_t(input.minimumWord) * 4])));
        const double maximum = input.maximumWord < 0
                                   ? 100.0
                                   : double(int32_t(bigEndian32(&blob[size_t(input.maximumWord) * 4])));
        // The file's percentages become this program's fractions: a point the file shapes
        // to 100% is a factor of one.
        std::vector<CurvePoint> mapped;
        mapped.reserve(points.size());
        for (const CurvePoint &point : points) {
            const double shaped = (minimum + double(point.y) * (maximum - minimum)) / 100.0;
            mapped.push_back({point.x, float(std::clamp(shaped, 0.0, 4.0))});
        }
        Curve curve;
        curve.setPoints(mapped);
        curve.setInterpolation(CurveInterp::QuadBSpline);
        dynamics.add(param, input.sensor, curve);
        added = true;
    }
    return added;
}

// ---- the tip ----

struct TarEntry {
    std::string name;
    std::vector<uint8_t> bytes;
};

// The plain files inside a material archive. Clip Studio writes small, ordinary tars:
// short names and no GNU extensions, so this reads what is needed and walks on.
std::vector<TarEntry> readTar(const std::vector<uint8_t> &data)
{
    std::vector<TarEntry> out;
    size_t at = 0;
    while (at + 512 <= data.size()) {
        const uint8_t *header = &data[at];
        bool blank = true;
        for (int i = 0; i < 512 && blank; ++i) blank = header[i] == 0;
        if (blank) break;
        std::string name;
        for (int i = 0; i < 100 && header[i] != 0; ++i) name.push_back(char(header[i]));
        long long size = 0;
        for (int i = 124; i < 136 && header[i] >= '0' && header[i] <= '7'; ++i)
            size = size * 8 + (header[i] - '0');
        const char type = char(header[156]);
        const size_t payload = size > 0 ? size_t(size) : 0;
        at += 512;
        if ((type == '0' || type == 0) && at + payload <= data.size()) {
            TarEntry entry;
            entry.name = name;
            entry.bytes.assign(data.begin() + size_t(at), data.begin() + size_t(at + payload));
            out.push_back(std::move(entry));
        }
        at += (payload + 511) / 512 * 512;
    }
    return out;
}

// The material that is the tip: the one whose layer data calls it a BrushPattern, whose
// thumbnail is the pattern image itself. The other materials are paper textures and the
// like, which this program has no engine for.
std::vector<uint8_t> tipFromMaterial(const std::vector<uint8_t> &tar)
{
    bool pattern = false;
    std::vector<uint8_t> png;
    for (const TarEntry &entry : readTar(tar)) {
        if (entry.name.find("layerData.xml") != std::string::npos) {
            const std::string xml(entry.bytes.begin(), entry.bytes.end());
            pattern = xml.find("<data>BrushPattern</data>") != std::string::npos;
        }
        if (entry.name.find("thumbnail.png") != std::string::npos) png = entry.bytes;
    }
    return pattern ? png : std::vector<uint8_t>();
}

// The layer file a texture's image lives in: TextureImage is a reference, not pixels, and the
// path rides inside it as UTF-16BE text ("Paint106:<uuid>:data:material_0.layer"). The name is
// what says which material archive holds the pattern.
std::string textureMaterialName(const std::vector<uint8_t> &blob)
{
    if (blob.size() < 4) return {};
    // Clip Studio writes this reference little-endian; the big-endian pass is what a version
    // that wrote it the other way would need, and costs one compare.
    const auto decode = [&blob](bool littleEndian) {
        std::string text;
        text.reserve(blob.size() / 2);
        for (size_t i = 0; i + 1 < blob.size(); i += 2) {
            const unsigned unit = littleEndian ? (unsigned(blob[i]) | (unsigned(blob[i + 1]) << 8))
                                               : ((unsigned(blob[i]) << 8) | unsigned(blob[i + 1]));
            if (unit == 0) continue;                 // the blob is padded with them
            text.push_back(unit < 128 ? char(unit) : '?');
        }
        return text;
    };
    const std::string needle = "data:material_";
    std::string text = decode(true);
    if (text.find(needle) == std::string::npos) text = decode(false);
    const size_t at = text.find(needle);
    if (at == std::string::npos) return {};
    const size_t end = text.find(".layer", at);
    if (end == std::string::npos) return {};
    // The reference separates with colons; the archive's entries use slashes. What matters is
    // the file name, so that is what is kept.
    std::string path = text.substr(at, end + 6 - at);
    for (char &c : path)
        if (c == ':') c = '/';
    const size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

// The pattern image of the material archive that holds `want`: the thumbnail, which is the
// material's own picture. The full-resolution copy is a layer blob this reader does not decode
// yet, so the pattern arrives at the thumbnail's size - the right pattern, less of it.
std::vector<uint8_t> textureFromMaterial(const std::vector<uint8_t> &tar, const std::string &want)
{
    if (want.empty()) return {};
    bool found = false;
    std::vector<uint8_t> png;
    for (const TarEntry &entry : readTar(tar)) {
        if (entry.name.find(want) != std::string::npos) found = true;
        if (entry.name.find("thumbnail.png") != std::string::npos) png = entry.bytes;
    }
    return found ? png : std::vector<uint8_t>();
}

std::vector<std::vector<uint8_t>> materialFiles(sqlite3 *db)
{
    std::vector<std::vector<uint8_t>> out;
    sqlite3_stmt *statement = nullptr;
    if (sqlite3_prepare_v2(db, "SELECT FileData FROM MaterialFile", -1, &statement, nullptr)
        != SQLITE_OK)
        return out;
    while (sqlite3_step(statement) == SQLITE_ROW) {
        const void *data = sqlite3_column_blob(statement, 0);
        const int size = sqlite3_column_bytes(statement, 0);
        if (data != nullptr && size > 0) {
            const auto *bytes = static_cast<const uint8_t *>(data);
            out.emplace_back(bytes, bytes + size);
        }
    }
    sqlite3_finalize(statement);
    return out;
}

} // namespace

bool readSutFile(const std::string &path, SutBrush &out, std::string &error)
{
    struct DbGuard {
        sqlite3 *db = nullptr;
        ~DbGuard()
        {
            if (db != nullptr) sqlite3_close(db);
        }
    };

    DbGuard guard;
    if (sqlite3_open_v2(path.c_str(), &guard.db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
        error = guard.db != nullptr ? sqlite3_errmsg(guard.db) : std::string("cannot open the file");
        return false;
    }
    sqlite3 *db = guard.db;
    const auto giveUp = [&](const char *reason) {
        error = reason;
        return false;
    };

    VariantRow variant;
    if (!variant.open(db, static_cast<long long>(scalarNumber(db, "Node", "NodeVariantID", -1))))
        return giveUp("no Variant table to read");

    out = SutBrush();
    out.name = scalarText(db, "Node", "NodeName");
    out.toolOp = std::clamp(int(scalarNumber(db, "Node", "NodeInputOp", 10.0)), 0, 99);
    out.size = float(std::max(0.5, variant.number("BrushSize", 24.0)));
    out.hardness = float(std::clamp(variant.number("BrushHardness", 100.0) / 100.0, 0.0, 1.0));
    out.opacity = float(std::clamp(variant.number("Opacity", 100.0) / 100.0, 0.0, 1.0));
    out.flow = float(std::clamp(variant.number("BrushFlow", 100.0) / 100.0, 0.0, 1.0));
    out.intervalType = std::clamp(int(variant.number("BrushAutoIntervalType", 0.0)), 0, 99);
    out.sizeUnit = std::clamp(int(variant.number("BrushSizeUnit", 0.0)), 0, 99);
    out.spacing =
        float(std::clamp(variant.number("BrushInterval", 10.0) / 100.0, 0.01, 1.0));
    out.antialias = std::clamp(int(variant.number("AntiAlias", 2.0)), 0, 3);
    // The tip's own base rotation, in degrees, which is a turn of a circle here.
    out.angle = float(std::fmod(std::max(0.0, variant.number("BrushRotation", 0.0)) / 360.0, 1.0));
    // The tip's spin: the flag word that says what turns it, and the span of the random
    // turn.
    out.rotationEffector = int(variant.number("BrushRotationEffector", 0.0));
    out.rotationRandomScale =
        float(std::clamp(variant.number("BrushRotationRandomScale", 0.0) / 100.0, 0.0, 1.0));
    // The dab's thickness and whether the squeeze runs vertically.
    out.thickness = float(std::clamp(variant.number("BrushThickness", 100.0) / 100.0, 0.05, 1.0));
    out.thicknessVertical = variant.number("BrushVerticalThicknes", 0.0) != 0.0;
    // The interval-driven flow, the stabilizer, and the texture read per dab rather than
    // per canvas.
    out.adjustFlowByInterval = variant.number("BrushAdjustFlowByInterval", 0.0) != 0.0;
    out.flickerReduction = std::clamp(int(variant.number("FlickerReduction", 0.0)), 0, 15);
    out.stickness = int(variant.number("Stickness", 0.0));
    out.blendPatternByDarken = variant.number("BrushBlendPatternByDarken", 0.0) != 0.0;
    out.changePatternColor = variant.number("BrushChangePatternColor", 0.0) != 0.0;
    out.hueChange = float(std::clamp(std::fabs(variant.number("BrushHueChange", 0.0)) / 180.0, 0.0, 1.0));
    out.saturationChange =
        float(std::clamp(std::fabs(variant.number("BrushSaturationChange", 0.0)) / 100.0, 0.0, 1.0));
    out.valueChange =
        float(std::clamp(std::fabs(variant.number("BrushValueChange", 0.0)) / 100.0, 0.0, 1.0));
    out.subColorMix =
        float(std::clamp(std::fabs(variant.number("BrushSubColor", 0.0)) / 100.0, 0.0, 1.0));
    out.changeStrokeColor = variant.number("BrushChangeStrokeColor", 0.0) != 0.0;
    out.strokeHueChange =
        float(std::clamp(std::fabs(variant.number("BrushStrokeHueChange", 0.0)) / 180.0, 0.0, 1.0));
    out.strokeSaturationChange =
        float(std::clamp(std::fabs(variant.number("BrushStrokeSaturationChange", 0.0)) / 100.0, 0.0, 1.0));
    out.strokeValueChange =
        float(std::clamp(std::fabs(variant.number("BrushStrokeValueChange", 0.0)) / 100.0, 0.0, 1.0));
    out.strokeSubColorMix =
        float(std::clamp(std::fabs(variant.number("BrushStrokeSubColor", 0.0)) / 100.0, 0.0, 1.0));
    out.textureForPlot = variant.number("TextureForPlot", 0.0) != 0.0;
    out.textureInvert = variant.number("TextureReverseDensity", 0.0) != 0.0;
    out.textureEmphasize = variant.number("TextureStressDensity", 0.0) != 0.0;
    out.compositeMode = int(variant.number("CompositeMode", 0.0));
    out.compositeKnown = sutCompositeFromValue(out.compositeMode, out.composite);
    if (!out.compositeKnown) out.composite = SutComposite::Normal;
    out.useIn = variant.number("BrushUseIn", 0.0) != 0.0;
    out.useOut = variant.number("BrushUseOut", 0.0) != 0.0;
    out.inLength = float(variant.number("BrushInLength", 0.0));
    out.inRatio = float(variant.number("BrushInRatio", 0.0));
    out.outLength = float(variant.number("BrushOutLength", 0.0));
    out.outRatio = float(variant.number("BrushOutRatio", 0.0));
    out.inOutType = std::clamp(int(variant.number("BrushInOutType", 0.0)), 0, 2);
    out.inOutBySpeed = variant.number("BrushInOutBySpeed", 0.0) != 0.0;
    {
        const std::vector<uint8_t> targetBlob = variant.blob("BrushInOutTarget");
        if (targetBlob.size() >= 12) {
            const uint32_t headerSize = bigEndian32(&targetBlob[0]);
            const uint32_t count = bigEndian32(&targetBlob[4]);
            const uint32_t recSize = bigEndian32(&targetBlob[8]);
            if (headerSize >= 12 && recSize >= 12) {
                for (uint32_t i = 0; i < count; ++i) {
                    const size_t off = size_t(headerSize) + size_t(i) * size_t(recSize);
                    if (off + 12 > targetBlob.size()) break;
                    const uint32_t propId = bigEndian32(&targetBlob[off]);
                    const uint32_t enabled = bigEndian32(&targetBlob[off + 4]);
                    const int32_t minPct = int32_t(bigEndian32(&targetBlob[off + 8]));
                    const float minFrac = float(std::clamp(double(minPct) / 100.0, 0.0, 1.0));
                    if (propId == 0x3fdu) {
                        out.inOutSize = (enabled != 0);
                        out.inOutSizeMin = minFrac;
                    } else if (propId == 0x43au) {
                        out.inOutFlow = (enabled != 0);
                        out.inOutFlowMin = minFrac;
                    }
                }
            }
        }
    }
    // The watercolor model, read whole: the engine has the mixing, so what the file says
    // about it is what the brush paints with.
    out.useWaterColor = variant.number("BrushUseWaterColor", 0.0) != 0.0;
    out.colorMixingMode = std::clamp(int(variant.number("BrushWaterColor", 0.0)), 0, 2);
    out.mixingSpace = std::clamp(int(variant.number("BrushColorMixingMode", 0.0)), 0, 1);
    out.lmsLinearity = std::clamp(int(variant.number("BrushLMSLinearity", 0.0)), 0, 4);
    out.mixColor = float(std::clamp(variant.number("BrushMixColor", 75.0) / 100.0, 0.0, 1.0));
    out.mixAlpha = float(std::clamp(variant.number("BrushMixAlpha", 50.0) / 100.0, 0.0, 1.0));
    out.colorStretch =
        float(std::clamp(variant.number("BrushMixColorExtension", 0.0) / 100.0, 0.0, 1.0));
    out.blur = float(std::max(0.0, variant.number("BrushBlur", 0.0)));
    out.blurUnit = std::clamp(int(variant.number("BrushBlurUnit", 0.0)), 0, 2);
    out.blurLinkSize = variant.number("BrushBlurLinkSize", 0.0) != 0.0;

    addEffector(variant.blob("BrushSizeEffector"), DynParam::Size, out.dynamics);
    addEffector(variant.blob("BrushIntervalEffector"), DynParam::Interval, out.dynamics);
    addEffector(variant.blob("BrushThicknessEffector"), DynParam::Thickness, out.dynamics);
    // The mixture's two knobs answer to the same inputs as everything else: the amount of
    // paint and the density of paint are shaped by their own curves.
    addEffector(variant.blob("BrushMixColorEffector"), DynParam::AmountOfPaint, out.dynamics);
    addEffector(variant.blob("BrushMixAlphaEffector"), DynParam::DensityOfPaint, out.dynamics);
    addEffector(variant.blob("BrushBlurEffector"), DynParam::Blur, out.dynamics);
    // The texture's depth answers to the same sensors: the press can show or hide the
    // pattern.
    addEffector(variant.blob("TextureDensityEffector"), DynParam::TextureDepth, out.dynamics);
    // Keep per-dab flow and stroke-level opacity ceiling on separate dynamic channels.
    addEffector(variant.blob("BrushFlowEffector"), DynParam::Opacity, out.dynamics);
    addEffector(variant.blob("BrushOpacityEffector"), DynParam::StrokeOpacity, out.dynamics);

    for (const std::vector<uint8_t> &material : materialFiles(db)) {
        out.tipPng = tipFromMaterial(material);
        if (!out.tipPng.empty()) break;
    }

    // The texture: the file names a material in TextureImage and says how to read it in the
    // columns beside it. Without an image the numbers are the panel's defaults, which is why
    // the reference and not the numbers is what says a brush has a pattern.
    const std::string textureLayer = textureMaterialName(variant.blob("TextureImage"));
    out.hasTexture = !textureLayer.empty();
    if (out.hasTexture) {
        out.textureScale = float(std::clamp(variant.number("TextureScale2", 100.0) / 100.0, 0.01, 8.0));
        out.textureRotate = float(std::clamp(variant.number("TextureRotate", 0.0) / 360.0, 0.0, 1.0));
        out.textureDensity = float(std::clamp(variant.number("TextureDensity", 0.0) / 100.0, 0.0, 1.0));
        out.textureComposite = int(variant.number("TextureCompositeMode", 0.0));
        out.textureBrightness = int(variant.number("TextureBrightness", 0.0));
        out.textureContrast = int(variant.number("TextureContrast", 0.0));
        for (const std::vector<uint8_t> &material : materialFiles(db)) {
            out.texturePng = textureFromMaterial(material, textureLayer);
            if (!out.texturePng.empty()) break;
        }
    }

    return true;
}

} // namespace prisma
