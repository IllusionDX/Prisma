#include "prisma_internal.h"

#include "paint/documentfile.h"

#include <string>

namespace {

// Fills the caller's reason buffer the way the readers do: always terminated when there is
// room, and the message is cut to fit rather than left open.
void copyError(char* out_buf, int32_t out_len, const std::string& text) {
    if (!out_buf || out_len <= 0) return;
    const size_t room = size_t(out_len - 1);
    const size_t n = std::min(text.size(), room);
    std::memcpy(out_buf, text.data(), n);
    out_buf[n] = '\0';
}

} // namespace

extern "C" {

PrismaResult prisma_doc_save_native(const PrismaDocument* doc, const char* path_utf8,
                                    char* error_buf, int32_t error_len) {
    if (doc == nullptr || path_utf8 == nullptr || path_utf8[0] == '\0') {
        copyError(error_buf, error_len, "no document or no path");
        return PRISMA_ERR_INVALID_ARG;
    }
    std::string error;
    if (!prisma::saveDocumentFile(doc->doc, path_utf8, error)) {
        copyError(error_buf, error_len, error);
        return PRISMA_ERR_IO;
    }
    if (error_buf && error_len > 0) error_buf[0] = '\0';
    return PRISMA_OK;
}

PrismaResult prisma_doc_load_native(PrismaDocument* doc, const char* path_utf8, char* error_buf,
                                    int32_t error_len) {
    if (doc == nullptr || path_utf8 == nullptr || path_utf8[0] == '\0') {
        copyError(error_buf, error_len, "no document or no path");
        return PRISMA_ERR_INVALID_ARG;
    }
    std::string error;
    if (!prisma::loadDocumentFile(doc->doc, path_utf8, error)) {
        copyError(error_buf, error_len, error);
        return PRISMA_ERR_IO;
    }
    // What the document was going to present is gone with the document that was there before:
    // the dirty tiles a GPU present would have taken are stale.
    doc->pendingDirty.clear();
    if (error_buf && error_len > 0) error_buf[0] = '\0';
    return PRISMA_OK;
}

} // extern "C"
