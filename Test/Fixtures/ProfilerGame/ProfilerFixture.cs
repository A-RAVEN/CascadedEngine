using Scripting.Managed;

namespace CascadedGame;

internal static class ProfilerFixture
{
    private static readonly ProfilerMarker StaticScope = new("Managed.Lifetime.Static");

    internal static ProfilerScope Sample(bool replacement, int phase, ProfilerScope stale)
    {
        if (replacement)
        {
            using var scope = Profiler.Scope("Managed.Lifetime.Shared");
            stale.Dispose(); // An expired token from the unloaded version must leave this scope open.
            SamplePhase(phase);
            return default;
        }
        else
        {
            using var scope = Profiler.Scope("Managed.Lifetime.Shared");
            SamplePhase(phase);
            return scope; // Return a copy. The original is disposed before this method exits.
        }
    }

    private static void SamplePhase(int phase)
    {
        using var scope = StaticScope.Auto();
        Profiler.Counter("Managed.Lifetime.Phase", phase);
    }
}
