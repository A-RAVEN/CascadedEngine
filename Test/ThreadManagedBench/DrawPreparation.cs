using System.Diagnostics;
using System.Runtime.InteropServices;
using Scripting.Managed;
using Scripting.Managed.Scene;
using SceneModel = Scripting.Managed.Scene.Scene;
using static ThreadManagedBench.Program;

namespace ThreadManagedBench;

public static partial class DrawPreparation
{
    private const int BlockSize = 8;
    private static readonly TimeSpan Limit = TimeSpan.FromSeconds(5);
    private static WorkerHost? host;
    private static SceneModel? scene;
    private static uint owner;

    [StructLayout(LayoutKind.Sequential)]
    private unsafe struct Packet
    {
        internal uint Ordinal;
        internal uint Key;
        internal fixed float Positions[9];
        internal fixed float Colors[9];
    }

    [UnmanagedCallersOnly]
    public static int Invoke(int op, nint pool, int count, int mode, nint output, nint stats)
    {
        try
        {
            return op switch
            {
                0 => Open(pool),
                1 => Prepare(count, mode, output, stats, parallel: false),
                2 => Prepare(count, mode, output, stats, parallel: true),
                3 => Close(),
                4 => ExportVisibility(pool, count, mode, output, stats),
                5 => PrepareVisibility(pool, count, mode, output, stats, parallel: false),
                6 => PrepareVisibility(pool, count, mode, output, stats, parallel: true),
                _ => throw new ArgumentOutOfRangeException(nameof(op)),
            };
        }
        catch (Exception ex)
        {
            try { Console.Error.WriteLine($"Managed draw preparation op={op} count={count} mode={mode}: {ex}"); }
            catch { }
            return -1;
        }
    }

    private static int Open(nint pool)
    {
        Check(host == null && SceneRuntime.Active == null, "A managed scene or worker host is already active.");
        Check(pool != 0 && Marshal.SizeOf<Packet>() == 80, "Invalid manager or draw-packet layout.");
        var exe = Environment.ProcessPath ?? throw new InvalidOperationException("Missing native host executable path.");
        var nativeHost = Path.Combine(Path.GetDirectoryName(exe)!, "WorkerTestHost.dll");
        var borrowed = new WorkerHost(nativeHost, pool);
        try
        {
            borrowed.Start();
            Check(borrowed.Count > 0 && !borrowed.IsCurrentWorker, "Draw preparation must be initialized by the main owner.");
            var active = SceneModel.Create("draw preparation");
            SceneRuntime.Register(active);
            owner = GetCurrentThreadId();
            scene = active;
            host = borrowed;
            return 1;
        }
        catch
        {
            borrowed.Dispose();
            throw;
        }
    }

    private static WorkerHost GetOwner()
    {
        var active = host ?? throw new InvalidOperationException("The managed draw host is not initialized.");
        Check(GetCurrentThreadId() == owner && !active.IsCurrentWorker, "The caller does not own draw preparation.");
        return active;
    }

    private static int Close()
    {
        var active = GetOwner();
        try { SceneRuntime.Unregister(scene!); }
        finally
        {
            active.Dispose();
            ClearVisibility();
            scene = null;
            host = null;
            owner = 0;
        }
        Check(WorkerHost.Pending() == (0, 0, 0) && WorkerHost.Publishing == 0,
            "Managed draw callbacks were retained after closing the borrowed host.");
        return 1;
    }

    private static int Prepare(int count, int mode, nint output, nint stats, bool parallel, VisibilityFrame? visibility = null)
    {
        var active = GetOwner();
        var scope = scene!.Tasks;
        Check(count >= 0 && mode is >= 0 and <= 3 && stats != 0 && (count == 0 || output != 0),
            "Invalid draw preparation arguments.");
        int blockSize = visibility == null ? BlockSize : VisibilityBlockSize;
        Check(mode < 2 || count > blockSize, "An interrupted batch needs a successful sibling block.");
        WriteStats(stats, 0, 0, 0);
        using var cancel = mode == 3 ? new CancellationTokenSource() : null;
        long start = Stopwatch.GetTimestamp();
        var batch = new Batch(active, owner, count, mode, parallel, cancel, blockSize, visibility);
        try
        {
            if (parallel) AwaitWithPump(active, PrepareParallel(scope, batch));
            else PrepareSerial(batch);
        }
        catch (ControlledFailure) when (mode == 2)
        {
            return Interrupted(active, batch, stats, start);
        }
        catch (OperationCanceledException ex) when (mode == 3 && ex.CancellationToken == cancel!.Token && cancel.IsCancellationRequested)
        {
            return Interrupted(active, batch, stats, start);
        }

        Check(mode < 2 && ReferenceEquals(SceneRuntime.Active, scene) && !scope.Token.IsCancellationRequested,
            "An interrupted or stale plan reached draw publication.");
        long last = batch.ValidateComplete();
        Check(GetCurrentThreadId() == owner && !active.IsCurrentWorker, "Draw packets were merged away from the main owner.");
        Publish(batch, output);
        long transferred = Stopwatch.GetTimestamp();
        WriteStats(stats, Ns(start, last), Ns(last, transferred), batch.ParticipantCount());
        if (mode == 1) WaitDrained();
        return 1;
    }

    private static int Interrupted(WorkerHost active, Batch batch, nint stats, long start)
    {
        long last = batch.ValidateInterrupted();
        Check(GetCurrentThreadId() == owner && !active.IsCurrentWorker, "An interrupted draw batch escaped the owning thread.");
        WaitDrained();
        // An interrupted batch never has an output transfer, so its merge interval is zero.
        WriteStats(stats, Ns(start, last), 0, batch.ParticipantCount());
        return 0;
    }

    private static void PrepareSerial(Batch batch)
    {
        if (batch.Blocks.Length == 0) batch.FinishEmpty();
        for (int i = 0; i < batch.Blocks.Length; ++i)
            batch.Prepare(batch.Mode == 1 ? batch.Blocks.Length - 1 - i : i);
    }

    private static async Task PrepareParallel(ScriptTaskScope scope, Batch batch)
    {
        int count = batch.Blocks.Length;
        if (batch.Mode >= 2)
        {
            var siblings = new Task[count - 1];
            for (int index = 0; index < siblings.Length; ++index) siblings[index] = OnWorker(index);
            await Task.WhenAll(siblings).ConfigureAwait(false);
            await OnWorker(count - 1).ConfigureAwait(false);
        }
        else if (count != 0)
        {
            var tasks = new Task[count];
            Task? dependency = null;
            for (int i = 0; i < count; ++i)
            {
                int index = batch.Mode == 1 ? count - 1 - i : i;
                tasks[index] = OnWorker(index, dependency);
                if (batch.Mode == 1) dependency = tasks[index];
            }
            await Task.WhenAll(tasks).ConfigureAwait(false);
        }
        else batch.FinishEmpty();
        await scope.SwitchToMainThread();

        async Task OnWorker(int index, Task? dependency = null)
        {
            if (dependency != null) await dependency.ConfigureAwait(false);
            await scope.SwitchToWorker(batch.Token);
            batch.Prepare(index);
        }
    }

    private static void AwaitWithPump(WorkerHost active, Task task)
    {
        long deadline = Stopwatch.GetTimestamp() + 5 * Stopwatch.Frequency;
        int polls = 0;
        while (!task.IsCompleted)
        {
            int pumped = active.PumpMain(1);
            Check(pumped >= 0, "Managed draw preparation could not advance the main queue.");
            if (pumped == 0) Thread.Yield();
            if ((++polls & 63) == 0) Check(Stopwatch.GetTimestamp() < deadline, "Draw preparation did not settle.");
        }
        task.GetAwaiter().GetResult();
    }

    private static void WaitDrained() => Check(SpinWait.SpinUntil(() =>
        WorkerHost.Pending() == (0, 0, 0) && WorkerHost.Publishing == 0, Limit), "Managed draw preparation retained callbacks.");

    private static unsafe void Publish(Batch batch, nint output)
    {
        var destination = new Span<Packet>((void*)output, batch.Count);
        int offset = 0;
        foreach (Packet[]? block in batch.Blocks)
        {
            Packet[] records = block!;
            records.AsSpan().CopyTo(destination[offset..]);
            offset += records.Length;
        }
    }

    private static unsafe void WriteStats(nint output, ulong prepare, ulong join, ulong participants)
    {
        var fields = (ulong*)output;
        fields[0] = prepare;
        fields[1] = join;
        fields[2] = participants;
    }

    private static ulong Ns(long start, long end) => (ulong)((end - start) * (1_000_000_000d / Stopwatch.Frequency));

    private static unsafe Packet CreatePacket(int value)
    {
        float x = (value & 1) != 0 ? .5f : -.5f;
        float y = (value & 2) != 0 ? .5f : -.5f;
        Packet packet = default;
        packet.Ordinal = (uint)value;
        packet.Key = (uint)((value / 2) % 7);
        packet.Positions[0] = x - .375f;
        packet.Positions[1] = y - .375f;
        packet.Positions[2] = .5f;
        packet.Positions[3] = x + .375f;
        packet.Positions[4] = y - .375f;
        packet.Positions[5] = .5f;
        packet.Positions[6] = x;
        packet.Positions[7] = y + .375f;
        packet.Positions[8] = .5f;
        int channel = value % 3;
        for (int vertex = 0; vertex < 3; ++vertex) packet.Colors[vertex * 3 + channel] = 1f;
        return packet;
    }

    private sealed class ControlledFailure : Exception { }

    private sealed class Batch
    {
        private readonly WorkerHost workerHost;
        private readonly uint main;
        private readonly bool parallel;
        private readonly CancellationTokenSource? cancel;
        private readonly int blockSize;
        private readonly VisibilityFrame? visibility;
        private readonly uint[] threads;
        private readonly long[] finished;
        private readonly int[]? order;
        private int orderCount;
        private long empty;
        internal readonly Packet[]?[] Blocks;
        internal readonly int Count;
        internal readonly int Mode;

        internal Batch(WorkerHost workerHost, uint main, int count, int mode, bool parallel,
            CancellationTokenSource? cancel, int blockSize, VisibilityFrame? visibility)
        {
            this.workerHost = workerHost;
            this.main = main;
            this.parallel = parallel;
            this.cancel = cancel;
            this.blockSize = blockSize;
            this.visibility = visibility;
            Count = count;
            Mode = mode;
            int blocks = count == 0 ? 0 : 1 + (count - 1) / blockSize;
            Blocks = new Packet[blocks][];
            threads = new uint[blocks];
            finished = new long[blocks];
            order = mode == 1 ? new int[blocks] : null;
        }

        internal CancellationToken Token => cancel?.Token ?? default;
        internal void FinishEmpty() => empty = Stopwatch.GetTimestamp();

        internal void Prepare(int index)
        {
            uint thread = GetCurrentThreadId();
            Check(parallel ? thread != main && workerHost.IsCurrentWorker : thread == main && !workerHost.IsCurrentWorker,
                "A draw preparation block used an ineligible thread.");
            threads[index] = thread;
            try
            {
                int begin = index * blockSize;
                var packets = new Packet[Math.Min(blockSize, Count - begin)];
                if (visibility == null)
                {
                    for (int i = 0; i < packets.Length; ++i) packets[i] = CreatePacket(begin + i);
                }
                else visibility.Fill(packets, begin);
                if (index == Blocks.Length - 1)
                {
                    if (Mode == 2) throw new ControlledFailure();
                    if (Mode == 3)
                    {
                        cancel!.Cancel();
                        Token.ThrowIfCancellationRequested();
                    }
                }
                Blocks[index] = packets;
                if (order != null) order[Interlocked.Increment(ref orderCount) - 1] = index;
            }
            finally { finished[index] = Stopwatch.GetTimestamp(); }
        }

        internal long ValidateComplete()
        {
            if (order != null) Check(orderCount == order.Length, "Missing reverse draw completion.");
            for (int index = 0; index < Blocks.Length; ++index)
            {
                Check(Blocks[index]?.Length == Math.Min(blockSize, Count - index * blockSize) && finished[index] != 0,
                    "Draw preparation missed an assigned block.");
                if (order != null) Check(order[index] == Blocks.Length - 1 - index, "Draw blocks did not complete in reverse order.");
            }
            return finished.Length == 0 ? empty : finished.Max();
        }

        internal long ValidateInterrupted()
        {
            int last = Blocks.Length - 1;
            Check(Blocks[last] == null && finished[last] != 0, "The injected block did not interrupt before producing its result.");
            for (int i = 0; i < last; ++i)
                Check(Blocks[i] != null && finished[i] > 0 && finished[i] <= finished[last],
                    "An interrupted draw batch did not preserve successful sibling completion.");
            return finished[last];
        }

        internal ulong ParticipantCount() => (ulong)threads.Where(static thread => thread != 0).Distinct().Count();
    }
}
