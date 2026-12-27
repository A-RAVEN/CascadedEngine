using System;
using System.Collections.Generic;
using System.Numerics;
using System.Text.Json;
using Cascaded.Math3D;
using Scripting.Managed.Scene;

namespace Cascaded.Samples.Mesh3D;

[SceneComponent("transform.parent")]
public struct TransformParent
{
    public const string ComponentId = "transform.parent";
    public string ParentId = string.Empty;
    public TransformParent() { }
}

internal static class SceneTransformHierarchy
{
    internal static string ReadParentId(Entity entity)
    {
        if (entity == null) return string.Empty;
        if (SceneComponentRegistry.Active?.Find(TransformParent.ComponentId) != null &&
            entity.TryGetComponent<TransformParent>(out var typed))
        {
            return TransformHierarchy3D.NormalizeParentId(typed.ParentId);
        }
        foreach (var component in entity.Components)
        {
            if (component.Id == TransformParent.ComponentId &&
                component.Data.ValueKind == JsonValueKind.Object &&
                component.Data.TryGetProperty(nameof(TransformParent.ParentId), out var prop) &&
                prop.ValueKind == JsonValueKind.String)
            {
                return TransformHierarchy3D.NormalizeParentId(prop.GetString());
            }
        }
        return string.Empty;
    }

    internal static List<TransformNodeInput> CollectInputs(Scene scene)
    {
        int count = scene?.Entities.Count ?? 0;
        var inputs = new List<TransformNodeInput>(count);
        if (scene == null) return inputs;
        foreach (var entity in scene.Entities)
        {
            if (entity == null) continue;
            var t = entity.Transform ?? Transform.Identity();
            inputs.Add(new TransformNodeInput(
                entity.Id,
                ReadParentId(entity),
                SceneView.Vector(t.Position),
                SceneView.Vector(t.Rotation),
                SceneView.Vector(t.Scale)));
        }
        return inputs;
    }

    internal static TransformHierarchyResult Solve(Scene scene) =>
        TransformHierarchy3D.Solve(CollectInputs(scene));

    internal static bool TryReparent(Scene scene, string entityId, string newParentId, bool keepWorldPose,
        out string error, SceneComponentRegistry registry = null)
    {
        error = null;
        if (scene == null)
        {
            error = "Scene is null.";
            return false;
        }
        var inputs = CollectInputs(scene);
        if (!TransformHierarchy3D.TryReparent(inputs, entityId, newParentId, keepWorldPose, out var result))
        {
            error = result.Error;
            return false;
        }
        var entity = scene.Entities.Find(e => e?.Id == entityId);
        if (entity == null)
        {
            error = $"Entity '{entityId}' not found.";
            return false;
        }
        var reg = registry ?? SceneComponentRegistry.Current;
        if (string.IsNullOrEmpty(result.NewParentId))
        {
            entity.RemoveComponent<TransformParent>(reg);
        }
        else if (entity.TryGetComponent<TransformParent>(out _, reg))
        {
            entity.SetComponent(new TransformParent { ParentId = result.NewParentId }, reg);
        }
        else
        {
            entity.AddComponent(new TransformParent { ParentId = result.NewParentId }, reg);
        }
        if (keepWorldPose)
        {
            entity.Transform ??= Transform.Identity();
            entity.Transform.Position = SceneView.ToFloat3(result.LocalPosition);
            entity.Transform.Rotation = SceneView.ToFloat3(result.LocalRotationRadians);
            entity.Transform.Scale = SceneView.ToFloat3(result.LocalScale);
        }
        return true;
    }
}
