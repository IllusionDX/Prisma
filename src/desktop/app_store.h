#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace prisma::desktop {

struct BrushFolder;
struct BrushLibrary;
struct BrushPreset;

// Metadata carried in the `meta` table of portable .ptl files (see docs/ptl-format.md).
struct PtlMetadata {
    std::string format;           // "prisma-brush" or "prisma-brush-pack"
    int schema_version = 1;
    int min_reader_version = 1;
    std::string pack_name;
    std::string author;
    std::string license;
    std::string created_by;
};

struct PtlLoadResult {
    PtlMetadata meta;
    std::vector<BrushFolder> folders;
    std::vector<BrushPreset> presets;
    std::vector<std::string> warnings;
};

// Default unified SQLite database path: %LOCALAPPDATA%\Prisma\prisma.db (Windows)
// or ~/.config/prisma/prisma.db (POSIX).
std::filesystem::path studio_store_path();

// Reads all key/value JSON entries from the `settings` table in `db_path`.
// Returns false if the file does not exist or has no settings entries yet.
bool load_settings_json_db(nlohmann::json& out,
                           const std::filesystem::path& db_path = studio_store_path());

// Replaces/upserts the `settings` table contents with the top-level keys of `obj` inside a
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

// Exports a single brush preset (and only its referenced assets) to a self-contained .ptl file.
bool export_brush_ptl(const BrushPreset& preset,
                      const std::filesystem::path& ptl_path,
                      const PtlMetadata& meta = {});

// Exports folders and multiple brush presets (with deduplicated referenced assets) to a .ptl pack.
bool export_brushes_ptl(const std::vector<BrushFolder>& folders,
                        const std::vector<BrushPreset>& presets,
                        const std::filesystem::path& ptl_path,
                        const PtlMetadata& meta = {});

// Reads a portable .ptl file without mutating the active library.
// Missing fields fall back to documented defaults; unsupported engines/assets produce warnings.
bool load_ptl(const std::filesystem::path& ptl_path, PtlLoadResult& out);

// Imports a portable .ptl file into `lib`, assigning unique IDs on collision and preserving
// folders unless `target_folder_id` overrides them.
bool import_ptl_into_library(const std::filesystem::path& ptl_path,
                             BrushLibrary& lib,
                             PtlLoadResult* report = nullptr,
                             const std::string& target_folder_id = {});

// In-memory byte helpers for sending/receiving single brushes as .ptl payloads over the network.
bool export_brush_ptl_bytes(const BrushPreset& preset,
                            std::vector<uint8_t>& out_bytes,
                            const PtlMetadata& meta = {});
bool import_ptl_bytes_into_library(const std::vector<uint8_t>& bytes,
                                   BrushLibrary& lib,
                                   bool mark_transient,
                                   std::vector<std::string>* out_added_ids = nullptr,
                                   PtlLoadResult* report = nullptr);

// Diagnostic helpers for tests and inspection.
int count_store_assets(const std::filesystem::path& db_path);

} // namespace prisma::desktop
