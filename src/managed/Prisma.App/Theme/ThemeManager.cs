using System.Runtime.InteropServices;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Media;
using Avalonia.Styling;

namespace Prisma.App.Theme;

public sealed record ThemePreset(
    string Id,
    string DisplayName,
    string Description,
    bool IsLight,
    string Bg,
    string Chrome,
    string CanvasBg,
    string PanelBg,
    string PanelHeader,
    string SurfaceRaised,
    string Border,
    string BorderSubtle,
    string BorderStrong,
    string InputBg,
    string InputBorder,
    string Hover,
    string Pressed,
    string Text,
    string Muted,
    string Disabled,
    string Icon);

public sealed record AccentPreset(
    string Id,
    string DisplayName,
    string Accent,
    string AccentHover,
    string DarkSelectedBg,
    string DarkSelectedBorder,
    string LightSelectedBg,
    string LightSelectedBorder);

/// <summary>
/// Single source of truth for application theming. Updating a preset or calling Apply()
/// live-updates every DynamicResource brush and Avalonia ThemeVariant across all open windows.
/// </summary>
public static partial class ThemeManager
{
    [LibraryImport("dwmapi.dll")]
    private static partial int DwmSetWindowAttribute(IntPtr hwnd, int attr, ref int attrValue, int attrSize);

    [LibraryImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static partial bool SetWindowPos(IntPtr hWnd, IntPtr hWndInsertAfter, int x, int y, int cx, int cy, uint uFlags);

    [LibraryImport("user32.dll", EntryPoint = "SetClassLongPtrW")]
    private static partial nint SetClassLongPtr(IntPtr hWnd, int nIndex, nint dwNewLong);

    [LibraryImport("gdi32.dll")]
    private static partial nint CreateSolidBrush(uint colorRef);

    [LibraryImport("gdi32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static partial bool DeleteObject(nint hObject);

    private static nint s_darkBgBrush;
    private static uint s_darkBgColorRef;

    private static nint GetOrCreateBgBrush(uint colorRef)
    {
        if (s_darkBgBrush != 0 && s_darkBgColorRef == colorRef)
            return s_darkBgBrush;
        nint old = s_darkBgBrush;
        s_darkBgBrush = CreateSolidBrush(colorRef);
        s_darkBgColorRef = colorRef;
        if (old != 0) _ = DeleteObject(old);
        return s_darkBgBrush;
    }

    /// <summary>
    /// Pre-configures a Win32 window BEFORE Show() with a theme-matched GDI background brush
    /// (preventing white WM_ERASEBKGND flashes on open/resize), DWM dark frame attributes,
    /// and optional DWM cloaking until the first Skia frame is fully painted.
    /// </summary>
    public static void PrepareWindowBeforeShow(Window window, bool cloakUntilFirstFrame = true)
    {
        if (!OperatingSystem.IsWindows()) return;
        if (window.TryGetPlatformHandle()?.Handle is not { } hwnd || hwnd == IntPtr.Zero) return;

        var preset = Themes.FirstOrDefault(t => t.Id == CurrentThemeId) ?? Themes[0];
        var bgCol = Color.Parse(preset.Bg);
        uint bgColorRef = (uint)(bgCol.R | (bgCol.G << 8) | (bgCol.B << 16));
        nint brush = GetOrCreateBgBrush(bgColorRef);
        if (brush != 0)
            _ = SetClassLongPtr(hwnd, -10 /* GCLP_HBRBACKGROUND */, brush);

        ApplyWindowFrame(window);

        if (cloakUntilFirstFrame)
        {
            int cloak = 1;
            _ = DwmSetWindowAttribute(hwnd, 13 /* DWMWA_CLOAK */, ref cloak, sizeof(int));
        }
    }

    public static void UncloakWindow(Window window)
    {
        if (!OperatingSystem.IsWindows()) return;
        if (window.TryGetPlatformHandle()?.Handle is not { } hwnd || hwnd == IntPtr.Zero) return;
        int cloak = 0;
        _ = DwmSetWindowAttribute(hwnd, 13 /* DWMWA_CLOAK */, ref cloak, sizeof(int));
    }

    /// <summary>
    /// Syncs Windows DWM dark/light frame &amp; border color immediately (SWP_FRAMECHANGED)
    /// so windows never flash white or stay stale until clicked.
    /// </summary>
    public static void ApplyWindowFrame(Window window)
    {
        if (!OperatingSystem.IsWindows()) return;
        if (window.TryGetPlatformHandle()?.Handle is not { } hwnd || hwnd == IntPtr.Zero) return;
        var preset = Themes.FirstOrDefault(t => t.Id == CurrentThemeId) ?? Themes[0];
        int dark = preset.IsLight ? 0 : 1;
        _ = DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, ref dark, sizeof(int));

        var bgCol = Color.Parse(preset.Bg);
        uint bgColorRef = (uint)(bgCol.R | (bgCol.G << 8) | (bgCol.B << 16));
        nint brush = GetOrCreateBgBrush(bgColorRef);
        if (brush != 0)
            _ = SetClassLongPtr(hwnd, -10 /* GCLP_HBRBACKGROUND */, brush);

        var borderCol = Color.Parse(preset.BorderStrong);
        int borderColorRef = borderCol.R | (borderCol.G << 8) | (borderCol.B << 16);
        _ = DwmSetWindowAttribute(hwnd, 34 /* DWMWA_BORDER_COLOR */, ref borderColorRef, sizeof(int));

        var chromeCol = Color.Parse(preset.Chrome);
        int captionColorRef = chromeCol.R | (chromeCol.G << 8) | (chromeCol.B << 16);
        _ = DwmSetWindowAttribute(hwnd, 35 /* DWMWA_CAPTION_COLOR */, ref captionColorRef, sizeof(int));

        // Force DWM/Win32 to flush the new non-client frame attributes immediately without waiting for focus/click.
        const uint SWP_NOSIZE = 0x0001;
        const uint SWP_NOMOVE = 0x0002;
        const uint SWP_NOZORDER = 0x0004;
        const uint SWP_NOACTIVATE = 0x0010;
        const uint SWP_FRAMECHANGED = 0x0020;
        _ = SetWindowPos(hwnd, IntPtr.Zero, 0, 0, 0, 0,
            SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    public static IReadOnlyList<ThemePreset> Themes { get; } =
    [
        new(
            Id: "obsidian",
            DisplayName: "Obsidian Dark",
            Description: "Deep neutral dark studio palette",
            IsLight: false,
            Bg: "#141414",
            Chrome: "#1C1C1C",
            CanvasBg: "#121212",
            PanelBg: "#1E1E1E",
            PanelHeader: "#242424",
            SurfaceRaised: "#262626",
            Border: "#2C2C2C",
            BorderSubtle: "#252525",
            BorderStrong: "#404040",
            InputBg: "#161616",
            InputBorder: "#363636",
            Hover: "#2D2D2D",
            Pressed: "#383838",
            Text: "#DCDCDC",
            Muted: "#8A8A8A",
            Disabled: "#505050",
            Icon: "#C8C8C8"),

        new(
            Id: "graphite",
            DisplayName: "Graphite Studio",
            Description: "Medium-dark neutral grey (CSP / Blender style)",
            IsLight: false,
            Bg: "#232326",
            Chrome: "#2B2B2F",
            CanvasBg: "#1D1D20",
            PanelBg: "#313136",
            PanelHeader: "#38383E",
            SurfaceRaised: "#3B3B42",
            Border: "#45454D",
            BorderSubtle: "#3D3D44",
            BorderStrong: "#5A5A64",
            InputBg: "#252529",
            InputBorder: "#4C4C55",
            Hover: "#42424A",
            Pressed: "#4E4E58",
            Text: "#E6E6EA",
            Muted: "#A2A2AC",
            Disabled: "#686872",
            Icon: "#D4D4DC"),

        new(
            Id: "light",
            DisplayName: "Light Studio",
            Description: "Clean neutral light workspace",
            IsLight: true,
            Bg: "#DCDCE0",
            Chrome: "#E7E7EB",
            CanvasBg: "#CFCFD5",
            PanelBg: "#EFEFF2",
            PanelHeader: "#E4E4E8",
            SurfaceRaised: "#F7F7FA",
            Border: "#C8C8D0",
            BorderSubtle: "#D6D6DC",
            BorderStrong: "#A8A8B2",
            InputBg: "#FFFFFF",
            InputBorder: "#BEBEC8",
            Hover: "#DCDCE3",
            Pressed: "#CFCFD8",
            Text: "#1E1E22",
            Muted: "#5E5E68",
            Disabled: "#9C9CA6",
            Icon: "#34343C")
    ];

    public static IReadOnlyList<AccentPreset> Accents { get; } =
    [
        new("blue",   "Studio Blue", "#5B8DD6", "#6E9EE4", "#2C466D", "#4E7BBF", "#D2E2FA", "#4A7EC9"),
        new("teal",   "Cyan Teal",   "#3AA89E", "#4ABCB1", "#1F4D49", "#35968D", "#CDEEEB", "#2D948B"),
        new("violet", "Iris Violet", "#8772E0", "#9A86EE", "#3D326B", "#735EC9", "#E2DCFA", "#705CC7"),
        new("amber",  "Warm Amber",  "#D48E3A", "#E39F4D", "#5E401C", "#B87A2F", "#F7E5CE", "#BE7D2D"),
        new("rose",   "Crimson",     "#D45A76", "#E36D88", "#5E2735", "#B84C66", "#F7D5DD", "#BD4D67"),
    ];

    public static string CurrentThemeId { get; private set; } = "obsidian";
    public static string CurrentAccentId { get; private set; } = "blue";

    public static void Apply(string? themeId, string? accentId)
    {
        var theme = Themes.FirstOrDefault(t => string.Equals(t.Id, themeId, StringComparison.OrdinalIgnoreCase))
                    ?? Themes[0];
        var accent = Accents.FirstOrDefault(a => string.Equals(a.Id, accentId, StringComparison.OrdinalIgnoreCase))
                     ?? Accents[0];

        CurrentThemeId = theme.Id;
        CurrentAccentId = accent.Id;

        var app = Avalonia.Application.Current;
        if (app is null) return;

        app.RequestedThemeVariant = theme.IsLight ? ThemeVariant.Light : ThemeVariant.Dark;

        var res = app.Resources;
        SetColorAndBrush(res, "Bg", theme.Bg);
        SetColorAndBrush(res, "Chrome", theme.Chrome);
        SetColorAndBrush(res, "CanvasBg", theme.CanvasBg);
        SetColorAndBrush(res, "PanelBg", theme.PanelBg);
        SetColorAndBrush(res, "PanelHeader", theme.PanelHeader);
        SetColorAndBrush(res, "SurfaceRaised", theme.SurfaceRaised);
        SetColorAndBrush(res, "Border", theme.Border);
        SetColorAndBrush(res, "BorderSubtle", theme.BorderSubtle);
        SetColorAndBrush(res, "BorderStrong", theme.BorderStrong);
        SetColorAndBrush(res, "InputBg", theme.InputBg);
        SetColorAndBrush(res, "InputBorder", theme.InputBorder);
        SetColorAndBrush(res, "Hover", theme.Hover);
        SetColorAndBrush(res, "Pressed", theme.Pressed);
        SetColorAndBrush(res, "Text", theme.Text);
        SetColorAndBrush(res, "Muted", theme.Muted);
        SetColorAndBrush(res, "Disabled", theme.Disabled);
        SetColorAndBrush(res, "Icon", theme.Icon);

        SetColorAndBrush(res, "Accent", accent.Accent);
        SetColorAndBrush(res, "AccentHover", accent.AccentHover);
        SetColorAndBrush(res, "AccentText", "#FFFFFF");
        SetColorAndBrush(res, "SelectedBg", theme.IsLight ? accent.LightSelectedBg : accent.DarkSelectedBg);
        SetColorAndBrush(res, "SelectedBorder", theme.IsLight ? accent.LightSelectedBorder : accent.DarkSelectedBorder);
        SetColorAndBrush(res, "ClipBar", "#4FB477");
        SetColorAndBrush(res, "FolderIcon", theme.IsLight ? "#B5862A" : "#D6B26E");

        if (app.ApplicationLifetime is Avalonia.Controls.ApplicationLifetimes.IClassicDesktopStyleApplicationLifetime desktop)
        {
            foreach (var win in desktop.Windows)
                ApplyWindowFrame(win);
        }
    }

    private static void SetColorAndBrush(IResourceDictionary res, string token, string hex)
    {
        var color = Color.Parse(hex);
        res[$"Color.{token}"] = color;
        res[$"Brush.{token}"] = new SolidColorBrush(color);
    }
}
