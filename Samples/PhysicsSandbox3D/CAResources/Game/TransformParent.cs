using System.Collections.Generic;
using System.Numerics;
using System.Text.Json;
using Cascaded.Math3D;
using Scripting.Managed.Scene;

namespace Cascaded.Samples.PhysicsSandbox3D;

[SceneComponent("transform.parent")]
public struct TransformParent
{
    public const string ComponentId = "transform.parent";
    public string ParentId = string.Empty;
    public TransformParent() { }
}

internal static class SceneTransformHierarchy
{
    private static Vector3 ToVec3(Scripting.Generated.Bindings.GraphicsBackend.float3 v) => new(v.x, v.y, v.z);

    internal static string ReadParentId(Entity entity)
    {
        if (entity == null) return string.Empty;
        foreach (var c in entity.Components)
        {
            if (c.Id == TransformParent.ComponentId &&
                c.Data.ValueKind == JsonValueKind.Object &&
                c.Data.TryGetProperty("ParentId", out var prop) &&
                prop.ValueKind == JsonValueKind.String)
            {
                return TransformHierarchy3D.NormalizeParentId(prop.GetString());
            }
        }
        return string.Empty;
    }

    internal static TransformHierarchyResult Solve(Scene scene)
    {
        if (scene == null || scene.Entities.Count == 0)
            return TransformHierarchy3D.Solve(System.Array.Empty<TransformNodeInput>());

        var nodes = new List<TransformNodeInput>(scene.Entities.Count);
        foreach (var entity in scene.Entities)
        {
            if (entity == null) continue;
            var t = entity.Transform ?? Transform.Identity();
            nodes.Add(new TransformNodeInput(
                entity.Id,
                ReadParentId(entity),
                ToVec3(t.Position),
                ToVec3(t.Rotation),
                ToVec3(t.Scale)));
        }
        return TransformHierarchy3D.Solve(nodes);
    }
}
