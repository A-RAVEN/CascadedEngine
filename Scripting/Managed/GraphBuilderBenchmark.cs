using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text.Json;
using Scripting.Generated.Bindings;
using Scripting.Generated.Bindings.GraphicsBackend;
using Replay = Scripting.Generated.Graph;

namespace Scripting.Managed;

// Opt-in CPU benchmark. Only the Host.Tick test hook calls Run. In particular
// this does not replace or submit the game's actual viewport graph.
internal static unsafe class GraphBuilderBenchmark
{
    private enum Route { Native, Direct, Record, Replay }
    private enum Op : uint
    {
        Color, Clear, Pass, Batch, BatchViewport, BatchScissor,
        NewDraw, Viewport, Scissor, Draw, Append, AddBatch, Rast
    }

    private const int Preheat = 5, Repeats = 31, AllocationRepeats = 3;
    private const string Target = "BenchmarkColor";
    private static delegate* unmanaged<IntPtr, uint, long> native;
    private static delegate* unmanaged<Op, IntPtr, uint, uint, uint, uint, int> step;
    private static delegate* unmanaged<IntPtr, uint, int> verify;
    private static delegate* unmanaged<int, long> allocations;

    private static void Call(Op op, IntPtr self, uint x = 0, uint y = 0, uint z = 0, uint w = 0)
    {
        int status = step(op, self, x, y, z, w);
        if (status != 0) throw new InvalidOperationException($"Direct builder {op} returned {status}");
    }

    private static void Direct(IntPtr self, uint count)
    {
        Call(Op.Color, self, 0, 0, 0, 1);
        Call(Op.Clear, self);
        Call(Op.Pass, self);
        Call(Op.Batch, self);
        Call(Op.BatchViewport, self, 0, 0, 64, 64);
        Call(Op.BatchScissor, self, 0, 0, 64, 64);
        for (uint i = 0; i < count; ++i)
        {
            Call(Op.NewDraw, self);
            Call(Op.Viewport, self, 0, 0, 64, 64);
            Call(Op.Scissor, self, 0, 0, 64, 64);
            Call(Op.Draw, self, 3, 1, 3 * i, 0);
            Call(Op.Append, self);
        }
        Call(Op.AddBatch, self);
        Call(Op.Rast, self);
    }

    private static Replay.RenderPass BuildReplay(uint count, int binding = 0, bool perDraw = true)
    {
        var rect = new ViewRectData { width = 64, height = 64 };
        var pass = Replay.RenderPass.New(ImageHandle.FromName(Target),
            Replay.AttachmentConfig.Clear(Replay.GraphicsClearValue.ClearColor(0, 0, 0, 1)));
        var batch = Replay.DrawCallBatch.New().SetViewPort(rect).SetScissor(rect);
        var shared = binding == 1 ? BufferHandle.FromName("vertices") : null;
        for (uint i = 0; i < count; ++i)
        {
            var draw = Replay.DrawCall.New();
            if (binding != 0) draw.SetVertexBuffer("v", shared ?? BufferHandle.FromName(i.ToString()));
            if (perDraw) draw.ViewPort(0, 0, 64, 64).Scissor(0, 0, 64, 64);
            batch.DrawCall(draw.Draw(3, 1, 3 * i, 0));
        }
        return pass.Batch(batch);
    }

    private static RenderPass BuildFields(uint count, int binding = 0)
    {
        var rect = new ViewRectData { width = 64, height = 64 };
        var noIndex = new IndexBufferData { indexBufferHandle = BufferHandle.Invalid, indexBufferType = EIndexBufferType.e16 };
        var shared = binding == 1 ? new Dictionary<string, BufferHandle> { ["v"] = BufferHandle.FromName("vertices") } : null;
        var draws = new DrawCall[count];
        for (uint i = 0; i < count; ++i)
            draws[i] = new DrawCall
            {
                m_IndexBufferData = noIndex,
                m_BoundVertexBuffers = binding == 2
                    ? new Dictionary<string, BufferHandle> { ["v"] = BufferHandle.FromName(i.ToString()) } : shared,
                m_ViewPort = rect,
                m_Sissor = rect,
                m_DrawInfo = new DrawInfo { vertexCount = 3, instanceCount = 1, vertexOffset = 3 * i }
            };
        return new RenderPass
        {
            m_PipelineStates = ScriptPipelineDefaults.CreatePipelineDesc(string.Empty),
            m_Attachments = new[] { ImageHandle.FromName(Target) },
            m_AttachmentConfigs = new[]
            {
                new AttachmentConfig
                {
                    loadOp = EAttachmentLoadOp.eClear, storeOp = EAttachmentStoreOp.eStore,
                    clearValue = ScriptPipelineDefaults.ClearColorBytes(0, 0, 0, 1)
                }
            },
            m_DrawCallBatches = new[]
            {
                new DrawCallBatch
                {
                    pipelineStateDesc = ScriptPipelineDefaults.CreatePipelineDesc(string.Empty),
                    m_ViewPort = rect, m_Sissor = rect, m_DrawCalls = draws
                }
            },
            m_Name = string.Empty
        };
    }

    // Reuse the exact payload across samples. This isolates native decoding,
    // insertion and temporary teardown from managed recording and serialization.
    private static void Capacity(IntPtr library, string output, bool candidate)
    {
        var run = candidate ? (delegate* unmanaged<IntPtr, uint, int, int, byte*, uint, long*, int>)
            NativeLibrary.GetExport(library, "GraphBenchmarkDraws") : null;
        var growth = candidate ? (delegate* unmanaged<uint, uint, long*, int>)
            NativeLibrary.GetExport(library, "GraphBenchmarkGrowth") : null;
        var results = new List<object>();
        long* times = stackalloc long[4];
        string[] routes = candidate ? ["Field", "Replay", "Native", "Reserved", "Estimate", "Scan"] : ["Field", "Replay"];
        foreach (uint count in new uint[] { 0, 1, 100, 1000, 10000 })
        foreach (int binding in new[] { 0, 1, 2 })
        {
            var fields = RenderPassCodec.Serialize(BuildFields(count, binding));
            var replay = BuildReplay(count, binding).Encode();
            for (int iteration = 0; iteration < Preheat + Repeats; ++iteration)
            for (int step = 0; step < routes.Length; ++step)
            {
                int index = (iteration + step) % routes.Length;
                string route = routes[index];
                using var graph = GPUGraph.Create();
                long start = Stopwatch.GetTimestamp();
                if (index < 2) Replay.GraphCommands.SubmitRaw(graph, false, index == 0 ? fields : replay);
                else
                {
                    fixed (byte* data = replay)
                        if (run(graph.NativeSelf, count, binding, index - 2, data, (uint)replay.Length, times) != 0)
                            throw new InvalidOperationException($"Failed to build {route}");
                }
                long elapsed = (long)Math.Round((Stopwatch.GetTimestamp() - start) * 1e9 / Stopwatch.Frequency);
                if (verify(graph.NativeSelf, count) != 0 ||
                    (candidate && run(graph.NativeSelf, count, binding, 4, null, 0, times) != 0))
                    throw new InvalidOperationException($"Invalid {route}/{binding}/{count}");
                if (iteration >= Preheat)
                {
                    long[] stages = index is 2 or 3 ? new long[] { times[0], times[1], times[2], times[3] } : null;
                    results.Add(new { count, binding, route, elapsed, stages });
                }
            }
            if (candidate && binding == 0)
            {
                foreach (uint hint in new uint[] { 0, count / 2, count, count + 1 })
                {
                    if (growth(count, hint, times) != 0) throw new InvalidOperationException("Growth probe failed");
                    results.Add(new { count, hint, growth = times[0], capacity = times[1],
                        vectorBytes = times[2], drawSize = times[3] });
                }
            }
        }
        File.WriteAllText(output, JsonSerializer.Serialize(results));
    }


    // Follow the generated Rast path, splitting at Encode and SubmitRaw.
    // Measure allocation and process-wide collection deltas on separate repeats.
    private static void Recorder(IntPtr library, string output, int rotation)
    {
        var check = (delegate* unmanaged<IntPtr, uint, int, int, byte*, uint, long*, int>)
            NativeLibrary.GetExport(library, "GraphBenchmarkDraws");
        var results = new List<object>();
        string[] routes = ["Field", "Replay", "Batch"];
        foreach (uint count in new uint[] { 1, 100, 1000, 10000 })
        foreach (int binding in new[] { 0, 1, 2 })
        {
            for (int iteration = 0; iteration < Preheat + Repeats + AllocationRepeats; ++iteration)
            for (int offset = 0; offset < routes.Length; ++offset)
            {
                string route = routes[(rotation + iteration + offset) % routes.Length];
                using var graph = GPUGraph.Create();
                bool instrument = iteration >= Preheat + Repeats;
                bool field = route == "Field";
                Replay.RenderPass replay = null;
                RenderPass fields = default;
                int g0 = 0, g1 = 0, g2 = 0;
                if (instrument)
                {
                    g0 = GC.CollectionCount(0);
                    g1 = GC.CollectionCount(1);
                    g2 = GC.CollectionCount(2);
                }
                long start = Mark(instrument);
                if (field) fields = BuildFields(count, binding);
                else replay = BuildReplay(count, binding, route == "Replay");
                long built = Mark(instrument);
                if (!field) replay.Buffer.ValidateDestination(graph);
                byte[] payload = field ? RenderPassCodec.Serialize(fields) : replay.Encode();
                long encoded = Mark(instrument);
                Replay.GraphCommands.SubmitRaw(graph, false, payload);
                GC.KeepAlive(replay);
                long submitted = Mark(instrument);
                if (instrument)
                {
                    g0 = GC.CollectionCount(0) - g0;
                    g1 = GC.CollectionCount(1) - g1;
                    g2 = GC.CollectionCount(2) - g2;
                }
                // The E1 verifier requires an explicit ViewPort on every Draw.
                if ((route != "Batch" && verify(graph.NativeSelf, count) != 0) ||
                    check(graph.NativeSelf, count, binding, 4, null, 0, null) != 0)
                    throw new InvalidOperationException($"Invalid {route}/{binding}/{count}");
                if (iteration < Preheat) continue;
                results.Add(new
                {
                    count, binding, route, phase = instrument ? "allocation" : "time",
                    build = Units(built - start, instrument), encode = Units(encoded - built, instrument),
                    submit = Units(submitted - encoded, instrument), total = Units(submitted - start, instrument),
                    g0, g1, g2, length = payload.Length,
                    sha256 = Convert.ToHexString(SHA256.HashData(payload))
                });
            }
        }
        File.WriteAllText(output, JsonSerializer.Serialize(results));

        static long Mark(bool allocation) => allocation ? GC.GetAllocatedBytesForCurrentThread() : Stopwatch.GetTimestamp();
        static long Units(long delta, bool allocation) => allocation ? delta : (long)Math.Round(delta * 1e9 / Stopwatch.Frequency);
    }

    private sealed record Sample(string route, uint draws, string phase, uint crossings,
                                 long? nanoseconds, long? managedBytes, long? nativeBytes);

    private static Sample Measure(Route route, uint count, string phase)
    {
        using var graph = GPUGraph.Create();
        IntPtr self = graph.NativeSelf;
        bool instrument = phase == "allocation";
        long bytes = -1, managed = 0, elapsed = 0;
        if (instrument) allocations(1);
        try
        {
            if (instrument) managed = GC.GetAllocatedBytesForCurrentThread();
            long start = Stopwatch.GetTimestamp();
            switch (route)
            {
                case Route.Native: elapsed = native(self, count); break;
                case Route.Direct: Direct(self, count); break;
                case Route.Record: graph.Rast(BuildFields(count)); break;
                case Route.Replay: Replay.GraphCommands.Rast(graph, BuildReplay(count)); break;
            }
            long end = Stopwatch.GetTimestamp();
            if (instrument) managed = GC.GetAllocatedBytesForCurrentThread() - managed;
            if (route != Route.Native)
                elapsed = (long)Math.Round(1e9 * (end - start) / Stopwatch.Frequency);
        }
        finally
        {
            if (instrument) bytes = allocations(0);
        }
        int error = verify(self, count);
        if (elapsed < 0 || error != 0)
            throw new InvalidOperationException($"Graph benchmark {route}/{count}: native time {elapsed}, validation {error}");
        // Both serialized paths call Rast and LastErrorCode on success.
        uint crossings = route switch { Route.Native => 0u, Route.Direct => 8 + 5 * count, _ => 2u };
        return new Sample(route.ToString(), count, phase, crossings, instrument ? null : elapsed,
                          instrument ? managed : null, bytes < 0 ? null : bytes);
    }

    internal static void Run()
    {
        if (GPUGraphBindings.Create == null || GPUGraphBindings.Rast == null || GPUGraphBindings.LastErrorCode == null)
            throw new InvalidOperationException("Bind graph tables before running the benchmark");
        string output = Environment.GetEnvironmentVariable("CASCADED_GRAPH_BENCHMARK");
        uint coldSize = uint.Parse(Environment.GetEnvironmentVariable("CASCADED_GRAPH_COLD_SIZE") ?? "0");
        int rotation = int.Parse(Environment.GetEnvironmentVariable("CASCADED_GRAPH_ROTATION") ?? "0");
        if (coldSize is not (0 or 1 or 100 or 1000 or 10000) || rotation < 0 || rotation > 3)
            throw new ArgumentOutOfRangeException(nameof(coldSize));
        IntPtr library = NativeLibrary.Load(Path.Combine(Path.GetDirectoryName(Environment.ProcessPath), "CSharpHost.dll"));
        try
        {
            native = (delegate* unmanaged<IntPtr, uint, long>)NativeLibrary.GetExport(library, "GraphBenchmarkNative");
            step = (delegate* unmanaged<Op, IntPtr, uint, uint, uint, uint, int>)NativeLibrary.GetExport(library, "GraphBenchmarkStep");
            verify = (delegate* unmanaged<IntPtr, uint, int>)NativeLibrary.GetExport(library, "GraphBenchmarkVerify");
            allocations = (delegate* unmanaged<int, long>)NativeLibrary.GetExport(library, "GraphBenchmarkAllocations");
            string profile = Environment.GetEnvironmentVariable("CASCADED_GRAPH_CAPACITY");
            if (profile == "recorder")
            {
                Recorder(library, output, rotation);
                return;
            }
            if (profile is "baseline" or "candidate")
            {
                Capacity(library, output, profile == "candidate");
                return;
            }
            var samples = new List<Sample>();
            foreach (uint count in new uint[] { 1, 100, 1000, 10000 })
            {
                if (coldSize != 0 && coldSize != count) continue;
                int rounds = coldSize > 0 ? 1 : Preheat + Repeats + AllocationRepeats;
                for (int i = 0; i < rounds; ++i)
                {
                    string phase = coldSize > 0 ? "cold" : i < Preheat ? "preheat" :
                        i < Preheat + Repeats ? "warm" : "allocation";
                    for (int j = 0; j < 4; ++j)
                    {
                        var sample = Measure((Route)((rotation + i + j) % 4), count, phase);
                        if (phase != "preheat") samples.Add(sample);
                    }
                }
            }
            File.WriteAllText(output, JsonSerializer.Serialize(new
            {
                runtime = RuntimeInformation.FrameworkDescription,
                os = RuntimeInformation.OSDescription, arch = RuntimeInformation.ProcessArchitecture.ToString(),
                stopwatchHz = Stopwatch.Frequency, processors = Environment.ProcessorCount,
                preheat = coldSize > 0 ? 0 : Preheat, gpuWait = (long?)null, samples
            }));
        }
        finally
        {
            native = null;
            step = null;
            verify = null;
            allocations = null;
            NativeLibrary.Free(library);
        }
    }
}
