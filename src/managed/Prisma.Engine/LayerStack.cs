using System.Runtime.InteropServices;
using System.Text;
using Prisma.Engine.Interop;
using Prisma.Engine.Models;

namespace Prisma.Engine;

public sealed class LayerStack
{
    private readonly DocumentHandle _handle;

    internal LayerStack(DocumentHandle handle) => _handle = handle;

    public int Count => NativeMethods.LayerCount(_handle);

    public int ActiveIndex
    {
        get => NativeMethods.LayerActiveIndex(_handle);
        set => PrismaEngineException.ThrowIfFailed(
            NativeMethods.LayerSetActiveIndex(_handle, value), nameof(ActiveIndex));
    }

    public int Add(string? name = null, int atIndex = -1) =>
        NativeMethods.LayerAdd(_handle, name, atIndex);

    public int AddFolder(string? name = null, int atIndex = -1) =>
        NativeMethods.LayerAddFolder(_handle, name, atIndex);

    public void Remove(int index) =>
        PrismaEngineException.ThrowIfFailed(NativeMethods.LayerRemove(_handle, index), nameof(Remove));

    public void Move(int fromIndex, int toIndex) =>
        PrismaEngineException.ThrowIfFailed(NativeMethods.LayerMove(_handle, fromIndex, toIndex), nameof(Move));

    public void MoveTo(int fromIndex, int toInsertIndex, ulong newParentId) =>
        PrismaEngineException.ThrowIfFailed(
            NativeMethods.LayerMoveTo(_handle, fromIndex, toInsertIndex, newParentId), nameof(MoveTo));

    public void SetExpanded(int index, bool expanded) =>
        PrismaEngineException.ThrowIfFailed(
            NativeMethods.LayerSetExpanded(_handle, index, expanded ? 1 : 0), nameof(SetExpanded));

    public void Rename(int index, string name) =>
        PrismaEngineException.ThrowIfFailed(NativeMethods.LayerRename(_handle, index, name), nameof(Rename));

    public void SetVisible(int index, bool visible) =>
        PrismaEngineException.ThrowIfFailed(
            NativeMethods.LayerSetVisible(_handle, index, visible ? 1 : 0), nameof(SetVisible));

    public void SetOpacity(int index, float opacity, bool mergeable = false) =>
        PrismaEngineException.ThrowIfFailed(
            NativeMethods.LayerSetOpacity(_handle, index, opacity, mergeable ? 1 : 0), nameof(SetOpacity));

    public void SetClipped(int index, bool clipped) =>
        PrismaEngineException.ThrowIfFailed(
            NativeMethods.LayerSetClipped(_handle, index, clipped ? 1 : 0), nameof(SetClipped));

    public void SetBlendMode(int index, int blendMode) =>
        PrismaEngineException.ThrowIfFailed(
            NativeMethods.LayerSetBlend(_handle, index, blendMode), nameof(SetBlendMode));

    public void SetReference(int index, bool reference) =>
        PrismaEngineException.ThrowIfFailed(
            NativeMethods.LayerSetReference(_handle, index, reference ? 1 : 0), nameof(SetReference));

    public bool IsReference(int index) =>
        NativeMethods.LayerIsReference(_handle, index) != 0;

    public void SetLocked(int index, bool locked) =>
        PrismaEngineException.ThrowIfFailed(
            NativeMethods.LayerSetLocked(_handle, index, locked ? 1 : 0), nameof(SetLocked));

    public bool IsLocked(int index) =>
        NativeMethods.LayerIsLocked(_handle, index) != 0;

    public void SetAlphaLock(int index, bool alphaLocked) =>
        PrismaEngineException.ThrowIfFailed(
            NativeMethods.LayerSetAlphaLocked(_handle, index, alphaLocked ? 1 : 0), nameof(SetAlphaLock));

    public bool IsAlphaLocked(int index) =>
        NativeMethods.LayerIsAlphaLocked(_handle, index) != 0;

    public unsafe int AddCorrectionLayer(CorrectionParams p, string? name = null)
    {
        var native = new NativeMethods.NativeCorrectionParams
        {
            Kind = (int)p.Kind, P0 = p.P0, P1 = p.P1, P2 = p.P2, P3 = p.P3, P4 = p.P4
        };
        return NativeMethods.LayerAddCorrection(_handle, &native, name);
    }

    public unsafe CorrectionParams GetCorrectionParams(int index)
    {
        NativeMethods.NativeCorrectionParams native = default;
        if (NativeMethods.LayerGetCorrection(_handle, index, &native) != NativeResult.Ok)
            return new CorrectionParams(CorrectionKind.None);
        return new CorrectionParams((CorrectionKind)native.Kind, native.P0, native.P1, native.P2, native.P3, native.P4);
    }

    public unsafe void SetCorrectionParams(int index, CorrectionParams p, bool recordUndo = true)
    {
        var native = new NativeMethods.NativeCorrectionParams
        {
            Kind = (int)p.Kind, P0 = p.P0, P1 = p.P1, P2 = p.P2, P3 = p.P3, P4 = p.P4
        };
        PrismaEngineException.ThrowIfFailed(
            NativeMethods.LayerSetCorrection(_handle, index, &native, recordUndo ? 1 : 0),
            nameof(SetCorrectionParams));
    }

    public int Duplicate(int index) =>
        NativeMethods.LayerDuplicate(_handle, index);

    public bool CanMergeDown(int index) =>
        NativeMethods.LayerCanMergeDown(_handle, index) != 0;

    public bool MergeDown(int index) =>
        NativeMethods.LayerMergeDown(_handle, index) == NativeResult.Ok;

    public bool MergeVisible() =>
        NativeMethods.LayerMergeVisible(_handle) == NativeResult.Ok;

    public bool FlattenImage() =>
        NativeMethods.LayerFlatten(_handle) == NativeResult.Ok;

    public bool HasMask(int index) =>
        NativeMethods.LayerHasMask(_handle, index) != 0;

    public bool MaskEnabled(int index) =>
        NativeMethods.LayerMaskEnabled(_handle, index) != 0;

    public void SetMaskEnabled(int index, bool enabled) =>
        PrismaEngineException.ThrowIfFailed(
            NativeMethods.LayerSetMaskEnabled(_handle, index, enabled ? 1 : 0), nameof(SetMaskEnabled));

    public bool EditingMask(int index) =>
        NativeMethods.LayerEditingMask(_handle, index) != 0;

    public void SetEditingMask(int index, bool editing) =>
        PrismaEngineException.ThrowIfFailed(
            NativeMethods.LayerSetEditingMask(_handle, index, editing ? 1 : 0), nameof(SetEditingMask));

    public bool CreateMask(int index, bool hideAll = false) =>
        NativeMethods.LayerCreateMask(_handle, index, hideAll ? 1 : 0) == NativeResult.Ok;

    public bool DeleteMask(int index) =>
        NativeMethods.LayerDeleteMask(_handle, index) == NativeResult.Ok;

    public bool ApplyMask(int index) =>
        NativeMethods.LayerApplyMask(_handle, index) == NativeResult.Ok;

    public bool InvertMask(int index) =>
        NativeMethods.LayerInvertMask(_handle, index) == NativeResult.Ok;

    public unsafe LayerThumbnail? GetMaskThumbnail(int index, int width, int height)
    {
        if (width <= 0 || height <= 0) return null;
        var rgba = new byte[width * height * 4];
        fixed (byte* ptr = rgba)
        {
            if (NativeMethods.LayerMaskThumbnail(_handle, index, width, height, ptr) != NativeResult.Ok)
                return null;
        }
        return new LayerThumbnail(width, height, rgba);
    }

    public void Fill(int index, ColorRgba color) =>
        PrismaEngineException.ThrowIfFailed(
            NativeMethods.LayerFillRgba(_handle, index, color.ToPackedRgba()), nameof(Fill));

    public unsafe string GetName(int index)
    {
        int needed = NativeMethods.LayerGetName(_handle, index, null, 0);
        if (needed <= 0) return string.Empty;
        Span<byte> buffer = needed < 256 ? stackalloc byte[needed + 1] : new byte[needed + 1];
        fixed (byte* ptr = buffer)
        {
            NativeMethods.LayerGetName(_handle, index, ptr, buffer.Length);
        }
        return Encoding.UTF8.GetString(buffer[..needed]);
    }

    public unsafe string GetSupportNote(int index)
    {
        int needed = NativeMethods.LayerGetSupportNote(_handle, index, null, 0);
        if (needed <= 0) return string.Empty;
        Span<byte> buffer = needed < 256 ? stackalloc byte[needed + 1] : new byte[needed + 1];
        fixed (byte* ptr = buffer)
        {
            NativeMethods.LayerGetSupportNote(_handle, index, ptr, buffer.Length);
        }
        return Encoding.UTF8.GetString(buffer[..needed]);
    }

    // A preview of the layer's pixels over the canvas, scaled into width x height; null when
    // the engine turns the request down (a bad index or size).
    public unsafe LayerThumbnail? GetThumbnail(int index, int width, int height)
    {
        if (width <= 0 || height <= 0) return null;
        var rgba = new byte[width * height * 4];
        fixed (byte* ptr = rgba)
        {
            if (NativeMethods.LayerThumbnail(_handle, index, width, height, ptr) != NativeResult.Ok)
                return null;
        }
        return new LayerThumbnail(width, height, rgba);
    }

    public IReadOnlyList<LayerSnapshot> SnapshotTopDown()
    {
        int count = NativeMethods.LayerCount(_handle);
        int active = NativeMethods.LayerActiveIndex(_handle);
        var list = new List<LayerSnapshot>(count);
        for (int i = count - 1; i >= 0; i--)
        {
            list.Add(new LayerSnapshot(
                Index: i,
                Name: GetName(i),
                Visible: NativeMethods.LayerGetVisible(_handle, i) != 0,
                Opacity: NativeMethods.LayerGetOpacity(_handle, i),
                Clipped: NativeMethods.LayerGetClipped(_handle, i) != 0,
                BlendMode: NativeMethods.LayerGetBlend(_handle, i),
                IsActive: i == active,
                Kind: (LayerKind)NativeMethods.LayerGetKind(_handle, i),
                Support: (LayerSupport)NativeMethods.LayerGetSupport(_handle, i),
                SupportNote: GetSupportNote(i),
                Id: NativeMethods.LayerGetId(_handle, i),
                ParentId: NativeMethods.LayerGetParentId(_handle, i),
                Depth: NativeMethods.LayerGetDepth(_handle, i),
                Expanded: NativeMethods.LayerGetExpanded(_handle, i) != 0,
                CanClip: NativeMethods.LayerCanClip(_handle, i) != 0,
                IsReference: NativeMethods.LayerIsReference(_handle, i) != 0,
                IsLocked: NativeMethods.LayerIsLocked(_handle, i) != 0,
                IsAlphaLocked: NativeMethods.LayerIsAlphaLocked(_handle, i) != 0,
                CanMergeDown: NativeMethods.LayerCanMergeDown(_handle, i) != 0,
                HasMask: NativeMethods.LayerHasMask(_handle, i) != 0,
                MaskEnabled: NativeMethods.LayerMaskEnabled(_handle, i) != 0,
                EditingMask: NativeMethods.LayerEditingMask(_handle, i) != 0));
        }
        return list;
    }

    public static IReadOnlyList<string> GetBlendModeNames()
    {
        int count = NativeMethods.BlendModeCount();
        var names = new string[count];
        for (int i = 0; i < count; i++)
        {
            IntPtr ptr = NativeMethods.BlendModeName(i);
            names[i] = ptr != IntPtr.Zero ? (Marshal.PtrToStringUTF8(ptr) ?? "normal") : "normal";
        }
        return names;
    }
}
