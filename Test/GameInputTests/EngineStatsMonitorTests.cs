using System;
using System.Diagnostics;
using System.Text.Json;
using Scripting.Managed;
using Scripting.Managed.Editor;
using Scripting.Managed.Scene;

internal static class EngineStatsMonitorTests
{
    [EntityScript("test.monitor.fast")]
    public sealed class FastSpinBehavior : EntityBehavior
    {
        public override void OnUpdate(GameUpdateContext update)
        {
            double x = 0;
            for (int i = 0; i < 50; ++i) x += Math.Sqrt(i + 1);
            if (x < 0) throw new InvalidOperationException();
        }
    }

    [EntityScript("test.monitor.slow")]
    public sealed class SlowSpinBehavior : EntityBehavior
    {
        public override void OnUpdate(GameUpdateContext update)
        {
            // Burn ~1.2 ms so attribution cleanly ranks SlowSpinBehavior above FastSpinBehavior.
            long target = Stopwatch.GetTimestamp() + (long)(Stopwatch.Frequency * 0.0012);
            while (Stopwatch.GetTimestamp() < target) { }
        }
    }

    private static void Check(bool cond, string msg)
    {
        if (!cond) throw new InvalidOperationException("EngineStatsMonitorTests FAIL: " + msg);
    }

    internal static void Run()
    {
        TestRingOverwriteAndSummary();
        TestFreezeAndStepBounds();
        TestRealBehaviorHostAttributionAndSelection();
        TestSteadyStateCpuOverhead();
        Console.WriteLine("[PASS] EngineStatsMonitorTests (ring, P95, freeze/step, EntityBehaviorHost attribution, <0.3ms CPU)");
    }

    private static void TestRingOverwriteAndSummary()
    {
        var mon = new EngineStatsMonitor();
        mon.Open();
        // Push 350 samples into a 300-capacity ring; samples 1..50 must be overwritten, 51..350 retained.
        for (int i = 1; i <= 350; ++i)
        {
            double ms = (i == 340) ? 42.5 : (10.0 + (i % 10));
            mon.RecordSample(
                (ulong)i, 0.2, 0.1, ms * 0.4, ms * 0.2, ms * 0.3, ms,
                "disabled", 0, 0, 0, 0, 0, 0, false, 0, false,
                5, 2, 1);
        }
        Check(mon.SampleCount == EngineStatsMonitor.RingCapacity, $"Expected 300 samples, got {mon.SampleCount}");
        Check(mon.GetSampleAt(0).FrameIndex == 51, $"Expected oldest frame=51, got {mon.GetSampleAt(0).FrameIndex}");
        Check(mon.GetSampleAt(299).FrameIndex == 350, $"Expected newest frame=350, got {mon.GetSampleAt(299).FrameIndex}");

        var sum = mon.ComputeSummary();
        Check(sum.SampleCount == 300, "Summary sample count mismatch");
        Check(Math.Abs(sum.MaxMs - 42.5) < 1e-6, $"Expected max=42.5, got {sum.MaxMs}");
        Check(sum.P95Ms >= 18.0 && sum.P95Ms <= 19.5, $"Unexpected P95={sum.P95Ms}");
        Check(sum.Fps > 30.0 && sum.Fps < 120.0, $"Unexpected FPS={sum.Fps}");
        mon.Shutdown();
    }

    private static void TestFreezeAndStepBounds()
    {
        var mon = new EngineStatsMonitor();
        mon.Open();
        for (int i = 0; i < 10; ++i)
        {
            mon.RecordSample((ulong)(i + 1), 0.1, 0.1, 4.0, 1.0, 3.0, 8.2 + i, "disabled",
                0, 0, 0, 0, 0, 0, false, 0, false, 1, 0, 0);
        }
        Check(!mon.IsPaused && mon.SelectedIndex == 9, "Default selection should follow latest frame");

        Check(mon.SelectFrame(3), "SelectFrame(3) should succeed");
        Check(mon.IsPaused && mon.SelectedIndex == 3, "SelectFrame should pause on index 3");

        // Recording while paused must not mutate the ring or overwrite frozen selection.
        mon.RecordSample(999, 0, 0, 0, 0, 0, 99.0, "disabled", 0, 0, 0, 0, 0, 0, false, 0, false, 0, 0, 0);
        Check(mon.SampleCount == 10 && mon.GetSelectedSample().FrameIndex == 4, "Paused monitor mutated ring");

        mon.StepSelected(-100);
        Check(mon.SelectedIndex == 0, "StepSelected lower clamp failed");
        mon.StepSelected(+100);
        Check(mon.SelectedIndex == 9, "StepSelected upper clamp failed");

        mon.Resume();
        Check(!mon.IsPaused && mon.SelectedIndex == 9, "Resume should unpause and track latest");
        mon.Shutdown();
    }

    private static void TestRealBehaviorHostAttributionAndSelection()
    {
        var reg = new EntityBehaviorRegistry();
        reg.Discover(typeof(EngineStatsMonitorTests).Assembly);
        reg.Seal();

        var scene = Scene.Create("MonitorTestScene");
        var eFast = scene.AddEntity("FastObj");
        using (var emptyDoc = JsonDocument.Parse("{}"))
        {
            eFast.SetRawScript("test.monitor.fast", new EntityScriptData("test.monitor.fast", true, emptyDoc.RootElement));
            var eSlow = scene.AddEntity("SlowObj");
            eSlow.SetRawScript("test.monitor.slow", new EntityScriptData("test.monitor.slow", true, emptyDoc.RootElement));

            var host = new EntityBehaviorHost(scene, () => reg);
            var mon = new EngineStatsMonitor();
            mon.Open(); // hooks EntityBehaviorHost.SetTimingSink

            var input = new GameInput(0, forwardControl: 1);
            host.StepFrame(input.BeginUpdate(0.016));

            mon.RecordSample(1, 0.1, 0.1, 2.0, 0.5, 1.0, 3.7, "ok",
                64ul * 1024 * 1024, 256ul * 1024 * 1024, 96ul * 1024 * 1024, 2048ul * 1024 * 1024,
                4ul * 1024 * 1024, 42, true, 2, false, 2, 0, 2);

            var s = mon.GetSelectedSample();
            Check(s != null && s.BehaviorCount == 2, $"Expected 2 behavior entries, got {s?.BehaviorCount}");
            Check(s.Behaviors[0].ScriptId == "test.monitor.slow" && s.Behaviors[0].EntityId == eSlow.Id,
                $"Expected SlowSpinBehavior ranked #0, got {s.Behaviors[0].ScriptId} ({s.Behaviors[0].DurationMs}ms)");
            Check(s.Behaviors[0].DurationMs >= 0.8, $"Expected >=0.8ms for SlowSpinBehavior, got {s.Behaviors[0].DurationMs}");
            Check(s.Behaviors[1].ScriptId == "test.monitor.fast" && s.Behaviors[1].EntityId == eFast.Id,
                $"Expected FastSpinBehavior ranked #1, got {s.Behaviors[1].ScriptId}");

            // Verify snapshot JSON exposes gpuMemoryStatus == "ok" and ranked behaviors
            using var snapDoc = JsonDocument.Parse(mon.BuildSnapshotJson());
            var root = snapDoc.RootElement;
            Check(root.GetProperty("gpuMemoryStatus").GetString() == "ok", "Snapshot gpuMemoryStatus mismatch");
            Check(root.GetProperty("behaviors").GetArrayLength() == 2, "Snapshot behaviors length mismatch");
            Check(root.GetProperty("behaviors")[0].GetProperty("entityId").GetString() == eSlow.Id, "Snapshot top behavior entityId mismatch");

            // Verify EditorSceneDocument.SetSingleSelection linkage
            var doc = new EditorSceneDocument(scene);
            doc.SetSingleSelection(s.Behaviors[0].EntityId);
            Check(doc.Selection == eSlow.Id, $"SetSingleSelection failed: expected {eSlow.Id}, got {doc.Selection}");

            // Regression: >64 active behaviors must NOT drop the slowest hotspot, and huge floats must not overflow CSV
            for (int i = 0; i < 80; ++i)
            {
                mon.RecordBehaviorTiming($"script.{i}", $"ent-{i}", $"Entity{i}", i == 79 ? 9.5 : 0.05, false);
            }
            mon.RecordSample(2, 0.1, 0.1, 30000000.0, 0.5, 1.0, 30000001.7, "disabled",
                0, 0, 0, 0, 0, 0, false, 0, false, 80, 0, 80);
            var s2 = mon.GetSelectedSample();
            Check(s2 != null && s2.Behaviors[0].ScriptId == "script.79",
                $"Expected 80th hotspot script.79 at rank #0, got {s2?.Behaviors[0].ScriptId}");
            string csvHuge = mon.BuildSeriesCsv();
            Check(!csvHuge.Contains('-') && csvHuge.Contains("30000000.00"),
                $"Huge float overflowed BuildSeriesCsv: {csvHuge}");

            host.Shutdown();
            mon.Shutdown();
        }
    }

    private static void TestSteadyStateCpuOverhead()
    {
        var mon = new EngineStatsMonitor();
        mon.Open();
        for (int i = 0; i < EngineStatsMonitor.RingCapacity; ++i)
        {
            mon.RecordSample((ulong)(i + 1), 0.2, 0.1, 4.5, 1.2, 3.8, 9.8, "disabled",
                0, 0, 0, 0, 0, 0, false, 0, false, 100, 40, 8);
        }

        // Warmup JIT
        for (int i = 0; i < 10; ++i)
        {
            mon.ComputeSummary();
            _ = mon.BuildSeriesCsv();
        }

        const int iters = 200;
        long t0 = Stopwatch.GetTimestamp();
        for (int i = 0; i < iters; ++i)
        {
            mon.RecordSample((ulong)(400 + i), 0.2, 0.1, 4.5, 1.2, 3.8, 9.8, "disabled",
                0, 0, 0, 0, 0, 0, false, 0, false, 100, 40, 8);
            mon.ComputeSummary();
            _ = mon.BuildSeriesCsv();
        }
        double avgMs = (Stopwatch.GetTimestamp() - t0) * 1000.0 / Stopwatch.Frequency / iters;
        Console.WriteLine($"[EngineStatsMonitorTests] steady-state 300-frame aggregation + series CSV avg = {avgMs:F4} ms");
        Check(avgMs < 0.3, $"Monitor steady-state CPU overhead exceeded 0.3ms budget: {avgMs:F4}ms");
        mon.Shutdown();
    }
}
