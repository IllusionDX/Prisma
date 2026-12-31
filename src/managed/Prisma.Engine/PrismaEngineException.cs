using Prisma.Engine.Interop;

namespace Prisma.Engine;

public sealed class PrismaEngineException : Exception
{
    public int ResultCode { get; }

    internal PrismaEngineException(string operation, NativeResult code)
        : base($"Prisma native operation '{operation}' failed with error {code} ({(int)code}).")
    {
        ResultCode = (int)code;
    }

    internal PrismaEngineException(string operation, NativeResult code, string? detail)
        : base(string.IsNullOrEmpty(detail)
                   ? $"Prisma native operation '{operation}' failed with error {code} ({(int)code})."
                   : $"Prisma native operation '{operation}' failed: {detail}")
    {
        ResultCode = (int)code;
    }

    internal static void ThrowIfFailed(NativeResult result, string operation)
    {
        if (result != NativeResult.Ok)
            throw new PrismaEngineException(operation, result);
    }
}
