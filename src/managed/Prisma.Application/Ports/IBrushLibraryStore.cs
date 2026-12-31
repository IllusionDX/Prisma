using Prisma.Application.Presets;

namespace Prisma.Application.Ports;

public interface IBrushLibraryStore
{
    BrushLibraryLayout? Load();
    void Save(BrushLibraryLayout layout);
}
