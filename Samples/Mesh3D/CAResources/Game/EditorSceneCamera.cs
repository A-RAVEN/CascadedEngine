using System;
using System.Collections.Generic;
using System.Numerics;
using Cascaded.Math3D;
using Scripting.Managed;
using Scripting.Managed.Assets;
using Scripting.Managed.Scene;

namespace Cascaded.Samples.Mesh3D;

internal sealed class EditorSceneCamera
{
    private readonly SceneViewCamera3D controller = new();

    internal byte[] Save(int generation) => controller.SaveState(generation);
    internal bool Restore(byte[] bytes, out int generation) => controller.RestoreState(bytes, out generation);

    internal SceneView View() =>
        new(controller.ViewMatrix(), controller.FieldOfViewDegrees, controller.NearClip, controller.FarClip);
    internal Vector3 Eye => controller.Eye;

    private static Bounds3D ComputeEntityBounds(Entity entity, TransformHierarchyResult hierarchy, Dictionary<string, float[]> meshCache)
    {
        var matrix = hierarchy != null && hierarchy.TryGetWorldMatrix(entity.Id, out var world)
            ? world
            : SceneView.Model(entity.Transform ?? Transform.Identity());
        if (entity.MeshRenderer is MeshRenderer mesh)
        {
            var positions = mesh.Vertices;
            if (mesh.MeshPath != null && !meshCache.TryGetValue(mesh.MeshPath, out positions))
                meshCache[mesh.MeshPath] = positions = AssetDatabase.Current.ReadMeshTriangles(mesh.MeshPath);
            var bounds = Bounds3D.Empty;
            int stride = mesh.MeshPath == null ? 3 : 6;
            for (int i = 0; i + 2 < positions.Length; i += stride)
                bounds = bounds.Encapsulate(Vector3.Transform(new Vector3(positions[i], positions[i + 1], positions[i + 2]), matrix));
            if (bounds.IsValid) return bounds;
        }
        var worldPos = Vector3.Transform(Vector3.Zero, matrix);
        return Bounds3D.FromCenterHalfExtents(worldPos, new Vector3(0.5f));
    }

    private static Bounds3D ComputeSceneBounds(Scene scene, TransformHierarchyResult hierarchy)
    {
        var bounds = Bounds3D.Empty;
        if (scene == null) return bounds;
        var meshes = new Dictionary<string, float[]>(StringComparer.Ordinal);
        foreach (var entity in scene.Entities)
        {
            if (entity?.MeshRenderer == null) continue;
            bounds = bounds.Encapsulate(ComputeEntityBounds(entity, hierarchy, meshes));
        }
        return bounds;
    }

    internal void Fit(Scene scene, TransformHierarchyResult hierarchy, float aspect) =>
        controller.Frame(ComputeSceneBounds(scene, hierarchy), aspect, resetOrientation: true);

    internal void FrameSelected(Scene scene, TransformHierarchyResult hierarchy, string selectedEntityId, float aspect)
    {
        if (scene != null && !string.IsNullOrEmpty(selectedEntityId))
        {
            var entity = scene.Entities.Find(e => e?.Id == selectedEntityId);
            if (entity != null)
            {
                var meshes = new Dictionary<string, float[]>(StringComparer.Ordinal);
                controller.Frame(ComputeEntityBounds(entity, hierarchy, meshes), aspect, resetOrientation: false);
                return;
            }
        }
        controller.Frame(ComputeSceneBounds(scene, hierarchy), aspect, resetOrientation: false);
    }

    internal void Navigate(ViewportNavigation nav, Scene scene, TransformHierarchyResult hierarchy,
        string selectedEntityId, uint width, uint height)
    {
        if (height == 0) return;
        if (nav.FrameSelectedPressed && width > 0)
            FrameSelected(scene, hierarchy, selectedEntityId, (float)width / height);
        controller.Navigate(new CameraNavigationInput(
            nav.RightDragX, nav.RightDragY,
            nav.AltLeftDragX, nav.AltLeftDragY,
            nav.MiddleDragX, nav.MiddleDragY,
            nav.Wheel,
            nav.MoveRight, nav.MoveUp, nav.MoveForward,
            nav.DeltaSeconds,
            nav.RightHeld,
            nav.FastModifier,
            nav.SlowModifier,
            nav.FrameSelectedPressed,
            nav.CameraSpeed), height);
    }
}
