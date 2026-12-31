using Prisma.Application.Viewport;
using Xunit;

namespace Prisma.UnitTests;

public sealed class ViewportStateTests
{
    [Fact]
    public void ZoomAt_KeepsPivotDocumentPointFixed()
    {
        var vp = new ViewportState();
        vp.FitToViewport(1000, 800, 1280, 720);

        const double pivotX = 420;
        const double pivotY = 310;
        var before = vp.ScreenToDocument(pivotX, pivotY);

        vp.ZoomAt(2.0, pivotX, pivotY);

        var after = vp.ScreenToDocument(pivotX, pivotY);
        Assert.InRange(Math.Abs(before.DocX - after.DocX), 0, 1e-6);
        Assert.InRange(Math.Abs(before.DocY - after.DocY), 0, 1e-6);
    }
}
