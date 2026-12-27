using System;
using System.Numerics;
using Cascaded.Math3D;
using Scripting.Generated.Bindings.GraphicsBackend;
using Scripting.Managed.Scene;

namespace Cascaded.Samples.Mesh3D;

// System.Numerics uses row vectors. Transpose once when uploading to the row-major Slang matrix.
internal readonly record struct SceneView(Matrix4x4 View, float Fov, float Near, float Far)
{
    internal static SceneView Compatibility => new(Matrix4x4.Identity, 0, 0, 1);
    internal static Vector3 Vector(float3 value) => new(value.x, value.y, value.z);
    internal static float3 ToFloat3(Vector3 value) => SceneValues.Vec(value.X, value.Y, value.Z);
    internal static RigidPose3D ToRigidPose(Transform t) =>
        RigidPose3D.FromEulerXyz(Vector(t.Position), Vector(t.Rotation));
    internal static void ApplyPose(Transform t, RigidPose3D pose)
    {
        var pos = Vector(t.Position);
        var rot = Vector(t.Rotation);
        Space3D.ApplyRigidPose(pose, ref pos, ref rot);
        t.Position = ToFloat3(pos);
        t.Rotation = ToFloat3(rot);
    }
    internal static Matrix4x4 Pose(Transform t) => Space3D.CreatePoseMatrix(Vector(t.Position), Vector(t.Rotation));
    internal static Matrix4x4 Model(Transform t) =>
        Space3D.CreateModelMatrix(Vector(t.Position), Vector(t.Rotation), Vector(t.Scale));

    internal static SceneView FromEntity(Scene scene, string id, TransformHierarchyResult hierarchy = null)
    {
        var entity = scene.Entities.Find(e => e?.Id == id);
        if (entity?.Camera is not Camera camera) throw new SceneRenderException($"Entity '{id}' has no Camera in this scene");
        if (camera.InvalidField is string field) throw new SceneRenderException($"Entity '{id}': invalid camera.{field}");
        if (entity.Transform == null) throw new SceneRenderException($"Entity '{id}': invalid camera Transform");
        try
        {
            // Camera view strictly uses scale-free rigid pose inverse; if parented, compose with its solved
            // acyclic parent world transform (never double-applying the camera or leaking camera scale on cycles).
            Matrix4x4 view;
            if (hierarchy != null && hierarchy.TryGetParentWorldMatrix(entity.Id, out var parentWorld) &&
                parentWorld != Matrix4x4.Identity)
            {
                var worldCamera = Pose(entity.Transform) * parentWorld;
                if (!TransformHierarchy3D.TryExtractWorldPose(worldCamera, out var worldPose, out var poseError))
                    throw new InvalidOperationException(poseError);
                view = CameraProjection3D.CreateViewMatrix(worldPose);
            }
            else
            {
                view = CameraProjection3D.CreateViewMatrix(Vector(entity.Transform.Position), Vector(entity.Transform.Rotation));
            }
            return new(view, camera.VerticalFovDegrees, camera.NearClip, camera.FarClip);
        }
        catch (Exception ex) when (ex is ArgumentException or InvalidOperationException)
        {
            throw new SceneRenderException($"Entity '{id}': invalid camera Transform ({ex.Message})");
        }
    }

    internal Matrix4x4 ViewProjection(uint width, uint height) => Fov == 0 ? Matrix4x4.Identity :
        CameraProjection3D.CreateViewProjection(View, Fov, width, height, Near, Far);
}
