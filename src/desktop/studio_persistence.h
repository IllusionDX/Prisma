#pragma once

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>

#include "studio_session.h"

namespace prisma::desktop {

struct StudioSettings {
    bool dark_theme = true;
    float ui_scale = 1.0f;
    float left_width = 256.0f;
    float right_width = 268.0f;

    // Workspace dock & panel visibility
    bool show_left_dock = true;
    bool show_right_dock = true;
    bool show_subtools = true;
    bool show_tool_property = true;
    bool show_brush_sizes = true;
    bool show_navigator = true;
    bool show_color = true;
    bool show_layers = true;
    bool show_status_bar = true;
    bool fit_on_open = true;

    // Default New Document configuration
    int default_new_width = 1920;
    int default_new_height = 1080;
    float default_new_dpi = 300.0f;
    int default_color_mode = 0; // 0=RGB, 1=CMYK
    int default_depth = 0;      // 0=Int8, 1=Int16, 2=Half, 3=Float

    // Tablet & Stylus
    prisma::Curve global_pressure_curve{};
    bool enable_wintab = true;

    // Performance
    int undo_budget_mb = 256;   // 64..2048 MB
    int raster_backend = 2;     // 0=Auto, 1=Scalar, 2=Avx2, 3=VulkanCompute

    // Author & Metadata (XMP)
    std::string author;
    std::string copyright;
    std::string license;

    ExportOptionsConfig export_opts{};
    std::vector<std::string> recent_files;
    std::unordered_map<std::string, std::string> key_bindings;
    nlohmann::json dock_layout_json{};

    void push_recent(const std::string& path) {
        if (path.empty()) return;
        recent_files.erase(std::remove(recent_files.begin(), recent_files.end(), path), recent_files.end());
        recent_files.insert(recent_files.begin(), path);
        if (recent_files.size() > 10) recent_files.resize(10);
    }

    void remove_recent(const std::string& path) {
        recent_files.erase(std::remove(recent_files.begin(), recent_files.end(), path), recent_files.end());
    }

    void reset_workspace_layout() {
        left_width = 256.0f;
        right_width = 268.0f;
        show_left_dock = true;
        show_right_dock = true;
        show_subtools = true;
        show_tool_property = true;
        show_brush_sizes = true;
        show_navigator = true;
        show_color = true;
        show_layers = true;
        show_status_bar = true;
        dock_layout_json = nullptr;
    }
};

inline std::filesystem::path studio_config_dir() {
    namespace fs = std::filesystem;
#ifdef _WIN32
    char* local_app = nullptr;
    size_t len = 0;
    fs::path base;
    if (_dupenv_s(&local_app, &len, "LOCALAPPDATA") == 0 && local_app && *local_app) {
        base = fs::path(local_app) / "Prisma";
    } else {
        base = fs::current_path();
    }
    if (local_app) std::free(local_app);
    return base;
#else
    const char* home = std::getenv("HOME");
    return home ? (fs::path(home) / ".config" / "prisma") : fs::current_path();
#endif
}

inline std::filesystem::path studio_settings_path() {
    return studio_config_dir() / "settings.json";
}

inline nlohmann::json serialize_curve_json(const prisma::Curve& c) {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& pt : c.points()) {
        arr.push_back(nlohmann::json::array({pt.x, pt.y}));
    }
    if (c.interpolation() == prisma::CurveInterp::QuadBSpline) {
        return nlohmann::json{{"interp", "qbspline"}, {"points", std::move(arr)}};
    }
    return arr;
}

inline void deserialize_curve_json(const nlohmann::json& j, prisma::Curve& out) {
    const nlohmann::json* pts_json = &j;
    prisma::CurveInterp interp = prisma::CurveInterp::Hermite;
    if (j.is_object() && j.contains("points") && j["points"].is_array()) {
        pts_json = &j["points"];
        if (j.value("interp", std::string()) == "qbspline") {
            interp = prisma::CurveInterp::QuadBSpline;
        }
    }
    if (!pts_json->is_array() || pts_json->size() < 2) return;
    std::vector<prisma::CurvePoint> pts;
    for (const auto& item : *pts_json) {
        if (item.is_array() && item.size() >= 2 && item[0].is_number() && item[1].is_number()) {
            pts.push_back({
                std::clamp(item[0].get<float>(), 0.0f, 1.0f),
                std::clamp(item[1].get<float>(), 0.0f, 1.0f)
            });
        }
    }
    if (pts.size() >= 2) {
        out.setPoints(pts);
        out.setInterpolation(interp);
    }
}

inline void load_studio_settings(StudioSettings& out) {
    try {
        const auto p = studio_settings_path();
        std::ifstream f(p, std::ios::binary);
        if (!f) return;
        nlohmann::json j = nlohmann::json::parse(f, nullptr, false);
        if (!j.is_object()) return;

        out.dark_theme = j.value("dark_theme", out.dark_theme);
        out.ui_scale = std::clamp(j.value("ui_scale", out.ui_scale), 0.85f, 1.50f);
        out.left_width = std::clamp(j.value("left_width", out.left_width), 220.0f, 440.0f);
        out.right_width = std::clamp(j.value("right_width", out.right_width), 230.0f, 440.0f);

        out.show_left_dock = j.value("show_left_dock", out.show_left_dock);
        out.show_right_dock = j.value("show_right_dock", out.show_right_dock);
        out.show_subtools = j.value("show_subtools", out.show_subtools);
        out.show_tool_property = j.value("show_tool_property", out.show_tool_property);
        out.show_brush_sizes = j.value("show_brush_sizes", out.show_brush_sizes);
        out.show_navigator = j.value("show_navigator", out.show_navigator);
        out.show_color = j.value("show_color", out.show_color);
        out.show_layers = j.value("show_layers", out.show_layers);
        out.show_status_bar = j.value("show_status_bar", out.show_status_bar);
        out.fit_on_open = j.value("fit_on_open", out.fit_on_open);

        out.default_new_width = std::clamp(j.value("default_new_width", out.default_new_width), 16, 16384);
        out.default_new_height = std::clamp(j.value("default_new_height", out.default_new_height), 16, 16384);
        out.default_new_dpi = std::clamp(j.value("default_new_dpi", out.default_new_dpi), 36.0f, 1200.0f);
        out.default_color_mode = std::clamp(j.value("default_color_mode", out.default_color_mode), 0, 1);
        out.default_depth = std::clamp(j.value("default_depth", out.default_depth), 0, 3);

        if (j.contains("global_pressure_curve")) {
            deserialize_curve_json(j["global_pressure_curve"], out.global_pressure_curve);
        }
        out.enable_wintab = j.value("enable_wintab", out.enable_wintab);
        out.undo_budget_mb = std::clamp(j.value("undo_budget_mb", out.undo_budget_mb), 64, 2048);
        out.raster_backend = std::clamp(j.value("raster_backend", out.raster_backend), 0, 3);

        out.author = j.value("author", out.author);
        out.copyright = j.value("copyright", out.copyright);
        out.license = j.value("license", out.license);

        out.export_opts.format_index = std::clamp(j.value("export_format", out.export_opts.format_index), 0, 11);
        out.export_opts.png_compression = std::clamp(j.value("png_compression", out.export_opts.png_compression), 0, 9);
        out.export_opts.png_interlaced = j.value("png_interlaced", out.export_opts.png_interlaced);
        out.export_opts.png_indexed = j.value("png_indexed", out.export_opts.png_indexed);
        out.export_opts.jpeg_quality = std::clamp(j.value("jpeg_quality", out.export_opts.jpeg_quality), 10, 100);
        out.export_opts.jpeg_progressive = j.value("jpeg_progressive", out.export_opts.jpeg_progressive);
        out.export_opts.jpeg_optimized = j.value("jpeg_optimized", out.export_opts.jpeg_optimized);
        out.export_opts.jpeg_subsampling = std::clamp(j.value("jpeg_subsampling", out.export_opts.jpeg_subsampling), 0, 2);
        out.export_opts.tiff_compression = std::clamp(j.value("tiff_compression", out.export_opts.tiff_compression), 0, 2);
        out.export_opts.webp_quality = std::clamp(j.value("webp_quality", out.export_opts.webp_quality), 10, 100);
        out.export_opts.webp_lossless = j.value("webp_lossless", out.export_opts.webp_lossless);
        out.export_opts.keep_alpha = j.value("keep_alpha", out.export_opts.keep_alpha);
        out.export_opts.alpha_fill_rgba = j.value("alpha_fill_rgba", out.export_opts.alpha_fill_rgba);
        out.export_opts.force_8bit = j.value("force_8bit", out.export_opts.force_8bit);
        out.export_opts.embed_profile = j.value("embed_profile", out.export_opts.embed_profile);
        out.export_opts.convert_to_srgb = j.value("convert_to_srgb", out.export_opts.convert_to_srgb);
        out.export_opts.store_metadata = j.value("store_metadata", out.export_opts.store_metadata);

        if (j.contains("recent_files") && j["recent_files"].is_array()) {
            out.recent_files.clear();
            for (const auto& item : j["recent_files"]) {
                if (item.is_string()) {
                    out.recent_files.push_back(item.get<std::string>());
                    if (out.recent_files.size() >= 10) break;
                }
            }
        }
        if (j.contains("key_bindings") && j["key_bindings"].is_object()) {
            out.key_bindings.clear();
            for (auto it = j["key_bindings"].begin(); it != j["key_bindings"].end(); ++it) {
                if (it.value().is_string()) {
                    out.key_bindings[it.key()] = it.value().get<std::string>();
                }
            }
        }
        if (j.contains("dock_layout") && j["dock_layout"].is_object()) {
            out.dock_layout_json = j["dock_layout"];
        }
    } catch (...) {
        // Ignore corrupt settings file and keep defaults
    }
}

inline void save_studio_settings(const StudioSettings& s) {
    try {
        const auto p = studio_settings_path();
        std::error_code ec;
        std::filesystem::create_directories(p.parent_path(), ec);
        nlohmann::json j = {
            {"dark_theme", s.dark_theme},
            {"ui_scale", s.ui_scale},
            {"left_width", s.left_width},
            {"right_width", s.right_width},
            {"show_left_dock", s.show_left_dock},
            {"show_right_dock", s.show_right_dock},
            {"show_subtools", s.show_subtools},
            {"show_tool_property", s.show_tool_property},
            {"show_brush_sizes", s.show_brush_sizes},
            {"show_navigator", s.show_navigator},
            {"show_color", s.show_color},
            {"show_layers", s.show_layers},
            {"show_status_bar", s.show_status_bar},
            {"fit_on_open", s.fit_on_open},
            {"default_new_width", s.default_new_width},
            {"default_new_height", s.default_new_height},
            {"default_new_dpi", s.default_new_dpi},
            {"default_color_mode", s.default_color_mode},
            {"default_depth", s.default_depth},
            {"global_pressure_curve", serialize_curve_json(s.global_pressure_curve)},
            {"enable_wintab", s.enable_wintab},
            {"undo_budget_mb", s.undo_budget_mb},
            {"raster_backend", s.raster_backend},
            {"author", s.author},
            {"copyright", s.copyright},
            {"license", s.license},
            {"export_format", s.export_opts.format_index},
            {"png_compression", s.export_opts.png_compression},
            {"png_interlaced", s.export_opts.png_interlaced},
            {"png_indexed", s.export_opts.png_indexed},
            {"jpeg_quality", s.export_opts.jpeg_quality},
            {"jpeg_progressive", s.export_opts.jpeg_progressive},
            {"jpeg_optimized", s.export_opts.jpeg_optimized},
            {"jpeg_subsampling", s.export_opts.jpeg_subsampling},
            {"tiff_compression", s.export_opts.tiff_compression},
            {"webp_quality", s.export_opts.webp_quality},
            {"webp_lossless", s.export_opts.webp_lossless},
            {"keep_alpha", s.export_opts.keep_alpha},
            {"alpha_fill_rgba", s.export_opts.alpha_fill_rgba},
            {"force_8bit", s.export_opts.force_8bit},
            {"embed_profile", s.export_opts.embed_profile},
            {"convert_to_srgb", s.export_opts.convert_to_srgb},
            {"store_metadata", s.export_opts.store_metadata},
            {"recent_files", s.recent_files},
            {"key_bindings", s.key_bindings},
            {"dock_layout", s.dock_layout_json}
        };
        const auto tmp = p.string() + ".tmp";
        {
            std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
            if (!f) return;
            f << j.dump(2);
            f.flush();
            if (!f.good()) return;
        }
        std::filesystem::rename(tmp, p, ec);
        if (ec) {
            std::filesystem::remove(p, ec);
            ec.clear();
            std::filesystem::rename(tmp, p, ec);
        }
    } catch (...) {
        // Non-fatal persistence error
    }
}

} // namespace prisma::desktop
