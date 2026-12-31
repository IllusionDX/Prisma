using Avalonia.Controls;
using Avalonia.Interactivity;
using Prisma.Application.Ports;

namespace Prisma.App.Dialogs;

// The question a document with unsaved changes asks before it goes away: save them, throw
// them away, or stay. Escape is Cancel: closing the prompt is not one of the three answers.
public partial class UnsavedChangesWindow : Window
{
    public UnsavedChangesWindow() : this("Untitled")
    {
    }

    public UnsavedChangesWindow(string documentName)
    {
        InitializeComponent();
        MessageText.Text = $"\"{documentName}\" has changes that have not been saved.";
    }

    private void OnCancel(object? sender, RoutedEventArgs e) => Close(UnsavedChangesChoice.Cancel);

    private void OnDiscard(object? sender, RoutedEventArgs e) => Close(UnsavedChangesChoice.Discard);

    private void OnSave(object? sender, RoutedEventArgs e) => Close(UnsavedChangesChoice.Save);
}
