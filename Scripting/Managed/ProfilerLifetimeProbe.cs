using System;
using System.IO;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Threading;
using Scripting.Managed.Assets;

namespace Scripting.Managed;

internal static class ProfilerLifetimeProbe
{
    private static int started;

    internal static void Run()
    {
        string path = Environment.GetEnvironmentVariable("CASCADED_PROFILER_LIFETIME");
        if (string.IsNullOrEmpty(path)) return;
        ManagedProfilerProbe.Require(Path.IsPathFullyQualified(path) && File.Exists(path) &&
            string.Equals(Path.GetFileName(path), GameAssembly.FileName, StringComparison.OrdinalIgnoreCase),
            "Lifetime probe requires an absolute path to the ProfilerGame GameScripts.dll fixture");
        if (Interlocked.Exchange(ref started, 1) != 0) return;

        ManagedProfilerProbe.Require(Profiler.Generation(Profiler.Feature.Zones) != 0 &&
            Profiler.Generation(Profiler.Feature.Counters) != 0, "Lifetime probe requires zones and counters");

        using var survivor = new FixtureVersion(path);
        var released = SampleAndRetireOld(path, survivor, out var stale);
        using var replacement = new FixtureVersion(path);
        ManagedProfilerProbe.Require(!ReferenceEquals(survivor.Version.Context, replacement.Version.Context),
            "Surviving and replacement versions must have distinct load contexts");
        CollectRetiredVersion(released);
        long replacementRegistrations = replacement.Sample(true, 3, stale, out _);
        long survivorWarmRegistrations = survivor.Sample(false, 4, default, out _);
        bool contextCollected = !released.Context.IsAlive;
        bool versionCollected = !released.Version.IsAlive;
        bool cacheCollected = !released.Cache.IsAlive;
        bool survivorOpen = !survivor.Version.ProfilerMarkers.IsRetired;
        bool counted = ManagedProfilerProbe.Enabled;
        bool registrationsMatch = !counted || (released.OldRegistrations == 3 && released.SurvivorRegistrations == 3 &&
            replacementRegistrations == 3 && survivorWarmRegistrations == 0);

        ManagedProfilerProbe.Report(new
        {
            kind = "lifetime", contextCollected, versionCollected, cacheCollected, released.CacheRetired,
            survivorOpen, counted, released.OldRegistrations, released.SurvivorRegistrations,
            replacementRegistrations, survivorWarmRegistrations,
        });
        ManagedProfilerProbe.Require(contextCollected && versionCollected && cacheCollected && released.CacheRetired,
            "Retired profiler version, cache and load context were not released");
        ManagedProfilerProbe.Require(survivorOpen && registrationsMatch,
            "Independent versions did not retain independent profiler registrations");
    }

    private sealed record ReleasedVersion(WeakReference Context, WeakReference Version, WeakReference Cache,
        bool CacheRetired, long OldRegistrations, long SurvivorRegistrations);

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static ReleasedVersion SampleAndRetireOld(string path, FixtureVersion survivor, out ProfilerScope stale)
    {
        var old = new FixtureVersion(path);
        long oldRegistrations;
        long survivorRegistrations;
        try
        {
            ManagedProfilerProbe.Require(!ReferenceEquals(old.Version.Context, survivor.Version.Context),
                "Coexisting versions must have distinct load contexts");
            ManagedProfilerProbe.Require(!ReferenceEquals(old.Version.ProfilerMarkers, survivor.Version.ProfilerMarkers),
                "Coexisting versions must have their own profiler caches");
            oldRegistrations = old.Sample(false, 1, default, out stale);
            survivorRegistrations = survivor.Sample(false, 2, default, out _);
        }
        finally { old.Dispose(); }

        return new ReleasedVersion(new WeakReference(old.Version.Context), new WeakReference(old.Version),
            new WeakReference(old.Version.ProfilerMarkers), old.Version.ProfilerMarkers.IsRetired,
            oldRegistrations, survivorRegistrations);
    }

    private static void CollectRetiredVersion(ReleasedVersion released)
    {
        for (int attempt = 0; attempt < 10 && (released.Context.IsAlive || released.Version.IsAlive || released.Cache.IsAlive); ++attempt)
        {
            GC.Collect();
            GC.WaitForPendingFinalizers();
            GC.Collect();
        }
    }

    private sealed class FixtureVersion : IDisposable
    {
        internal GameScriptVersion Version { get; }
        private delegate ProfilerScope SampleSite(bool replacement, int phase, ProfilerScope stale);
        private readonly SampleSite sample;

        internal FixtureVersion(string path)
        {
            Version = new GameScriptVersion(path, collectible: true);
            try
            {
                using var owner = GameAssembly.EnterVersionInitialization(Version);
                using var stage = GeneratedAssetCodec.Stage(Version.Codecs);
                using var input = File.OpenRead(path);
                var assembly = Version.Context.LoadFromStream(input);
                var fixture = assembly.GetType("CascadedGame.ProfilerFixture", throwOnError: true);
                var method = fixture.GetMethod("Sample", BindingFlags.NonPublic | BindingFlags.Static)
                    ?? throw new MissingMethodException(fixture.FullName, "Sample");
                sample = method.CreateDelegate<SampleSite>();
            }
            catch
            {
                Version.Retire();
                throw;
            }
        }

        internal long Sample(bool replacement, int phase, ProfilerScope stale, out ProfilerScope copy)
        {
            using var owner = GameAssembly.EnterVersionInitialization(Version);
            using var stage = GeneratedAssetCodec.Stage(Version.Codecs);
            ManagedProfilerProbe.Require(ReferenceEquals(GameAssembly.ProfilerMarkers, Version.ProfilerMarkers),
                "Fixture calls did not select their version's profiler cache");
            // Invoking the fixture can initialize generated asset codecs. Their registration stays
            // in this version's staged catalog without instantiating a script or activating a project.
            long before = Profiler.Registrations;
            copy = sample(replacement, phase, stale);
            return Profiler.Registrations - before;
        }

        public void Dispose() => Version.Retire();
    }
}
