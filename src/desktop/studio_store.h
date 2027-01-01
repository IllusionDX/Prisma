#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace prisma::desktop {

struct BrushLibrary;

// Default unified SQLite database path: %LOCALAPPDATA%\Prisma\prisma.db (Windows)
// or ~/.config/prisma/prisma.db (POSIX).
std::filesystem::path studio_store_path();

// Reads all key/value JSON entries from the `settings` table in `db_path`.
// Returns false if the file does not exist or has no settings entries yet.
bool load_settings_json_db(nlohmann::json& out,
                           const std::filesystem::path& db_path = studio_store_path());

// Replaces the `settings` table contents with the top-level keys of `obj` inside a
// single transaction.
bool save_settings_json_db(const nlohmann::json& obj,
                           const std::filesystem::path& db_path = studio_store_path());

// Persists folders, brush presets (including extra tips), metadata, and content-addressed
// deduplicated binary mask assets into SQLite.
bool save_brush_library_db(const BrushLibrary& lib,
                           const std::filesystem::path& db_path = studio_store_path());

// Loads folders, brush presets (including extra tips), metadata, and deduplicated mask
// assets from SQLite. Returns false if the database is missing or has no brush rows yet.
bool load_brush_library_db(BrushLibrary& out,
                           const std::filesystem::path& db_path = studio_store_path());

// Diagnostic helpers for tests and inspection.
int count_store_assets(const std::filesystem::path& db_path);

} // namespace prisma::desktop
