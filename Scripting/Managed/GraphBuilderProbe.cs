using System;
using System.Linq;
using System.Runtime.CompilerServices;
using Scripting.Generated.Bindings;
using Scripting.Generated.Bindings.GraphicsBackend;
using Scripting.Generated.Graph;
using Replay = Scripting.Generated.Graph;

namespace Scripting.Managed;

// Native tests inspect and execute the recorded graphs after Tick returns.
// Keep test-only handles and malformed payloads out of the public game API.
internal static partial class GraphBuilderProbe
{
    private static readonly GPUGraph[] graphs = new GPUGraph[3];
    private static readonly ScriptRenderTarget[] targets = new ScriptRenderTarget[3];

    internal static void Record(IGameModules modules, ScriptRenderBackend device)
    {
        var record = modules.Get<Action<CRenderBackend, GPUGraph[], ImageHandle[]>>();
        for (int i = 0; i < graphs.Length; i++)
        {
            graphs[i] = GPUGraph.Create();
            targets[i] = device.CreateCaptureTarget(64, 64) ?? throw new InvalidOperationException(device.GetLastError());
        }
        record(device.Native, graphs.ToArray(), targets.Select(target => target.Image).ToArray());
        typed = device.Native.CreateRecordingGraph();
        modules.Get<Action<CRenderBackend, GPUGraph, ImageHandle>>()(device.Native, typed, targets[0].Image);
        writer = device.Native.CreateRecordingGraph();
        matrices = device.Native.CreateRecordingGraph();
        modules.Get<Action<CRenderBackend, GPUGraph, GPUGraph>>()(device.Native, writer, matrices);
        RecordParameterGraph(modules, device.Native);
        VerifyRejectedRecords(graphs[2]);
        VerifySnapshotLifetime(device.Native);
        VerifyRecorder(device.Native, targets[0].Image);
        VerifyUploads();
        MeasureUploads();
        MeasureHandleNames(device.Native, targets[0].Image);
        EngineLog.Write("[graph-recorder] verified rollback, ownership and collection");
        EngineLog.Write($"[托管 读数] probe=generated-graph graphSelf={graphs[0].NativeSelf} " +
            $"extraGraphSelf={graphs[1].NativeSelf} snapshotGraphSelf={graphs[2].NativeSelf} " +
            $"uploadSelf={uploads.NativeSelf} namesSelf={names.NativeSelf} parameterSelf={parameterGraph.NativeSelf} " +
            $"sharedParameterSelf={sharedParameterGraph.NativeSelf} " +
            $"typedSelf={typed.NativeSelf} writerSelf={writer.NativeSelf} matricesSelf={matrices.NativeSelf}");
    }

    private static GPUGraph typed;
    private static GPUGraph writer;
    private static GPUGraph matrices;
    private static GPUGraph uploads;

    // This graph is inspected after Tick and never submitted. Large offsets exercise the 64-bit ABI.
    private static void VerifyUploads()
    {
        var image = ImageHandle.FromName("image");
        var buffer = BufferHandle.FromName("buffer");
        using (var disposed = GPUGraph.Create())
        {
            disposed.Dispose();
            Expect<ObjectDisposedException>(() => disposed.ScheduleData(image, new byte[] { 1 }.AsSpan(), 0));
            Expect<ObjectDisposedException>(() => disposed.ScheduleData(buffer, new byte[] { 1 }.AsSpan(), 0));
        }
        uploads = GPUGraph.Create();
        Expect<ArgumentException>(() => uploads.ScheduleData(image, ReadOnlySpan<byte>.Empty, 0));
        Expect<ArgumentException>(() => uploads.ScheduleData(buffer, ReadOnlySpan<byte>.Empty, 0));
        Expect<ArgumentNullException>(() => uploads.ScheduleData(image, null, 0, true));
        Expect<ArgumentNullException>(() => uploads.ScheduleData(buffer, null, 0, true));
        Expect<ArgumentException>(() => uploads.ScheduleData(image, new byte[] { 1 }, 0, false));
        Expect<ArgumentException>(() => uploads.ScheduleData(buffer, new byte[] { 1 }, 0, false));

        Span<byte> pixels = stackalloc byte[] { 0, 7, 11, 13, 17, 0 };
        byte[] data = { 0, 0, 19, 23, 29, 31, 0 };
        const ulong offset = 1UL << 33;
        if (uploads.ScheduleData(image, pixels[1..5], offset + 12)
                   .ScheduleData(buffer, data.AsSpan(2, 4), offset + 24) != uploads)
            throw new InvalidOperationException("Non-fluent span upload");
        pixels.Clear();
        Array.Clear(data);
        GC.Collect(2, GCCollectionMode.Forced, blocking: true, compacting: true);

        static void Expect<T>(Action action) where T : Exception
        {
            try { action(); }
            catch (T ex) when (ex.GetType() == typeof(T)) { return; }
            throw new InvalidOperationException($"Missing {typeof(T).Name} on rejected upload");
        }
    }

    // Count only caller allocations between recording calls. Each variant writes to a fresh real graph.
    private static void MeasureUploads()
    {
        var handle = BufferHandle.FromName("upload");
        const int count = 64;
        foreach (int size in new[] { 64, 1024, 16384 })
        {
            var input = new byte[size + 2];
            long Measure(bool array)
            {
                using var graph = GPUGraph.Create();
                ReadOnlySpan<byte> source = input.AsSpan(1, size);
                long before = GC.GetAllocatedBytesForCurrentThread();
                for (int i = 0; i < count; ++i)
                {
                    if (array) graph.ScheduleData(handle, source.ToArray(), 0, true);
                    else graph.ScheduleData(handle, source, 0);
                }
                return GC.GetAllocatedBytesForCurrentThread() - before;
            }
            Measure(false);
            Measure(true);
            for (int pair = 0; pair < 5; ++pair)
            {
                bool arrayFirst = pair % 2 == 0;
                long first = Measure(arrayFirst), second = Measure(!arrayFirst);
                long array = arrayFirst ? first : second, span = arrayFirst ? second : first;
                if (array - span < size * count)
                    throw new InvalidOperationException("Unexpected managed copy during span upload");
                EngineLog.Write($"[graph-upload] size={size} count={count} pair={pair} array={array} span={span}");
            }
        }
    }

    private static GPUBuffer Allocate(CRenderBackend device) =>
        device.CreateGPUBuffer(new GPUBufferDescriptor { count = 3, stride = 24 },
            EBufferUsage.eVertexBuffer | EBufferUsage.eDataDst);

    // Keep allocation and weak-reference checks on different stacks. Debug JIT
    // otherwise keeps local wrappers alive longer than the record under test.
    [MethodImpl(MethodImplOptions.NoInlining)]
    private static WeakReference AppendOwner(CRenderBackend device, Replay.RenderPass pass)
    {
        var owner = Allocate(device);
        var draw = Replay.DrawCall.New().SetVertexBuffer("v", BufferHandle.FromGPUBuffer(owner)).Draw(3);
        var batch = Replay.DrawCallBatch.New().DrawCall(draw).DrawCall(draw);
        pass.Batch(batch).Batch(batch);
        return new WeakReference(owner);
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static WeakReference RollBackOwner(CRenderBackend device, Replay.RenderPass pass)
    {
        using var owner = Allocate(device);
        var draw = Replay.DrawCall.New().SetVertexBuffer("v", BufferHandle.FromGPUBuffer(owner)).Draw(3);
        var mark = pass.Buffer.Mark();
        try
        {
            pass.Batch(Replay.DrawCallBatch.New().DrawCall(draw));
            // The generated method rolls back its own opcode after a partial
            // string write. Restore the outer transaction, including Child.
            draw.SetVertexBuffer(new string('x', 4096), null);
        }
        catch (ArgumentNullException)
        {
            pass.Buffer.Restore(mark);
            return new WeakReference(owner);
        }
        throw new InvalidOperationException("Null GPU buffer unexpectedly recorded");
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static WeakReference VerifyOwner(CRenderBackend device, ImageHandle target)
    {
        var pass = Replay.RenderPass.New(target);
        var live = AppendOwner(device, pass);
        var before = pass.Encode();
        var rolledBack = RollBackOwner(device, pass);
        GC.Collect(GC.MaxGeneration, GCCollectionMode.Forced, true);
        using var owner = live.Target as GPUBuffer ??
            throw new InvalidOperationException("Record lost its GPUBuffer before submission");
        if (rolledBack.IsAlive || !before.SequenceEqual(pass.Encode()))
            throw new InvalidOperationException("Restored parent still holds a discarded child");
        using var scratch = GPUGraph.Create();
        scratch.Rast(pass);
        owner.Dispose();
        try { scratch.Rast(pass); }
        catch (InvalidOperationException ex) when (ex.Message.Contains("Batch[0]") && ex.Message.Contains("Draw[0]"))
        {
            if (scratch.GetPassIndices().Length == 1) return live;
        }
        throw new InvalidOperationException("Stale owner changed submitted graph");
    }

    private static void VerifyRecorder(CRenderBackend device, ImageHandle target)
    {
        // Fail within a single generated command after the first live object
        // was retained. Encoding after disposal catches a leaked validation entry.
        var compute = Replay.ComputeBatch.New();
        var empty = compute.Encode();
        var shader = new ShaderInfo { path = "Shaders/Test/TestComputeVertexBuffer" };
        using (var parameters = device.CreateShaderStruct("TestComputeBufferParams"))
        {
            try
            {
                compute.Dispatch(shader, "computeMain", 1, 1, 1,
                    new System.Collections.Generic.Dictionary<string, ShaderStruct> {
                        ["computeParams"] = parameters, ["bad"] = null
                    });
                throw new InvalidOperationException("Missing compute parameter was accepted");
            }
            catch (ArgumentNullException) { }
        }
        if (!empty.SequenceEqual(compute.Encode()))
            throw new InvalidOperationException("Failed dispatch left partial bytes");

        var draw = Replay.DrawCall.New().Draw(3);
        var first = Replay.DrawCallBatch.New().DrawCall(draw);
        var second = Replay.DrawCallBatch.New().DrawCall(draw);
        var saved = Replay.RenderPass.New(target).Batch(first).Encode();
        try
        {
            draw.SetVertexBuffer(new string('x', 4096), null);
            throw new InvalidOperationException("Failed write was accepted");
        }
        catch (ArgumentNullException) { }
        foreach (var invalid in new[] { BufferHandle.Invalid, BufferHandle.FromName(""),
                                         new BufferHandle(0u, 1UL, "unexpected token") })
        {
            try
            {
                draw.SetVertexBuffer("rejected", invalid);
                throw new InvalidOperationException("Malformed buffer channel was recorded");
            }
            catch (ArgumentException ex) when (ex.Message.Contains("BufferHandle")) { }
        }
        draw.SetVertexBuffer("v", BufferHandle.FromName("retry"));
        var clean = Replay.DrawCall.New().Draw(3).SetVertexBuffer("v", BufferHandle.FromName("retry"));
        var expected = Replay.RenderPass.New(target).Batch(Replay.DrawCallBatch.New()
            .DrawCall(Replay.DrawCall.New().Draw(3)).DrawCall(clean)).Encode();
        foreach (var batch in new[] { first, second })
        {
            if (!saved.SequenceEqual(Replay.RenderPass.New(target).Batch(batch).Encode()) ||
                !expected.SequenceEqual(Replay.RenderPass.New(target).Batch(batch.DrawCall(draw)).Encode()))
                throw new InvalidOperationException("Child rollback changed a parent or retry payload");
        }
        // Cross several block boundaries, then append more commands to both
        // levels. Each parent must see the bytes present at its append site.
        var large = Replay.DrawCallBatch.New();
        for (int i = 0; i < 1200; ++i) large.DrawCall(clean);
        var frozen = Replay.RenderPass.New(target).Batch(large);
        var bytes = frozen.Encode();
        var other = Replay.RenderPass.New(target).Batch(large);
        var checkpoint = other.Buffer.Mark();
        large.DrawCall(Replay.DrawCall.New().Draw(99));
        other.Batch(large);
        other.Buffer.Restore(checkpoint);
        if (!bytes.SequenceEqual(frozen.Encode()) || !bytes.SequenceEqual(other.Encode()))
            throw new InvalidOperationException("Segmented parent changed after reuse or rollback");

        var released = VerifyOwner(device, target);
        GC.Collect(GC.MaxGeneration, GCCollectionMode.Forced, true);
        if (released.IsAlive) throw new InvalidOperationException("Retired record still retains GPUBuffer");
    }

    private static GPUGraph channelGraph;

    // e004e88e, GPR2 RenderPass.New(ImageHandle). Keep this oracle independent of both generators.
    private static byte[] SingleTarget(uint kind, ulong token, string name = "")
    {
        using var bytes = new System.IO.MemoryStream();
        using var writer = new System.IO.BinaryWriter(bytes);
        byte[] text = System.Text.Encoding.UTF8.GetBytes(name);
        writer.Write(0x32525047u);
        writer.Write(3520593689u);
        writer.Write(20 + text.Length);
        writer.Write(374812188u);
        writer.Write(kind);
        writer.Write(token);
        writer.Write(text.Length);
        writer.Write(text);
        return bytes.ToArray();
    }

    internal static string RecordChannels(ScriptRenderTarget capture, ScriptRenderTarget window)
    {
        ReleaseChannels();
        var graph = channelGraph = GPUGraph.Create();
        ulong texture = capture.CaptureTextureToken, surface = window.WindowHandleToken;
        byte[] oldTexture = SingleTarget(1, texture);
        byte[] oldWindow = SingleTarget(2, surface);
        var newTexture = Replay.RenderPass.New(capture.Image);
        var newWindow = Replay.RenderPass.New(window.Image);
        const string label = "别名\0二";
        if (texture == 0 || surface == 0 || surface == texture ||
            !oldTexture.SequenceEqual(newTexture.Encode()) || !oldWindow.SequenceEqual(newWindow.Encode()) ||
            !SingleTarget(0, 0, label).SequenceEqual(Replay.RenderPass.New(ImageHandle.FromName(label)).Encode()))
            throw new InvalidOperationException("resource factory changed the GPR2 wire contract");
        foreach (var invalid in new[] { ImageHandle.Invalid, new ImageHandle(1u, texture, "extra"),
                                         new ImageHandle(2u, 0, ""), ImageHandle.FromName("") })
        {
            try
            {
                _ = Replay.RenderPass.New(new[] { capture.Image, invalid });
                throw new InvalidOperationException("Malformed attachment array was recorded");
            }
            catch (ArgumentException ex) when (ex.Message.Contains("ImageHandle")) { }
        }
        GraphCommands.SubmitRaw(graph, false, oldTexture);
        GraphCommands.SubmitRaw(graph, false, oldWindow);
        var before = graph.GetPassIndices();
        void Reject(byte[] bytes, string diagnostic = "资源通道或载荷不符", int code = 1010)
        {
            try { GraphCommands.SubmitRaw(graph, false, bytes); }
            catch (GPUGraphException ex) when (ex.Code == code && ex.Message.Contains(diagnostic))
            {
                if (before.Length == 2 && before.SequenceEqual(graph.GetPassIndices())) return;
                throw new InvalidOperationException("invalid resource changed the graph", ex);
            }
            throw new InvalidOperationException("accepted invalid resource channel");
        }
        Reject(SingleTarget(77, texture));
        Reject(SingleTarget(1, surface), "对象句柄失效或类型不符", 1011);
        Reject(SingleTarget(2, texture), "对象句柄失效或类型不符", 1011);
        Reject(SingleTarget(1, 0), "对象句柄失效或类型不符", 1011);
        Reject(SingleTarget(2, surface, "extra"));
        Reject(SingleTarget(0, 0));
        Reject(SingleTarget(0, texture, label));
        Reject(SingleTarget(3, 0));
        Reject(oldWindow[..^1], "载荷不完整");
        graph.Rast(newTexture);
        graph.Rast(newWindow);
        graph.Present(window.Image);
        return $" channelGraph={graph.NativeSelf} channelTexture={capture.CaptureTextureSelf}" +
               $" channelWindow={window.WindowHandleSelf}";
    }

    internal static void ReleaseChannels()
    {
        channelGraph?.Dispose();
        channelGraph = null;
    }

    private static void VerifyRejectedRecords(GPUGraph graph)
    {
        var before = graph.GetPassIndices();
        void Reject(string reason, byte[] payload, bool compute = false)
        {
            try { GraphCommands.SubmitRaw(graph, compute, payload); }
            catch (GPUGraphException ex)
            {
                if (before.Length == 2 && before.SequenceEqual(graph.GetPassIndices())) return;
                throw new InvalidOperationException($"{reason} changed the graph", ex);
            }
            throw new InvalidOperationException($"{reason} accepted");
        }

        var valid = Generated.Graph.RenderPass.New(targets[0].Image);
        var bytes = valid.Encode();
        Reject("truncated header", bytes[..5]);
        Reject("truncated record", bytes[..^1]);
        Reject("wrong destination", bytes, true);
        Array.Clear(bytes, 12, 4);
        Reject("unknown factory ID", bytes);
        Reject("attachment index out of bounds",
            valid.SetAttachmentConfig(5, Generated.Graph.AttachmentConfig.Clear()).Encode());
    }

    internal static void Release()
    {
        ReleaseDual();
        matrices?.Dispose();
        matrices = null;
        writer?.Dispose();
        writer = null;
        typed?.Dispose();
        typed = null;
        parameterGraph?.Dispose();
        parameterGraph = null;
        foreach (var output in parameterOutputs) output?.Dispose();
        Array.Clear(parameterOutputs);
        sharedParameterGraph?.Dispose();
        sharedParameterGraph = null;
        sharedParameterOutput?.Dispose();
        sharedParameterOutput = null;
        names?.Dispose();
        names = null;
        uploads?.Dispose();
        uploads = null;
        foreach (var graph in graphs) graph?.Dispose();
        foreach (var target in targets) target?.Dispose();
        Array.Clear(graphs);
        Array.Clear(targets);
    }
}
