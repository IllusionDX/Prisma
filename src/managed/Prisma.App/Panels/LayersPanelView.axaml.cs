using Avalonia;
using Avalonia.Controls;
using Avalonia.Controls.Primitives;
using Avalonia.Input;
using Avalonia.Interactivity;
using Avalonia.Threading;
using Avalonia.VisualTree;
using Prisma.Presentation.ViewModels;

namespace Prisma.App.Panels;

public partial class LayersPanelView : UserControl
{
    private const double DragSlop = 4.0;

    private int _dragFromDocIndex = -1;
    private int _dragTargetRow = -1;
    private LayerDropMode _dragMode = LayerDropMode.Above;
    private Point _dragStartPos;
    private bool _dragActive;

    public LayersPanelView()
    {
        InitializeComponent();
        OpacityScrub.EditEnded += OnOpacityEditEnded;

        LayerList.AddHandler(PointerPressedEvent, OnListPointerPressed, RoutingStrategies.Tunnel);
        LayerList.AddHandler(PointerMovedEvent, OnListPointerMoved, RoutingStrategies.Tunnel);
        LayerList.AddHandler(PointerReleasedEvent, OnListPointerReleased, RoutingStrategies.Tunnel);
        LayerList.AddHandler(PointerCaptureLostEvent, OnListCaptureLost, RoutingStrategies.Bubble);
    }

    private void OnOpacityEditEnded()
    {
        if (DataContext is LayersViewModel vm)
            vm.CommitOpacityEdit();
    }

    // ---- Layer / Mask thumbnail target switching (CSP / Photoshop style) ----

    private void OnLayerThumbnailPressed(object? sender, PointerPressedEventArgs e)
    {
        if (!e.GetCurrentPoint(this).Properties.IsLeftButtonPressed) return;
        if (sender is Control c && c.DataContext is LayerItemViewModel item && DataContext is LayersViewModel vm)
        {
            vm.SelectLayerTarget(item.Index, editMask: false);
        }
    }

    private void OnMaskThumbnailPressed(object? sender, PointerPressedEventArgs e)
    {
        if (!e.GetCurrentPoint(this).Properties.IsLeftButtonPressed) return;
        if (sender is Control c && c.DataContext is LayerItemViewModel item && DataContext is LayersViewModel vm)
        {
            if (e.KeyModifiers.HasFlag(KeyModifiers.Shift))
            {
                vm.ToggleMaskEnabled(item.Index);
                e.Handled = true;
                return;
            }
            vm.SelectLayerTarget(item.Index, editMask: true);
        }
    }

    private void OnContextApplyMaskClick(object? sender, RoutedEventArgs e)
    {
        if (sender is MenuItem mi && mi.DataContext is LayerItemViewModel item && DataContext is LayersViewModel vm)
        {
            vm.SelectLayerTarget(item.Index, editMask: true);
            vm.ApplyMaskActiveLayer();
        }
    }

    private void OnContextDeleteMaskClick(object? sender, RoutedEventArgs e)
    {
        if (sender is MenuItem mi && mi.DataContext is LayerItemViewModel item && DataContext is LayersViewModel vm)
        {
            vm.SelectLayerTarget(item.Index, editMask: true);
            vm.DeleteMaskActiveLayer();
        }
    }

    private void OnContextInvertMaskClick(object? sender, RoutedEventArgs e)
    {
        if (sender is MenuItem mi && mi.DataContext is LayerItemViewModel item && DataContext is LayersViewModel vm)
        {
            vm.SelectLayerTarget(item.Index, editMask: true);
            vm.InvertMaskActiveLayer();
        }
    }

    private void OnContextToggleMaskEnabledClick(object? sender, RoutedEventArgs e)
    {
        if (sender is MenuItem mi && mi.DataContext is LayerItemViewModel item && DataContext is LayersViewModel vm)
        {
            vm.ToggleMaskEnabled(item.Index);
        }
    }

    private void OnCorrectionIconDoubleTapped(object? sender, TappedEventArgs e)
    {
        if (sender is Control c && c.DataContext is LayerItemViewModel item && item.IsCorrection &&
            DataContext is LayersViewModel vm)
        {
            vm.RequestEditCorrectionLayer(item.Index);
            e.Handled = true;
        }
    }

    // ---- Inline layer renaming (double-click) ----

    private void OnLayerNameDoubleTapped(object? sender, TappedEventArgs e)
    {
        if (sender is not TextBlock tb || tb.DataContext is not LayerItemViewModel item)
            return;

        CancelDrag();
        item.BeginRename();
        e.Handled = true;

        if (tb.Parent is Panel panel)
        {
            var box = panel.Children.OfType<TextBox>().FirstOrDefault();
            if (box is not null)
            {
                Dispatcher.UIThread.Post(() =>
                {
                    box.Focus();
                    box.SelectAll();
                }, DispatcherPriority.Input);
            }
        }
    }

    private void OnRenameBoxKeyDown(object? sender, KeyEventArgs e)
    {
        if (sender is not TextBox box || box.DataContext is not LayerItemViewModel item)
            return;

        if (e.Key == Key.Enter)
        {
            item.CommitRename();
            e.Handled = true;
        }
        else if (e.Key == Key.Escape)
        {
            item.CancelRename();
            e.Handled = true;
        }
    }

    private void OnRenameBoxLostFocus(object? sender, RoutedEventArgs e)
    {
        if (sender is TextBox box && box.DataContext is LayerItemViewModel item)
            item.CommitRename();
    }

    // ---- Drag-and-drop reorder & folder reparenting ----

    private void OnListPointerPressed(object? sender, PointerPressedEventArgs e)
    {
        if (!e.GetCurrentPoint(LayerList).Properties.IsLeftButtonPressed)
            return;

        // Do not hijack clicks on eye toggle, folder chevron, or inline rename TextBox.
        if (e.Source is Visual v)
        {
            if (v.FindAncestorOfType<ToggleButton>(includeSelf: true) is not null ||
                v.FindAncestorOfType<Button>(includeSelf: true) is not null ||
                v.FindAncestorOfType<TextBox>(includeSelf: true) is not null)
            {
                return;
            }

            var rowContainer = v.FindAncestorOfType<ListBoxItem>(includeSelf: true);
            if (rowContainer?.DataContext is LayerItemViewModel item && !item.IsEditing)
            {
                _dragFromDocIndex = item.Index;
                _dragStartPos = e.GetPosition(LayerList);
                _dragActive = false;
                _dragTargetRow = -1;
            }
        }
    }

    private void OnListPointerMoved(object? sender, PointerEventArgs e)
    {
        if (_dragFromDocIndex < 0 || DataContext is not LayersViewModel vm)
            return;

        if (!e.GetCurrentPoint(LayerList).Properties.IsLeftButtonPressed)
        {
            CancelDrag();
            return;
        }

        var pos = e.GetPosition(LayerList);
        if (!_dragActive)
        {
            if (Math.Abs(pos.Y - _dragStartPos.Y) < DragSlop &&
                Math.Abs(pos.X - _dragStartPos.X) < DragSlop)
            {
                return;
            }
            _dragActive = true;
            e.Pointer.Capture(LayerList);
        }

        UpdateDropTarget(vm, pos);
        e.Handled = true;
    }

    private void OnListPointerReleased(object? sender, PointerReleasedEventArgs e)
    {
        if (_dragFromDocIndex < 0) return;

        if (_dragActive && _dragTargetRow >= 0 && DataContext is LayersViewModel vm)
        {
            int from = _dragFromDocIndex;
            int targetRow = _dragTargetRow;
            var mode = _dragMode;
            e.Pointer.Capture(null);
            CancelDrag();
            vm.DropLayer(from, targetRow, mode);
            e.Handled = true;
            return;
        }

        if (_dragActive)
            e.Pointer.Capture(null);
        CancelDrag();
    }

    private void OnListCaptureLost(object? sender, PointerCaptureLostEventArgs e) => CancelDrag();

    private void UpdateDropTarget(LayersViewModel vm, Point pos)
    {
        int count = vm.Items.Count;
        if (count == 0)
        {
            HideIndicators();
            return;
        }

        // Resolve hovered ListBoxItem container in visual space (handles scrolling accurately).
        ListBoxItem? bestContainer = null;
        int bestRow = -1;
        double bestTop = 0;
        double bestHeight = 34.0;

        for (int i = 0; i < count; i++)
        {
            if (LayerList.ContainerFromIndex(i) is not ListBoxItem container) continue;
            var origin = container.TranslatePoint(new Point(0, 0), LayerList);
            if (origin is null) continue;
            double top = origin.Value.Y;
            double h = container.Bounds.Height > 0 ? container.Bounds.Height : 34.0;
            if (pos.Y >= top && pos.Y <= top + h)
            {
                bestContainer = container;
                bestRow = i;
                bestTop = top;
                bestHeight = h;
                break;
            }
        }

        if (bestContainer is null)
        {
            // Clamp to top or bottom visible row.
            if (pos.Y < 0)
            {
                bestRow = 0;
                bestTop = 0;
                _dragMode = LayerDropMode.Above;
            }
            else
            {
                bestRow = count - 1;
                if (LayerList.ContainerFromIndex(bestRow) is ListBoxItem last)
                {
                    var o = last.TranslatePoint(new Point(0, 0), LayerList);
                    bestTop = o?.Y ?? (bestRow * 34.0);
                    bestHeight = last.Bounds.Height > 0 ? last.Bounds.Height : 34.0;
                }
                _dragMode = LayerDropMode.Below;
            }
        }
        else
        {
            var targetItem = vm.Items[bestRow];
            double frac = Math.Clamp((pos.Y - bestTop) / bestHeight, 0.0, 1.0);
            if (targetItem.IsFolder && frac >= 0.25 && frac <= 0.75)
                _dragMode = LayerDropMode.IntoFolder;
            else if (frac < 0.5)
                _dragMode = LayerDropMode.Above;
            else
                _dragMode = LayerDropMode.Below;
        }

        _dragTargetRow = bestRow;
        double listW = Math.Max(0, LayerList.Bounds.Width - 6);

        if (_dragMode == LayerDropMode.IntoFolder)
        {
            DropLineIndicator.IsVisible = false;
            DropFolderHighlight.Width = listW;
            DropFolderHighlight.Height = bestHeight;
            Canvas.SetLeft(DropFolderHighlight, 3);
            Canvas.SetTop(DropFolderHighlight, bestTop);
            DropFolderHighlight.IsVisible = true;
        }
        else
        {
            DropFolderHighlight.IsVisible = false;
            double lineY = _dragMode == LayerDropMode.Above ? bestTop : bestTop + bestHeight;
            DropLineIndicator.Width = listW;
            Canvas.SetLeft(DropLineIndicator, 3);
            Canvas.SetTop(DropLineIndicator, Math.Max(0, lineY - 1));
            DropLineIndicator.IsVisible = true;
        }
    }

    private void CancelDrag()
    {
        _dragFromDocIndex = -1;
        _dragTargetRow = -1;
        _dragActive = false;
        HideIndicators();
    }

    private void HideIndicators()
    {
        DropLineIndicator.IsVisible = false;
        DropFolderHighlight.IsVisible = false;
    }
}
