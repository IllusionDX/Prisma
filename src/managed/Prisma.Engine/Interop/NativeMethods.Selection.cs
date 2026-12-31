using System.Runtime.InteropServices;

namespace Prisma.Engine.Interop;

public enum SelectionOp
{
    Replace = 0,
    Add = 1,
    Subtract = 2,
    Intersect = 3
}

internal static partial class NativeMethods
{
    [LibraryImport(Library, EntryPoint = "prisma_selection_has")]
    internal static partial int SelectionHas(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_selection_has_active")]
    internal static partial int SelectionHasActive(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_selection_rect")]
    internal static partial void SelectionRect(DocumentHandle doc, int x, int y, int w, int h, int op);

    [LibraryImport(Library, EntryPoint = "prisma_selection_lasso")]
    internal static unsafe partial void SelectionLasso(DocumentHandle doc, float* xyPoints, int pointCount, int op);

    [LibraryImport(Library, EntryPoint = "prisma_selection_preview_rect")]
    internal static partial void SelectionPreviewRect(DocumentHandle doc, int x, int y, int w, int h, int op);

    [LibraryImport(Library, EntryPoint = "prisma_selection_preview_lasso")]
    internal static unsafe partial void SelectionPreviewLasso(DocumentHandle doc, float* xyPoints, int pointCount, int op);

    [LibraryImport(Library, EntryPoint = "prisma_selection_clear_preview")]
    internal static partial void SelectionClearPreview(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_selection_all")]
    internal static partial void SelectionAll(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_selection_clear")]
    internal static partial void SelectionClear(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_selection_invert")]
    internal static partial void SelectionInvert(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_selection_fill")]
    internal static partial void SelectionFill(DocumentHandle doc, uint colorRgba);

    [LibraryImport(Library, EntryPoint = "prisma_selection_wand")]
    internal static partial void SelectionWand(DocumentHandle doc, int x, int y, int tolerance, int sampleAllLayers, int op);

    [LibraryImport(Library, EntryPoint = "prisma_selection_expand")]
    internal static partial void SelectionExpand(DocumentHandle doc, int deltaPx);

    [LibraryImport(Library, EntryPoint = "prisma_selection_feather")]
    internal static partial void SelectionFeather(DocumentHandle doc, int radiusPx);

    [LibraryImport(Library, EntryPoint = "prisma_clipboard_copy")]
    internal static partial int ClipboardCopy(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_clipboard_cut")]
    internal static partial int ClipboardCut(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_clipboard_paste")]
    internal static partial int ClipboardPaste(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_clipboard_has_data")]
    internal static partial int ClipboardHasData();
}
