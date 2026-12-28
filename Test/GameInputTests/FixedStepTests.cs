using System;
using System.Collections.Generic;
using Scripting.Managed;
using Scripting.Managed.Editor;
using Scripting.Managed.Scene;

internal static class FixedStepTests
{
    private static void Check(bool condition, string message)
    {
        if (!condition) throw new InvalidOperationException("FixedStepTests FAILED: " + message);
    }

    private static void CheckNear(double actual, double expected, double tol, string message)
    {
        if (!double.IsFinite(actual) || Math.Abs(actual - expected) > tol)
            throw new InvalidOperationException($"FixedStepTests FAILED [{message}]: actual={actual}, expected={expected}");
    }

    private static void ExpectOutOfRange(Action action, string message)
    {
        try { action(); }
        catch (ArgumentOutOfRangeException) { return; }
        throw new InvalidOperationException("FixedStepTests FAILED: expected ArgumentOutOfRangeException for " + message);
    }

    internal static void Run()
    {
        // 1. Exact 60 steps over 60 * (1/60) without float-drift drop
        var clock = new FixedStepClock(1.0 / 60.0, maxSubStepsPerFrame: 8, maxFrameDeltaSeconds: 0.25);
        int callbacks = 0;
        for (int i = 0; i < 60; ++i)
        {
            var r = clock.Advance(1.0 / 60.0, ctx =>
            {
                ++callbacks;
                Check(ctx.StepIndex == (ulong)callbacks, "step index sequence");
                CheckNear(ctx.FixedDeltaSeconds, 1.0 / 60.0, 1e-12, "fixed dt");
            });
            Check(r.StepsExecuted == 1 && !r.CatchUpClamped, $"frame {i} should run 1 step");
        }
        Check(callbacks == 60 && clock.StepIndex == 60, "exact 60 steps");
        CheckNear(clock.ElapsedFixedTime, 1.0, 1e-9, "elapsed 1s");
        CheckNear(clock.Alpha, 0.0, 1e-9, "zero remainder alpha");

        // 2. Sub-step accumulation & Alpha interpolation factor
        clock.Reset();
        var r1 = clock.Advance(0.010);
        Check(r1.StepsExecuted == 0 && clock.StepIndex == 0, "10ms < 16.67ms -> 0 steps");
        CheckNear(r1.Alpha, 0.010 / (1.0 / 60.0), 1e-9, "10ms alpha");
        var r2 = clock.Advance(0.010);
        Check(r2.StepsExecuted == 1 && clock.StepIndex == 1, "20ms -> 1 step");
        CheckNear(r2.RemainingAccumulator, 0.020 - (1.0 / 60.0), 1e-9, "remaining accumulator");

        // 3. Pause freezes accumulator, Alpha, StepIndex, and ElapsedFixedTime
        double accBeforePause = clock.Accumulator;
        double alphaBeforePause = clock.Alpha;
        ulong stepBeforePause = clock.StepIndex;
        clock.Paused = true;
        var rp = clock.Advance(0.5);
        Check(rp.StepsExecuted == 0 && !rp.CatchUpClamped, "paused executes 0 steps");
        CheckNear(clock.Accumulator, accBeforePause, 1e-12, "paused preserves accumulator");
        CheckNear(clock.Alpha, alphaBeforePause, 1e-12, "paused preserves alpha");
        Check(clock.StepIndex == stepBeforePause, "paused preserves step index");

        // 3a. Single-step while paused executes exactly 1 fixed step and stays paused
        double elapsedBeforeStep = clock.ElapsedFixedTime;
        clock.RequestSingleStep();
        Check(clock.PendingSingleSteps == 1, "single step queued");
        int singleStepCallbacks = 0;
        var rs1 = clock.Advance(0.5, ctx =>
        {
            ++singleStepCallbacks;
            Check(ctx.StepIndex == stepBeforePause + 1, "single step index increments by 1");
            CheckNear(ctx.FixedDeltaSeconds, 1.0 / 60.0, 1e-12, "single step fixed dt");
        });
        Check(rs1.StepsExecuted == 1 && singleStepCallbacks == 1 && clock.PendingSingleSteps == 0 && clock.Paused,
            "single step executes 1 step and stays paused");
        CheckNear(clock.ElapsedFixedTime, elapsedBeforeStep + 1.0 / 60.0, 1e-12, "single step advances elapsed time");
        CheckNear(clock.Accumulator, accBeforePause, 1e-12, "single step preserves accumulator");
        var rs2 = clock.Advance(0.5, _ => ++singleStepCallbacks);
        Check(rs2.StepsExecuted == 0 && singleStepCallbacks == 1, "subsequent paused frame executes 0 steps");
        clock.Paused = false;
        clock.RequestSingleStep();
        Check(clock.PendingSingleSteps == 0, "RequestSingleStep ignored when unpaused");

        // 3b. Pausing mid-frame inside onStep stops remaining substeps immediately
        clock.Reset();
        int midPauseRuns = 0;
        var midPauseRes = clock.Advance(0.05, ctx =>
        {
            ++midPauseRuns;
            if (midPauseRuns == 1) clock.Paused = true;
        });
        Check(midPauseRuns == 1 && midPauseRes.StepsExecuted == 1 && !midPauseRes.CatchUpClamped,
            "mid-frame pause must halt remaining substeps");
        clock.Paused = false;

        // 3c. Very small FixedDeltaSeconds uses relative tolerance (no spurious steps on tiny/zero dt)
        var tinyClock = new FixedStepClock(1e-13, maxSubStepsPerFrame: 4, maxFrameDeltaSeconds: 1e-6);
        Check(tinyClock.Advance(0.0).StepsExecuted == 0, "tiny fixedDt with 0 dt runs 0 steps");
        Check(tinyClock.Advance(5e-14).StepsExecuted == 0, "tiny fixedDt with half step runs 0 steps");
        Check(tinyClock.Advance(5e-14).StepsExecuted == 1, "tiny fixedDt accumulates to 1 step");

        // 4. TimeScale = 0, 0.5, 2.0
        clock.Reset();
        clock.TimeScale = 0.0;
        Check(clock.Advance(0.1).StepsExecuted == 0 && clock.Accumulator == 0.0, "timeScale=0 freezes");
        clock.TimeScale = 0.5;
        Check(clock.Advance(1.0 / 60.0).StepsExecuted == 0, "half timeScale needs 2 frames");
        Check(clock.Advance(1.0 / 60.0).StepsExecuted == 1, "half timeScale fires on 2nd frame");
        clock.Reset();
        clock.TimeScale = 2.0;
        Check(clock.Advance(1.0 / 60.0).StepsExecuted == 2, "double timeScale runs 2 steps");
        clock.TimeScale = 1.0;

        // 5. Spiral-of-death catch-up clamp
        var bounded = new FixedStepClock(fixedDeltaSeconds: 0.02, maxSubStepsPerFrame: 3, maxFrameDeltaSeconds: 0.5);
        var spiked = bounded.Advance(2.0);
        Check(spiked.StepsExecuted == 3 && spiked.CatchUpClamped && bounded.ClampedCatchUpCount == 1,
            "spike clamped at maxSubSteps=3");
        CheckNear(bounded.Accumulator, 0.0, 1e-12, "excess backlog dropped");
        var recovered = bounded.Advance(0.02);
        Check(recovered.StepsExecuted == 1 && !recovered.CatchUpClamped, "next normal frame recovers cleanly");

        // 6. Invalid parameters rejected without mutating state
        ulong savedSteps = bounded.StepIndex;
        double savedAcc = bounded.Accumulator;
        ExpectOutOfRange(() => bounded.Advance(double.NaN), "NaN dt");
        ExpectOutOfRange(() => bounded.Advance(double.PositiveInfinity), "Inf dt");
        ExpectOutOfRange(() => bounded.Advance(-0.01), "negative dt");
        ExpectOutOfRange(() => bounded.FixedDeltaSeconds = 0.0, "zero fixed dt");
        ExpectOutOfRange(() => bounded.FixedDeltaSeconds = double.NaN, "NaN fixed dt");
        ExpectOutOfRange(() => bounded.MaxSubStepsPerFrame = 0, "zero maxSubSteps");
        ExpectOutOfRange(() => bounded.MaxFrameDeltaSeconds = -1.0, "negative maxFrameDelta");
        ExpectOutOfRange(() => bounded.TimeScale = -0.5, "negative timeScale");
        ExpectOutOfRange(() => bounded.TimeScale = double.PositiveInfinity, "Inf timeScale");
        Check(bounded.StepIndex == savedSteps && bounded.Accumulator == savedAcc, "invalid inputs kept clock untouched");

        // 7. Project explicitly controls update ordering
        var order = new List<string>();
        var userClock = new FixedStepClock(0.01);
        order.Add("input");
        userClock.Advance(0.02, step => order.Add($"fixed-{step.StepIndex}"));
        order.Add("render-interp");
        Check(string.Join(",", order) == "input,fixed-1,fixed-2,render-interp", "project owns ordering");

        // 8. Play sessions receive independent reset FixedStepClock instances
        var doc = Scene.Create("SimLevel");
        doc.AddEntity("Cube");
        var play = new EditorScenePlay();
        play.Request(doc, "SimLevel.scene");
        var s1 = play.Advance(null, null, offscreen: true);
        Check(s1 != null, "play session 1 started");
        var ctx1 = s1.BeginUpdate(0.05);
        Check(ctx1.Simulation != null && ctx1.Simulation.StepIndex == 0, "session 1 fresh clock");
        ctx1.Simulation.Advance(ctx1.DeltaSeconds);
        Check(ctx1.Simulation.StepIndex == 3, "session 1 advanced 3 steps");
        play.RequestStop();
        play.Advance(null, null, offscreen: true);

        play.Request(doc, "SimLevel.scene");
        var s2 = play.Advance(null, null, offscreen: true);
        Check(s2 != null && !ReferenceEquals(s1.Simulation, s2.Simulation), "session 2 independent clock");
        var ctx2 = s2.BeginUpdate(0.016);
        Check(ctx2.Simulation.StepIndex == 0 && ctx2.Simulation.Accumulator == 0.0, "session 2 starts cleanly at 0");
        play.RequestStop();
        play.Advance(null, null, offscreen: true);

        Console.WriteLine("PASS: fixed-step clock, pause, time scale, catch-up clamp, validation and play session reset");
    }
}
