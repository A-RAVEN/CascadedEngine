using System;
using System.Diagnostics;
using System.IO;

namespace Cascaded.Samples.Mesh3D;

internal static class MeshPressureTiming
{
    internal enum Stage { Create, Bind, Call, Batch, Rast }

    private static readonly long[] Ticks = new long[5];
    private static readonly long[] Bytes = new long[5];
    private static readonly long[] Counts = new long[5];
    private static readonly string[] Lines = new string[MeshPressure.FrameCount + 1];
    private static long timestamp, allocated;
    private static int thread;

    internal static void Start()
    {
        if (Counts[0] == 0) thread = Environment.CurrentManagedThreadId;
        allocated = GC.GetAllocatedBytesForCurrentThread();
        timestamp = Stopwatch.GetTimestamp();
    }

    internal static void Mark(Stage stage)
    {
        long end = Stopwatch.GetTimestamp();
        long current = GC.GetAllocatedBytesForCurrentThread();
        Ticks[(int)stage] += end - timestamp;
        Bytes[(int)stage] += current - allocated;
        ++Counts[(int)stage];
        if (thread != Environment.CurrentManagedThreadId)
            throw new InvalidOperationException("Mesh pressure timing changed threads during recording");
        timestamp = Stopwatch.GetTimestamp();
        allocated = GC.GetAllocatedBytesForCurrentThread();
    }

    internal static void End()
    {
        int frame = MeshPressure.Frame;
        if (frame < 0) return;
        Lines[frame + 1] = FormattableString.Invariant(
            $"{frame},{thread},{GC.CollectionCount(0)},{GC.CollectionCount(1)},{GC.CollectionCount(2)},")
            + string.Join(",", Ticks) + "," + string.Join(",", Bytes) + "," + string.Join(",", Counts);
        Array.Clear(Ticks);
        Array.Clear(Bytes);
        Array.Clear(Counts);
        if (frame == MeshPressure.FrameCount - 1)
        {
            Lines[0] = "frame,tid,g0,g1,g2,create,bind,call,batch,rast,bcreate,bbind,bcall,bbatch,brast," +
                "ncreate,nbind,ncall,nbatch,nrast";
            File.WriteAllLines(MeshPressure.Output + ".fine", Lines);
        }
    }
}
