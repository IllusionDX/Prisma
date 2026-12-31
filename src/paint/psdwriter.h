#ifndef PRISMA_PAINT_PSDWRITER_H
#define PRISMA_PAINT_PSDWRITER_H

#include "paint/document.h"

#include <string>

namespace prisma {

class PsdWriter {
public:
    // Exports a multi-layer Adobe Photoshop .psd file (8-bit or 16-bit) preserving
    // layers, nested folders, blend modes, opacity, visibility, clipping masks,
    // alpha lock, layer lock, layer masks, DPI, and a flattened composite image.
    static bool write(const Document& doc, const std::string& pathUtf8,
                      bool force8Bit, std::string& error);
};

} // namespace prisma

#endif // PRISMA_PAINT_PSDWRITER_H
