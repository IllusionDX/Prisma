using Avalonia.Controls;
using Prisma.App.Dialogs;
using Prisma.Application.Ports;
using Prisma.Engine.Models;

namespace Prisma.App.Services;

// The modal questions, asked as dialogs owned by the main window. Without an owner there is
// nowhere to show them: the New dialog answers "nothing was asked for" and the unsaved
// question stays on Cancel, which never lets a document go without an answer.
public sealed class AvaloniaUserPromptService : IUserPromptService
{
    private Window? _owner;

    public void AttachOwner(Window owner) => _owner = owner;

    public async Task<NewDocumentRequest?> AskNewDocumentAsync(NewDocumentRequest initial)
    {
        if (_owner is null) return null;
        var window = new NewDocumentWindow(initial);
        return await window.ShowDialog<NewDocumentRequest?>(_owner);
    }

    public async Task<UnsavedChangesChoice> AskUnsavedChangesAsync(string documentName)
    {
        if (_owner is null) return UnsavedChangesChoice.Cancel;
        var window = new UnsavedChangesWindow(documentName);
        UnsavedChangesChoice? choice = await window.ShowDialog<UnsavedChangesChoice?>(_owner);
        return choice ?? UnsavedChangesChoice.Cancel;
    }

    public async Task<ImageExportAnswer?> AskImageExportOptionsAsync(string format, ImageExportOptions initial,
        bool remember, DocumentFormat document)
    {
        if (_owner is null) return null;
        var window = new ExportOptionsWindow(format, initial, remember, document);
        return await window.ShowDialog<ImageExportAnswer?>(_owner);
    }
}
