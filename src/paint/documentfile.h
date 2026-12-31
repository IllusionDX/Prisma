#ifndef PRISMA_PAINT_DOCUMENTFILE_H
#define PRISMA_PAINT_DOCUMENTFILE_H

#include "paint/document.h"

#include <string>

namespace prisma {

// The program's own document file (the `.prisma` file): a text manifest in JSON - the canvas,
// its format, its resolution, its color space and its layer stack - followed by the tiles of
// every layer as binary payloads. What is derived or transient (the composite, the undo
// history, the stroke previews) is not written: it is rebuilt when the file is opened.
constexpr const char* kDocumentFileExtension = "prisma";

// Writes the whole document to `path`. The bytes go to a file beside the destination first and
// are moved over it when complete, so a write that fails leaves the file that was there.
// `error` receives the reason when false is returned.
bool saveDocumentFile(const Document& doc, const std::string& path, std::string& error);

// Replaces `doc` with the contents of `path`: canvas, format, resolution, color space and
// layer stack. The manifest is checked and every tile decoded before the document is touched,
// so a file that cannot be taken leaves it as it was and `error` says why.
bool loadDocumentFile(Document& doc, const std::string& path, std::string& error);

} // namespace prisma

#endif // PRISMA_PAINT_DOCUMENTFILE_H
