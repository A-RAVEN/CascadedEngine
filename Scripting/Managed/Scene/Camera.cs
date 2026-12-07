using System;
using System.Numerics;
using Scripting.Generated.Bindings.GraphicsBackend;

namespace Scripting.Managed.Scene;

public sealed class Camera
{
    public float VerticalFovDegrees = 60f;
    public float NearClip = 0.05f;
    public float FarClip = 1000f;

    internal string InvalidField =>
        !(VerticalFovDegrees > 0 && VerticalFovDegrees < 180) ? "verticalFovDegrees" :
        !(NearClip > 0 && float.IsFinite(NearClip)) ? "nearClip" :
        !(FarClip > NearClip && float.IsFinite(FarClip)) ? "farClip" : null;
}

// System.Numerics uses row vectors. Transpose once when uploading to the row-major Slang matrix.
internal readonly record struct SceneView(Matrix4x4 View, float Fov, float Near, float Far)
{
    internal static SceneView Compatibility => new(Matrix4x4.Identity, 0, 0, 1);
    internal static Vector3 Vector(float3 value) => new(value.x, value.y, value.z);
    private static Matrix4x4 Pose(Transform t) =>
        Matrix4x4.CreateRotationX(t.Rotation.x) * Matrix4x4.CreateRotationY(t.Rotation.y) *
        Matrix4x4.CreateRotationZ(t.Rotation.z) * Matrix4x4.CreateTranslation(Vector(t.Position));
    internal static Matrix4x4 Model(Transform t) => Matrix4x4.CreateScale(Vector(t.Scale)) * Pose(t);

    internal static SceneView FromEntity(Scene scene, string id)
    {
        var entity = scene.Entities.Find(e => e?.Id == id);
        if (entity?.Camera is not Camera camera) throw new SceneRenderException($"Entity '{id}' has no Camera in this scene");
        if (camera.InvalidField is string field) throw new SceneRenderException($"Entity '{id}': invalid camera.{field}");
        if (entity.Transform == null || !Matrix4x4.Invert(Pose(entity.Transform), out var view))
            throw new SceneRenderException($"Entity '{id}': invalid camera Transform");
        return new(view, camera.VerticalFovDegrees, camera.NearClip, camera.FarClip);
    }

    internal Matrix4x4 ViewProjection(uint width, uint height) => Fov == 0 ? Matrix4x4.Identity :
        View * Matrix4x4.CreatePerspectiveFieldOfView(Fov * (MathF.PI / 180), (float)width / height, Near, Far);
}
