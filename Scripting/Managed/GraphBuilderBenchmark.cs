using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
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

    private static void Generated(GPUGraph graph, uint count)
    {
        var rect = new ViewRectData { width = 64, height = 64 };
        var pass = Replay.RenderPass.New(ImageHandle.FromName(Target),
            Replay.AttachmentConfig.Clear(Replay.GraphicsClearValue.ClearColor(0, 0, 0, 1)));
        var batch = Replay.DrawCallBatch.New().SetViewPort(rect).SetScissor(rect);
        for (uint i = 0; i < count; ++i)
            batch.DrawCall(Replay.DrawCall.New().ViewPort(0, 0, 64, 64).Scissor(0, 0, 64, 64).Draw(3, 1, 3 * i, 0));
        Replay.GraphCommands.Rast(graph, pass.Batch(batch));
    }

    private static void Existing(GPUGraph graph, uint count)
    {
        var rect = new ViewRectData { width = 64, height = 64 };
        var noIndex = new IndexBufferData { indexBufferHandle = BufferHandle.Invalid, indexBufferType = EIndexBufferType.e16 };
        var draws = new DrawCall[count];
        for (uint i = 0; i < count; ++i)
            draws[i] = new DrawCall
            {
                m_IndexBufferData = noIndex,
                m_ViewPort = rect,
                m_Sissor = rect,
                m_DrawInfo = new DrawInfo { vertexCount = 3, instanceCount = 1, vertexOffset = 3 * i }
            };
        graph.Rast(new RenderPass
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
        });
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
                case Route.Record: Existing(graph, count); break;
                case Route.Replay: Generated(graph, count); break;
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
