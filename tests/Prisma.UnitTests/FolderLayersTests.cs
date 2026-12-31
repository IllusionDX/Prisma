using Prisma.Engine;
using Prisma.Engine.Models;
using Prisma.Presentation.ViewModels;
using Xunit;

namespace Prisma.UnitTests;

public sealed class FolderLayersTests
{
    [Fact]
    public void Folders_CreateCollapseRenameAndDropReparentWorkWithUndo()
    {
        using var engine = new PrismaEngine(128, 128);
        var vm = new LayersViewModel(engine);

        // Initial doc has 1 layer (Background / Layer 1).
        Assert.Single(vm.Items);

        // Add Folder -> active is Folder at top (row 0), depth 0.
        vm.AddFolderCommand.Execute(null);
        Assert.Equal(2, vm.Items.Count);
        var folder = vm.Items[0];
        Assert.True(folder.IsFolder);
        Assert.Equal(0, folder.Depth);
        ulong folderId = folder.Id;

        // Add Layer while folder is selected -> lands inside folder (depth 1, parentId == folderId).
        vm.AddLayerCommand.Execute(null);
        Assert.Equal(3, vm.Items.Count);
        Assert.Equal(1, vm.Items[1].Depth);
        Assert.Equal(folderId, vm.Items[1].ParentId);
        // First child inside a folder has no sibling below it -> cannot clip.
        Assert.False(vm.Items[1].CanClip);

        // Add second layer inside folder -> CAN clip to first child!
        vm.AddLayerCommand.Execute(null);
        Assert.Equal(4, vm.Items.Count);
        Assert.Equal(1, vm.Items[1].Depth);
        Assert.True(vm.Items[1].CanClip);

        // Collapse folder -> hides its 2 children from visible Items!
        vm.Items[0].ToggleExpandedCommand.Execute(null);
        Assert.Equal(2, vm.Items.Count);
        Assert.False(vm.Items[0].Expanded);

        // Expand folder -> children reappear.
        vm.Items[0].ToggleExpandedCommand.Execute(null);
        Assert.Equal(4, vm.Items.Count);

        // Inline rename folder + undo/redo.
        vm.Items[0].BeginRename();
        vm.Items[0].EditingName = "Lineart";
        vm.Items[0].CommitRename();
        Assert.Equal("Lineart", vm.Items[0].Name);

        engine.Undo();
        vm.Refresh();
        Assert.NotEqual("Lineart", vm.Items[0].Name);

        engine.Redo();
        vm.Refresh();
        Assert.Equal("Lineart", vm.Items[0].Name);

        // Drag a child layer out above the folder (root level, depth 0, parentId 0).
        int childDocIndex = vm.Items[1].Index;
        vm.DropLayer(childDocIndex, targetVisibleRow: 0, LayerDropMode.Above);
        Assert.Equal(0, vm.Items[0].Depth);
        Assert.Equal(0UL, vm.Items[0].ParentId);

        // Drag it back INTO the folder (now at row 1).
        int movedDocIndex = vm.Items[0].Index;
        vm.DropLayer(movedDocIndex, targetVisibleRow: 1, LayerDropMode.IntoFolder);
        Assert.Equal(1, vm.Items[1].Depth);
        Assert.Equal(folderId, vm.Items[1].ParentId);
    }
}
