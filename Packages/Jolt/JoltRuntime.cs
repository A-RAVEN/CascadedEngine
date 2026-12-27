using System;
using System.Collections.Generic;
using System.Numerics;
using System.Runtime.InteropServices;
using Cascaded.Math3D;
using Scripting.Managed;

namespace Cascaded.Jolt;

public static class PhysicsLayers
{
    public const int Static = 0;
    public const int Dynamic = 1;
    public const int Character = 2;
    public const int Trigger = 3;
    public const int MaxLayers = 16;
    public const uint AllMask = 0xFFFFu;

    public static uint Mask(int layer) =>
        (layer >= 0 && layer < MaxLayers) ? (1u << layer) : 0u;
}

public enum PhysicsShapeKind
{
    Box = 0,
    Sphere = 1,
    Capsule = 2
}

public enum BodyMotionType
{
    Static = 0,
    Kinematic = 1,
    Dynamic = 2
}

public readonly record struct BodyCreationSpec(
    PhysicsShapeKind Shape,
    Vector3 Position,
    Quaternion Rotation,
    Vector3 Dimensions,
    BodyMotionType Motion = BodyMotionType.Dynamic,
    int ObjectLayer = -1,
    float Mass = 0f,
    float Friction = 0.5f,
    float Restitution = 0.0f,
    float LinearDamping = 0.05f,
    float AngularDamping = 0.05f,
    float GravityFactor = 1.0f,
    bool AllowSleeping = true,
    ulong UserData = 0);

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

public readonly record struct JoltQueryHit(
    uint BodyId,
    int ObjectLayer,
    float Fraction,
    float Distance,
    Vector3 WorldPoint,
    Vector3 WorldNormal);

public readonly record struct JoltOverlapHit(uint BodyId, int ObjectLayer);

public sealed class JoltWorld : IDisposable
{
    private readonly JoltRuntime runtime;
    internal nint Handle { get; private set; }
    internal JoltRuntime Runtime => runtime;

    internal JoltWorld(JoltRuntime runtime)
    {
        this.runtime = runtime;
        Handle = Native.CreateWorld();
        if (Handle == 0) throw new InvalidOperationException("Jolt world creation failed");
    }

    internal void CheckOpen()
    {
        runtime.CheckOpen();
        ObjectDisposedException.ThrowIf(Handle == 0, this);
    }

    public uint BodyCount
    {
        get
        {
            lock (runtime.Gate)
            {
                CheckOpen();
                return Native.GetBodyCount(Handle);
            }
        }
    }

    public JoltBody AddBox(Vector3 position, Vector3 halfExtent, bool dynamicBody)
    {
        if (!Space3D.IsFinite(position)) throw new ArgumentOutOfRangeException(nameof(position));
        if (!Space3D.IsFinite(halfExtent) || halfExtent.X <= 0 || halfExtent.Y <= 0 || halfExtent.Z <= 0)
            throw new ArgumentOutOfRangeException(nameof(halfExtent));
        lock (runtime.Gate)
        {
            CheckOpen();
            uint id = Native.AddBox(Handle, position.X, position.Y, position.Z,
                halfExtent.X, halfExtent.Y, halfExtent.Z, dynamicBody ? 1 : 0);
            if (id == uint.MaxValue) throw new InvalidOperationException("Jolt body creation failed");
            return new JoltBody(this, id);
        }
    }

    public unsafe JoltBody AddBody(BodyCreationSpec spec)
    {
        var pos = Space3D.ValidateFinite(spec.Position, nameof(spec.Position));
        var rot = Space3D.ValidateRotation(spec.Rotation, nameof(spec.Rotation));
        var dims = Space3D.ValidateFinite(spec.Dimensions, nameof(spec.Dimensions));
        if (spec.Shape == PhysicsShapeKind.Box && (dims.X <= 0f || dims.Y <= 0f || dims.Z <= 0f))
            throw new ArgumentOutOfRangeException(nameof(spec.Dimensions), "Box half-extents must be positive.");
        if (spec.Shape == PhysicsShapeKind.Sphere && dims.X <= 0f)
            throw new ArgumentOutOfRangeException(nameof(spec.Dimensions), "Sphere radius must be positive.");
        if (spec.Shape == PhysicsShapeKind.Capsule && (dims.X < 0f || dims.Y <= 0f))
            throw new ArgumentOutOfRangeException(nameof(spec.Dimensions), "Capsule requires halfHeight >= 0 and radius > 0.");
        if (!float.IsFinite(spec.Mass) || spec.Mass < 0f ||
            !float.IsFinite(spec.Friction) || spec.Friction < 0f ||
            !float.IsFinite(spec.Restitution) || spec.Restitution < 0f ||
            !float.IsFinite(spec.LinearDamping) || spec.LinearDamping < 0f ||
            !float.IsFinite(spec.AngularDamping) || spec.AngularDamping < 0f ||
            !float.IsFinite(spec.GravityFactor))
            throw new ArgumentOutOfRangeException(nameof(spec), "Invalid physics material or damping parameter.");

        int layer = spec.ObjectLayer >= 0
            ? spec.ObjectLayer
            : (spec.Motion == BodyMotionType.Static ? PhysicsLayers.Static : PhysicsLayers.Dynamic);
        if (layer < 0 || layer >= PhysicsLayers.MaxLayers)
            throw new ArgumentOutOfRangeException(nameof(spec.ObjectLayer), layer, "ObjectLayer must be in [0, 15].");

        var nativeDesc = new Native.BodyCreateDesc
        {
            ShapeType = (uint)spec.Shape,
            MotionType = (uint)spec.Motion,
            ObjectLayer = (uint)layer,
            AllowSleeping = spec.AllowSleeping ? 1u : 0u,
            PosX = pos.X, PosY = pos.Y, PosZ = pos.Z,
            RotX = rot.X, RotY = rot.Y, RotZ = rot.Z, RotW = rot.W,
            DimX = dims.X, DimY = dims.Y, DimZ = dims.Z,
            Mass = spec.Mass,
            Friction = spec.Friction,
            Restitution = spec.Restitution,
            LinearDamping = spec.LinearDamping,
            AngularDamping = spec.AngularDamping,
            GravityFactor = spec.GravityFactor,
            UserData = spec.UserData
        };

        lock (runtime.Gate)
        {
            CheckOpen();
            uint id = Native.AddBody(Handle, &nativeDesc);
            if (id == uint.MaxValue) throw new InvalidOperationException("Jolt body creation failed");
            return new JoltBody(this, id);
        }
    }

    public bool RemoveBody(JoltBody body) => body != null && RemoveBody(body.Id);

    public bool RemoveBody(uint bodyId)
    {
        if (bodyId == uint.MaxValue) return false;
        lock (runtime.Gate)
        {
            CheckOpen();
            return Native.RemoveBody(Handle, bodyId) != 0;
        }
    }

    public void OptimizeBroadPhase()
    {
        lock (runtime.Gate)
        {
            CheckOpen();
            Native.OptimizeBroadPhase(Handle);
        }
    }

    public void Step(float seconds)
    {
        if (!float.IsFinite(seconds) || seconds <= 0) throw new ArgumentOutOfRangeException(nameof(seconds));
        lock (runtime.Gate)
        {
            CheckOpen();
            int result = Native.Step(runtime.Handle, Handle, seconds);
            if (result != 0) throw new InvalidOperationException($"Jolt update failed ({result})");
        }
    }

    public bool SetPose(uint bodyId, Vector3 position, Quaternion rotation, bool activate = true)
    {
        var pos = Space3D.ValidateFinite(position, nameof(position));
        var rot = Space3D.ValidateRotation(rotation, nameof(rotation));
        lock (runtime.Gate)
        {
            CheckOpen();
            return Native.SetBodyPose(Handle, bodyId, pos.X, pos.Y, pos.Z, rot.X, rot.Y, rot.Z, rot.W, activate ? 1 : 0) != 0;
        }
    }

    public bool SetLinearVelocity(uint bodyId, Vector3 velocity)
    {
        var vel = Space3D.ValidateFinite(velocity, nameof(velocity));
        lock (runtime.Gate)
        {
            CheckOpen();
            return Native.SetLinearVelocity(Handle, bodyId, vel.X, vel.Y, vel.Z) != 0;
        }
    }

    public unsafe Vector3 GetLinearVelocity(uint bodyId)
    {
        lock (runtime.Gate)
        {
            CheckOpen();
            float* v = stackalloc float[3];
            if (Native.GetLinearVelocity(Handle, bodyId, v) == 0)
                return Vector3.Zero;
            return new Vector3(v[0], v[1], v[2]);
        }
    }

    public bool AddImpulse(uint bodyId, Vector3 impulse)
    {
        var imp = Space3D.ValidateFinite(impulse, nameof(impulse));
        lock (runtime.Gate)
        {
            CheckOpen();
            return Native.AddImpulse(Handle, bodyId, imp.X, imp.Y, imp.Z) != 0;
        }
    }

    public bool AddImpulseAtPosition(uint bodyId, Vector3 impulse, Vector3 worldPosition)
    {
        var imp = Space3D.ValidateFinite(impulse, nameof(impulse));
        var pos = Space3D.ValidateFinite(worldPosition, nameof(worldPosition));
        lock (runtime.Gate)
        {
            CheckOpen();
            return Native.AddImpulseAtPosition(Handle, bodyId, imp.X, imp.Y, imp.Z, pos.X, pos.Y, pos.Z) != 0;
        }
    }

    public bool IsBodyActive(uint bodyId)
    {
        lock (runtime.Gate)
        {
            CheckOpen();
            return Native.IsBodyActive(Handle, bodyId) != 0;
        }
    }

    internal unsafe JoltPose ReadPose(uint body)
    {
        lock (runtime.Gate)
        {
            CheckOpen();
            float* values = stackalloc float[7];
            Native.ReadPose(Handle, body, values);
            return new(new(values[0], values[1], values[2]), new(values[3], values[4], values[5], values[6]));
        }
    }

    private static JoltQueryHit ConvertHit(Native.QueryHit raw) => new(
        raw.BodyId,
        (int)raw.ObjectLayer,
        raw.Fraction,
        raw.Distance,
        new Vector3(raw.PointX, raw.PointY, raw.PointZ),
        new Vector3(raw.NormalX, raw.NormalY, raw.NormalZ));

    private static Vector3 ValidateDirection(Vector3 dir, string paramName)
    {
        Space3D.ValidateFinite(dir, paramName);
        if (dir.LengthSquared() < 1e-12f)
            throw new ArgumentOutOfRangeException(paramName, dir, "Direction or displacement must be non-zero.");
        return dir;
    }

    public unsafe bool Raycast(Vector3 origin, Vector3 direction, float maxDistance,
        out JoltQueryHit hit, uint layerMask = PhysicsLayers.AllMask, uint ignoreBodyId = uint.MaxValue)
    {
        Space3D.ValidateFinite(origin, nameof(origin));
        ValidateDirection(direction, nameof(direction));
        if (!float.IsFinite(maxDistance) || maxDistance <= 0f)
            throw new ArgumentOutOfRangeException(nameof(maxDistance), maxDistance, "maxDistance must be positive and finite.");
        hit = default;
        lock (runtime.Gate)
        {
            CheckOpen();
            Native.QueryHit raw;
            if (Native.Raycast(Handle, origin.X, origin.Y, origin.Z, direction.X, direction.Y, direction.Z,
                maxDistance, layerMask, ignoreBodyId, &raw) == 0)
                return false;
            hit = ConvertHit(raw);
            return true;
        }
    }

    public unsafe JoltQueryHit[] RaycastAll(Vector3 origin, Vector3 direction, float maxDistance,
        uint layerMask = PhysicsLayers.AllMask, uint ignoreBodyId = uint.MaxValue, int maxHits = 64)
    {
        Space3D.ValidateFinite(origin, nameof(origin));
        ValidateDirection(direction, nameof(direction));
        if (!float.IsFinite(maxDistance) || maxDistance <= 0f)
            throw new ArgumentOutOfRangeException(nameof(maxDistance), maxDistance, "maxDistance must be positive and finite.");
        if (maxHits < 1) throw new ArgumentOutOfRangeException(nameof(maxHits));
        var buffer = new Native.QueryHit[maxHits];
        uint count;
        lock (runtime.Gate)
        {
            CheckOpen();
            fixed (Native.QueryHit* ptr = buffer)
            {
                count = Native.RaycastAll(Handle, origin.X, origin.Y, origin.Z, direction.X, direction.Y, direction.Z,
                    maxDistance, layerMask, ignoreBodyId, ptr, (uint)maxHits);
            }
        }
        var results = new JoltQueryHit[count];
        for (int i = 0; i < count; ++i)
            results[i] = ConvertHit(buffer[i]);
        return results;
    }

    public unsafe bool SweepSphere(Vector3 startPosition, float radius, Vector3 displacement,
        out JoltQueryHit hit, uint layerMask = PhysicsLayers.AllMask, uint ignoreBodyId = uint.MaxValue)
    {
        Space3D.ValidateFinite(startPosition, nameof(startPosition));
        if (!float.IsFinite(radius) || radius <= 0f)
            throw new ArgumentOutOfRangeException(nameof(radius), radius, "Radius must be positive and finite.");
        ValidateDirection(displacement, nameof(displacement));
        hit = default;
        lock (runtime.Gate)
        {
            CheckOpen();
            Native.QueryHit raw;
            if (Native.SweepSphere(Handle, startPosition.X, startPosition.Y, startPosition.Z, radius,
                displacement.X, displacement.Y, displacement.Z, layerMask, ignoreBodyId, &raw) == 0)
                return false;
            hit = ConvertHit(raw);
            return true;
        }
    }

    public unsafe bool SweepCapsule(Vector3 startPosition, Quaternion rotation, float halfHeight, float radius,
        Vector3 displacement, out JoltQueryHit hit, uint layerMask = PhysicsLayers.AllMask, uint ignoreBodyId = uint.MaxValue)
    {
        Space3D.ValidateFinite(startPosition, nameof(startPosition));
        var rot = Space3D.ValidateRotation(rotation, nameof(rotation));
        if (!float.IsFinite(halfHeight) || halfHeight < 0f)
            throw new ArgumentOutOfRangeException(nameof(halfHeight), halfHeight, "HalfHeight must be non-negative and finite.");
        if (!float.IsFinite(radius) || radius <= 0f)
            throw new ArgumentOutOfRangeException(nameof(radius), radius, "Radius must be positive and finite.");
        ValidateDirection(displacement, nameof(displacement));
        hit = default;
        lock (runtime.Gate)
        {
            CheckOpen();
            Native.QueryHit raw;
            if (Native.SweepCapsule(Handle, startPosition.X, startPosition.Y, startPosition.Z,
                rot.X, rot.Y, rot.Z, rot.W, halfHeight, radius,
                displacement.X, displacement.Y, displacement.Z, layerMask, ignoreBodyId, &raw) == 0)
                return false;
            hit = ConvertHit(raw);
            return true;
        }
    }

    public unsafe bool SweepBox(Vector3 startPosition, Quaternion rotation, Vector3 halfExtents,
        Vector3 displacement, out JoltQueryHit hit, uint layerMask = PhysicsLayers.AllMask, uint ignoreBodyId = uint.MaxValue)
    {
        Space3D.ValidateFinite(startPosition, nameof(startPosition));
        var rot = Space3D.ValidateRotation(rotation, nameof(rotation));
        Space3D.ValidateFinite(halfExtents, nameof(halfExtents));
        if (halfExtents.X <= 0f || halfExtents.Y <= 0f || halfExtents.Z <= 0f)
            throw new ArgumentOutOfRangeException(nameof(halfExtents), halfExtents, "Box half-extents must be positive.");
        ValidateDirection(displacement, nameof(displacement));
        hit = default;
        lock (runtime.Gate)
        {
            CheckOpen();
            Native.QueryHit raw;
            if (Native.SweepBox(Handle, startPosition.X, startPosition.Y, startPosition.Z,
                rot.X, rot.Y, rot.Z, rot.W, halfExtents.X, halfExtents.Y, halfExtents.Z,
                displacement.X, displacement.Y, displacement.Z, layerMask, ignoreBodyId, &raw) == 0)
                return false;
            hit = ConvertHit(raw);
            return true;
        }
    }

    public unsafe JoltOverlapHit[] OverlapSphere(Vector3 center, float radius,
        uint layerMask = PhysicsLayers.AllMask, uint ignoreBodyId = uint.MaxValue, int maxHits = 64)
    {
        Space3D.ValidateFinite(center, nameof(center));
        if (!float.IsFinite(radius) || radius <= 0f)
            throw new ArgumentOutOfRangeException(nameof(radius), radius, "Radius must be positive and finite.");
        if (maxHits < 1) throw new ArgumentOutOfRangeException(nameof(maxHits));
        var buffer = new Native.OverlapHit[maxHits];
        uint count;
        lock (runtime.Gate)
        {
            CheckOpen();
            fixed (Native.OverlapHit* ptr = buffer)
            {
                count = Native.OverlapSphere(Handle, center.X, center.Y, center.Z, radius,
                    layerMask, ignoreBodyId, ptr, (uint)maxHits);
            }
        }
        var results = new JoltOverlapHit[count];
        for (int i = 0; i < count; ++i)
            results[i] = new JoltOverlapHit(buffer[i].BodyId, (int)buffer[i].ObjectLayer);
        return results;
    }

    internal void Destroy()
    {
        if (Handle == 0) return;
        Native.DestroyWorld(Handle);
        Handle = 0;
    }

    public void Dispose()
    {
        lock (runtime.Gate)
        {
            if (Handle == 0) return;
            Destroy();
            runtime.Remove(this);
        }
    }
}

public sealed class JoltBody
{
    private readonly JoltWorld world;
    public uint Id { get; }
    internal JoltBody(JoltWorld world, uint id) { this.world = world; Id = id; }
    public JoltPose Pose => world.ReadPose(Id);
    public Vector3 LinearVelocity
    {
        get => world.GetLinearVelocity(Id);
        set => world.SetLinearVelocity(Id, value);
    }
    public bool IsActive => world.IsBodyActive(Id);
    public bool SetPose(Vector3 position, Quaternion rotation, bool activate = true) =>
        world.SetPose(Id, position, rotation, activate);
    public bool AddImpulse(Vector3 impulse) => world.AddImpulse(Id, impulse);
    public bool AddImpulseAtPosition(Vector3 impulse, Vector3 worldPosition) =>
        world.AddImpulseAtPosition(Id, impulse, worldPosition);
}

internal static unsafe class Native
{
    private const string Library = "CascadedJoltNative";

    [StructLayout(LayoutKind.Sequential)]
    internal struct BodyCreateDesc
    {
        public uint ShapeType;
        public uint MotionType;
        public uint ObjectLayer;
        public uint AllowSleeping;
        public float PosX, PosY, PosZ;
        public float RotX, RotY, RotZ, RotW;
        public float DimX, DimY, DimZ;
        public float Mass;
        public float Friction;
        public float Restitution;
        public float LinearDamping;
        public float AngularDamping;
        public float GravityFactor;
        public ulong UserData;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct QueryHit
    {
        public uint BodyId;
        public uint ObjectLayer;
        public float Fraction;
        public float Distance;
        public float PointX, PointY, PointZ;
        public float NormalX, NormalY, NormalZ;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct OverlapHit
    {
        public uint BodyId;
        public uint ObjectLayer;
    }

    [DllImport(Library)] internal static extern nint CreateRuntime(nint api, nint scope);
    [DllImport(Library)] internal static extern void JoinRuntime(nint runtime);
    [DllImport(Library)] internal static extern void DestroyRuntime(nint runtime);
    [DllImport(Library)] internal static extern nint CreateWorld();
    [DllImport(Library)] internal static extern void DestroyWorld(nint world);
    [DllImport(Library)] internal static extern uint AddBox(nint world, float x, float y, float z,
        float hx, float hy, float hz, int moving);
    [DllImport(Library)] internal static extern uint AddBody(nint world, BodyCreateDesc* desc);
    [DllImport(Library)] internal static extern int RemoveBody(nint world, uint body);
    [DllImport(Library)] internal static extern int SetBodyPose(nint world, uint body,
        float px, float py, float pz, float rx, float ry, float rz, float rw, int activate);
    [DllImport(Library)] internal static extern int SetLinearVelocity(nint world, uint body, float vx, float vy, float vz);
    [DllImport(Library)] internal static extern int GetLinearVelocity(nint world, uint body, float* out3);
    [DllImport(Library)] internal static extern int AddImpulse(nint world, uint body, float ix, float iy, float iz);
    [DllImport(Library)] internal static extern int AddImpulseAtPosition(nint world, uint body,
        float ix, float iy, float iz, float px, float py, float pz);
    [DllImport(Library)] internal static extern int IsBodyActive(nint world, uint body);
    [DllImport(Library)] internal static extern uint GetBodyCount(nint world);
    [DllImport(Library)] internal static extern void OptimizeBroadPhase(nint world);
    [DllImport(Library)] internal static extern int Step(nint runtime, nint world, float seconds);
    [DllImport(Library)] internal static extern void ReadPose(nint world, uint body, float* result);
    [DllImport(Library)] internal static extern int Raycast(nint world,
        float ox, float oy, float oz, float dx, float dy, float dz, float maxDistance,
        uint layerMask, uint ignoreBodyId, QueryHit* outHit);
    [DllImport(Library)] internal static extern uint RaycastAll(nint world,
        float ox, float oy, float oz, float dx, float dy, float dz, float maxDistance,
        uint layerMask, uint ignoreBodyId, QueryHit* outHits, uint maxHits);
    [DllImport(Library)] internal static extern int SweepSphere(nint world,
        float px, float py, float pz, float radius,
        float dispX, float dispY, float dispZ,
        uint layerMask, uint ignoreBodyId, QueryHit* outHit);
    [DllImport(Library)] internal static extern int SweepCapsule(nint world,
        float px, float py, float pz, float rx, float ry, float rz, float rw,
        float halfHeight, float radius,
        float dispX, float dispY, float dispZ,
        uint layerMask, uint ignoreBodyId, QueryHit* outHit);
    [DllImport(Library)] internal static extern int SweepBox(nint world,
        float px, float py, float pz, float rx, float ry, float rz, float rw,
        float hx, float hy, float hz,
        float dispX, float dispY, float dispZ,
        uint layerMask, uint ignoreBodyId, QueryHit* outHit);
    [DllImport(Library)] internal static extern uint OverlapSphere(nint world,
        float cx, float cy, float cz, float radius,
        uint layerMask, uint ignoreBodyId, OverlapHit* outHits, uint maxHits);
}
