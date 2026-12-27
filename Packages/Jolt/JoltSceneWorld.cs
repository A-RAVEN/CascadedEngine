using System;
using System.Collections.Generic;
using System.Numerics;
using System.Text.Json;
using Cascaded.Math3D;
using Scripting.Managed;
using Scripting.Managed.Scene;

namespace Cascaded.Jolt;

public readonly record struct SceneQueryHit(
    string EntityId,
    uint BodyId,
    int ObjectLayer,
    float Fraction,
    float Distance,
    Vector3 WorldPoint,
    Vector3 WorldNormal);

public readonly record struct SceneOverlapHit(string EntityId, uint BodyId, int ObjectLayer);

/// <summary>
/// Play-copy scene physics bridge backed by JoltWorld.
/// Instantiates colliders/rigidbodies using 3D-05 world transforms, steps via 3D-10 FixedStepClock,
/// writes dynamic poses back exclusively to the bound play-copy Scene using 3D-01 Space3D conventions
/// (preserving original entity scale), and releases native bodies on Dispose / PlayLifetime finish.
/// </summary>
public sealed partial class JoltSceneWorld : IDisposable
{
    private const string ParentComponentId = "transform.parent";

    private sealed record BodyBinding(
        string EntityId,
        Entity Entity,
        JoltBody Body,
        BodyMotionType Motion,
        int ObjectLayer,
        Vector3 ScaledCenterOffset,
        bool HasParent);

    private readonly JoltWorld world;
    private readonly Scene playScene;
    private readonly Dictionary<string, BodyBinding> byEntity = new(StringComparer.Ordinal);
    private readonly Dictionary<uint, BodyBinding> byBodyId = new();
    private readonly List<string> diagnostics = new();
    private bool disposed;

    public JoltWorld World
    {
        get
        {
            ObjectDisposedException.ThrowIf(disposed, this);
            return world;
        }
    }

    public Scene Scene => playScene;
    public IReadOnlyList<string> Diagnostics => diagnostics;
    public int TrackedBodyCount => byEntity.Count;

    private JoltSceneWorld(JoltWorld world, Scene playScene)
    {
        this.world = world;
        this.playScene = playScene;
    }

    public static JoltSceneWorld Create(JoltRuntime runtime, Scene playScene, SceneComponentRegistry registry = null)
    {
        ArgumentNullException.ThrowIfNull(runtime);
        ArgumentNullException.ThrowIfNull(playScene);
        var joltWorld = runtime.CreateWorld();
        var sceneWorld = new JoltSceneWorld(joltWorld, playScene);
        try
        {
            sceneWorld.InstantiateScene(registry);
            return sceneWorld;
        }
        catch
        {
            sceneWorld.Dispose();
            throw;
        }
    }

    private static Vector3 ToVec3(Scripting.Generated.Bindings.GraphicsBackend.float3 v) => new(v.x, v.y, v.z);

    private static string ReadParentId(Entity entity)
    {
        if (entity == null) return string.Empty;
        foreach (var c in entity.Components)
        {
            if (c.Id == ParentComponentId &&
                c.Data.ValueKind == JsonValueKind.Object &&
                c.Data.TryGetProperty("ParentId", out var prop) &&
                prop.ValueKind == JsonValueKind.String)
            {
                return TransformHierarchy3D.NormalizeParentId(prop.GetString());
            }
        }
        return string.Empty;
    }

    private static TransformHierarchyResult SolveHierarchy(Scene scene)
    {
        var inputs = new List<TransformNodeInput>(scene.Entities.Count);
        foreach (var e in scene.Entities)
        {
            if (e == null) continue;
            var t = e.Transform ?? Transform.Identity();
            inputs.Add(new TransformNodeInput(
                e.Id,
                ReadParentId(e),
                ToVec3(t.Position),
                ToVec3(t.Rotation),
                ToVec3(t.Scale)));
        }
        return TransformHierarchy3D.Solve(inputs);
    }

    private static Vector3 ExtractWorldScaleLengths(Matrix4x4 worldMatrix) => new(
        new Vector3(worldMatrix.M11, worldMatrix.M12, worldMatrix.M13).Length(),
        new Vector3(worldMatrix.M21, worldMatrix.M22, worldMatrix.M23).Length(),
        new Vector3(worldMatrix.M31, worldMatrix.M32, worldMatrix.M33).Length());

    private void InstantiateScene(SceneComponentRegistry registry)
    {
        var reg = registry ?? SceneComponentRegistry.Active;
        var hierarchy = SolveHierarchy(playScene);
        foreach (var d in hierarchy.Diagnostics)
            diagnostics.Add(d.Message);

        foreach (var entity in playScene.Entities)
        {
            if (entity == null || string.IsNullOrEmpty(entity.Id)) continue;

            BoxCollider3D box = default;
            SphereCollider3D sphere = default;
            CapsuleCollider3D capsule = default;
            bool hasBox = reg != null && reg.Find(BoxCollider3D.ComponentId) != null && entity.TryGetComponent<BoxCollider3D>(out box, reg);
            bool hasSphere = !hasBox && reg != null && reg.Find(SphereCollider3D.ComponentId) != null && entity.TryGetComponent<SphereCollider3D>(out sphere, reg);
            bool hasCapsule = !hasBox && !hasSphere && reg != null && reg.Find(CapsuleCollider3D.ComponentId) != null && entity.TryGetComponent<CapsuleCollider3D>(out capsule, reg);
            if (!hasBox && !hasSphere && !hasCapsule) continue;

            var localTransform = entity.Transform ?? Transform.Identity();
            var localPos = ToVec3(localTransform.Position);
            var localRot = ToVec3(localTransform.Rotation);
            var localScale = ToVec3(localTransform.Scale);
            if (!Space3D.IsFinite(localPos) || !Space3D.IsFinite(localRot) || !Space3D.IsFinite(localScale))
            {
                diagnostics.Add($"Entity '{entity.Id}' has non-finite transform; skipped Jolt body instantiation.");
                continue;
            }

            string poseError = null;
            if (!hierarchy.TryGetWorldMatrix(entity.Id, out var worldMatrix) ||
                !TransformHierarchy3D.TryExtractWorldPose(worldMatrix, out var worldPose, out poseError))
            {
                diagnostics.Add($"Entity '{entity.Id}' world pose unavailable ({poseError ?? "missing"}); skipped Jolt body.");
                continue;
            }

            var worldScale = ExtractWorldScaleLengths(worldMatrix);
            if (!Space3D.IsFinite(worldScale) || worldScale.X <= 1e-6f || worldScale.Y <= 1e-6f || worldScale.Z <= 1e-6f)
            {
                diagnostics.Add($"Entity '{entity.Id}' has degenerate scale ({worldScale}); skipped Jolt body.");
                continue;
            }

            RigidBody3D rb = default;
            bool hasRb = reg != null && reg.Find(RigidBody3D.ComponentId) != null && entity.TryGetComponent<RigidBody3D>(out rb, reg);
            var motion = hasRb ? rb.Motion : BodyMotionType.Static;
            float mass = hasRb ? rb.Mass : 0f;
            float linDamp = hasRb ? rb.LinearDamping : 0.05f;
            float angDamp = hasRb ? rb.AngularDamping : 0.05f;
            float grav = hasRb ? rb.GravityFactor : 1.0f;
            bool allowSleep = !hasRb || rb.AllowSleeping;

            PhysicsShapeKind shapeKind;
            Vector3 dims;
            Vector3 localCenter;
            int requestedLayer;
            float friction;
            float restitution;

            if (hasBox)
            {
                shapeKind = PhysicsShapeKind.Box;
                dims = new Vector3(box.HalfExtents.X * worldScale.X, box.HalfExtents.Y * worldScale.Y, box.HalfExtents.Z * worldScale.Z);
                localCenter = box.Center;
                requestedLayer = box.Layer;
                friction = box.Friction;
                restitution = box.Restitution;
            }
            else if (hasSphere)
            {
                shapeKind = PhysicsShapeKind.Sphere;
                float maxScale = MathF.Max(worldScale.X, MathF.Max(worldScale.Y, worldScale.Z));
                dims = new Vector3(sphere.Radius * maxScale, 0f, 0f);
                localCenter = sphere.Center;
                requestedLayer = sphere.Layer;
                friction = sphere.Friction;
                restitution = sphere.Restitution;
            }
            else
            {
                shapeKind = PhysicsShapeKind.Capsule;
                float radialScale = MathF.Max(worldScale.X, worldScale.Z);
                dims = new Vector3(capsule.HalfHeight * worldScale.Y, capsule.Radius * radialScale, 0f);
                localCenter = capsule.Center;
                requestedLayer = capsule.Layer;
                friction = capsule.Friction;
                restitution = capsule.Restitution;
            }

            if (!Space3D.IsFinite(localCenter))
            {
                diagnostics.Add($"Entity '{entity.Id}' has non-finite collider center; skipped Jolt body.");
                continue;
            }
            var bodyPosition = Vector3.Transform(localCenter, worldMatrix);
            var scaledOffset = Vector3.Transform(bodyPosition - worldPose.Position, Quaternion.Inverse(worldPose.Rotation));
            int objectLayer = requestedLayer >= 0
                ? requestedLayer
                : (motion == BodyMotionType.Static ? PhysicsLayers.Static : PhysicsLayers.Dynamic);

            try
            {
                var spec = new BodyCreationSpec(
                    shapeKind,
                    bodyPosition,
                    worldPose.Rotation,
                    dims,
                    motion,
                    objectLayer,
                    mass,
                    friction,
                    restitution,
                    linDamp,
                    angDamp,
                    grav,
                    allowSleep);
                var body = world.AddBody(spec);
                var binding = new BodyBinding(entity.Id, entity, body, motion, objectLayer, scaledOffset,
                    !string.IsNullOrEmpty(ReadParentId(entity)));
                byEntity[entity.Id] = binding;
                byBodyId[body.Id] = binding;
            }
            catch (Exception ex)
            {
                diagnostics.Add($"Entity '{entity.Id}' collider/rigidbody rejected: {ex.Message}");
            }
        }

        world.OptimizeBroadPhase();
    }

    internal JoltBody RegisterExternalBody(Entity entity, BodyCreationSpec spec, Vector3 scaledCenterOffset)
    {
        ObjectDisposedException.ThrowIf(disposed, this);
        ArgumentNullException.ThrowIfNull(entity);
        if (byEntity.TryGetValue(entity.Id, out var existing))
            RemoveEntityBody(entity.Id);

        var body = world.AddBody(spec);
        int layer = spec.ObjectLayer >= 0
            ? spec.ObjectLayer
            : (spec.Motion == BodyMotionType.Static ? PhysicsLayers.Static : PhysicsLayers.Dynamic);
        var binding = new BodyBinding(entity.Id, entity, body, spec.Motion, layer, scaledCenterOffset,
            !string.IsNullOrEmpty(ReadParentId(entity)));
        byEntity[entity.Id] = binding;
        byBodyId[body.Id] = binding;
        return body;
    }

    public bool TryGetBody(string entityId, out JoltBody body)
    {
        ObjectDisposedException.ThrowIf(disposed, this);
        if (entityId != null && byEntity.TryGetValue(entityId, out var binding))
        {
            body = binding.Body;
            return true;
        }
        body = null;
        return false;
    }

    public bool TryGetEntityId(uint bodyId, out string entityId)
    {
        ObjectDisposedException.ThrowIf(disposed, this);
        if (byBodyId.TryGetValue(bodyId, out var binding))
        {
            entityId = binding.EntityId;
            return true;
        }
        entityId = null;
        return false;
    }

    public bool TryGetBodyMotion(uint bodyId, out BodyMotionType motion)
    {
        ObjectDisposedException.ThrowIf(disposed, this);
        if (byBodyId.TryGetValue(bodyId, out var binding))
        {
            motion = binding.Motion;
            return true;
        }
        motion = BodyMotionType.Static;
        return false;
    }

    public bool RemoveEntityBody(string entityId)
    {
        ObjectDisposedException.ThrowIf(disposed, this);
        if (entityId == null || !byEntity.Remove(entityId, out var binding)) return false;
        byBodyId.Remove(binding.Body.Id);
        return world.RemoveBody(binding.Body);
    }

    public void StepFixed(float fixedDeltaSeconds)
    {
        ObjectDisposedException.ThrowIf(disposed, this);
        world.Step(fixedDeltaSeconds);
        WriteBackDynamicPoses();
    }

    public FixedStepResult Step(FixedStepClock clock, double frameDeltaSeconds, Action<FixedStepContext> beforePhysicsStep = null, Action<FixedStepContext> afterPhysicsStep = null)
    {
        ObjectDisposedException.ThrowIf(disposed, this);
        ArgumentNullException.ThrowIfNull(clock);
        return clock.Advance(frameDeltaSeconds, step =>
        {
            beforePhysicsStep?.Invoke(step);
            StepFixed((float)step.FixedDeltaSeconds);
            afterPhysicsStep?.Invoke(step);
        });
    }

    public void WriteBackDynamicPoses()
    {
        ObjectDisposedException.ThrowIf(disposed, this);
        // Order dynamic bodies deterministically (roots before children) so dynamic-under-dynamic chains stay consistent.
        var dynamicBindings = new List<BodyBinding>();
        foreach (var b in byEntity.Values)
        {
            if (b.Motion == BodyMotionType.Dynamic)
                dynamicBindings.Add(b);
        }
        if (dynamicBindings.Count == 0) return;

        bool anyParented = false;
        foreach (var b in dynamicBindings)
        {
            if (b.HasParent) { anyParented = true; break; }
        }

        if (anyParented)
        {
            var parentMap = new Dictionary<string, string>(StringComparer.Ordinal);
            foreach (var e in playScene.Entities)
            {
                if (e != null && !string.IsNullOrEmpty(e.Id))
                    parentMap[e.Id] = ReadParentId(e);
            }
            int GetDepth(string id)
            {
                int depth = 0;
                var cur = id;
                var seen = new HashSet<string>(StringComparer.Ordinal);
                while (parentMap.TryGetValue(cur, out var p) && !string.IsNullOrEmpty(p) && seen.Add(p))
                {
                    ++depth;
                    cur = p;
                }
                return depth;
            }
            dynamicBindings.Sort((a, b) =>
            {
                int cmp = GetDepth(a.EntityId).CompareTo(GetDepth(b.EntityId));
                return cmp != 0 ? cmp : StringComparer.Ordinal.Compare(a.EntityId, b.EntityId);
            });
        }

        TransformHierarchyResult hierarchy = null;
        var updatedDynamicIds = new HashSet<string>(StringComparer.Ordinal);
        foreach (var binding in dynamicBindings)
        {
            var joltPose = binding.Body.Pose;
            var rot = Space3D.ValidateRotation(joltPose.Rotation, nameof(joltPose));
            var entityWorldPos = joltPose.Position - Vector3.Transform(binding.ScaledCenterOffset, rot);
            var worldRigidPose = new RigidPose3D(entityWorldPos, rot);

            RigidPose3D localPoseToWrite = worldRigidPose;
            if (binding.HasParent)
            {
                if (hierarchy == null || updatedDynamicIds.Count > 0)
                {
                    hierarchy = SolveHierarchy(playScene);
                    updatedDynamicIds.Clear();
                }
                if (hierarchy.TryGetParentWorldMatrix(binding.EntityId, out var parentWorld) &&
                    parentWorld != Matrix4x4.Identity)
                {
                    float det = parentWorld.GetDeterminant();
                    if (!float.IsFinite(det) || MathF.Abs(det) <= 1e-8f ||
                        !Matrix4x4.Invert(parentWorld, out var invParent) ||
                        !TransformHierarchy3D.IsFinite(invParent))
                    {
                        diagnostics.Add($"Entity '{binding.EntityId}' parent matrix is non-invertible; skipped pose writeback.");
                        continue;
                    }
                    var localWorld = worldRigidPose.ToMatrix() * invParent;
                    if (!TransformHierarchy3D.TryExtractWorldPose(localWorld, out localPoseToWrite, out var err))
                    {
                        diagnostics.Add($"Entity '{binding.EntityId}' local pose extraction failed ({err}); skipped writeback.");
                        continue;
                    }
                }
            }

            var t = binding.Entity.Transform ?? (binding.Entity.Transform = Transform.Identity());
            var pos = ToVec3(t.Position);
            var euler = ToVec3(t.Rotation);
            Space3D.ApplyRigidPose(localPoseToWrite, ref pos, ref euler);
            t.Position = SceneValues.Vec(pos.X, pos.Y, pos.Z);
            t.Rotation = SceneValues.Vec(euler.X, euler.Y, euler.Z);
            updatedDynamicIds.Add(binding.EntityId);
        }
    }

    private SceneQueryHit ToSceneHit(JoltQueryHit h) => new(
        byBodyId.TryGetValue(h.BodyId, out var binding) ? binding.EntityId : null,
        h.BodyId, h.ObjectLayer, h.Fraction, h.Distance, h.WorldPoint, h.WorldNormal);

    public bool Raycast(Vector3 origin, Vector3 direction, float maxDistance,
        out SceneQueryHit hit, uint layerMask = PhysicsLayers.AllMask, uint ignoreBodyId = uint.MaxValue)
    {
        ObjectDisposedException.ThrowIf(disposed, this);
        if (!world.Raycast(origin, direction, maxDistance, out var raw, layerMask, ignoreBodyId))
        {
            hit = default;
            return false;
        }
        hit = ToSceneHit(raw);
        return true;
    }

    public SceneQueryHit[] RaycastAll(Vector3 origin, Vector3 direction, float maxDistance,
        uint layerMask = PhysicsLayers.AllMask, uint ignoreBodyId = uint.MaxValue, int maxHits = 64)
    {
        ObjectDisposedException.ThrowIf(disposed, this);
        var raw = world.RaycastAll(origin, direction, maxDistance, layerMask, ignoreBodyId, maxHits);
        var hits = new SceneQueryHit[raw.Length];
        for (int i = 0; i < raw.Length; ++i)
            hits[i] = ToSceneHit(raw[i]);
        return hits;
    }

    public bool SweepSphere(Vector3 startPosition, float radius, Vector3 displacement,
        out SceneQueryHit hit, uint layerMask = PhysicsLayers.AllMask, uint ignoreBodyId = uint.MaxValue)
    {
        ObjectDisposedException.ThrowIf(disposed, this);
        if (!world.SweepSphere(startPosition, radius, displacement, out var raw, layerMask, ignoreBodyId))
        {
            hit = default;
            return false;
        }
        hit = ToSceneHit(raw);
        return true;
    }

    public bool SweepCapsule(Vector3 startPosition, Quaternion rotation, float halfHeight, float radius,
        Vector3 displacement, out SceneQueryHit hit, uint layerMask = PhysicsLayers.AllMask, uint ignoreBodyId = uint.MaxValue)
    {
        ObjectDisposedException.ThrowIf(disposed, this);
        if (!world.SweepCapsule(startPosition, rotation, halfHeight, radius, displacement, out var raw, layerMask, ignoreBodyId))
        {
            hit = default;
            return false;
        }
        hit = ToSceneHit(raw);
        return true;
    }

    public bool SweepBox(Vector3 startPosition, Quaternion rotation, Vector3 halfExtents,
        Vector3 displacement, out SceneQueryHit hit, uint layerMask = PhysicsLayers.AllMask, uint ignoreBodyId = uint.MaxValue)
    {
        ObjectDisposedException.ThrowIf(disposed, this);
        if (!world.SweepBox(startPosition, rotation, halfExtents, displacement, out var raw, layerMask, ignoreBodyId))
        {
            hit = default;
            return false;
        }
        hit = ToSceneHit(raw);
        return true;
    }

    public SceneOverlapHit[] OverlapSphere(Vector3 center, float radius,
        uint layerMask = PhysicsLayers.AllMask, uint ignoreBodyId = uint.MaxValue, int maxHits = 64)
    {
        ObjectDisposedException.ThrowIf(disposed, this);
        var raw = world.OverlapSphere(center, radius, layerMask, ignoreBodyId, maxHits);
        var hits = new SceneOverlapHit[raw.Length];
        for (int i = 0; i < raw.Length; ++i)
            hits[i] = new SceneOverlapHit(
                byBodyId.TryGetValue(raw[i].BodyId, out var binding) ? binding.EntityId : null,
                raw[i].BodyId, raw[i].ObjectLayer);
        return hits;
    }

    public void Dispose()
    {
        if (disposed) return;
        disposed = true;
        byEntity.Clear();
        byBodyId.Clear();
        world.Dispose();
    }
}
