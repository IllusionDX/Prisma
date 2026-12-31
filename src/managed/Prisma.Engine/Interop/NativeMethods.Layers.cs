using System.Runtime.InteropServices;

namespace Prisma.Engine.Interop;

internal static partial class NativeMethods
{
    [LibraryImport(Library, EntryPoint = "prisma_layer_count")]
    internal static partial int LayerCount(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_layer_active_index")]
    internal static partial int LayerActiveIndex(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_layer_set_active_index")]
    internal static partial NativeResult LayerSetActiveIndex(DocumentHandle doc, int index);

    [LibraryImport(Library, EntryPoint = "prisma_layer_add", StringMarshalling = StringMarshalling.Utf8)]
    internal static partial int LayerAdd(DocumentHandle doc, string? nameUtf8, int atIndex);

    [LibraryImport(Library, EntryPoint = "prisma_layer_add_folder", StringMarshalling = StringMarshalling.Utf8)]
    internal static partial int LayerAddFolder(DocumentHandle doc, string? nameUtf8, int atIndex);

    [LibraryImport(Library, EntryPoint = "prisma_layer_get_id")]
    internal static partial ulong LayerGetId(DocumentHandle doc, int index);

    [LibraryImport(Library, EntryPoint = "prisma_layer_get_parent_id")]
    internal static partial ulong LayerGetParentId(DocumentHandle doc, int index);

    [LibraryImport(Library, EntryPoint = "prisma_layer_get_depth")]
    internal static partial int LayerGetDepth(DocumentHandle doc, int index);

    [LibraryImport(Library, EntryPoint = "prisma_layer_can_clip")]
    internal static partial int LayerCanClip(DocumentHandle doc, int index);

    [LibraryImport(Library, EntryPoint = "prisma_layer_get_expanded")]
    internal static partial int LayerGetExpanded(DocumentHandle doc, int index);

    [LibraryImport(Library, EntryPoint = "prisma_layer_set_expanded")]
    internal static partial NativeResult LayerSetExpanded(DocumentHandle doc, int index, int expanded);

    [LibraryImport(Library, EntryPoint = "prisma_layer_is_reference")]
    internal static partial int LayerIsReference(DocumentHandle doc, int index);

    [LibraryImport(Library, EntryPoint = "prisma_layer_set_reference")]
    internal static partial NativeResult LayerSetReference(DocumentHandle doc, int index, int reference);

    [LibraryImport(Library, EntryPoint = "prisma_layer_is_locked")]
    internal static partial int LayerIsLocked(DocumentHandle doc, int index);

    [LibraryImport(Library, EntryPoint = "prisma_layer_set_locked")]
    internal static partial NativeResult LayerSetLocked(DocumentHandle doc, int index, int locked);

    [LibraryImport(Library, EntryPoint = "prisma_layer_is_alpha_locked")]
    internal static partial int LayerIsAlphaLocked(DocumentHandle doc, int index);

    [LibraryImport(Library, EntryPoint = "prisma_layer_set_alpha_locked")]
    internal static partial NativeResult LayerSetAlphaLocked(DocumentHandle doc, int index, int alphaLocked);

    [StructLayout(LayoutKind.Sequential)]
    internal struct NativeCorrectionParams
    {
        public int Kind;
        public float P0;
        public float P1;
        public float P2;
        public float P3;
        public float P4;
    }

    [LibraryImport(Library, EntryPoint = "prisma_layer_add_correction", StringMarshalling = StringMarshalling.Utf8)]
    internal static unsafe partial int LayerAddCorrection(DocumentHandle doc, NativeCorrectionParams* p, string? nameUtf8);

    [LibraryImport(Library, EntryPoint = "prisma_layer_get_correction")]
    internal static unsafe partial NativeResult LayerGetCorrection(DocumentHandle doc, int index, NativeCorrectionParams* outParams);

    [LibraryImport(Library, EntryPoint = "prisma_layer_set_correction")]
    internal static unsafe partial NativeResult LayerSetCorrection(DocumentHandle doc, int index, NativeCorrectionParams* p, int recordUndo);

    [LibraryImport(Library, EntryPoint = "prisma_filter_gaussian_blur_begin")]
    internal static partial NativeResult FilterGaussianBlurBegin(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_filter_gaussian_blur_preview")]
    internal static partial NativeResult FilterGaussianBlurPreview(DocumentHandle doc, float radiusPx);

    [LibraryImport(Library, EntryPoint = "prisma_filter_gaussian_blur_commit")]
    internal static partial NativeResult FilterGaussianBlurCommit(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_filter_gaussian_blur_cancel")]
    internal static partial NativeResult FilterGaussianBlurCancel(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_layer_duplicate")]
    internal static partial int LayerDuplicate(DocumentHandle doc, int index);

    [LibraryImport(Library, EntryPoint = "prisma_layer_can_merge_down")]
    internal static partial int LayerCanMergeDown(DocumentHandle doc, int index);

    [LibraryImport(Library, EntryPoint = "prisma_layer_merge_down")]
    internal static partial NativeResult LayerMergeDown(DocumentHandle doc, int index);

    [LibraryImport(Library, EntryPoint = "prisma_layer_merge_visible")]
    internal static partial NativeResult LayerMergeVisible(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_layer_flatten")]
    internal static partial NativeResult LayerFlatten(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_layer_has_mask")]
    internal static partial int LayerHasMask(DocumentHandle doc, int index);

    [LibraryImport(Library, EntryPoint = "prisma_layer_mask_enabled")]
    internal static partial int LayerMaskEnabled(DocumentHandle doc, int index);

    [LibraryImport(Library, EntryPoint = "prisma_layer_set_mask_enabled")]
    internal static partial NativeResult LayerSetMaskEnabled(DocumentHandle doc, int index, int enabled);

    [LibraryImport(Library, EntryPoint = "prisma_layer_editing_mask")]
    internal static partial int LayerEditingMask(DocumentHandle doc, int index);

    [LibraryImport(Library, EntryPoint = "prisma_layer_set_editing_mask")]
    internal static partial NativeResult LayerSetEditingMask(DocumentHandle doc, int index, int editing);

    [LibraryImport(Library, EntryPoint = "prisma_layer_create_mask")]
    internal static partial NativeResult LayerCreateMask(DocumentHandle doc, int index, int hideAll);

    [LibraryImport(Library, EntryPoint = "prisma_layer_delete_mask")]
    internal static partial NativeResult LayerDeleteMask(DocumentHandle doc, int index);

    [LibraryImport(Library, EntryPoint = "prisma_layer_apply_mask")]
    internal static partial NativeResult LayerApplyMask(DocumentHandle doc, int index);

    [LibraryImport(Library, EntryPoint = "prisma_layer_invert_mask")]
    internal static partial NativeResult LayerInvertMask(DocumentHandle doc, int index);

    [LibraryImport(Library, EntryPoint = "prisma_layer_mask_thumbnail")]
    internal static unsafe partial NativeResult LayerMaskThumbnail(DocumentHandle doc, int index, int width,
        int height, byte* outRgba);

    [LibraryImport(Library, EntryPoint = "prisma_layer_move_to")]
    internal static partial NativeResult LayerMoveTo(DocumentHandle doc, int fromIndex, int toInsertIndex, ulong newParentId);

    [LibraryImport(Library, EntryPoint = "prisma_layer_remove")]
    internal static partial NativeResult LayerRemove(DocumentHandle doc, int index);

    [LibraryImport(Library, EntryPoint = "prisma_layer_move")]
    internal static partial NativeResult LayerMove(DocumentHandle doc, int fromIndex, int toIndex);

    [LibraryImport(Library, EntryPoint = "prisma_layer_rename", StringMarshalling = StringMarshalling.Utf8)]
    internal static partial NativeResult LayerRename(DocumentHandle doc, int index, string nameUtf8);

    [LibraryImport(Library, EntryPoint = "prisma_layer_get_name")]
    internal static unsafe partial int LayerGetName(DocumentHandle doc, int index, byte* outBuf, int bufLen);

    [LibraryImport(Library, EntryPoint = "prisma_layer_get_visible")]
    internal static partial int LayerGetVisible(DocumentHandle doc, int index);

    [LibraryImport(Library, EntryPoint = "prisma_layer_set_visible")]
    internal static partial NativeResult LayerSetVisible(DocumentHandle doc, int index, int visible);

    [LibraryImport(Library, EntryPoint = "prisma_layer_get_opacity")]
    internal static partial float LayerGetOpacity(DocumentHandle doc, int index);

    [LibraryImport(Library, EntryPoint = "prisma_layer_set_opacity")]
    internal static partial NativeResult LayerSetOpacity(DocumentHandle doc, int index, float opacity, int mergeable);

    [LibraryImport(Library, EntryPoint = "prisma_layer_get_clipped")]
    internal static partial int LayerGetClipped(DocumentHandle doc, int index);

    [LibraryImport(Library, EntryPoint = "prisma_layer_set_clipped")]
    internal static partial NativeResult LayerSetClipped(DocumentHandle doc, int index, int clipped);

    [LibraryImport(Library, EntryPoint = "prisma_layer_get_blend")]
    internal static partial int LayerGetBlend(DocumentHandle doc, int index);

    [LibraryImport(Library, EntryPoint = "prisma_layer_get_kind")]
    internal static partial int LayerGetKind(DocumentHandle doc, int index);

    [LibraryImport(Library, EntryPoint = "prisma_layer_get_support")]
    internal static partial int LayerGetSupport(DocumentHandle doc, int index);

    [LibraryImport(Library, EntryPoint = "prisma_layer_get_support_note")]
    internal static unsafe partial int LayerGetSupportNote(DocumentHandle doc, int index, byte* outBuf, int bufLen);

    [LibraryImport(Library, EntryPoint = "prisma_layer_set_blend")]
    internal static partial NativeResult LayerSetBlend(DocumentHandle doc, int index, int blendMode);

    [LibraryImport(Library, EntryPoint = "prisma_layer_fill_rgba")]
    internal static partial NativeResult LayerFillRgba(DocumentHandle doc, int index, uint colorRgba);

    [LibraryImport(Library, EntryPoint = "prisma_layer_thumbnail")]
    internal static unsafe partial NativeResult LayerThumbnail(DocumentHandle doc, int index, int width,
        int height, byte* outRgba);

    [LibraryImport(Library, EntryPoint = "prisma_blend_mode_count")]
    internal static partial int BlendModeCount();

    [LibraryImport(Library, EntryPoint = "prisma_blend_mode_name")]
    internal static partial IntPtr BlendModeName(int blendMode);
}
