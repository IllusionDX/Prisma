#include "app_store.h"

#include "brush_library.h"
#include "app_settings.h"

#include <sqlite3.h>
#ifdef PRISMA_HAVE_ZLIB
#include <zlib.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_set>
#include <vector>

namespace prisma::desktop {
namespace {

constexpr int kSchemaVersion = 1;
constexpr uint32_t kAppIdStudio = 0x50524D41u; // "PRMA"
constexpr uint32_t kAppIdPtl = 0x5052544Cu;    // "PRTL"
constexpr const char* kClassicEngineId = "prisma.classic";
constexpr int kClassicEngineVersion = 1;

#ifndef PRISMA_APP_VERSION
#define PRISMA_APP_VERSION "0.1.1"
#endif

struct DbGuard {
    sqlite3* db = nullptr;
    ~DbGuard() {
        if (db) sqlite3_close(db);
    }
};

struct StmtGuard {
    sqlite3_stmt* stmt = nullptr;
    ~StmtGuard() {
        if (stmt) sqlite3_finalize(stmt);
    }
};

// Minimal zero-dependency FIPS 180-4 SHA-256 for content-addressed asset hashing.
class Sha256 {
public:
    Sha256() { reset(); }

    void reset() {
        state_ = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                  0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
        bit_len_ = 0;
        buf_len_ = 0;
    }

    void update(const void* data, size_t len) {
        const auto* p = static_cast<const uint8_t*>(data);
        for (size_t i = 0; i < len; ++i) {
            buf_[buf_len_++] = p[i];
            if (buf_len_ == 64) {
                compress(buf_.data());
                bit_len_ += 512;
                buf_len_ = 0;
            }
        }
    }

    void update_u32_le(uint32_t v) {
        const uint8_t b[4] = {
            static_cast<uint8_t>(v & 0xFFu),
            static_cast<uint8_t>((v >> 8) & 0xFFu),
            static_cast<uint8_t>((v >> 16) & 0xFFu),
            static_cast<uint8_t>((v >> 24) & 0xFFu),
        };
        update(b, 4);
    }

    std::string final_hex() {
        bit_len_ += static_cast<uint64_t>(buf_len_) * 8u;
        buf_[buf_len_++] = 0x80u;
        if (buf_len_ > 56) {
            while (buf_len_ < 64) buf_[buf_len_++] = 0;
            compress(buf_.data());
            buf_len_ = 0;
        }
        while (buf_len_ < 56) buf_[buf_len_++] = 0;
        for (int i = 7; i >= 0; --i) {
            buf_[buf_len_++] = static_cast<uint8_t>((bit_len_ >> (i * 8)) & 0xFFu);
        }
        compress(buf_.data());

        char hex[65];
        for (size_t i = 0; i < 8; ++i) {
            std::snprintf(hex + i * 8, 9, "%08x", state_[i]);
        }
        hex[64] = '\0';
        return std::string(hex);
    }

private:
    static uint32_t rotr(uint32_t x, uint32_t n) { return (x >> n) | (x << (32u - n)); }

    void compress(const uint8_t block[64]) {
        static constexpr uint32_t k[64] = {
            0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u,
            0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
            0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u,
            0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
            0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
            0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
            0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
            0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
            0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au,
            0x5b9cca4fu, 0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
            0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

        uint32_t w[64]{};
        for (int i = 0; i < 16; ++i) {
            w[i] = (static_cast<uint32_t>(block[i * 4]) << 24) |
                   (static_cast<uint32_t>(block[i * 4 + 1]) << 16) |
                   (static_cast<uint32_t>(block[i * 4 + 2]) << 8) |
                   static_cast<uint32_t>(block[i * 4 + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }

        uint32_t a = state_[0], b = state_[1], c = state_[2], d = state_[3];
        uint32_t e = state_[4], f = state_[5], g = state_[6], h = state_[7];
        for (int i = 0; i < 64; ++i) {
            const uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const uint32_t ch = (e & f) ^ ((~e) & g);
            const uint32_t t1 = h + S1 + ch + k[i] + w[i];
            const uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t t2 = S0 + maj;
            h = g;
            g = f;
            f = e;
            e = d + t1;
            d = c;
            c = b;
            b = a;
            a = t1 + t2;
        }
        state_[0] += a;
        state_[1] += b;
        state_[2] += c;
        state_[3] += d;
        state_[4] += e;
        state_[5] += f;
        state_[6] += g;
        state_[7] += h;
    }

    std::array<uint32_t, 8> state_{};
    std::array<uint8_t, 64> buf_{};
    uint64_t bit_len_ = 0;
    size_t buf_len_ = 0;
};

bool exec_sql(sqlite3* db, const char* sql) {
    char* err = nullptr;
    const int rc = sqlite3_exec(db, sql, nullptr, nullptr, &err);
    if (err) sqlite3_free(err);
    return rc == SQLITE_OK;
}

int query_pragma_int(sqlite3* db, const char* sql, int fallback = 0) {
    StmtGuard st;
    if (sqlite3_prepare_v2(db, sql, -1, &st.stmt, nullptr) != SQLITE_OK) return fallback;
    return sqlite3_step(st.stmt) == SQLITE_ROW ? sqlite3_column_int(st.stmt, 0) : fallback;
}

bool table_exists(sqlite3* db, const char* table_name) {
    StmtGuard st;
    if (sqlite3_prepare_v2(
            db, "SELECT 1 FROM sqlite_master WHERE type='table' AND name=?;",
            -1, &st.stmt, nullptr) != SQLITE_OK) {
        return false;
    }
    sqlite3_bind_text(st.stmt, 1, table_name, -1, SQLITE_TRANSIENT);
    return sqlite3_step(st.stmt) == SQLITE_ROW;
}

std::unordered_set<std::string> table_columns(sqlite3* db, const char* table_name) {
    std::unordered_set<std::string> cols;
    const std::string sql = std::string("PRAGMA table_info(") + table_name + ");";
    StmtGuard st;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st.stmt, nullptr) != SQLITE_OK) return cols;
    while (sqlite3_step(st.stmt) == SQLITE_ROW) {
        if (const unsigned char* nm = sqlite3_column_text(st.stmt, 1)) {
            cols.insert(reinterpret_cast<const char*>(nm));
        }
    }
    return cols;
}

bool ensure_column(sqlite3* db, const char* table_name, const char* col_name,
                   const char* col_def_sql) {
    const auto cols = table_columns(db, table_name);
    if (cols.count(col_name) > 0) return true;
    const std::string sql = std::string("ALTER TABLE ") + table_name + " ADD COLUMN " +
                            col_name + " " + col_def_sql + ";";
    return exec_sql(db, sql.c_str());
}

bool ensure_schema(sqlite3* db, uint32_t app_id) {
    const bool ok = exec_sql(
        db,
        "CREATE TABLE IF NOT EXISTS meta ("
        "  key TEXT PRIMARY KEY,"
        "  value TEXT NOT NULL"
        ");"
        "CREATE TABLE IF NOT EXISTS settings ("
        "  key TEXT PRIMARY KEY,"
        "  value_json TEXT NOT NULL"
        ");"
        "CREATE TABLE IF NOT EXISTS brush_folders ("
        "  id TEXT PRIMARY KEY,"
        "  sort_order INTEGER NOT NULL,"
        "  name TEXT NOT NULL,"
        "  expanded INTEGER NOT NULL,"
        "  shortcut_key TEXT NOT NULL DEFAULT '',"
        "  last_brush_id TEXT NOT NULL DEFAULT ''"
        ");"
        "CREATE TABLE IF NOT EXISTS assets ("
        "  hash TEXT PRIMARY KEY,"
        "  kind TEXT NOT NULL,"
        "  width INTEGER NOT NULL,"
        "  height INTEGER NOT NULL,"
        "  pixel_format TEXT NOT NULL DEFAULT 'r8',"
        "  encoding TEXT NOT NULL,"
        "  data BLOB NOT NULL"
        ");"
        "CREATE TABLE IF NOT EXISTS brushes ("
        "  id TEXT PRIMARY KEY,"
        "  folder_id TEXT NOT NULL DEFAULT '',"
        "  sort_order INTEGER NOT NULL,"
        "  name TEXT NOT NULL,"
        "  is_builtin INTEGER NOT NULL,"
        "  engine_id TEXT NOT NULL DEFAULT 'prisma.classic',"
        "  engine_version INTEGER NOT NULL DEFAULT 1,"
        "  params_json TEXT NOT NULL,"
        "  tip_hash TEXT NOT NULL DEFAULT '',"
        "  dual_tip_hash TEXT NOT NULL DEFAULT '',"
        "  texture_hash TEXT NOT NULL DEFAULT ''"
        ");"
        "CREATE TABLE IF NOT EXISTS brush_extra_tips ("
        "  brush_id TEXT NOT NULL,"
        "  slot INTEGER NOT NULL,"
        "  asset_hash TEXT NOT NULL,"
        "  PRIMARY KEY (brush_id, slot)"
        ");");
    if (!ok) return false;

    // Upgrade databases created before v1 introduced pixel_format / engine_id / engine_version.
    if (!ensure_column(db, "assets", "pixel_format", "TEXT NOT NULL DEFAULT 'r8'")) return false;
    if (!ensure_column(db, "brushes", "engine_id",
                       "TEXT NOT NULL DEFAULT 'prisma.classic'")) return false;
    if (!ensure_column(db, "brushes", "engine_version",
                       "INTEGER NOT NULL DEFAULT 1")) return false;

    if (query_pragma_int(db, "PRAGMA application_id;", 0) == 0) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "PRAGMA application_id = %u;", app_id);
        exec_sql(db, buf);
    }
    char uv[64];
    std::snprintf(uv, sizeof(uv), "PRAGMA user_version = %d;", kSchemaVersion);
    exec_sql(db, uv);
    return true;
}

bool open_store(const std::filesystem::path& db_path, bool read_only, uint32_t app_id,
                DbGuard& out) {
    std::error_code ec;
    if (!read_only) {
        if (!db_path.parent_path().empty()) {
            std::filesystem::create_directories(db_path.parent_path(), ec);
        }
        const int rc = sqlite3_open_v2(
            db_path.string().c_str(), &out.db,
            SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
        if (rc != SQLITE_OK || !out.db) return false;
        sqlite3_busy_timeout(out.db, 5000);
        return ensure_schema(out.db, app_id);
    }
    if (!std::filesystem::exists(db_path, ec)) return false;
    const int rc = sqlite3_open_v2(
        db_path.string().c_str(), &out.db, SQLITE_OPEN_READONLY, nullptr);
    if (rc != SQLITE_OK || !out.db) return false;
    sqlite3_busy_timeout(out.db, 5000);
    return true;
}

bool set_meta(sqlite3* db, const char* key, const std::string& value) {
    StmtGuard st;
    if (sqlite3_prepare_v2(
            db, "INSERT OR REPLACE INTO meta(key, value) VALUES(?, ?);",
            -1, &st.stmt, nullptr) != SQLITE_OK) {
        return false;
    }
    sqlite3_bind_text(st.stmt, 1, key, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st.stmt, 2, value.c_str(), -1, SQLITE_TRANSIENT);
    return sqlite3_step(st.stmt) == SQLITE_DONE;
}

bool get_meta(sqlite3* db, const char* key, std::string& out) {
    if (!table_exists(db, "meta")) return false;
    StmtGuard st;
    if (sqlite3_prepare_v2(db, "SELECT value FROM meta WHERE key = ?;", -1, &st.stmt, nullptr) !=
        SQLITE_OK) {
        return false;
    }
    sqlite3_bind_text(st.stmt, 1, key, -1, SQLITE_TRANSIENT);
    if (sqlite3_step(st.stmt) != SQLITE_ROW) return false;
    const unsigned char* txt = sqlite3_column_text(st.stmt, 0);
    if (!txt) return false;
    out = reinterpret_cast<const char*>(txt);
    return true;
}

int parse_int_or(const std::string& s, int fallback) {
    try {
        return std::stoi(s);
    } catch (...) {
        return fallback;
    }
}

std::string compute_asset_hash(const char* kind, const char* pixel_format, int w, int h,
                               const std::vector<uint8_t>& raw) {
    Sha256 h256;
    const uint8_t sep = 0;
    h256.update(kind, std::strlen(kind));
    h256.update(&sep, 1);
    h256.update(pixel_format, std::strlen(pixel_format));
    h256.update(&sep, 1);
    h256.update_u32_le(static_cast<uint32_t>(w));
    h256.update_u32_le(static_cast<uint32_t>(h));
    if (!raw.empty()) h256.update(raw.data(), raw.size());
    return "sha256:" + h256.final_hex();
}

std::string store_mask_asset(sqlite3* db, const char* kind, int w, int h,
                             const std::vector<uint8_t>& raw) {
    if (w <= 0 || h <= 0 || raw.size() != static_cast<size_t>(w) * static_cast<size_t>(h)) {
        return {};
    }
    constexpr const char* kPixelFmt = "r8";
    const std::string hash = compute_asset_hash(kind, kPixelFmt, w, h, raw);
    const char* encoding = "raw";
    const std::vector<uint8_t>* payload = &raw;
    std::vector<uint8_t> compressed;
#ifdef PRISMA_HAVE_ZLIB
    uLongf bound = compressBound(static_cast<uLong>(raw.size()));
    compressed.resize(bound);
    if (compress2(compressed.data(), &bound, raw.data(),
                  static_cast<uLong>(raw.size()), 6) == Z_OK &&
        bound < raw.size()) {
        compressed.resize(bound);
        encoding = "zlib";
        payload = &compressed;
    }
#endif

    StmtGuard st;
    if (sqlite3_prepare_v2(
            db,
            "INSERT OR IGNORE INTO assets(hash, kind, width, height, pixel_format, encoding, data) "
            "VALUES(?, ?, ?, ?, ?, ?, ?);",
            -1, &st.stmt, nullptr) != SQLITE_OK) {
        return {};
    }
    sqlite3_bind_text(st.stmt, 1, hash.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st.stmt, 2, kind, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st.stmt, 3, w);
    sqlite3_bind_int(st.stmt, 4, h);
    sqlite3_bind_text(st.stmt, 5, kPixelFmt, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st.stmt, 6, encoding, -1, SQLITE_TRANSIENT);
    sqlite3_bind_blob(st.stmt, 7, payload->data(), static_cast<int>(payload->size()),
                      SQLITE_TRANSIENT);
    if (sqlite3_step(st.stmt) != SQLITE_DONE) return {};
    return hash;
}

bool load_mask_asset(sqlite3* db, bool has_assets_table, bool has_pixel_format_col,
                     const std::string& hash, int& out_w, int& out_h,
                     std::vector<uint8_t>& out_raw, std::string* out_err = nullptr) {
    if (hash.empty()) return false;
    if (!has_assets_table) {
        if (out_err) *out_err = "missing assets table for hash '" + hash + "'";
        return false;
    }
    const char* sql = has_pixel_format_col
                          ? "SELECT width, height, pixel_format, encoding, data FROM assets WHERE hash = ?;"
                          : "SELECT width, height, 'r8', encoding, data FROM assets WHERE hash = ?;";
    StmtGuard st;
    if (sqlite3_prepare_v2(db, sql, -1, &st.stmt, nullptr) != SQLITE_OK) {
        if (out_err) *out_err = "failed to query asset '" + hash + "'";
        return false;
    }
    sqlite3_bind_text(st.stmt, 1, hash.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(st.stmt) != SQLITE_ROW) {
        if (out_err) *out_err = "asset not found: '" + hash + "'";
        return false;
    }
    const int w = sqlite3_column_int(st.stmt, 0);
    const int h = sqlite3_column_int(st.stmt, 1);
    const unsigned char* pfmt_txt = sqlite3_column_text(st.stmt, 2);
    const unsigned char* enc_txt = sqlite3_column_text(st.stmt, 3);
    const void* blob = sqlite3_column_blob(st.stmt, 4);
    const int blob_sz = sqlite3_column_bytes(st.stmt, 4);
    if (w <= 0 || h <= 0 || !pfmt_txt || !enc_txt || !blob || blob_sz <= 0) {
        if (out_err) *out_err = "invalid asset metadata for '" + hash + "'";
        return false;
    }
    const std::string pfmt = reinterpret_cast<const char*>(pfmt_txt);
    const std::string enc = reinterpret_cast<const char*>(enc_txt);
    if (pfmt != "r8") {
        if (out_err) *out_err = "unsupported pixel_format '" + pfmt + "' for '" + hash + "'";
        return false;
    }
    const size_t expected = static_cast<size_t>(w) * static_cast<size_t>(h);
    out_raw.resize(expected);
    if (enc == "raw" || enc == "raw8") {
        if (static_cast<size_t>(blob_sz) != expected) {
            if (out_err) *out_err = "raw asset length mismatch for '" + hash + "'";
            return false;
        }
        std::memcpy(out_raw.data(), blob, expected);
    } else if (enc == "zlib" || enc == "zlib8") {
#ifdef PRISMA_HAVE_ZLIB
        uLongf out_len = static_cast<uLongf>(expected);
        if (uncompress(out_raw.data(), &out_len,
                       static_cast<const Bytef*>(blob), static_cast<uLong>(blob_sz)) != Z_OK ||
            out_len != static_cast<uLongf>(expected)) {
            if (out_err) *out_err = "zlib decode failed for '" + hash + "'";
            return false;
        }
#else
        if (out_err) *out_err = "zlib support unavailable for '" + hash + "'";
        return false;
#endif
    } else {
        if (out_err) *out_err = "unsupported encoding '" + enc + "' for '" + hash + "'";
        return false;
    }
    out_w = w;
    out_h = h;
    return true;
}

const std::unordered_set<std::string>& known_root_keys() {
    static const std::unordered_set<std::string> kKeys = {
        "schemaVersion", "engine", "common", "params", "fallback", "extensions"};
    return kKeys;
}

const std::unordered_set<std::string>& known_common_keys() {
    static const std::unordered_set<std::string> kKeys = {
        "id", "name", "folderId", "shortcutKey", "favorite", "isBuiltin", "isFillPreset",
        "fillTolerance", "size", "opacity", "isEraser", "eraseAllLayers", "stabilizer",
        "adjustBySpeed", "taper", "sharpAngles", "postCorrection", "postCorrectionStrength",
        "visibility"};
    return kKeys;
}

const std::unordered_set<std::string>& known_param_keys() {
    static const std::unordered_set<std::string> kKeys = {
        "atLeastOnePixel", "pressureSize", "pressureSizeMin", "pressureSizeCurve", "speedSize",
        "speedSizeMin", "tiltSize", "sizeJitter", "pressureOpacity", "pressureOpacityMin",
        "pressureOpacityCurve", "speedOpacity", "speedOpacityMin", "opacityJitter", "flow",
        "blendMode", "washMode", "colorMixing", "colorMixingMode", "amountOfPaint",
        "densityOfPaint", "colorStretch", "perceptualMixing", "lmsLinearity", "blur",
        "blurLinkSize", "pressureMixColorCurve", "pressureMixAlphaCurve", "pressureMixBlurCurve",
        "pressureTextureCurve", "pressureStrokeOpacityCurve", "pressureIntervalCurve",
        "pressureThicknessCurve", "colorJitterPerDab", "jitterHue", "jitterSat", "jitterLum",
        "jitterSub", "colorJitterPerStroke", "strokeJitterHue", "strokeJitterSat",
        "strokeJitterLum", "strokeJitterSub", "antialias", "tipId", "hardness", "thickness",
        "thicknessDirection", "angle", "angleFollowDirection", "angleTilt", "angleJitter",
        "rotationRandom", "blendPatternByDarken", "flipHorizontal", "flipVertical", "patternOrder",
        "ribbon", "sprayingEnabled", "particleSize", "particleSizeLinkBrush", "particleDensity",
        "sprayDeviation", "particleDirectionRandom", "scatter", "pressureScatter", "scatterJitter",
        "spacing", "adjustDensityByGap", "splineKind", "textureId", "textureScale", "textureAngle",
        "textureDepth", "textureInvert", "textureBrightness", "textureContrast",
        "textureEmphasizeDensity", "textureMode", "textureApplyPerPlot", "dualBrushEnabled",
        "dualBrushMode", "dualTipId", "dualBrushSize", "dualLinkMainSize", "dualHardness",
        "dualThickness", "dualAngle", "dualSpacing", "dualScatter", "watercolorEdge",
        "watercolorRange", "watercolorOpacity", "watercolorDarkness", "startEndTarget",
        "startEndType", "startEnabled", "startLength", "startRatio", "endEnabled", "endLength",
        "endRatio", "startEndBySpeed", "startEndSizeMin", "startEndFlowMin", "antiOverflow",
        "antiOverflowTolerance"};
    return kKeys;
}

void merge_unknown_keys(const nlohmann::json& src,
                        const std::unordered_set<std::string>& known,
                        nlohmann::json& dst) {
    if (!src.is_object()) return;
    for (auto it = src.begin(); it != src.end(); ++it) {
        if (known.count(it.key()) == 0) {
            if (!dst.is_object()) dst = nlohmann::json::object();
            dst[it.key()] = it.value();
        }
    }
}

void apply_extra_object(const nlohmann::json& extra, const char* section, nlohmann::json& target) {
    if (!extra.is_object() || !extra.contains(section) || !extra[section].is_object()) return;
    for (auto it = extra[section].begin(); it != extra[section].end(); ++it) {
        if (!target.contains(it.key())) target[it.key()] = it.value();
    }
}

nlohmann::json serialize_visibility_json(const SubToolVisibility& v) {
    return {
        {"size", v.size},
        {"opacity", v.opacity},
        {"antialias", v.antialias},
        {"hardness", v.hardness},
        {"flow", v.flow},
        {"spacing", v.spacing},
        {"stabilizer", v.stabilizer},
        {"adjustBySpeed", v.adjust_by_speed},
        {"taper", v.taper},
        {"pressureSize", v.pressure_size},
        {"minSize", v.min_size},
        {"pressureOpacity", v.pressure_opacity},
        {"blendTipsDarken", v.blend_tips_darken},
        {"angle", v.angle},
        {"scatter", v.scatter}
    };
}

void deserialize_visibility_json(const nlohmann::json& j, SubToolVisibility& v) {
    if (!j.is_object()) return;
    v.size = j.value("size", v.size);
    v.opacity = j.value("opacity", v.opacity);
    v.antialias = j.value("antialias", v.antialias);
    v.hardness = j.value("hardness", v.hardness);
    v.flow = j.value("flow", v.flow);
    v.spacing = j.value("spacing", v.spacing);
    v.stabilizer = j.value("stabilizer", v.stabilizer);
    v.adjust_by_speed = j.value("adjustBySpeed", v.adjust_by_speed);
    v.taper = j.value("taper", v.taper);
    v.pressure_size = j.value("pressureSize", v.pressure_size);
    v.min_size = j.value("minSize", v.min_size);
    v.pressure_opacity = j.value("pressureOpacity", v.pressure_opacity);
    v.blend_tips_darken = j.value("blendTipsDarken", v.blend_tips_darken);
    v.angle = j.value("angle", v.angle);
    v.scatter = j.value("scatter", v.scatter);
}

nlohmann::json serialize_classic_common(const BrushPreset& p) {
    return {
        {"id", p.id},
        {"name", p.name},
        {"folderId", p.folder_id},
        {"shortcutKey", p.shortcut_key},
        {"favorite", p.favorite},
        {"isBuiltin", p.is_builtin},
        {"isFillPreset", p.is_fill_preset},
        {"fillTolerance", p.fill_tolerance},
        {"size", p.size_px},
        {"opacity", p.opacity},
        {"isEraser", p.is_eraser},
        {"eraseAllLayers", p.erase_all_layers},
        {"stabilizer", p.stabilizer},
        {"adjustBySpeed", p.adjust_by_speed},
        {"taper", p.taper},
        {"sharpAngles", p.sharp_angles},
        {"postCorrection", p.post_correction},
        {"postCorrectionStrength", p.post_correction_strength},
        {"visibility", serialize_visibility_json(p.visibility)}
    };
}

nlohmann::json serialize_classic_params(const BrushPreset& p) {
    nlohmann::json pj = {
        {"atLeastOnePixel", p.at_least_one_pixel},
        {"pressureSize", p.pressure_size},
        {"pressureSizeMin", p.pressure_size_min},
        {"pressureSizeCurve", serialize_curve_json(p.pressure_size_curve)},
        {"speedSize", p.speed_size},
        {"speedSizeMin", p.speed_size_min},
        {"tiltSize", p.tilt_size},
        {"sizeJitter", p.size_jitter},
        {"pressureOpacity", p.pressure_opacity},
        {"pressureOpacityMin", p.pressure_opacity_min},
        {"pressureOpacityCurve", serialize_curve_json(p.pressure_opacity_curve)},
        {"speedOpacity", p.speed_opacity},
        {"speedOpacityMin", p.speed_opacity_min},
        {"opacityJitter", p.opacity_jitter},
        {"flow", p.flow},
        {"blendMode", static_cast<int>(p.blend_mode)},
        {"washMode", p.wash_mode},
        {"colorMixing", p.color_mixing},
        {"colorMixingMode", p.color_mixing_mode},
        {"amountOfPaint", p.amount_of_paint},
        {"densityOfPaint", p.density_of_paint},
        {"colorStretch", p.color_stretch},
        {"perceptualMixing", p.perceptual_mixing},
        {"lmsLinearity", p.lms_linearity},
        {"blur", p.blur},
        {"blurLinkSize", p.blur_link_size},
        {"colorJitterPerDab", p.color_jitter_per_dab},
        {"jitterHue", p.jitter_hue},
        {"jitterSat", p.jitter_sat},
        {"jitterLum", p.jitter_lum},
        {"jitterSub", p.jitter_sub},
        {"colorJitterPerStroke", p.color_jitter_per_stroke},
        {"strokeJitterHue", p.stroke_jitter_hue},
        {"strokeJitterSat", p.stroke_jitter_sat},
        {"strokeJitterLum", p.stroke_jitter_lum},
        {"strokeJitterSub", p.stroke_jitter_sub},
        {"antialias", p.antialias},
        {"tipId", p.tip_id},
        {"hardness", p.hardness},
        {"thickness", p.thickness},
        {"thicknessDirection", p.thickness_direction},
        {"angle", p.angle},
        {"angleFollowDirection", p.angle_follow_direction},
        {"angleTilt", p.angle_tilt},
        {"angleJitter", p.angle_jitter},
        {"rotationRandom", p.rotation_random},
        {"blendPatternByDarken", p.blend_pattern_by_darken},
        {"flipHorizontal", p.flip_horizontal},
        {"flipVertical", p.flip_vertical},
        {"patternOrder", p.pattern_order},
        {"ribbon", p.ribbon},
        {"sprayingEnabled", p.spraying_enabled},
        {"particleSize", p.particle_size},
        {"particleSizeLinkBrush", p.particle_size_link_brush},
        {"particleDensity", p.particle_density},
        {"sprayDeviation", p.spray_deviation},
        {"particleDirectionRandom", p.particle_direction_random},
        {"scatter", p.scatter},
        {"pressureScatter", p.pressure_scatter},
        {"scatterJitter", p.scatter_jitter},
        {"spacing", p.spacing},
        {"adjustDensityByGap", p.adjust_density_by_gap},
        {"splineKind", p.spline_kind},
        {"textureId", p.texture_id},
        {"textureScale", p.texture_scale},
        {"textureAngle", p.texture_angle},
        {"textureDepth", p.texture_depth},
        {"textureInvert", p.texture_invert},
        {"textureBrightness", p.texture_brightness},
        {"textureContrast", p.texture_contrast},
        {"textureEmphasizeDensity", p.texture_emphasize_density},
        {"textureMode", p.texture_mode},
        {"textureApplyPerPlot", p.texture_apply_per_plot},
        {"dualBrushEnabled", p.dual_brush_enabled},
        {"dualBrushMode", p.dual_brush_mode},
        {"dualTipId", p.dual_tip_id},
        {"dualBrushSize", p.dual_brush_size},
        {"dualLinkMainSize", p.dual_link_main_size},
        {"dualHardness", p.dual_hardness},
        {"dualThickness", p.dual_thickness},
        {"dualAngle", p.dual_angle},
        {"dualSpacing", p.dual_spacing},
        {"dualScatter", p.dual_scatter},
        {"watercolorEdge", p.watercolor_edge},
        {"watercolorRange", p.watercolor_range},
        {"watercolorOpacity", p.watercolor_opacity},
        {"watercolorDarkness", p.watercolor_darkness},
        {"startEndTarget", p.start_end_target},
        {"startEndType", p.start_end_type},
        {"startEnabled", p.start_enabled},
        {"startLength", p.start_length},
        {"startRatio", p.start_ratio},
        {"endEnabled", p.end_enabled},
        {"endLength", p.end_length},
        {"endRatio", p.end_ratio},
        {"startEndBySpeed", p.start_end_by_speed},
        {"startEndSizeMin", p.start_end_size_min},
        {"startEndFlowMin", p.start_end_flow_min},
        {"antiOverflow", p.anti_overflow},
        {"antiOverflowTolerance", p.anti_overflow_tolerance}
    };
    if (!p.pressure_mix_color_curve.identity())
        pj["pressureMixColorCurve"] = serialize_curve_json(p.pressure_mix_color_curve);
    if (!p.pressure_mix_alpha_curve.identity())
        pj["pressureMixAlphaCurve"] = serialize_curve_json(p.pressure_mix_alpha_curve);
    if (!p.pressure_mix_blur_curve.identity())
        pj["pressureMixBlurCurve"] = serialize_curve_json(p.pressure_mix_blur_curve);
    if (!p.pressure_texture_curve.identity())
        pj["pressureTextureCurve"] = serialize_curve_json(p.pressure_texture_curve);
    if (!p.pressure_stroke_opacity_curve.identity())
        pj["pressureStrokeOpacityCurve"] = serialize_curve_json(p.pressure_stroke_opacity_curve);
    if (!p.pressure_interval_curve.identity())
        pj["pressureIntervalCurve"] = serialize_curve_json(p.pressure_interval_curve);
    if (!p.pressure_thickness_curve.identity())
        pj["pressureThicknessCurve"] = serialize_curve_json(p.pressure_thickness_curve);
    return pj;
}

nlohmann::json preset_to_params_json(const BrushPreset& p) {
    const std::string eid = p.engine_id.empty() ? std::string(kClassicEngineId) : p.engine_id;
    const int ever = p.engine_version > 0 ? p.engine_version : kClassicEngineVersion;

    nlohmann::json extra;
    if (!p.preserved_extra_json.empty()) {
        extra = nlohmann::json::parse(p.preserved_extra_json, nullptr, false);
        if (!extra.is_object()) extra = nlohmann::json::object();
    }

    nlohmann::json common = serialize_classic_common(p);
    apply_extra_object(extra, "common", common);

    nlohmann::json params = nlohmann::json::object();
    if (eid == kClassicEngineId) {
        params = serialize_classic_params(p);
        apply_extra_object(extra, "params", params);
    } else if (extra.is_object() && extra.contains("foreign_params") &&
               extra["foreign_params"].is_object()) {
        params = extra["foreign_params"];
    }

    nlohmann::json fallback;
    if (extra.is_object() && extra.contains("fallback") && extra["fallback"].is_object()) {
        fallback = extra["fallback"];
    } else {
        fallback = {
            {"size", p.size_px},
            {"opacity", p.opacity},
            {"hardness", p.hardness},
            {"flow", p.flow},
            {"spacing", p.spacing},
            {"antialias", p.antialias},
            {"tipId", p.tip_id},
            {"isEraser", p.is_eraser}
        };
    }

    nlohmann::json env = {
        {"schemaVersion", kSchemaVersion},
        {"engine", {{"id", eid}, {"version", ever}}},
        {"common", std::move(common)},
        {"params", std::move(params)},
        {"fallback", std::move(fallback)}
    };
    if (extra.is_object() && extra.contains("extensions") && extra["extensions"].is_object() &&
        !extra["extensions"].empty()) {
        env["extensions"] = extra["extensions"];
    }
    apply_extra_object(extra, "root", env);
    return env;
}

void apply_common_json(const nlohmann::json& cj, const std::string& pid,
                       const std::string& row_name, BrushPreset& bp) {
    bp.id = pid;
    const std::string fallback_name = !bp.name.empty() ? bp.name : (!row_name.empty() ? row_name : pid);
    bp.name = cj.value("name", fallback_name);
    bp.folder_id = cj.value("folderId", bp.folder_id);
    bp.shortcut_key = cj.value("shortcutKey", bp.shortcut_key);
    bp.favorite = cj.value("favorite", bp.favorite);
    bp.is_builtin = cj.value("isBuiltin", find_factory_brush_preset(pid) != nullptr);
    bp.is_fill_preset = cj.value("isFillPreset", bp.is_fill_preset);
    bp.fill_tolerance = std::clamp(cj.value("fillTolerance", bp.fill_tolerance), 0, 255);
    bp.size_px = std::clamp(cj.value("size", bp.size_px), 1.0f, 400.0f);
    bp.opacity = std::clamp(cj.value("opacity", bp.opacity), 0.01f, 1.0f);
    bp.is_eraser = cj.value("isEraser", bp.is_eraser);
    bp.erase_all_layers = cj.value("eraseAllLayers", bp.erase_all_layers);
    bp.stabilizer = std::clamp(cj.value("stabilizer", bp.stabilizer), 0, 100);
    bp.adjust_by_speed = cj.value("adjustBySpeed", bp.adjust_by_speed);
    bp.taper = std::clamp(cj.value("taper", bp.taper), 0, 8);
    bp.sharp_angles = cj.value("sharpAngles", bp.sharp_angles);
    bp.post_correction = cj.value("postCorrection", bp.post_correction);
    bp.post_correction_strength =
        std::clamp(cj.value("postCorrectionStrength", bp.post_correction_strength), 0, 5);
    if (cj.contains("visibility")) deserialize_visibility_json(cj["visibility"], bp.visibility);
}

void apply_classic_params_json(const nlohmann::json& pj, BrushPreset& bp) {
    bp.at_least_one_pixel = pj.value("atLeastOnePixel", bp.at_least_one_pixel);
    bp.pressure_size = pj.value("pressureSize", bp.pressure_size);
    bp.pressure_size_min = std::clamp(pj.value("pressureSizeMin", bp.pressure_size_min), 0.0f, 1.0f);
    if (pj.contains("pressureSizeCurve"))
        deserialize_curve_json(pj["pressureSizeCurve"], bp.pressure_size_curve);
    bp.speed_size = pj.value("speedSize", bp.speed_size);
    bp.speed_size_min = std::clamp(pj.value("speedSizeMin", bp.speed_size_min), 0.0f, 1.0f);
    bp.tilt_size = pj.value("tiltSize", bp.tilt_size);
    bp.size_jitter = std::clamp(pj.value("sizeJitter", bp.size_jitter), 0.0f, 1.0f);

    bp.pressure_opacity = pj.value("pressureOpacity", bp.pressure_opacity);
    bp.pressure_opacity_min =
        std::clamp(pj.value("pressureOpacityMin", bp.pressure_opacity_min), 0.0f, 1.0f);
    if (pj.contains("pressureOpacityCurve"))
        deserialize_curve_json(pj["pressureOpacityCurve"], bp.pressure_opacity_curve);
    bp.speed_opacity = pj.value("speedOpacity", bp.speed_opacity);
    bp.speed_opacity_min = std::clamp(pj.value("speedOpacityMin", bp.speed_opacity_min), 0.0f, 1.0f);
    bp.opacity_jitter = std::clamp(pj.value("opacityJitter", bp.opacity_jitter), 0.0f, 1.0f);
    bp.flow = std::clamp(pj.value("flow", bp.flow), 0.01f, 1.0f);
    bp.blend_mode =
        static_cast<prisma::BlendMode>(pj.value("blendMode", static_cast<int>(bp.blend_mode)));
    bp.wash_mode = pj.value("washMode", bp.wash_mode);
    bp.color_mixing = pj.value("colorMixing", bp.color_mixing);
    bp.color_mixing_mode = std::clamp(pj.value("colorMixingMode", bp.color_mixing_mode), 0, 2);
    bp.amount_of_paint = std::clamp(pj.value("amountOfPaint", bp.amount_of_paint), 0.0f, 1.0f);
    bp.density_of_paint = std::clamp(pj.value("densityOfPaint", bp.density_of_paint), 0.0f, 1.0f);
    bp.color_stretch = std::clamp(pj.value("colorStretch", bp.color_stretch), 0.0f, 1.0f);
    bp.perceptual_mixing = pj.value("perceptualMixing", bp.perceptual_mixing);
    bp.lms_linearity = std::clamp(pj.value("lmsLinearity", bp.lms_linearity), 0, 4);
    bp.blur = std::max(0.0f, pj.value("blur", bp.blur));
    bp.blur_link_size = pj.value("blurLinkSize", bp.blur_link_size);
    if (pj.contains("pressureMixColorCurve"))
        deserialize_curve_json(pj["pressureMixColorCurve"], bp.pressure_mix_color_curve);
    if (pj.contains("pressureMixAlphaCurve"))
        deserialize_curve_json(pj["pressureMixAlphaCurve"], bp.pressure_mix_alpha_curve);
    if (pj.contains("pressureMixBlurCurve"))
        deserialize_curve_json(pj["pressureMixBlurCurve"], bp.pressure_mix_blur_curve);
    if (pj.contains("pressureTextureCurve"))
        deserialize_curve_json(pj["pressureTextureCurve"], bp.pressure_texture_curve);
    if (pj.contains("pressureStrokeOpacityCurve"))
        deserialize_curve_json(pj["pressureStrokeOpacityCurve"], bp.pressure_stroke_opacity_curve);
    if (pj.contains("pressureIntervalCurve"))
        deserialize_curve_json(pj["pressureIntervalCurve"], bp.pressure_interval_curve);
    if (pj.contains("pressureThicknessCurve"))
        deserialize_curve_json(pj["pressureThicknessCurve"], bp.pressure_thickness_curve);

    bp.color_jitter_per_dab = pj.value("colorJitterPerDab", bp.color_jitter_per_dab);
    bp.jitter_hue = std::clamp(pj.value("jitterHue", bp.jitter_hue), 0.0f, 1.0f);
    bp.jitter_sat = std::clamp(pj.value("jitterSat", bp.jitter_sat), 0.0f, 1.0f);
    bp.jitter_lum = std::clamp(pj.value("jitterLum", bp.jitter_lum), 0.0f, 1.0f);
    bp.jitter_sub = std::clamp(pj.value("jitterSub", bp.jitter_sub), 0.0f, 1.0f);
    bp.color_jitter_per_stroke = pj.value("colorJitterPerStroke", bp.color_jitter_per_stroke);
    bp.stroke_jitter_hue = std::clamp(pj.value("strokeJitterHue", bp.stroke_jitter_hue), 0.0f, 1.0f);
    bp.stroke_jitter_sat = std::clamp(pj.value("strokeJitterSat", bp.stroke_jitter_sat), 0.0f, 1.0f);
    bp.stroke_jitter_lum = std::clamp(pj.value("strokeJitterLum", bp.stroke_jitter_lum), 0.0f, 1.0f);
    bp.stroke_jitter_sub = std::clamp(pj.value("strokeJitterSub", bp.stroke_jitter_sub), 0.0f, 1.0f);

    bp.antialias = std::clamp(pj.value("antialias", bp.antialias), 0, 3);
    bp.tip_id = pj.value("tipId", bp.tip_id);
    bp.hardness = std::clamp(pj.value("hardness", bp.hardness), 0.0f, 1.0f);
    bp.thickness = std::clamp(pj.value("thickness", bp.thickness), 0.05f, 1.0f);
    bp.thickness_direction = std::clamp(pj.value("thicknessDirection", bp.thickness_direction), 0, 1);
    bp.angle = pj.value("angle", bp.angle);
    bp.angle_follow_direction = pj.value("angleFollowDirection", bp.angle_follow_direction);
    bp.angle_tilt = pj.value("angleTilt", bp.angle_tilt);
    bp.angle_jitter = std::clamp(pj.value("angleJitter", bp.angle_jitter), 0.0f, 1.0f);
    bp.rotation_random = std::clamp(pj.value("rotationRandom", bp.rotation_random), 0.0f, 1.0f);
    bp.blend_pattern_by_darken = pj.value("blendPatternByDarken", bp.blend_pattern_by_darken);
    bp.flip_horizontal = std::clamp(pj.value("flipHorizontal", bp.flip_horizontal), 0, 3);
    bp.flip_vertical = std::clamp(pj.value("flipVertical", bp.flip_vertical), 0, 3);
    bp.pattern_order = std::clamp(pj.value("patternOrder", bp.pattern_order), 0, 4);
    bp.ribbon = pj.value("ribbon", bp.ribbon);

    bp.spraying_enabled = pj.value("sprayingEnabled", bp.spraying_enabled);
    bp.particle_size = std::clamp(pj.value("particleSize", bp.particle_size), 1.0f, 120.0f);
    bp.particle_size_link_brush = pj.value("particleSizeLinkBrush", bp.particle_size_link_brush);
    bp.particle_density = std::clamp(pj.value("particleDensity", bp.particle_density), 1, 12);
    bp.spray_deviation = std::clamp(pj.value("sprayDeviation", bp.spray_deviation), 0.0f, 1.0f);
    bp.particle_direction_random =
        pj.value("particleDirectionRandom", bp.particle_direction_random);
    bp.scatter = std::clamp(pj.value("scatter", bp.scatter), 0.0f, 2.0f);
    bp.pressure_scatter = pj.value("pressureScatter", bp.pressure_scatter);
    bp.scatter_jitter = std::clamp(pj.value("scatterJitter", bp.scatter_jitter), 0.0f, 1.0f);

    bp.spacing = std::clamp(pj.value("spacing", bp.spacing), 0.02f, 2.0f);
    bp.adjust_density_by_gap = pj.value("adjustDensityByGap", bp.adjust_density_by_gap);
    bp.spline_kind = std::clamp(pj.value("splineKind", bp.spline_kind), 0, 1);

    bp.texture_id = pj.value("textureId", bp.texture_id);
    bp.texture_scale = std::clamp(pj.value("textureScale", bp.texture_scale), 0.1f, 8.0f);
    bp.texture_angle = pj.value("textureAngle", bp.texture_angle);
    bp.texture_depth = std::clamp(pj.value("textureDepth", bp.texture_depth), 0.0f, 1.0f);
    bp.texture_invert = pj.value("textureInvert", bp.texture_invert);
    bp.texture_brightness =
        std::clamp(pj.value("textureBrightness", bp.texture_brightness), -1.0f, 1.0f);
    bp.texture_contrast = std::clamp(pj.value("textureContrast", bp.texture_contrast), -1.0f, 1.0f);
    bp.texture_emphasize_density =
        pj.value("textureEmphasizeDensity", bp.texture_emphasize_density);
    bp.texture_mode = std::clamp(pj.value("textureMode", bp.texture_mode), 0, 9);
    bp.texture_apply_per_plot = pj.value("textureApplyPerPlot", bp.texture_apply_per_plot);

    bp.dual_brush_enabled = pj.value("dualBrushEnabled", bp.dual_brush_enabled);
    bp.dual_brush_mode = std::clamp(pj.value("dualBrushMode", bp.dual_brush_mode), 0, 4);
    bp.dual_tip_id = pj.value("dualTipId", bp.dual_tip_id);
    bp.dual_brush_size = std::clamp(pj.value("dualBrushSize", bp.dual_brush_size), 2.0f, 400.0f);
    bp.dual_link_main_size = pj.value("dualLinkMainSize", bp.dual_link_main_size);
    bp.dual_hardness = std::clamp(pj.value("dualHardness", bp.dual_hardness), 0.0f, 1.0f);
    bp.dual_thickness = std::clamp(pj.value("dualThickness", bp.dual_thickness), 0.05f, 1.0f);
    bp.dual_angle = pj.value("dualAngle", bp.dual_angle);
    bp.dual_spacing = std::clamp(pj.value("dualSpacing", bp.dual_spacing), 0.02f, 2.0f);
    bp.dual_scatter = std::clamp(pj.value("dualScatter", bp.dual_scatter), 0.0f, 2.0f);

    bp.watercolor_edge = pj.value("watercolorEdge", bp.watercolor_edge);
    bp.watercolor_range = std::clamp(pj.value("watercolorRange", bp.watercolor_range), 1.0f, 16.0f);
    bp.watercolor_opacity =
        std::clamp(pj.value("watercolorOpacity", bp.watercolor_opacity), 0.0f, 1.0f);
    bp.watercolor_darkness =
        std::clamp(pj.value("watercolorDarkness", bp.watercolor_darkness), 0.0f, 1.0f);

    bp.start_end_target = std::clamp(pj.value("startEndTarget", bp.start_end_target), 0, 3);
    bp.start_end_type = std::clamp(pj.value("startEndType", bp.start_end_type), 0, 2);
    bp.start_enabled = pj.value("startEnabled", bp.start_enabled);
    bp.start_length = std::clamp(pj.value("startLength", bp.start_length), 0.0f, 400.0f);
    bp.start_ratio = std::clamp(pj.value("startRatio", bp.start_ratio), 0.0f, 1.0f);
    bp.end_enabled = pj.value("endEnabled", bp.end_enabled);
    bp.end_length = std::clamp(pj.value("endLength", bp.end_length), 0.0f, 400.0f);
    bp.end_ratio = std::clamp(pj.value("endRatio", bp.end_ratio), 0.0f, 1.0f);
    bp.start_end_by_speed = pj.value("startEndBySpeed", bp.start_end_by_speed);
    bp.start_end_size_min =
        std::clamp(pj.value("startEndSizeMin", bp.start_end_size_min), 0.0f, 1.0f);
    bp.start_end_flow_min =
        std::clamp(pj.value("startEndFlowMin", bp.start_end_flow_min), 0.0f, 1.0f);

    bp.anti_overflow = pj.value("antiOverflow", bp.anti_overflow);
    bp.anti_overflow_tolerance =
        std::clamp(pj.value("antiOverflowTolerance", bp.anti_overflow_tolerance), 1, 255);
}

void params_json_to_preset(const nlohmann::json& pj, const std::string& pid,
                           const std::string& row_name, const std::string& col_engine_id,
                           int col_engine_version, BrushPreset& bp,
                           std::vector<std::string>* warnings) {
    if (const auto* fac = find_factory_brush_preset(pid)) bp = *fac;
    const bool is_structured = pj.contains("common") || pj.contains("params");

    std::string eid = col_engine_id.empty() ? std::string(kClassicEngineId) : col_engine_id;
    int ever = col_engine_version > 0 ? col_engine_version : kClassicEngineVersion;
    if (pj.contains("engine") && pj["engine"].is_object()) {
        const auto& ej = pj["engine"];
        if (ej.contains("id") && ej["id"].is_string() && !ej["id"].get<std::string>().empty()) {
            eid = ej["id"].get<std::string>();
        }
        if (ej.contains("version") && ej["version"].is_number_integer()) {
            ever = std::max(1, ej["version"].get<int>());
        }
    }
    bp.engine_id = eid;
    bp.engine_version = ever;

    nlohmann::json extra = nlohmann::json::object();
    if (is_structured) {
        nlohmann::json root_unknown;
        merge_unknown_keys(pj, known_root_keys(), root_unknown);
        if (root_unknown.is_object() && !root_unknown.empty()) extra["root"] = std::move(root_unknown);
        if (pj.contains("extensions") && pj["extensions"].is_object() && !pj["extensions"].empty()) {
            extra["extensions"] = pj["extensions"];
        }

        if (pj.contains("common") && pj["common"].is_object()) {
            apply_common_json(pj["common"], pid, row_name, bp);
            nlohmann::json common_unknown;
            merge_unknown_keys(pj["common"], known_common_keys(), common_unknown);
            if (common_unknown.is_object() && !common_unknown.empty()) {
                extra["common"] = std::move(common_unknown);
            }
        } else {
            apply_common_json(nlohmann::json::object(), pid, row_name, bp);
        }

        if (eid == kClassicEngineId) {
            if (pj.contains("params") && pj["params"].is_object()) {
                apply_classic_params_json(pj["params"], bp);
                nlohmann::json params_unknown;
                merge_unknown_keys(pj["params"], known_param_keys(), params_unknown);
                if (params_unknown.is_object() && !params_unknown.empty()) {
                    extra["params"] = std::move(params_unknown);
                }
            }
        } else {
            if (warnings) {
                warnings->push_back("Brush '" + bp.name + "' uses unsupported engine '" + eid +
                                    "' (v" + std::to_string(ever) + "); using fallback parameters.");
            }
            if (pj.contains("params") && pj["params"].is_object()) {
                extra["foreign_params"] = pj["params"];
            }
            if (pj.contains("fallback") && pj["fallback"].is_object()) {
                const auto& fb = pj["fallback"];
                extra["fallback"] = fb;
                bp.size_px = std::clamp(fb.value("size", bp.size_px), 1.0f, 400.0f);
                bp.opacity = std::clamp(fb.value("opacity", bp.opacity), 0.01f, 1.0f);
                bp.hardness = std::clamp(fb.value("hardness", bp.hardness), 0.0f, 1.0f);
                bp.flow = std::clamp(fb.value("flow", bp.flow), 0.01f, 1.0f);
                bp.spacing = std::clamp(fb.value("spacing", bp.spacing), 0.02f, 2.0f);
                bp.antialias = std::clamp(fb.value("antialias", bp.antialias), 0, 3);
                bp.tip_id = fb.value("tipId", bp.tip_id);
                bp.is_eraser = fb.value("isEraser", bp.is_eraser);
            }
        }
    } else {
        // Flat layout compatibility: accept common + classic params directly at root level.
        apply_common_json(pj, pid, row_name, bp);
        if (eid == kClassicEngineId) {
            apply_classic_params_json(pj, bp);
        } else if (warnings) {
            warnings->push_back("Brush '" + bp.name + "' uses unsupported engine '" + eid +
                                "' (v" + std::to_string(ever) + "); using fallback parameters.");
        }
        std::unordered_set<std::string> known_flat = known_common_keys();
        known_flat.insert(known_param_keys().begin(), known_param_keys().end());
        nlohmann::json flat_unknown;
        merge_unknown_keys(pj, known_flat, flat_unknown);
        if (flat_unknown.is_object() && !flat_unknown.empty()) {
            extra["params"] = std::move(flat_unknown);
        }
    }

    bp.preserved_extra_json = extra.empty() ? std::string() : extra.dump();
}

bool should_store_mask(const prisma::TipMask& m, const std::string& id, bool is_ptl) {
    if (!m.valid()) return false;
    if (id.rfind("custom:", 0) == 0) return true;
    return is_ptl && find_builtin_brush_tip(id) == nullptr;
}

bool should_store_texture(const prisma::TextureMask& m, const std::string& id, bool is_ptl) {
    if (!m.valid()) return false;
    if (id.rfind("custom:", 0) == 0) return true;
    return is_ptl && id != "none" && find_builtin_brush_texture(id) == nullptr;
}

bool write_folders_and_presets(sqlite3* db, const std::vector<BrushFolder>& folders,
                               const std::vector<BrushPreset>& presets, bool is_ptl) {
    StmtGuard st_folder;
    if (sqlite3_prepare_v2(
            db,
            "INSERT INTO brush_folders(id, sort_order, name, expanded, shortcut_key, last_brush_id) "
            "VALUES(?, ?, ?, ?, ?, ?);",
            -1, &st_folder.stmt, nullptr) != SQLITE_OK) {
        return false;
    }
    for (size_t i = 0; i < folders.size(); ++i) {
        const auto& f = folders[i];
        sqlite3_reset(st_folder.stmt);
        sqlite3_clear_bindings(st_folder.stmt);
        sqlite3_bind_text(st_folder.stmt, 1, f.id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(st_folder.stmt, 2, static_cast<int>(i));
        sqlite3_bind_text(st_folder.stmt, 3, f.name.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(st_folder.stmt, 4, f.expanded ? 1 : 0);
        sqlite3_bind_text(st_folder.stmt, 5, f.shortcut_key.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st_folder.stmt, 6, f.last_brush_id.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(st_folder.stmt) != SQLITE_DONE) return false;
    }

    StmtGuard st_brush;
    StmtGuard st_extra;
    if (sqlite3_prepare_v2(
            db,
            "INSERT INTO brushes(id, folder_id, sort_order, name, is_builtin, engine_id, "
            "engine_version, params_json, tip_hash, dual_tip_hash, texture_hash) "
            "VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);",
            -1, &st_brush.stmt, nullptr) != SQLITE_OK ||
        sqlite3_prepare_v2(
            db,
            "INSERT INTO brush_extra_tips(brush_id, slot, asset_hash) VALUES(?, ?, ?);",
            -1, &st_extra.stmt, nullptr) != SQLITE_OK) {
        return false;
    }

    for (size_t i = 0; i < presets.size(); ++i) {
        const auto& p = presets[i];
        if (!is_ptl && p.is_transient) continue;
        const std::string eid = p.engine_id.empty() ? std::string(kClassicEngineId) : p.engine_id;
        const int ever = p.engine_version > 0 ? p.engine_version : kClassicEngineVersion;

        std::string tip_hash, dual_tip_hash, tex_hash;
        if (should_store_mask(p.tip, p.tip_id, is_ptl)) {
            tip_hash = store_mask_asset(db, "tip", p.tip.width, p.tip.height, p.tip.alpha);
        }
        if (should_store_mask(p.dual_tip, p.dual_tip_id, is_ptl)) {
            dual_tip_hash =
                store_mask_asset(db, "dual_tip", p.dual_tip.width, p.dual_tip.height, p.dual_tip.alpha);
        }
        if (should_store_texture(p.texture, p.texture_id, is_ptl)) {
            tex_hash =
                store_mask_asset(db, "texture", p.texture.width, p.texture.height, p.texture.level);
        }

        const std::string params_str = preset_to_params_json(p).dump();
        sqlite3_reset(st_brush.stmt);
        sqlite3_clear_bindings(st_brush.stmt);
        sqlite3_bind_text(st_brush.stmt, 1, p.id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st_brush.stmt, 2, p.folder_id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(st_brush.stmt, 3, static_cast<int>(i));
        sqlite3_bind_text(st_brush.stmt, 4, p.name.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(st_brush.stmt, 5, p.is_builtin ? 1 : 0);
        sqlite3_bind_text(st_brush.stmt, 6, eid.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(st_brush.stmt, 7, ever);
        sqlite3_bind_text(st_brush.stmt, 8, params_str.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st_brush.stmt, 9, tip_hash.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st_brush.stmt, 10, dual_tip_hash.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st_brush.stmt, 11, tex_hash.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(st_brush.stmt) != SQLITE_DONE) return false;

        for (size_t slot = 0; slot < p.extra_tips.size(); ++slot) {
            const auto& et = p.extra_tips[slot];
            if (!et.valid()) continue;
            const std::string eh = store_mask_asset(db, "tip", et.width, et.height, et.alpha);
            if (eh.empty()) continue;
            sqlite3_reset(st_extra.stmt);
            sqlite3_clear_bindings(st_extra.stmt);
            sqlite3_bind_text(st_extra.stmt, 1, p.id.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(st_extra.stmt, 2, static_cast<int>(slot));
            sqlite3_bind_text(st_extra.stmt, 3, eh.c_str(), -1, SQLITE_TRANSIENT);
            if (sqlite3_step(st_extra.stmt) != SQLITE_DONE) return false;
        }
    }

    return exec_sql(
        db,
        "DELETE FROM assets WHERE hash NOT IN ("
        "  SELECT tip_hash FROM brushes WHERE tip_hash != ''"
        "  UNION SELECT dual_tip_hash FROM brushes WHERE dual_tip_hash != ''"
        "  UNION SELECT texture_hash FROM brushes WHERE texture_hash != ''"
        "  UNION SELECT asset_hash FROM brush_extra_tips"
        ");");
}

bool read_folders_and_presets(sqlite3* db, std::vector<BrushFolder>& out_folders,
                              std::vector<BrushPreset>& out_presets,
                              std::vector<std::string>* warnings) {
    if (!table_exists(db, "brushes")) return false;

    const bool has_assets = table_exists(db, "assets");
    const bool has_pfmt = has_assets && table_columns(db, "assets").count("pixel_format") > 0;
    const bool has_extra_tips = table_exists(db, "brush_extra_tips");

    if (table_exists(db, "brush_folders")) {
        StmtGuard st;
        if (sqlite3_prepare_v2(
                db,
                "SELECT id, name, expanded, shortcut_key, last_brush_id "
                "FROM brush_folders ORDER BY sort_order ASC;",
                -1, &st.stmt, nullptr) == SQLITE_OK) {
            while (sqlite3_step(st.stmt) == SQLITE_ROW) {
                const unsigned char* id = sqlite3_column_text(st.stmt, 0);
                const unsigned char* nm = sqlite3_column_text(st.stmt, 1);
                if (!id || !nm) continue;
                BrushFolder bf{};
                bf.id = reinterpret_cast<const char*>(id);
                bf.name = reinterpret_cast<const char*>(nm);
                bf.expanded = sqlite3_column_int(st.stmt, 2) != 0;
                if (const unsigned char* sk = sqlite3_column_text(st.stmt, 3))
                    bf.shortcut_key = reinterpret_cast<const char*>(sk);
                if (const unsigned char* lb = sqlite3_column_text(st.stmt, 4))
                    bf.last_brush_id = reinterpret_cast<const char*>(lb);
                if (!bf.id.empty() && !bf.name.empty()) out_folders.push_back(std::move(bf));
            }
        }
    }

    const auto bcols = table_columns(db, "brushes");
    const bool has_name_col = bcols.count("name") > 0;
    const bool has_eid_col = bcols.count("engine_id") > 0;
    const bool has_ever_col = bcols.count("engine_version") > 0;
    const bool has_tip_col = bcols.count("tip_hash") > 0;
    const bool has_dual_col = bcols.count("dual_tip_hash") > 0;
    const bool has_tex_col = bcols.count("texture_hash") > 0;
    const bool has_sort_col = bcols.count("sort_order") > 0;
    const bool has_folder_col = bcols.count("folder_id") > 0;

    std::string sql = "SELECT id, ";
    sql += has_name_col ? "name, " : "'', ";
    sql += has_folder_col ? "folder_id, " : "'', ";
    sql += has_eid_col ? "engine_id, " : "'prisma.classic', ";
    sql += has_ever_col ? "engine_version, " : "1, ";
    sql += "params_json, ";
    sql += has_tip_col ? "tip_hash, " : "'', ";
    sql += has_dual_col ? "dual_tip_hash, " : "'', ";
    sql += has_tex_col ? "texture_hash " : "'' ";
    sql += "FROM brushes";
    if (has_sort_col) sql += " ORDER BY sort_order ASC";
    sql += ";";

    StmtGuard st;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st.stmt, nullptr) != SQLITE_OK) return false;

    while (sqlite3_step(st.stmt) == SQLITE_ROW) {
        const unsigned char* id = sqlite3_column_text(st.stmt, 0);
        const unsigned char* params_txt = sqlite3_column_text(st.stmt, 5);
        if (!id || !params_txt) continue;

        const std::string pid = reinterpret_cast<const char*>(id);
        const std::string row_name = sqlite3_column_text(st.stmt, 1)
                                         ? reinterpret_cast<const char*>(sqlite3_column_text(st.stmt, 1))
                                         : std::string();
        const std::string row_folder = sqlite3_column_text(st.stmt, 2)
                                           ? reinterpret_cast<const char*>(sqlite3_column_text(st.stmt, 2))
                                           : std::string();
        const std::string col_eid = sqlite3_column_text(st.stmt, 3)
                                        ? reinterpret_cast<const char*>(sqlite3_column_text(st.stmt, 3))
                                        : std::string(kClassicEngineId);
        const int col_ever = std::max(1, sqlite3_column_int(st.stmt, 4));

        nlohmann::json pj = nlohmann::json::parse(
            reinterpret_cast<const char*>(params_txt), nullptr, false);
        if (!pj.is_object()) {
            if (warnings) warnings->push_back("Invalid JSON in brush '" + pid + "'; using defaults.");
            pj = nlohmann::json::object();
        }

        BrushPreset bp{};
        bp.folder_id = row_folder;
        params_json_to_preset(pj, pid, row_name, col_eid, col_ever, bp, warnings);
        if (bp.folder_id.empty()) bp.folder_id = row_folder;
        resolve_preset_materials(bp);

        if (const unsigned char* th = sqlite3_column_text(st.stmt, 6)) {
            const std::string hash = reinterpret_cast<const char*>(th);
            std::string err;
            if (!hash.empty()) {
                if (load_mask_asset(db, has_assets, has_pfmt, hash, bp.tip.width, bp.tip.height,
                                    bp.tip.alpha, &err)) {
                    bp.tip.invalidateMips();
                    if (bp.tip_id.rfind("custom:", 0) != 0) bp.tip_id = "custom:" + pid;
                } else if (warnings && !err.empty()) {
                    warnings->push_back("Brush '" + bp.name + "' tip fallback: " + err);
                }
            }
        }
        if (const unsigned char* dh = sqlite3_column_text(st.stmt, 7)) {
            const std::string hash = reinterpret_cast<const char*>(dh);
            std::string err;
            if (!hash.empty()) {
                if (load_mask_asset(db, has_assets, has_pfmt, hash, bp.dual_tip.width,
                                    bp.dual_tip.height, bp.dual_tip.alpha, &err)) {
                    bp.dual_tip.invalidateMips();
                    if (bp.dual_tip_id.rfind("custom:", 0) != 0) {
                        bp.dual_tip_id = "custom:" + pid + "_dual";
                    }
                } else if (warnings && !err.empty()) {
                    warnings->push_back("Brush '" + bp.name + "' dual tip fallback: " + err);
                }
            }
        }
        if (const unsigned char* xh = sqlite3_column_text(st.stmt, 8)) {
            const std::string hash = reinterpret_cast<const char*>(xh);
            std::string err;
            if (!hash.empty()) {
                if (load_mask_asset(db, has_assets, has_pfmt, hash, bp.texture.width,
                                    bp.texture.height, bp.texture.level, &err)) {
                    if (bp.texture_id.rfind("custom:", 0) != 0) {
                        bp.texture_id = "custom:" + pid + "_tex";
                    }
                } else if (warnings && !err.empty()) {
                    warnings->push_back("Brush '" + bp.name + "' texture fallback: " + err);
                }
            }
        }

        if (has_extra_tips) {
            StmtGuard st_extra;
            if (sqlite3_prepare_v2(
                    db,
                    "SELECT asset_hash FROM brush_extra_tips WHERE brush_id = ? ORDER BY slot ASC;",
                    -1, &st_extra.stmt, nullptr) == SQLITE_OK) {
                sqlite3_bind_text(st_extra.stmt, 1, pid.c_str(), -1, SQLITE_TRANSIENT);
                while (sqlite3_step(st_extra.stmt) == SQLITE_ROW) {
                    const unsigned char* eh = sqlite3_column_text(st_extra.stmt, 0);
                    if (!eh) continue;
                    prisma::TipMask et;
                    std::string err;
                    if (load_mask_asset(db, has_assets, has_pfmt,
                                        reinterpret_cast<const char*>(eh),
                                        et.width, et.height, et.alpha, &err) && et.valid()) {
                        et.invalidateMips();
                        bp.extra_tips.push_back(std::move(et));
                    } else if (warnings && !err.empty()) {
                        warnings->push_back("Brush '" + bp.name + "' extra tip skipped: " + err);
                    }
                }
            }
        }

        out_presets.push_back(std::move(bp));
    }

    return !out_presets.empty();
}

} // namespace

std::filesystem::path studio_store_path() {
    return studio_config_dir() / "prisma.db";
}

bool load_settings_json_db(nlohmann::json& out, const std::filesystem::path& db_path) {
    out = nlohmann::json::object();
    DbGuard g;
    if (!open_store(db_path, true, kAppIdStudio, g)) return false;
    if (!table_exists(g.db, "settings")) return false;
    StmtGuard st;
    if (sqlite3_prepare_v2(g.db, "SELECT key, value_json FROM settings;", -1, &st.stmt, nullptr) !=
        SQLITE_OK) {
        return false;
    }
    int count = 0;
    while (sqlite3_step(st.stmt) == SQLITE_ROW) {
        const unsigned char* k = sqlite3_column_text(st.stmt, 0);
        const unsigned char* v = sqlite3_column_text(st.stmt, 1);
        if (!k || !v) continue;
        nlohmann::json parsed =
            nlohmann::json::parse(reinterpret_cast<const char*>(v), nullptr, false);
        if (!parsed.is_discarded()) {
            out[reinterpret_cast<const char*>(k)] = std::move(parsed);
            ++count;
        }
    }
    return count > 0;
}

bool save_settings_json_db(const nlohmann::json& obj, const std::filesystem::path& db_path) {
    if (!obj.is_object()) return false;
    DbGuard g;
    if (!open_store(db_path, false, kAppIdStudio, g)) return false;
    if (!exec_sql(g.db, "BEGIN IMMEDIATE;")) return false;
    bool ok = set_meta(g.db, "format", "prisma-studio-store") &&
              set_meta(g.db, "schema_version", std::to_string(kSchemaVersion)) &&
              set_meta(g.db, "min_reader_version", "1");
    StmtGuard st;
    if (ok) {
        ok = sqlite3_prepare_v2(
                 g.db, "INSERT OR REPLACE INTO settings(key, value_json) VALUES(?, ?);",
                 -1, &st.stmt, nullptr) == SQLITE_OK;
    }
    if (ok) {
        for (auto it = obj.begin(); it != obj.end(); ++it) {
            const std::string val = it.value().dump();
            sqlite3_reset(st.stmt);
            sqlite3_clear_bindings(st.stmt);
            sqlite3_bind_text(st.stmt, 1, it.key().c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st.stmt, 2, val.c_str(), -1, SQLITE_TRANSIENT);
            if (sqlite3_step(st.stmt) != SQLITE_DONE) {
                ok = false;
                break;
            }
        }
    }
    if (ok) return exec_sql(g.db, "COMMIT;");
    exec_sql(g.db, "ROLLBACK;");
    return false;
}

bool save_brush_library_db(const BrushLibrary& lib, const std::filesystem::path& db_path) {
    try {
        DbGuard g;
        if (!open_store(db_path, false, kAppIdStudio, g)) return false;
        if (!exec_sql(g.db, "BEGIN IMMEDIATE;")) return false;

        bool ok = set_meta(g.db, "format", "prisma-studio-store") &&
                  set_meta(g.db, "schema_version", std::to_string(kSchemaVersion)) &&
                  set_meta(g.db, "min_reader_version", "1") &&
                  set_meta(g.db, "created_by", std::string("Prisma ") + PRISMA_APP_VERSION) &&
                  set_meta(g.db, "active_preset_id", lib.active_preset_id) &&
                  set_meta(g.db, "next_custom_seq", std::to_string(lib.next_custom_seq)) &&
                  exec_sql(g.db, "DELETE FROM brush_folders;") &&
                  exec_sql(g.db, "DELETE FROM brush_extra_tips;") &&
                  exec_sql(g.db, "DELETE FROM brushes;") &&
                  write_folders_and_presets(g.db, lib.folders, lib.presets, false);

        if (ok) return exec_sql(g.db, "COMMIT;");
        exec_sql(g.db, "ROLLBACK;");
        return false;
    } catch (...) {
        return false;
    }
}

bool load_brush_library_db(BrushLibrary& out, const std::filesystem::path& db_path) {
    build_default_brush_library(out);
    try {
        DbGuard g;
        if (!open_store(db_path, true, kAppIdStudio, g)) return false;

        std::string active_id;
        if (get_meta(g.db, "active_preset_id", active_id) && !active_id.empty()) {
            out.active_preset_id = active_id;
        }
        std::string seq_str;
        if (get_meta(g.db, "next_custom_seq", seq_str)) {
            try {
                out.next_custom_seq = std::max(1u, static_cast<unsigned>(std::stoul(seq_str)));
            } catch (...) {}
        }

        std::vector<BrushFolder> loaded_folders;
        std::vector<BrushPreset> loaded_presets;
        if (!read_folders_and_presets(g.db, loaded_folders, loaded_presets, nullptr)) {
            return false;
        }
        if (!loaded_folders.empty()) out.folders = std::move(loaded_folders);

        loaded_presets.erase(
            std::remove_if(loaded_presets.begin(), loaded_presets.end(),
                           [](const BrushPreset& bp) {
                               return bp.is_fill_preset || bp.id.rfind("fill.", 0) == 0;
                           }),
            loaded_presets.end());
        if (loaded_presets.empty()) return false;

        out.presets = std::move(loaded_presets);
        for (const auto& fac : factory_brush_presets()) {
            if (out.find_preset_index(fac.id) < 0) {
                out.presets.push_back(fac);
            }
        }
        for (auto& bp : out.presets) {
            if (bp.folder_id == "imported") bp.folder_id.clear();
        }
        if (out.find_preset_index(out.active_preset_id) < 0 && !out.presets.empty()) {
            out.active_preset_id = out.presets.front().id;
        }
        return true;
    } catch (...) {
        return false;
    }
}

bool export_brush_ptl(const BrushPreset& preset,
                      const std::filesystem::path& ptl_path,
                      const PtlMetadata& meta) {
    PtlMetadata m = meta;
    if (m.format.empty()) m.format = "prisma-brush";
    return export_brushes_ptl({}, {preset}, ptl_path, m);
}

bool export_brushes_ptl(const std::vector<BrushFolder>& folders,
                        const std::vector<BrushPreset>& presets,
                        const std::filesystem::path& ptl_path,
                        const PtlMetadata& meta) {
    if (presets.empty()) return false;
    std::error_code ec;
    if (!ptl_path.parent_path().empty()) {
        std::filesystem::create_directories(ptl_path.parent_path(), ec);
    }
    const std::filesystem::path tmp_path = ptl_path.string() + ".tmp";
    std::filesystem::remove(tmp_path, ec);

    bool ok = false;
    try {
        DbGuard g;
        if (!open_store(tmp_path, false, kAppIdPtl, g)) {
            std::filesystem::remove(tmp_path, ec);
            return false;
        }
        if (!exec_sql(g.db, "BEGIN IMMEDIATE;")) {
            std::filesystem::remove(tmp_path, ec);
            return false;
        }
        const std::string format =
            !meta.format.empty() ? meta.format
                                 : (presets.size() == 1 && folders.empty() ? "prisma-brush"
                                                                           : "prisma-brush-pack");
        const std::string created_by =
            !meta.created_by.empty() ? meta.created_by
                                     : std::string("Prisma ") + PRISMA_APP_VERSION;
        const int schema_ver = meta.schema_version > 0 ? meta.schema_version : kSchemaVersion;
        const int min_reader = meta.min_reader_version > 0 ? meta.min_reader_version : 1;

        ok = set_meta(g.db, "format", format) &&
             set_meta(g.db, "schema_version", std::to_string(schema_ver)) &&
             set_meta(g.db, "min_reader_version", std::to_string(min_reader)) &&
             set_meta(g.db, "created_by", created_by);
        if (ok && !meta.pack_name.empty()) ok = set_meta(g.db, "pack_name", meta.pack_name);
        if (ok && !meta.author.empty()) ok = set_meta(g.db, "author", meta.author);
        if (ok && !meta.license.empty()) ok = set_meta(g.db, "license", meta.license);
        if (ok) ok = write_folders_and_presets(g.db, folders, presets, true);

        if (ok) {
            ok = exec_sql(g.db, "COMMIT;");
        } else {
            exec_sql(g.db, "ROLLBACK;");
        }
    } catch (...) {
        ok = false;
    }

    if (!ok) {
        std::filesystem::remove(tmp_path, ec);
        return false;
    }
    std::filesystem::remove(ptl_path, ec);
    std::filesystem::rename(tmp_path, ptl_path, ec);
    if (ec) {
        std::filesystem::remove(tmp_path, ec);
        return false;
    }
    return true;
}

bool load_ptl(const std::filesystem::path& ptl_path, PtlLoadResult& out) {
    out = PtlLoadResult{};
    try {
        DbGuard g;
        if (!open_store(ptl_path, true, kAppIdPtl, g)) return false;

        std::string tmp;
        if (get_meta(g.db, "format", tmp)) out.meta.format = tmp;
        if (get_meta(g.db, "schema_version", tmp))
            out.meta.schema_version = std::max(1, parse_int_or(tmp, 1));
        if (get_meta(g.db, "min_reader_version", tmp))
            out.meta.min_reader_version = std::max(1, parse_int_or(tmp, 1));
        if (get_meta(g.db, "pack_name", tmp)) out.meta.pack_name = tmp;
        if (get_meta(g.db, "author", tmp)) out.meta.author = tmp;
        if (get_meta(g.db, "license", tmp)) out.meta.license = tmp;
        if (get_meta(g.db, "created_by", tmp)) out.meta.created_by = tmp;

        if (out.meta.min_reader_version > kSchemaVersion) {
            out.warnings.push_back(
                "Pack requests reader version " + std::to_string(out.meta.min_reader_version) +
                " (supported: " + std::to_string(kSchemaVersion) + "); loading best-effort.");
        }

        return read_folders_and_presets(g.db, out.folders, out.presets, &out.warnings);
    } catch (...) {
        return false;
    }
}

bool import_ptl_into_library(const std::filesystem::path& ptl_path,
                             BrushLibrary& lib,
                             PtlLoadResult* report,
                             const std::string& target_folder_id) {
    PtlLoadResult loaded;
    if (!load_ptl(ptl_path, loaded)) return false;

    std::unordered_map<std::string, std::string> folder_map;
    if (target_folder_id.empty()) {
        for (const auto& f : loaded.folders) {
            if (lib.find_folder_index(f.id) >= 0) {
                folder_map[f.id] = f.id;
            } else {
                BrushFolder copy = f;
                lib.folders.push_back(copy);
                folder_map[f.id] = copy.id;
            }
        }
    }

    for (auto& bp : loaded.presets) {
        bp.is_builtin = false;
        if (lib.find_preset_index(bp.id) >= 0 || bp.id.empty()) {
            bp.id = lib.make_unique_preset_id("ptl");
        }
        if (!target_folder_id.empty()) {
            bp.folder_id = target_folder_id;
        } else if (auto it = folder_map.find(bp.folder_id); it != folder_map.end()) {
            bp.folder_id = it->second;
        }
        // Ensure embedded masks persist into prisma.db on the next library save.
        if (bp.tip.valid() && bp.tip_id.rfind("custom:", 0) != 0 &&
            find_builtin_brush_tip(bp.tip_id) == nullptr) {
            bp.tip_id = "custom:" + bp.id;
        }
        if (bp.dual_tip.valid() && bp.dual_tip_id.rfind("custom:", 0) != 0 &&
            find_builtin_brush_tip(bp.dual_tip_id) == nullptr) {
            bp.dual_tip_id = "custom:" + bp.id + "_dual";
        }
        if (bp.texture.valid() && bp.texture_id.rfind("custom:", 0) != 0 &&
            find_builtin_brush_texture(bp.texture_id) == nullptr) {
            bp.texture_id = "custom:" + bp.id + "_tex";
        }
        lib.presets.push_back(bp);
    }

    if (report) *report = std::move(loaded);
    return true;
}

namespace {
std::atomic<uint64_t> g_tmp_ptl_seq{1};

std::filesystem::path make_temp_ptl_path() {
    const uint64_t seq = g_tmp_ptl_seq.fetch_add(1, std::memory_order_relaxed);
    return std::filesystem::temp_directory_path() /
           ("prisma_net_brush_" + std::to_string(seq) + ".ptl");
}
} // namespace

bool export_brush_ptl_bytes(const BrushPreset& preset,
                            std::vector<uint8_t>& out_bytes,
                            const PtlMetadata& meta) {
    out_bytes.clear();
    const auto tmp = make_temp_ptl_path();
    std::error_code ec;
    const bool exported = export_brush_ptl(preset, tmp, meta);
    if (exported) {
        std::ifstream ifs(tmp, std::ios::binary | std::ios::ate);
        if (ifs) {
            const auto sz = ifs.tellg();
            if (sz > 0) {
                ifs.seekg(0, std::ios::beg);
                out_bytes.resize(static_cast<size_t>(sz));
                ifs.read(reinterpret_cast<char*>(out_bytes.data()), sz);
            }
        }
    }
    std::filesystem::remove(tmp, ec);
    return exported && !out_bytes.empty();
}

bool import_ptl_bytes_into_library(const std::vector<uint8_t>& bytes,
                                   BrushLibrary& lib,
                                   bool mark_transient,
                                   std::vector<std::string>* out_added_ids,
                                   PtlLoadResult* report) {
    if (bytes.empty()) return false;
    const auto tmp = make_temp_ptl_path();
    std::error_code ec;
    {
        std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
        if (!ofs) return false;
        ofs.write(reinterpret_cast<const char*>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
    }
    const size_t before = lib.presets.size();
    const bool ok = import_ptl_into_library(tmp, lib, report);
    std::filesystem::remove(tmp, ec);
    if (!ok) return false;
    for (size_t i = before; i < lib.presets.size(); ++i) {
        if (mark_transient) {
            lib.presets[i].is_transient = true;
            lib.presets[i].folder_id.clear();
        }
        if (out_added_ids) out_added_ids->push_back(lib.presets[i].id);
    }
    return true;
}

int count_store_assets(const std::filesystem::path& db_path) {
    DbGuard g;
    if (!open_store(db_path, true, kAppIdStudio, g)) return -1;
    if (!table_exists(g.db, "assets")) return 0;
    StmtGuard st;
    if (sqlite3_prepare_v2(g.db, "SELECT COUNT(*) FROM assets;", -1, &st.stmt, nullptr) !=
        SQLITE_OK) {
        return -1;
    }
    return sqlite3_step(st.stmt) == SQLITE_ROW ? sqlite3_column_int(st.stmt, 0) : -1;
}

} // namespace prisma::desktop
