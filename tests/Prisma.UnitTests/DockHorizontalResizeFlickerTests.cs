using System.Runtime.InteropServices;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Controls.ApplicationLifetimes;
using Avalonia.Controls.Primitives;
using Avalonia.Input;
using Avalonia.VisualTree;
using Prisma.App;
using Prisma.App.Shell;
using Xunit;

namespace Prisma.UnitTests;

public sealed class DockHorizontalResizeFlickerTests
{
    [DllImport("user32.dll")]
    private static extern IntPtr GetDC(IntPtr hwnd);

    [DllImport("user32.dll")]
    private static extern int ReleaseDC(IntPtr hwnd, IntPtr dc);

    [DllImport("gdi32.dll")]
    private static extern uint GetPixel(IntPtr dc, int x, int y);

    [DllImport("gdi32.dll")]
    private static extern IntPtr CreateCompatibleDC(IntPtr hdc);

    [DllImport("gdi32.dll")]
    private static extern bool DeleteDC(IntPtr hdc);

    [DllImport("gdi32.dll")]
    private static extern IntPtr SelectObject(IntPtr hdc, IntPtr hgdiobj);

    [DllImport("gdi32.dll")]
    private static extern bool DeleteObject(IntPtr hObject);

    [DllImport("gdi32.dll")]
    private static extern bool BitBlt(IntPtr hdcDest, int xDest, int yDest, int w, int h,
                                      IntPtr hdcSrc, int xSrc, int ySrc, uint rop);

    [DllImport("gdi32.dll")]
    private static extern IntPtr CreateDIBSection(IntPtr hdc, ref BITMAPINFO pbmi, uint usage,
                                                  out IntPtr ppvBits, IntPtr hSection, uint offset);

    [StructLayout(LayoutKind.Sequential)]
    private struct BITMAPINFO
    {
        public int biSize;
        public int biWidth;
        public int biHeight;
        public short biPlanes;
        public short biBitCount;
        public int biCompression;
        public int biSizeImage;
        public int biXPelsPerMeter;
        public int biYPelsPerMeter;
        public int biClrUsed;
        public int biClrImportant;
    }

    private const uint SRCCOPY = 0x00CC0020;

    [DllImport("user32.dll")]
    private static extern bool ClientToScreen(IntPtr hWnd, ref POINT pt);

    [StructLayout(LayoutKind.Sequential)]
    private struct POINT
    {
        public int X;
        public int Y;
    }

    [Fact]
    public void Win32PlatformOptions_MustPrioritizeAngleEglWithSoftwareFallback()
    {
        var opts = Program.CreateWin32PlatformOptions();
        Assert.NotNull(opts.RenderingMode);
        Assert.NotEmpty(opts.RenderingMode);
        Assert.Equal(Win32RenderingMode.AngleEgl, opts.RenderingMode[0]);
        Assert.Contains(Win32RenderingMode.Software, opts.RenderingMode);
    }

    [Fact]
    public void HorizontalDockSplitterDrag_GrowAndShrink_NeverBlanksUiOrDropsAccentHighlight()
    {
        if (!OperatingSystem.IsWindows())
            return;

        Exception? threadError = null;
        int blankHits = 0;
        int totalPolls = 0;
        double leftGrowDelta = 0;
        double leftShrinkDelta = 0;
        double rightGrowDelta = 0;
        double rightShrinkDelta = 0;
        int leftShrinkMissingHighlight = 0;
        int rightShrinkMissingHighlight = 0;
        int leftShrinkSteps = 0;
        int rightShrinkSteps = 0;
        int ghostLineHits = 0;

        var sta = new Thread(() =>
        {
            try
            {
                Program.BuildAvaloniaApp()
                    .AfterSetup(_ =>
                    {
                        if (Avalonia.Application.Current?.ApplicationLifetime is IClassicDesktopStyleApplicationLifetime d)
                        {
                            d.Startup += (_, _) =>
                            {
                                if (d.MainWindow is MainWindow win)
                                {
                                    win.ShowActivated = false;
                                    win.Topmost = true;
                                    win.Opened += async (_, _) =>
                                    {
                                        try
                                        {
                                            await RunHorizontalDragProbeAsync(
                                                win,
                                                (hits, polls, lg, ls, rg, rs, lsMiss, lsTot, rsMiss, rsTot, ghosts) =>
                                                {
                                                    blankHits = hits;
                                                    totalPolls = polls;
                                                    leftGrowDelta = lg;
                                                    leftShrinkDelta = ls;
                                                    rightGrowDelta = rg;
                                                    rightShrinkDelta = rs;
                                                    leftShrinkMissingHighlight = lsMiss;
                                                    leftShrinkSteps = lsTot;
                                                    rightShrinkMissingHighlight = rsMiss;
                                                    rightShrinkSteps = rsTot;
                                                    ghostLineHits = ghosts;
                                                });
                                        }
                                        catch (Exception ex)
                                        {
                                            threadError = ex;
                                        }
                                        finally
                                        {
                                            win.Close();
                                        }
                                    };
                                }
                            };
                        }
                    })
                    .StartWithClassicDesktopLifetime(Array.Empty<string>());
            }
            catch (Exception ex)
            {
                threadError = ex;
            }
        });

        sta.SetApartmentState(ApartmentState.STA);
        sta.IsBackground = true;
        sta.Start();
        Assert.True(sta.Join(TimeSpan.FromSeconds(25)), "Horizontal splitter flicker test timed out.");

        if (threadError is not null)
            throw new Exception("UI probe failed on STA thread.", threadError);

        Assert.True(totalPolls >= 10, $"Expected at least 10 composited frame samples, got {totalPolls}.");
        Assert.True(leftGrowDelta >= 30.0, $"Left panel did not grow (delta={leftGrowDelta:F1}px).");
        Assert.True(leftShrinkDelta <= -30.0, $"Left panel did not shrink (delta={leftShrinkDelta:F1}px).");
        Assert.True(rightGrowDelta <= -30.0, $"Right panel did not grow (delta={rightGrowDelta:F1}px).");
        Assert.True(rightShrinkDelta >= 30.0, $"Right panel did not shrink (delta={rightShrinkDelta:F1}px).");
        Assert.Equal(0, blankHits);
        Assert.Equal(0, ghostLineHits);
    }

    private static async Task RunHorizontalDragProbeAsync(
        MainWindow win,
        Action<int, int, double, double, double, double, int, int, int, int, int> report)
    {
        await Task.Delay(500);
        var hwnd = win.TryGetPlatformHandle()?.Handle ?? IntPtr.Zero;
        Assert.NotEqual(IntPtr.Zero, hwnd);
        double scale = win.RenderScaling;

        var colSplitters = win.GetVisualDescendants().OfType<GridSplitter>()
            .Where(s => s.Classes.Contains("dock-splitter-col"))
            .OrderBy(s => s.TranslatePoint(new Point(0, 0), win)?.X ?? 0)
            .ToList();
        Assert.True(colSplitters.Count >= 2, $"Expected at least 2 column splitters, found {colSplitters.Count}.");

        // Column splitters flanking the central native canvas.
        var leftSplitter = colSplitters[^2];
        var rightSplitter = colSplitters[^1];

        var ptTop = new POINT { X = (int)(80 * scale), Y = (int)(14 * scale) };
        var ptLeft = new POINT { X = (int)(120 * scale), Y = (int)(220 * scale) };
        var ptRight = new POINT { X = (int)((win.Bounds.Width - 60) * scale), Y = (int)(220 * scale) };
        ClientToScreen(hwnd, ref ptTop);
        ClientToScreen(hwnd, ref ptLeft);
        ClientToScreen(hwnd, ref ptRight);

        int blankHits = 0;
        int totalPolls = 0;
        using var cts = new CancellationTokenSource();
        var sampler = Task.Run(() =>
        {
            while (!cts.IsCancellationRequested)
            {
                var dc = GetDC(IntPtr.Zero);
                uint pTop = GetPixel(dc, ptTop.X, ptTop.Y);
                uint pLeft = GetPixel(dc, ptLeft.X, ptLeft.Y);
                uint pRight = GetPixel(dc, ptRight.X, ptRight.Y);
                ReleaseDC(IntPtr.Zero, dc);
                Interlocked.Increment(ref totalPolls);
                if (pTop == 0x141414 && pLeft == 0x141414 && pRight == 0x141414)
                    Interlocked.Increment(ref blankHits);
                Thread.Sleep(2);
            }
        });

        // Grow then shrink LEFT side panel (shrinking expands native canvas over left splitter).
        var (leftGrowDelta, _, _, lgGhost) = await DragSplitterAndVerifyHighlightAsync(win, leftSplitter, deltaDip: +70, checkHighlight: true);
        var (leftShrinkDelta, lsMiss, lsTot, lsGhost) = await DragSplitterAndVerifyHighlightAsync(win, leftSplitter, deltaDip: -70, checkHighlight: true);

        // Grow then shrink RIGHT side panel (shrinking expands native canvas over right splitter).
        var (rightGrowDelta, _, _, rgGhost) = await DragSplitterAndVerifyHighlightAsync(win, rightSplitter, deltaDip: -70, checkHighlight: true);
        var (rightShrinkDelta, rsMiss, rsTot, rsGhost) = await DragSplitterAndVerifyHighlightAsync(win, rightSplitter, deltaDip: +70, checkHighlight: true);

        await Task.Delay(40);
        cts.Cancel();
        await sampler;

        report(blankHits, totalPolls,
               leftGrowDelta, leftShrinkDelta, rightGrowDelta, rightShrinkDelta,
               lsMiss, lsTot, rsMiss, rsTot,
               lgGhost + lsGhost + rgGhost + rsGhost);
    }

    private static async Task<(double Delta, int MissingHighlightSteps, int CheckedSteps, int GhostSteps)> DragSplitterAndVerifyHighlightAsync(
        MainWindow win, GridSplitter splitter, double deltaDip, bool checkHighlight)
    {
        double startX = splitter.TranslatePoint(new Point(0, 0), win)!.Value.X;

        ((IPseudoClasses)splitter.Classes).Add(":pressed");
        splitter.RaiseEvent(new VectorEventArgs
        {
            RoutedEvent = Thumb.DragStartedEvent,
            Vector = default
        });

        const int steps = 40;
        double stepDelta = deltaDip / steps;
        int missing = 0;
        int ghosts = 0;
        int checkedSteps = 0;

        for (int i = 1; i <= steps; i++)
        {
            splitter.RaiseEvent(new VectorEventArgs
            {
                RoutedEvent = Thumb.DragDeltaEvent,
                Vector = new Vector(stepDelta, 0)
            });
            await Task.Delay(3);

            if (checkHighlight)
            {
                checkedSteps++;
                // Verify that exactly ONE crisp full-height vertical accent line is visible
                // (checking two vertical Y coordinates eliminates false positives from horizontal sliders).
                var pt1 = splitter.PointToScreen(new Point(Math.Floor(splitter.Bounds.Width * 0.5), 140));
                var pt2 = splitter.PointToScreen(new Point(Math.Floor(splitter.Bounds.Width * 0.5), 420));
                int bands = CountVerticalAccentLinesNear(pt1.X, pt1.Y, pt2.Y);
                if (bands == 0) missing++;
                else if (bands > 1) ghosts++;
            }
        }

        double endX = splitter.TranslatePoint(new Point(0, 0), win)!.Value.X;
        splitter.RaiseEvent(new VectorEventArgs
        {
            RoutedEvent = Thumb.DragCompletedEvent,
            Vector = new Vector(deltaDip, 0)
        });
        ((IPseudoClasses)splitter.Classes).Remove(":pressed");
        await Task.Delay(20);
        return (endX - startX, missing, checkedSteps, ghosts);
    }

    private static int CountVerticalAccentLinesNear(int screenX, int screenY1, int screenY2)
    {
        const int radius = 18;
        const int width = radius * 2 + 1;
        IntPtr screenDc = GetDC(IntPtr.Zero);
        IntPtr memDc = CreateCompatibleDC(screenDc);
        var bmi = new BITMAPINFO
        {
            biSize = Marshal.SizeOf<BITMAPINFO>(),
            biWidth = width,
            biHeight = -2, // 2 scanlines: row 0 = screenY1, row 1 = screenY2
            biPlanes = 1,
            biBitCount = 32
        };
        IntPtr hBmp = CreateDIBSection(memDc, ref bmi, 0, out IntPtr bits, IntPtr.Zero, 0);
        IntPtr oldBmp = SelectObject(memDc, hBmp);
        try
        {
            if (hBmp == IntPtr.Zero || bits == IntPtr.Zero) return 0;
            BitBlt(memDc, 0, 0, width, 1, screenDc, screenX - radius, screenY1, SRCCOPY);
            BitBlt(memDc, 0, 1, width, 1, screenDc, screenX - radius, screenY2, SRCCOPY);

            static bool IsAccentPixel(IntPtr basePtr, int offset)
            {
                uint bgra = (uint)Marshal.ReadInt32(basePtr, offset);
                int b = (int)(bgra & 0xFF);
                int r = (int)((bgra >> 16) & 0xFF);
                return (b - r) >= 45 && b >= 140;
            }

            int rowStride = width * 4;
            int bands = 0;
            bool inBand = false;
            for (int i = 0; i < width; i++)
            {
                bool isVerticalAccent = IsAccentPixel(bits, i * 4) && IsAccentPixel(bits, rowStride + i * 4);
                if (isVerticalAccent && !inBand)
                {
                    bands++;
                    inBand = true;
                }
                else if (!isVerticalAccent)
                {
                    inBand = false;
                }
            }
            return bands;
        }
        finally
        {
            SelectObject(memDc, oldBmp);
            if (hBmp != IntPtr.Zero) DeleteObject(hBmp);
            DeleteDC(memDc);
            ReleaseDC(IntPtr.Zero, screenDc);
        }
    }
}
