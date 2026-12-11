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
        private static readonly Dictionary<ulong, Action> Entries = new();
        private static delegate* unmanaged<IntPtr, ulong, ulong, delegate* unmanaged<ulong, void>, int> post;
        private static IntPtr context;
        private static ulong sequence;
        private static int managedOperations;
        private static int running;
        private static bool accepting;

        internal static int Install(IntPtr instance, IntPtr entry)
        {
            lock (Gate)
            {
                if (accepting || instance == IntPtr.Zero || entry == IntPtr.Zero) return -1;
                context = instance;
                post = (delegate* unmanaged<IntPtr, ulong, ulong, delegate* unmanaged<ulong, void>, int>)entry;
                accepting = true;
                return 0;
            }
        }

        internal static int Capacity
        {
            get { lock (Gate) return accepting ? post(context, 0, 0, null) : 0; }
        }

        internal static void Post(ulong lane, Action run, ScriptWorkGroup owner)
        {
            lock (Gate)
            {
                if (!accepting) throw new ObjectDisposedException("Script task host");
                ulong id = checked(++sequence);
                owner?.Enter();
                Entries.Add(id, () =>
                {
                    try { run(); }
                    finally { owner?.Leave(); }
                });
                if (post(context, lane, id, &Dispatch) == 1) return;
                Entries.Remove(id);
                owner?.Leave();
                throw new InvalidOperationException("Engine worker queue rejected the script task");
            }
        }

        [UnmanagedCallersOnly]
        private static void Dispatch(ulong id)
        {
            Action run;
            lock (Gate)
            {
                run = Entries[id];
                ++running;
            }
            try { run(); } // The operation records script exceptions in its Task.
            finally
            {
                lock (Gate)
                {
                    Entries.Remove(id);
                    --running;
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
            lock (Gate) return $"queued={Entries.Count - running} running={running} retained={Entries.Count} groups={managedOperations}";
        }


        internal static void Drain()
        {
            lock (Gate)
            {
                while (Entries.Count != 0 || managedOperations != 0) Monitor.Wait(Gate);
                post = null;
                context = IntPtr.Zero;
            }
        }
    }
}
