using System;
using System.Collections.Generic;
using System.Linq;
using System.Numerics;
using Scripting.Generated.Bindings.ResourceManagement;
using Scripting.Managed.Assets;
using Scripting.Managed.Scene;
using Handle = Cascaded.Ecs.Entity;

namespace Cascaded.Samples.Mesh3D;

[AssetType("material.standard", Extension = ".mat")]
[CreateAssetMenu("Material/Standard", Icon = "M")]
public sealed partial class StandardMaterial
{
    [Color] public Vector4 Albedo = Vector4.One;
    [Range(0, 1)] public float Metallic;
    [Range(0, 1)] public float Roughness = 0.5f;
    public AssetRef<Texture2D> AlbedoMap;
}

[AssetType("material.foliage", Extension = ".mat")]
[CreateAssetMenu("Material/Foliage", Icon = "F")]
public sealed partial class FoliageMaterial
{
    [Color] public Vector4 Albedo = new(0, 1, 1, 1);
    public float WindStrength;
}

[SceneComponent("mesh.standard")]
public struct StandardSurface { public AssetRef<StandardMaterial> Material; }

[SceneComponent("mesh.foliage")]
public struct FoliageSurface { public AssetRef<FoliageMaterial> Material; }

internal sealed partial class MeshView
{
    // Persistent keys stay on the scene side. Only a validated handle enters a pool.
    private sealed record Link(SceneComponentData Standard, SceneComponentData Foliage, long Revision, string Error);
    private readonly Dictionary<Handle, Link> links = new();
    private AssetScope assets;
    private readonly bool isolated;
    private readonly Dictionary<AssetHandle<StandardMaterial>, StandardMaterial> standards = new();
    private readonly Dictionary<AssetHandle<FoliageMaterial>, FoliageMaterial> foliage = new();

    internal MeshView(bool isolated = false) => this.isolated = isolated;

    private void ReleaseAssets()
    {
        links.Clear();
        standards.Clear();
        foliage.Clear();
        assets?.Dispose();
        assets = null;
    }

    private void Prepare<T>(Scene scene, Handle entity, AssetRef<T> reference, Dictionary<AssetHandle<T>, T> copies)
        where T : ResourceBase
    {
        var db = AssetDatabase.Current;
        assets ??= db.OpenScope();
        if (scene.ContentRoot != null) db.Prepare(scene.ContentRoot, reference);
        else if (!db.Registry.HasResource(reference.Key)) db.Load(reference.Key);
        var handle = assets.Acquire<T>(reference.Key);
        if (isolated && !copies.ContainsKey(handle)) copies.Add(handle, assets.Copy(handle));
        Put(entity, handle);
    }

    private void ClearLinks(Handle entity)
    {
        if (World.Has<AssetHandle<StandardMaterial>>(entity)) World.Remove<AssetHandle<StandardMaterial>>(entity);
        if (World.Has<AssetHandle<FoliageMaterial>>(entity)) World.Remove<AssetHandle<FoliageMaterial>>(entity);
    }

    private void SyncSurface(Scene scene, Entity source, Handle entity)
    {
        SceneComponentData standard = null, leaf = null;
        foreach (var record in source.Components)
        {
            if (record.Id == "mesh.standard") standard = record;
            if (record.Id == "mesh.foliage") leaf = record;
        }
        if (standard == null && leaf == null)
        {
            if (links.Remove(entity)) ClearLinks(entity);
            return;
        }

        bool existing = links.TryGetValue(entity, out var previous) &&
            standard == previous.Standard && leaf == previous.Foliage;
        string reason = null;
        try
        {
            if (existing)
            {
                if (previous.Error != null) return;
                if (World.TryGet<AssetHandle<StandardMaterial>>(entity, out var a) && !assets.TryResolve(a, out _) ||
                    World.TryGet<AssetHandle<FoliageMaterial>>(entity, out var b) && !assets.TryResolve(b, out _))
                    throw new InvalidOperationException("登记已失效");
                if (previous.Revision == scene.ReferenceRevision || isolated) return;
            }
            ClearLinks(entity);
            if (standard != null && leaf != null) throw new InvalidOperationException("互斥引用冲突");
            if (!(standard ?? leaf).Available(SceneComponentRegistry.Current))
                throw new InvalidOperationException("组件版本不符");
            if (standard != null)
            {
                var reference = source.GetComponent<StandardSurface>().Material;
                if (reference.IsEmpty) { links.Remove(entity); return; }
                Prepare(scene, entity, reference, standards);
            }
            else
            {
                var reference = source.GetComponent<FoliageSurface>().Material;
                if (reference.IsEmpty) { links.Remove(entity); return; }
                Prepare(scene, entity, reference, foliage);
            }
        }
        catch (Exception e)
        {
            ClearLinks(entity);
            var details = string.Join(", ", new[] { standard, leaf }.Where(r => r != null)
                .Select(r => r.Id + " " + r.Data.GetRawText()));
            reason = $"Entity {source.Name} ({source.Id}), {details}: {e.Message}";
        }
        links[entity] = new(standard, leaf, scene.ReferenceRevision, reason);
    }

    private T Resolve<T>(AssetHandle<T> handle, Dictionary<AssetHandle<T>, T> copies) where T : ResourceBase
    {
        if (!assets.TryResolve(handle, out var current)) throw new InvalidOperationException("引用已失效");
        return isolated ? copies[handle] : current;
    }

    internal StandardMaterial Resolve(AssetHandle<StandardMaterial> handle) => Resolve(handle, standards);
    internal FoliageMaterial Resolve(AssetHandle<FoliageMaterial> handle) => Resolve(handle, foliage);

    private void Collect(Scene scene, MeshItem[] result)
    {
        void Add(Handle entity, Pose pose, Geometry geometry, Vector3 color, string error = null)
        {
            if (World.TryGet<Tint>(entity, out var tint)) color *= tint.Color;
            result[geometry.Index] = new(scene.Entities[geometry.Index], pose.Model, color, error);
        }

        World.Read<Pose, Geometry>((Handle entity, in Pose pose, in Geometry geometry) =>
        {
            if (!links.TryGetValue(entity, out var link)) Add(entity, pose, geometry, geometry.Color);
            else if (link.Error != null) Add(entity, pose, geometry, default, link.Error);
        });
        World.Read<Pose, Geometry, AssetHandle<StandardMaterial>>((Handle entity, in Pose pose, in Geometry geometry,
            in AssetHandle<StandardMaterial> handle) =>
        {
            var value = Resolve(handle).Albedo;
            Add(entity, pose, geometry, new(value.X, value.Y, value.Z));
        });
        World.Read<Pose, Geometry, AssetHandle<FoliageMaterial>>((Handle entity, in Pose pose, in Geometry geometry,
            in AssetHandle<FoliageMaterial> handle) =>
        {
            var value = Resolve(handle).Albedo;
            Add(entity, pose, geometry, new(value.X, value.Y, value.Z));
        });
    }
}
