using System;
using System.Numerics;
using System.Collections.Generic;
using Scripting.Managed;
using Scripting.Managed.Assets;
using Scripting.Managed.Scene;

namespace Cascaded.Samples.Mesh3D;

internal sealed class EditorSceneCamera
{
    private Vector3 center;
    private float yaw, pitch, distance = 2, radius = 1;
    private const float FieldOfView = 60;
    private Matrix4x4 Orientation => Matrix4x4.CreateRotationX(pitch) * Matrix4x4.CreateRotationY(yaw);

    internal float[] Capture() => new[] { center.X, center.Y, center.Z, yaw, pitch, distance, radius };
    internal void Restore(float[] values)
    {
        center = new(values[0], values[1], values[2]);
        (yaw, pitch, distance, radius) = (values[3], values[4], values[5], values[6]);
    }

    internal SceneView View()
    {
        var rotation = Orientation;
        var eye = center + Vector3.TransformNormal(Vector3.UnitZ * distance, rotation);
        return new(Matrix4x4.CreateLookAt(eye, center, Vector3.TransformNormal(Vector3.UnitY, rotation)),
            FieldOfView, MathF.Max(0.001f, MathF.Min(distance, radius) * 0.001f), distance + 100 * radius);
    }

    internal void Fit(Scene scene, float aspect)
    {
        var min = new Vector3(float.PositiveInfinity);
        var max = new Vector3(float.NegativeInfinity);
        var meshes = new Dictionary<string, float[]>(StringComparer.Ordinal);
        if (scene != null)
            foreach (var entity in scene.Entities)
            {
                if (entity.MeshRenderer is not MeshRenderer mesh) continue;
                var matrix = SceneView.Model(entity.Transform);
                var positions = mesh.Vertices;
                if (mesh.MeshPath != null && !meshes.TryGetValue(mesh.MeshPath, out positions))
                    meshes[mesh.MeshPath] = positions = AssetDatabase.Current.ReadMeshTriangles(mesh.MeshPath);
                for (int i = 0; i < positions.Length; i += mesh.MeshPath == null ? 3 : 6)
                {
                    var p = Vector3.Transform(new(positions[i], positions[i + 1], positions[i + 2]), matrix);
                    min = Vector3.Min(min, p);
                    max = Vector3.Max(max, p);
                }
            }
        yaw = pitch = 0;
        bool empty = !float.IsFinite(min.X);
        center = empty ? Vector3.Zero : (min + max) * 0.5f;
        var half = empty ? Vector3.One : (max - min) * 0.5f;
        radius = MathF.Max(half.Length(), 0.1f);
        distance = empty ? MathF.Sqrt(3) : half.Z + 1.25f * MathF.Max(0.1f, MathF.Max(half.Y, half.X / aspect)) / MathF.Tan(MathF.PI / 6);
    }

    internal void Navigate(ViewportPointer input, uint height)
    {
        if (height <= 0) return;
        yaw -= input.RightDragX * 0.007f;
        pitch = Math.Clamp(pitch - input.RightDragY * 0.007f, -1.55f, 1.55f);
        float units = 2 * distance * MathF.Tan(MathF.PI / 6) / height;
        center += Vector3.TransformNormal(new Vector3(-input.MiddleDragX, input.MiddleDragY, 0) * units, Orientation);
        distance = Math.Clamp(distance * MathF.Exp(-0.15f * input.Wheel), radius * 0.01f, radius * 1000);
    }
}
