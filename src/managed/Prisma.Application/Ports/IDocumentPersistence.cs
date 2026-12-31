using Prisma.Engine;
using Prisma.Engine.Models;

namespace Prisma.Application.Ports;

public interface IDocumentPersistence
{
    // Rebinds persistence to the currently active tab's engine (multi-document support).
    void AttachEngine(PrismaEngine engine) { }

    // Writes the flattened picture as the format the path (or format name) asks for, with the
    // options the export dialog collected. It says nothing about the document: what the file
    // is called and whether the document counts as saved is the caller's to remember.
    void ExportImage(string path, string format, ImageExportOptions options);

    // Writes the document itself as a .prisma file: the layer stack with its format. Like an
    // export it says nothing about whether the document counts as saved.
    void SaveNative(string path);

    // Writes the document as a multi-layer Adobe Photoshop .psd file (8-bit or 16-bit).
    void SavePsd(string path, bool force8Bit = false) { }

    // Remembers the step the document is at as the saved one.
    void MarkSaved();
}
