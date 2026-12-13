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
internal static class GraphBuilderProbe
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
        VerifyRejectedRecords(graphs[2]);
        VerifyRecorder(device.Native, targets[0].Image);
        EngineLog.Write("[graph-recorder] verified rollback, ownership and collection");
        EngineLog.Write($"[托管 读数] probe=generated-graph graphSelf={graphs[0].NativeSelf} " +
            $"extraGraphSelf={graphs[1].NativeSelf} snapshotGraphSelf={graphs[2].NativeSelf}");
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
        foreach (var graph in graphs) graph?.Dispose();
        foreach (var target in targets) target?.Dispose();
        Array.Clear(graphs);
        Array.Clear(targets);
    }
}
