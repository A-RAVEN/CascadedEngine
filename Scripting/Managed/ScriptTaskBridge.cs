using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Threading;
using System.Threading.Tasks;

namespace Scripting.Managed
{
    internal sealed class ScriptWorkGroup
    {
        private int count;
        internal bool Idle => Volatile.Read(ref count) == 0;
        internal void Enter() => Interlocked.Increment(ref count);
        internal void Leave() => Interlocked.Decrement(ref count);
    }

    internal static unsafe class ScriptTaskBridge
    {
        private static readonly object Gate = new();
        private static readonly Dictionary<ulong, Submission> Entries = new();
        private static delegate* unmanaged<IntPtr, ulong, ulong, delegate* unmanaged<ulong, void>, int> post;
        private static delegate* unmanaged<IntPtr, ulong, delegate* unmanaged<ulong, void>, int> postMain;
        private static int mainThread;
        private static int publishing;
        private static int queuedMain;
        private static IntPtr context;
        private static ulong sequence;
        private static int managedOperations;
        private static int running;
        private static bool accepting;

        internal static int Install(IntPtr instance, IntPtr entry, nint main = default)
        {
            lock (Gate)
            {
                if (context != 0 || instance == IntPtr.Zero || entry == IntPtr.Zero) return -1;
                context = instance;
                post = (delegate* unmanaged<IntPtr, ulong, ulong, delegate* unmanaged<ulong, void>, int>)entry;
                postMain = (delegate* unmanaged<IntPtr, ulong, delegate* unmanaged<ulong, void>, int>)main;
                mainThread = Environment.CurrentManagedThreadId;
                accepting = true;
                return 0;
            }
        }

        internal static int Capacity
        {
            get { lock (Gate) return accepting ? post(context, 0, 0, null) : 0; }
        }

        internal sealed class Submission
        {
            internal readonly bool Main;
            internal readonly ScriptWorkGroup Owner;
            internal Action Callback;
            private readonly ulong lane;
            private readonly ulong id;

            internal Submission(ulong id, bool main, ulong lane, Action callback, ScriptWorkGroup owner)
            {
                this.id = id;
                Main = main;
                this.lane = lane;
                Callback = callback;
                Owner = owner;
            }

            internal void Publish()
            {
                // Registration pins the bridge until both the call and the
                // callback have returned. Either one can finish first.
                bool accepted = false;
                try
                {
                    accepted = (Main ? postMain(context, id, &Dispatch) : post(context, lane, id, &Dispatch)) == 1;
                    if (!accepted) throw new InvalidOperationException("Engine queue rejected the script task");
                }
                finally
                {
                    lock (Gate)
                    {
                        --publishing;
                        Owner?.Leave();
                        if (!accepted)
                        {
                            Entries.Remove(id);
                            if (Main) --queuedMain;
                            Owner?.Leave();
                        }
                        Monitor.PulseAll(Gate);
                    }
                }
            }
        }

        internal static Submission Register(bool main, ulong lane, Action run, ScriptWorkGroup owner)
        {
            lock (Gate)
            {
                if (!accepting) throw new ObjectDisposedException("Script task host");
                if (main && postMain == null) throw new NotSupportedException("The host has no main-thread dispatcher.");
                ulong id = checked(++sequence);
                var item = new Submission(id, main, lane, run, owner);
                Entries.Add(id, item);
                ++publishing;
                if (main) ++queuedMain;
                owner?.Enter();
                owner?.Enter();
                return item;
            }
        }

        internal static void Post(ulong lane, Action run, ScriptWorkGroup owner)
            => Register(false, lane, run, owner).Publish();

        [UnmanagedCallersOnly]
        private static void Dispatch(ulong id)
        {
            Submission item;
            Action run;
            lock (Gate)
            {
                if (!Entries.TryGetValue(id, out item) || item.Callback == null) return;
                run = item.Callback;
                item.Callback = null;
                if (item.Main) --queuedMain;
                ++running;
            }
            try { run(); }
            catch (Exception ex)
            {
                // Tasks capture user errors themselves. Never unwind through a native callback.
                try { Console.Error.WriteLine($"Script callback {id} failed: {ex}"); } catch { }
            }
            finally
            {
                lock (Gate)
                {
                    Entries.Remove(id);
                    --running;
                    item.Owner?.Leave();
                    Monitor.PulseAll(Gate);
                }
            }
        }

        internal static void Track(Task operation, ScriptWorkGroup owner)
        {
            if (operation.IsCompleted) return;
            owner?.Enter();
            lock (Gate) ++managedOperations;
            operation.ContinueWith(_ =>
            {
                lock (Gate)
                {
                    --managedOperations;
                    owner?.Leave();
                    Monitor.PulseAll(Gate);
                }
            }, CancellationToken.None, TaskContinuationOptions.ExecuteSynchronously, TaskScheduler.Default);
        }

        internal static void StopAdmission()
        {
            lock (Gate) accepting = false;
        }

        internal static string Counts()
        {
            lock (Gate) return $"queued={Entries.Count - running} running={running} retained={Entries.Count} groups={managedOperations} publishing={publishing}";
        }


        internal static void Drain()
        {
            for (;;)
            {
                lock (Gate)
                {
                    if (Entries.Count == 0 && managedOperations == 0 && publishing == 0)
                    {
                        post = null;
                        postMain = null;
                        context = IntPtr.Zero;
                        mainThread = 0;
                        return;
                    }
                    if (queuedMain == 0 || Environment.CurrentManagedThreadId != mainThread)
                    {
                        Monitor.Wait(Gate);
                        continue;
                    }
                }
                // Tick may have stopped. Pump only from the owner and outside
                // Gate so resumed state machines can post and run finally blocks.
                int count = postMain(context, 64, null);
                if (count < 0) throw new InvalidOperationException("Unable to advance script main-thread work.");
                if (count == 0) Thread.Yield(); // Registration can precede native publication.
            }
        }
    }
}
