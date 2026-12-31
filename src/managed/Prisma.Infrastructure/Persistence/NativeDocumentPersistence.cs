using Prisma.Application.Ports;
using Prisma.Engine;
using Prisma.Engine.Models;

namespace Prisma.Infrastructure.Persistence;

public sealed class NativeDocumentPersistence : IDocumentPersistence
{
    private PrismaEngine _engine;

    public NativeDocumentPersistence(PrismaEngine engine) => _engine = engine;

    public void AttachEngine(PrismaEngine engine) => _engine = engine;

    public void ExportImage(string path, string format, ImageExportOptions options) =>
        _engine.Exporter.ExportImage(path, format, options);

    public void SaveNative(string path) => _engine.SaveNative(path);

    public void SavePsd(string path, bool force8Bit = false) => _engine.SavePsd(path, force8Bit);

    public void MarkSaved() => _engine.MarkSaved();
}
