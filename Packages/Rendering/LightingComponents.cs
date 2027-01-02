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
/// Omnidirectional point light scene component (RENDER-03 D1). World position is resolved via
/// SceneTransformMath.SolveWorldMatrices(scene) so child lights follow parent transforms.
/// </summary>
[SceneComponent("cascaded.rendering.point_light", Version = 1)]
public struct PointLight
{
    public const string ComponentId = "cascaded.rendering.point_light";

    public Vector3 Color;
    public float Intensity;
    public float Range;
    public bool Enabled;

    public PointLight()
    {
        Color = Vector3.One;
        Intensity = 8.0f;
        Range = 10.0f;
        Enabled = true;
    }
}

/// <summary>
/// Cone-attenuated spotlight scene component (RENDER-03 D1). World position and world travel
/// direction (local forward (0, 0, -1)) are resolved via SceneTransformMath.SolveWorldMatrices(scene).
/// </summary>
[SceneComponent("cascaded.rendering.spot_light", Version = 1)]
public struct SpotLight
{
    public const string ComponentId = "cascaded.rendering.spot_light";

    public Vector3 Color;
    public float Intensity;
    public float Range;
    public float InnerConeDegrees;
    public float OuterConeDegrees;
    public bool Enabled;

    public SpotLight()
    {
        Color = Vector3.One;
        Intensity = 12.0f;
        Range = 14.0f;
        InnerConeDegrees = 20.0f;
        OuterConeDegrees = 35.0f;
        Enabled = true;
    }
}

/// <summary>
/// Procedural sky, analytic IBL environment lighting, HDR exposure and optional bloom settings (RENDER-03 D1).
/// Scenes without this component automatically stay on the legacy constant-hemisphere ambient + direct clear path.
/// </summary>
[SceneComponent("cascaded.rendering.environment_lighting", Version = 1)]
public struct EnvironmentLighting
{
    public const string ComponentId = "cascaded.rendering.environment_lighting";

    public Vector3 SkyZenithColor;
    public Vector3 SkyHorizonColor;
    public Vector3 GroundColor;
    public float EnvironmentIntensity;
    public float SunDiskSize;
    public bool RenderSky;
    public float Exposure;
    public float BloomThreshold;
    public float BloomIntensity;

    public EnvironmentLighting()
    {
        SkyZenithColor = new Vector3(0.14f, 0.30f, 0.62f);
        SkyHorizonColor = new Vector3(0.55f, 0.70f, 0.88f);
        GroundColor = new Vector3(0.16f, 0.14f, 0.12f);
        EnvironmentIntensity = 1.0f;
        SunDiskSize = 0.025f;
        RenderSky = true;
        Exposure = 1.0f;
        BloomThreshold = 1.25f;
        BloomIntensity = 0.0f;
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
