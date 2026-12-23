using System;
using System.Collections.Generic;
using System.IO;
using Gfx = Scripting.Generated.Bindings.GraphicsBackend;

namespace Cascaded.Samples.Mesh3D;

internal static class MeshBufferAudit
{
    internal enum Kind { Object, Camera, Vertex, Index }

    private readonly record struct Sample(int Frame, Kind Kind, long Ticks, ulong Count, ulong Stride, int Usage);
    private static readonly List<Sample> Samples = new(1003);

    internal static void Record(Kind kind, long ticks, Gfx.GPUBuffer buffer, int usage)
    {
        if (MeshPressure.Frame < 0) return;
        var descriptor = buffer.GetDescriptor();
        Samples.Add(new(MeshPressure.Frame, kind, ticks, descriptor.count, descriptor.stride, usage));
    }

    internal static void End()
    {
        if (MeshPressure.Frame != MeshPressure.FrameCount - 1) return;
        using var stream = File.CreateText(MeshPressure.Output + ".buffers-v1");
        stream.WriteLine("frame,kind,ticks,count,stride,usage");
        foreach (var sample in Samples)
            stream.WriteLine(FormattableString.Invariant(
                $"{sample.Frame},{sample.Kind},{sample.Ticks},{sample.Count},{sample.Stride},{sample.Usage}"));
    }
}
