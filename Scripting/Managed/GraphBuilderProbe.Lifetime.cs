using System;
using System.Collections.Generic;
using System.Runtime.CompilerServices;
using System.Threading;
using System.Threading.Tasks;
using Scripting.Generated.Bindings.GraphicsBackend;
using Scripting.Generated.Graph;
using Scripting.Generated.Bindings;
using ComputeBatch = Scripting.Generated.Graph.ComputeBatch;
using ComputeDispatch = Scripting.Generated.Graph.ComputeDispatch;

namespace Scripting.Managed;

internal static partial class GraphBuilderProbe
{
    private static readonly TimeSpan BarrierLimit = TimeSpan.FromSeconds(10);

    private static void RequireSnapshot(bool ok, string message)
    {
        if (!ok) throw new InvalidOperationException("Snapshot lifetime: " + message);
    }

    private static bool RejectsNewUse(SnapshotSession session)
    {
        try { using var use = session.Enter(); return false; }
        catch (ObjectDisposedException) { return true; }
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static WeakReference AbandonParents(CRenderBackend issuer)
    {
        using var buffer = Storage(issuer, 12);
        using var source = issuer.CreateShaderStruct("TestComputeBufferParams")
            .SetBuffer("RWVertexBuffer", BufferHandle.FromGPUBuffer(buffer), 0);
        var shader = new ShaderInfo { path = "Shaders/Test/TestComputeVertexBuffer" };
        var child = ComputeDispatch.Create(shader, 1, 1, 1).SetParam("computeParams", source);
        var one = ComputeBatch.New().Dispatch(child);
        var two = ComputeBatch.New().Dispatch(child);
        GC.KeepAlive(one);
        return new WeakReference(two);
    }

    private static unsafe void VerifyAbandon(CRenderBackend device)
    {
        int returned = 0;
        var session = new SnapshotSession(lease =>
        {
            Host.ReleaseSnapshot(lease);
            ++returned;
        });
        using var issuer = new CRenderBackend(new CRenderBackendLease
            { Self = (void*)device.NativeSelf, Snapshots = session });
        var last = AbandonParents(issuer);
        GC.Collect(GC.MaxGeneration, GCCollectionMode.Forced, true);
        GC.WaitForPendingFinalizers();
        RequireSnapshot(!last.IsAlive && returned == 0, "finalizer called native release");
        session.Drain();
        RequireSnapshot(returned == 1, "lost abandoned snapshot");
        session.Drain();
        session.Close();
        RequireSnapshot(returned == 1, "duplicate release after drain");
        EngineLog.Write("[snapshot] parents=2 finalizer=0 drain=1 close=0");
    }

    // Deliberately keep a real cleared-on-close record alive beyond its binding.
    [MethodImpl(MethodImplOptions.NoInlining)]
    private static unsafe WeakReference RetireRecord(CRenderBackend device, List<ulong> releases)
    {
        var session = new SnapshotSession(lease =>
        {
            var token = lease.Handle;
            Host.ReleaseSnapshot(lease);
            RequireSnapshot(lease.Disposed && !releases.Contains(token), "duplicate native return");
            releases.Add(token);
        });
        using var issuer = new CRenderBackend(new CRenderBackendLease
            { Self = (void*)device.NativeSelf, Snapshots = session });
        using var buffer = Storage(issuer, 12);
        using var source = issuer.CreateShaderStruct("TestComputeBufferParams")
            .SetBuffer("RWVertexBuffer", BufferHandle.FromGPUBuffer(buffer), 0);
        var shader = new ShaderInfo { path = "Shaders/Test/TestComputeVertexBuffer" };
        var child = ComputeDispatch.Create(shader, 1, 1, 1).SetParam("computeParams", source);
        var record = ComputeBatch.New().Dispatch(child);
        var mark = record.Buffer.Mark();
        var bytes = record.Encode();
        RejectSecondParameter(issuer, record, shader);
        RequireSnapshot(releases.Count == 1 && record.Buffer.Mark() == mark &&
            bytes.AsSpan().SequenceEqual(record.Encode()), "failed append did not exclusively return its prefix");
        using var graph = issuer.CreateRecordingGraph();
        graph.Comp(record);
        session.Close();
        session.Close();
        RequireSnapshot(releases.Count == 2, "close must reclaim just the surviving token");
        try { graph.Comp(record); throw new InvalidOperationException("stale replay"); }
        catch (ObjectDisposedException) { }
        try { child.SetParam("computeParams", source); throw new InvalidOperationException("stale capture"); }
        catch (ObjectDisposedException) { }
        return new WeakReference(record);
    }

    // Control the admission barrier without parking a native callback under a driver lock.
    private static void ClosingRace(string operation)
    {
        using var arrived = new ManualResetEventSlim();
        using var proceed = new ManualResetEventSlim();
        var completed = new List<ulong>();
        void Pause()
        {
            arrived.Set();
            RequireSnapshot(proceed.Wait(BarrierLimit), "timeout waiting for close");
        }
        var session = new SnapshotSession(lease =>
        {
            if (operation == "return" && lease.Handle == 1) Pause();
            lock (completed) completed.Add(lease.Handle);
        });
        var first = new ShaderStructLease { Handle = 1, Snapshots = session };
        var second = new ShaderStructLease { Handle = 2, Snapshots = session };
        using (session.Enter())
        {
            session.Register(first);
            if (operation != "capture") session.Register(second);
        }
        var worker = Task.Run(() =>
        {
            if (operation == "return") { session.Discard(first); return; }
            using var use = session.Enter();
            Pause();
            if (operation == "capture") session.Register(second);
        });
        RequireSnapshot(arrived.Wait(BarrierLimit), "worker never entered");
        var close = Task.Run(session.Close);
        try
        {
            RequireSnapshot(SpinWait.SpinUntil(() => RejectsNewUse(session), BarrierLimit), "gate never closed");
            lock (completed) RequireSnapshot(!close.IsCompleted && completed.Count == 0, "premature close");
        }
        finally { proceed.Set(); }
        RequireSnapshot(Task.WaitAll(new[] { worker, close }, BarrierLimit), "close deadlocked");
        session.Close();
        session.Return(first);
        completed.Sort();
        RequireSnapshot(completed.Count == 2 && completed[0] == 1 && completed[1] == 2, "unbalanced returns");
        EngineLog.Write($"[snapshot] {operation} admitted, closing, drained=1,2, late=0");
    }

    private static void VerifySnapshotLifetime(CRenderBackend device)
    {
        foreach (string op in new[] { "capture", "replay", "return" }) ClosingRace(op);
        VerifyAbandon(device);
        var releases = new List<ulong>();
        var abandoned = RetireRecord(device, releases);
        int newer = 0;
        var next = new SnapshotSession(_ => ++newer);
        using (next.Enter()) next.Register(new ShaderStructLease { Handle = releases[1], Snapshots = next });
        GC.Collect(GC.MaxGeneration, GCCollectionMode.Forced, true);
        GC.WaitForPendingFinalizers();
        next.Drain();
        RequireSnapshot(!abandoned.IsAlive && releases.Count == 2 && newer == 0, "late finalizer crossed generation");
        next.Close();
        RequireSnapshot(newer == 1, "new generation lost its lease");

        int attempts = 0;
        var partial = new SnapshotSession(_ => { ++attempts; throw new InvalidOperationException("injected"); });
        using (partial.Enter()) partial.Register(new ShaderStructLease { Handle = 1, Snapshots = partial });
        for (int i = 0; i < 2; ++i)
        {
            try { partial.Close(); throw new InvalidOperationException("lost release error"); }
            catch (InvalidOperationException ex) when (ex.InnerException?.Message == "injected") { }
        }
        RequireSnapshot(attempts == 1, "retried unknown release");
        EngineLog.Write($"[snapshot] native={releases[0]},{releases[1]} rollback=1 close=1 late=0 reused=1 fault=1");
    }
}
