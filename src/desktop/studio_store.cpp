#include "studio_store.h"

#include "studio_brushes.h"
#include "studio_persistence.h"

#include <sqlite3.h>
#ifdef PRISMA_HAVE_ZLIB
#include <zlib.h>
#endif

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <unordered_set>
#include <vector>

namespace prisma::desktop {
namespace {

constexpr int kSchemaVersion = 1;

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

bool exec_sql(sqlite3* db, const char* sql) {
    char* err = nullptr;
    const int rc = sqlite3_exec(db, sql, nullptr, nullptr, &err);
    if (err) sqlite3_free(err);
    return rc == SQLITE_OK;
}

bool ensure_schema(sqlite3* db) {
    return exec_sql(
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
        "  encoding TEXT NOT NULL,"
        "  data BLOB NOT NULL"
        ");"
        "CREATE TABLE IF NOT EXISTS brushes ("
        "  id TEXT PRIMARY KEY,"
        "  folder_id TEXT NOT NULL DEFAULT '',"
        "  sort_order INTEGER NOT NULL,"
        "  name TEXT NOT NULL,"
        "  is_builtin INTEGER NOT NULL,"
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
}

bool open_store(const std::filesystem::path& db_path, bool read_only, DbGuard& out) {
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
        return ensure_schema(out.db);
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

std::string compute_asset_hash(const char* kind, int w, int h, const std::vector<uint8_t>& raw) {
    uint64_t hash = 14695981039346656037ull;
    const auto mix = [&hash](const void* data, size_t n) {
        const auto* bytes = static_cast<const uint8_t*>(data);
        for (size_t i = 0; i < n; ++i) {
            hash ^= bytes[i];
            hash *= 1099511628211ull;
        }
    };
    mix(kind, std::strlen(kind));
    mix(&w, sizeof(w));
    mix(&h, sizeof(h));
    if (!raw.empty()) mix(raw.data(), raw.size());
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%016llx_%zu",
                  static_cast<unsigned long long>(hash), raw.size());
    return buf;
}

std::string store_mask_asset(sqlite3* db, const char* kind, int w, int h,
                             const std::vector<uint8_t>& raw) {
    if (w <= 0 || h <= 0 || raw.size() != static_cast<size_t>(w) * static_cast<size_t>(h)) {
        return {};
    }
    const std::string hash = compute_asset_hash(kind, w, h, raw);
    const char* encoding = "raw8";
    const std::vector<uint8_t>* payload = &raw;
    std::vector<uint8_t> compressed;
#ifdef PRISMA_HAVE_ZLIB
    uLongf bound = compressBound(static_cast<uLong>(raw.size()));
    compressed.resize(bound);
    if (compress2(compressed.data(), &bound, raw.data(),
                  static_cast<uLong>(raw.size()), 6) == Z_OK &&
        bound < raw.size()) {
        compressed.resize(bound);
        encoding = "zlib8";
        payload = &compressed;
    }
#endif

    StmtGuard st;
    if (sqlite3_prepare_v2(
            db,
            "INSERT OR IGNORE INTO assets(hash, kind, width, height, encoding, data) "
            "VALUES(?, ?, ?, ?, ?, ?);",
            -1, &st.stmt, nullptr) != SQLITE_OK) {
        return {};
    }
    sqlite3_bind_text(st.stmt, 1, hash.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st.stmt, 2, kind, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st.stmt, 3, w);
    sqlite3_bind_int(st.stmt, 4, h);
    sqlite3_bind_text(st.stmt, 5, encoding, -1, SQLITE_TRANSIENT);
    sqlite3_bind_blob(st.stmt, 6, payload->data(), static_cast<int>(payload->size()), SQLITE_TRANSIENT);
    if (sqlite3_step(st.stmt) != SQLITE_DONE) return {};
    return hash;
}

bool load_mask_asset(sqlite3* db, const std::string& hash, int& out_w, int& out_h,
                     std::vector<uint8_t>& out_raw) {
    if (hash.empty()) return false;
    StmtGuard st;
    if (sqlite3_prepare_v2(
            db, "SELECT width, height, encoding, data FROM assets WHERE hash = ?;",
            -1, &st.stmt, nullptr) != SQLITE_OK) {
        return false;
    }
    sqlite3_bind_text(st.stmt, 1, hash.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(st.stmt) != SQLITE_ROW) return false;
    const int w = sqlite3_column_int(st.stmt, 0);
    const int h = sqlite3_column_int(st.stmt, 1);
    const unsigned char* enc_txt = sqlite3_column_text(st.stmt, 2);
    const void* blob = sqlite3_column_blob(st.stmt, 3);
    const int blob_sz = sqlite3_column_bytes(st.stmt, 3);
    if (w <= 0 || h <= 0 || !enc_txt || !blob || blob_sz <= 0) return false;
    const std::string enc = reinterpret_cast<const char*>(enc_txt);
    const size_t expected = static_cast<size_t>(w) * static_cast<size_t>(h);
    out_raw.resize(expected);
    if (enc == "raw8") {
        if (static_cast<size_t>(blob_sz) != expected) return false;
        std::memcpy(out_raw.data(), blob, expected);
    } else if (enc == "zlib8") {
#ifdef PRISMA_HAVE_ZLIB
        uLongf out_len = static_cast<uLongf>(expected);
        if (uncompress(out_raw.data(), &out_len,
                       static_cast<const Bytef*>(blob), static_cast<uLong>(blob_sz)) != Z_OK ||
            out_len != static_cast<uLongf>(expected)) {
            return false;
        }
#else
        return false;
#endif
    } else {
        return false;
    }
    out_w = w;
    out_h = h;
    return true;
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

nlohmann::json preset_to_params_json(const BrushPreset& p) {
    nlohmann::json pj = {
        {"id", p.id},
        {"name", p.name},
        {"folderId", p.folder_id},
        {"shortcutKey", p.shortcut_key},
        {"favorite", p.favorite},
        {"isBuiltin", p.is_builtin},
        {"isFillPreset", p.is_fill_preset},
        {"fillTolerance", p.fill_tolerance},
        {"size", p.size_px},
        {"atLeastOnePixel", p.at_least_one_pixel},
        {"pressureSize", p.pressure_size},
        {"pressureSizeMin", p.pressure_size_min},
        {"pressureSizeCurve", serialize_curve_json(p.pressure_size_curve)},
        {"speedSize", p.speed_size},
        {"speedSizeMin", p.speed_size_min},
        {"tiltSize", p.tilt_size},
        {"sizeJitter", p.size_jitter},
        {"opacity", p.opacity},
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
        {"isEraser", p.is_eraser},
        {"eraseAllLayers", p.erase_all_layers},
        {"stabilizer", p.stabilizer},
        {"adjustBySpeed", p.adjust_by_speed},
        {"taper", p.taper},
        {"sharpAngles", p.sharp_angles},
        {"postCorrection", p.post_correction},
        {"postCorrectionStrength", p.post_correction_strength},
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
        {"antiOverflowTolerance", p.anti_overflow_tolerance},
        {"visibility", serialize_visibility_json(p.visibility)}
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

void params_json_to_preset(const nlohmann::json& pj, const std::string& pid, BrushPreset& bp) {
    if (const auto* fac = find_factory_brush_preset(pid)) bp = *fac;
    bp.id = pid;
    bp.name = pj.value("name", bp.name.empty() ? pid : bp.name);
    bp.folder_id = pj.value("folderId", bp.folder_id);
    bp.shortcut_key = pj.value("shortcutKey", bp.shortcut_key);
    bp.favorite = pj.value("favorite", bp.favorite);
    bp.is_builtin = pj.value("isBuiltin", find_factory_brush_preset(pid) != nullptr);
    bp.is_fill_preset = pj.value("isFillPreset", bp.is_fill_preset);
    bp.fill_tolerance = std::clamp(pj.value("fillTolerance", bp.fill_tolerance), 0, 255);

    bp.size_px = std::clamp(pj.value("size", bp.size_px), 1.0f, 400.0f);
    bp.at_least_one_pixel = pj.value("atLeastOnePixel", bp.at_least_one_pixel);
    bp.pressure_size = pj.value("pressureSize", bp.pressure_size);
    bp.pressure_size_min = std::clamp(pj.value("pressureSizeMin", bp.pressure_size_min), 0.0f, 1.0f);
    if (pj.contains("pressureSizeCurve")) deserialize_curve_json(pj["pressureSizeCurve"], bp.pressure_size_curve);
    bp.speed_size = pj.value("speedSize", bp.speed_size);
    bp.speed_size_min = std::clamp(pj.value("speedSizeMin", bp.speed_size_min), 0.0f, 1.0f);
    bp.tilt_size = pj.value("tiltSize", bp.tilt_size);
    bp.size_jitter = std::clamp(pj.value("sizeJitter", bp.size_jitter), 0.0f, 1.0f);

    bp.opacity = std::clamp(pj.value("opacity", bp.opacity), 0.01f, 1.0f);
    bp.pressure_opacity = pj.value("pressureOpacity", bp.pressure_opacity);
    bp.pressure_opacity_min = std::clamp(pj.value("pressureOpacityMin", bp.pressure_opacity_min), 0.0f, 1.0f);
    if (pj.contains("pressureOpacityCurve")) deserialize_curve_json(pj["pressureOpacityCurve"], bp.pressure_opacity_curve);
    bp.speed_opacity = pj.value("speedOpacity", bp.speed_opacity);
    bp.speed_opacity_min = std::clamp(pj.value("speedOpacityMin", bp.speed_opacity_min), 0.0f, 1.0f);
    bp.opacity_jitter = std::clamp(pj.value("opacityJitter", bp.opacity_jitter), 0.0f, 1.0f);
    bp.flow = std::clamp(pj.value("flow", bp.flow), 0.01f, 1.0f);
    bp.blend_mode = static_cast<prisma::BlendMode>(pj.value("blendMode", static_cast<int>(bp.blend_mode)));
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
    if (pj.contains("pressureMixColorCurve")) deserialize_curve_json(pj["pressureMixColorCurve"], bp.pressure_mix_color_curve);
    if (pj.contains("pressureMixAlphaCurve")) deserialize_curve_json(pj["pressureMixAlphaCurve"], bp.pressure_mix_alpha_curve);
    if (pj.contains("pressureMixBlurCurve")) deserialize_curve_json(pj["pressureMixBlurCurve"], bp.pressure_mix_blur_curve);
    if (pj.contains("pressureTextureCurve")) deserialize_curve_json(pj["pressureTextureCurve"], bp.pressure_texture_curve);
    if (pj.contains("pressureStrokeOpacityCurve")) deserialize_curve_json(pj["pressureStrokeOpacityCurve"], bp.pressure_stroke_opacity_curve);
    if (pj.contains("pressureIntervalCurve")) deserialize_curve_json(pj["pressureIntervalCurve"], bp.pressure_interval_curve);
    if (pj.contains("pressureThicknessCurve")) deserialize_curve_json(pj["pressureThicknessCurve"], bp.pressure_thickness_curve);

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
    bp.particle_direction_random = pj.value("particleDirectionRandom", bp.particle_direction_random);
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
    bp.texture_brightness = std::clamp(pj.value("textureBrightness", bp.texture_brightness), -1.0f, 1.0f);
    bp.texture_contrast = std::clamp(pj.value("textureContrast", bp.texture_contrast), -1.0f, 1.0f);
    bp.texture_emphasize_density = pj.value("textureEmphasizeDensity", bp.texture_emphasize_density);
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
    bp.watercolor_opacity = std::clamp(pj.value("watercolorOpacity", bp.watercolor_opacity), 0.0f, 1.0f);
    bp.watercolor_darkness = std::clamp(pj.value("watercolorDarkness", bp.watercolor_darkness), 0.0f, 1.0f);

    bp.is_eraser = pj.value("isEraser", bp.is_eraser);
    bp.erase_all_layers = pj.value("eraseAllLayers", bp.erase_all_layers);
    bp.stabilizer = std::clamp(pj.value("stabilizer", bp.stabilizer), 0, 100);
    bp.adjust_by_speed = pj.value("adjustBySpeed", bp.adjust_by_speed);
    bp.taper = std::clamp(pj.value("taper", bp.taper), 0, 8);
    bp.sharp_angles = pj.value("sharpAngles", bp.sharp_angles);
    bp.post_correction = pj.value("postCorrection", bp.post_correction);
    bp.post_correction_strength = std::clamp(pj.value("postCorrectionStrength", bp.post_correction_strength), 0, 5);

    bp.start_end_target = std::clamp(pj.value("startEndTarget", bp.start_end_target), 0, 3);
    bp.start_end_type = std::clamp(pj.value("startEndType", bp.start_end_type), 0, 2);
    bp.start_enabled = pj.value("startEnabled", bp.start_enabled);
    bp.start_length = std::clamp(pj.value("startLength", bp.start_length), 0.0f, 400.0f);
    bp.start_ratio = std::clamp(pj.value("startRatio", bp.start_ratio), 0.0f, 1.0f);
    bp.end_enabled = pj.value("endEnabled", bp.end_enabled);
    bp.end_length = std::clamp(pj.value("endLength", bp.end_length), 0.0f, 400.0f);
    bp.end_ratio = std::clamp(pj.value("endRatio", bp.end_ratio), 0.0f, 1.0f);
    bp.start_end_by_speed = pj.value("startEndBySpeed", bp.start_end_by_speed);
    bp.start_end_size_min = std::clamp(pj.value("startEndSizeMin", bp.start_end_size_min), 0.0f, 1.0f);
    bp.start_end_flow_min = std::clamp(pj.value("startEndFlowMin", bp.start_end_flow_min), 0.0f, 1.0f);

    bp.anti_overflow = pj.value("antiOverflow", bp.anti_overflow);
    bp.anti_overflow_tolerance = std::clamp(pj.value("antiOverflowTolerance", bp.anti_overflow_tolerance), 1, 255);
    if (pj.contains("visibility")) deserialize_visibility_json(pj["visibility"], bp.visibility);
}

} // namespace

std::filesystem::path studio_store_path() {
    return studio_config_dir() / "prisma.db";
}

bool load_settings_json_db(nlohmann::json& out, const std::filesystem::path& db_path) {
    out = nlohmann::json::object();
    DbGuard g;
    if (!open_store(db_path, true, g)) return false;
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
        nlohmann::json parsed = nlohmann::json::parse(reinterpret_cast<const char*>(v), nullptr, false);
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
    if (!open_store(db_path, false, g)) return false;
    if (!exec_sql(g.db, "BEGIN IMMEDIATE;")) return false;
    bool ok = set_meta(g.db, "schema_version", std::to_string(kSchemaVersion));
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
        if (!open_store(db_path, false, g)) return false;
        if (!exec_sql(g.db, "BEGIN IMMEDIATE;")) return false;

        bool ok = set_meta(g.db, "schema_version", std::to_string(kSchemaVersion)) &&
                  set_meta(g.db, "active_preset_id", lib.active_preset_id) &&
                  set_meta(g.db, "next_custom_seq", std::to_string(lib.next_custom_seq)) &&
                  exec_sql(g.db, "DELETE FROM brush_folders;") &&
                  exec_sql(g.db, "DELETE FROM brush_extra_tips;") &&
                  exec_sql(g.db, "DELETE FROM brushes;");

        if (ok) {
            StmtGuard st;
            ok = sqlite3_prepare_v2(
                     g.db,
                     "INSERT INTO brush_folders(id, sort_order, name, expanded, shortcut_key, last_brush_id) "
                     "VALUES(?, ?, ?, ?, ?, ?);",
                     -1, &st.stmt, nullptr) == SQLITE_OK;
            for (size_t i = 0; ok && i < lib.folders.size(); ++i) {
                const auto& f = lib.folders[i];
                sqlite3_reset(st.stmt);
                sqlite3_clear_bindings(st.stmt);
                sqlite3_bind_text(st.stmt, 1, f.id.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int(st.stmt, 2, static_cast<int>(i));
                sqlite3_bind_text(st.stmt, 3, f.name.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int(st.stmt, 4, f.expanded ? 1 : 0);
                sqlite3_bind_text(st.stmt, 5, f.shortcut_key.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(st.stmt, 6, f.last_brush_id.c_str(), -1, SQLITE_TRANSIENT);
                ok = (sqlite3_step(st.stmt) == SQLITE_DONE);
            }
        }

        if (ok) {
            StmtGuard st_brush;
            StmtGuard st_extra;
            ok = sqlite3_prepare_v2(
                     g.db,
                     "INSERT INTO brushes(id, folder_id, sort_order, name, is_builtin, params_json, "
                     "tip_hash, dual_tip_hash, texture_hash) VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?);",
                     -1, &st_brush.stmt, nullptr) == SQLITE_OK &&
                 sqlite3_prepare_v2(
                     g.db,
                     "INSERT INTO brush_extra_tips(brush_id, slot, asset_hash) VALUES(?, ?, ?);",
                     -1, &st_extra.stmt, nullptr) == SQLITE_OK;

            for (size_t i = 0; ok && i < lib.presets.size(); ++i) {
                const auto& p = lib.presets[i];
                std::string tip_hash, dual_tip_hash, tex_hash;
                if (p.tip.valid() && p.tip_id.rfind("custom:", 0) == 0) {
                    tip_hash = store_mask_asset(g.db, "tip", p.tip.width, p.tip.height, p.tip.alpha);
                }
                if (p.dual_tip.valid() && p.dual_tip_id.rfind("custom:", 0) == 0) {
                    dual_tip_hash = store_mask_asset(g.db, "dual_tip", p.dual_tip.width, p.dual_tip.height, p.dual_tip.alpha);
                }
                if (p.texture.valid() && p.texture_id.rfind("custom:", 0) == 0) {
                    tex_hash = store_mask_asset(g.db, "texture", p.texture.width, p.texture.height, p.texture.level);
                }

                const std::string params_str = preset_to_params_json(p).dump();
                sqlite3_reset(st_brush.stmt);
                sqlite3_clear_bindings(st_brush.stmt);
                sqlite3_bind_text(st_brush.stmt, 1, p.id.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(st_brush.stmt, 2, p.folder_id.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int(st_brush.stmt, 3, static_cast<int>(i));
                sqlite3_bind_text(st_brush.stmt, 4, p.name.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int(st_brush.stmt, 5, p.is_builtin ? 1 : 0);
                sqlite3_bind_text(st_brush.stmt, 6, params_str.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(st_brush.stmt, 7, tip_hash.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(st_brush.stmt, 8, dual_tip_hash.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(st_brush.stmt, 9, tex_hash.c_str(), -1, SQLITE_TRANSIENT);
                ok = (sqlite3_step(st_brush.stmt) == SQLITE_DONE);

                for (size_t slot = 0; ok && slot < p.extra_tips.size(); ++slot) {
                    const auto& et = p.extra_tips[slot];
                    if (!et.valid()) continue;
                    const std::string eh = store_mask_asset(g.db, "tip", et.width, et.height, et.alpha);
                    if (eh.empty()) continue;
                    sqlite3_reset(st_extra.stmt);
                    sqlite3_clear_bindings(st_extra.stmt);
                    sqlite3_bind_text(st_extra.stmt, 1, p.id.c_str(), -1, SQLITE_TRANSIENT);
                    sqlite3_bind_int(st_extra.stmt, 2, static_cast<int>(slot));
                    sqlite3_bind_text(st_extra.stmt, 3, eh.c_str(), -1, SQLITE_TRANSIENT);
                    ok = (sqlite3_step(st_extra.stmt) == SQLITE_DONE);
                }
            }
        }

        // Remove unreferenced binary assets to keep prisma.db compact.
        if (ok) {
            ok = exec_sql(
                g.db,
                "DELETE FROM assets WHERE hash NOT IN ("
                "  SELECT tip_hash FROM brushes WHERE tip_hash != ''"
                "  UNION SELECT dual_tip_hash FROM brushes WHERE dual_tip_hash != ''"
                "  UNION SELECT texture_hash FROM brushes WHERE texture_hash != ''"
                "  UNION SELECT asset_hash FROM brush_extra_tips"
                ");");
        }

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
        if (!open_store(db_path, true, g)) return false;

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

        {
            StmtGuard st;
            if (sqlite3_prepare_v2(
                    g.db,
                    "SELECT id, name, expanded, shortcut_key, last_brush_id "
                    "FROM brush_folders ORDER BY sort_order ASC;",
                    -1, &st.stmt, nullptr) == SQLITE_OK) {
                std::vector<BrushFolder> loaded_folders;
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
                    if (!bf.id.empty() && !bf.name.empty()) loaded_folders.push_back(std::move(bf));
                }
                if (!loaded_folders.empty()) out.folders = std::move(loaded_folders);
            }
        }

        std::vector<BrushPreset> loaded_presets;
        {
            StmtGuard st;
            if (sqlite3_prepare_v2(
                    g.db,
                    "SELECT id, params_json, tip_hash, dual_tip_hash, texture_hash "
                    "FROM brushes ORDER BY sort_order ASC;",
                    -1, &st.stmt, nullptr) != SQLITE_OK) {
                return false;
            }
            while (sqlite3_step(st.stmt) == SQLITE_ROW) {
                const unsigned char* id = sqlite3_column_text(st.stmt, 0);
                const unsigned char* params_txt = sqlite3_column_text(st.stmt, 1);
                if (!id || !params_txt) continue;
                const std::string pid = reinterpret_cast<const char*>(id);
                nlohmann::json pj = nlohmann::json::parse(
                    reinterpret_cast<const char*>(params_txt), nullptr, false);
                if (!pj.is_object()) continue;

                BrushPreset bp{};
                params_json_to_preset(pj, pid, bp);
                if (bp.is_fill_preset || bp.id.rfind("fill.", 0) == 0) continue;
                if (bp.folder_id == "imported") bp.folder_id.clear();

                resolve_preset_materials(bp);
                if (const unsigned char* th = sqlite3_column_text(st.stmt, 2)) {
                    const std::string hash = reinterpret_cast<const char*>(th);
                    if (!hash.empty()) {
                        load_mask_asset(g.db, hash, bp.tip.width, bp.tip.height, bp.tip.alpha);
                        bp.tip.invalidateMips();
                    }
                }
                if (const unsigned char* dh = sqlite3_column_text(st.stmt, 3)) {
                    const std::string hash = reinterpret_cast<const char*>(dh);
                    if (!hash.empty()) {
                        load_mask_asset(g.db, hash, bp.dual_tip.width, bp.dual_tip.height, bp.dual_tip.alpha);
                        bp.dual_tip.invalidateMips();
                    }
                }
                if (const unsigned char* xh = sqlite3_column_text(st.stmt, 4)) {
                    const std::string hash = reinterpret_cast<const char*>(xh);
                    if (!hash.empty()) {
                        load_mask_asset(g.db, hash, bp.texture.width, bp.texture.height, bp.texture.level);
                    }
                }

                // Load ordered extra pattern tips
                StmtGuard st_extra;
                if (sqlite3_prepare_v2(
                        g.db,
                        "SELECT asset_hash FROM brush_extra_tips WHERE brush_id = ? ORDER BY slot ASC;",
                        -1, &st_extra.stmt, nullptr) == SQLITE_OK) {
                    sqlite3_bind_text(st_extra.stmt, 1, pid.c_str(), -1, SQLITE_TRANSIENT);
                    while (sqlite3_step(st_extra.stmt) == SQLITE_ROW) {
                        const unsigned char* eh = sqlite3_column_text(st_extra.stmt, 0);
                        if (!eh) continue;
                        prisma::TipMask et;
                        if (load_mask_asset(g.db, reinterpret_cast<const char*>(eh),
                                            et.width, et.height, et.alpha) && et.valid()) {
                            et.invalidateMips();
                            bp.extra_tips.push_back(std::move(et));
                        }
                    }
                }

                loaded_presets.push_back(std::move(bp));
            }
        }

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

int count_store_assets(const std::filesystem::path& db_path) {
    DbGuard g;
    if (!open_store(db_path, true, g)) return -1;
    StmtGuard st;
    if (sqlite3_prepare_v2(g.db, "SELECT COUNT(*) FROM assets;", -1, &st.stmt, nullptr) !=
        SQLITE_OK) {
        return -1;
    }
    return sqlite3_step(st.stmt) == SQLITE_ROW ? sqlite3_column_int(st.stmt, 0) : -1;
}

} // namespace prisma::desktop
