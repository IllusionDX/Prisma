namespace Prisma.Application.Ports;

public interface IFileDialogService
{
    // A file to open: a Prisma document, a Clip Studio document or an image in any format the
    // engine reads.
    Task<string?> PickOpenPathAsync();

    // Where Save As puts a document (the program's own .prisma file offered first) or where
    // Export puts a picture (the image formats, PNG by default); the title says which.
    Task<string?> PickSavePathAsync(string suggestedFileName, string title, bool nativeDocument);
}
