using System;
using System.Diagnostics;
using System.IO;
using System.Runtime.CompilerServices;
using System.Text.Json;
using System.Threading;

namespace Scripting.Managed
{
    internal static class ManagedProfilerProbe
    {
        internal static readonly bool Enabled = Environment.GetEnvironmentVariable("CASCADED_MANAGED_PROFILE_TEST") == "1";
        internal static bool StopRequested => Environment.GetEnvironmentVariable("CASCADED_MANAGED_PROFILE_STOP") == "1";

        private const int Iterations = 1024;
        private const int CrossingsPerOperation = 2; // Generated call and its LastErrorCode check.
        private static int s_started;
        private static byte[] s_allocatingControl;

        private readonly record struct Measurement(long ElapsedNs, long AllocatedBytes, long Calls,
                                                   long Registrations, ulong Checksum);

        internal static void Run()
        {
            if (!Enabled || Volatile.Read(ref s_started) != 0 || Interlocked.Exchange(ref s_started, 1) != 0)
                return;

            string mode = Environment.GetEnvironmentVariable("CASCADED_PROFILER") switch
            {
                null or "" => "off",
                "Record" => "record",
                "Tracy" => "tracy",
                var other => throw new InvalidOperationException("Unexpected managed profiler test backend: " + other),
            };
            bool active = Profiler.Enabled;
            Require(active == (mode != "off"), "Unexpected initial profiler state");

            // Warm up the sampler, interop stub and clock without touching the measured marker.
            var warmup = new ProfilerMarker("Managed.Warmup");
            _ = Measure(64);
            _ = Measure(64, warmup);

            var marker = new ProfilerMarker("Managed.Hot");
            Measurement baseline = Measure(Iterations);
            Measurement first = Measure(1, marker);
            Measurement hot = Measure(Iterations, marker);
            Measurement allocatingControl = Measure(Iterations, allocate: true);
            Volatile.Write(ref s_allocatingControl, null);

            long callsPerIteration = active ? 3 * CrossingsPerOperation : 0;
            Require(baseline.AllocatedBytes == 0 && baseline.Calls == 0 && baseline.Registrations == 0,
                    "Baseline performed interop or allocated");
            Require(first.Calls == callsPerIteration + (active ? CrossingsPerOperation : 0)
                    && first.Registrations == (active ? 1 : 0) && first.Checksum == Work(0),
                    "First marker registration and sampling did not match the expected crossings");
            Require(hot.AllocatedBytes == 0 && hot.Registrations == 0 && hot.Calls == callsPerIteration * Iterations
                    && hot.Checksum == baseline.Checksum, "Warm marker path did not match the baseline or allocated");
            Require(allocatingControl.AllocatedBytes >= 256 && allocatingControl.Checksum == baseline.Checksum
                    && allocatingControl.Calls == 0 && allocatingControl.Registrations == 0,
                    "Allocation control did not detect its deliberately allocated buffer");

            long scopeProbeCalls = CheckScopeDisposal(active);
            var asyncResult = CheckAsync(mode == "record");
            Profiler.Mark("Managed.Mark");
            Profiler.Counter("Managed.Value", 42);

            Report(new
            {
                kind = "benchmark", mode, active, iterations = Iterations, callsPerIteration,
                baseline, first, hot, allocatingControl, scopeProbeCalls, asyncResult,
            });
            ProfilerLifetimeProbe.Run();
        }

        private static Measurement Measure(int count, ProfilerMarker marker = null, bool allocate = false)
        {
            long calls = Profiler.Calls;
            long registrations = Profiler.Registrations;
            long allocated = GC.GetAllocatedBytesForCurrentThread();
            long start = Stopwatch.GetTimestamp();
            ulong checksum = marker == null ? RunBaseline(count) : RunInstrumented(marker, count);
            if (allocate) Volatile.Write(ref s_allocatingControl, new byte[256]);
            long ticks = Stopwatch.GetTimestamp() - start;
            allocated = GC.GetAllocatedBytesForCurrentThread() - allocated;
            return new Measurement((long)(ticks * (1_000_000_000.0 / Stopwatch.Frequency)), allocated,
                                   Profiler.Calls - calls, Profiler.Registrations - registrations, checksum);
        }

        [MethodImpl(MethodImplOptions.NoInlining)]
        private static uint Work(uint i)
        {
            uint value = i + 1729u;
            for (int round = 0; round < 8; ++round)
                value = unchecked((value ^ (value >> 16)) * 0x45d9f3bu);
            return value | 1u;
        }

        private static ulong RunBaseline(int count)
        {
            ulong checksum = 0;
            for (uint i = 0; i < count; ++i)
                checksum += Work(i);
            return checksum;
        }

        private static ulong RunInstrumented(ProfilerMarker marker, int count)
        {
            ulong checksum = 0;
            for (uint i = 0; i < count; ++i)
            {
                using var scope = marker.Auto();
                marker.Counter(i);
                checksum += Work(i);
            }
            return checksum;
        }

        private static long CheckScopeDisposal(bool active)
        {
            long calls = Profiler.Calls;
            var outer = Profiler.Scope("Managed.OrderOuter");
            try
            {
                var outerCopy = outer;
                var inner = Profiler.Scope("Managed.OrderInner");
                var innerCopy = inner;
                try { outerCopy.Dispose(); } // The inner scope is still on top of the stack.
                finally { inner.Dispose(); }
                using (Profiler.Scope("Managed.OrderGuard"))
                    innerCopy.Dispose(); // A duplicate token must leave the guard scope active.
            }
            finally { outer.Dispose(); }
            long afterDispose = Profiler.Calls;
            outer.Dispose();
            Require(Profiler.Calls == afterDispose, "Disposing the same scope value twice crossed into native code");
            long crossed = Profiler.Calls - calls;
            Require(crossed == (active ? 11 * CrossingsPerOperation : 0), "Unexpected scope disposal crossings");
            return crossed;
        }

        private static object CheckAsync(bool expectedSupport)
        {
            var marker = new ProfilerMarker("Managed.Async");
            long calls = Profiler.Calls;
            int beginThread = Environment.CurrentManagedThreadId;
            ulong token = marker.BeginAsync();
            int endThread = 0;
            bool ended = false, repeated = false;
            if (token != 0)
            {
                var worker = new Thread(() =>
                {
                    endThread = Environment.CurrentManagedThreadId;
                    ended = Profiler.EndAsync(token);
                    repeated = Profiler.EndAsync(token);
                });
                worker.Start();
                worker.Join();
                Require(ended && !repeated && beginThread != endThread, "Asynchronous activity was not ended once on another thread");
            }
            else
            {
                Require(!Profiler.EndAsync(0) && Profiler.Calls == calls, "Unsupported asynchronous activity crossed into native code");
            }
            bool supported = token != 0;
            long crossed = Profiler.Calls - calls;
            Require(supported == expectedSupport && crossed == (supported ? 4 * CrossingsPerOperation : 0),
                    "Asynchronous capability or crossing count did not match the selected backend");
            return new { supported, beginThread, endThread, ended, repeated, calls = crossed };
        }

        internal static void Require(bool condition, string message)
        {
            if (!condition) throw new InvalidOperationException("Managed profiler probe: " + message);
        }

        internal static void Report<T>(T record)
        {
            string path = Environment.GetEnvironmentVariable("CASCADED_MANAGED_PROFILE_REPORT");
            Require(!string.IsNullOrEmpty(path) && Path.IsPathFullyQualified(path), "Report requires an absolute path");
            var options = new JsonSerializerOptions { PropertyNamingPolicy = JsonNamingPolicy.CamelCase };
            File.AppendAllText(path, JsonSerializer.Serialize(record, options) + "\n");
        }
    }
}
