using System.Collections.ObjectModel;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using Prisma.Application.Actions;
using Prisma.Application.Ports;
using Prisma.Application.Settings;
using Prisma.Application.Tools;
using Prisma.Application.Viewport;
using Prisma.Engine;
using Prisma.Engine.Interop;
using Prisma.Engine.Models;
using Prisma.Presentation.Dock;

namespace Prisma.Presentation.ViewModels;

public sealed partial class WorkspaceViewModel : ObservableObject, IDisposable
{
    private PrismaEngine _engine;
    private readonly PrismaEngine _initialEngine;
    private readonly IDocumentPersistence _persistence;
    private readonly IFileDialogService _dialogs;
    private readonly IUserPromptService _prompts;
    private readonly IRecentFiles _recent;
    private AppSettings? _lastSettings;
    private int _untitledCounter = 1;

    // What the export dialog opens on: the engine's defaults, replaced by what the last dialog
    // was set to while "Remember these options" was on.
    private ImageExportOptions _exportOptions = DocumentExporter.DefaultOptions();
    private bool _rememberExportOptions = true;

    private bool _strokeActive;
    private bool _strokeReleased;

    public bool IsStrokeInFlight => _strokeActive || _strokeReleased;
    public (double X, double Y)? LastStrokeEndDoc { get; private set; }

    public PrismaEngine Engine => _engine;
    public ObservableCollection<DocumentTabViewModel> Tabs { get; } = [];
    [ObservableProperty] private DocumentTabViewModel? _activeTab;
    public bool HasOpenDocument => ActiveTab is not null;
    public ViewportState Viewport { get; } = new();

    partial void OnActiveTabChanged(DocumentTabViewModel? value) =>
        OnPropertyChanged(nameof(HasOpenDocument));
    public ActionRegistry Actions { get; } = new();
    public ColorViewModel Color { get; } = new();
    public BrushViewModel Brush { get; }
    public LayersViewModel Layers { get; }
    public StatusViewModel Status { get; } = new();
    public DockLayoutModel Dock { get; } = new();

    public bool IsSubToolsVisible => Dock.IsPanelVisible(DockPanelIds.SubTools);
    public bool IsToolPropertyVisible => Dock.IsPanelVisible(DockPanelIds.ToolProperty);
    public bool IsBrushSizeVisible => Dock.IsPanelVisible(DockPanelIds.BrushSize);
    public bool IsNavigatorVisible => Dock.IsPanelVisible(DockPanelIds.Navigator);
    public bool IsColorVisible => Dock.IsPanelVisible(DockPanelIds.Color);
    public bool IsLayersVisible => Dock.IsPanelVisible(DockPanelIds.Layers);

    [ObservableProperty] private ToolKind _activeTool = ToolKind.Pen;
    [ObservableProperty] private bool _isEraserMode;
    [ObservableProperty] private bool _isAirbrushActive;
    [ObservableProperty] private SelectionOp _defaultSelectionOp = SelectionOp.Replace;
    [ObservableProperty] private int _wandTolerance = 32;
    [ObservableProperty] private bool _wandSampleAllLayers = true;
    [ObservableProperty] private int _selectionExpandPx = 2;
    [ObservableProperty] private int _selectionFeatherPx = 4;
    [ObservableProperty] private LiquifyMode _liquifyMode = LiquifyMode.Push;
    [ObservableProperty] private double _liquifySize = 120.0;
    [ObservableProperty] private double _liquifyStrength = 60.0;
    [ObservableProperty] private double _liquifyHardness = 35.0;
    [ObservableProperty] private bool _liquifyPressureStrength = true;
    [ObservableProperty] private bool _liquifyMultiLayer = true;
    [ObservableProperty] private bool _magicFillEraseMode;
    [ObservableProperty] private MagicFillLinesSource _magicFillLinesFrom = MagicFillLinesSource.Auto;
    [ObservableProperty] private bool _magicFillUnderLines = true;
    [ObservableProperty] private double _magicFillSize = 60.0;
    [ObservableProperty] private bool _magicFillPressureSize = true;
    [ObservableProperty] private int _magicFillTolerance = 64;
    [ObservableProperty] private int _magicFillGapClosing = 2;
    [ObservableProperty] private bool _isTransformActive;
    [ObservableProperty] private FreeTransformMode _transformMode = FreeTransformMode.FreeTransform;
    [ObservableProperty] private TransformInterpolation _transformInterpolation = TransformInterpolation.Bilinear;
    [ObservableProperty] private double _transformAngleDegrees;
    [ObservableProperty] private string _transformInfoText = string.Empty;
    [ObservableProperty] private RasterBackendKind _rasterBackend = RasterBackendKind.Auto;
    [ObservableProperty] private bool _canUndo;
    [ObservableProperty] private bool _canRedo;
    [ObservableProperty] private double _viewZoomSliderValue = 0.52;
    [ObservableProperty] private string _viewZoomPercentText = "100.0";
    [ObservableProperty] private double _viewRotationDegrees;
    [ObservableProperty] private string _viewRotationText = "0.0";
    [ObservableProperty] private bool _isViewFlippedHorizontal;
    [ObservableProperty] private bool _isViewFlippedVertical;

    // The file the document has of its own: a .prisma document or the picture it was opened
    // from. A document opened from a .clip has none - this build cannot write .clip back - so
    // Save asks for a name the first time.
    [ObservableProperty] private string? _documentPath;
    // What the tab and the window title show: the file's own name, or "Untitled".
    [ObservableProperty] private string _documentName = "Untitled";
    [ObservableProperty] private bool _showStatusBar = true;

    // The files the File menu remembers, most recent first.
    public ObservableCollection<RecentFile> RecentFiles { get; } = [];
    public bool HasDocumentPath => DocumentPath is not null;
    public bool HasRecentFiles => RecentFiles.Count > 0;
    public bool IsModified => _engine.IsModified;

    public bool IsPenTool => ActiveTool == ToolKind.Pen;
    public bool IsPencilTool => ActiveTool == ToolKind.Pencil;
    public bool IsBrushTool => ActiveTool == ToolKind.Brush;
    public bool IsEraserTool => ActiveTool == ToolKind.Eraser;
    public bool IsUnifiedBrushActive => IsStrokeTool && !IsEraserMode && ActiveTool != ToolKind.Eraser;
    public bool IsAirbrushToolActive => IsStrokeTool && !IsEraserMode && IsAirbrushActive && ActiveTool != ToolKind.Eraser;
    public bool IsEraserToolActive => (IsStrokeTool && IsEraserMode) || ActiveTool == ToolKind.Eraser;
    public bool IsFillTool => ActiveTool == ToolKind.Fill;
    public bool IsGradientTool => ActiveTool == ToolKind.Gradient;
    public bool IsEyedropperTool => ActiveTool == ToolKind.Eyedropper;
    public bool IsHandTool => ActiveTool == ToolKind.Hand;
    public bool IsSelectRectTool => ActiveTool == ToolKind.SelectRect;
    public bool IsSelectLassoTool => ActiveTool == ToolKind.SelectLasso;
    public bool IsSelectWandTool => ActiveTool == ToolKind.SelectWand;
    public bool IsSelectionTool => ActiveTool is ToolKind.SelectRect or ToolKind.SelectLasso or ToolKind.SelectWand;
    public bool IsLiquifyTool => ActiveTool == ToolKind.Liquify;
    public bool IsMagicFillTool => ActiveTool == ToolKind.MagicFill;
    public bool IsMagicFillPaintMode => !MagicFillEraseMode;
    public bool IsMagicFillEraseMode => MagicFillEraseMode;
    public bool IsMagicFillLinesAuto => MagicFillLinesFrom == MagicFillLinesSource.Auto;
    public bool IsMagicFillLinesRef => MagicFillLinesFrom == MagicFillLinesSource.Reference;
    public bool IsMagicFillLinesAll => MagicFillLinesFrom == MagicFillLinesSource.AllLayers;
    public bool IsMagicFillLinesAbove => MagicFillLinesFrom == MagicFillLinesSource.LayerAbove;
    public bool IsLiquifyPush => LiquifyMode == LiquifyMode.Push;
    public bool IsLiquifyExpand => LiquifyMode == LiquifyMode.Expand;
    public bool IsLiquifyPinch => LiquifyMode == LiquifyMode.Pinch;
    public bool IsLiquifyTwirlCW => LiquifyMode == LiquifyMode.TwirlCW;
    public bool IsLiquifyTwirlCCW => LiquifyMode == LiquifyMode.TwirlCCW;
    public bool IsLiquifyReconstruct => LiquifyMode == LiquifyMode.Reconstruct;
    public bool HasSelection => _engine.Selection.HasSelection;
    public bool IsSelectionOpReplace => DefaultSelectionOp == SelectionOp.Replace;
    public bool IsSelectionOpAdd => DefaultSelectionOp == SelectionOp.Add;
    public bool IsSelectionOpSubtract => DefaultSelectionOp == SelectionOp.Subtract;
    public bool IsSelectionOpIntersect => DefaultSelectionOp == SelectionOp.Intersect;
    public bool IsStrokeTool => ActiveTool is ToolKind.Pen or ToolKind.Pencil or ToolKind.Brush or ToolKind.Eraser;
    public bool HasSubTools => Brush.CurrentSubTools.Count > 0;

    public bool IsNotTransformActive => !IsTransformActive;
    public bool IsTransformFree => TransformMode == FreeTransformMode.FreeTransform;
    public bool IsTransformScaleRotate => TransformMode == FreeTransformMode.ScaleRotate;
    public bool IsTransformSkew => TransformMode == FreeTransformMode.Skew;
    public bool IsTransformPerspective => TransformMode == FreeTransformMode.Perspective;
    public bool IsTransformBilinear => TransformInterpolation == TransformInterpolation.Bilinear;
    public bool IsTransformBicubic => TransformInterpolation == TransformInterpolation.Bicubic;
    public bool IsTransformNearest => TransformInterpolation == TransformInterpolation.Nearest;

    public float[] TransformQuad { get; } = new float[8];
    public float TransformPivotX { get; set; }
    public float TransformPivotY { get; set; }
    public int TransformHoverHandle { get; set; } = -1;
    public PixelRect TransformSourceBounds { get; private set; }

    public string ActiveToolTitle => IsTransformActive
        ? (TransformMode switch
        {
            FreeTransformMode.ScaleRotate => "Scale / Rotate",
            FreeTransformMode.Skew => "Skew",
            FreeTransformMode.Perspective => "Perspective",
            _ => "Free Transform"
        })
        : ActiveTool switch
    {
        ToolKind.Pen or ToolKind.Pencil or ToolKind.Brush =>
            IsEraserMode ? "Eraser" : (IsAirbrushActive ? "Airbrush" : "Brush"),
        ToolKind.Eraser => "Eraser",
        ToolKind.Fill => "Fill",
        ToolKind.Gradient => "Gradient",
        ToolKind.Eyedropper => "Eyedropper",
        ToolKind.Hand => "Hand",
        ToolKind.SelectRect => "Rectangle Select",
        ToolKind.SelectLasso => "Lasso Select",
        ToolKind.SelectWand => "Magic Wand",
        ToolKind.Liquify => "Liquify",
        ToolKind.MagicFill => "Magic Fill Brush",
        _ => "Tool"
    };

    public event Action<IReadOnlyList<PixelRect>>? DirtyRectsAvailable;
    public event Action? GpuPresentRequested;
    public event Action? FullRefreshRequested;
    public event Action? ViewportFitRequested;
    public event Action? ViewportChanged;
    public event Action? ExitRequested;
    public event Action? PreferencesRequested;
    public event Action? ImportSutRequested;
    public event Action? ImageResolutionRequested;
    public event Action? CanvasSizeRequested;
    public event Action? GaussianBlurRequested;
    public event Action<CorrectionKind>? NewCorrectionLayerRequested;
    public event Action<int>? EditCorrectionLayerRequested;
    public event Action? ActiveEngineChanged;

    /// <summary>
    /// True when the active canvas presenter composites straight to a shared GPU surface
    /// in VRAM, skipping per-frame CPU dirty-rect readbacks.
    /// </summary>
    public bool DirectGpuPresentActive { get; set; }

    public WorkspaceViewModel(
        PrismaEngine engine,
        IDocumentPersistence persistence,
        IFileDialogService dialogs,
        IUserPromptService prompts,
        IRecentFiles recent,
        IPresetStore presets,
        IBrushLibraryStore? brushLibrary = null)
    {
        _engine = engine;
        _initialEngine = engine;
        _persistence = persistence;
        _dialogs = dialogs;
        _prompts = prompts;
        _recent = recent;

        var initialTab = new DocumentTabViewModel(engine, "Untitled", null, SwitchToTab, CloseTabAsync)
        {
            IsActive = true
        };
        Tabs.Add(initialTab);
        _activeTab = initialTab;

        Brush = new BrushViewModel(presets, brushLibrary);
        Brush.BrushPicked += OnBrushPickedFromPanel;
        Layers = new LayersViewModel(engine);
        Layers.LayersChanged += OnDocumentStateChanged;
        Layers.EditCorrectionLayerRequested += idx => EditCorrectionLayerRequested?.Invoke(idx);
        Color.PropertyChanged += (_, e) =>
        {
            if (GradientUseFgBg &&
                e.PropertyName is nameof(ColorViewModel.ActiveColor) or nameof(ColorViewModel.BackgroundColor))
            {
                SyncFgBgGradientStops();
            }
        };
        InitDefaultGradientStops();
        Dock.LayoutChanged += OnDockLayoutChanged;
        Brush.SwitchToTool(ActiveTool);

        ReloadRecentFiles();
        RegisterDefaultActions();
        SyncRasterBackendStatus();
        RefreshStatusAndHistory();
    }

    private void RegisterDefaultActions()
    {
        // File
        Actions.Register("file.new", "File", "New Document", "Ctrl+N", () => NewDocumentCommand.Execute(null));
        Actions.Register("file.open", "File", "Open...", "Ctrl+O", () => OpenCommand.Execute(null));
        Actions.Register("file.save", "File", "Save", "Ctrl+S", () => SaveCommand.Execute(null));
        Actions.Register("file.save_as", "File", "Save As...", "Ctrl+Shift+S", () => SaveAsCommand.Execute(null));
        Actions.Register("file.export", "File", "Export...", "Ctrl+Shift+E", () => ExportCommand.Execute(null));
        Actions.Register("file.close_tab", "File", "Close Tab", "Ctrl+W", () => CloseActiveTabCommand.Execute(null));
        Actions.Register("file.exit", "File", "Exit", "Ctrl+Q", () => ExitCommand.Execute(null));
        Actions.Register("window.next_tab", "Window", "Next Document Tab", "Ctrl+Tab", NextTab);
        Actions.Register("window.prev_tab", "Window", "Previous Document Tab", "Ctrl+Shift+Tab", PreviousTab);

        // Edit
        Actions.Register("edit.undo", "Edit", "Undo", "Ctrl+Z", Undo);
        Actions.Register("edit.redo", "Edit", "Redo", "Ctrl+Y", Redo);
        Actions.Register("edit.redo_alt", "Edit", "Redo (Alt)", "Ctrl+Shift+Z", Redo);
        Actions.Register("edit.free_transform", "Edit", "Free Transform", "Ctrl+T", BeginFreeTransform);
        Actions.Register("edit.copy", "Edit", "Copy", "Ctrl+C", CopySelection);
        Actions.Register("edit.cut", "Edit", "Cut", "Ctrl+X", CutSelection);
        Actions.Register("edit.paste", "Edit", "Paste to New Layer", "Ctrl+V", PasteSelection);
        Actions.Register("edit.clear", "Edit", "Clear Layer / Selection", "Delete", ClearActiveLayer);
        Actions.Register("edit.fill_selection", "Edit", "Fill Selection", "Alt+Back", FillSelection);
        Actions.Register("edit.image_resolution", "Edit", "Change Image Resolution...", null, OpenImageResolution);
        Actions.Register("edit.canvas_size", "Edit", "Change Canvas Size...", null, OpenCanvasSize);
        Actions.Register("edit.crop", "Edit", "Crop to Selection", null, CropToSelection);
        Actions.Register("edit.rotate_canvas_90_cw", "Edit", "Rotate Canvas 90° CW", null, RotateCanvas90Cw);
        Actions.Register("edit.rotate_canvas_180", "Edit", "Rotate Canvas 180°", null, RotateCanvas180);
        Actions.Register("edit.rotate_canvas_90_ccw", "Edit", "Rotate Canvas 90° CCW", null, RotateCanvas90Ccw);
        Actions.Register("edit.flip_canvas_horizontal", "Edit", "Flip Canvas Horizontal", null, FlipCanvasHorizontal);
        Actions.Register("edit.flip_canvas_vertical", "Edit", "Flip Canvas Vertical", null, FlipCanvasVertical);
        Actions.Register("edit.preferences", "Edit", "Preferences...", "Ctrl+OemComma", OpenPreferences);

        // Select
        Actions.Register("select.all", "Select", "Select All", "Ctrl+A", SelectAll);
        Actions.Register("select.deselect", "Select", "Deselect", "Ctrl+D", Deselect);
        Actions.Register("select.invert", "Select", "Invert Selection", "Ctrl+Shift+I", InvertSelection);

        // Layer
        Actions.Register("layer.duplicate", "Layer", "Duplicate Layer", "Ctrl+J", Layers.DuplicateActiveLayer);
        Actions.Register("layer.merge_down", "Layer", "Merge Down", "Ctrl+E", Layers.MergeDownActiveLayer);
        Actions.Register("layer.merge_visible", "Layer", "Merge Visible", null, Layers.MergeVisibleLayers);
        Actions.Register("layer.flatten", "Layer", "Flatten Image", null, Layers.FlattenImage);
        Actions.Register("layer.toggle_lock", "Layer", "Lock / Unlock Layer", null, Layers.ToggleLockActiveLayer);
        Actions.Register("layer.toggle_alpha_lock", "Layer", "Lock Transparent Pixels", null, Layers.ToggleAlphaLockActiveLayer);
        Actions.Register("layer.new_correction_hsl", "Layer", "New Hue/Saturation/Luminosity Layer", "Ctrl+U", NewCorrectionHueSat);
        Actions.Register("layer.new_correction_bc", "Layer", "New Brightness/Contrast Layer", null, NewCorrectionBrightnessContrast);
        Actions.Register("layer.new_correction_levels", "Layer", "New Level Correction Layer", null, NewCorrectionLevels);
        Actions.Register("layer.new_correction_invert", "Layer", "New Reverse Gradient Layer", null, NewCorrectionInvert);
        Actions.Register("filter.gaussian_blur", "Filter", "Gaussian Blur...", null, OpenGaussianBlur);
        Actions.Register("layer.toggle_reference", "Layer", "Toggle Reference Layer", null, Layers.ToggleReferenceActiveLayer);
        Actions.Register("layer.toggle_clip", "Layer", "Clip to Layer Below", null, Layers.ToggleClipActiveLayer);
        Actions.Register("layer.create_mask", "Layer", "Create Layer Mask", null, Layers.CreateMaskActiveLayer);
        Actions.Register("layer.apply_mask", "Layer", "Apply Layer Mask", null, Layers.ApplyMaskActiveLayer);
        Actions.Register("layer.delete_mask", "Layer", "Delete Layer Mask", null, Layers.DeleteMaskActiveLayer);
        Actions.Register("layer.invert_mask", "Layer", "Invert Layer Mask", null, Layers.InvertMaskActiveLayer);
        Actions.Register("layer.toggle_mask_enabled", "Layer", "Enable / Disable Layer Mask", null, Layers.ToggleMaskEnabledActiveLayer);

        // View (Zoom / Rotate / Flip — CSP style)
        Actions.Register("view.zoom_in", "View", "Zoom In", "Ctrl+OemPlus", ZoomIn);
        Actions.Register("view.zoom_in_num", "View", "Zoom In (Numpad)", "Ctrl+Add", ZoomIn);
        Actions.Register("view.zoom_out", "View", "Zoom Out", "Ctrl+OemMinus", ZoomOut);
        Actions.Register("view.zoom_out_num", "View", "Zoom Out (Numpad)", "Ctrl+Subtract", ZoomOut);
        Actions.Register("view.fit", "View", "Fit to Window", "Ctrl+D0", RequestFitToView);
        Actions.Register("view.fit_num", "View", "Fit to Window (Numpad)", "Ctrl+NumPad0", RequestFitToView);
        Actions.Register("view.actual_size", "View", "Actual Size (100%)", "Ctrl+D1", ZoomActualSize);
        Actions.Register("view.actual_size_alt", "View", "Actual Size (100% CSP)", "Ctrl+Alt+D0", ZoomActualSize);
        Actions.Register("view.zoom_200", "View", "Zoom 200%", null, Zoom200);
        Actions.Register("view.reset_display", "View", "Reset Display", "Ctrl+Shift+D0", ResetDisplay);
        Actions.Register("view.rotate_left", "View", "Rotate View Left (-15°)", "OemMinus", RotateViewLeft);
        Actions.Register("view.rotate_right", "View", "Rotate View Right (+15°)", "OemPlus", RotateViewRight);
        Actions.Register("view.rotate_90", "View", "Rotate View 90°", null, RotateView90);
        Actions.Register("view.rotate_180", "View", "Rotate View 180°", null, RotateView180);
        Actions.Register("view.rotate_270", "View", "Rotate View 270°", null, RotateView270);
        Actions.Register("view.reset_rotation", "View", "Reset Rotation", null, ResetViewRotation);
        Actions.Register("view.reset_rotation_flip", "View", "Reset Rotation / Flip", null, ResetViewRotationAndFlip);
        Actions.Register("view.flip_horizontal", "View", "Flip View Horizontal", "Shift+H", ToggleViewFlipHorizontal);
        Actions.Register("view.flip_vertical", "View", "Flip View Vertical", "Shift+V", ToggleViewFlipVertical);

        // Tools
        Actions.Register("tool.brush", "Tools", "Brush", "B", ActivateBrushTool);
        Actions.Register("tool.eraser", "Tools", "Eraser Mode Toggle", "E", ToggleEraserMode);
        Actions.Register("tool.fill", "Tools", "Fill", "G", () => SelectTool(ToolKind.Fill));
        Actions.Register("tool.gradient", "Tools", "Gradient", "Shift+G", () => SelectTool(ToolKind.Gradient));
        Actions.Register("tool.magic_fill", "Tools", "Magic Fill Brush", "W", () => SelectTool(ToolKind.MagicFill));
        Actions.Register("tool.eyedropper", "Tools", "Eyedropper", "I", () => SelectTool(ToolKind.Eyedropper));
        Actions.Register("tool.hand", "Tools", "Hand / Pan", "H", () => SelectTool(ToolKind.Hand));
        Actions.Register("tool.select_rect", "Tools", "Rectangle Select", "M", () => SelectTool(ToolKind.SelectRect));
        Actions.Register("tool.select_lasso", "Tools", "Lasso Select", "L", () => SelectTool(ToolKind.SelectLasso));
        Actions.Register("tool.select_wand", "Tools", "Magic Wand", "Shift+W", () => SelectTool(ToolKind.SelectWand));
        Actions.Register("tool.liquify", "Tools", "Liquify", "J", () => SelectTool(ToolKind.Liquify));

        // Color & Brush size
        Actions.Register("color.swap", "Color", "Swap Foreground / Background", "X", Color.SwapColors);
        Actions.Register("color.reset", "Color", "Reset Default Colors", "D", Color.ResetColors);
        Actions.Register("brush.size_down", "Brush", "Decrease Tool Size", "OemOpenBrackets", DecreaseActiveToolSize);
        Actions.Register("brush.size_up", "Brush", "Increase Tool Size", "OemCloseBrackets", IncreaseActiveToolSize);
    }

    public void DecreaseActiveToolSize()
    {
        if (IsLiquifyTool)
            LiquifySize = Math.Max(10.0, Math.Round(LiquifySize * 0.85));
        else if (IsMagicFillTool)
            MagicFillSize = Math.Max(4.0, Math.Round(MagicFillSize * 0.85));
        else
            Brush.Size = Math.Max(1.0, Math.Round(Brush.Size * 0.85));
    }

    public void IncreaseActiveToolSize()
    {
        if (IsLiquifyTool)
            LiquifySize = Math.Min(600.0, Math.Max(LiquifySize + 4.0, Math.Round(LiquifySize * 1.15)));
        else if (IsMagicFillTool)
            MagicFillSize = Math.Min(300.0, Math.Max(MagicFillSize + 2.0, Math.Round(MagicFillSize * 1.15)));
        else
            Brush.Size = Math.Min(256.0, Math.Max(Brush.Size + 1.0, Math.Round(Brush.Size * 1.15)));
    }

    private void OnDockLayoutChanged()
    {
        OnPropertyChanged(nameof(IsSubToolsVisible));
        OnPropertyChanged(nameof(IsToolPropertyVisible));
        OnPropertyChanged(nameof(IsBrushSizeVisible));
        OnPropertyChanged(nameof(IsNavigatorVisible));
        OnPropertyChanged(nameof(IsColorVisible));
        OnPropertyChanged(nameof(IsLayersVisible));
    }

    [RelayCommand]
    public void ToggleDockPanel(string? panelId)
    {
        if (!string.IsNullOrEmpty(panelId))
            Dock.TogglePanel(panelId);
    }

    [RelayCommand]
    public void OpenPreferences() => PreferencesRequested?.Invoke();

    [RelayCommand]
    public void RequestImportSut() => ImportSutRequested?.Invoke();

    public (int Imported, string? LastError) ImportSutFiles(IEnumerable<string> paths)
    {
        int count = 0;
        string? lastErr = null;
        SubToolItem? lastItem = null;
        foreach (string path in paths)
        {
            if (Brush.TryImportSutFile(path, out var item, out string err) && item is not null)
            {
                count++;
                lastItem = item;
            }
            else if (!string.IsNullOrWhiteSpace(err))
            {
                lastErr = err;
            }
        }

        if (lastItem is not null)
        {
            lastItem.IsAirbrush = SubToolItem.DetectAirbrush(lastItem.Id, lastItem.Name, lastItem.Hardness);
            Brush.RegisterImportedBrushInFolders(lastItem);
            Brush.RefreshFilteredBrushes();
            Brush.PickBrush(lastItem);
        }
        return (count, lastErr);
    }

    public void ApplyAppSettings(AppSettings settings)
    {
        _lastSettings = settings;
        ShowStatusBar = settings.ShowStatusBar;
        foreach (var tab in Tabs)
        {
            ApplySettingsToEngine(tab.Engine, settings);
        }
        Actions.ResetToDefaults();
        Actions.ApplyOverrides(settings.KeyBindings);
        SyncRasterBackendStatus();
    }

    private static void ApplySettingsToEngine(PrismaEngine target, AppSettings settings)
    {
        target.HistoryBudgetBytes = (ulong)Math.Clamp(settings.UndoMemoryMb, 32, 8192) * 1024UL * 1024UL;
        target.Strokes.SetGlobalPressureCurve(settings.ToFlatPressureCurveXy());
        target.Strokes.RasterBackend = (RasterBackendKind)Math.Clamp(settings.DefaultRasterBackend, 0, 5);
    }

    [RelayCommand]
    public void ResetDockLayout() => Dock.Reset();

    [RelayCommand]
    public void CycleRasterBackend()
    {
        RasterBackendKind next = RasterBackend switch
        {
            RasterBackendKind.Auto => RasterBackendKind.VulkanCompute,
            RasterBackendKind.VulkanCompute => RasterBackendKind.D3D11Compute,
            RasterBackendKind.D3D11Compute => RasterBackendKind.Avx2,
            RasterBackendKind.Avx2 => RasterBackendKind.Sse2,
            RasterBackendKind.Sse2 => RasterBackendKind.Scalar,
            _ => RasterBackendKind.Auto
        };
        SetRasterBackend(next);
    }

    public void SetRasterBackend(RasterBackendKind kind)
    {
        _engine.Strokes.RasterBackend = kind;
        RasterBackend = _engine.Strokes.RasterBackend;
        SyncRasterBackendStatus();
    }

    private void SyncRasterBackendStatus()
    {
        RasterBackend = _engine.Strokes.RasterBackend;
        string desc = _engine.Strokes.GetRasterBackendDescription();
        string cpuTag = desc.Contains("AVX2", StringComparison.OrdinalIgnoreCase)
            ? "AVX2"
            : desc.Contains("SSE2", StringComparison.OrdinalIgnoreCase)
                ? "SSE2"
                : "Scalar";
        string badge = RasterBackend switch
        {
            RasterBackendKind.Auto => desc.Contains("Vulkan", StringComparison.OrdinalIgnoreCase)
                ? $"Auto (Vk1.1+{cpuTag})"
                : desc.Contains("D3D11", StringComparison.OrdinalIgnoreCase)
                    ? $"Auto (D3D11+{cpuTag})"
                    : $"Auto ({cpuTag})",
            RasterBackendKind.VulkanCompute => "GPU (Vulkan 1.1)",
            RasterBackendKind.D3D11Compute => "GPU (D3D11 SM5)",
            RasterBackendKind.Avx2 => "CPU AVX2",
            RasterBackendKind.Sse2 => "CPU SSE2",
            _ => "CPU Scalar"
        };
        Status.UpdateRasterBackend(badge, desc);
    }

    partial void OnActiveToolChanged(ToolKind value)
    {
        if (value is ToolKind.Pen or ToolKind.Pencil or ToolKind.Brush or ToolKind.Eraser or ToolKind.Fill)
        {
            Brush.SwitchToTool(value);
            Brush.RefreshFilteredBrushes();
        }
        OnPropertyChanged(nameof(IsPenTool));
        OnPropertyChanged(nameof(IsPencilTool));
        OnPropertyChanged(nameof(IsBrushTool));
        OnPropertyChanged(nameof(IsEraserTool));
        OnPropertyChanged(nameof(IsUnifiedBrushActive));
        OnPropertyChanged(nameof(IsAirbrushToolActive));
        OnPropertyChanged(nameof(IsEraserToolActive));
        OnPropertyChanged(nameof(IsFillTool));
        OnPropertyChanged(nameof(IsGradientTool));
        OnPropertyChanged(nameof(IsEyedropperTool));
        OnPropertyChanged(nameof(IsHandTool));
        OnPropertyChanged(nameof(IsSelectRectTool));
        OnPropertyChanged(nameof(IsSelectLassoTool));
        OnPropertyChanged(nameof(IsSelectWandTool));
        OnPropertyChanged(nameof(IsSelectionTool));
        OnPropertyChanged(nameof(IsLiquifyTool));
        OnPropertyChanged(nameof(IsMagicFillTool));
        OnPropertyChanged(nameof(IsStrokeTool));
        OnPropertyChanged(nameof(HasSubTools));
        OnPropertyChanged(nameof(ActiveToolTitle));
    }

    partial void OnIsEraserModeChanged(bool value)
    {
        OnPropertyChanged(nameof(IsUnifiedBrushActive));
        OnPropertyChanged(nameof(IsAirbrushToolActive));
        OnPropertyChanged(nameof(IsEraserToolActive));
        OnPropertyChanged(nameof(ActiveToolTitle));
    }

    partial void OnIsAirbrushActiveChanged(bool value)
    {
        OnPropertyChanged(nameof(IsUnifiedBrushActive));
        OnPropertyChanged(nameof(IsAirbrushToolActive));
        OnPropertyChanged(nameof(IsEraserToolActive));
        OnPropertyChanged(nameof(ActiveToolTitle));
    }

    partial void OnDefaultSelectionOpChanged(SelectionOp value)
    {
        OnPropertyChanged(nameof(IsSelectionOpReplace));
        OnPropertyChanged(nameof(IsSelectionOpAdd));
        OnPropertyChanged(nameof(IsSelectionOpSubtract));
        OnPropertyChanged(nameof(IsSelectionOpIntersect));
    }

    partial void OnLiquifyModeChanged(LiquifyMode value)
    {
        OnPropertyChanged(nameof(IsLiquifyPush));
        OnPropertyChanged(nameof(IsLiquifyExpand));
        OnPropertyChanged(nameof(IsLiquifyPinch));
        OnPropertyChanged(nameof(IsLiquifyTwirlCW));
        OnPropertyChanged(nameof(IsLiquifyTwirlCCW));
        OnPropertyChanged(nameof(IsLiquifyReconstruct));
    }

    [RelayCommand]
    public void SetLiquifyMode(string? modeStr)
    {
        if (int.TryParse(modeStr, out int m))
            LiquifyMode = (LiquifyMode)Math.Clamp(m, 0, 5);
    }

    private bool _liquifyActive;
    private float _liquifyLastX;
    private float _liquifyLastY;
    private bool _magicFillActive;
    private float _magicFillLastX;
    private float _magicFillLastY;

    private void OnBrushPickedFromPanel(SubToolItem item)
    {
        IsEraserMode = false;
        IsAirbrushActive = item.IsAirbrush;
        if (!IsStrokeTool || ActiveTool == ToolKind.Eraser)
            ActiveTool = ToolKind.Brush;
        OnPropertyChanged(nameof(IsUnifiedBrushActive));
        OnPropertyChanged(nameof(IsAirbrushToolActive));
        OnPropertyChanged(nameof(IsEraserToolActive));
        OnPropertyChanged(nameof(ActiveToolTitle));
    }

    [RelayCommand]
    public void ActivateBrushTool()
    {
        if (IsTransformActive) CommitTransform();
        IsEraserMode = false;
        IsAirbrushActive = false;
        if (!IsStrokeTool || ActiveTool == ToolKind.Eraser)
            ActiveTool = ToolKind.Brush;
        Brush.SelectLastGeneralBrush();
    }

    [RelayCommand]
    public void ActivateAirbrushTool()
    {
        IsEraserMode = false;
        IsAirbrushActive = true;
        if (!IsStrokeTool || ActiveTool == ToolKind.Eraser)
            ActiveTool = ToolKind.Brush;
        Brush.SelectLastAirbrush();
    }

    public bool TryTriggerBrushShortcut(string keyName) =>
        Brush.TryActivateShortcut(keyName);

    [RelayCommand]
    public void ToggleEraserMode()
    {
        if (IsStrokeTool && ActiveTool != ToolKind.Eraser)
        {
            IsEraserMode = !IsEraserMode;
        }
        else
        {
            ActiveTool = ToolKind.Brush;
            IsEraserMode = true;
        }
    }

    [RelayCommand]
    public void SetSelectionOp(string? opStr)
    {
        if (int.TryParse(opStr, out int op))
            DefaultSelectionOp = (SelectionOp)Math.Clamp(op, 0, 3);
    }

    // ---- Selection Tools (Rectangle Marquee & Freehand Lasso) ----
    private bool _selectionDragging;
    private ToolKind _selectionDragTool;
    private SelectionOp _selectionDragOp = SelectionOp.Replace;
    private double _selStartX;
    private double _selStartY;
    private double _selCurX;
    private double _selCurY;
    private readonly List<float> _lassoPoints = [];

    public bool IsSelectionDragging => _selectionDragging;

    public void BeginSelectionDrag(double docX, double docY, SelectionOp op)
    {
        _selectionDragging = true;
        _selectionDragTool = ActiveTool;
        _selectionDragOp = op;
        _selStartX = docX;
        _selStartY = docY;
        _selCurX = docX;
        _selCurY = docY;
        _lassoPoints.Clear();
        if (_selectionDragTool == ToolKind.SelectLasso)
        {
            _lassoPoints.Add((float)docX);
            _lassoPoints.Add((float)docY);
        }
        GpuPresentRequested?.Invoke();
    }

    public void MoveSelectionDrag(double docX, double docY)
    {
        if (!_selectionDragging) return;
        _selCurX = docX;
        _selCurY = docY;

        if (_selectionDragTool == ToolKind.SelectRect)
        {
            int x0 = (int)Math.Floor(Math.Min(_selStartX, _selCurX));
            int y0 = (int)Math.Floor(Math.Min(_selStartY, _selCurY));
            int x1 = (int)Math.Ceiling(Math.Max(_selStartX, _selCurX));
            int y1 = (int)Math.Ceiling(Math.Max(_selStartY, _selCurY));
            _engine.Selection.SetPreviewRect(x0, y0, Math.Max(0, x1 - x0), Math.Max(0, y1 - y0), _selectionDragOp);
        }
        else if (_selectionDragTool == ToolKind.SelectLasso)
        {
            if (_lassoPoints.Count >= 2)
            {
                float lx = _lassoPoints[^2];
                float ly = _lassoPoints[^1];
                float dx = (float)docX - lx;
                float dy = (float)docY - ly;
                if (dx * dx + dy * dy < 4.0f) return;
            }
            _lassoPoints.Add((float)docX);
            _lassoPoints.Add((float)docY);
            if (_lassoPoints.Count >= 6)
            {
                _engine.Selection.SetPreviewLasso(
                    System.Runtime.InteropServices.CollectionsMarshal.AsSpan(_lassoPoints),
                    _selectionDragOp);
            }
        }
        GpuPresentRequested?.Invoke();
    }

    public void EndSelectionDrag()
    {
        if (!_selectionDragging) return;
        _selectionDragging = false;

        if (_selectionDragTool == ToolKind.SelectRect)
        {
            int x0 = (int)Math.Floor(Math.Min(_selStartX, _selCurX));
            int y0 = (int)Math.Floor(Math.Min(_selStartY, _selCurY));
            int x1 = (int)Math.Ceiling(Math.Max(_selStartX, _selCurX));
            int y1 = (int)Math.Ceiling(Math.Max(_selStartY, _selCurY));
            int w = x1 - x0;
            int h = y1 - y0;
            if (w < 2 && h < 2 && _selectionDragOp == SelectionOp.Replace)
                _engine.Selection.Clear();
            else
                _engine.Selection.SelectRect(x0, y0, Math.Max(0, w), Math.Max(0, h), _selectionDragOp);
        }
        else if (_selectionDragTool == ToolKind.SelectLasso)
        {
            if (_lassoPoints.Count < 6 && _selectionDragOp == SelectionOp.Replace)
                _engine.Selection.Clear();
            else
                _engine.Selection.SelectLasso(
                    System.Runtime.InteropServices.CollectionsMarshal.AsSpan(_lassoPoints),
                    _selectionDragOp);
        }

        _lassoPoints.Clear();
        OnPropertyChanged(nameof(HasSelection));
        GpuPresentRequested?.Invoke();
    }

    [RelayCommand]
    public void SelectAll()
    {
        _engine.Selection.SelectAll();
        OnPropertyChanged(nameof(HasSelection));
        GpuPresentRequested?.Invoke();
    }

    [RelayCommand]
    public void Deselect()
    {
        _selectionDragging = false;
        _lassoPoints.Clear();
        _engine.Selection.Clear();
        OnPropertyChanged(nameof(HasSelection));
        GpuPresentRequested?.Invoke();
    }

    [RelayCommand]
    public void InvertSelection()
    {
        _engine.Selection.Invert();
        OnPropertyChanged(nameof(HasSelection));
        GpuPresentRequested?.Invoke();
    }

    [RelayCommand]
    public void FillSelection()
    {
        if (IsStrokeInFlight) FinishCanvasAction();
        _engine.Selection.Fill(Color.ActiveColor);
        Layers.RefreshThumbnail(_engine.Layers.ActiveIndex);
        RefreshStatusAndHistory();
        FullRefreshRequested?.Invoke();
    }

    public void SelectMagicWandAt(double docX, double docY, SelectionOp op)
    {
        int x = (int)Math.Floor(docX);
        int y = (int)Math.Floor(docY);
        if (x < 0 || y < 0 || x >= _engine.Width || y >= _engine.Height) return;
        _engine.Selection.MagicWand(x, y, WandTolerance, WandSampleAllLayers, op);
        OnPropertyChanged(nameof(HasSelection));
        FullRefreshRequested?.Invoke();
    }

    [RelayCommand]
    public void ExpandSelection()
    {
        if (!_engine.Selection.HasSelection) return;
        _engine.Selection.Expand(Math.Clamp(SelectionExpandPx, 1, 32));
        OnPropertyChanged(nameof(HasSelection));
        FullRefreshRequested?.Invoke();
    }

    [RelayCommand]
    public void ContractSelection()
    {
        if (!_engine.Selection.HasSelection) return;
        _engine.Selection.Expand(-Math.Clamp(SelectionExpandPx, 1, 32));
        OnPropertyChanged(nameof(HasSelection));
        FullRefreshRequested?.Invoke();
    }

    [RelayCommand]
    public void FeatherSelection()
    {
        if (!_engine.Selection.HasSelection) return;
        _engine.Selection.Feather(Math.Clamp(SelectionFeatherPx, 1, 32));
        OnPropertyChanged(nameof(HasSelection));
        FullRefreshRequested?.Invoke();
    }

    [RelayCommand]
    public void CopySelection()
    {
        if (IsTransformActive) CommitTransform();
        if (IsStrokeInFlight) FinishCanvasAction();
        if (_engine.Selection.Copy())
            Status.ShowNotice("Copied to clipboard.");
        else
            Status.ShowNotice("Nothing to copy on the active layer.");
    }

    [RelayCommand]
    public void CutSelection()
    {
        if (IsTransformActive) CommitTransform();
        if (IsStrokeInFlight) FinishCanvasAction();
        if (!CanPaintActiveLayer()) return;
        if (_engine.Selection.Cut())
        {
            Layers.RefreshThumbnail(_engine.Layers.ActiveIndex);
            RefreshStatusAndHistory();
            FullRefreshRequested?.Invoke();
            Status.ShowNotice("Cut to clipboard.");
        }
    }

    [RelayCommand]
    public void PasteSelection()
    {
        if (IsTransformActive) CommitTransform();
        if (IsStrokeInFlight) FinishCanvasAction();
        if (_engine.Selection.PasteToNewLayer())
        {
            Layers.Refresh();
            RefreshStatusAndHistory();
            FullRefreshRequested?.Invoke();
            Status.ShowNotice("Pasted to new layer.");
        }
    }

    [RelayCommand]
    public void SelectTool(ToolKind tool)
    {
        if (IsTransformActive) CommitTransform();
        ActiveTool = tool;
    }

    // New...: asks what the canvas should be. Reuses the single blank Untitled tab if untouched,
    // otherwise opens a new document tab without discarding existing tabs.
    [RelayCommand]
    public async Task NewDocumentAsync()
    {
        if (IsTransformActive) CommitTransform();
        if (IsStrokeInFlight) FinishCanvasAction();
        NewDocumentRequest? request = await _prompts.AskNewDocumentAsync(NewDocumentRequest.Default);
        if (request is null) return;
        bool reuseBlankInitial = Tabs.Count == 1 && ActiveTab is not null &&
                                 ActiveTab.DocumentPath is null && !_engine.IsModified;
        if (reuseBlankInitial)
            CreateDocument(request);
        else
            CreateDocumentInNewTab(request);
    }

    // Resets the active tab's document (kept for backwards compatibility with existing callers/tests).
    public void CreateDocument(NewDocumentRequest request)
    {
        if (IsTransformActive) CommitTransform();
        if (IsStrokeInFlight) FinishCanvasAction();
        _engine.Reset(request.Width, request.Height, request.Dpi,
            request.WhitePage ? ColorRgba.White : ColorRgba.Transparent, request.Format);
        DocumentPath = null;
        DocumentName = "Untitled";
        if (ActiveTab is not null)
        {
            ActiveTab.DocumentPath = null;
            ActiveTab.DocumentName = DocumentName;
            ActiveTab.HasCameraState = false;
        }
        Status.ClearNotice();
        Layers.Refresh();
        RefreshStatusAndHistory();
        FullRefreshRequested?.Invoke();
        ViewportFitRequested?.Invoke();
    }

    public DocumentTabViewModel CreateDocumentInNewTab(NewDocumentRequest request)
    {
        if (IsTransformActive) CommitTransform();
        if (IsStrokeInFlight) FinishCanvasAction();

        var newEngine = new PrismaEngine(request.Width, request.Height, request.Dpi);
        newEngine.Reset(request.Width, request.Height, request.Dpi,
            request.WhitePage ? ColorRgba.White : ColorRgba.Transparent, request.Format);
        if (_lastSettings is not null)
            ApplySettingsToEngine(newEngine, _lastSettings);

        string name = $"Untitled {++_untitledCounter}";
        var tab = new DocumentTabViewModel(newEngine, name, null, SwitchToTab, CloseTabAsync);
        Tabs.Add(tab);
        SwitchToTab(tab);
        return tab;
    }

    // Opens a file in a new tab (or reuses the initial blank Untitled tab, or focuses an already-open tab).
    [RelayCommand]
    public async Task OpenAsync()
    {
        if (IsTransformActive) CommitTransform();
        if (IsStrokeInFlight) FinishCanvasAction();
        string? path = await _dialogs.PickOpenPathAsync();
        if (string.IsNullOrWhiteSpace(path)) return;
        OpenFile(path);
    }

    // A file the reader cannot take leaves the current tabs alone and says why.
    public bool OpenFile(string path)
    {
        if (IsTransformActive) CommitTransform();
        if (IsStrokeInFlight) FinishCanvasAction();

        // If this exact file is already open in a tab, just switch to it!
        foreach (var existing in Tabs)
        {
            if (existing.DocumentPath is not null &&
                string.Equals(existing.DocumentPath, path, StringComparison.OrdinalIgnoreCase))
            {
                SwitchToTab(existing);
                return true;
            }
        }

        // Reuse the single initial unmodified Untitled tab so we don't leave a blank tab behind.
        bool reuseCurrent = Tabs.Count == 1 && ActiveTab is not null &&
                            ActiveTab.DocumentPath is null && !_engine.IsModified;

        PrismaEngine targetEngine = reuseCurrent ? _engine : new PrismaEngine(64, 64);
        if (!reuseCurrent && _lastSettings is not null)
            ApplySettingsToEngine(targetEngine, _lastSettings);

        string suffix = ImageFormats.SuffixOf(path);
        bool isClip = suffix == "clip";
        bool isPsd = suffix is "psd" or "psb";
        bool isNative = suffix == "prisma";
        try
        {
            if (isClip)
                targetEngine.LoadClip(path);
            else if (isPsd)
                targetEngine.LoadPsd(path);
            else if (isNative)
                targetEngine.LoadNative(path);
            else
                targetEngine.LoadImage(path);
        }
        catch (PrismaEngineException ex)
        {
            if (!reuseCurrent) targetEngine.Dispose();
            Status.ShowNotice($"Cannot open {Path.GetFileName(path)}: {ex.Message}");
            return false;
        }

        string? savePath = (isClip || isPsd) ? null : path;
        string displayName = Path.GetFileName(path);

        if (reuseCurrent)
        {
            DocumentPath = savePath;
            DocumentName = displayName;
            if (ActiveTab is not null)
            {
                ActiveTab.DocumentPath = savePath;
                ActiveTab.DocumentName = displayName;
                ActiveTab.HasCameraState = false;
            }
            Status.ClearNotice();
            Layers.Refresh();
            RefreshStatusAndHistory();
            FullRefreshRequested?.Invoke();
            ViewportFitRequested?.Invoke();
        }
        else
        {
            var tab = new DocumentTabViewModel(targetEngine, displayName, savePath, SwitchToTab, CloseTabAsync);
            Tabs.Add(tab);
            SwitchToTab(tab);
        }

        TouchRecent(path);
        return true;
    }

    [RelayCommand]
    public async Task OpenRecentAsync(string? path)
    {
        if (string.IsNullOrWhiteSpace(path)) return;
        if (IsTransformActive) CommitTransform();
        if (IsStrokeInFlight) FinishCanvasAction();
        if (!File.Exists(path))
        {
            Status.ShowNotice($"Cannot open {Path.GetFileName(path)}: the file is not there anymore");
            return;
        }
        OpenFile(path);
    }

    public void SwitchToTab(DocumentTabViewModel tab)
    {
        if (tab is null || !Tabs.Contains(tab)) return;
        if (ReferenceEquals(ActiveTab, tab) && ReferenceEquals(_engine, tab.Engine)) return;

        if (IsTransformActive) CommitTransform();
        if (IsStrokeInFlight) FinishCanvasAction();
        if (IsGradientDragging) CancelGradientDrag();
        LastStrokeEndDoc = null;

        // Persist outgoing tab's camera state
        if (ActiveTab is not null)
        {
            ActiveTab.PanX = Viewport.PanX;
            ActiveTab.PanY = Viewport.PanY;
            ActiveTab.Zoom = Viewport.Zoom;
            ActiveTab.RotationDegrees = Viewport.RotationDegrees;
            ActiveTab.FlipHorizontal = Viewport.FlipHorizontal;
            ActiveTab.FlipVertical = Viewport.FlipVertical;
            ActiveTab.HasCameraState = true;
            ActiveTab.DocumentPath = DocumentPath;
            ActiveTab.DocumentName = DocumentName;
            ActiveTab.IsModified = _engine.IsModified;
            ActiveTab.IsActive = false;
        }

        _engine = tab.Engine;
        ActiveTab = tab;
        tab.IsActive = true;
        DocumentPath = tab.DocumentPath;
        DocumentName = tab.DocumentName;

        _persistence.AttachEngine(_engine);
        Layers.AttachEngine(_engine);
        SyncRasterBackendStatus();

        if (tab.HasCameraState)
        {
            Viewport.RestoreCamera(tab.PanX, tab.PanY, tab.Zoom,
                                   tab.RotationDegrees, tab.FlipHorizontal, tab.FlipVertical);
        }
        else
        {
            Viewport.ResetRotationAndFlip();
        }

        OnPropertyChanged(nameof(Engine));
        OnPropertyChanged(nameof(HasSelection));
        OnPropertyChanged(nameof(DocumentWidth));
        OnPropertyChanged(nameof(DocumentHeight));
        OnPropertyChanged(nameof(DocumentDpi));
        OnPropertyChanged(nameof(IsViewFlippedHorizontal));
        OnPropertyChanged(nameof(IsViewFlippedVertical));
        OnPropertyChanged(nameof(ViewRotationDegrees));

        Status.ClearNotice();
        RefreshStatusAndHistory();
        ActiveEngineChanged?.Invoke();
        FullRefreshRequested?.Invoke();
        if (!tab.HasCameraState)
            ViewportFitRequested?.Invoke();
        else
            NotifyViewportChanged();
    }

    [RelayCommand]
    public void NextTab()
    {
        if (Tabs.Count <= 1 || ActiveTab is null) return;
        int idx = Tabs.IndexOf(ActiveTab);
        if (idx < 0) return;
        SwitchToTab(Tabs[(idx + 1) % Tabs.Count]);
    }

    [RelayCommand]
    public void PreviousTab()
    {
        if (Tabs.Count <= 1 || ActiveTab is null) return;
        int idx = Tabs.IndexOf(ActiveTab);
        if (idx < 0) return;
        SwitchToTab(Tabs[(idx - 1 + Tabs.Count) % Tabs.Count]);
    }

    [RelayCommand]
    public Task CloseActiveTabAsync() =>
        ActiveTab is not null ? CloseTabAsync(ActiveTab) : Task.CompletedTask;

    public async Task CloseTabAsync(DocumentTabViewModel tab)
    {
        if (tab is null || !Tabs.Contains(tab)) return;
        SwitchToTab(tab);

        if (!await ConfirmLeaveActiveTabAsync()) return;

        if (Tabs.Count == 1)
        {
            // Close the last document and leave no active canvas open.
            Tabs.Remove(tab);
            if (!ReferenceEquals(tab.Engine, _initialEngine))
                tab.Engine.Dispose();

            ActiveTab = null;
            DocumentPath = null;
            DocumentName = string.Empty;
            LastStrokeEndDoc = null;
            Layers.ClearForNoDocument();
            CanUndo = false;
            CanRedo = false;
            UndoCommand.NotifyCanExecuteChanged();
            RedoCommand.NotifyCanExecuteChanged();
            Status.ClearNotice();
            Status.WindowTitle = "Prisma";
            Status.DocumentInfo = "No document";
            OnPropertyChanged(nameof(HasSelection));
            OnPropertyChanged(nameof(HasOpenDocument));
            return;
        }

        int idx = Tabs.IndexOf(tab);
        int nextIdx = Math.Clamp(idx == Tabs.Count - 1 ? idx - 1 : idx + 1, 0, Tabs.Count - 1);
        var nextTab = Tabs[nextIdx];
        SwitchToTab(nextTab);
        Tabs.Remove(tab);

        if (!ReferenceEquals(tab.Engine, _initialEngine))
            tab.Engine.Dispose();
    }

    public void Dispose()
    {
        foreach (var tab in Tabs)
        {
            if (!ReferenceEquals(tab.Engine, _initialEngine))
                tab.Engine.Dispose();
        }
    }

    [RelayCommand]
    public void ClearRecentFiles()
    {
        _recent.Clear();
        ReloadRecentFiles();
    }

    [RelayCommand]
    public void ClearActiveLayer()
    {
        if (!HasOpenDocument) return;
        int idx = _engine.Layers.ActiveIndex;
        if (idx < 0) return;
        _engine.Layers.Fill(idx, ColorRgba.Transparent);
        Layers.RefreshThumbnail(idx);
        RefreshStatusAndHistory();
        FlushDirtyRects();
    }

    [RelayCommand(CanExecute = nameof(CanUndo))]
    public void Undo()
    {
        if (!HasOpenDocument) return;
        if (IsTransformActive)
        {
            CancelTransform();
            return;
        }
        if (IsStrokeInFlight)
            FinishCanvasAction();
        if (!_engine.CanUndo) return;
        _engine.Undo();
        Layers.Refresh();
        RefreshStatusAndHistory();
        FullRefreshRequested?.Invoke();
    }

    [RelayCommand(CanExecute = nameof(CanRedo))]
    public void Redo()
    {
        if (!HasOpenDocument) return;
        if (IsTransformActive)
            CommitTransform();
        if (IsStrokeInFlight)
            FinishCanvasAction();
        if (!_engine.CanRedo) return;
        _engine.Redo();
        Layers.Refresh();
        RefreshStatusAndHistory();
        FullRefreshRequested?.Invoke();
    }

    [RelayCommand]
    public void RequestFitToView() => ViewportFitRequested?.Invoke();

    [RelayCommand]
    public void ZoomIn()
    {
        Viewport.ZoomCenter(1.25);
        NotifyViewportChanged();
    }

    [RelayCommand]
    public void ZoomOut()
    {
        Viewport.ZoomCenter(1.0 / 1.25);
        NotifyViewportChanged();
    }

    [RelayCommand]
    public void ZoomActualSize()
    {
        Viewport.ResetActualSize(Viewport.ViewportWidth, Viewport.ViewportHeight, _engine.Width, _engine.Height);
        NotifyViewportChanged();
    }

    [RelayCommand]
    public void Zoom200()
    {
        Viewport.SetZoom(2.0);
        NotifyViewportChanged();
    }

    [RelayCommand]
    public void ResetDisplay()
    {
        Viewport.ResetRotationAndFlip();
        ViewportFitRequested?.Invoke();
        NotifyViewportChanged();
    }

    [RelayCommand]
    public void RotateViewLeft()
    {
        Viewport.RotateBy(-15.0);
        NotifyViewportChanged();
    }

    [RelayCommand]
    public void RotateViewRight()
    {
        Viewport.RotateBy(15.0);
        NotifyViewportChanged();
    }

    [RelayCommand]
    public void RotateView90()
    {
        Viewport.SetRotation(90.0);
        NotifyViewportChanged();
    }

    [RelayCommand]
    public void RotateView180()
    {
        Viewport.SetRotation(180.0);
        NotifyViewportChanged();
    }

    [RelayCommand]
    public void RotateView270()
    {
        Viewport.SetRotation(-90.0);
        NotifyViewportChanged();
    }

    [RelayCommand]
    public void ResetViewRotation()
    {
        Viewport.ResetRotation();
        NotifyViewportChanged();
    }

    [RelayCommand]
    public void ToggleViewFlipHorizontal()
    {
        Viewport.ToggleFlipHorizontal();
        NotifyViewportChanged();
    }

    [RelayCommand]
    public void ToggleViewFlipVertical()
    {
        Viewport.ToggleFlipVertical();
        NotifyViewportChanged();
    }

    [RelayCommand]
    public void ResetViewRotationAndFlip()
    {
        Viewport.ResetRotationAndFlip();
        NotifyViewportChanged();
    }

    private bool _syncingViewportControls;
    private static readonly double LogMinZoom = Math.Log(0.05);
    private static readonly double LogMaxZoom = Math.Log(16.0);

    partial void OnViewZoomSliderValueChanged(double value)
    {
        if (_syncingViewportControls) return;
        double t = Math.Clamp(value, 0.0, 1.0);
        double zoom = Math.Exp(LogMinZoom + t * (LogMaxZoom - LogMinZoom));
        Viewport.SetZoom(zoom);
        NotifyViewportChanged();
    }

    partial void OnViewRotationDegreesChanged(double value)
    {
        if (_syncingViewportControls) return;
        Viewport.SetRotation(value);
        NotifyViewportChanged();
    }

    // Save writes to the file the document has: a .prisma document is written whole, a picture
    // in whatever format its name asks for; a document with no file of its own is saved by
    // giving it one, which is what Save As does.
    [RelayCommand]
    public async Task SaveAsync()
    {
        if (!HasOpenDocument) return;
        if (IsStrokeInFlight) FinishCanvasAction();
        if (DocumentPath is null)
        {
            await SaveAsAsync();
            return;
        }
        if (IsNativeSuffix(DocumentPath))
        {
            WriteNative(DocumentPath, remember: true);
            return;
        }
        if (IsPsdSuffix(DocumentPath))
        {
            WritePsd(DocumentPath, remember: true);
            return;
        }
        WriteImage(DocumentPath, ImageFormats.SuffixOf(DocumentPath), _exportOptions, remember: true);
    }

    // Save As asks for a name and then writes it the way the suffix asks: the program's own
    // .prisma document (the default, offered with that extension), a multi-layer .psd, or
    // an image export. The file becomes the document's own afterwards.
    [RelayCommand]
    public async Task SaveAsAsync()
    {
        if (!HasOpenDocument) return;
        if (IsStrokeInFlight) FinishCanvasAction();
        string? path = await _dialogs.PickSavePathAsync(SuggestedFileName("prisma"), "Save As",
            nativeDocument: true);
        if (string.IsNullOrWhiteSpace(path)) return;
        if (IsNativeSuffix(path) || ImageFormats.SuffixOf(path).Length == 0)
        {
            WriteNative(ImageFormats.WithSuffix(path, "prisma"), remember: true);
            return;
        }
        if (IsPsdSuffix(path))
        {
            WritePsd(path, remember: true);
            return;
        }
        await ExportInteractiveAsync(ImageFormats.WithSuffix(path, "png"), remember: true);
    }

    // Export writes the picture (or multi-layer .psd) and leaves the document alone: the file
    // does not become the document's own and the document does not count as saved.
    [RelayCommand]
    public async Task ExportAsync()
    {
        if (!HasOpenDocument) return;
        if (IsStrokeInFlight) FinishCanvasAction();
        string? path = await _dialogs.PickSavePathAsync(SuggestedFileName("png"), "Export",
            nativeDocument: false);
        if (string.IsNullOrWhiteSpace(path)) return;
        if (IsNativeSuffix(path))
        {
            Status.ShowNotice("Export writes a picture or PSD: use Save As to keep a .prisma document");
            return;
        }
        if (IsPsdSuffix(path))
        {
            WritePsd(path, remember: false);
            return;
        }
        await ExportInteractiveAsync(ImageFormats.WithSuffix(path, "png"), remember: false);
    }

    // The export options dialog the format's rows come from; a cancelled dialog writes nothing.
    private async Task<bool> ExportInteractiveAsync(string path, bool remember)
    {
        string format = ImageFormats.SuffixOf(path);
        ImageExportAnswer? answer =
            await _prompts.AskImageExportOptionsAsync(format, _exportOptions, _rememberExportOptions,
                _engine.Format);
        if (answer is null) return false;
        _rememberExportOptions = answer.Remember;
        if (answer.Remember) _exportOptions = answer.Options;
        return WriteImage(path, format, answer.Options, remember);
    }

    // `remember` is what tells Save As from Export: the first makes the file the document's own
    // and counts as a save, the second leaves both alone.
    private bool WriteImage(string path, string format, ImageExportOptions options, bool remember)
    {
        try
        {
            _persistence.ExportImage(path, format, options);
        }
        catch (PrismaEngineException ex)
        {
            Status.ShowNotice($"Cannot save {Path.GetFileName(path)}: {ex.Message}");
            return false;
        }
        Status.ClearNotice();
        if (remember)
        {
            _persistence.MarkSaved();
            DocumentPath = path;
            DocumentName = Path.GetFileName(path);
            TouchRecent(path);
        }
        RefreshStatusAndHistory();
        return true;
    }

    // A .prisma file is the document itself: the stack with its format, not a flattened
    // picture, so there is nothing to ask about how to write it.
    private bool WriteNative(string path, bool remember)
    {
        try
        {
            _persistence.SaveNative(path);
        }
        catch (PrismaEngineException ex)
        {
            Status.ShowNotice($"Cannot save {Path.GetFileName(path)}: {ex.Message}");
            return false;
        }
        Status.ClearNotice();
        if (remember)
        {
            _persistence.MarkSaved();
            DocumentPath = path;
            DocumentName = Path.GetFileName(path);
            TouchRecent(path);
        }
        RefreshStatusAndHistory();
        return true;
    }

    private bool WritePsd(string path, bool remember)
    {
        try
        {
            _persistence.SavePsd(path, force8Bit: false);
        }
        catch (PrismaEngineException ex)
        {
            Status.ShowNotice($"Cannot save {Path.GetFileName(path)}: {ex.Message}");
            return false;
        }
        Status.ClearNotice();
        if (remember)
        {
            _persistence.MarkSaved();
            DocumentPath = path;
            DocumentName = Path.GetFileName(path);
            TouchRecent(path);
        }
        RefreshStatusAndHistory();
        return true;
    }

    private static bool IsNativeSuffix(string path) => ImageFormats.SuffixOf(path) == "prisma";
    private static bool IsPsdSuffix(string path) => ImageFormats.SuffixOf(path) == "psd";

    private string SuggestedFileName(string extension)
    {
        string stem = Path.GetFileNameWithoutExtension(DocumentName);
        return (string.IsNullOrEmpty(stem) ? "Untitled" : stem) + "." + extension;
    }

    // Checks every open tab with unsaved changes before closing the window.
    public async Task<bool> ConfirmLeaveAsync()
    {
        var snapshot = Tabs.ToList();
        foreach (var tab in snapshot)
        {
            if (!tab.Engine.IsModified) continue;
            SwitchToTab(tab);
            if (!await ConfirmLeaveActiveTabAsync()) return false;
        }
        return true;
    }

    private async Task<bool> ConfirmLeaveActiveTabAsync()
    {
        if (!_engine.IsModified) return true;
        UnsavedChangesChoice choice = await _prompts.AskUnsavedChangesAsync(DocumentName);
        switch (choice)
        {
            case UnsavedChangesChoice.Save:
                await SaveAsync();
                return !_engine.IsModified;
            case UnsavedChangesChoice.Discard:
                return true;
            default:
                return false;
        }
    }

    [RelayCommand]
    public void Exit() => ExitRequested?.Invoke();

    private void ReloadRecentFiles()
    {
        RecentFiles.Clear();
        foreach (RecentFile file in _recent.List())
            RecentFiles.Add(file);
        OnPropertyChanged(nameof(HasRecentFiles));
    }

    // The list is a convenience: a list that cannot be written is said out loud but does not
    // undo what the user just did (opening or saving the file).
    private void TouchRecent(string path)
    {
        try
        {
            _recent.Add(path);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            Status.ShowNotice($"The recent files list could not be written: {ex.Message}");
            return;
        }
        ReloadRecentFiles();
    }

    partial void OnMagicFillEraseModeChanged(bool value)
    {
        OnPropertyChanged(nameof(IsMagicFillPaintMode));
        OnPropertyChanged(nameof(IsMagicFillEraseMode));
    }

    partial void OnMagicFillLinesFromChanged(MagicFillLinesSource value)
    {
        OnPropertyChanged(nameof(IsMagicFillLinesAuto));
        OnPropertyChanged(nameof(IsMagicFillLinesRef));
        OnPropertyChanged(nameof(IsMagicFillLinesAll));
        OnPropertyChanged(nameof(IsMagicFillLinesAbove));
    }

    [RelayCommand]
    public void SetMagicFillMode(string? modeIndex)
    {
        MagicFillEraseMode = modeIndex == "1";
    }

    [RelayCommand]
    public void SetMagicFillLinesSource(string? sourceIndex)
    {
        if (int.TryParse(sourceIndex, out int s) && s is >= 0 and <= 3)
            MagicFillLinesFrom = (MagicFillLinesSource)s;
    }

    public void BeginCanvasAction(double docX, double docY, float pressure, float timeMs, bool stylusEraser)
    {
        if (_strokeActive || _strokeReleased || _liquifyActive || _magicFillActive)
            FinishCanvasAction();

        ToolKind tool = stylusEraser ? ToolKind.Eraser : ActiveTool;

        // A layer this build cannot draw is not a paint target either: the notice says why.
        if (tool is ToolKind.Pen or ToolKind.Pencil or ToolKind.Brush or ToolKind.Eraser or ToolKind.Fill or ToolKind.MagicFill
            && !CanPaintActiveLayer())
            return;

        switch (tool)
        {
            case ToolKind.Pen:
            case ToolKind.Pencil:
            case ToolKind.Brush:
            case ToolKind.Eraser:
                bool erase = tool == ToolKind.Eraser || IsEraserMode;
                Brush.ApplyTo(_engine.Strokes, Color.ActiveColor, erase: erase);
                _engine.Strokes.Begin((float)docX, (float)docY, pressure, timeMs);
                _strokeActive = true;
                _strokeReleased = false;
                LastStrokeEndDoc = (docX, docY);
                break;

            case ToolKind.Fill:
                int fx = (int)Math.Floor(docX);
                int fy = (int)Math.Floor(docY);
                if (fx >= 0 && fy >= 0 && fx < _engine.Width && fy < _engine.Height)
                {
                    _engine.Strokes.FloodFill(fx, fy, Brush.FillTolerance, Brush.Antialias, Color.ActiveColor);
                    RefreshStatusAndHistory();
                    FlushDirtyRects();
                }
                break;

            case ToolKind.Eyedropper:
                PickColorAt(docX, docY);
                break;

            case ToolKind.Liquify:
                _engine.Liquify.Begin(LiquifyMultiLayer);
                _liquifyActive = true;
                _liquifyLastX = (float)docX;
                _liquifyLastY = (float)docY;
                if (LiquifyMode != LiquifyMode.Push)
                {
                    float p = LiquifyPressureStrength ? pressure : 1.0f;
                    _engine.Liquify.Dab(_liquifyLastX, _liquifyLastY, _liquifyLastX, _liquifyLastY,
                        (float)(LiquifySize * 0.5), (float)(LiquifyStrength / 100.0),
                        (float)(LiquifyHardness / 100.0), LiquifyMode, p);
                    FlushDirtyRects();
                }
                break;

            case ToolKind.MagicFill:
                _engine.MagicFill.Begin(MagicFillLinesFrom, MagicFillTolerance, MagicFillGapClosing,
                    MagicFillUnderLines, MagicFillEraseMode, Color.ActiveColor);
                _magicFillActive = true;
                _magicFillLastX = (float)docX;
                _magicFillLastY = (float)docY;
                float mfRadius = (float)(MagicFillSize * 0.5) * (MagicFillPressureSize ? Math.Clamp(pressure, 0.15f, 1.0f) : 1.0f);
                _engine.MagicFill.Dab(_magicFillLastX, _magicFillLastY, _magicFillLastX, _magicFillLastY, mfRadius);
                FlushDirtyRects();
                break;
        }
    }

    public void MoveCanvasAction(double docX, double docY, float pressure, float timeMs, bool flushNow = true)
    {
        Status.UpdatePointer(docX, docY, (_strokeActive || _liquifyActive || _magicFillActive) ? pressure : null);

        if (_magicFillActive)
        {
            float cx = (float)docX;
            float cy = (float)docY;
            float mfRadius = (float)(MagicFillSize * 0.5) * (MagicFillPressureSize ? Math.Clamp(pressure, 0.15f, 1.0f) : 1.0f);
            _engine.MagicFill.Dab(cx, cy, _magicFillLastX, _magicFillLastY, mfRadius);
            _magicFillLastX = cx;
            _magicFillLastY = cy;
            if (flushNow) FlushDirtyRects();
            return;
        }

        if (_liquifyActive)
        {
            float cx = (float)docX;
            float cy = (float)docY;
            float p = LiquifyPressureStrength ? pressure : 1.0f;
            _engine.Liquify.Dab(cx, cy, _liquifyLastX, _liquifyLastY,
                (float)(LiquifySize * 0.5), (float)(LiquifyStrength / 100.0),
                (float)(LiquifyHardness / 100.0), LiquifyMode, p);
            _liquifyLastX = cx;
            _liquifyLastY = cy;
            if (flushNow) FlushDirtyRects();
            return;
        }

        if (_strokeActive || _strokeReleased)
        {
            _engine.Strokes.Move((float)docX, (float)docY, pressure, timeMs);
            if (_strokeActive) LastStrokeEndDoc = (docX, docY);
            if (_strokeReleased && !_engine.Strokes.IsReleasing)
            {
                FinishCanvasAction();
                return;
            }
            if (flushNow) FlushDirtyRects();
        }
        else if (ActiveTool == ToolKind.Eyedropper && pressure > 0f)
        {
            PickColorAt(docX, docY);
        }
    }

    public void MoveCanvasActionBatch(ReadOnlySpan<NativeStrokeSample> samples, bool flushNow = false)
    {
        if (samples.IsEmpty) return;
        ref readonly var last = ref samples[^1];
        Status.UpdatePointer(last.X, last.Y, (_strokeActive || _magicFillActive) ? last.Pressure : null);

        if (_magicFillActive)
        {
            foreach (var s in samples)
            {
                float mfRadius = (float)(MagicFillSize * 0.5) * (MagicFillPressureSize ? Math.Clamp(s.Pressure, 0.15f, 1.0f) : 1.0f);
                _engine.MagicFill.Dab(s.X, s.Y, _magicFillLastX, _magicFillLastY, mfRadius);
                _magicFillLastX = s.X;
                _magicFillLastY = s.Y;
            }
            if (flushNow) FlushDirtyRects();
            return;
        }

        if (_liquifyActive)
        {
            float p = LiquifyPressureStrength ? last.Pressure : 1.0f;
            foreach (var s in samples)
            {
                _engine.Liquify.Dab(s.X, s.Y, _liquifyLastX, _liquifyLastY,
                    (float)(LiquifySize * 0.5), (float)(LiquifyStrength / 100.0),
                    (float)(LiquifyHardness / 100.0), LiquifyMode, LiquifyPressureStrength ? s.Pressure : 1.0f);
                _liquifyLastX = s.X;
                _liquifyLastY = s.Y;
            }
            if (flushNow) FlushDirtyRects();
            return;
        }
        if (_strokeActive || _strokeReleased)
        {
            _engine.Strokes.MoveBatch(samples);
            if (_strokeActive) LastStrokeEndDoc = (last.X, last.Y);
            if (_strokeReleased && !_engine.Strokes.IsReleasing)
            {
                FinishCanvasAction();
                return;
            }
            if (flushNow) FlushDirtyRects();
        }
        else if (ActiveTool == ToolKind.Eyedropper && last.Pressure > 0f)
        {
            PickColorAt(last.X, last.Y);
        }
    }
    public void LiftCanvasAction(bool allowHoverRelease)
    {
        if (_liquifyActive || _magicFillActive)
        {
            FinishCanvasAction();
            return;
        }
        if (!_strokeActive) return;
        _engine.Strokes.Lift();

        if (allowHoverRelease && Brush.Taper > 0 && _engine.Strokes.IsReleasing)
        {
            _strokeActive = false;
            _strokeReleased = true;
            RefreshStatusAndHistory();
            FlushDirtyRects();
        }
        else
        {
            FinishCanvasAction();
        }
    }

    public void FinishCanvasAction()
    {
        if (_magicFillActive)
        {
            _magicFillActive = false;
            _engine.MagicFill.End();
            Layers.RefreshThumbnail(_engine.Layers.ActiveIndex);
            RefreshStatusAndHistory();
            FullRefreshRequested?.Invoke();
            return;
        }
        if (_liquifyActive)
        {
            _liquifyActive = false;
            _engine.Liquify.End();
            Layers.Refresh();
            RefreshStatusAndHistory();
            FullRefreshRequested?.Invoke();
            return;
        }
        if (!_strokeActive && !_strokeReleased) return;
        _strokeActive = false;
        _strokeReleased = false;
        _engine.Strokes.Finish();
        Layers.RefreshThumbnail(_engine.Layers.ActiveIndex);
        RefreshStatusAndHistory();
        FlushDirtyRects();
    }

    public void EndCanvasAction()
    {
        if (!_strokeActive && !_strokeReleased) return;
        _strokeActive = false;
        _strokeReleased = false;
        _engine.Strokes.End();
        Layers.RefreshThumbnail(_engine.Layers.ActiveIndex);
        RefreshStatusAndHistory();
        FlushDirtyRects();
    }

    /// <summary>
    /// Draws a straight brush stroke from LastStrokeEndDoc to (docX, docY) (CSP / Photoshop Shift+Click).
    /// Updates LastStrokeEndDoc so consecutive Shift+Clicks chain into polylines cleanly.
    /// </summary>
    public void StrokeStraightLineTo(double docX, double docY, float pressure, float timeMs, bool stylusEraser)
    {
        if (_strokeActive || _strokeReleased || _liquifyActive || _magicFillActive)
            FinishCanvasAction();
        if (!CanPaintActiveLayer()) return;

        if (LastStrokeEndDoc is not { } start)
        {
            BeginCanvasAction(docX, docY, pressure, timeMs, stylusEraser);
            FinishCanvasAction();
            return;
        }

        bool erase = stylusEraser || ActiveTool == ToolKind.Eraser || IsEraserMode;
        float p = Math.Clamp(pressure, 0.05f, 1.0f);

        // Apply active brush with Stabilizer=0 and Taper=0 so the line connects both endpoints dead straight.
        int savedStab = Brush.Stabilizer;
        int savedTaper = Brush.Taper;
        try
        {
            Brush.Stabilizer = 0;
            Brush.Taper = 0;
            Brush.ApplyTo(_engine.Strokes, Color.ActiveColor, erase: erase);
        }
        finally
        {
            Brush.Stabilizer = savedStab;
            Brush.Taper = savedTaper;
        }

        double dx = docX - start.X;
        double dy = docY - start.Y;
        double dist = Math.Sqrt(dx * dx + dy * dy);
        double stepPx = Math.Max(1.0, Brush.Size * 0.15);
        int steps = Math.Clamp((int)Math.Ceiling(dist / stepPx), 2, 4096);

        _engine.Strokes.Begin((float)start.X, (float)start.Y, p, timeMs);
        var samples = new NativeStrokeSample[steps];
        for (int i = 1; i <= steps; i++)
        {
            float t = (float)i / steps;
            samples[i - 1] = new NativeStrokeSample
            {
                X = (float)(start.X + dx * t),
                Y = (float)(start.Y + dy * t),
                Pressure = p,
                TimeMs = timeMs + i * 2f
            };
        }
        _engine.Strokes.MoveBatch(samples);
        _engine.Strokes.Finish();

        LastStrokeEndDoc = (docX, docY);
        Layers.RefreshThumbnail(_engine.Layers.ActiveIndex);
        RefreshStatusAndHistory();
        FlushDirtyRects();
    }

    public void FlushPendingComposite() => FlushDirtyRects();

    public void PickColorAt(double docX, double docY)
    {
        int x = (int)Math.Floor(docX);
        int y = (int)Math.Floor(docY);
        if (x < 0 || y < 0 || x >= _engine.Width || y >= _engine.Height) return;
        var picked = _engine.Strokes.PickColor(x, y);
        if (picked.A > 0)
            Color.SetColor(picked);
    }

    public void NotifyViewportChanged()
    {
        _syncingViewportControls = true;
        try
        {
            double t = (Math.Log(Math.Clamp(Viewport.Zoom, 0.05, 16.0)) - LogMinZoom) / (LogMaxZoom - LogMinZoom);
            ViewZoomSliderValue = Math.Clamp(t, 0.0, 1.0);
            ViewZoomPercentText = $"{Viewport.Zoom * 100.0:0.0}";
            ViewRotationDegrees = Math.Round(Viewport.RotationDegrees, 1);
            ViewRotationText = $"{Viewport.RotationDegrees:0.0}";
            IsViewFlippedHorizontal = Viewport.FlipHorizontal;
            IsViewFlippedVertical = Viewport.FlipVertical;
        }
        finally
        {
            _syncingViewportControls = false;
        }
        Status.UpdateZoom(Viewport.Zoom);
        ViewportChanged?.Invoke();
    }

    public void NotifyZoomChanged() => NotifyViewportChanged();

    private void OnDocumentStateChanged()
    {
        RefreshStatusAndHistory();
        FlushDirtyRects();
    }

    // ---- Projective Free Transform (CSP style) ----

    partial void OnIsTransformActiveChanged(bool value)
    {
        OnPropertyChanged(nameof(IsNotTransformActive));
        OnPropertyChanged(nameof(ActiveToolTitle));
    }

    partial void OnTransformModeChanged(FreeTransformMode value)
    {
        OnPropertyChanged(nameof(IsTransformFree));
        OnPropertyChanged(nameof(IsTransformScaleRotate));
        OnPropertyChanged(nameof(IsTransformSkew));
        OnPropertyChanged(nameof(IsTransformPerspective));
        OnPropertyChanged(nameof(ActiveToolTitle));
    }

    partial void OnTransformInterpolationChanged(TransformInterpolation value)
    {
        OnPropertyChanged(nameof(IsTransformBilinear));
        OnPropertyChanged(nameof(IsTransformBicubic));
        OnPropertyChanged(nameof(IsTransformNearest));
        if (IsTransformActive)
            ApplyTransformUpdate();
    }

    [RelayCommand]
    public void BeginFreeTransform() => BeginTransformInMode(FreeTransformMode.FreeTransform);

    [RelayCommand]
    public void BeginScaleRotate() => BeginTransformInMode(FreeTransformMode.ScaleRotate);

    [RelayCommand]
    public void BeginSkewTransform() => BeginTransformInMode(FreeTransformMode.Skew);

    [RelayCommand]
    public void BeginPerspectiveTransform() => BeginTransformInMode(FreeTransformMode.Perspective);

    public bool BeginTransformInMode(FreeTransformMode mode)
    {
        if (!HasOpenDocument) return false;
        if (IsTransformActive)
        {
            TransformMode = mode;
            return true;
        }
        FinishCanvasAction();
        if (!CanPaintActiveLayer()) return false;

        if (!_engine.Transform.Begin(out PixelRect bounds))
        {
            Status.ShowNotice("Nothing to transform on the active layer.");
            return false;
        }

        TransformSourceBounds = bounds;
        TransformMode = mode;
        TransformHoverHandle = -1;
        ResetTransformQuadToBounds();
        IsTransformActive = true;
        ApplyTransformOverlayOnly();
        FullRefreshRequested?.Invoke();
        return true;
    }

    [RelayCommand]
    public void SetTransformMode(string? modeIndex)
    {
        if (int.TryParse(modeIndex, out int m) && m is >= 0 and <= 3)
            TransformMode = (FreeTransformMode)m;
    }

    [RelayCommand]
    public void SetTransformInterp(string? interpIndex)
    {
        if (int.TryParse(interpIndex, out int m) && m is >= 0 and <= 2)
            TransformInterpolation = (TransformInterpolation)m;
    }

    [RelayCommand]
    public void TransformReset()
    {
        if (!IsTransformActive) return;
        ResetTransformQuadToBounds();
        ApplyTransformUpdate();
    }

    [RelayCommand]
    public void TransformFlipHorizontal()
    {
        if (!IsTransformActive) return;
        float px = TransformPivotX;
        for (int i = 0; i < 4; i++)
            TransformQuad[i * 2] = 2f * px - TransformQuad[i * 2];
        ApplyTransformUpdate();
    }

    [RelayCommand]
    public void TransformFlipVertical()
    {
        if (!IsTransformActive) return;
        float py = TransformPivotY;
        for (int i = 0; i < 4; i++)
            TransformQuad[i * 2 + 1] = 2f * py - TransformQuad[i * 2 + 1];
        ApplyTransformUpdate();
    }

    [RelayCommand]
    public void TransformRotate90Cw() => RotateTransformQuad(MathF.PI * 0.5f);

    [RelayCommand]
    public void TransformRotate90Ccw() => RotateTransformQuad(-MathF.PI * 0.5f);

    public void NudgeTransform(float dx, float dy)
    {
        if (!IsTransformActive) return;
        for (int i = 0; i < 4; i++)
        {
            TransformQuad[i * 2] += dx;
            TransformQuad[i * 2 + 1] += dy;
        }
        TransformPivotX += dx;
        TransformPivotY += dy;
        ApplyTransformUpdate();
    }

    private void RotateTransformQuad(float radians)
    {
        if (!IsTransformActive) return;
        float c = MathF.Cos(radians);
        float s = MathF.Sin(radians);
        float px = TransformPivotX;
        float py = TransformPivotY;
        for (int i = 0; i < 4; i++)
        {
            float vx = TransformQuad[i * 2] - px;
            float vy = TransformQuad[i * 2 + 1] - py;
            TransformQuad[i * 2] = px + vx * c - vy * s;
            TransformQuad[i * 2 + 1] = py + vx * s + vy * c;
        }
        ApplyTransformUpdate();
    }

    public void ApplyTransformUpdate()
    {
        if (!IsTransformActive) return;
        _engine.Transform.Update(TransformQuad, TransformInterpolation,
            TransformPivotX, TransformPivotY, TransformHoverHandle);
        UpdateTransformInfoText();
        FlushDirtyRects();
    }

    public void ApplyTransformOverlayOnly()
    {
        if (!IsTransformActive) return;
        _engine.Transform.SetOverlay(TransformQuad, TransformPivotX, TransformPivotY, TransformHoverHandle);
        UpdateTransformInfoText();
    }

    private bool _syncingTransformAngle;

    partial void OnTransformAngleDegreesChanged(double value)
    {
        if (_syncingTransformAngle || !IsTransformActive) return;
        float curDeg = MathF.Atan2(TransformQuad[3] - TransformQuad[1], TransformQuad[2] - TransformQuad[0]) * (180f / MathF.PI);
        float deltaRad = ((float)value - curDeg) * (MathF.PI / 180f);
        if (MathF.Abs(deltaRad) > 1e-4f)
            RotateTransformQuad(deltaRad);
    }

    [RelayCommand]
    public void CommitTransform()
    {
        if (!IsTransformActive) return;
        _engine.Transform.Commit();
        IsTransformActive = false;
        TransformHoverHandle = -1;
        OnPropertyChanged(nameof(HasSelection));
        Layers.RefreshThumbnail(_engine.Layers.ActiveIndex);
        RefreshStatusAndHistory();
        FullRefreshRequested?.Invoke();
    }

    // ---- Gradient Tool (Ink Studio style multi-stop, presets, repeat, blend, RGB/Oklab) ----

    public ObservableCollection<GradientStopViewModel> GradientStops { get; } = [];
    public IReadOnlyList<string> GradientRepeatNames { get; } = ["None", "Repeat", "Mirror"];
    public string GradientStopsHeader => $"Stops ({GradientStops.Count})";

    [ObservableProperty] private int _gradientShape;          // 0=Linear, 1=Radial, 2=Reflected, 3=Conical
    [ObservableProperty] private int _gradientRepeat;         // 0=None, 1=Repeat, 2=Mirror
    [ObservableProperty] private int _gradientBlendMode;      // index into Layers.BlendModeNames
    [ObservableProperty] private int _gradientColorSpace;     // 0=RGB, 1=Oklab
    [ObservableProperty] private bool _gradientUseFgBg = true;
    [ObservableProperty] private double _gradientOpacityPercent = 100.0;
    [ObservableProperty] private bool _gradientReverse;
    [ObservableProperty] private bool _gradientDither = true;
    [ObservableProperty] private int _gradientPreviewRevision;

    public bool IsGradientLinear => GradientShape == 0;
    public bool IsGradientRadial => GradientShape == 1;
    public bool IsGradientReflected => GradientShape == 2;
    public bool IsGradientConical => GradientShape == 3;
    public string GradientColorSpaceLabel => GradientColorSpace == 1 ? "Oklab" : "RGB";

    partial void OnGradientShapeChanged(int value)
    {
        OnPropertyChanged(nameof(IsGradientLinear));
        OnPropertyChanged(nameof(IsGradientRadial));
        OnPropertyChanged(nameof(IsGradientReflected));
        OnPropertyChanged(nameof(IsGradientConical));
    }

    partial void OnGradientColorSpaceChanged(int value) => OnPropertyChanged(nameof(GradientColorSpaceLabel));

    partial void OnGradientReverseChanged(bool value) => NotifyGradientPreviewChanged();

    partial void OnGradientUseFgBgChanged(bool value)
    {
        if (value) SyncFgBgGradientStops();
        NotifyGradientPreviewChanged();
    }

    private void NotifyGradientPreviewChanged() => GradientPreviewRevision++;

    private void InitDefaultGradientStops()
    {
        GradientStops.Clear();
        GradientStops.Add(CreateStopVm(0.0, Color.ActiveColor));
        GradientStops.Add(CreateStopVm(100.0, new ColorRgba(Color.BackgroundColor.R, Color.BackgroundColor.G, Color.BackgroundColor.B, 255)));
        UpdateStopCanRemoveFlags();
        NotifyGradientPreviewChanged();
    }

    private GradientStopViewModel CreateStopVm(double posPercent, ColorRgba color) =>
        new(posPercent, color, GradientStops.Count >= 2,
            NotifyGradientPreviewChanged,
            stop =>
            {
                GradientUseFgBg = false;
                stop.RgbColor = new ColorRgba(Color.ActiveColor.R, Color.ActiveColor.G, Color.ActiveColor.B, 255);
            },
            RemoveGradientStop);

    private void UpdateStopCanRemoveFlags()
    {
        bool canRemove = GradientStops.Count > 2;
        foreach (var s in GradientStops) s.CanRemove = canRemove;
        OnPropertyChanged(nameof(GradientStopsHeader));
    }

    private void SyncFgBgGradientStops()
    {
        if (!GradientUseFgBg || GradientStops.Count < 2) return;
        var fg = Color.ActiveColor;
        var bg = Color.BackgroundColor;
        GradientStops[0].RgbColor = new ColorRgba(fg.R, fg.G, fg.B, 255);
        GradientStops[^1].RgbColor = new ColorRgba(bg.R, bg.G, bg.B, 255);
        NotifyGradientPreviewChanged();
    }

    [RelayCommand]
    public void SetGradientShape(string? param)
    {
        if (int.TryParse(param, out int s))
            GradientShape = Math.Clamp(s, 0, 3);
    }

    [RelayCommand]
    public void ToggleGradientColorSpace() =>
        GradientColorSpace = GradientColorSpace == 0 ? 1 : 0;

    [RelayCommand]
    public void AddGradientStop()
    {
        if (GradientStops.Count >= 16) return;
        // Find the widest gap between consecutive sorted stops and insert an interpolated midpoint stop.
        var ordered = GradientStops.OrderBy(s => s.PositionPercent).ToList();
        double bestPos = 50.0;
        double bestGap = -1.0;
        ColorRgba midColor = Color.ActiveColor;
        for (int i = 0; i + 1 < ordered.Count; i++)
        {
            double gap = ordered[i + 1].PositionPercent - ordered[i].PositionPercent;
            if (gap > bestGap)
            {
                bestGap = gap;
                bestPos = Math.Round((ordered[i].PositionPercent + ordered[i + 1].PositionPercent) * 0.5);
                var c0 = ordered[i].EffectiveColor;
                var c1 = ordered[i + 1].EffectiveColor;
                midColor = new ColorRgba(
                    (byte)((c0.R + c1.R) / 2),
                    (byte)((c0.G + c1.G) / 2),
                    (byte)((c0.B + c1.B) / 2),
                    (byte)((c0.A + c1.A) / 2));
            }
        }
        GradientStops.Add(CreateStopVm(bestPos, midColor));
        UpdateStopCanRemoveFlags();
        NotifyGradientPreviewChanged();
    }

    private void RemoveGradientStop(GradientStopViewModel stop)
    {
        if (GradientStops.Count <= 2) return;
        GradientStops.Remove(stop);
        UpdateStopCanRemoveFlags();
        NotifyGradientPreviewChanged();
    }

    [RelayCommand]
    public void ApplyGradientPreset(string? presetId)
    {
        GradientStops.Clear();
        switch (presetId)
        {
            case "fg_bg":
                GradientUseFgBg = true;
                GradientStops.Add(CreateStopVm(0, new ColorRgba(Color.ActiveColor.R, Color.ActiveColor.G, Color.ActiveColor.B, 255)));
                GradientStops.Add(CreateStopVm(100, new ColorRgba(Color.BackgroundColor.R, Color.BackgroundColor.G, Color.BackgroundColor.B, 255)));
                break;
            case "fg_trans":
                GradientUseFgBg = true;
                GradientStops.Add(CreateStopVm(0, new ColorRgba(Color.ActiveColor.R, Color.ActiveColor.G, Color.ActiveColor.B, 255)));
                GradientStops.Add(CreateStopVm(100, new ColorRgba(Color.ActiveColor.R, Color.ActiveColor.G, Color.ActiveColor.B, 0)));
                break;
            case "sunset":
                GradientUseFgBg = false;
                GradientStops.Add(CreateStopVm(0, new ColorRgba(0x1A, 0x10, 0x3D, 255)));
                GradientStops.Add(CreateStopVm(38, new ColorRgba(0xB8, 0x32, 0x54, 255)));
                GradientStops.Add(CreateStopVm(72, new ColorRgba(0xF2, 0x7D, 0x42, 255)));
                GradientStops.Add(CreateStopVm(100, new ColorRgba(0xFF, 0xD9, 0x7D, 255)));
                break;
            case "sky":
                GradientUseFgBg = false;
                GradientStops.Add(CreateStopVm(0, new ColorRgba(0x1C, 0x4E, 0x9C, 255)));
                GradientStops.Add(CreateStopVm(55, new ColorRgba(0x59, 0xA5, 0xE8, 255)));
                GradientStops.Add(CreateStopVm(100, new ColorRgba(0xCB, 0xE8, 0xFF, 255)));
                break;
            case "chrome":
                GradientUseFgBg = false;
                GradientStops.Add(CreateStopVm(0, new ColorRgba(0x1E, 0x24, 0x2E, 255)));
                GradientStops.Add(CreateStopVm(35, new ColorRgba(0xB8, 0xC5, 0xD6, 255)));
                GradientStops.Add(CreateStopVm(50, new ColorRgba(0xFF, 0xFF, 0xFF, 255)));
                GradientStops.Add(CreateStopVm(55, new ColorRgba(0x49, 0x58, 0x6B, 255)));
                GradientStops.Add(CreateStopVm(100, new ColorRgba(0xE2, 0xEA, 0xF2, 255)));
                break;
            case "spectrum":
                GradientUseFgBg = false;
                GradientStops.Add(CreateStopVm(0, new ColorRgba(0xFF, 0x2A, 0x2A, 255)));
                GradientStops.Add(CreateStopVm(17, new ColorRgba(0xFF, 0xA5, 0x00, 255)));
                GradientStops.Add(CreateStopVm(33, new ColorRgba(0xFF, 0xE6, 0x00, 255)));
                GradientStops.Add(CreateStopVm(50, new ColorRgba(0x28, 0xD1, 0x58, 255)));
                GradientStops.Add(CreateStopVm(67, new ColorRgba(0x28, 0xA9, 0xFF, 255)));
                GradientStops.Add(CreateStopVm(83, new ColorRgba(0x5E, 0x4B, 0xFF, 255)));
                GradientStops.Add(CreateStopVm(100, new ColorRgba(0xE0, 0x38, 0xE0, 255)));
                break;
            default:
                InitDefaultGradientStops();
                return;
        }
        UpdateStopCanRemoveFlags();
        NotifyGradientPreviewChanged();
    }

    public GradientStop[] BuildEffectiveGradientStops()
    {
        if (GradientStops.Count < 2)
            InitDefaultGradientStops();

        var arr = new GradientStop[GradientStops.Count];
        for (int i = 0; i < GradientStops.Count; i++)
        {
            var s = GradientStops[i];
            var col = s.EffectiveColor;
            if (GradientUseFgBg && i == 0)
                col = new ColorRgba(Color.ActiveColor.R, Color.ActiveColor.G, Color.ActiveColor.B, col.A);
            else if (GradientUseFgBg && i == GradientStops.Count - 1)
                col = new ColorRgba(Color.BackgroundColor.R, Color.BackgroundColor.G, Color.BackgroundColor.B, col.A);
            arr[i] = new GradientStop((float)Math.Clamp(s.PositionPercent / 100.0, 0.0, 1.0), col);
        }
        return arr;
    }

    public bool IsGradientDragging { get; private set; }
    public (double X, double Y) GradientStartDoc { get; private set; }
    public (double X, double Y) GradientEndDoc { get; private set; }

    public void BeginGradientDrag(double docX, double docY)
    {
        IsGradientDragging = true;
        GradientStartDoc = (docX, docY);
        GradientEndDoc = (docX, docY);
    }

    public void UpdateGradientDrag(double docX, double docY, bool snap15Deg)
    {
        if (!IsGradientDragging) return;
        if (snap15Deg)
        {
            double dx = docX - GradientStartDoc.X;
            double dy = docY - GradientStartDoc.Y;
            double len = Math.Sqrt(dx * dx + dy * dy);
            if (len > 1e-4)
            {
                double deg = Math.Atan2(dy, dx) * (180.0 / Math.PI);
                double snappedRad = Math.Round(deg / 15.0) * 15.0 * (Math.PI / 180.0);
                docX = GradientStartDoc.X + Math.Cos(snappedRad) * len;
                docY = GradientStartDoc.Y + Math.Sin(snappedRad) * len;
            }
        }
        GradientEndDoc = (docX, docY);
    }

    public void CommitGradientDrag()
    {
        if (!IsGradientDragging) return;
        IsGradientDragging = false;

        double dx = GradientEndDoc.X - GradientStartDoc.X;
        double dy = GradientEndDoc.Y - GradientStartDoc.Y;
        if (dx * dx + dy * dy < 1.0) return;

        var stops = BuildEffectiveGradientStops();
        float opacity = (float)Math.Clamp(GradientOpacityPercent / 100.0, 0.01, 1.0);
        if (_engine.Strokes.ApplyGradient(
                (float)GradientStartDoc.X, (float)GradientStartDoc.Y,
                (float)GradientEndDoc.X, (float)GradientEndDoc.Y,
                stops,
                (GradientShape)Math.Clamp(GradientShape, 0, 3),
                (GradientRepeat)Math.Clamp(GradientRepeat, 0, 2),
                GradientBlendMode,
                (GradientColorSpace)Math.Clamp(GradientColorSpace, 0, 1),
                opacity, GradientReverse, GradientDither))
        {
            Layers.RefreshThumbnail(_engine.Layers.ActiveIndex);
            RefreshStatusAndHistory();
            FlushDirtyRects();
        }
    }

    public void CancelGradientDrag() => IsGradientDragging = false;

    // ---- Filters (Destructive Gaussian Blur) & Non-Destructive Correction Layers ----

    [RelayCommand]
    public void OpenGaussianBlur()
    {
        if (!HasOpenDocument) return;
        if (IsTransformActive) CommitTransform();
        if (IsStrokeInFlight) FinishCanvasAction();
        GaussianBlurRequested?.Invoke();
    }

    public bool BeginGaussianBlurSession() => _engine.BeginGaussianBlur();

    public void PreviewGaussianBlur(float radiusPx)
    {
        _engine.PreviewGaussianBlur(radiusPx);
        FullRefreshRequested?.Invoke();
    }

    public void CommitGaussianBlur()
    {
        _engine.CommitGaussianBlur();
        Layers.RefreshThumbnail(_engine.Layers.ActiveIndex);
        RefreshStatusAndHistory();
        FullRefreshRequested?.Invoke();
    }

    public void CancelGaussianBlur()
    {
        _engine.CancelGaussianBlur();
        FullRefreshRequested?.Invoke();
    }

    [RelayCommand]
    public void NewCorrectionHueSat() { if (HasOpenDocument) NewCorrectionLayerRequested?.Invoke(CorrectionKind.HueSaturation); }

    [RelayCommand]
    public void NewCorrectionBrightnessContrast() { if (HasOpenDocument) NewCorrectionLayerRequested?.Invoke(CorrectionKind.BrightnessContrast); }

    [RelayCommand]
    public void NewCorrectionLevels() { if (HasOpenDocument) NewCorrectionLayerRequested?.Invoke(CorrectionKind.Levels); }

    [RelayCommand]
    public void NewCorrectionInvert()
    {
        if (!HasOpenDocument) return;
        if (IsTransformActive) CommitTransform();
        if (IsStrokeInFlight) FinishCanvasAction();
        int idx = _engine.Layers.AddCorrectionLayer(CorrectionParams.DefaultFor(CorrectionKind.Invert));
        if (idx >= 0)
        {
            Layers.Refresh();
            RefreshStatusAndHistory();
            FullRefreshRequested?.Invoke();
        }
    }

    public int CreateCorrectionLayerForEditing(CorrectionKind kind)
    {
        if (IsTransformActive) CommitTransform();
        if (IsStrokeInFlight) FinishCanvasAction();
        int idx = _engine.Layers.AddCorrectionLayer(CorrectionParams.DefaultFor(kind));
        if (idx >= 0)
        {
            Layers.Refresh();
            RefreshStatusAndHistory();
            FullRefreshRequested?.Invoke();
        }
        return idx;
    }

    public CorrectionParams GetCorrectionLayerParams(int index) =>
        _engine.Layers.GetCorrectionParams(index);

    public void PreviewCorrectionLayer(int index, CorrectionParams p)
    {
        _engine.Layers.SetCorrectionParams(index, p, recordUndo: false);
        FullRefreshRequested?.Invoke();
    }

    public void CommitCorrectionLayerEdit(int index, CorrectionParams original, CorrectionParams updated)
    {
        // Restore original momentarily without undo, then apply updated with undo so Ctrl+Z jumps straight back.
        _engine.Layers.SetCorrectionParams(index, original, recordUndo: false);
        _engine.Layers.SetCorrectionParams(index, updated, recordUndo: true);
        RefreshStatusAndHistory();
        FullRefreshRequested?.Invoke();
    }

    // ---- Canvas / Image Geometry (CSP-style Image Resolution, Canvas Size, Crop, Rotate/Flip Canvas) ----

    public int DocumentWidth => _engine.Width;
    public int DocumentHeight => _engine.Height;
    public double DocumentDpi => _engine.Dpi;

    [RelayCommand]
    public void OpenImageResolution() { if (HasOpenDocument) ImageResolutionRequested?.Invoke(); }

    [RelayCommand]
    public void OpenCanvasSize() { if (HasOpenDocument) CanvasSizeRequested?.Invoke(); }

    public void ApplyImageResolution(int newWidth, int newHeight, double newDpi,
                                     ResizeInterpolation interp, bool resamplePixels)
    {
        if (IsTransformActive) CommitTransform();
        if (!_engine.ResizeImage(newWidth, newHeight, newDpi, interp, resamplePixels)) return;
        AfterCanvasGeometryChanged(fitView: resamplePixels);
    }

    public void ApplyCanvasSize(int newWidth, int newHeight, int offsetX, int offsetY)
    {
        if (IsTransformActive) CommitTransform();
        if (!_engine.ResizeCanvas(newWidth, newHeight, offsetX, offsetY)) return;
        AfterCanvasGeometryChanged(fitView: true);
    }

    [RelayCommand]
    public void CropToSelection()
    {
        if (!HasOpenDocument) return;
        if (IsTransformActive) CommitTransform();
        if (!_engine.CropToSelection()) return;
        AfterCanvasGeometryChanged(fitView: true);
    }

    [RelayCommand]
    public void RotateCanvas90Cw() => ApplyCanvasTransform(CanvasTransformOp.Rotate90CW, fitView: true);

    [RelayCommand]
    public void RotateCanvas180() => ApplyCanvasTransform(CanvasTransformOp.Rotate180, fitView: false);

    [RelayCommand]
    public void RotateCanvas90Ccw() => ApplyCanvasTransform(CanvasTransformOp.Rotate90CCW, fitView: true);

    [RelayCommand]
    public void FlipCanvasHorizontal() => ApplyCanvasTransform(CanvasTransformOp.FlipHorizontal, fitView: false);

    [RelayCommand]
    public void FlipCanvasVertical() => ApplyCanvasTransform(CanvasTransformOp.FlipVertical, fitView: false);

    private void ApplyCanvasTransform(CanvasTransformOp op, bool fitView)
    {
        if (!HasOpenDocument) return;
        if (IsTransformActive) CommitTransform();
        if (!_engine.TransformCanvas(op)) return;
        AfterCanvasGeometryChanged(fitView);
    }

    private void AfterCanvasGeometryChanged(bool fitView)
    {
        LastStrokeEndDoc = null;
        OnPropertyChanged(nameof(HasSelection));
        OnPropertyChanged(nameof(DocumentWidth));
        OnPropertyChanged(nameof(DocumentHeight));
        OnPropertyChanged(nameof(DocumentDpi));
        Layers.Refresh();
        RefreshStatusAndHistory();
        FullRefreshRequested?.Invoke();
        if (fitView) ViewportFitRequested?.Invoke();
    }

    [RelayCommand]
    public void CancelTransform()
    {
        if (!IsTransformActive) return;
        _engine.Transform.Cancel();
        IsTransformActive = false;
        TransformHoverHandle = -1;
        Layers.RefreshThumbnail(_engine.Layers.ActiveIndex);
        RefreshStatusAndHistory();
        FullRefreshRequested?.Invoke();
    }

    private void ResetTransformQuadToBounds()
    {
        float x0 = TransformSourceBounds.X;
        float y0 = TransformSourceBounds.Y;
        float x1 = x0 + TransformSourceBounds.Width;
        float y1 = y0 + TransformSourceBounds.Height;
        TransformQuad[0] = x0; TransformQuad[1] = y0; // TL
        TransformQuad[2] = x1; TransformQuad[3] = y0; // TR
        TransformQuad[4] = x1; TransformQuad[5] = y1; // BR
        TransformQuad[6] = x0; TransformQuad[7] = y1; // BL
        TransformPivotX = 0.5f * (x0 + x1);
        TransformPivotY = 0.5f * (y0 + y1);
        UpdateTransformInfoText();
    }

    private void UpdateTransformInfoText()
    {
        float twx = TransformQuad[2] - TransformQuad[0], twy = TransformQuad[3] - TransformQuad[1];
        float lhx = TransformQuad[6] - TransformQuad[0], lhy = TransformQuad[7] - TransformQuad[1];
        float topW = MathF.Sqrt(twx * twx + twy * twy);
        float leftH = MathF.Sqrt(lhx * lhx + lhy * lhy);
        float angleDeg = MathF.Atan2(twy, twx) * (180f / MathF.PI);
        _syncingTransformAngle = true;
        TransformAngleDegrees = Math.Round(angleDeg, 1);
        _syncingTransformAngle = false;
        float scaleX = TransformSourceBounds.Width > 0 ? (topW / TransformSourceBounds.Width) * 100f : 100f;
        float scaleY = TransformSourceBounds.Height > 0 ? (leftH / TransformSourceBounds.Height) * 100f : 100f;
        TransformInfoText = $"W: {topW:0}px ({scaleX:0}%)   H: {leftH:0}px ({scaleY:0}%)   Rot: {angleDeg:0.0}°";
    }

    private void FlushDirtyRects()
    {
        if (DirectGpuPresentActive)
        {
            GpuPresentRequested?.Invoke();
            return;
        }
        var rects = _engine.Surface.TakeDirtyRects();
        if (rects.Count > 0)
            DirtyRectsAvailable?.Invoke(rects);
    }

    // A layer this build cannot draw is not a paint target either; the notice says why.
    private bool CanPaintActiveLayer()
    {
        LayerItemViewModel? active = Layers.SelectedLayer;
        if (active is null || active.Support == LayerSupport.Full) return true;
        Status.ShowNotice($"'{active.Name}' is not supported yet: {active.SupportTooltip}");
        return false;
    }

    private void RefreshStatusAndHistory()
    {
        CanUndo = _engine.CanUndo || IsStrokeInFlight;
        CanRedo = _engine.CanRedo;
        UndoCommand.NotifyCanExecuteChanged();
        RedoCommand.NotifyCanExecuteChanged();

        if (ActiveTab is not null)
        {
            ActiveTab.DocumentPath = DocumentPath;
            ActiveTab.DocumentName = DocumentName;
            ActiveTab.IsModified = _engine.IsModified;
        }

        string activeName = Layers.SelectedLayer?.Name ?? "Layer 1";
        Status.UpdateDocument(_engine.Width, _engine.Height, _engine.Dpi, _engine.IsModified, activeName,
            DocumentName, _engine.Format.Name);
        Status.UpdateZoom(Viewport.Zoom);
    }
}
