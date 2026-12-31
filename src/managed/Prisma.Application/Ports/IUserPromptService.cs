using Prisma.Engine.Models;

namespace Prisma.Application.Ports;

// The questions that need an answer from the user: what a new document should be, what goes
// under transparency when a file is written, and what happens to unsaved changes before the
// document goes away.
public interface IUserPromptService
{
    // Null when the user cancelled the dialog.
    Task<NewDocumentRequest?> AskNewDocumentAsync(NewDocumentRequest initial);

    Task<UnsavedChangesChoice> AskUnsavedChangesAsync(string documentName);

    // How the picture is to be written; `format` is the suffix the file name asked for, which
    // is what decides the rows, and `document` is the format the document is in, which
    // decides what the rows say will be converted away. Null when the user cancelled.
    Task<ImageExportAnswer?> AskImageExportOptionsAsync(string format, ImageExportOptions initial,
        bool remember, DocumentFormat document);
}
