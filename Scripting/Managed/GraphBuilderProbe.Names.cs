using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Text;
using Scripting.Generated.Bindings.GraphicsBackend;

namespace Scripting.Managed;

internal static partial class GraphBuilderProbe
{
    // This graph is inspected by TestGeneratedGraph after Tick. It is never executed.
    private static GPUGraph names;

    private static void MeasureHandleNames(CRenderBackend device, ImageHandle external)
    {
        using var owner = Allocate(device);
        var texture = (GPUTexture)external.Owner;
        names = GPUGraph.Create();
        byte[] data = { 1, 2, 3, 4 };
        (string id, string text)[] cases = {
            ("external", null), ("ascii", "upload"), ("unicode", "纹理🌏"),
            ("zero", "a\0b"), ("surrogate", "\ud800"),
            ("n255", new string('x', 251) + "🌏"), ("n256", new string('x', 252) + "🌏"),
            ("n257", new string('x', 253) + "🌏"), ("long", new string('x', 4096))
        };
        var timings = new List<(string name, Action run)>();
        foreach (var (id, text) in cases)
        {
            BufferHandle Buffer() => text == null ? BufferHandle.FromGPUBuffer(owner) : BufferHandle.FromName(text);
            ImageHandle Image() => text == null ? ImageHandle.FromGPUTexture(texture) : ImageHandle.FromName(text);
            var buffer = Buffer();
            var image = Image();
            names.ScheduleData(buffer, data.AsSpan(), 0).ScheduleData(image, data.AsSpan(), 0);
            Measure("buffer", id, buffer.Name, Buffer, graph => graph.ScheduleData(buffer, data.AsSpan(), 0));
            Measure("image", id, image.Name, Image, graph => graph.ScheduleData(image, data.AsSpan(), 0));
            if (id is "external" or "ascii" or "unicode" or "n256" or "n257" or "long")
            {
                timings.Add((id, () => Time("buffer", id, graph => graph.ScheduleData(buffer, data.AsSpan(), 0))));
                timings.Add((id, () => Time("image", id, graph => graph.ScheduleData(image, data.AsSpan(), 0))));
            }
        }
        GC.Collect(2, GCCollectionMode.Forced, blocking: true, compacting: true);
        switch (Environment.GetEnvironmentVariable("CASCADED_MEASURE_HANDLE_NAMES"))
        {
            case "reverse": timings.Reverse(); break;
            case "n257": timings.RemoveAll(test => test.name != "n257"); break;
            case "1": break;
            default: return;
        }
        foreach (var test in timings) test.run();
    }

    private static void Measure(string kind, string id, string text, Func<object> create, Action<GPUGraph> record)
    {
        const int count = 64;
        for (int round = -1; round < 5; ++round)
        {
            using var graph = GPUGraph.Create();
            long start = GC.GetAllocatedBytesForCurrentThread();
            for (int i = 0; i < count; ++i) GC.KeepAlive(create());
            long constructed = GC.GetAllocatedBytesForCurrentThread();
            for (int i = 0; i < count; ++i) GC.KeepAlive(Encoding.UTF8.GetBytes(text));
            long encoded = GC.GetAllocatedBytesForCurrentThread();
            for (int i = 0; i < count; ++i) record(graph);
            long recorded = GC.GetAllocatedBytesForCurrentThread();
            if (round < 0) continue;
            EngineLog.Write($"[graph-name] kind={kind} case={id} bytes={Encoding.UTF8.GetByteCount(text)} " +
                $"round={round} count={count} create={constructed-start} encode={encoded-constructed} record={recorded-encoded}");
        }
    }

    private static void Time(string kind, string id, Action<GPUGraph> record)
    {
        // Measure only recording. Graph creation, destruction and formatting are outside the interval.
        const int batch = 256;
        var samples = new long[32];
        for (int round = -8; round < samples.Length; ++round)
        {
            using var graph = GPUGraph.Create();
            long start = Stopwatch.GetTimestamp();
            for (int i = 0; i < batch; ++i) record(graph);
            long elapsed = Stopwatch.GetTimestamp() - start;
            if (round >= 0) samples[round] = elapsed * 1_000_000_000L / Stopwatch.Frequency;
        }
        EngineLog.Write($"[graph-name-time] kind={kind} case={id} count={batch} ns={string.Join(',', samples)}");
    }
}
