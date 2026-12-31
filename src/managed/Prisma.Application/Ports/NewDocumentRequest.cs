using Prisma.Engine.Models;

namespace Prisma.Application.Ports;

// What the New document dialog asks for: the canvas in pixels, its resolution, whether the
// bottom layer starts painted white or empty, and the format its pixels are stored in (the
// color mode and the depth of every channel).
public sealed record NewDocumentRequest(int Width, int Height, double Dpi, bool WhitePage,
    DocumentFormat Format)
{
    public static readonly NewDocumentRequest Default = new(1600, 1200, 300.0, true, DocumentFormat.Rgb8);
}
