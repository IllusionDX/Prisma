#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "document_session.h"

namespace prisma::desktop {

// Supported file extension checks for drag-and-drop & file dialogs.
bool is_supported_image_extension_io(std::string_view path);
bool is_supported_brush_extension_io(std::string_view path);
bool is_in_place_writable_path(std::string_view path);

// Export format metadata helpers (0..10 corresponding to ExportOptionsConfig::format_index).
const char* export_format_label(int format_index);
const char* export_format_default_ext(int format_index);
bool export_format_carries_alpha(int format_index);
std::string export_conversion_notice(const prisma::Document& doc, int format_index,
                                     const ExportOptionsConfig& exp);

// Document Open / Save / Export across all supported codecs and container formats.
std::unique_ptr<DocumentTab> open_document_file(uint64_t id, const std::string& path);
bool export_document_file(DocumentTab& tab, const std::string& path,
                          const ExportOptionsConfig& exp = ExportOptionsConfig{});

// Brush importers (.sut & .abr).
bool import_sut_brush(const std::string& path, BrushPreset& out, std::string& err);
int import_abr_brushes(const std::string& path, std::vector<BrushPreset>& out_list, std::string& err);

} // namespace prisma::desktop
