namespace Prisma.Engine.Models;

public sealed record LayerSnapshot(
    int Index,
    string Name,
    bool Visible,
    float Opacity,
    bool Clipped,
    int BlendMode,
    bool IsActive,
    LayerKind Kind,
    LayerSupport Support,
    string SupportNote,
    ulong Id = 0,
    ulong ParentId = 0,
    int Depth = 0,
    bool Expanded = true,
    bool CanClip = false,
    bool IsReference = false,
    bool IsLocked = false,
    bool IsAlphaLocked = false,
    bool CanMergeDown = false,
    bool HasMask = false,
    bool MaskEnabled = true,
    bool EditingMask = false)
{
    public bool IsFolder => Kind == LayerKind.Folder;
    public bool IsCorrection => Kind == LayerKind.Correction;
}
