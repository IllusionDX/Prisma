using Prisma.Engine.Interop;
using Prisma.Engine.Models;

namespace Prisma.Engine;

public sealed class SelectionController
{
    private readonly DocumentHandle _handle;

    internal SelectionController(DocumentHandle handle) => _handle = handle;

    public bool HasSelection => NativeMethods.SelectionHas(_handle) != 0;
    public bool HasActiveSelection => NativeMethods.SelectionHasActive(_handle) != 0;

    public void SelectRect(int x, int y, int w, int h, SelectionOp op = SelectionOp.Replace) =>
        NativeMethods.SelectionRect(_handle, x, y, w, h, (int)op);

    public unsafe void SelectLasso(ReadOnlySpan<float> xyPoints, SelectionOp op = SelectionOp.Replace)
    {
        int count = xyPoints.Length / 2;
        if (count < 3)
        {
            if (op == SelectionOp.Replace) Clear();
            return;
        }
        fixed (float* p = xyPoints)
            NativeMethods.SelectionLasso(_handle, p, count, (int)op);
    }

    public void SetPreviewRect(int x, int y, int w, int h, SelectionOp op = SelectionOp.Replace) =>
        NativeMethods.SelectionPreviewRect(_handle, x, y, w, h, (int)op);

    public unsafe void SetPreviewLasso(ReadOnlySpan<float> xyPoints, SelectionOp op = SelectionOp.Replace)
    {
        int count = xyPoints.Length / 2;
        if (count < 3)
        {
            ClearPreview();
            return;
        }
        fixed (float* p = xyPoints)
            NativeMethods.SelectionPreviewLasso(_handle, p, count, (int)op);
    }

    public void ClearPreview() => NativeMethods.SelectionClearPreview(_handle);
    public void SelectAll() => NativeMethods.SelectionAll(_handle);
    public void Clear() => NativeMethods.SelectionClear(_handle);
    public void Invert() => NativeMethods.SelectionInvert(_handle);
    public void Fill(ColorRgba color) => NativeMethods.SelectionFill(_handle, color.ToPackedRgba());
    public void MagicWand(int x, int y, int tolerance = 32, bool sampleAllLayers = true, SelectionOp op = SelectionOp.Replace) =>
        NativeMethods.SelectionWand(_handle, x, y, tolerance, sampleAllLayers ? 1 : 0, (int)op);
    public void Expand(int deltaPx) => NativeMethods.SelectionExpand(_handle, deltaPx);
    public void Feather(int radiusPx) => NativeMethods.SelectionFeather(_handle, radiusPx);
    public bool Copy() => NativeMethods.ClipboardCopy(_handle) != 0;
    public bool Cut() => NativeMethods.ClipboardCut(_handle) != 0;
    public bool PasteToNewLayer() => NativeMethods.ClipboardPaste(_handle) != 0;
    public static bool HasClipboardData => NativeMethods.ClipboardHasData() != 0;
}
