using Avalonia;
using Avalonia.Controls;
using Avalonia.Controls.Presenters;
using Avalonia.Layout;
using Avalonia.Media;

namespace Prisma.App.Controls;

/// <summary>
/// Zero-waste flush studio panel (Clip Studio Paint / Ink Studio style):
/// 22px flat header bar, 1px hairline separator, zero outer margin or card rounding.
/// </summary>
public sealed class StudioPanel : ContentControl
{
    public static readonly StyledProperty<string> TitleProperty =
        AvaloniaProperty.Register<StudioPanel, string>(nameof(Title), string.Empty);

    public static readonly StyledProperty<object?> HeaderRightProperty =
        AvaloniaProperty.Register<StudioPanel, object?>(nameof(HeaderRight));

    public static readonly StyledProperty<Thickness> BodyPaddingProperty =
        AvaloniaProperty.Register<StudioPanel, Thickness>(nameof(BodyPadding), new Thickness(5));

    private static readonly IBrush PanelBg = new SolidColorBrush(Color.Parse("#1E1E1E"));
    private static readonly IBrush HeaderBg = new SolidColorBrush(Color.Parse("#242424"));
    private static readonly IBrush Hairline = new SolidColorBrush(Color.Parse("#2C2C2C"));
    private static readonly IBrush HeaderText = new SolidColorBrush(Color.Parse("#A8A8A8"));

    public string Title { get => GetValue(TitleProperty); set => SetValue(TitleProperty, value); }
    public object? HeaderRight { get => GetValue(HeaderRightProperty); set => SetValue(HeaderRightProperty, value); }
    public Thickness BodyPadding { get => GetValue(BodyPaddingProperty); set => SetValue(BodyPaddingProperty, value); }

    public StudioPanel()
    {
        Template = new Avalonia.Controls.Templates.FuncControlTemplate<StudioPanel>((panel, _) =>
        {
            var titleBlock = new TextBlock
            {
                FontSize = 10.5,
                FontWeight = FontWeight.Medium,
                Foreground = HeaderText,
                VerticalAlignment = VerticalAlignment.Center,
                Margin = new Thickness(7, 0, 0, 0)
            };
            titleBlock.Bind(TextBlock.TextProperty, panel.GetObservable(TitleProperty));

            var rightPresenter = new ContentPresenter
            {
                VerticalAlignment = VerticalAlignment.Center,
                Margin = new Thickness(0, 0, 3, 0)
            };
            rightPresenter.Bind(ContentPresenter.ContentProperty, panel.GetObservable(HeaderRightProperty));
            DockPanel.SetDock(rightPresenter, Avalonia.Controls.Dock.Right);

            var headerDock = new DockPanel { LastChildFill = true };
            headerDock.Children.Add(rightPresenter);
            headerDock.Children.Add(titleBlock);

            var headerBorder = new Border
            {
                Height = 22,
                Background = HeaderBg,
                BorderBrush = Hairline,
                BorderThickness = new Thickness(0, 0, 0, 1),
                Child = headerDock
            };
            DockPanel.SetDock(headerBorder, Avalonia.Controls.Dock.Top);

            var bodyPresenter = new ContentPresenter();
            bodyPresenter.Bind(ContentPresenter.ContentProperty, panel.GetObservable(ContentProperty));
            bodyPresenter.Bind(ContentPresenter.PaddingProperty, panel.GetObservable(BodyPaddingProperty));

            var rootDock = new DockPanel { LastChildFill = true };
            rootDock.Children.Add(headerBorder);
            rootDock.Children.Add(bodyPresenter);

            return new Border
            {
                Background = PanelBg,
                ClipToBounds = true,
                Child = rootDock
            };
        });
    }
}
