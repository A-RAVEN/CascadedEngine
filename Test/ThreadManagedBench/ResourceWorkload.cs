using System.Diagnostics;
using System.Numerics;
using System.Runtime.InteropServices;
using System.Text.Json;
using Scripting.Managed;
using Scripting.Managed.Scene;
using SceneModel = Scripting.Managed.Scene.Scene;
using static ThreadManagedBench.Program;

namespace ThreadManagedBench;

internal static class ResourceWorkload
{
    private const int Repeats = 24;
    private const uint BundleDigest = 0xa5f2048a;
    private const uint TextureDigest = 0x37364386;
    private static readonly TimeSpan Limit = TimeSpan.FromSeconds(5);
    private enum LoadingMode { Serial, Individual, Packed }

    private readonly record struct Part(nint Handle, int Error, ulong Read, ulong Decode, long End, uint Thread);
    private readonly record struct Series(long Total, ulong Read, ulong Decode, long Join, long Resolve, long Commit, uint[] Threads, int Jobs);

    internal static void Run(WorkerHost host, string variant, string dllPath)
    {
        LoadingMode loading = variant switch
        {
            "resource-serial" => LoadingMode.Serial,
            "resource-switch" => LoadingMode.Individual,
            "resource-packed" => LoadingMode.Packed,
            _ => throw new ArgumentException("Unknown managed resource workload variant.", nameof(variant)),
        };
        int workers = host.Count;
        Check(workers > 0, "The resource workload needs a background worker for its lifetime probe.");
        int resident = Environment.GetEnvironmentVariable("CA_TEXTURE_RESIDENT") switch
        {
            null => -1,
            "0" => 0,
            "2" => 2,
            "3" => 3,
            "4" => 4,
            _ => throw new InvalidOperationException("CA_TEXTURE_RESIDENT must be 0, 2, 3 or 4 when set."),
        };
        bool multiTexture = resident >= 0;
        Check(loading != LoadingMode.Packed || multiTexture, "Packed loading requires a six-branch texture fixture.");
        uint digest = multiTexture ? TextureDigest : BundleDigest;
        uint main = GetCurrentThreadId();
        using var fixture = new Fixture(dllPath, resident, loading == LoadingMode.Packed);
        if (multiTexture)
            Check(fixture.Live == 0 && fixture.Parts == fixture.IdleParts, "The texture cache did not preload the requested residents.");
        using var publication = new Publication();
        using var watchdog = new Timer(_ =>
        {
            Console.Error.WriteLine($"Managed {variant} resource workload timed out.");
            Environment.Exit(1);
        }, null, TimeSpan.FromSeconds(45), Timeout.InfiniteTimeSpan);
        var scene = SceneModel.Create("resource workload");
        SceneRuntime.Register(scene);
        try
        {
            int lastBatchHits = 0;
            var first = RunValid();
            for (int i = 0; i < 3; ++i) RunValid();
            var samples = new Series[Repeats];
            var participants = new HashSet<uint>();
            for (int i = 0; i < samples.Length; ++i)
            {
                samples[i] = RunValid();
                participants.UnionWith(samples[i].Threads);
            }
            Check(participants.Count > 0 && participants.Count <= (loading == LoadingMode.Serial ? 1 : workers),
                "Invalid resource compute participation.");

            int orderings = 0, faults = 0, failedBranchesExited = 0;
            foreach (int[] requested in new[] { Enumerable.Range(0, fixture.Branches).ToArray(),
                         Enumerable.Range(0, fixture.Branches).Reverse().ToArray() })
            {
                var order = new Order(requested);
                RunValid(order, retain: true);
                Check(order.Actual.AsSpan().SequenceEqual(requested), "The resource branches did not complete in the requested order.");
                ++orderings;
            }

            Bundle old = publication.Current!;
            int beforeFaults = publication.Deliveries;
            (int Code, int Branch, string Stage)[] faultsToTry = [(1, 1, "read"), (2, 0, "decode"), (3, 2, "resolve")];
            foreach (var expected in faultsToTry)
            {
                try
                {
                    AwaitWithPump(host, Load(host, fixture, publication, scene.Tasks, main, workers, loading, expected.Code));
                    throw new InvalidOperationException("A broken resource dependency was published.");
                }
                catch (LoadFailure failure)
                {
                    Check((failure.Code, failure.Branch, failure.Stage) == expected && failure.Exited == fixture.Branches,
                        $"Unexpected resource failure {failure.Code}, {failure.Branch}, {failure.Stage}; exited={failure.Exited}.");
                    failedBranchesExited += failure.Exited;
                    ++faults;
                }
                Check(ReferenceEquals(old, publication.Current) && publication.Deliveries == beforeFaults,
                    "A failed resource batch replaced the old publication.");
                VerifyPublished();
            }

            int failedPublications = publication.Deliveries - beforeFaults;
            var consumers = VerifyConsumers(host, fixture, publication, scene.Tasks, main, digest);
            fixture.DisableTextureCache();
            int remaining = fixture.Live, remainingParts = fixture.Parts;
            Check(remaining == 0 && remainingParts == 0, "The last resource holder did not release its bundle and branches.");
            WaitDrained(host);

            var checks = new Dictionary<string, int>
            {
                ["verified"] = 1, ["remaining"] = remaining, ["remaining_parts"] = remainingParts,
                ["orderings"] = orderings, ["faults"] = faults, ["failed_branches_exited"] = failedBranchesExited,
                ["failed_publications"] = failedPublications, ["publications"] = publication.Deliveries,
                ["consumers"] = consumers.Count, ["canceled_consumers"] = consumers.Canceled,
                ["survivor_reads"] = consumers.SurvivorReads, ["stale_writes"] = consumers.StaleWrites,
                ["thread_affinity"] = 1, ["delivery_on_main"] = 1, ["jobs_per_batch"] = samples[0].Jobs,
            };
            if (multiTexture) checks["cache_hits_per_batch"] = lastBatchHits;
            Console.WriteLine("EXEC_RESULT " + JsonSerializer.Serialize(new
            {
                @case = multiTexture ? "textures" : "bundle", variant, workers, participants = participants.Count,
                main_participated = participants.Contains(main) ? 1 : 0, n = fixture.Branches, checksum = digest.ToString("x8"),
                metrics = new
                {
                    total_ns = samples.Select(static s => s.Total).ToArray(),
                    read_ns = samples.Select(static s => s.Read).ToArray(),
                    decode_ns = samples.Select(static s => s.Decode).ToArray(),
                    join_ns = samples.Select(static s => s.Join).ToArray(),
                    resolve_ns = samples.Select(static s => s.Resolve).ToArray(),
                    commit_ns = samples.Select(static s => s.Commit).ToArray(),
                    first_total_ns = new[] { first.Total },
                    first_read_ns = new[] { first.Read },
                    first_decode_ns = new[] { first.Decode },
                    first_join_ns = new[] { first.Join },
                    first_resolve_ns = new[] { first.Resolve },
                    first_commit_ns = new[] { first.Commit },
                },
                checks,
                threads = participants.Order().ToArray(),
            }));

            Series RunValid(Order? order = null, bool retain = false)
            {
                int before = publication.Deliveries;
                int hitsBefore = multiTexture ? fixture.CacheHits : 0;
                var sample = AwaitWithPump(host, Load(host, fixture, publication, scene.Tasks, main, workers, loading, fault: 0, order: order));
                if (multiTexture)
                {
                    lastBatchHits = fixture.CacheHits - hitsBefore;
                    Check(lastBatchHits == resident, $"Expected {resident} resident texture hits, saw {lastBatchHits}.");
                }
                Check(publication.Deliveries == before + 1, "A resource batch did not publish exactly once.");
                VerifyPublished();
                if (!retain)
                {
                    publication.Dispose();
                    Check(fixture.Live == 0 && fixture.Parts == fixture.IdleParts,
                        "A completed sample retained a bundle or nonresident input branch.");
                }
                return sample;
            }

            void VerifyPublished()
            {
                Check(publication.Current != null && publication.Current.Digest() == digest,
                    "The published bundle did not match the full decoded resource digest.");
                Check(fixture.Live == 1 && fixture.Parts == fixture.Branches, "A resource batch retained partial or superseded results.");
            }
        }
        finally
        {
            SceneRuntime.Unregister();
            WaitDrained(host);
        }
    }

    private static async Task<Series> Load(WorkerHost host, Fixture fixture, Publication publication,
        ScriptTaskScope scope, uint main, int workers, LoadingMode loading, int fault, Order? order = null)
    {
        long start = Stopwatch.GetTimestamp();
        int branches = fixture.Branches;
        bool switched = loading != LoadingMode.Serial;
        bool packed = loading == LoadingMode.Packed && order == null;
        int expectedJobs = packed ? Math.Max(1, Math.Min(workers, 4 - fixture.IdleParts)) : switched ? branches : 0;
        int jobs = 0;
        var parts = new Part[branches];
        Bundle? next = null;
        Bundle? replaced = null;
        try
        {
            if (packed)
            {
                const uint allBranches = 63;
                var masks = new uint[6];
                int count = fixture.Plan(workers, masks);
                Check(count == expectedJobs && count > 0 && count <= masks.Length, "Unexpected packed resource job count.");
                uint seen = 0;
                for (int i = 0; i < count; ++i)
                {
                    uint mask = masks[i];
                    Check(mask != 0 && (mask & ~allBranches) == 0 && (mask & seen) == 0,
                        "Packed resource jobs must be nonempty, in bounds and disjoint.");
                    seen |= mask;
                }
                Check(seen == allBranches, "Packed resource jobs did not cover all six branches.");
                var tasks = new Task[count];
                for (int i = 0; i < tasks.Length; ++i) tasks[i] = OnWorkerGroup(masks[i]);
                await Task.WhenAll(tasks).ConfigureAwait(false);
            }
            else if (switched)
            {
                var tasks = new Task[branches];
                Task? predecessor = null;
                for (int i = 0; i < branches; ++i)
                {
                    int branch = order?.Requested[i] ?? i;
                    tasks[branch] = OnWorker(branch, predecessor);
                    if (order != null) predecessor = tasks[branch];
                }
                await Task.WhenAll(tasks).ConfigureAwait(false);
            }
            else
            {
                for (int i = 0; i < branches; ++i) Read(order?.Requested[i] ?? i);
            }
            long joined = Stopwatch.GetTimestamp();
            Check(jobs == expectedJobs, "A resource batch executed an unexpected number of scheduled jobs.");
            long last = 0;
            ulong readNs = 0, decodeNs = 0;
            int exited = 0;
            foreach (Part part in parts)
            {
                if (part.End != 0) ++exited;
                last = Math.Max(last, part.End);
                readNs += part.Read;
                decodeNs += part.Decode;
            }
            for (int branch = 0; branch < branches; ++branch)
            {
                var part = parts[branch];
                if (part.Error != 0 || part.Handle == 0)
                    throw new LoadFailure(part.Error, branch, part.Error switch { 1 => "read", 2 => "decode", _ => "load" }, exited);
            }

            if (switched) await scope.SwitchToMainThread();
            Check(GetCurrentThreadId() == main && !host.IsCurrentWorker, "A resource bundle reached delivery off the main owner.");
            long resolveStart = Stopwatch.GetTimestamp();
            int error;
            next = branches == 3
                ? fixture.Join(parts[0].Handle, parts[1].Handle, parts[2].Handle, out error)
                : fixture.JoinMany(parts, out error);
            long resolved = Stopwatch.GetTimestamp();
            if (next == null || error != 0) throw new LoadFailure(error, 2, "resolve", exited);

            long publishStart = Stopwatch.GetTimestamp();
            bool published = false;
            scope.TryCommit(() =>
            {
                if (!ReferenceEquals(SceneRuntime.Active?.Activation, scope)) return;
                replaced = publication.Current;
                publication.Current = next;
                next = null;
                ++publication.Deliveries;
                published = true;
            });
            long delivered = Stopwatch.GetTimestamp();
            if (!published) scope.Token.ThrowIfCancellationRequested();
            Check(published, "A valid resource bundle could not be delivered to the active scene.");
            return new Series(Ns(start, delivered), readNs, decodeNs, Ns(last, joined), Ns(resolveStart, resolved),
                Ns(publishStart, delivered), parts.Select(static part => part.Thread).ToArray(), jobs);
        }
        finally
        {
            next?.Dispose();
            replaced?.Dispose();
            foreach (Part part in parts) fixture.Release(part.Handle);
        }

        async Task OnWorker(int branch, Task? predecessor)
        {
            if (predecessor != null) await predecessor.ConfigureAwait(false);
            await scope.SwitchToWorker();
            Interlocked.Increment(ref jobs);
            Read(branch);
        }

        async Task OnWorkerGroup(uint mask)
        {
            await scope.SwitchToWorker();
            Interlocked.Increment(ref jobs);
            // Native load failures are recorded per part. Continue the rest of the job before joining.
            for (; mask != 0; mask &= mask - 1) Read(BitOperations.TrailingZeroCount(mask));
        }

        void Read(int branch)
        {
            uint current = GetCurrentThreadId();
            Check(switched ? current != main && host.IsCurrentWorker : current == main && !host.IsCurrentWorker,
                "A resource branch ran on an ineligible thread.");
            parts[branch] = fixture.Load(branch, fault, current);
            order?.Record(branch);
        }
    }

    private static (int Count, int Canceled, int SurvivorReads, int StaleWrites) VerifyConsumers(WorkerHost host,
        Fixture fixture, Publication publication, ScriptTaskScope oldScope, uint main, uint expectedDigest)
    {
        using var canceled = new CancellationTokenSource();
        using var entered = new ManualResetEventSlim();
        using var release = new ManualResetEventSlim();
        var survivorScope = new ScriptTaskScope(new object());
        using var oldLease = new Lease(publication.Current!);
        using var survivorLease = new Lease(publication.Current!);
        int oldReads = 0, survivorReads = 0, staleWrites = 0, canceledConsumers = 0;
        var survivor = ReadOnWorker();
        try
        {
            Check(entered.Wait(Limit), "The independent resource consumer did not enter.");
            var old = ReadOnMain();
            Check(oldReads == 1 && survivorReads == 1 && !old.IsCompleted, "Both consumers did not hold the bundle before cancellation.");
            canceled.Cancel();
            SceneRuntime.Register(SceneModel.Create("replacement resource consumer"));
            publication.Dispose();
            try
            {
                AwaitWithPump(host, old);
                throw new InvalidOperationException("The canceled consumer became eligible to write.");
            }
            catch (OperationCanceledException) when (old.IsCanceled) { ++canceledConsumers; }
            Check(oldScope.Token.IsCancellationRequested && !oldScope.TryCommit(() => ++staleWrites) && staleWrites == 0,
                "The replaced scene admitted a stale resource write.");
            Check(!survivor.IsCompleted && fixture.Live == 1 && fixture.Parts == fixture.Branches,
                "Canceling one consumer freed the resources still owned by another.");
        }
        finally
        {
            release.Set();
            survivor.WaitAsync(Limit).GetAwaiter().GetResult();
            survivorScope.Close();
        }
        Check(survivorReads == 2 && fixture.Live == 0 && fixture.Parts == fixture.IdleParts,
            "The last resource lease did not settle and release exactly once.");
        return (oldReads + (survivorReads > 0 ? 1 : 0), canceledConsumers, survivorReads, staleWrites);

        async Task<int> ReadOnMain()
        {
            using (oldLease)
            {
                Check(GetCurrentThreadId() == main && oldLease.Digest() == expectedDigest,
                    "The original consumer could not read its bundle on main.");
                ++oldReads;
                await oldScope.SwitchToMainThread(canceled.Token);
                if (oldScope.TryCommit(() => ++staleWrites)) return staleWrites;
                return 0;
            }
        }

        async Task ReadOnWorker()
        {
            using (survivorLease)
            {
                await survivorScope.SwitchToWorker();
                Check(GetCurrentThreadId() != main && host.IsCurrentWorker && survivorLease.Digest() == expectedDigest,
                    "The independent consumer did not read the shared bundle from a worker.");
                Interlocked.Increment(ref survivorReads);
                entered.Set();
                Check(release.Wait(Limit), "The independent resource consumer was not released.");
                Check(!survivorScope.Token.IsCancellationRequested && host.IsCurrentWorker && survivorLease.Digest() == expectedDigest,
                    "The remaining worker consumer lost its resource after cancellation and scene replacement.");
                Interlocked.Increment(ref survivorReads);
            }
        }
    }

    private sealed class Publication : IDisposable
    {
        internal Bundle? Current;
        internal int Deliveries;

        public void Dispose()
        {
            var old = Current;
            Current = null;
            old?.Dispose();
        }
    }

    private sealed class Order(int[] requested)
    {
        private int count;
        internal readonly int[] Requested = requested;
        internal readonly int[] Actual = new int[requested.Length];
        internal void Record(int branch) => Actual[Interlocked.Increment(ref count) - 1] = branch;
    }

    private sealed class LoadFailure(int code, int branch, string stage, int exited)
        : Exception($"Resource {branch} failed at {stage} with error {code}.")
    {
        internal int Code => code;
        internal int Branch => branch;
        internal string Stage => stage;
        internal int Exited => exited;
    }

    private sealed class Bundle : SafeHandle
    {
        private readonly Fixture fixture;

        internal Bundle(Fixture fixture, nint handle) : base(IntPtr.Zero, ownsHandle: true)
        {
            this.fixture = fixture;
            SetHandle(handle);
        }

        public override bool IsInvalid => handle == 0;
        internal uint Digest() => fixture.Digest(DangerousGetHandle());
        protected override bool ReleaseHandle() { fixture.Release(handle); return true; }
    }

    private sealed class Lease : IDisposable
    {
        private Bundle? bundle;

        internal Lease(Bundle bundle)
        {
            bool acquired = false;
            bundle.DangerousAddRef(ref acquired);
            if (acquired) this.bundle = bundle;
        }

        internal uint Digest() => (bundle ?? throw new ObjectDisposedException(nameof(Lease))).Digest();
        public void Dispose() => Interlocked.Exchange(ref bundle, null)?.DangerousRelease();
    }

    private sealed unsafe class Fixture : IDisposable
    {
        private readonly nint library;
        private readonly delegate* unmanaged[Cdecl]<int, int, ulong*, ulong*, int*, nint> load;
        private readonly delegate* unmanaged[Cdecl]<nint, nint, nint, int*, nint> join;
        private readonly delegate* unmanaged[Cdecl]<nint*, int, int*, nint> joinMany;
        private readonly delegate* unmanaged[Cdecl]<int, uint*, int, int> plan;
        private readonly delegate* unmanaged[Cdecl]<int, int> configureTextures;
        private readonly delegate* unmanaged[Cdecl]<int> cacheHits;
        private readonly delegate* unmanaged[Cdecl]<nint, uint> digest;
        private readonly delegate* unmanaged[Cdecl]<nint, void> release;
        private readonly delegate* unmanaged[Cdecl]<int> live;
        private readonly delegate* unmanaged[Cdecl]<int> parts;
        private bool textureCacheActive;

        internal Fixture(string path, int resident, bool packed)
        {
            Branches = resident < 0 ? 3 : 6;
            IdleParts = Math.Max(0, resident);
            library = NativeLibrary.Load(Path.GetFullPath(path));
            try
            {
                load = (delegate* unmanaged[Cdecl]<int, int, ulong*, ulong*, int*, nint>)Export("ResourceLoad");
                join = (delegate* unmanaged[Cdecl]<nint, nint, nint, int*, nint>)Export("ResourceJoin");
                digest = (delegate* unmanaged[Cdecl]<nint, uint>)Export("ResourceDigest");
                release = (delegate* unmanaged[Cdecl]<nint, void>)Export("ResourceRelease");
                live = (delegate* unmanaged[Cdecl]<int>)Export("ResourceLive");
                parts = (delegate* unmanaged[Cdecl]<int>)Export("ResourceParts");
                if (resident >= 0)
                {
                    joinMany = (delegate* unmanaged[Cdecl]<nint*, int, int*, nint>)Export("ResourceJoinMany");
                    configureTextures = (delegate* unmanaged[Cdecl]<int, int>)Export("ResourceConfigureTextures");
                    cacheHits = (delegate* unmanaged[Cdecl]<int>)Export("ResourceCacheHits");
                    if (packed)
                        plan = (delegate* unmanaged[Cdecl]<int, uint*, int, int>)Export("ResourcePlan");
                    Check(configureTextures(resident) == 1, "Could not configure the test texture cache.");
                    textureCacheActive = true;
                }
            }
            catch
            {
                NativeLibrary.Free(library);
                throw;
            }
        }

        internal int Branches { get; }
        internal int IdleParts { get; }
        internal int Live => live();
        internal int Parts => parts();
        internal int CacheHits => cacheHits();
        private nint Export(string name) => NativeLibrary.GetExport(library, name);

        internal int Plan(int workers, uint[] masks)
        {
            fixed (uint* output = masks) return plan(workers, output, masks.Length);
        }

        internal Part Load(int branch, int fault, uint thread)
        {
            ulong read = 0, decode = 0;
            int error = 0;
            nint handle = load(branch, fault, &read, &decode, &error);
            return new Part(handle, error, read, decode, Stopwatch.GetTimestamp(), thread);
        }

        internal Bundle? Join(nint mesh, nint texture, nint material, out int error)
        {
            int result = 0;
            nint handle = join(mesh, texture, material, &result);
            error = result;
            return handle == 0 ? null : new Bundle(this, handle);
        }

        internal Bundle? JoinMany(Part[] input, out int error)
        {
            nint* handles = stackalloc nint[input.Length];
            for (int i = 0; i < input.Length; ++i) handles[i] = input[i].Handle;
            int result = 0;
            nint handle = joinMany(handles, input.Length, &result);
            error = result;
            return handle == 0 ? null : new Bundle(this, handle);
        }

        internal void DisableTextureCache()
        {
            if (!textureCacheActive) return;
            Check(configureTextures(-1) == 1, "Could not disable the texture cache after releasing the last consumer.");
            textureCacheActive = false;
        }

        internal uint Digest(nint bundle) => digest(bundle);
        internal void Release(nint handle) { if (handle != 0) release(handle); }

        // A failed test with outstanding handles must leave their native finalizer code loaded until process exit.
        public void Dispose()
        {
            if (textureCacheActive && Live == 0 && Parts == IdleParts && configureTextures(-1) == 1)
                textureCacheActive = false;
            if (Live == 0 && Parts == 0) NativeLibrary.Free(library);
        }
    }

    private static T AwaitWithPump<T>(WorkerHost host, Task<T> task)
    {
        long deadline = Stopwatch.GetTimestamp() + 5 * Stopwatch.Frequency;
        int polls = 0;
        while (!task.IsCompleted)
        {
            if (host.PumpMain(1) == 0) Thread.Yield();
            if ((++polls & 63) == 0) Check(Stopwatch.GetTimestamp() < deadline, "The resource workload did not settle.");
        }
        return task.GetAwaiter().GetResult();
    }

    private static void WaitDrained(WorkerHost host) => Check(SpinWait.SpinUntil(() =>
    {
        host.PumpMain(4);
        return WorkerHost.Pending() == (0, 0, 0) && WorkerHost.Publishing == 0;
    }, Limit), "The resource workload retained a managed callback or publication.");

    private static long Ns(long start, long end) => (long)((end - start) * (1_000_000_000d / Stopwatch.Frequency));
}
