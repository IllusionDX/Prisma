using System.Text;

namespace Prisma.Engine.Interop;

// The message the engine leaves in an error buffer: UTF-8 up to the terminator it wrote.
internal static class NativeText
{
    public static string From(ReadOnlySpan<byte> buffer)
    {
        int end = buffer.IndexOf((byte)0);
        return Encoding.UTF8.GetString(end < 0 ? buffer : buffer[..end]);
    }
}
