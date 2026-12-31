namespace Prisma.Engine.Models;

/// <summary>A preview of one layer's pixels over the canvas: straight RGBA8888, row-major.</summary>
public sealed record LayerThumbnail(int Width, int Height, byte[] Rgba);
