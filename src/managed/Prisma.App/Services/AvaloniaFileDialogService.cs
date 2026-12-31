using Avalonia.Controls;
using Avalonia.Platform.Storage;
using Prisma.Application.Ports;
using Prisma.Engine;
using Prisma.Engine.Models;

namespace Prisma.App.Services;

public sealed class AvaloniaFileDialogService : IFileDialogService
{
    private TopLevel? _owner;

    public void AttachOwner(TopLevel owner) => _owner = owner;

    // Where Save As puts a document or Export puts a picture. Save As offers the program's own
    // document first, .prisma being the extension a typed name without one gets; the image
    // formats follow so a flattened picture can still be written from Save As. Export offers
    // the image formats only, PNG as its default.
    public async Task<string?> PickSavePathAsync(string suggestedFileName, string title, bool nativeDocument)
    {
        if (_owner?.StorageProvider is not { } storage)
            return null;

        List<FilePickerFileType> choices = [];
        if (nativeDocument)
        {
            choices.Add(new FilePickerFileType("Prisma document") { Patterns = ["*.prisma"] });
            choices.Add(new FilePickerFileType("Adobe Photoshop (*.psd)") { Patterns = ["*.psd"] });
        }
        choices.Add(new FilePickerFileType("Image files")
        {
            Patterns = ImageFormats.Patterns(PrismaEngine.WritableImageFormats)
        });
        if (!nativeDocument)
        {
            choices.Add(new FilePickerFileType("Adobe Photoshop (*.psd)") { Patterns = ["*.psd"] });
        }
        if (nativeDocument)
        {
            choices.Add(new FilePickerFileType("All files") { Patterns = ["*"] });
        }

        var file = await storage.SaveFilePickerAsync(new FilePickerSaveOptions
        {
            Title = title,
            SuggestedFileName = suggestedFileName,
            DefaultExtension = nativeDocument ? "prisma" : "png",
            FileTypeChoices = choices
        });

        return file?.TryGetLocalPath();
    }

    // A file to open: a Prisma document, a Clip Studio document or any picture the engine
    // reads, with the image patterns coming from the same list the reader answers with.
    public async Task<string?> PickOpenPathAsync()
    {
        if (_owner?.StorageProvider is not { } storage)
            return null;

        var files = await storage.OpenFilePickerAsync(new FilePickerOpenOptions
        {
            Title = "Open",
            AllowMultiple = false,
            FileTypeFilter =
            [
                new FilePickerFileType("Supported files")
                {
                    Patterns = ImageFormats.OpenablePatterns(PrismaEngine.ReadableImageFormats)
                },
                new FilePickerFileType("Prisma document") { Patterns = ["*.prisma"] },
                new FilePickerFileType("Adobe Photoshop") { Patterns = ["*.psd", "*.psb"] },
                new FilePickerFileType("Clip Studio Paint") { Patterns = ["*.clip"] },
                new FilePickerFileType("Images")
                {
                    Patterns = ImageFormats.Patterns(PrismaEngine.ReadableImageFormats)
                },
                new FilePickerFileType("All files") { Patterns = ["*"] }
            ]
        });

        return files.Count > 0 ? files[0].TryGetLocalPath() : null;
    }
}
