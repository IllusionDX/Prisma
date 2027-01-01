#include "paint/parser/sut/sutfile.h"

#include "paint/curve.h"

#include <sqlite3.h>
#include <zlib.h>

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

uint16_t bigEndian16(const uint8_t *data)
{
    return uint16_t((uint16_t(data[0]) << 8) | uint16_t(data[1]));
}

uint32_t littleEndian32(const uint8_t *data)
{
    return uint32_t(data[0]) | (uint32_t(data[1]) << 8) | (uint32_t(data[2]) << 16) |
           (uint32_t(data[3]) << 24);
}

size_t readSqliteVarint(const uint8_t *buf, size_t len, size_t at, uint64_t &out)
{
    out = 0;
    for (int i = 0; i < 8; ++i) {
        if (at >= len) return len + 1;
        const uint8_t b = buf[at++];
        out = (out << 7) | uint64_t(b & 0x7Fu);
        if ((b & 0x80u) == 0u) return at;
    }
    if (at >= len) return len + 1;
    out = (out << 8) | uint64_t(buf[at++]);
    return at;
}

size_t findBytes(const uint8_t *hay, size_t hayLen, const uint8_t *needle, size_t needleLen,
                 size_t from = 0)
{
    if (needleLen == 0 || from + needleLen > hayLen) return hayLen;
    const uint8_t *found = std::search(hay + from, hay + hayLen, needle, needle + needleLen);
    return found == hay + hayLen ? hayLen : size_t(found - hay);
}

// Decodes a full-resolution material `.layer` archive member (an embedded SQLite
// page-size-1024 database following the container's second `dATA` marker) into straight
// RGBA8888. Returns false if the container layout or block payloads are unrecognized.
bool decodeMaterialLayer(const std::vector<uint8_t> &raw, SutRawImage &out)
{
    out = SutRawImage{};
    static constexpr uint8_t kMagic[8] = {0x89, 'C', '2', 'F', 0x0D, 0x0A, 0x1A, 0x0A};
    if (raw.size() < 4096 || std::memcmp(raw.data(), kMagic, 8) != 0) return false;

    static constexpr uint8_t kDataTag[4] = {'d', 'A', 'T', 'A'};
    const size_t p2 = findBytes(raw.data(), raw.size(), kDataTag, 4, 0x1C);
    if (p2 >= raw.size() || p2 + 6 >= raw.size()) return false;
    const size_t dbStart = p2 + 6;

    // Infer the 1-indexed page-1 base offset from the first sequential overflow chain.
    constexpr size_t kPageSize = 1024;
    size_t base = 0x34;
    const size_t scanLimit = std::min(raw.size() - 4 * kPageSize, size_t(0x20000));
    for (size_t i = dbStart; i + 3 * kPageSize <= scanLimit; i += kPageSize) {
        const uint32_t v = bigEndian32(&raw[i]);
        if (v >= 1 && v < 200 && bigEndian32(&raw[i + kPageSize]) == v + 1 &&
            bigEndian32(&raw[i + 2 * kPageSize]) == v + 2) {
            const size_t targetOff = i + kPageSize;
            const size_t span = size_t(v - 1) * kPageSize;
            if (targetOff >= span) {
                base = targetOff - span;
                break;
            }
        }
    }

    static constexpr uint8_t kBeginUtf16[] = {
        0, 'B', 0, 'l', 0, 'o', 0, 'c', 0, 'k', 0, 'D', 0, 'a', 0, 't', 0, 'a', 0,
        'B', 0, 'e', 0, 'g', 0, 'i', 0, 'n', 0, 'C', 0, 'h', 0, 'u', 0, 'n', 0, 'k'};
    static constexpr uint8_t kParamUtf16[] = {0, 'P', 0, 'a', 0, 'r', 0, 'a', 0, 'm',
                                              0, 'e', 0, 't', 0, 'e', 0, 'r'};

    constexpr size_t kMaxLocal = kPageSize - 35;
    constexpr size_t kMinLocal = ((kPageSize - 12) * 32 / 255) - 23;
    constexpr size_t kMaxPayload = 64u * 1024u * 1024u;

    std::vector<uint8_t> row;
    std::vector<uint8_t> blockBuf;

    for (size_t pOff = dbStart; pOff + kPageSize <= raw.size(); pOff += kPageSize) {
        const uint8_t *pg = &raw[pOff];
        if (pg[0] != 0x0D) continue;
        const uint16_t cellCount = bigEndian16(pg + 3);
        if (cellCount == 0 || cellCount > 200) continue;

        for (uint16_t ci = 0; ci < cellCount; ++ci) {
            if (8 + size_t(ci) * 2 + 2 > kPageSize) break;
            const uint16_t cellOff = bigEndian16(pg + 8 + size_t(ci) * 2);
            if (cellOff < 8 || cellOff >= kPageSize) continue;

            uint64_t payloadLen = 0;
            uint64_t rowId = 0;
            size_t o = readSqliteVarint(pg, kPageSize, cellOff, payloadLen);
            if (o > kPageSize) continue;
            o = readSqliteVarint(pg, kPageSize, o, rowId);
            if (o > kPageSize || payloadLen < 200 || payloadLen > kMaxPayload) continue;
            (void)rowId;

            size_t local = size_t(payloadLen);
            if (payloadLen > kMaxLocal) {
                const size_t k = kMinLocal + ((size_t(payloadLen) - kMinLocal) % (kPageSize - 4));
                local = k <= kMaxLocal ? k : kMinLocal;
            }
            if (o + local > kPageSize) continue;

            row.clear();
            row.reserve(size_t(payloadLen));
            row.insert(row.end(), pg + o, pg + o + local);

            if (size_t(payloadLen) > local) {
                if (o + local + 4 > kPageSize) continue;
                uint32_t nextPage = bigEndian32(pg + o + local);
                size_t rem = size_t(payloadLen) - local;
                for (int hops = 0; nextPage != 0 && rem > 0 && hops < 65536; ++hops) {
                    const size_t pageSpan = size_t(nextPage - 1) * kPageSize;
                    if (base > raw.size() || pageSpan >= raw.size() - base) break;
                    const size_t nOff = base + pageSpan;
                    if (nOff < dbStart || nOff + kPageSize > raw.size()) break;
                    nextPage = bigEndian32(&raw[nOff]);
                    const size_t take = std::min(rem, kPageSize - 4);
                    row.insert(row.end(), raw.begin() + ptrdiff_t(nOff + 4),
                               raw.begin() + ptrdiff_t(nOff + 4 + take));
                    rem -= take;
                }
            }

            const size_t paramAt = findBytes(row.data(), row.size(), kParamUtf16, sizeof(kParamUtf16));
            if (paramAt >= row.size()) continue;
            const size_t pFields = paramAt + sizeof(kParamUtf16);
            if (pFields + 32 > row.size()) continue;

            const uint32_t width = bigEndian32(&row[pFields + 0]);
            const uint32_t height = bigEndian32(&row[pFields + 4]);
            const uint32_t gridW = bigEndian32(&row[pFields + 8]);
            const uint32_t gridH = bigEndian32(&row[pFields + 12]);
            const uint32_t bpp = bigEndian32(&row[pFields + 28]);
            if (width == 0 || height == 0 || width > 16384 || height > 16384) continue;
            if (gridW == 0 || gridH == 0 || gridW > 64 || gridH > 64) continue;
            if (bpp != 1 && bpp != 2 && bpp != 5) continue;

            const uint32_t maxBlocks = gridW * gridH;
            std::vector<uint8_t> rgba(size_t(width) * size_t(height) * 4u, 0u);
            uint32_t decodedCount = 0;

            size_t searchPos = pFields + 32;
            while (searchPos < row.size()) {
                const size_t bh =
                    findBytes(row.data(), row.size(), kBeginUtf16, sizeof(kBeginUtf16), searchPos);
                if (bh >= row.size()) break;
                searchPos = bh + sizeof(kBeginUtf16);
                if (bh < 8) continue;
                const size_t at = bh - 8;
                if (at + 66 > row.size()) break;

                const uint32_t bidx = bigEndian32(&row[at + 46]);
                const uint32_t decompSize = bigEndian32(&row[at + 50]);
                const uint32_t bw = bigEndian32(&row[at + 54]);
                const uint32_t bht = bigEndian32(&row[at + 58]);
                const uint32_t hasContent = bigEndian32(&row[at + 62]);
                if (hasContent == 0) continue;
                if (at + 74 > row.size()) break;

                const uint32_t compSize = littleEndian32(&row[at + 70]);
                if (at + 74 + size_t(compSize) > row.size()) continue;
                searchPos = at + 74 + size_t(compSize);
                if (bidx >= maxBlocks || bw == 0 || bht == 0) continue;
                const size_t planePixels = size_t(bw) * size_t(bht);
                if (decompSize != planePixels * size_t(bpp)) continue;

                blockBuf.resize(decompSize);
                uLongf outLen = uLongf(decompSize);
                if (uncompress(blockBuf.data(), &outLen, &row[at + 74], uLong(compSize)) != Z_OK ||
                    outLen != uLongf(decompSize)) {
                    continue;
                }

                const uint32_t bx = bidx % gridW;
                const uint32_t by = bidx / gridW;
                const uint32_t ox = bx * bw;
                const uint32_t oy = by * bht;
                if (ox >= width || oy >= height) continue;
                const uint32_t copyW = std::min(bw, width - ox);
                const uint32_t copyH = std::min(bht, height - oy);

                for (uint32_t y = 0; y < copyH; ++y) {
                    const size_t dstRow = (size_t(oy + y) * size_t(width) + size_t(ox)) * 4u;
                    const size_t srcRow = size_t(y) * size_t(bw);
                    for (uint32_t x = 0; x < copyW; ++x) {
                        uint8_t *dst = &rgba[dstRow + size_t(x) * 4u];
                        const uint8_t a = blockBuf[srcRow + size_t(x)];
                        if (bpp == 1) {
                            dst[0] = 0;
                            dst[1] = 0;
                            dst[2] = 0;
                            dst[3] = a;
                        } else if (bpp == 2) {
                            const uint8_t g = blockBuf[planePixels + srcRow + size_t(x)];
                            dst[0] = g;
                            dst[1] = g;
                            dst[2] = g;
                            dst[3] = a;
                        } else {
                            const uint8_t *bgra = &blockBuf[planePixels + (srcRow + size_t(x)) * 4u];
                            dst[0] = bgra[2];
                            dst[1] = bgra[1];
                            dst[2] = bgra[0];
                            dst[3] = a;
                        }
                    }
                }
                ++decodedCount;
            }

            if (decodedCount > 0) {
                out.width = int(width);
                out.height = int(height);
                out.rgba = std::move(rgba);
                return true;
            }
        }
    }
    return false;
}

struct MaterialTipEntry {
    std::string uuid;
    SutRawImage image;
    std::vector<uint8_t> png;
};

std::string extractXmlUuid(const std::string &xml)
{
    const size_t key = xml.find("uuid=\"");
    if (key == std::string::npos) return {};
    const size_t start = key + 6;
    const size_t end = xml.find('"', start);
    if (end == std::string::npos || end <= start) return {};
    return xml.substr(start, end - start);
}

// Extracts ordered material UUIDs from a BrushPatternImageArray blob (UTF-16BE references
// containing "...:<uuid>:data:material*.layer").
std::vector<std::string> patternArrayUuids(const std::vector<uint8_t> &blob)
{
    std::vector<std::string> out;
    if (blob.size() < 16) return out;
    const auto decode = [&blob](bool littleEndian) {
        std::string text;
        text.reserve(blob.size() / 2);
        for (size_t i = 0; i + 1 < blob.size(); i += 2) {
            const unsigned unit = littleEndian ? (unsigned(blob[i]) | (unsigned(blob[i + 1]) << 8))
                                               : ((unsigned(blob[i]) << 8) | unsigned(blob[i + 1]));
            if (unit == 0) continue;
            text.push_back(unit < 128 ? char(unit) : '?');
        }
        return text;
    };
    std::string text = decode(true);
    if (text.find(":data:material") == std::string::npos) text = decode(false);
    size_t pos = 0;
    while (pos < text.size()) {
        const size_t marker = text.find(":data:material", pos);
        if (marker == std::string::npos) break;
        const size_t colon = text.rfind(':', marker - 1);
        if (colon != std::string::npos && marker > colon + 8) {
            const std::string uuid = text.substr(colon + 1, marker - colon - 1);
            if (!uuid.empty()) out.push_back(uuid);
        }
        pos = marker + 14;
    }
    return out;
}

// The material that is a tip: the one whose layer data calls it a BrushPattern, preferring
// the full-resolution `.layer` image and keeping the thumbnail PNG as fallback.
bool tipFromMaterial(const std::vector<uint8_t> &tar, MaterialTipEntry &out)
{
    bool pattern = false;
    std::vector<uint8_t> layerBytes;
    std::vector<uint8_t> png;
    std::string uuid;
    for (const TarEntry &entry : readTar(tar)) {
        if (entry.name.find("layerData.xml") != std::string::npos) {
            const std::string xml(entry.bytes.begin(), entry.bytes.end());
            pattern = xml.find("<data>BrushPattern</data>") != std::string::npos;
            uuid = extractXmlUuid(xml);
        }
        if (entry.name.find(".layer") != std::string::npos) layerBytes = entry.bytes;
        if (entry.name.find("thumbnail.png") != std::string::npos) png = entry.bytes;
    }
    if (!pattern) return false;
    out = MaterialTipEntry{};
    out.uuid = std::move(uuid);
    if (!layerBytes.empty()) decodeMaterialLayer(layerBytes, out.image);
    out.png = std::move(png);
    return out.image.valid() || !out.png.empty();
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
    const std::string needle = "data:material";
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

// Decodes the requested material layer image at full resolution, keeping thumbnail.png as fallback.
bool textureFromMaterial(const std::vector<uint8_t> &tar, const std::string &want,
                         SutRawImage &outImage, std::vector<uint8_t> &outPng)
{
    if (want.empty()) return false;
    std::vector<uint8_t> layerBytes;
    std::vector<uint8_t> png;
    bool found = false;
    for (const TarEntry &entry : readTar(tar)) {
        if (entry.name.find(want) != std::string::npos) {
            found = true;
            layerBytes = entry.bytes;
        }
        if (entry.name.find("thumbnail.png") != std::string::npos) png = entry.bytes;
    }
    if (!found) return false;
    if (!layerBytes.empty()) decodeMaterialLayer(layerBytes, outImage);
    outPng = std::move(png);
    return outImage.valid() || !outPng.empty();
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
    out.sizeUnit = std::clamp(int(variant.number("BrushSizeUnit", 0.0)), 0, 99);
    out.size = float(std::max(0.5, double(sutUnitToPixels(float(variant.number("BrushSize", 24.0)), out.sizeUnit))));
    out.hardness = float(std::clamp(variant.number("BrushHardness", 100.0) / 100.0, 0.0, 1.0));
    out.opacity = float(std::clamp(variant.number("Opacity", 100.0) / 100.0, 0.0, 1.0));
    out.flow = float(std::clamp(variant.number("BrushFlow", 100.0) / 100.0, 0.0, 1.0));
    out.intervalType = std::clamp(int(variant.number("BrushAutoIntervalType", 0.0)), 0, 99);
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
    out.flickerReduction = std::clamp(int(variant.number("FlickerReduction", 0.0)), 0, 100);
    out.flickerReductionBySpeed = variant.number("FlickerReductionBySpeed", 0.0) != 0.0;
    out.flickerReductionBySpeedType = int(variant.number("FlickerReductionBySpeedType", 0.0));
    out.stickness = int(variant.number("Stickness", 0.0));
    out.adjustVelocity = variant.number("BrushAdjustVelocity", 1.0) != 0.0;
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
    const int spraySizeUnit = std::clamp(int(variant.number("BrushSpraySizeUnit", 0.0)), 0, 99);
    out.useSpray = variant.number("BrushUseSpray", 0.0) != 0.0;
    out.spraySize = float(std::max(0.5, double(sutUnitToPixels(float(variant.number("BrushSpraySize", 8.0)), spraySizeUnit))));
    out.spraySizeSync = variant.number("BrushSpraySizeSyncBrushSize", 0.0) != 0.0;
    out.sprayDensity = std::max(1, int(std::lround(variant.number("BrushSprayDensity", 5.0))));
    out.sprayBias = float(std::clamp(variant.number("BrushSprayBias", 0.0) / 100.0, -1.0, 1.0));
    out.sprayRotation =
        float(std::fmod(std::max(0.0, variant.number("BrushRotationInSpray", 0.0)) / 360.0, 1.0));
    out.sprayRotationEffector = int(variant.number("BrushRotationEffectorInSpray", 0.0));
    out.sprayRotationRandom =
        float(std::clamp(variant.number("BrushRotationRandomInSpray", 0.0) / 100.0, 0.0, 1.0));
    const int waterEdgeRadiusUnit =
        std::clamp(int(variant.number("BrushWaterEdgeRadiusUnit", 0.0)), 0, 99);
    const int waterEdgeBlurUnit =
        std::clamp(int(variant.number("BrushWaterEdgeBlurUnit", 0.0)), 0, 99);
    out.useWaterEdge = variant.number("BrushUseWaterEdge", 0.0) != 0.0;
    out.waterEdgeRadius = float(std::max(0.5, double(sutUnitToPixels(float(variant.number("BrushWaterEdgeRadius", 3.0)), waterEdgeRadiusUnit))));
    out.waterEdgeAlphaPower =
        float(std::clamp(variant.number("BrushWaterEdgeAlphaPower", 20.0) / 100.0, 0.01, 1.0));
    out.waterEdgeValuePower =
        float(std::clamp(variant.number("BrushWaterEdgeValuePower", 0.0) / 100.0, 0.0, 1.0));
    out.waterEdgeBlur = float(std::max(0.0, double(sutUnitToPixels(float(variant.number("BrushWaterEdgeBlur", 0.0)), waterEdgeBlurUnit))));
    out.useDualBrush = variant.number("UseDualBrush", 0.0) != 0.0;
    out.dualCompositeMode = int(variant.number("DualBrushCompositeMode", 1.0));
    out.dualSyncSize = variant.number("SyncDualBrushSize", 0.0) != 0.0;
    out.dualSize = float(std::max(0.5, variant.number("DualSize", 30.0)));
    out.dualHardness = float(std::clamp(variant.number("DualHardness", 100.0) / 100.0, 0.0, 1.0));
    out.dualThickness = float(std::clamp(variant.number("DualThickness", 100.0) / 100.0, 0.05, 1.0));
    out.dualAngle =
        float(std::fmod(std::max(0.0, variant.number("DualRotation", 0.0)) / 360.0, 1.0));
    out.dualSpacing = float(std::clamp(variant.number("DualInterval", 10.0) / 100.0, 0.01, 2.0));
    out.dualFlow = float(std::clamp(variant.number("DualFlow", 100.0) / 100.0, 0.0, 1.0));
    out.textureForPlot = variant.number("TextureForPlot", 0.0) != 0.0;
    out.textureInvert = variant.number("TextureReverseDensity", 0.0) != 0.0;
    out.textureEmphasize = variant.number("TextureStressDensity", 0.0) != 0.0;
    out.compositeMode = int(variant.number("CompositeMode", 0.0));
    out.compositeKnown = sutCompositeFromValue(out.compositeMode, out.composite);
    if (!out.compositeKnown) out.composite = SutComposite::Normal;
    out.useIn = variant.number("BrushUseIn", 0.0) != 0.0;
    out.useOut = variant.number("BrushUseOut", 0.0) != 0.0;
    const int inLengthUnit = std::clamp(int(variant.number("BrushInLengthUnit", 0.0)), 0, 99);
    const int outLengthUnit = std::clamp(int(variant.number("BrushOutLengthUnit", 0.0)), 0, 99);
    out.inLength = sutUnitToPixels(float(variant.number("BrushInLength", 0.0)), inLengthUnit);
    out.inRatio = float(variant.number("BrushInRatio", 0.0));
    out.outLength = sutUnitToPixels(float(variant.number("BrushOutLength", 0.0)), outLengthUnit);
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
    out.blurUnit = std::clamp(int(variant.number("BrushBlurUnit", 0.0)), 0, 99);
    out.blur = float(std::max(0.0, double(sutUnitToPixels(float(variant.number("BrushBlur", 0.0)), out.blurUnit))));
    out.blurLinkSize = variant.number("BrushBlurLinkSize", 0.0) != 0.0;

    addEffector(variant.blob("BrushSizeEffector"), DynParam::Size, out.dynamics);
    addEffector(variant.blob("BrushIntervalEffector"), DynParam::Interval, out.dynamics);
    addEffector(variant.blob("BrushThicknessEffector"), DynParam::Thickness, out.dynamics);
    addEffector(variant.blob("BrushSpraySizeEffector"), DynParam::SpraySize, out.dynamics);
    addEffector(variant.blob("BrushSprayDensityEffector"), DynParam::SprayDensity, out.dynamics);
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

    out.usePatternImage = variant.number("BrushUsePatternImage", 1.0) != 0.0;
    out.patternOrder = std::clamp(int(variant.number("BrushPatternOrderType", 0.0)), 0, 4);
    out.patternReverseH = std::clamp(int(variant.number("BrushPatternReverseHorizontal", 0.0)), 0, 3);
    out.patternReverseV = std::clamp(int(variant.number("BrushPatternReverseVertical", 0.0)), 0, 3);
    out.ribbon = variant.number("BrushRibbon", 0.0) != 0.0;
    const std::vector<std::string> orderedUuids =
        patternArrayUuids(variant.blob("BrushPatternImageArray"));

    const std::vector<std::vector<uint8_t>> materials = materialFiles(db);
    std::vector<MaterialTipEntry> foundTips;
    for (const std::vector<uint8_t> &material : materials) {
        MaterialTipEntry entry;
        if (tipFromMaterial(material, entry)) foundTips.push_back(std::move(entry));
    }
    if (!foundTips.empty()) {
        std::vector<MaterialTipEntry> ordered;
        if (!orderedUuids.empty()) {
            ordered.reserve(orderedUuids.size());
            std::vector<bool> used(foundTips.size(), false);
            for (const std::string &wantUuid : orderedUuids) {
                for (size_t i = 0; i < foundTips.size(); ++i) {
                    if (!used[i] && !foundTips[i].uuid.empty() && foundTips[i].uuid == wantUuid) {
                        used[i] = true;
                        ordered.push_back(std::move(foundTips[i]));
                        break;
                    }
                }
            }
            for (size_t i = 0; i < foundTips.size(); ++i) {
                if (!used[i]) ordered.push_back(std::move(foundTips[i]));
            }
        } else {
            ordered = std::move(foundTips);
        }
        out.tipImages.reserve(ordered.size());
        out.tipPngs.reserve(ordered.size());
        for (MaterialTipEntry &e : ordered) {
            out.tipImages.push_back(std::move(e.image));
            out.tipPngs.push_back(std::move(e.png));
        }
        out.tipImage = out.tipImages.front();
        out.tipPng = out.tipPngs.front();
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
        for (const std::vector<uint8_t> &material : materials) {
            if (textureFromMaterial(material, textureLayer, out.textureImage, out.texturePng)) break;
        }
    }

    return true;
}

} // namespace prisma
