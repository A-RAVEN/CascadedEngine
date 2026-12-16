using System;
using System.Collections.Concurrent;
using System.Linq;
using System.Runtime.InteropServices;
using System.Threading;
using System.Threading.Tasks;
using Scripting.Managed;
using Scripting.Managed.Scene;

namespace CascadedGame
{
    // Opt-in integration scene compiled into GameScripts.dll. Uses only public engine APIs.
    internal static class ScopedTaskAcceptance
    {
        private static Scene scene;
        private static Task<Draw[]> pending;
        private static bool initialized;
        private static readonly TimeSpan Limit = TimeSpan.FromSeconds(8);
        private sealed record Input(string Id, int X, bool Visible);
        private sealed record Draw(string Id, int X, bool Visible, bool Green);

        [DllImport("kernel32")] private static extern IntPtr GetCurrentThread();
        [DllImport("kernel32")] private static extern int GetThreadDescription(IntPtr thread, out IntPtr description);
        [DllImport("kernel32")] private static extern IntPtr LocalFree(IntPtr memory);

        private static string Worker()
        {
            Check(GetThreadDescription(GetCurrentThread(), out var ptr) >= 0 && ptr != IntPtr.Zero, "worker description");
            try
            {
                string name = Marshal.PtrToStringUni(ptr);
                Check(name.StartsWith("General Thread ", StringComparison.Ordinal), "unexpected executor " + name);
                return name;
            }
            finally { LocalFree(ptr); }
        }

        private static void Check(bool ok, string why)
        {
            if (!ok) throw new InvalidOperationException("Script task acceptance: " + why);
        }

        private static T Wait<T>(Task<T> t) => t.WaitAsync(Limit).GetAwaiter().GetResult();
        private static void Canceled(Task t)
        {
            try { t.WaitAsync(Limit).GetAwaiter().GetResult(); }
            catch (OperationCanceledException) when (t.IsCanceled) { return; }
            throw new InvalidOperationException("expected canceled task");
        }

        private static void CheckScopes()
        {
            var original = Scene.Create("task generations");
            SceneRuntime.Register(original);
            var scope = original.Tasks;
            SceneRuntime.Register(original);
            Check(scope == original.Tasks, "duplicate registration");
            var serial = scope.CreateSerialExecutor();
            using var busy = new ManualResetEventSlim();
            using var release = new ManualResetEventSlim();
            int entered = 0;
            var first = scope.RunAsync(ct =>
            {
                Worker();
                busy.Set();
                Check(release.Wait(Limit), "serial gate");
                return 1;
            }, serial);
            WaitHandle.WaitAny(new[] { busy.WaitHandle, ((IAsyncResult)first).AsyncWaitHandle }, Limit);
            if (first.IsCompleted) Wait(first);
            Check(busy.IsSet, "serial entry");
            var second = scope.RunAsync(ct => Interlocked.Increment(ref entered), serial);
            Check(Wait(scope.RunAsync(ct => { Worker(); return 7; })) == 7 &&
                !second.IsCompleted && entered == 0, "independent work and serial exclusion");
            release.Set();
            Check(Wait(first) + Wait(second) == 2, "serial completion");

            using var stopEntered = new ManualResetEventSlim();
            using var allowReturn = new ManualResetEventSlim();
            var held = scope.RunAsync(ct =>
            {
                stopEntered.Set();
                Check(allowReturn.Wait(Limit), "canceled callback lifetime");
                ct.ThrowIfCancellationRequested();
                return 1;
            }, serial);
            Check(stopEntered.Wait(Limit), "close gate");
            var skipped = scope.RunAsync(ct => Interlocked.Increment(ref entered), serial);
            var independent = Scene.Create("replacement");
            SceneRuntime.Register(independent);
            SceneRuntime.Register(original);
            GC.Collect();
            GC.WaitForPendingFinalizers();
            Check(!held.IsCompleted && scope != original.Tasks, "generation and held delegate");
            Check(!scope.TryCommit(() => ++entered), "old generation wrote");
            Canceled(scope.RunAsync(ct => ++entered));
            allowReturn.Set();
            Canceled(held);
            Canceled(skipped);
            var active = original.Tasks;
            Check(entered == 1 && active.TryCommit(() => ++entered) && entered == 2, "live commit");
            Canceled(active.RunAsync(ct => { SceneRuntime.Unregister(); return 1; }));
            SceneRuntime.Unregister();
        }

        private static void CheckMap(ScriptTaskScope scope)
        {
            var items = Enumerable.Range(0, 17).ToArray();
            var calls = new int[items.Length];
            var workers = new ConcurrentDictionary<string, byte>();
            int arrivals = 0;
            using var overlap = new CountdownEvent(2);
            var values = Wait(scope.ParallelMapAsync(items, (i, ct) =>
            {
                if (workers.TryAdd(Worker(), 0) && Interlocked.Increment(ref arrivals) <= 2)
                    overlap.Signal();
                Check(overlap.Wait(Limit), "blocks failed to overlap");
                Interlocked.Increment(ref calls[i]);
                return i * i;
            }));
            Check(values.SequenceEqual(items.Select(i => i * i)) && calls.All(n => n == 1), "ordered map");
            Check(Wait(scope.ParallelMapAsync(Array.Empty<int>(), (i, ct) => ++calls[0])).Length == 0 &&
                  calls[0] == 1, "empty map");
            using var canceled = new CancellationTokenSource();
            canceled.Cancel();
            Canceled(scope.RunAsync(ct => ++calls[0], token: canceled.Token));
            var single = scope.RunAsync<int>(ct => throw new FormatException("single failure"));
            ExpectFault(single, "single failure");
            using var held = new ManualResetEventSlim();
            using var failing = new ManualResetEventSlim();
            using var release = new ManualResetEventSlim();
            using var racingCancel = new CancellationTokenSource();
            var map = scope.ParallelMapAsync(items, (i, ct) =>
            {
                if (i == 0)
                {
                    Check(held.Wait(Limit), "sibling never entered");
                    racingCancel.Cancel();
                    failing.Set();
                    throw new FormatException("block failure");
                }
                held.Set();
                Check(release.Wait(Limit), "failure gate");
                return i;
            }, racingCancel.Token);
            Check(failing.Wait(Limit) && !map.IsCompleted, "parent settled before sibling");
            release.Set();
            ExpectFault(map, "block failure");
            var unrelated = scope.ParallelMapAsync<int,int>(items, (i, ct) =>
                throw new OperationCanceledException("unrelated token"));
            try { Wait(unrelated); }
            catch (OperationCanceledException) when (unrelated.IsFaulted) {}
            Check(unrelated.IsFaulted, "unrelated cancellation was classified as canceled");
            EngineLog.Write("ScopedTasks workers=" + string.Join(",", workers.Keys) +
                " map=17 ordered faults=single,block lifecycle=passed");
        }
        private static void ExpectFault(Task task, string message)
        {
            try { task.WaitAsync(Limit).GetAwaiter().GetResult(); }
            catch (FormatException ex) when (ex.Message == message && task.IsFaulted) { return; }
            throw new InvalidOperationException("expected " + message);
        }

        private static async Task<Draw[]> Prepare(ScriptTaskScope scope, Input[] snapshot, bool green)
        {
            int owner = Environment.CurrentManagedThreadId;
            await scope.SwitchToWorker();
            Worker();
            var positions = scope.ParallelMapAsync(snapshot, (v, ct) => v.X + 1);
            var visible = scope.ParallelMapAsync(snapshot, (v, ct) => green ? !v.Visible : v.Visible);
            await Task.WhenAll(positions, visible).ConfigureAwait(false);
            await scope.SwitchTo(scope.CreateSerialExecutor());
            Worker();
            var draws = snapshot.Select((v, i) => new Draw(v.Id, positions.Result[i], visible.Result[i], green)).ToArray();
            using (var ready = Event("Ready")) ready.Set();
            await scope.SwitchToMainThread();
            Check(Environment.CurrentManagedThreadId == owner, "scene continuation resumed off the host thread");
            Check(scope.TryCommit(() =>
            {
                for (int i = 0; i < draws.Length; ++i)
                {
                    var entity = scene.Entities[i];
                    var draw = draws[i];
                    Check(entity.Id == draw.Id && draw.X == (int)entity.Transform.Rotation.z + 1,
                          "serial gameplay oracle");
                    entity.Transform.Rotation.z = draw.X;
                    entity.MeshRenderer = draw.Visible ? Cascaded.Samples.Mesh3D.MeshPrimitives.Triangle("Shaders/Test/TestSimpleTriangle",
                        SceneValues.Vec(draw.Green ? 0 : 1, draw.Green ? 1 : 0, 0)) : null;
                }
            }), "apply to live scene");
            return draws;
        }

        private static EventWaitHandle Event(string suffix) => EventWaitHandle.OpenExisting(
            "CascadedScriptTask" + Environment.ProcessId + suffix);

        internal static void Tick()
        {
            string phase = Environment.GetEnvironmentVariable("CASCADED_TASK_PHASE");
            if (!initialized)
            {
                CheckScopes();
                scene = Scene.Create("script task render");
                SceneRuntime.Register(scene);
                CheckMap(scene.Tasks);
                scene.AddEntity("red").Transform.Rotation.z = 11;
                scene.AddEntity("green").Transform.Rotation.z = 29;
                initialized = true;
            }
            if (phase == "prepare-red" || phase == "prepare-green")
            {
                var input = scene.Entities.Select((e, i) => new Input(e.Id, (int)e.Transform.Rotation.z, i == 0)).ToArray();
                pending = Prepare(scene.Tasks, input, phase == "prepare-green");
                pending.ContinueWith(result =>
                {
                    if (!result.IsCompletedSuccessfully) { using var ready = Event("Ready"); ready.Set(); }
                    using var applied = Event("Applied");
                    applied.Set();
                }, TaskScheduler.Default);
            }
            else if (phase == "apply-red" || phase == "apply-green")
            {
                Check(pending.IsCompleted, "frame consumed unfinished data");
                Draw[] draws = pending.GetAwaiter().GetResult();
                string visible = draws.Single(d => d.Visible).Id;
                Check(visible == scene.Entities[phase == "apply-red" ? 0 : 1].Id, "visibility oracle");
                EngineLog.Write("ScopedTasks " + phase + " visible=" + visible);
            }
            else if (phase == "stale" || phase == "fault")
            {
                var captured = scene.Tasks;
                int commits = 0;
                async Task<bool> Apply(Task<Draw[]> prepared)
                {
                    var batch = await prepared.ConfigureAwait(false);
                    return captured.TryCommit(() =>
                    {
                        ++commits;
                        scene.Entities.Clear();
                    });
                }
                if (phase == "stale")
                {
                    Canceled(captured.RunAsync(ct =>
                    {
                        Worker();
                        SceneRuntime.Unregister();
                        SceneRuntime.Register(scene);
                        return true;
                    }));
                    Check(!Wait(Apply(pending)), "stale render batch");
                }
                else
                    ExpectFault(Apply(captured.RunAsync<Draw[]>(ct => throw new FormatException("draw failure"))),
                                "draw failure");
                Check(commits == 0, "failed or stale batch committed");
            }
            else if (phase == "shutdown")
            {
                var scope = scene.Tasks;
                using var entered = new ManualResetEventSlim();
                scope.RunAsync(ct =>
                {
                    using var stopped = Event("Stopped");
                    using var release = Event("Release");
                    entered.Set();
                    Check(ct.WaitHandle.WaitOne(Limit), "shutdown did not cancel");
                    stopped.Set();
                    Check(release.WaitOne(Limit), "shutdown released callback early");
                    GC.Collect();
                    return 1;
                });
                Check(entered.Wait(Limit), "shutdown work not running");
            }
        }
    }
}
