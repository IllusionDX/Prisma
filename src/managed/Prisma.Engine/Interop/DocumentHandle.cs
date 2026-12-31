using System.Runtime.InteropServices;

namespace Prisma.Engine.Interop;

internal sealed class DocumentHandle : SafeHandle
{
    internal DocumentHandle(IntPtr value) : base(IntPtr.Zero, ownsHandle: true)
    {
        SetHandle(value);
    }

    public override bool IsInvalid => handle == IntPtr.Zero;

    protected override bool ReleaseHandle()
    {
        if (handle != IntPtr.Zero)
        {
            NativeMethods.Destroy(handle);
            handle = IntPtr.Zero;
        }
        return true;
    }
}
