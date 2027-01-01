using System;
using System.Numerics;
using Scripting.Managed.Assets;
using Scripting.Managed.Scene;

namespace Cascaded.Rendering;

/// <summary>
/// Main directional light scene component (RENDER-01 D1). Light direction is the owning
/// entity's Transform.Rotation applied to local forward (0, 0, -1).
/// </summary>
[SceneComponent("cascaded.rendering.directional_light", Version = 1)]
public struct DirectionalLight
{
    public const string ComponentId = "cascaded.rendering.directional_light";

    public Vector3 Color;
    public float Intensity;
    public Vector3 AmbientColor;
    public float AmbientIntensity;
    public bool CastShadows;
    public float ShadowOrthoExtent;
    public float ShadowDepthBias;
    public float ShadowNormalBias;

    public DirectionalLight()
    {
        Color = Vector3.One;
        Intensity = 3.0f;
        AmbientColor = new Vector3(0.18f, 0.22f, 0.28f);
        AmbientIntensity = 1.0f;
        CastShadows = true;
        ShadowOrthoExtent = 15.0f;
        ShadowDepthBias = 0.0015f;
        ShadowNormalBias = 0.02f;
    }
}

/// <summary>
/// Binds a PbrMaterial asset to any MeshRenderer or SkinnedMeshRenderer entity without
/// modifying the core Scripting.Managed scene contract (zero reverse coupling).
/// </summary>
[SceneComponent("cascaded.rendering.pbr_material_binding", Version = 1)]
public struct PbrMaterialBinding
{
    public const string ComponentId = "cascaded.rendering.pbr_material_binding";

    public AssetRef<PbrMaterial> Material;

    public PbrMaterialBinding() { Material = default; }
}

/// <summary>Project-side IProjectSceneComponents registration helper for Packages/Rendering.</summary>
public static class RenderingSceneComponents
{
    public static void Register(SceneComponentRegistry registry)
    {
        ArgumentNullException.ThrowIfNull(registry);
        if (registry.Find(DirectionalLight.ComponentId) == null)
            global::Cascaded.Generated.Cascaded.Rendering.SceneComponents.Register(registry);
    }
}
