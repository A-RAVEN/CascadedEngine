using System;
using System.Collections.Generic;
using System.Runtime.CompilerServices;
using System.Threading;
using Scripting.Generated.Bindings.CsScript;

namespace Scripting.Managed;

/// <summary>Managed instrumentation for the capture selected by the host.</summary>
public static class Profiler
{
    internal enum Feature : uint { Zones = 1, Marks = 2, Counters = 4, Async = 32 }

    private static readonly bool countCalls = Environment.GetEnvironmentVariable("CASCADED_MANAGED_PROFILE_TEST") == "1";
    private static readonly ProfilerMarkerCache hostMarkers = new();
    private static IProfilerApiLease lease;
    // Read the generation and capability bits together, including during transitions.
    private static ulong state;
    private static long calls, registrations;

    internal static long Calls => Interlocked.Read(ref calls);
    internal static long Registrations => Interlocked.Read(ref registrations);

    public static bool Enabled => Volatile.Read(ref state) >> 32 != 0 && !GameAssembly.ProfilerAdmissionClosed;

    public static ProfilerScope Scope(string name, [CallerMemberName] string member = "",
        [CallerFilePath] string file = "", [CallerLineNumber] int line = 0)
    {
        var generation = Generation(Feature.Zones);
        if (generation == 0)
            return default;
        var marker = CachedMarker(generation, name, member, file, line);
        return marker == null ? default : marker.Auto(generation);
    }

    public static void Mark(string name, [CallerMemberName] string member = "",
        [CallerFilePath] string file = "", [CallerLineNumber] int line = 0)
    {
        var generation = Generation(Feature.Marks);
        if (generation != 0)
            CachedMarker(generation, name, member, file, line)?.Mark(generation);
    }

    public static void Counter(string name, double value, [CallerMemberName] string member = "",
        [CallerFilePath] string file = "", [CallerLineNumber] int line = 0)
    {
        var generation = Generation(Feature.Counters);
        if (generation != 0)
            CachedMarker(generation, name, member, file, line)?.Counter(generation, value);
    }

    /// <summary>Ends an admitted asynchronous activity, including after capture has been stopped.</summary>
    public static bool EndAsync(ulong activity)
    {
        var binding = Volatile.Read(ref lease);
        if (activity == 0 || binding == null)
            return false;
        CountCall();
        return IProfilerApiCalls.EndAsync(binding, activity);
    }

    internal static bool EndScope(ulong token)
    {
        var binding = Volatile.Read(ref lease);
        if (binding == null)
            return false;
        CountCall();
        return IProfilerApiCalls.EndScope(binding, token);
    }

    internal static IProfilerApiLease Binding => Volatile.Read(ref lease);

    internal static uint Generation(Feature feature)
    {
        var snapshot = Volatile.Read(ref state);
        return ((uint)snapshot & (uint)feature) == 0 || GameAssembly.ProfilerAdmissionClosed ? 0 : (uint)(snapshot >> 32);
    }

    internal static void CountCall(bool registration = false)
    {
        if (!countCalls)
            return;
        // Generated calls read the native error code after the operation.
        Interlocked.Add(ref calls, 2);
        if (registration)
            Interlocked.Increment(ref registrations);
    }

    internal static unsafe void Bind(void* instance)
    {
        if (instance != null)
            Volatile.Write(ref lease, new IProfilerApiLease { Self = instance });
    }

    internal static bool PublishState(uint generation, uint capabilities)
    {
        if (generation != 0 && Binding == null)
            return false;
        Volatile.Write(ref state, generation == 0 ? 0 : ((ulong)generation << 32) | capabilities);
        return true;
    }

    internal static void Unbind()
    {
        PublishState(0, 0);
        Volatile.Write(ref lease, null);
        hostMarkers.Clear();
    }

    private static ProfilerMarker CachedMarker(uint generation, string name, string member, string file, int line)
    {
        var site = new ProfilerSite(name, member, file, line);
        if (!site.Valid)
            return null;
        return (GameAssembly.ProfilerMarkers ?? hostMarkers).Get(generation, site);
    }
}

/// <summary>A sampling site whose native identity is cached for the current capture generation.</summary>
public sealed class ProfilerMarker
{
    private readonly ProfilerSite site;
    private ulong cachedId;

    public ProfilerMarker(string name, [CallerMemberName] string member = "",
        [CallerFilePath] string file = "", [CallerLineNumber] int line = 0)
        : this(new ProfilerSite(name, member, file, line)) { }

    internal ProfilerMarker(ProfilerSite site) => this.site = site;

    /// <summary>Starts a synchronous scope to be disposed on this thread before any suspension.</summary>
    public ProfilerScope Auto() => Auto(Profiler.Generation(Profiler.Feature.Zones));

    public void Mark() => Mark(Profiler.Generation(Profiler.Feature.Marks));

    public void Counter(double value) => Counter(Profiler.Generation(Profiler.Feature.Counters), value);

    /// <summary>Returns zero if capture or asynchronous activities are unavailable.</summary>
    public ulong BeginAsync()
    {
        var generation = Profiler.Generation(Profiler.Feature.Async);
        if (generation == 0)
            return 0;
        var binding = Profiler.Binding;
        var id = Resolve(binding, generation);
        if (id == 0)
            return 0;
        Profiler.CountCall();
        return IProfilerApiCalls.BeginAsync(binding, id);
    }

    internal ProfilerScope Auto(uint generation)
    {
        if (generation == 0)
            return default;
        var binding = Profiler.Binding;
        var id = Resolve(binding, generation);
        if (id == 0)
            return default;
        Profiler.CountCall();
        return new ProfilerScope(IProfilerApiCalls.BeginScope(binding, id));
    }

    internal void Mark(uint generation)
    {
        if (generation == 0)
            return;
        var binding = Profiler.Binding;
        var id = Resolve(binding, generation);
        if (id == 0)
            return;
        Profiler.CountCall();
        IProfilerApiCalls.Mark(binding, id);
    }

    internal void Counter(uint generation, double value)
    {
        if (generation == 0)
            return;
        var binding = Profiler.Binding;
        var id = Resolve(binding, generation);
        if (id == 0)
            return;
        Profiler.CountCall();
        IProfilerApiCalls.Counter(binding, id, value);
    }

    private ulong Resolve(IProfilerApiLease binding, uint generation)
    {
        if (binding == null)
            return 0;
        ulong id = Volatile.Read(ref cachedId);
        if ((uint)(id >> 32) == generation)
            return id;
        if (!site.Valid)
            return 0;

        Profiler.CountCall(registration: true);
        id = IProfilerApiCalls.RegisterMarker(binding, site.Name, "Managed", site.Member ?? string.Empty,
            site.File ?? string.Empty, site.Line > 0 ? (uint)site.Line : 0);
        if ((uint)(id >> 32) != generation)
            return 0;
        Volatile.Write(ref cachedId, id);
        return id;
    }
}

/// <summary>A synchronous profiling token with pattern-based disposal and stack-only lifetime.</summary>
public ref struct ProfilerScope
{
    private ulong token;

    internal ProfilerScope(ulong token) => this.token = token;

    public void Dispose()
    {
        if (token != 0 && Profiler.EndScope(token))
            token = 0;
    }
}

internal readonly record struct ProfilerSite(string Name, string Member, string File, int Line)
{
    // Oversized UTF-16 fields also exceed the runtime's UTF-8 byte limit.
    private const int FieldLimit = 1024;
    internal bool Valid => !string.IsNullOrEmpty(Name) && Name.Length <= FieldLimit &&
        (Member == null || Member.Length <= FieldLimit) && (File == null || File.Length <= FieldLimit);
}

internal sealed class ProfilerMarkerCache
{
    // The runtime accepts at most this many distinct descriptors per generation.
    private const int MarkerLimit = 8192;
    private readonly object gate = new();
    private Dictionary<ProfilerSite, ProfilerMarker> markers;
    private uint generation;
    private volatile bool retired;

    internal bool IsRetired => retired;

    internal ProfilerMarker Get(uint requestGeneration, ProfilerSite site)
    {
        lock (gate)
        {
            if (retired || requestGeneration < generation)
                return null;
            if (generation != requestGeneration)
            {
                markers?.Clear();
                generation = requestGeneration;
            }
            markers ??= new();
            if (!markers.TryGetValue(site, out var marker))
            {
                if (markers.Count == MarkerLimit)
                    return null;
                marker = new ProfilerMarker(site);
                markers.Add(site, marker);
            }
            return marker;
        }
    }

    internal void Clear()
    {
        lock (gate)
        {
            markers = null;
            generation = 0;
        }
    }

    internal void Retire()
    {
        lock (gate)
        {
            retired = true;
            markers = null;
        }
    }
}
