using System;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Numerics;
using System.Text;
using System.Text.Json.Nodes;
using Cascaded.Rendering;
using Scripting.Managed;
using Scripting.Managed.Assets;
using Scripting.Managed.Scene;

internal static class ForwardPbrTests
{
    private static void Check(bool condition, string reason)
    {
        if (!condition) throw new Exception("ForwardPbrTests: " + reason);
    }

    internal static void Run()
    {
        string root = Directory.CreateDirectory(Path.Combine(CascadedTemp.Root, "render01-" + Guid.NewGuid().ToString("N"))).FullName;
        try
        {
            PbrMaterial_RoundTripAndCodecEnvelope(root);
            DirectionalLight_And_Binding_SceneRoundTrip(root);
            ShadowProjection_TexelSnappingAndWorldToUvMapping();
            LightDirection_UsesTransformRotationForward();
            CameraViewProjection_DepthRangeAndSanitize();
            Pkg02Prune_SceneToMaterialToTextureClosure(root);
            RendererAssetRefResolution_DualAndSingleRoot(root);
            SkinnedDraw_ContractAndUploadHelpers();
            SkinnedShaders_AndPkg03_AndEditorNoExternalBrowser();
            EditorProtocol_SetCefMode_AndCefPanelHostMode();
            MultiLight_EnvironmentLighting_AndHdrLayouts(root);
            Console.WriteLine("PASS: RENDER-03 ForwardPbrMultiLightHdrTests (PointLight/SpotLight/EnvironmentLighting codecs, 320B/64B layouts, 32-light cap, parent-child world lights, HDR/Sky/Bloom shaders)");
            Console.WriteLine("PASS: RENDER-02 ForwardPbrSkinnedTests (skinned draw contract, single-transpose skin upload, empty identity fallback, 2x capacity growth, PKG-03 purity, editor embedded mode switches)");
            Console.WriteLine("PASS: RENDER-01 ForwardPbrTests (7 suites incl. PBR asset codec, component round-trip, shadow math, PKG-02 prune closure & renderer AssetRef resolution chain)");
        }
        finally
        {
            try { if (Directory.Exists(root)) Directory.Delete(root, recursive: true); }
            catch (Exception) { }
        }
    }

    private static void PbrMaterial_RoundTripAndCodecEnvelope(string root)
    {
        var defaults = new PbrMaterial();
        Check(defaults.BaseColorFactor == Vector4.One && defaults.MetallicFactor == 0f &&
            MathF.Abs(defaults.RoughnessFactor - 0.5f) < 1e-6f && defaults.AlphaCutoff == 0f &&
            defaults.CastShadows && defaults.ReceiveShadows && defaults.BaseColorTexture.IsEmpty &&
            defaults.NormalTexture.IsEmpty && defaults.MetallicRoughnessTexture.IsEmpty,
            "PbrMaterial default values");

        var codec = PbrMaterial.GeneratedCodec;
        Check(codec.Id == "cascaded.rendering.pbr" && codec.Version == 1 && codec.Extension == ".mat" &&
            codec.Menu == "Rendering/PBR Material", "PbrMaterial codec identity/menu/extension");

        string albedoGuid = Guid.NewGuid().ToString();
        string normalGuid = Guid.NewGuid().ToString();
        string mrGuid = Guid.NewGuid().ToString();
        string matGuid = Guid.NewGuid().ToString();
        var source = new PbrMaterial
        {
            BaseColorFactor = new Vector4(0.8f, 0.25f, 0.1f, 0.75f),
            MetallicFactor = 0.9f,
            RoughnessFactor = 0.2f,
            AlphaCutoff = 0.4f,
            DoubleSided = true,
            CastShadows = false,
            ReceiveShadows = false,
            BaseColorTexture = AssetRef<Texture2D>.FromKeyAndGuid("Albedo.tex", albedoGuid),
            NormalTexture = AssetRef<Texture2D>.FromKeyAndGuid("Normal.tex", normalGuid),
            MetallicRoughnessTexture = AssetRef<Texture2D>.FromKeyAndGuid("MetallicRoughness.tex", mrGuid),
        };

        byte[] plain = source.Serialize();
        var decodedPlain = (PbrMaterial)GeneratedAssetCodec.Decode(plain, "Hero.mat");
        CheckPbrMaterialEqual(decodedPlain, source, "plain encode/decode");
        Check(!Encoding.UTF8.GetString(plain).Contains("assetGuid"), "plain encode has no assetGuid");

        byte[] withGuid = codec.Encode(source, matGuid);
        string text = Encoding.UTF8.GetString(withGuid);
        Check(text.Contains("\"type\":\"cascaded.rendering.pbr\"") && text.Contains("\"version\":1") &&
            text.Contains("\"assetGuid\":\"" + matGuid + "\""), "envelope header shape");
        var decoded = (PbrMaterial)GeneratedAssetCodec.Decode(withGuid, "Hero.mat");
        CheckPbrMaterialEqual(decoded, source, "assetGuid encode/decode");

        // Asset identity: .mat is an embedded-header structured asset under CAAssets/ (no .meta, no artifact entry).
        Check(AssetTypeCapabilities.TryResolvePolicy("Hero.mat", out var policy) &&
            policy.Storage == AssetIdentityStorageMode.EmbeddedHeader &&
            policy.TargetRoot == AssetTargetRoot.RuntimeAssets, ".mat identity policy");
        Check(AssetTypeCapabilities.ResolveIdentityStorage("Hero.mat") == AssetIdentityStorageMode.EmbeddedHeader,
            ".mat storage mode");

        // Corrupt / missing-type envelopes fail closed with AssetFormatException.
        bool rejected = false;
        try { GeneratedAssetCodec.Decode(Encoding.UTF8.GetBytes("{\"type\":\"cascaded.rendering.pbr\",\"version\":2,\"data\":{}}"), "Bad.mat"); }
        catch (AssetFormatException) { rejected = true; }
        Check(rejected, "unsupported .mat version rejected");
    }

    private static void CheckPbrMaterialEqual(PbrMaterial actual, PbrMaterial expected, string label)
    {
        Check(actual.BaseColorFactor == expected.BaseColorFactor, label + ": BaseColorFactor");
        Check(actual.MetallicFactor == expected.MetallicFactor, label + ": MetallicFactor");
        Check(actual.RoughnessFactor == expected.RoughnessFactor, label + ": RoughnessFactor");
        Check(actual.AlphaCutoff == expected.AlphaCutoff, label + ": AlphaCutoff");
        Check(actual.DoubleSided == expected.DoubleSided, label + ": DoubleSided");
        Check(actual.CastShadows == expected.CastShadows, label + ": CastShadows");
        Check(actual.ReceiveShadows == expected.ReceiveShadows, label + ": ReceiveShadows");
        Check(actual.BaseColorTexture.Key == expected.BaseColorTexture.Key &&
            actual.BaseColorTexture.Guid == expected.BaseColorTexture.Guid, label + ": BaseColorTexture");
        Check(actual.NormalTexture.Key == expected.NormalTexture.Key &&
            actual.NormalTexture.Guid == expected.NormalTexture.Guid, label + ": NormalTexture");
        Check(actual.MetallicRoughnessTexture.Key == expected.MetallicRoughnessTexture.Key &&
            actual.MetallicRoughnessTexture.Guid == expected.MetallicRoughnessTexture.Guid, label + ": MetallicRoughnessTexture");
    }

    private static void DirectionalLight_And_Binding_SceneRoundTrip(string root)
    {
        var registry = new SceneComponentRegistry();
        RenderingSceneComponents.Register(registry);
        Check(registry.Find(DirectionalLight.ComponentId) != null, "DirectionalLight registered");
        Check(registry.Find(PbrMaterialBinding.ComponentId) != null, "PbrMaterialBinding registered");
        RenderingSceneComponents.Register(registry); // idempotent guard must not throw duplicate
        Check(registry.Get<DirectionalLight>().Id == "cascaded.rendering.directional_light" &&
            registry.Get<PbrMaterialBinding>().Id == "cascaded.rendering.pbr_material_binding", "generated codec ids");
        var defaults = new DirectionalLight();
        Check(defaults.CastShadows && MathF.Abs(defaults.Intensity - 3f) < 1e-6f &&
            MathF.Abs(defaults.ShadowOrthoExtent - 15f) < 1e-6f, "DirectionalLight defaults");

        string matGuid = Guid.NewGuid().ToString();
        var scene = Scene.Create("PbrFixture");
        var lightEntity = scene.AddEntity("Sun");
        var light = new DirectionalLight
        {
            Color = new Vector3(1f, 0.95f, 0.9f),
            Intensity = 3.25f,
            AmbientColor = new Vector3(0.1f, 0.12f, 0.15f),
            AmbientIntensity = 1.25f,
            CastShadows = true,
            ShadowOrthoExtent = 12f,
            ShadowDepthBias = 0.001f,
            ShadowNormalBias = 0.02f,
        };
        lightEntity.AddComponent(light, registry);
        var hero = scene.AddEntity("Hero");
        hero.Transform.Position = SceneValues.Vec(1f, 2f, 3f);
        hero.AddComponent(new PbrMaterialBinding
        {
            Material = AssetRef<PbrMaterial>.FromKeyAndGuid("Hero.mat", matGuid),
        }, registry);

        bool rejectedNaN = false;
        try { scene.AddEntity("Bad").AddComponent(new DirectionalLight { Intensity = float.NaN }, registry); }
        catch (InvalidDataException) { rejectedNaN = true; }
        Check(rejectedNaN, "NaN DirectionalLight field rejected");
        Check(hero.GetComponent<PbrMaterialBinding>(registry).Material.Key == "Hero.mat", "binding read-back");

        string path = Path.Combine(root, "PbrFixture.scene");
        SceneCodec.Save(scene, path);
        var savedDoc = JsonNode.Parse(File.ReadAllText(path));
        bool sawLightType = false, sawBindingType = false;
        foreach (JsonNode savedEntity in savedDoc["scene"]["entities"].AsArray())
        {
            if (savedEntity["components"] is not JsonArray savedComponents) continue;
            foreach (JsonNode savedComponent in savedComponents)
            {
                string typeId = (string)savedComponent["type"];
                if (typeId == "cascaded.rendering.directional_light") sawLightType = true;
                if (typeId == "cascaded.rendering.pbr_material_binding") sawBindingType = true;
            }
        }
        Check(sawLightType && sawBindingType, "component type ids in scene json");

        var loaded = SceneCodec.Load(path);
        var loadedLight = loaded.Entities.Single(e => e.Name == "Sun");
        Check(loadedLight.TryGetComponent(out DirectionalLight gotLight, registry), "light round-trip");
        Check(gotLight.Intensity == 3.25f && gotLight.AmbientIntensity == 1.25f && gotLight.AmbientColor == light.AmbientColor &&
            gotLight.Color == light.Color && gotLight.CastShadows && gotLight.ShadowOrthoExtent == 12f &&
            gotLight.ShadowDepthBias == 0.001f && gotLight.ShadowNormalBias == 0.02f, "light fields round-trip");
        var loadedHero = loaded.Entities.Single(e => e.Name == "Hero");
        Check(loadedHero.TryGetComponent(out PbrMaterialBinding gotBinding, registry), "binding round-trip");
        Check(gotBinding.Material.Key == "Hero.mat" && gotBinding.Material.Guid == matGuid, "binding ref round-trip");
        Check(loadedHero.Transform.Position.x == 1f && loadedHero.Transform.Position.y == 2f && loadedHero.Transform.Position.z == 3f,
            "transform round-trip");
    }
    private static void ShadowProjection_TexelSnappingAndWorldToUvMapping()
    {
        Vector3 lightDir = ForwardPbrMath.NormalizeOr(new Vector3(-0.5f, -1f, -0.4f), Vector3.UnitY);
        Vector3 center = new Vector3(0f, 1f, 0f);
        const float extent = 12f;
        const float mapSize = 2048f;
        Matrix4x4 lightVP = ForwardPbrMath.CreateLightViewProjection(lightDir, center, extent, mapSize);

        // Focus centre maps to the shadow-map centre with the expected [0, 1] depth (~0.5 at distance 2*extent).
        Check(ForwardPbrMath.TryProjectToShadowUv(lightVP, center, out Vector2 centerUv, out float centerDepth), "centre projects");
        float halfTexelUv = 0.5f / mapSize;
        Check(MathF.Abs(centerUv.X - 0.5f) <= halfTexelUv + 1e-5f && MathF.Abs(centerUv.Y - 0.5f) <= halfTexelUv + 1e-5f,
            $"centre uv in centre texel, got {centerUv}");
        float expectedCenterDepth = (2f * extent - 0.01f) / (4f * extent);
        Check(MathF.Abs(centerDepth - expectedCenterDepth) < 1e-4f,
            $"centre depth {centerDepth} vs {expectedCenterDepth}");
        Check(centerDepth > 0f && centerDepth < 1f, "centre depth in [0,1]");

        // Closer to the light = smaller depth; farther = larger depth.
        Check(ForwardPbrMath.TryProjectToShadowUv(lightVP, center - lightDir * 1.5f, out _, out float nearDepth), "near projects");
        Check(ForwardPbrMath.TryProjectToShadowUv(lightVP, center + lightDir * 1.5f, out _, out float farDepth), "far projects");
        Check(nearDepth < centerDepth - 1e-3f && farDepth > centerDepth + 1e-3f, "depth monotonic along light travel");

        // UV orientation: light-space right -> +U, light-space up -> -V (v = 0 at shadow map top).
        Vector3 viewZ = Vector3.Normalize(-lightDir); // camera z axis = normalize(eye - target) = -direction
        Vector3 lightRight = Vector3.Normalize(Vector3.Cross(Vector3.UnitY, viewZ));
        Vector3 lightUp = Vector3.Cross(viewZ, lightRight);
        Check(ForwardPbrMath.TryProjectToShadowUv(lightVP, center + lightRight * 2f, out Vector2 rightUv, out _), "right projects");
        Check(ForwardPbrMath.TryProjectToShadowUv(lightVP, center + lightUp * 2f, out Vector2 upUv, out _), "up projects");
        Check(rightUv.X > 0.5f + 0.05f && MathF.Abs(rightUv.Y - 0.5f) < 0.02f, $"right maps to +U, got {rightUv}");
        Check(upUv.Y < 0.5f - 0.05f && MathF.Abs(upUv.X - 0.5f) < 0.02f, $"up maps to -V, got {upUv}");

        // Points outside the ortho extent fall outside [0,1] (shader returns lit for frustum-outsiders).
        Check(ForwardPbrMath.TryProjectToShadowUv(lightVP, center + lightRight * (extent * 2f), out Vector2 outsideUv, out _), "outside projects");
        Check(outsideUv.X > 1f, $"outside extent maps beyond uv 1, got {outsideUv}");

        // Texel snapping: sub-texel focus shifts must not change projected UVs of world points.
        float texelWorld = (2f * extent) / mapSize;
        Vector3 shiftedCenter = center + lightRight * (0.2f * texelWorld) + lightUp * (0.3f * texelWorld);
        Matrix4x4 snappedVP = ForwardPbrMath.CreateLightViewProjection(lightDir, shiftedCenter, extent, mapSize);
        Vector3[] probes = { center, center + new Vector3(1.3f, 0.4f, -0.7f), center - lightDir * 3f + lightRight * 5f };
        Vector2 uvA = default, uvB = default;
        float depthA = 0f, depthB = 0f;
        foreach (Vector3 probe in probes)
        {
            ForwardPbrMath.TryProjectToShadowUv(lightVP, probe, out uvA, out depthA);
            ForwardPbrMath.TryProjectToShadowUv(snappedVP, probe, out uvB, out depthB);
            Check(MathF.Abs(uvA.X - uvB.X) < 2e-4f && MathF.Abs(uvA.Y - uvB.Y) < 2e-4f && MathF.Abs(depthA - depthB) < 2e-4f,
                $"sub-texel snap invariance at {probe}: {uvA} vs {uvB}");
        }
        // A larger shift (3 texels) moves the snapped grid instead of silently sticking.
        Matrix4x4 movedVP = ForwardPbrMath.CreateLightViewProjection(lightDir, center + lightRight * (3f * texelWorld), extent, mapSize);
        ForwardPbrMath.TryProjectToShadowUv(lightVP, center, out uvA, out _);
        ForwardPbrMath.TryProjectToShadowUv(movedVP, center, out uvB, out _);
        Check(MathF.Abs(uvA.X - uvB.X) > 1e-3f, "multi-texel shift moves shadow grid");

        // Adversarial inputs: zero/NaN light direction falls back, vertical sun avoids degenerate up vector.
        Matrix4x4 fallbackVP = ForwardPbrMath.CreateLightViewProjection(Vector3.Zero, new Vector3(float.NaN, 0f, 0f), float.NaN, 0f);
        Check(ForwardPbrMath.TryProjectToShadowUv(fallbackVP, Vector3.Zero, out Vector2 fallbackUv, out float fallbackDepth) &&
            MathF.Abs(fallbackUv.X - 0.5f) < 0.01f && MathF.Abs(fallbackUv.Y - 0.5f) < 0.01f && fallbackDepth > 0f && fallbackDepth < 1f,
            "NaN/zero inputs fall back safely");
        Matrix4x4 sunVP = ForwardPbrMath.CreateLightViewProjection(new Vector3(0f, -1f, 0f), center, 8f, mapSize);
        Check(ForwardPbrMath.TryProjectToShadowUv(sunVP, center, out Vector2 sunUv, out _) &&
            MathF.Abs(sunUv.X - 0.5f) <= halfTexelUv + 1e-4f && MathF.Abs(sunUv.Y - 0.5f) <= halfTexelUv + 1e-4f,
            $"straight-down sun centre uv {sunUv}");
        Check(ForwardPbrMath.NormalizeOr(Vector3.Zero, Vector3.UnitZ) == Vector3.UnitZ &&
            ForwardPbrMath.NormalizeOr(new Vector3(float.NaN, 1f, 0f), Vector3.UnitZ) == Vector3.UnitZ, "NormalizeOr fallback");

        // Normal matrix upload (inverse(model), no transpose; shader mul(normalMatrix, normal) == model^-1 * n).
        Matrix4x4 model = Matrix4x4.CreateScale(2f, 1f, 1f) * Matrix4x4.CreateRotationZ(MathF.PI / 2f) * Matrix4x4.CreateTranslation(5f, 0f, 0f);
        Matrix4x4 upload = ForwardPbrMath.ComputeNormalMatrixUpload(model);
        Vector3 localNormal = new Vector3(1f, 0f, 0f);
        Vector3 shaderNormal = Vector3.Normalize(Vector3.TransformNormal(localNormal, Matrix4x4.Transpose(upload)));
        Check(MathF.Abs(shaderNormal.X) < 1e-4f && MathF.Abs(shaderNormal.Y - 1f) < 1e-4f && MathF.Abs(shaderNormal.Z) < 1e-4f,
            $"non-uniform scale + rotation normal matrix, got {shaderNormal}");
        Matrix4x4 singular = new Matrix4x4(0f, 0f, 0f, 0f, 0f, 0f, 0f, 0f, 0f, 0f, 0f, 0f, 0f, 0f, 0f, 1f);
        Check(ForwardPbrMath.ComputeNormalMatrixUpload(singular) == Matrix4x4.Identity, "singular model falls back to identity");
    }

    private static void LightDirection_UsesTransformRotationForward()
    {
        Check(VectorClose(ForwardPbrMath.GetLightDirection(Transform.Identity()), new Vector3(0f, 0f, -1f)), "identity forward");
        var yaw = new Transform { Rotation = SceneValues.Vec(0f, MathF.PI / 2f, 0f), Scale = SceneValues.Vec(1f, 1f, 1f) };
        Check(VectorClose(ForwardPbrMath.GetLightDirection(yaw), new Vector3(-1f, 0f, 0f)), "yaw +90 maps forward to -X");
        var pitchedDown = new Transform { Rotation = SceneValues.Vec(MathF.PI / 2f, 0f, 0f), Scale = SceneValues.Vec(1f, 1f, 1f) };
        Check(VectorClose(ForwardPbrMath.GetLightDirection(pitchedDown), new Vector3(0f, 1f, 0f)), "pitch +90 maps forward to +Y");
        var broken = new Transform { Rotation = SceneValues.Vec(float.NaN, 0f, 0f), Scale = SceneValues.Vec(1f, 1f, 1f) };
        Check(VectorClose(ForwardPbrMath.GetLightDirection(broken), ForwardPbrMath.DefaultLightDirection), "NaN rotation falls back");
        Check(ForwardPbrMath.GetLightDirection(null) == ForwardPbrMath.DefaultLightDirection && ForwardPbrMath.DefaultLightDirection.Y < 0f,
            "default sun travels downward");
    }

    private static bool VectorClose(Vector3 a, Vector3 b, float eps = 1e-5f) =>
        MathF.Abs(a.X - b.X) <= eps && MathF.Abs(a.Y - b.Y) <= eps && MathF.Abs(a.Z - b.Z) <= eps;

    private static void CameraViewProjection_DepthRangeAndSanitize()
    {
        var camera = new ForwardPbrCamera(new Vector3(0f, 0f, 5f), Vector3.Zero, Vector3.UnitY, 60f, 0.1f, 100f);
        Matrix4x4 vp = camera.CreateViewProjection(800, 600);
        Vector4 clip = Vector4.Transform(new Vector4(0f, 0f, 0f, 1f), vp);
        float invW = 1f / clip.W;
        Vector3 ndc = new Vector3(clip.X * invW, clip.Y * invW, clip.Z * invW);
        Check(MathF.Abs(ndc.X) < 1e-4f && MathF.Abs(ndc.Y) < 1e-4f && ndc.Z > 0f && ndc.Z < 1f, $"target ndc {ndc}");

        // Aspect ratio: vertical FOV fixes the Y scale; X is compressed by 1/aspect (4:3 here).
        Vector4 offsetClip = Vector4.Transform(new Vector4(1f, 1f, 0f, 1f), vp);
        Vector3 offsetNdc = new Vector3(offsetClip.X, offsetClip.Y, offsetClip.Z) / offsetClip.W;
        float tanHalfFov = MathF.Tan(30f * MathF.PI / 180f);
        Check(MathF.Abs(offsetNdc.Y - 1f / (5f * tanHalfFov)) < 1e-3f &&
            MathF.Abs(offsetNdc.X - 1f / (5f * tanHalfFov * (800f / 600f))) < 1e-3f &&
            MathF.Abs(offsetNdc.Y / offsetNdc.X - (800f / 600f)) < 1e-3f, $"aspect projection {offsetNdc}");
        Vector4 belowClip = Vector4.Transform(new Vector4(0f, -1f, 0f, 1f), vp);
        Check(belowClip.Y / belowClip.W < 0f, "world +Y maps to +NDC Y (right-handed, no vertical flip in view-projection)");

        var broken = new ForwardPbrCamera(new Vector3(float.NaN, float.PositiveInfinity, 0f), Vector3.Zero, new Vector3(0f, 0f, 0f), float.NaN, -1f, 0f);
        ForwardPbrCamera fixedCamera = broken.Sanitized();
        Check(ForwardPbrMath.IsFinite(fixedCamera.Position) && ForwardPbrMath.IsFinite(fixedCamera.Target) &&
            fixedCamera.NearClip > 0f && fixedCamera.FarClip > fixedCamera.NearClip &&
            fixedCamera.VerticalFovDegrees >= 1f && fixedCamera.VerticalFovDegrees <= 179f, "sanitized camera bounds");
        Matrix4x4 fixedVp = fixedCamera.CreateViewProjection(64, 64);
        Vector4 fixedClip = Vector4.Transform(new Vector4(fixedCamera.Target, 1f), fixedVp);
        Check(fixedClip.W > 0f && float.IsFinite(fixedClip.X) && float.IsFinite(fixedClip.Y) && float.IsFinite(fixedClip.Z),
            "degenerate camera still yields finite projection");
        var parallelUp = new ForwardPbrCamera(new Vector3(0f, 0f, 5f), Vector3.Zero, new Vector3(0f, 0f, -1f));
        Matrix4x4 parallelVp = parallelUp.Sanitized().CreateViewProjection(64, 64);
        Check(float.IsFinite(parallelVp.M11) && float.IsFinite(parallelVp.M22), "up parallel to forward is sanitized");
        Check(MathF.Abs(ForwardPbrCamera.Default.Sanitized().Target.Length()) > 0f && ForwardPbrCamera.Default.NearClip > 0f, "default camera sane");
    }
    private static void Pkg02Prune_SceneToMaterialToTextureClosure(string root)
    {
        string proj = Directory.CreateDirectory(Path.Combine(root, "pkg02-" + Guid.NewGuid().ToString("N")[..8])).FullName;
        string assetsDir = Directory.CreateDirectory(Path.Combine(proj, "CAAssets")).FullName;
        Directory.CreateDirectory(Path.Combine(proj, "CAResources"));
        File.WriteAllText(Path.Combine(proj, "EditorProject.json"), "{\"name\":\"PbrPrune\",\"defaultScene\":\"Main.scene\"}");

        string sceneGuid = Guid.NewGuid().ToString();
        string entityId = Guid.NewGuid().ToString();
        string heroMatGuid = Guid.NewGuid().ToString();
        string unusedMatGuid = Guid.NewGuid().ToString();
        string albedoGuid = Guid.NewGuid().ToString();
        string normalGuid = Guid.NewGuid().ToString();
        string unusedTexGuid = Guid.NewGuid().ToString();

        var heroMat = new PbrMaterial
        {
            BaseColorFactor = new Vector4(0.9f, 0.4f, 0.2f, 1f),
            MetallicFactor = 0.1f,
            RoughnessFactor = 0.7f,
            BaseColorTexture = AssetRef<Texture2D>.FromKeyAndGuid("Albedo.tex", albedoGuid),
            NormalTexture = AssetRef<Texture2D>.FromKeyAndGuid("Normal.tex", normalGuid),
        };
        File.WriteAllBytes(Path.Combine(assetsDir, "Hero.mat"), PbrMaterial.GeneratedCodec.Encode(heroMat, heroMatGuid));
        var unusedMat = new PbrMaterial { BaseColorTexture = AssetRef<Texture2D>.FromKeyAndGuid("Unused.tex", unusedTexGuid) };
        File.WriteAllBytes(Path.Combine(assetsDir, "Unused.mat"), PbrMaterial.GeneratedCodec.Encode(unusedMat, unusedMatGuid));
        var fakeCatx = new byte[] { (byte)'C', (byte)'A', (byte)'T', (byte)'X', 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 6, 0, 0, 0, 4, 0, 0, 0, 0, 0, 0, 0, 255, 0, 255, 255 };
        File.WriteAllBytes(Path.Combine(assetsDir, "Albedo.tex"), fakeCatx);
        File.WriteAllBytes(Path.Combine(assetsDir, "Normal.tex"), fakeCatx);
        File.WriteAllBytes(Path.Combine(assetsDir, "Unused.tex"), fakeCatx);

        var sceneNode = new JsonObject
        {
            ["formatVersion"] = 5,
            ["assetGuid"] = sceneGuid,
            ["scene"] = new JsonObject
            {
                ["name"] = "Main",
                ["entities"] = new JsonArray
                {
                    new JsonObject
                    {
                        ["id"] = entityId,
                        ["name"] = "Hero",
                        ["transform"] = new JsonObject
                        {
                            ["position"] = new JsonArray(0, 0, 0),
                            ["rotation"] = new JsonArray(0, 0, 0),
                            ["scale"] = new JsonArray(1, 1, 1),
                        },
                        ["components"] = new JsonArray
                        {
                            new JsonObject
                            {
                                ["type"] = "cascaded.rendering.pbr_material_binding",
                                ["version"] = 1,
                                ["data"] = new JsonObject
                                {
                                    ["Material"] = new JsonObject { ["guid"] = heroMatGuid, ["path"] = "Hero.mat" },
                                },
                            },
                            new JsonObject
                            {
                                ["type"] = "cascaded.rendering.directional_light",
                                ["version"] = 1,
                                ["data"] = new JsonObject
                                {
                                    ["Color"] = new JsonArray(1.0, 0.95, 0.9),
                                    ["Intensity"] = 3.0,
                                    ["AmbientColor"] = new JsonArray(0.1, 0.12, 0.15),
                                    ["AmbientIntensity"] = 1.0,
                                    ["CastShadows"] = true,
                                    ["ShadowOrthoExtent"] = 12.0,
                                    ["ShadowDepthBias"] = 0.001,
                                    ["ShadowNormalBias"] = 0.02,
                                },
                            },
                        },
                    },
                },
            },
        };
        string scenePath = Path.Combine(assetsDir, "Main.scene");
        File.WriteAllText(scenePath, sceneNode.ToJsonString());

        // The hand-written scene must load through the generated component codecs.
        var registry = new SceneComponentRegistry();
        RenderingSceneComponents.Register(registry);
        var loaded = SceneCodec.Load(scenePath);
        var heroEntity = loaded.Entities.Single();
        Check(heroEntity.TryGetComponent(out PbrMaterialBinding binding, registry) &&
            binding.Material.Guid == heroMatGuid && binding.Material.Key == "Hero.mat", "scene binding loads");
        Check(heroEntity.TryGetComponent(out DirectionalLight light, registry) && light.Intensity == 3f &&
            light.ShadowOrthoExtent == 12f && light.CastShadows, "scene light loads");

        // On-disk .mat decodes through the generated codec and carries its assetGuid header.
        var decodedMat = (PbrMaterial)GeneratedAssetCodec.Decode(File.ReadAllBytes(Path.Combine(assetsDir, "Hero.mat")), "Hero.mat");
        Check(decodedMat.BaseColorTexture.Key == "Albedo.tex" && decodedMat.BaseColorTexture.Guid == albedoGuid &&
            decodedMat.NormalTexture.Key == "Normal.tex", "on-disk Hero.mat refs");

        string repo = FindRepoRoot();
        string pySnippet =
            "import sys; sys.dont_write_bytecode=True; " +
            $"sys.path.insert(0, r'{Path.Combine(repo, "Tools")}'); " +
            "from pathlib import Path; import export_standalone as es; " +
            $"r, seeds, errs = es.compute_reachable_assets(Path(r'{proj}'), Path(r'{assetsDir}'), 'Main.scene', [], [], ['vulkan']); " +
            "assert not errs, errs; " +
            "assert 'Main.scene' in r, sorted(r); " +
            "assert 'Hero.mat' in r, sorted(r); " +
            "assert 'Albedo.tex' in r, sorted(r); " +
            "assert 'Normal.tex' in r, sorted(r); " +
            "assert 'Unused.mat' not in r, sorted(r); " +
            "assert 'Unused.tex' not in r, sorted(r); " +
            "print('PBR_PRUNE_OK', len(r))";
        var psi = new ProcessStartInfo
        {
            FileName = "python",
            UseShellExecute = false,
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            WorkingDirectory = repo,
        };
        psi.ArgumentList.Add("-B");
        psi.ArgumentList.Add("-c");
        psi.ArgumentList.Add(pySnippet);
        using var proc = Process.Start(psi)!;
        string stdout = proc.StandardOutput.ReadToEnd();
        string stderr = proc.StandardError.ReadToEnd();
        Check(proc.WaitForExit(30000), "prune python timed out");
        Check(proc.ExitCode == 0 && stdout.Contains("PBR_PRUNE_OK"), "PKG-02 .scene->.mat->.tex prune failed:\n" + stdout + "\n" + stderr);
    }

    private static string Sha256Hex(byte[] data) =>
        Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(data)).ToLowerInvariant();

    // AssetDatabase only needs an IResourceRegistry instance for its public ResolveReference contract here;
    // ResolveReference is pure managed identity resolution and never calls into the native registry.
    private static AssetDatabase CreateDatabaseWithoutHost()
    {
        var lease = new Scripting.Generated.Bindings.CsScript.IResourceRegistryLease();
        var registry = new Scripting.Generated.Bindings.CsScript.IResourceRegistry(lease);
        return new AssetDatabase(registry);
    }

    private static void RendererAssetRefResolution_DualAndSingleRoot(string root)
    {
        AssetDatabase db = CreateDatabaseWithoutHost();

        // ---- Editor dual-root layout: CAAssets products + CAResources sources + AssetArtifacts.json ----
        string proj = Directory.CreateDirectory(Path.Combine(root, "refs-" + Guid.NewGuid().ToString("N")[..8])).FullName;
        string assetsDir = Directory.CreateDirectory(Path.Combine(proj, "CAAssets")).FullName;
        string srcDir = Directory.CreateDirectory(Path.Combine(proj, "CAResources")).FullName;
        Directory.CreateDirectory(Path.Combine(assetsDir, "Materials"));
        Directory.CreateDirectory(Path.Combine(assetsDir, "Textures"));
        Directory.CreateDirectory(Path.Combine(srcDir, "Textures"));

        string albedoGuid = Guid.NewGuid().ToString();
        string heroMatGuid = Guid.NewGuid().ToString();
        string secondMatGuid = Guid.NewGuid().ToString();
        var albedo = new Texture2D
        {
            Width = 2,
            Height = 2,
            Pixels = new byte[] { 255, 0, 0, 255, 0, 255, 0, 255, 0, 255, 0, 255, 255, 0, 0, 255 },
        };
        byte[] catx = albedo.Serialize();
        string texPath = Path.Combine(assetsDir, "Textures", "Albedo.tex");
        File.WriteAllBytes(texPath, catx);
        byte[] pngPlaceholder = { 137, 80, 78, 71, 13, 10, 26, 10, 1, 2, 3, 4 };
        File.WriteAllBytes(Path.Combine(srcDir, "Textures", "Albedo.png"), pngPlaceholder);
        var texEntry = AssetArtifactEntry.Create(albedoGuid, "Textures/Albedo.tex", "Textures/Albedo.png",
            "builtin.png", 1, "any", Sha256Hex(pngPlaceholder), string.Empty, Sha256Hex(catx), catx.Length);
        new AssetArtifactManifest(new[] { texEntry }).Save(proj);

        var heroMat = new PbrMaterial
        {
            BaseColorFactor = new Vector4(0.1f, 0.8f, 0.2f, 1f),
            MetallicFactor = 0.25f,
            RoughnessFactor = 0.6f,
            BaseColorTexture = AssetRef<Texture2D>.FromKeyAndGuid("Textures/Albedo.png", albedoGuid),
        };
        string heroMatPath = Path.Combine(assetsDir, "Materials", "Hero.mat");
        File.WriteAllBytes(heroMatPath, PbrMaterial.GeneratedCodec.Encode(heroMat, heroMatGuid));
        var secondMat = new PbrMaterial { BaseColorFactor = new Vector4(0.7f, 0.1f, 0.1f, 1f), MetallicFactor = 0.9f, RoughnessFactor = 0.15f };
        File.WriteAllBytes(Path.Combine(assetsDir, "Materials", "Second.mat"), PbrMaterial.GeneratedCodec.Encode(secondMat, secondMatGuid));

        // Texture AssetRef semantics in the editor dual-root layout: .png+guid, guid-only, stale path+guid, .tex+guid, .tex path-only.
        Check(ForwardPbrRenderer.TryResolveReferencePath(db, assetsDir, "Textures/Albedo.png", albedoGuid, out string rel, out string full) &&
            rel == "Textures/Albedo.tex" && full == texPath, "dual-root .png+guid must resolve to .tex product");
        Check(ForwardPbrRenderer.TryResolveReferencePath(db, assetsDir, null, albedoGuid, out rel, out full) &&
            rel == "Textures/Albedo.tex", "dual-root guid-only texture must resolve to .tex");
        Check(ForwardPbrRenderer.TryResolveReferencePath(db, assetsDir, "Textures/Old/Albedo.png", albedoGuid, out rel, out full) &&
            rel == "Textures/Albedo.tex", "dual-root stale .png path + valid guid must resolve to .tex");
        Check(ForwardPbrRenderer.TryResolveReferencePath(db, assetsDir, "Textures/Albedo.tex", albedoGuid, out rel, out full) &&
            rel == "Textures/Albedo.tex", "dual-root .tex+guid must keep .tex");
        Check(ForwardPbrRenderer.TryResolveReferencePath(db, assetsDir, "Textures/Albedo.tex", null, out rel, out full) &&
            rel == "Textures/Albedo.tex", "dual-root path-only .tex");
        Check(!ForwardPbrRenderer.TryResolveReferencePath(db, assetsDir, null, Guid.NewGuid().ToString(), out _, out _),
            "missing texture guid must fail closed");

        // Material AssetRef semantics in the editor dual-root layout.
        Check(ForwardPbrRenderer.TryLoadMaterial(db, assetsDir, AssetRef<PbrMaterial>.FromKeyAndGuid("Materials/Hero.mat", heroMatGuid),
            out PbrMaterial m1, out string full1, out long stamp1) &&
            m1.BaseColorFactor == heroMat.BaseColorFactor && m1.MetallicFactor == 0.25f &&
            m1.BaseColorTexture.Guid == albedoGuid && m1.BaseColorTexture.Key == "Textures/Albedo.png" &&
            full1 == heroMatPath && stamp1 > 0, "dual-root material path+guid");
        Check(ForwardPbrRenderer.TryLoadMaterial(db, assetsDir, AssetRef<PbrMaterial>.FromKeyAndGuid("Materials/Old/Hero.mat", heroMatGuid),
            out PbrMaterial m2, out _, out _) && m2.BaseColorFactor == heroMat.BaseColorFactor, "dual-root material stale path + valid guid");
        Check(ForwardPbrRenderer.TryLoadMaterial(db, assetsDir, AssetRef<PbrMaterial>.FromKeyAndGuid(null, heroMatGuid),
            out PbrMaterial m3, out _, out _) && m3.BaseColorFactor == heroMat.BaseColorFactor, "dual-root material guid-only");
        Check(ForwardPbrRenderer.TryLoadMaterial(db, assetsDir, AssetRef<PbrMaterial>.FromKeyAndGuid("Materials/Hero.mat", null),
            out PbrMaterial m4, out _, out _) && m4.BaseColorFactor == heroMat.BaseColorFactor, "dual-root material path-only");
        Check(!ForwardPbrRenderer.TryLoadMaterial(db, assetsDir, AssetRef<PbrMaterial>.FromKeyAndGuid(null, Guid.NewGuid().ToString()), out _, out _, out _) &&
            !ForwardPbrRenderer.TryLoadMaterial(db, assetsDir, AssetRef<PbrMaterial>.FromKeyAndGuid("Materials/Missing.mat", null), out _, out _, out _) &&
            !ForwardPbrRenderer.TryLoadMaterial(db, assetsDir, default, out _, out _, out _),
            "missing/empty material references must fail closed without throwing");

        // Cache identity keeps GUID semantics: stale path+guid and guid-only share one entry; path-only differs.
        Check(ForwardPbrRenderer.ReferenceCacheKey(AssetRef<PbrMaterial>.FromKeyAndGuid("Materials/Old.mat", heroMatGuid)) ==
            ForwardPbrRenderer.ReferenceCacheKey(AssetRef<PbrMaterial>.FromKeyAndGuid(null, heroMatGuid)) &&
            ForwardPbrRenderer.ReferenceCacheKey(AssetRef<PbrMaterial>.FromKeyAndGuid("Materials/Hero.mat", heroMatGuid)) !=
            ForwardPbrRenderer.ReferenceCacheKey(AssetRef<PbrMaterial>.FromKeyAndGuid("Materials/Hero.mat", null)),
            "reference cache identity keeps full AssetRef semantics");

        // Hot reload: rewriting the resolved material changes data + stamp; moving a texture rebinds by GUID.
        var heroMatReloaded = new PbrMaterial
        {
            BaseColorFactor = new Vector4(0.2f, 0.3f, 0.9f, 1f),
            MetallicFactor = 0.75f,
            RoughnessFactor = 0.3f,
        };
        File.WriteAllBytes(heroMatPath, PbrMaterial.GeneratedCodec.Encode(heroMatReloaded, heroMatGuid));
        File.SetLastWriteTimeUtc(heroMatPath, DateTime.UtcNow.AddSeconds(5));
        Check(ForwardPbrRenderer.TryLoadMaterial(db, assetsDir, AssetRef<PbrMaterial>.FromKeyAndGuid(null, heroMatGuid),
            out PbrMaterial reloaded, out _, out long stamp2) &&
            reloaded.BaseColorFactor == heroMatReloaded.BaseColorFactor && reloaded.MetallicFactor == 0.75f && stamp2 != stamp1,
            "material hot reload must return new data and stamp");

        Directory.CreateDirectory(Path.Combine(assetsDir, "Textures", "Moved"));
        string movedTexPath = Path.Combine(assetsDir, "Textures", "Moved", "Albedo.tex");
        File.Move(texPath, movedTexPath);
        var movedEntry = AssetArtifactEntry.Create(albedoGuid, "Textures/Moved/Albedo.tex", "Textures/Albedo.png",
            "builtin.png", 1, "any", Sha256Hex(pngPlaceholder), string.Empty, Sha256Hex(catx), catx.Length);
        new AssetArtifactManifest(new[] { movedEntry }).Save(proj);
        Check(ForwardPbrRenderer.TryResolveReferencePath(db, assetsDir, "Textures/Albedo.png", albedoGuid, out rel, out full) &&
            rel == "Textures/Moved/Albedo.tex" && full == movedTexPath, "moved texture must rebind by GUID");

        // ---- Single-root export layout: <export>/CAAssets only (no CAResources, no AssetArtifacts.json) ----
        string exportProj = Directory.CreateDirectory(Path.Combine(root, "export-" + Guid.NewGuid().ToString("N")[..8])).FullName;
        string exportRoot = Directory.CreateDirectory(Path.Combine(exportProj, "CAAssets")).FullName;
        Directory.CreateDirectory(Path.Combine(exportRoot, "Materials"));
        Directory.CreateDirectory(Path.Combine(exportRoot, "Textures"));
        File.Copy(heroMatPath, Path.Combine(exportRoot, "Materials", "Hero.mat"));
        File.Copy(movedTexPath, Path.Combine(exportRoot, "Textures", "Albedo.tex"));
        Check(ForwardPbrRenderer.TryResolveReferencePath(db, exportRoot, "Textures/Albedo.tex", albedoGuid, out rel, out full) &&
            rel == "Textures/Albedo.tex" && full == Path.Combine(exportRoot, "Textures", "Albedo.tex"),
            "single-root exported .tex+guid path fallback");
        Check(ForwardPbrRenderer.TryResolveReferencePath(db, exportRoot, null, heroMatGuid, out rel, out full) &&
            rel == "Materials/Hero.mat", "single-root embedded-header material guid-only");
        Check(ForwardPbrRenderer.TryLoadMaterial(db, exportRoot, AssetRef<PbrMaterial>.FromKeyAndGuid("Materials/Hero.mat", heroMatGuid),
            out PbrMaterial mExported, out _, out _) && mExported.BaseColorFactor == heroMatReloaded.BaseColorFactor,
            "single-root exported material path+guid (single-candidate self-claim resolution)");
        Check(ForwardPbrRenderer.TryLoadMaterial(db, exportRoot, AssetRef<PbrMaterial>.FromKeyAndGuid("Materials/Old.mat", heroMatGuid),
            out PbrMaterial m5, out _, out _) && m5.BaseColorFactor == heroMatReloaded.BaseColorFactor,
            "single-root material stale path + embedded guid");
        Check(ForwardPbrRenderer.TryLoadMaterial(db, exportRoot, AssetRef<PbrMaterial>.FromKeyAndGuid("Materials/Hero.mat", null),
            out PbrMaterial m6, out _, out _) && m6.MetallicFactor == 0.75f, "single-root material path-only");

        // ---- Single-root embedded-header .mat must resolve cleanly via AssetDatabase (no false self-conflict) ----
        var singleRootRes = db.ResolveReference(exportRoot, "Materials/Hero.mat", heroMatGuid);
        Check(singleRootRes != null && singleRootRes.Kind == AssetReferenceResolutionKind.ResolvedByGuid &&
            singleRootRes.ResolvedPath == "Materials/Hero.mat",
            $"single-root .mat ResolveReference must return ResolvedByGuid without self-conflict: kind={singleRootRes?.Kind}");

        // ---- Conflict: duplicate embedded-header GUIDs (two distinct paths) must fail closed without throwing ----
        string conflictRoot = Directory.CreateDirectory(Path.Combine(root, "conflict-" + Guid.NewGuid().ToString("N")[..8], "CAAssets")).FullName;
        string dupGuid = Guid.NewGuid().ToString();
        File.WriteAllBytes(Path.Combine(conflictRoot, "A.mat"), PbrMaterial.GeneratedCodec.Encode(new PbrMaterial(), dupGuid));
        File.WriteAllBytes(Path.Combine(conflictRoot, "B.mat"), PbrMaterial.GeneratedCodec.Encode(new PbrMaterial(), dupGuid));
        Check(!ForwardPbrRenderer.TryResolveReferencePath(db, conflictRoot, "A.mat", dupGuid, out _, out _) &&
            !ForwardPbrRenderer.TryLoadMaterial(db, conflictRoot, AssetRef<PbrMaterial>.FromKeyAndGuid(null, dupGuid), out _, out _, out _),
            "conflicting duplicate material GUID must fail closed without throwing");

        // ---- Conflict: dual-root CAResources/Hero.mat + CAAssets/Hero.mat sharing same GUID must ALSO fail closed ----
        string dualConflictProj = Directory.CreateDirectory(Path.Combine(root, "dual-conflict-" + Guid.NewGuid().ToString("N")[..8])).FullName;
        string dualSrc = Directory.CreateDirectory(Path.Combine(dualConflictProj, "CAResources", "Materials")).FullName;
        string dualAssets = Directory.CreateDirectory(Path.Combine(dualConflictProj, "CAAssets", "Materials")).FullName;
        string dualDupGuid = Guid.NewGuid().ToString();
        byte[] dupMatBytes = PbrMaterial.GeneratedCodec.Encode(new PbrMaterial(), dualDupGuid);
        File.WriteAllBytes(Path.Combine(dualAssets, "Hero.mat"), dupMatBytes);
        File.WriteAllBytes(Path.Combine(dualSrc, "Hero.mat"), dupMatBytes);
        new AssetArtifactManifest(Array.Empty<AssetArtifactEntry>()).Save(dualConflictProj);
        var dualConflictRes = db.ResolveReference(dualConflictProj, "Materials/Hero.mat", dualDupGuid);
        Check(dualConflictRes != null && dualConflictRes.Kind == AssetReferenceResolutionKind.Conflict &&
            !ForwardPbrRenderer.TryResolveReferencePath(db, dualConflictProj, "Materials/Hero.mat", dualDupGuid, out _, out _),
            $"dual-root CAResources/CAAssets duplicate GUID must fail closed: kind={dualConflictRes?.Kind}");
    }

    private static string FindRepoRoot()
    {
        string cur = AppContext.BaseDirectory;
        while (!string.IsNullOrEmpty(cur))
        {
            if (File.Exists(Path.Combine(cur, "Tools", "check_assets.py"))) return cur;
            cur = Path.GetDirectoryName(cur);
        }
        throw new DirectoryNotFoundException("Cannot locate repo root");
    }

    private static int CountOccurrences(string text, string needle)
    {
        int count = 0;
        int index = 0;
        while (index < text.Length)
        {
            int hit = text.IndexOf(needle, index, StringComparison.Ordinal);
            if (hit < 0) break;
            ++count;
            index = hit + needle.Length;
        }
        return count;
    }

    // Column-vector M * v, exactly like HLSL/Slang mul(M, v) in the skinned shaders.
    private static Vector4 MulColumn(Matrix4x4 m, Vector4 v)
    {
        return new Vector4(
            m.M11 * v.X + m.M12 * v.Y + m.M13 * v.Z + m.M14 * v.W,
            m.M21 * v.X + m.M22 * v.Y + m.M23 * v.Z + m.M24 * v.W,
            m.M31 * v.X + m.M32 * v.Y + m.M33 * v.Z + m.M34 * v.W,
            m.M41 * v.X + m.M42 * v.Y + m.M43 * v.Z + m.M44 * v.W);
    }

    private static void SkinnedDraw_ContractAndUploadHelpers()
    {
        Check(ForwardPbrRenderer.DefaultSkinnedForwardShaderPath == "Shaders/ForwardPbrSkinned" &&
              ForwardPbrRenderer.DefaultSkinnedShadowShaderPath == "Shaders/ShadowDepthSkinned" &&
              ForwardPbrRenderer.SkinnedForwardParamBlockName == "pbrSkinnedParams" &&
              ForwardPbrRenderer.SkinnedShadowParamBlockName == "shadowSkinnedParams",
              "skinned shader path/param-block constants");

        Matrix4x4[] mats =
        {
            Matrix4x4.CreateTranslation(1f, 2f, 3f),
            Matrix4x4.CreateScale(2f, 3f, 4f),
        };
        var material = AssetRef<PbrMaterial>.FromKeyAndGuid("Materials/Hero.mat", Guid.NewGuid().ToString());
        var draw = new ForwardPbrSkinnedDraw("Hero.mesh", null, Matrix4x4.CreateTranslation(4f, 5f, 6f), material, mats);
        Check(draw.MeshKey == "Hero.mesh" && draw.Mesh == null && draw.Model.M41 == 4f &&
              draw.Material.Key == "Materials/Hero.mat" && draw.CpuSkinMatrices.Length == 2,
              "ForwardPbrSkinnedDraw exposes pure-data fields");
        var copy = draw with { MeshKey = "Other.mesh" };
        Check(copy.MeshKey == "Other.mesh" && draw.MeshKey == "Hero.mesh", "ForwardPbrSkinnedDraw record with-copy");
        Check(draw == new ForwardPbrSkinnedDraw(draw.MeshKey, draw.Mesh, draw.Model, draw.Material, mats),
              "ForwardPbrSkinnedDraw record value equality");
        var emptyDraw = default(ForwardPbrSkinnedDraw);
        Check(emptyDraw.MeshKey == null && emptyDraw.Mesh == null && emptyDraw.CpuSkinMatrices.IsEmpty,
              "default ForwardPbrSkinnedDraw is safe (empty matrices)");

        var destination = new Matrix4x4[2];
        uint uploaded = ForwardPbrRenderer.PackSkinMatricesForUpload(mats, destination);
        Check(uploaded == 2u && destination[0] == Matrix4x4.Transpose(mats[0]) &&
              destination[1] == Matrix4x4.Transpose(mats[1]),
              "PackSkinMatricesForUpload transposes each CPU row-vector matrix exactly once");
        Check(destination[0] != mats[0], "asymmetric translation matrix must actually be transposed");
        Vector4 transformed = MulColumn(destination[0], new Vector4(0f, 0f, 0f, 1f));
        Check(MathF.Abs(transformed.X - 1f) < 1e-5f && MathF.Abs(transformed.Y - 2f) < 1e-5f &&
              MathF.Abs(transformed.Z - 3f) < 1e-5f && MathF.Abs(transformed.W - 1f) < 1e-5f,
              "uploaded transpose matches shader mul(M, v) column-vector convention");

        var identityDestination = new Matrix4x4[1];
        uint identityCount = ForwardPbrRenderer.PackSkinMatricesForUpload(ReadOnlySpan<Matrix4x4>.Empty, identityDestination);
        Check(identityCount == 1u && identityDestination[0] == Matrix4x4.Identity,
              "empty skin matrix slice safely falls back to one identity slot");
        bool threwSmall = false;
        try { ForwardPbrRenderer.PackSkinMatricesForUpload(mats, new Matrix4x4[1]); }
        catch (ArgumentException) { threwSmall = true; }
        Check(threwSmall, "too-small staging slice must throw ArgumentException");

        Check(ForwardPbrRenderer.InitialSkinMatrixCapacity == 256 &&
              ForwardPbrRenderer.InitialSkinnedObjectCapacity == 64, "initial skinned capacities 256 / 64");
        Check(ForwardPbrRenderer.NextBufferCapacity(0, 1, ForwardPbrRenderer.InitialSkinMatrixCapacity) == 256 &&
              ForwardPbrRenderer.NextBufferCapacity(0, 300, ForwardPbrRenderer.InitialSkinMatrixCapacity) == 300,
              "initial capacity honors max(initial, required)");
        Check(ForwardPbrRenderer.NextBufferCapacity(256, 256, 256) == 256,
              "capacity stays stable whenever required fits");
        Check(ForwardPbrRenderer.NextBufferCapacity(256, 257, 256) == 512 &&
              ForwardPbrRenderer.NextBufferCapacity(512, 600, 256) == 1024 &&
              ForwardPbrRenderer.NextBufferCapacity(256, 300, 256) == 512,
              "capacity grows geometrically 256 -> 512 -> 1024 (2x next=max(required, cur*2))");

        // Unskinned fallback stream must emit zero weights so PbrEvaluateSkinMatrix yields identity
        // even when CpuSkinMatrices contains non-identity joint 0.
        var buildIdentityMethod = typeof(ForwardPbrRenderer).GetMethod(
            "BuildIdentitySkinStream",
            System.Reflection.BindingFlags.NonPublic | System.Reflection.BindingFlags.Static);
        Check(buildIdentityMethod != null, "ForwardPbrRenderer.BuildIdentitySkinStream exists");
        byte[] identityStream = (byte[])buildIdentityMethod.Invoke(null, new object[] { 2 });
        Check(identityStream != null && identityStream.Length == 2 * (int)Mesh.SkinStreamStride &&
              identityStream.All(b => b == 0),
              "BuildIdentitySkinStream must zero all weights so unskinned meshes never bind to joint 0");
    }

    private static void SkinnedShaders_AndPkg03_AndEditorNoExternalBrowser()
    {
        string[] renderingRefs = typeof(ForwardPbrRenderer).Assembly.GetReferencedAssemblies()
            .Select(a => a.Name ?? string.Empty).ToArray();
        Check(!renderingRefs.Contains("Cascaded.Animation"),
            "Cascaded.Rendering.dll must have zero static reference to Cascaded.Animation: " + string.Join(",", renderingRefs));

        var editorAssembly = typeof(Scripting.Managed.Editor.EditorHostBootstrap).Assembly;
        Check(editorAssembly.GetName().Name == "Scripting.Editor", "EditorHostBootstrap lives in Scripting.Editor");
        string[] editorRefs = editorAssembly.GetReferencedAssemblies()
            .Select(a => a.Name ?? string.Empty).ToArray();
        Check(!editorRefs.Contains("Cascaded.Rendering") && !editorRefs.Contains("Cascaded.Animation"),
            "Scripting.Editor.dll must have zero static reference to Rendering/Animation: " + string.Join(",", editorRefs));

        string repo = FindRepoRoot();
        string shaderDir = Path.Combine(repo, "Packages", "Rendering", "Resources", "Shaders");
        string common = File.ReadAllText(Path.Combine(shaderDir, "PbrCommon.hslang"));
        string forward = File.ReadAllText(Path.Combine(shaderDir, "ForwardPbr.slang"));
        string forwardSkinned = File.ReadAllText(Path.Combine(shaderDir, "ForwardPbrSkinned.slang"));
        string shadowSkinned = File.ReadAllText(Path.Combine(shaderDir, "ShadowDepthSkinned.slang"));
        Check(common.Contains("struct PbrSkinnedObjectData") && common.Contains("skinInfo") &&
              common.Contains("PbrCofactor3x3") && common.Contains("det < 0.0") &&
              common.Contains("PbrEvaluateSkinMatrix") && common.Contains("PbrShadeSurface"),
            "PbrCommon.hslang provides shared skinning + signed cofactor + PBR shading helpers");
        string protocolMd = File.ReadAllText(Path.Combine(repo, "Scripting", "Managed", "Editor", "PROTOCOL.md"));
        string protocolTs = File.ReadAllText(Path.Combine(repo, "EditorWeb", "src", "protocol.ts"));
        Check(protocolMd.Contains("`set-cef-mode`") && protocolTs.Contains("'set-cef-mode'") &&
              protocolMd.Contains("`anim-inspect`") && protocolTs.Contains("'anim-inspect'"),
            "PROTOCOL.md and EditorWeb/src/protocol.ts mirror set-cef-mode and anim-inspect");
        Check(forward.Contains("PbrShadeSurface("), "ForwardPbr.slang reuses shared PbrShadeSurface");
        Check(forwardSkinned.Contains("struct PbrSkinnedParameters") &&
              forwardSkinned.Contains("ParameterBlock<PbrSkinnedParameters> pbrSkinnedParams") &&
              forwardSkinned.Contains("skinMatrices") && forwardSkinned.Contains("BLENDINDICES") &&
              forwardSkinned.Contains("BLENDWEIGHT") && forwardSkinned.Contains("PbrEvaluateSkinMatrix") &&
              forwardSkinned.Contains("PbrCofactor3x3") && forwardSkinned.Contains("PbrShadeSurface("),
            "ForwardPbrSkinned.slang independent parameter block + skinning streams + shading call");
        Check(shadowSkinned.Contains("struct ShadowSkinnedParameters") &&
              shadowSkinned.Contains("ParameterBlock<ShadowSkinnedParameters> shadowSkinnedParams") &&
              shadowSkinned.Contains("skinMatrices") && shadowSkinned.Contains("BLENDINDICES") &&
              shadowSkinned.Contains("BLENDWEIGHT") && shadowSkinned.Contains("PbrEvaluateSkinMatrix") &&
              shadowSkinned.Contains("discard"),
            "ShadowDepthSkinned.slang independent parameter block + AlphaTest discard");

        string renderingCsproj = File.ReadAllText(Path.Combine(repo, "Packages", "Rendering", "Cascaded.Rendering.csproj"));
        Check(!renderingCsproj.Contains("Cascaded.Animation"), "Cascaded.Rendering.csproj must not reference Cascaded.Animation");
        string editorCsproj = File.ReadAllText(Path.Combine(repo, "Scripting", "Editor", "Scripting.Editor.csproj"));
        Check(!editorCsproj.Contains("Cascaded.Rendering") && !editorCsproj.Contains("Packages\\Rendering"),
            "Scripting.Editor.csproj must not reference Packages/Rendering");
        string managedCsproj = File.ReadAllText(Path.Combine(repo, "Scripting", "Managed", "Scripting.Managed.csproj"));
        Check(!managedCsproj.Contains("Cascaded.Rendering") && !managedCsproj.Contains("Packages\\Rendering"),
            "Scripting.Managed.csproj must not reference Packages/Rendering");

        string editorDir = Path.Combine(repo, "Scripting", "Managed", "Editor");
        string shell = File.ReadAllText(Path.Combine(editorDir, "ImGuiEditorShell.cs"));
        Check(!shell.Contains("OpenAnimTopologyUrl"), "ImGuiEditorShell must not define OpenAnimTopologyUrl");
        Check(!shell.Contains("ProcessStartInfo(url)") && !shell.Contains("ProcessStartInfo(topologyUrl)"),
            "no generic URL external-browser launch remains");
        int shellExternalShell = CountOccurrences(shell, "UseShellExecute = true");
        Check(shellExternalShell == 2,
            "ImGuiEditorShell must keep exactly 2 UseShellExecute=true calls (RevealAsset + OpenPublishDirectory), got " + shellExternalShell);
        Check(shell.Contains("\"内置只读动画拓扑图\"") && shell.Contains("\"视图\"") &&
              shell.Contains("SwitchCefPanelMode") && shell.Contains("EnsureAssetPanelVisible"),
            "View menu + shared mode switch helper present");
        Check(shell.Contains("AnimOpenTopology") && shell.Contains("AnimBackToAssets") &&
              shell.Contains("在内置面板查看拓扑图") && shell.Contains("切回资产浏览器"),
            "anim monitor provides embedded topology + back-to-assets buttons");
        Check(shell.Contains("\"editor.panel.mode\"") && shell.Contains("menu_view_rect") &&
              shell.Contains("menu_view_anim_graph_rect") && shell.Contains("anim_monitor_open_topology_rect") &&
              shell.Contains("anim_monitor_back_assets_rect"),
            "CommandBus editor.panel.mode + UI rect readouts present");
        foreach (string csFile in Directory.GetFiles(editorDir, "*.cs"))
        {
            string text = File.ReadAllText(csFile);
            Check(!text.Contains("OpenAnimTopologyUrl"), Path.GetFileName(csFile) + " must not open anim-graph externally");
        }
        string cefHost = File.ReadAllText(Path.Combine(editorDir, "CefPanelHost.cs"));
        Check(cefHost.Contains("internal enum PanelMode") && cefHost.Contains("AnimGraphPagePath") &&
              cefHost.Contains("AssetsModeKey") && cefHost.Contains("AnimGraphModeKey") &&
              cefHost.Contains("cef_mode\", CurrentModeKey"),
            "CefPanelHost owns PanelMode single source of truth + cef_mode readout");
        Check(!cefHost.Contains("\"cef\")"), "cef_mode readout no longer hard-coded to legacy cef value");
        string editorService = File.ReadAllText(Path.Combine(editorDir, "EditorService.cs"));
        Check(editorService.Contains("\"/anim-graph.html\"") && editorService.Contains("s_animGraphStaticErrorLogged") &&
              editorService.Contains("command.Name == \"set-cef-mode\""),
            "EditorService adds /anim-graph.html 503 diagnostic page + set-cef-mode dispatch");

        string webDir = Path.Combine(repo, "EditorWeb");
        string animHtml = File.ReadAllText(Path.Combine(webDir, "anim-graph.html"));
        string animTs = File.ReadAllText(Path.Combine(webDir, "src", "anim-graph.ts"));
        Check(animHtml.Contains("id=\"anim-back-assets\"") && animHtml.Contains("返回资产浏览器"),
            "anim-graph.html top bar has back-to-assets button");
        Check(animTs.Contains("anim-back-assets") && animTs.Contains("set-cef-mode") &&
              animTs.Contains("mode: 'assets'") && animTs.Contains("pendingModeRequestId") &&
              !animTs.Contains("window.open") && !animTs.Contains("location.href"),
            "anim-graph.ts sends standard set-cef-mode command without external navigation");
    }

    private static void EditorProtocol_SetCefMode_AndCefPanelHostMode()
    {
        bool parsed = Scripting.Managed.Editor.EditorProtocol.TryParse(
            "{\"type\":\"command\",\"requestId\":7,\"command\":\"set-cef-mode\",\"args\":{\"mode\":\"assets\"}}",
            out Scripting.Managed.Editor.EditorInbound inbound, out int requestId, out string code, out string message);
        Check(parsed && requestId == 7 && code == string.Empty && inbound.Command.Name == "set-cef-mode" &&
              inbound.Command.CefMode == "assets", "set-cef-mode assets parses: " + message);

        parsed = Scripting.Managed.Editor.EditorProtocol.TryParse(
            "{\"type\":\"command\",\"requestId\":8,\"command\":\"set-cef-mode\",\"args\":{\"mode\":\" ANIM-GRAPH \"}}",
            out inbound, out requestId, out code, out message);
        Check(parsed && inbound.Command.CefMode == "anim-graph", "set-cef-mode anim-graph normalizes case/space");

        Check(!Scripting.Managed.Editor.EditorProtocol.TryParse(
                  "{\"type\":\"command\",\"requestId\":9,\"command\":\"set-cef-mode\"}",
                  out _, out requestId, out code, out _) &&
              code == Scripting.Managed.Editor.EditorProtocol.ErrorBadMessage && requestId == 9,
            "set-cef-mode without args = E_BAD_MESSAGE");
        Check(!Scripting.Managed.Editor.EditorProtocol.TryParse(
                  "{\"type\":\"command\",\"requestId\":10,\"command\":\"set-cef-mode\",\"args\":{}}",
                  out _, out _, out code, out _) &&
              code == Scripting.Managed.Editor.EditorProtocol.ErrorInvalidArg,
            "set-cef-mode missing args.mode = E_INVALID_ARG");
        Check(!Scripting.Managed.Editor.EditorProtocol.TryParse(
                  "{\"type\":\"command\",\"requestId\":11,\"command\":\"set-cef-mode\",\"args\":{\"mode\":3}}",
                  out _, out _, out code, out _) &&
              code == Scripting.Managed.Editor.EditorProtocol.ErrorInvalidArg,
            "set-cef-mode non-string mode = E_INVALID_ARG");
        Check(!Scripting.Managed.Editor.EditorProtocol.TryParse(
                  "{\"type\":\"command\",\"requestId\":12,\"command\":\"set-cef-mode\",\"args\":{\"mode\":\"other\"}}",
                  out _, out _, out code, out _) &&
              code == Scripting.Managed.Editor.EditorProtocol.ErrorInvalidArg,
            "set-cef-mode invalid mode = E_INVALID_ARG");

        string resultJson = Scripting.Managed.Editor.EditorProtocol.BuildSetCefModeResult(13, "anim-graph");
        using (System.Text.Json.JsonDocument doc = System.Text.Json.JsonDocument.Parse(resultJson))
        {
            var root = doc.RootElement;
            Check(root.GetProperty("type").GetString() == "result" && root.GetProperty("requestId").GetInt32() == 13 &&
                  root.GetProperty("ok").GetBoolean() &&
                  root.GetProperty("value").GetProperty("mode").GetString() == "anim-graph",
                "BuildSetCefModeResult envelope {type:result,requestId,ok,value:{mode}}");
        }

        string oldUrl = Environment.GetEnvironmentVariable(Scripting.Managed.Editor.CefPanelHost.UrlVariable);
        string oldPort = Environment.GetEnvironmentVariable("CASCADED_EDITOR_PORT");
        try
        {
            Environment.SetEnvironmentVariable(Scripting.Managed.Editor.CefPanelHost.UrlVariable, null);
            Environment.SetEnvironmentVariable("CASCADED_EDITOR_PORT", "18399");
            Scripting.Managed.Editor.CefPanelHost.SetMode(Scripting.Managed.Editor.CefPanelHost.PanelMode.AssetBrowser);
            Check(Scripting.Managed.Editor.CefPanelHost.CurrentModeKey == "assets" &&
                  Scripting.Managed.Editor.CefPanelHost.ResolveUrl() == "http://localhost:18399/assets.html",
                "default CefPanelHost mode resolves /assets.html: " + Scripting.Managed.Editor.CefPanelHost.ResolveUrl());
            Check(Scripting.Managed.Editor.CefPanelHost.SetMode(Scripting.Managed.Editor.CefPanelHost.PanelMode.AnimGraph),
                "SetMode(AnimGraph) reports a change");
            Check(!Scripting.Managed.Editor.CefPanelHost.SetMode(Scripting.Managed.Editor.CefPanelHost.PanelMode.AnimGraph),
                "SetMode(AnimGraph) repeated reports no change");
            Check(Scripting.Managed.Editor.CefPanelHost.CurrentMode == Scripting.Managed.Editor.CefPanelHost.PanelMode.AnimGraph &&
                  Scripting.Managed.Editor.CefPanelHost.CurrentModeKey == "anim-graph" &&
                  Scripting.Managed.Editor.CefPanelHost.ResolveUrl() == "http://localhost:18399/anim-graph.html",
                "AnimGraph mode resolves /anim-graph.html: " + Scripting.Managed.Editor.CefPanelHost.ResolveUrl());
            var shellSnapshot = Scripting.Managed.Editor.CefPanelHost.AgentShellSnapshot();
            Check(shellSnapshot.ContainsKey("cef_mode") && (string)shellSnapshot["cef_mode"] == "anim-graph" &&
                  shellSnapshot.ContainsKey("cef_url"), "CefPanelHost AgentShellSnapshot exposes cef_mode/cef_url");

            Environment.SetEnvironmentVariable(Scripting.Managed.Editor.CefPanelHost.UrlVariable, "http://127.0.0.1:9/custom.html");
            Check(Scripting.Managed.Editor.CefPanelHost.ResolveUrl() == "http://127.0.0.1:9/custom.html",
                "CASCADED_CEF_PANEL_URL override wins in AnimGraph mode");
            Environment.SetEnvironmentVariable(Scripting.Managed.Editor.CefPanelHost.UrlVariable, null);
            Check(Scripting.Managed.Editor.CefPanelHost.SetMode(Scripting.Managed.Editor.CefPanelHost.PanelMode.AssetBrowser) &&
                  Scripting.Managed.Editor.CefPanelHost.ResolveUrl() == "http://localhost:18399/assets.html",
                "switching back to AssetBrowser resolves /assets.html");
        }
        finally
        {
            Scripting.Managed.Editor.CefPanelHost.SetMode(Scripting.Managed.Editor.CefPanelHost.PanelMode.AssetBrowser);
            Environment.SetEnvironmentVariable(Scripting.Managed.Editor.CefPanelHost.UrlVariable, oldUrl);
            Environment.SetEnvironmentVariable("CASCADED_EDITOR_PORT", oldPort);
        }
    }

    private static void MultiLight_EnvironmentLighting_AndHdrLayouts(string root)
    {
        // RENDER-03 B1: GPU uniform layout sizes must stay exact (320 B / 64 B).
        Check(System.Runtime.InteropServices.Marshal.SizeOf<ForwardPbrRenderer.SceneLightUniform>() == 320 &&
              ForwardPbrRenderer.SceneLightUniform.Stride == 320u,
              "SceneLightUniform size/stride must be exactly 320 bytes");
        Check(System.Runtime.InteropServices.Marshal.SizeOf<ForwardPbrRenderer.LocalLightUniform>() == 64 &&
              ForwardPbrRenderer.LocalLightUniform.Stride == 64u,
              "LocalLightUniform size/stride must be exactly 64 bytes");
        Check(ForwardPbrRenderer.MaxLocalLights == 32, "MaxLocalLights must be 32");

        var registry = new SceneComponentRegistry();
        RenderingSceneComponents.Register(registry);
        Check(registry.Find(PointLight.ComponentId) != null &&
              registry.Find(SpotLight.ComponentId) != null &&
              registry.Find(EnvironmentLighting.ComponentId) != null,
              "PointLight/SpotLight/EnvironmentLighting registered via RenderingSceneComponents.Register");

        var scene = Scene.Create("MultiLightFixture");
        var envEnt = scene.AddEntity("Env");
        envEnt.AddComponent(new EnvironmentLighting
        {
            SkyZenithColor = new Vector3(0.12f, 0.28f, 0.65f),
            SkyHorizonColor = new Vector3(0.60f, 0.72f, 0.88f),
            GroundColor = new Vector3(0.15f, 0.12f, 0.10f),
            EnvironmentIntensity = 1.25f,
            SunDiskSize = 0.03f,
            RenderSky = true,
            Exposure = 1.35f,
            BloomThreshold = 1.1f,
            BloomIntensity = 0.25f,
        }, registry);

        var parent = scene.AddEntity("RigParent");
        parent.Transform.Position = SceneValues.Vec(5f, 0f, 0f);
        parent.Transform.Rotation = SceneValues.Vec(0f, MathF.PI / 2f, 0f);

        var childSpot = scene.AddEntity("ChildSpot");
        childSpot.SetRawComponent(SceneParentLinks.ComponentId, new SceneComponentData(
            SceneParentLinks.ComponentId, 1,
            System.Text.Json.JsonDocument.Parse("{\"ParentId\":\"" + parent.Id + "\"}").RootElement.Clone()));
        childSpot.Transform.Position = SceneValues.Vec(0f, 2f, -1f);
        childSpot.AddComponent(new SpotLight
        {
            Color = new Vector3(0.2f, 0.5f, 1.0f),
            Intensity = 15f,
            Range = 18f,
            InnerConeDegrees = 15f,
            OuterConeDegrees = 30f,
            Enabled = true,
        }, registry);

        var childPoint = scene.AddEntity("ChildPoint");
        childPoint.SetRawComponent(SceneParentLinks.ComponentId, new SceneComponentData(
            SceneParentLinks.ComponentId, 1,
            System.Text.Json.JsonDocument.Parse("{\"ParentId\":\"" + parent.Id + "\"}").RootElement.Clone()));
        childPoint.Transform.Position = SceneValues.Vec(0f, 1f, 2f);
        childPoint.AddComponent(new PointLight
        {
            Color = new Vector3(1f, 0.4f, 0.1f),
            Intensity = 9f,
            Range = 12f,
            Enabled = true,
        }, registry);

        var disabled = scene.AddEntity("DisabledPoint");
        disabled.AddComponent(new PointLight { Enabled = false, Intensity = 10f, Range = 10f }, registry);
        var zeroRange = scene.AddEntity("ZeroRangePoint");
        zeroRange.AddComponent(new PointLight { Enabled = true, Intensity = 10f, Range = 0f }, registry);

        bool rejectedPointNaN = false;
        try { scene.AddEntity("BadPt").AddComponent(new PointLight { Range = float.NaN }, registry); }
        catch (InvalidDataException) { rejectedPointNaN = true; }
        Check(rejectedPointNaN, "NaN PointLight field rejected");
        bool rejectedEnvNaN = false;
        try { scene.AddEntity("BadEnv").AddComponent(new EnvironmentLighting { Exposure = float.PositiveInfinity }, registry); }
        catch (InvalidDataException) { rejectedEnvNaN = true; }
        Check(rejectedEnvNaN, "Infinity EnvironmentLighting field rejected");

        string path = Path.Combine(root, "MultiLightFixture.scene");
        SceneCodec.Save(scene, path);
        Scene loaded = SceneCodec.Load(path);
        ForwardPbrRenderer.ResolveEnvironmentLighting(loaded, registry, out EnvironmentLighting loadedEnv, out bool hasEnv);
        Check(hasEnv && loadedEnv.RenderSky && MathF.Abs(loadedEnv.Exposure - 1.35f) < 1e-5f &&
              MathF.Abs(loadedEnv.BloomIntensity - 0.25f) < 1e-5f,
              "EnvironmentLighting round-trip");

        var worlds = SceneTransformMath.SolveWorldMatrices(loaded);
        var collected = new ForwardPbrRenderer.LocalLightUniform[ForwardPbrRenderer.MaxLocalLights];
        int count = ForwardPbrRenderer.CollectLocalLights(loaded, registry, worlds, collected);
        Check(count == 2, $"Expected 2 active local lights (excluding disabled/zero-range), got {count}");
        var expectedSpotWorld = worlds[loaded.FindEntity(childSpot.Id).Id];
        Vector3 expectedSpotPos = expectedSpotWorld.Translation;
        Vector3 expectedSpotDir = ForwardPbrMath.GetWorldLightDirection(expectedSpotWorld);
        Check(MathF.Abs(collected[0].DirectionType.W - 1f) < 1e-5f &&
              Vector3.Distance(new Vector3(collected[0].PositionRange.X, collected[0].PositionRange.Y, collected[0].PositionRange.Z), expectedSpotPos) < 1e-4f &&
              Vector3.Distance(new Vector3(collected[0].DirectionType.X, collected[0].DirectionType.Y, collected[0].DirectionType.Z), expectedSpotDir) < 1e-4f,
              "Child SpotLight world position and world direction follow parent hierarchy");
        var expectedPointWorld = worlds[loaded.FindEntity(childPoint.Id).Id];
        Check(MathF.Abs(collected[1].DirectionType.W) < 1e-5f &&
              Vector3.Distance(new Vector3(collected[1].PositionRange.X, collected[1].PositionRange.Y, collected[1].PositionRange.Z), expectedPointWorld.Translation) < 1e-4f,
              "Child PointLight world position follows parent hierarchy");

        var capScene = Scene.Create("CapLights");
        for (int i = 0; i < 40; ++i)
        {
            var e = capScene.AddEntity("L" + i);
            e.Transform.Position = SceneValues.Vec(i, 1f, 0f);
            e.AddComponent(new PointLight { Intensity = 5f, Range = 6f, Enabled = true }, registry);
        }
        int capped = ForwardPbrRenderer.CollectLocalLights(capScene, registry, SceneTransformMath.SolveWorldMatrices(capScene), collected);
        Check(capped == ForwardPbrRenderer.MaxLocalLights, $"40 lights must cap at 32, got {capped}");

        string repo = FindRepoRoot();
        string shaderDir = Path.Combine(repo, "Packages", "Rendering", "Resources", "Shaders");
        string common = File.ReadAllText(Path.Combine(shaderDir, "PbrCommon.hslang"));
        Check(common.Contains("struct PbrLocalLight") && common.Contains("PbrEvaluateLocalLights") &&
              common.Contains("PbrEvaluateSkyColor") && common.Contains("PbrEvaluateEnvironmentIbl"),
              "PbrCommon.hslang defines multi-light + procedural sky + analytic IBL helpers");
        Check(File.Exists(Path.Combine(shaderDir, "SkyAtmosphere.slang")) &&
              File.Exists(Path.Combine(shaderDir, "BloomFilter.slang")) &&
              File.Exists(Path.Combine(shaderDir, "PostProcessToneMap.slang")),
              "SkyAtmosphere, BloomFilter, and PostProcessToneMap shaders exist in Packages/Rendering");
    }
}