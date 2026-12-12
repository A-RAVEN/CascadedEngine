using System;
using System.Collections.Generic;
using System.Numerics;
using System.Runtime.InteropServices;
using Scripting.Managed;

namespace Cascaded.Jolt;

public sealed class JoltRuntime : IDisposable
{
    private readonly NativeWorkerScope scope;
    private readonly HashSet<JoltWorld> worlds = new();
    internal readonly object Gate = new();
    internal nint Handle { get; private set; }
    private volatile bool closing;

    private JoltRuntime(NativeWorkerScope scope)
    {
        this.scope = scope;
        Handle = Native.CreateRuntime(scope.Api, scope.Handle);
        if (Handle == 0) throw new InvalidOperationException("Jolt initialization failed. Check worker ABI v1 and worker capacity.");
    }

    public static JoltRuntime Create(NativeWorkers workers) =>
        workers.CreateModule(scope => new JoltRuntime(scope));

    internal void CheckOpen() => ObjectDisposedException.ThrowIf(closing, this);

    public JoltWorld CreateWorld()
    {
        lock (Gate)
        {
            CheckOpen();
            var world = new JoltWorld(this);
            worlds.Add(world);
            return world;
        }
    }

    internal void Remove(JoltWorld world) => worlds.Remove(world);

    public void Dispose()
    {
        closing = true;
        lock (Gate)
        {
            if (Handle == 0) return;
            Native.JoinRuntime(Handle);
            foreach (var world in worlds) world.Destroy();
            worlds.Clear();
            Native.DestroyRuntime(Handle);
            Handle = 0;
            scope.Dispose();
        }
    }
}

public readonly record struct JoltPose(Vector3 Position, Quaternion Rotation);

public sealed class JoltWorld : IDisposable
{
    private readonly JoltRuntime runtime;
    private nint handle;

    internal JoltWorld(JoltRuntime runtime)
    {
        this.runtime = runtime;
        handle = Native.CreateWorld();
        if (handle == 0) throw new InvalidOperationException("Jolt world creation failed");
    }

    private void CheckOpen()
    {
        runtime.CheckOpen();
        ObjectDisposedException.ThrowIf(handle == 0, this);
    }

    public JoltBody AddBox(Vector3 position, Vector3 halfExtent, bool dynamicBody)
    {
        static bool Finite(Vector3 v) => float.IsFinite(v.X) && float.IsFinite(v.Y) && float.IsFinite(v.Z);
        if (!Finite(position)) throw new ArgumentOutOfRangeException(nameof(position));
        if (!Finite(halfExtent) || halfExtent.X <= 0 || halfExtent.Y <= 0 || halfExtent.Z <= 0)
            throw new ArgumentOutOfRangeException(nameof(halfExtent));
        lock (runtime.Gate)
        {
            CheckOpen();
            uint id = Native.AddBox(handle, position.X, position.Y, position.Z,
                halfExtent.X, halfExtent.Y, halfExtent.Z, dynamicBody ? 1 : 0);
            if (id == uint.MaxValue) throw new InvalidOperationException("Jolt body creation failed");
            return new JoltBody(this, id);
        }
    }

    public void Step(float seconds)
    {
        if (!float.IsFinite(seconds) || seconds <= 0) throw new ArgumentOutOfRangeException(nameof(seconds));
        lock (runtime.Gate)
        {
            CheckOpen();
            int result = Native.Step(runtime.Handle, handle, seconds);
            if (result != 0) throw new InvalidOperationException($"Jolt update failed ({result})");
        }
    }

    internal unsafe JoltPose ReadPose(uint body)
    {
        lock (runtime.Gate)
        {
            CheckOpen();
            float* values = stackalloc float[7];
            Native.ReadPose(handle, body, values);
            return new(new(values[0], values[1], values[2]), new(values[3], values[4], values[5], values[6]));
        }
    }

    internal void Destroy()
    {
        Native.DestroyWorld(handle);
        handle = 0;
    }

    public void Dispose()
    {
        lock (runtime.Gate)
        {
            if (handle == 0) return;
            Destroy();
            runtime.Remove(this);
        }
    }
}

public sealed class JoltBody
{
    private readonly JoltWorld world;
    private readonly uint id;
    internal JoltBody(JoltWorld world, uint id) { this.world = world; this.id = id; }
    public JoltPose Pose => world.ReadPose(id);
}

internal static unsafe class Native
{
    private const string Library = "CascadedJoltNative";
    [DllImport(Library)] internal static extern nint CreateRuntime(nint api, nint scope);
    [DllImport(Library)] internal static extern void JoinRuntime(nint runtime);
    [DllImport(Library)] internal static extern void DestroyRuntime(nint runtime);
    [DllImport(Library)] internal static extern nint CreateWorld();
    [DllImport(Library)] internal static extern void DestroyWorld(nint world);
    [DllImport(Library)] internal static extern uint AddBox(nint world, float x, float y, float z,
        float hx, float hy, float hz, int moving);
    [DllImport(Library)] internal static extern int Step(nint runtime, nint world, float seconds);
    [DllImport(Library)] internal static extern void ReadPose(nint world, uint body, float* result);
}
