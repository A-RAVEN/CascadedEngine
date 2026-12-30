using System;

namespace Scripting.Managed;

/// <summary>Per-step snapshot delivered to project fixed-step callbacks.</summary>
public readonly record struct FixedStepContext(
    ulong StepIndex,
    double FixedDeltaSeconds,
    double ElapsedFixedTime,
    int StepInFrame,
    int MaxSubStepsInFrame);

/// <summary>Summary of a single frame's fixed-step advancement.</summary>
public readonly record struct FixedStepResult(
    int StepsExecuted,
    double Alpha,
    double RemainingAccumulator,
    bool CatchUpClamped,
    ulong StepIndex,
    double ElapsedFixedTime);

/// <summary>
/// Dimension-agnostic fixed-step simulation clock.
/// Game sessions expose one instance per play/game session on GameUpdateContext.Simulation;
/// projects explicitly call Advance(...) in OnUpdate so the project owns update ordering.
/// </summary>
public sealed class FixedStepClock
{
    public const double DefaultFixedDeltaSeconds = 1.0 / 60.0;
    public const int DefaultMaxSubStepsPerFrame = 8;
    public const double DefaultMaxFrameDeltaSeconds = 0.25;
    private const double StepTolerance = 1e-12;

    private double fixedDeltaSeconds;
    private int maxSubStepsPerFrame;
    private double maxFrameDeltaSeconds;
    private double timeScale = 1.0;

    public FixedStepClock(
        double fixedDeltaSeconds = DefaultFixedDeltaSeconds,
        int maxSubStepsPerFrame = DefaultMaxSubStepsPerFrame,
        double maxFrameDeltaSeconds = DefaultMaxFrameDeltaSeconds)
    {
        FixedDeltaSeconds = fixedDeltaSeconds;
        MaxSubStepsPerFrame = maxSubStepsPerFrame;
        MaxFrameDeltaSeconds = maxFrameDeltaSeconds;
    }

    public double FixedDeltaSeconds
    {
        get => fixedDeltaSeconds;
        set
        {
            if (!double.IsFinite(value) || value <= 0.0)
                throw new ArgumentOutOfRangeException(nameof(value), value, "FixedDeltaSeconds must be finite and positive.");
            fixedDeltaSeconds = value;
        }
    }

    public int MaxSubStepsPerFrame
    {
        get => maxSubStepsPerFrame;
        set
        {
            if (value < 1)
                throw new ArgumentOutOfRangeException(nameof(value), value, "MaxSubStepsPerFrame must be at least 1.");
            maxSubStepsPerFrame = value;
        }
    }

    public double MaxFrameDeltaSeconds
    {
        get => maxFrameDeltaSeconds;
        set
        {
            if (!double.IsFinite(value) || value <= 0.0)
                throw new ArgumentOutOfRangeException(nameof(value), value, "MaxFrameDeltaSeconds must be finite and positive.");
            maxFrameDeltaSeconds = value;
        }
    }

    public double TimeScale
    {
        get => timeScale;
        set
        {
            if (!double.IsFinite(value) || value < 0.0)
                throw new ArgumentOutOfRangeException(nameof(value), value, "TimeScale must be finite and non-negative.");
            timeScale = value;
        }
    }

    public bool Paused { get; set; }
    public int PendingSingleSteps { get; private set; }
    /// <summary>
    /// Monotonically incremented on every effective RequestSingleStep() while Paused and cleared only by Reset()
    /// (never decremented by Advance), so auxiliary fixed-step consumers can stay synchronized with Pause/Step
    /// without mutating or racing against the primary clock.
    /// </summary>
    public ulong SingleStepRequestCount { get; private set; }
    /// <summary>Monotonically incremented on every Reset() so auxiliary clocks never miss a Reset()+RequestSingleStep() pair.</summary>
    public ulong ResetGeneration { get; private set; }
    public double Accumulator { get; private set; }
    public double Alpha => Math.Clamp(Accumulator / fixedDeltaSeconds, 0.0, 1.0);
    public ulong StepIndex { get; private set; }
    public double ElapsedFixedTime { get; private set; }
    public ulong ClampedCatchUpCount { get; private set; }

    public void RequestSingleStep()
    {
        if (Paused)
        {
            ++PendingSingleSteps;
            ++SingleStepRequestCount;
        }
    }

    public void Reset()
    {
        PendingSingleSteps = 0;
        SingleStepRequestCount = 0;
        ++ResetGeneration;
        Accumulator = 0.0;
        StepIndex = 0;
        ElapsedFixedTime = 0.0;
        ClampedCatchUpCount = 0;
    }

    public FixedStepResult Advance(double frameDeltaSeconds, Action<FixedStepContext> onStep = null)
    {
        if (!double.IsFinite(frameDeltaSeconds) || frameDeltaSeconds < 0.0)
            throw new ArgumentOutOfRangeException(nameof(frameDeltaSeconds), frameDeltaSeconds,
                "Frame delta seconds must be finite and non-negative.");

        if (Paused)
        {
            if (PendingSingleSteps <= 0)
                return new FixedStepResult(0, Alpha, Accumulator, false, StepIndex, ElapsedFixedTime);
            --PendingSingleSteps;
            double stepDtSingle = fixedDeltaSeconds;
            ++StepIndex;
            ElapsedFixedTime += stepDtSingle;
            onStep?.Invoke(new FixedStepContext(StepIndex, stepDtSingle, ElapsedFixedTime, 0, 1));
            return new FixedStepResult(1, Alpha, Accumulator, false, StepIndex, ElapsedFixedTime);
        }

        PendingSingleSteps = 0;
        if (timeScale == 0.0 || frameDeltaSeconds == 0.0)
        {
            return new FixedStepResult(0, Alpha, Accumulator, false, StepIndex, ElapsedFixedTime);
        }

        double clampedFrame = Math.Min(frameDeltaSeconds, maxFrameDeltaSeconds);
        double scaledDelta = clampedFrame * timeScale;
        if (!double.IsFinite(scaledDelta))
            throw new ArgumentOutOfRangeException(nameof(frameDeltaSeconds), frameDeltaSeconds,
                "Scaled frame delta overflowed.");

        Accumulator += scaledDelta;

        int executed = 0;
        int limit = maxSubStepsPerFrame;
        double stepDt = fixedDeltaSeconds;
        double tolerance = Math.Min(StepTolerance, stepDt * 1e-6);
        while (!Paused && executed < limit && Accumulator + tolerance >= stepDt)
        {
            Accumulator = Math.Max(0.0, Accumulator - stepDt);
            ++StepIndex;
            ElapsedFixedTime += stepDt;
            var context = new FixedStepContext(StepIndex, stepDt, ElapsedFixedTime, executed, limit);
            ++executed;
            onStep?.Invoke(context);
        }

        bool catchUpClamped = false;
        if (!Paused && Accumulator + tolerance >= stepDt)
        {
            // Drop excess backlog to prevent spiral-of-death carry-over across subsequent frames.
            Accumulator = 0.0;
            ++ClampedCatchUpCount;
            catchUpClamped = true;
        }

        return new FixedStepResult(executed, Alpha, Accumulator, catchUpClamped, StepIndex, ElapsedFixedTime);
    }
}
