#include "prisma_internal.h"

#ifdef PRISMA_HAVE_PNG
#include "paint/pngcodec.h"
#endif

#include <fstream>
#include <string>

extern "C" {

PrismaResult prisma_doc_export_png(PrismaDocument* doc, const char* path_utf8) {
#ifdef PRISMA_HAVE_PNG
    if (!doc || !path_utf8 || path_utf8[0] == '\0') return PRISMA_ERR_INVALID_ARG;
    doc->doc.ensureHostComposite();
    doc->doc.recomposite();
    const int w = doc->doc.width();
    const int h = doc->doc.height();
    prisma::PngImage img;
    img.width = w;
    img.height = h;
    img.bytesPerChannel = 1;
    img.alpha = true;
    img.dpi = doc->doc.dpi();
    img.samples.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);

    if (prisma_native::readCompositeRect(doc, 0, 0, w, h, img.samples.data(), w * 4, false) != PRISMA_OK) {
        return PRISMA_ERR_INTERNAL;
    }

    prisma::PngOptions opts;
    opts.dpi = doc->doc.dpi();
    std::string err;
    const auto bytes = prisma::encodePng(img, opts, err);
    if (bytes.empty()) return PRISMA_ERR_INTERNAL;

    std::ofstream out(path_utf8, std::ios::binary);
    if (!out) return PRISMA_ERR_IO;
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return out.good() ? PRISMA_OK : PRISMA_ERR_IO;
#else
    (void)doc;
    (void)path_utf8;
    return PRISMA_ERR_UNSUPPORTED;
#endif
}

} // extern "C"
