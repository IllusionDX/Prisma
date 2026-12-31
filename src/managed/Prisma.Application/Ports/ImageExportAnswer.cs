using Prisma.Engine.Models;

namespace Prisma.Application.Ports;

// What the export dialog answered: how the file is written, and whether the dialog is to open
// on these values next time.
public sealed record ImageExportAnswer(ImageExportOptions Options, bool Remember);
