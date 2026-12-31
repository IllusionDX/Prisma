namespace Prisma.Presentation.Dock;

/// <summary>
/// Immutable tree-based docking model ported cleanly from Prisma's original DockLayout.qml:
/// supports recursive horizontal/vertical splits, tabbed panel groups, floating palettes,
/// outer-edge docking, span memory across splitter drags, and automatic split normalization.
/// </summary>
public sealed class DockLayoutModel
{
    public const double MinSpan = 120.0;
    public const double MinFloatingWidth = 170.0;
    public const double MinFloatingHeight = 120.0;

    private readonly Dictionary<string, DockPanelDefinition> _definitions = new(StringComparer.Ordinal);
    private readonly List<FloatingPanelState> _floating = [];
    private DockNode? _root;

    public DockLayoutModel()
    {
        RegisterDefaults();
        _root = Normalize(CreateDefaultRoot());
    }

    public int Revision { get; private set; }
    public DockNode? Root => _root;
    public IReadOnlyList<FloatingPanelState> FloatingPanels => _floating;

    public IReadOnlyList<string> ToggleablePanelIds { get; } =
    [
        DockPanelIds.SubTools,
        DockPanelIds.ToolProperty,
        DockPanelIds.BrushSize,
        DockPanelIds.Navigator,
        DockPanelIds.Color,
        DockPanelIds.Layers
    ];

    public event Action? LayoutChanged;

    private void RegisterDefaults()
    {
        Register(new DockPanelDefinition(
            DockPanelIds.ToolStrip, "", Frameless: true, Closable: false, Dockable: false,
            Poppable: false, IsMainSurface: false, MinSize: 28, DefaultSize: 28));

        Register(new DockPanelDefinition(
            DockPanelIds.SubTools, "Sub Tool", MinSize: 84, DefaultSize: 118));

        Register(new DockPanelDefinition(
            DockPanelIds.ToolProperty, "Tool Property", MinSize: 140, DefaultSize: 260));

        Register(new DockPanelDefinition(
            DockPanelIds.BrushSize, "Brush Size", MinSize: 90, DefaultSize: 130));

        Register(new DockPanelDefinition(
            DockPanelIds.Canvas, "", Frameless: true, Closable: false, Dockable: false,
            Poppable: false, IsMainSurface: true, MinSize: 200, DefaultSize: 600));

        Register(new DockPanelDefinition(
            DockPanelIds.Navigator, "Navigator", MinSize: 120, DefaultSize: 154));

        Register(new DockPanelDefinition(
            DockPanelIds.Color, "Color Wheel", MinSize: 180, DefaultSize: 236));

        Register(new DockPanelDefinition(
            DockPanelIds.Layers, "Layer", MinSize: 140, DefaultSize: 260));
    }

    public void Register(DockPanelDefinition definition) =>
        _definitions[definition.Id] = definition;

    public DockPanelDefinition? GetDefinition(string id) =>
        _definitions.TryGetValue(id, out var def) ? def : null;

    public bool IsMainSurface(string id) =>
        GetDefinition(id)?.IsMainSurface == true;

    public static DockNode CreateDefaultRoot() =>
        new DockSplitNode(
            DockOrientation.Horizontal,
            [
                new DockGroupNode([DockPanelIds.ToolStrip], Size: 28, Min: 28),
                new DockSplitNode(
                    DockOrientation.Vertical,
                    [
                        new DockGroupNode([DockPanelIds.SubTools], Size: 118, Min: 84),
                        new DockGroupNode([DockPanelIds.ToolProperty], Fill: true, Min: 140),
                        new DockGroupNode([DockPanelIds.BrushSize], Size: 130, Min: 90)
                    ],
                    Size: 222,
                    Min: 160),
                new DockGroupNode([DockPanelIds.Canvas], Fill: true, Min: 200),
                new DockSplitNode(
                    DockOrientation.Vertical,
                    [
                        new DockGroupNode([DockPanelIds.Navigator], Size: 154, Min: 120),
                        new DockGroupNode([DockPanelIds.Color], Size: 236, Min: 180),
                        new DockGroupNode([DockPanelIds.Layers], Fill: true, Min: 140)
                    ],
                    Size: 226,
                    Min: 170)
            ]);

    // ---- Queries ----

    public IReadOnlyList<DockGroupNode> GetAllGroups()
    {
        var list = new List<DockGroupNode>();
        CollectGroups(_root, list);
        return list;
    }

    private static void CollectGroups(DockNode? node, List<DockGroupNode> output)
    {
        switch (node)
        {
            case DockGroupNode group:
                output.Add(group);
                break;
            case DockSplitNode split:
                foreach (var child in split.Children)
                    CollectGroups(child, output);
                break;
        }
    }

    public DockGroupNode? FindGroupOf(string panelId) =>
        FindGroupOf(_root, panelId);

    private static DockGroupNode? FindGroupOf(DockNode? node, string panelId)
    {
        switch (node)
        {
            case DockGroupNode group:
                return group.Panels.Contains(panelId, StringComparer.Ordinal) ? group : null;
            case DockSplitNode split:
                foreach (var child in split.Children)
                {
                    var found = FindGroupOf(child, panelId);
                    if (found is not null) return found;
                }
                return null;
            default:
                return null;
        }
    }

    public bool IsDocked(string panelId) => FindGroupOf(_root, panelId) is not null;

    public bool IsFloating(string panelId) =>
        _floating.Exists(f => string.Equals(f.Id, panelId, StringComparison.Ordinal));

    public bool IsPanelVisible(string panelId) => IsDocked(panelId) || IsFloating(panelId);

    public FloatingPanelState? GetFloatingPanel(string panelId) =>
        _floating.Find(f => string.Equals(f.Id, panelId, StringComparison.Ordinal));

    public DockNode? NodeAt(ReadOnlySpan<int> path)
    {
        DockNode? current = _root;
        foreach (int idx in path)
        {
            if (current is not DockSplitNode split || idx < 0 || idx >= split.Children.Count)
                return null;
            current = split.Children[idx];
        }
        return current;
    }

    // ---- Live-reflow preview helpers (pure / non-mutating) ----

    /// <summary>
    /// Returns a normalized copy of the docked tree with <paramref name="panelId"/> removed
    /// (used as the reflowed base layout while that panel is being dragged live).
    /// </summary>
    public DockNode? BuildTreeWithout(string panelId) =>
        Normalize(Without(_root, panelId));

    /// <summary>
    /// Returns a normalized preview tree with <see cref="DockPanelIds.DropPlaceholder"/> inserted
    /// at the requested dock location so neighboring panels physically reflow in real time.
    /// </summary>
    public DockNode? BuildPreviewTree(
        DockNode? baseTree,
        string anchorId,
        DockDropRelation relation,
        double span = 0.0,
        double limit = 0.0)
    {
        if (baseTree is null || relation is DockDropRelation.None or DockDropRelation.Center)
            return baseTree;

        if (!string.IsNullOrEmpty(anchorId))
        {
            if (FindGroupOf(baseTree, anchorId) is null)
                return baseTree;
            return Normalize(Insert(baseTree, anchorId, DockPanelIds.DropPlaceholder, relation, span, limit));
        }

        return Normalize(Surround(baseTree, DockPanelIds.DropPlaceholder, relation, span));
    }

    // ---- Normalization (split invariants) ----

    public bool HoldsMainSurface(DockNode? node)
    {
        switch (node)
        {
            case DockGroupNode group:
                foreach (var id in group.Panels)
                {
                    if (IsMainSurface(id)) return true;
                }
                return false;
            case DockSplitNode split:
                foreach (var child in split.Children)
                {
                    if (HoldsMainSurface(child)) return true;
                }
                return false;
            default:
                return false;
        }
    }

    public DockNode? Normalize(DockNode? node)
    {
        if (node is not DockSplitNode split)
            return node;

        var normalizedChildren = new DockNode[split.Children.Count];
        for (int i = 0; i < split.Children.Count; i++)
        {
            normalizedChildren[i] = Normalize(split.Children[i])!;
        }

        // Exactly one child claims the leftover space, prioritizing whichever subtree
        // holds the main canvas surface so a side panel can never swallow the workspace.
        int canvasIndex = -1;
        int firstFillIndex = -1;
        for (int i = 0; i < normalizedChildren.Length; i++)
        {
            if (canvasIndex < 0 && HoldsMainSurface(normalizedChildren[i]))
                canvasIndex = i;
            if (firstFillIndex < 0 && normalizedChildren[i].Fill)
                firstFillIndex = i;
        }

        int keeper = canvasIndex >= 0
            ? canvasIndex
            : (firstFillIndex >= 0 ? firstFillIndex : normalizedChildren.Length - 1);

        for (int i = 0; i < normalizedChildren.Length; i++)
        {
            var child = normalizedChildren[i];
            if (i == keeper)
            {
                if (!child.Fill || child.Size is not null)
                    normalizedChildren[i] = child.WithPlacement(null, true, child.Min);
            }
            else
            {
                double size = child.Size ?? DefaultSizeFor(child);
                if (child.Fill || child.Size is null)
                    normalizedChildren[i] = child.WithPlacement(size, false, child.Min);
            }
        }

        return split with { Children = normalizedChildren };
    }

    private double DefaultSizeFor(DockNode node)
    {
        if (node is DockGroupNode g && g.Panels.Count > 0 && GetDefinition(g.Panels[0]) is { } def)
            return def.DefaultSize;
        return 220.0;
    }

    // ---- Tree transforms ----

    private static DockNode? Without(DockNode? node, string panelId)
    {
        switch (node)
        {
            case null:
                return null;
            case DockGroupNode group:
            {
                int idx = IndexOf(group.Panels, panelId);
                if (idx < 0) return group;
                if (group.Panels.Count <= 1) return null;

                var remaining = new List<string>(group.Panels.Count - 1);
                for (int i = 0; i < group.Panels.Count; i++)
                {
                    if (i != idx) remaining.Add(group.Panels[i]);
                }

                int nextCurrent = Math.Clamp(group.Current, 0, remaining.Count - 1);
                return group with { Panels = remaining, Current = nextCurrent };
            }
            case DockSplitNode split:
            {
                var kept = new List<DockNode>(split.Children.Count);
                foreach (var child in split.Children)
                {
                    var rem = Without(child, panelId);
                    if (rem is not null) kept.Add(rem);
                }
                if (kept.Count == 0) return null;
                if (kept.Count == 1)
                {
                    // Survivor inherits the dead split's placement in its parent.
                    return kept[0].WithPlacement(split.Size, split.Fill, Math.Max(split.Min, kept[0].Min));
                }
                return split with { Children = kept };
            }
            default:
                return node;
        }
    }

    private DockNode? Insert(DockNode? node, string anchorId, string panelId, DockDropRelation relation,
                             double span, double limit)
    {
        switch (node)
        {
            case null:
                return null;
            case DockGroupNode group:
            {
                if (!group.Panels.Contains(anchorId, StringComparer.Ordinal))
                    return group;

                if (relation == DockDropRelation.Center)
                {
                    var panels = new List<string>(group.Panels.Count + 1);
                    panels.AddRange(group.Panels);
                    panels.Add(panelId);
                    return group with { Panels = panels, Current = panels.Count - 1 };
                }

                bool before = relation is DockDropRelation.Left or DockDropRelation.Top;
                bool horizontal = relation is DockDropRelation.Left or DockDropRelation.Right;
                double room = limit > 0 ? Math.Round(limit) : (group.Size ?? 400.0);
                double asked = span > 0 ? Math.Round(span) : Math.Round(room * 0.5);
                double maxAllowed = Math.Max(MinSpan, room - MinSpan);
                double fitted = Math.Clamp(asked, MinSpan, maxAllowed);

                double freshMin = GetDefinition(panelId)?.MinSize ?? MinSpan;
                var fresh = new DockGroupNode([panelId], Current: 0, Size: fitted, Fill: false, Min: freshMin);
                var existing = group with { Size = null, Fill = true };

                DockNode[] children = before ? [fresh, existing] : [existing, fresh];
                return new DockSplitNode(
                    horizontal ? DockOrientation.Horizontal : DockOrientation.Vertical,
                    children,
                    Size: group.Size,
                    Fill: group.Fill,
                    Min: group.Min);
            }
            case DockSplitNode split:
            {
                var updated = new DockNode[split.Children.Count];
                for (int i = 0; i < split.Children.Count; i++)
                {
                    updated[i] = Insert(split.Children[i], anchorId, panelId, relation, span, limit)!;
                }
                return split with { Children = updated };
            }
            default:
                return node;
        }
    }

    private DockNode Surround(DockNode tree, string panelId, DockDropRelation relation, double span)
    {
        bool before = relation is DockDropRelation.Left or DockDropRelation.Top;
        bool horizontal = relation is DockDropRelation.Left or DockDropRelation.Right;
        var kept = tree.WithPlacement(null, true, tree.Min);
        double asked = span > 0 ? Math.Round(span) : (horizontal ? 240.0 : 200.0);
        double minSize = GetDefinition(panelId)?.MinSize ?? MinSpan;
        var fresh = new DockGroupNode([panelId], Current: 0, Size: Math.Max(MinSpan, asked), Fill: false, Min: minSize);

        return new DockSplitNode(
            horizontal ? DockOrientation.Horizontal : DockOrientation.Vertical,
            before ? [fresh, kept] : [kept, fresh],
            Size: null,
            Fill: true,
            Min: 0.0);
    }

    private sealed record ImmediatePlacement(DockGroupNode? Leading, DockGroupNode? Trailing, bool Vertical);

    private static ImmediatePlacement? FindImmediatePlacement(DockNode? node, string panelId)
    {
        if (node is not DockSplitNode split)
            return null;

        for (int i = 0; i < split.Children.Count; i++)
        {
            var child = split.Children[i];
            if (child is DockGroupNode g && g.Panels.Count == 1 &&
                string.Equals(g.Panels[0], panelId, StringComparison.Ordinal))
            {
                var leading = i > 0 ? split.Children[i - 1] as DockGroupNode : null;
                var trailing = i + 1 < split.Children.Count ? split.Children[i + 1] as DockGroupNode : null;
                return new ImmediatePlacement(leading, trailing, split.Orientation == DockOrientation.Vertical);
            }

            var deeper = FindImmediatePlacement(child, panelId);
            if (deeper is not null)
                return deeper;
        }

        return null;
    }

    private bool IsSameSlot(string panelId, string anchorId, DockDropRelation relation)
    {
        if (relation == DockDropRelation.Center)
            return false;

        var placement = FindImmediatePlacement(_root, panelId);
        var anchorGroup = FindGroupOf(_root, anchorId);
        if (placement is null || anchorGroup is null)
            return false;

        bool after = relation == (placement.Vertical ? DockDropRelation.Bottom : DockDropRelation.Right);
        return ReferenceEquals(after ? placement.Leading : placement.Trailing, anchorGroup);
    }

    private bool IsAlreadyOnOuterEdge(string panelId, DockDropRelation relation)
    {
        if (_root is not DockSplitNode split || split.Children.Count != 2)
            return false;

        for (int i = 0; i < split.Children.Count; i++)
        {
            if (split.Children[i] is not DockGroupNode g || g.Panels.Count != 1 ||
                !string.Equals(g.Panels[0], panelId, StringComparison.Ordinal))
                continue;

            var actual = split.Orientation == DockOrientation.Vertical
                ? (i == 0 ? DockDropRelation.Top : DockDropRelation.Bottom)
                : (i == 0 ? DockDropRelation.Left : DockDropRelation.Right);
            return actual == relation;
        }

        return false;
    }

    // ---- Public mutations ----

    public bool DockPanel(string panelId, string anchorId, DockDropRelation relation,
                          double span = 0.0, double limit = 0.0)
    {
        if (relation == DockDropRelation.None || string.IsNullOrEmpty(panelId) || string.IsNullOrEmpty(anchorId))
            return false;
        if (string.Equals(panelId, anchorId, StringComparison.Ordinal))
            return false;
        if (IsSameSlot(panelId, anchorId, relation))
            return false;

        var tree = IsDocked(panelId) ? Without(_root, panelId) : _root;
        if (tree is null || FindGroupOf(tree, anchorId) is null)
            return false;

        _root = Normalize(Insert(tree, anchorId, panelId, relation, span, limit));
        RemoveFloating(panelId);
        BumpRevision();
        return true;
    }

    public bool DockAtEdge(string panelId, DockDropRelation relation, double span = 0.0)
    {
        if (relation is not (DockDropRelation.Left or DockDropRelation.Right or DockDropRelation.Top or DockDropRelation.Bottom))
            return false;
        if (IsAlreadyOnOuterEdge(panelId, relation))
            return false;

        var tree = IsDocked(panelId) ? Without(_root, panelId) : _root;
        if (tree is null)
            return false;

        _root = Normalize(Surround(tree, panelId, relation, span));
        RemoveFloating(panelId);
        BumpRevision();
        return true;
    }

    public bool FloatPanel(string panelId, double x, double y, double width, double height)
    {
        var def = GetDefinition(panelId);
        if (def is { Poppable: false })
            return false;

        _root = Normalize(Without(_root, panelId));
        RemoveFloating(panelId);
        _floating.Add(new FloatingPanelState(
            panelId,
            Math.Max(0, Math.Round(x)),
            Math.Max(0, Math.Round(y)),
            Math.Max(MinFloatingWidth, Math.Round(width > 0 ? width : 260)),
            Math.Max(MinFloatingHeight, Math.Round(height > 0 ? height : 260))));
        BumpRevision();
        return true;
    }

    public void MoveFloatingPanel(string panelId, double x, double y)
    {
        int idx = _floating.FindIndex(f => string.Equals(f.Id, panelId, StringComparison.Ordinal));
        if (idx < 0) return;
        var cur = _floating[idx];
        _floating[idx] = cur with { X = Math.Max(0, Math.Round(x)), Y = Math.Max(0, Math.Round(y)) };
    }

    public void ResizeFloatingPanel(string panelId, double x, double y, double width, double height)
    {
        int idx = _floating.FindIndex(f => string.Equals(f.Id, panelId, StringComparison.Ordinal));
        if (idx < 0) return;
        _floating[idx] = new FloatingPanelState(
            panelId,
            Math.Max(0, Math.Round(x)),
            Math.Max(0, Math.Round(y)),
            Math.Max(MinFloatingWidth, Math.Round(width)),
            Math.Max(MinFloatingHeight, Math.Round(height)));
    }

    public bool HidePanel(string panelId)
    {
        var def = GetDefinition(panelId);
        if (def is { Closable: false })
            return false;
        if (!IsPanelVisible(panelId))
            return false;

        _root = Normalize(Without(_root, panelId));
        RemoveFloating(panelId);
        BumpRevision();
        return true;
    }

    public bool ShowPanel(string panelId)
    {
        if (IsPanelVisible(panelId))
            return false;

        var (anchor, relation) = NaturalPlacementFor(panelId);
        if (string.IsNullOrEmpty(anchor))
            return false;

        double defaultSpan = GetDefinition(panelId)?.DefaultSize ?? 220.0;
        _root = Normalize(Insert(_root, anchor, panelId, relation, defaultSpan, limit: 0));
        BumpRevision();
        return true;
    }

    public bool TogglePanel(string panelId) =>
        IsPanelVisible(panelId) ? HidePanel(panelId) : ShowPanel(panelId);

    public bool RedockPanel(string panelId)
    {
        if (!IsFloating(panelId))
            return false;

        RemoveFloating(panelId);
        var (anchor, relation) = NaturalPlacementFor(panelId);
        if (string.IsNullOrEmpty(anchor))
            return false;

        double defaultSpan = GetDefinition(panelId)?.DefaultSize ?? 220.0;
        _root = Normalize(Insert(_root, anchor, panelId, relation, defaultSpan, limit: 0));
        BumpRevision();
        return true;
    }

    public bool SelectTab(string anchorId, int tabIndex)
    {
        if (FindGroupOf(_root, anchorId) is not { } grp)
            return false;

        int clamped = Math.Clamp(tabIndex, 0, Math.Max(0, grp.Panels.Count - 1));
        if (grp.Current == clamped)
            return false;

        _root = WithCurrent(_root, anchorId, clamped);
        BumpRevision();
        return true;
    }

    /// <summary>
    /// Records the user's real pixel span after dragging a GridSplitter without triggering
    /// a layout rebuild, so subsequent dock drops preserve the user's customized widths/heights.
    /// </summary>
    public void NoteSpan(ReadOnlySpan<int> path, double value)
    {
        double rounded = Math.Round(value);
        if (rounded < 20.0) return;

        var target = NodeAt(path);
        if (target is null || target.Fill) return;
        if (target.Size is double existing && Math.Abs(existing - rounded) < 1.0) return;

        _root = ReplaceSizeAt(_root, path, rounded);
    }

    public void Reset()
    {
        _floating.Clear();
        _root = Normalize(CreateDefaultRoot());
        BumpRevision();
    }

    // ---- Internal helpers ----

    private (string Anchor, DockDropRelation Relation) NaturalPlacementFor(string panelId)
    {
        string main = FindMainSurfaceAnchor();
        string first = FirstDockablePanel();

        return panelId switch
        {
            DockPanelIds.SubTools when IsDocked(DockPanelIds.ToolProperty) => (DockPanelIds.ToolProperty, DockDropRelation.Top),
            DockPanelIds.SubTools when IsDocked(DockPanelIds.BrushSize) => (DockPanelIds.BrushSize, DockDropRelation.Top),
            DockPanelIds.SubTools when !string.IsNullOrEmpty(main) => (main, DockDropRelation.Left),

            DockPanelIds.ToolProperty when IsDocked(DockPanelIds.SubTools) => (DockPanelIds.SubTools, DockDropRelation.Bottom),
            DockPanelIds.ToolProperty when IsDocked(DockPanelIds.BrushSize) => (DockPanelIds.BrushSize, DockDropRelation.Top),
            DockPanelIds.ToolProperty when !string.IsNullOrEmpty(main) => (main, DockDropRelation.Left),

            DockPanelIds.BrushSize when IsDocked(DockPanelIds.ToolProperty) => (DockPanelIds.ToolProperty, DockDropRelation.Bottom),
            DockPanelIds.BrushSize when IsDocked(DockPanelIds.SubTools) => (DockPanelIds.SubTools, DockDropRelation.Bottom),
            DockPanelIds.BrushSize when !string.IsNullOrEmpty(main) => (main, DockDropRelation.Left),

            DockPanelIds.Navigator when IsDocked(DockPanelIds.Color) => (DockPanelIds.Color, DockDropRelation.Top),
            DockPanelIds.Navigator when IsDocked(DockPanelIds.Layers) => (DockPanelIds.Layers, DockDropRelation.Top),
            DockPanelIds.Navigator when !string.IsNullOrEmpty(main) => (main, DockDropRelation.Right),

            DockPanelIds.Color when IsDocked(DockPanelIds.Navigator) => (DockPanelIds.Navigator, DockDropRelation.Bottom),
            DockPanelIds.Color when IsDocked(DockPanelIds.Layers) => (DockPanelIds.Layers, DockDropRelation.Top),
            DockPanelIds.Color when !string.IsNullOrEmpty(main) => (main, DockDropRelation.Right),

            DockPanelIds.Layers when IsDocked(DockPanelIds.Color) => (DockPanelIds.Color, DockDropRelation.Bottom),
            DockPanelIds.Layers when IsDocked(DockPanelIds.Navigator) => (DockPanelIds.Navigator, DockDropRelation.Bottom),
            DockPanelIds.Layers when !string.IsNullOrEmpty(main) => (main, DockDropRelation.Right),

            _ => (!string.IsNullOrEmpty(first) ? first : main, DockDropRelation.Right)
        };
    }

    private string FindMainSurfaceAnchor()
    {
        foreach (var g in GetAllGroups())
        {
            foreach (var id in g.Panels)
            {
                if (IsMainSurface(id)) return id;
            }
        }
        return string.Empty;
    }

    private string FirstDockablePanel()
    {
        foreach (var g in GetAllGroups())
        {
            foreach (var id in g.Panels)
            {
                if (GetDefinition(id)?.Dockable == true) return id;
            }
        }
        return string.Empty;
    }

    private static DockNode? WithCurrent(DockNode? node, string anchorId, int current)
    {
        switch (node)
        {
            case DockGroupNode g:
                return g.Panels.Contains(anchorId, StringComparer.Ordinal)
                    ? g with { Current = Math.Clamp(current, 0, Math.Max(0, g.Panels.Count - 1)) }
                    : g;
            case DockSplitNode s:
            {
                var updated = new DockNode[s.Children.Count];
                for (int i = 0; i < s.Children.Count; i++)
                    updated[i] = WithCurrent(s.Children[i], anchorId, current)!;
                return s with { Children = updated };
            }
            default:
                return node;
        }
    }

    private static DockNode? ReplaceSizeAt(DockNode? node, ReadOnlySpan<int> path, double newSize)
    {
        if (node is null) return null;
        if (path.IsEmpty)
            return node.Fill ? node : node.WithPlacement(newSize, false, node.Min);

        if (node is not DockSplitNode split)
            return node;

        int idx = path[0];
        if (idx < 0 || idx >= split.Children.Count)
            return node;

        var children = new DockNode[split.Children.Count];
        for (int i = 0; i < split.Children.Count; i++)
        {
            children[i] = i == idx
                ? ReplaceSizeAt(split.Children[i], path[1..], newSize)!
                : split.Children[i];
        }
        return split with { Children = children };
    }

    private void RemoveFloating(string panelId) =>
        _floating.RemoveAll(f => string.Equals(f.Id, panelId, StringComparison.Ordinal));

    private static int IndexOf(IReadOnlyList<string> list, string target)
    {
        for (int i = 0; i < list.Count; i++)
        {
            if (string.Equals(list[i], target, StringComparison.Ordinal))
                return i;
        }
        return -1;
    }

    private void BumpRevision()
    {
        Revision++;
        LayoutChanged?.Invoke();
    }
}
