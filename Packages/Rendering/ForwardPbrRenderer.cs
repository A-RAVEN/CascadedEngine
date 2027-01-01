using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Numerics;
using System.Runtime.InteropServices;
using Scripting.Generated.Bindings;
using Scripting.Generated.Graph;
using Scripting.Managed;
using Scripting.Managed.Assets;
using Scripting.Managed.Scene;
using Gfx = Scripting.Generated.Bindings.GraphicsBackend;

namespace Cascaded.Rendering;

/// <summary>Camera description consumed by <see cref="ForwardPbrRenderer"/>.</summary>
public readonly record struct ForwardPbrCamera(
    Vector3 Position, Vector3 Target, Vector3 Up,
    float VerticalFovDegrees = 60f, float NearClip = 0.05f, float FarClip = 500f)
{
    public static ForwardPbrCamera Default => new(new Vector3(0f, 1.8f, 7.0f), new Vector3(0f, 0.8f, 0f), Vector3.UnitY);

    public Vector3 Forward
    {
        get
        {
            Vector3 delta = Target - Position;
            float lenSq = delta.LengthSquared();
            return lenSq > 1e-12f ? delta / MathF.Sqrt(lenSq) : -Vector3.UnitZ;
        }
    }

    public ForwardPbrCamera Sanitized()
    {
        Vector3 pos = ForwardPbrMath.IsFinite(Position) ? Position : new Vector3(0f, 1.8f, 7.0f);
        Vector3 target = Target;
        if (!ForwardPbrMath.IsFinite(target) || (target - pos).LengthSquared() < 1e-8f)
            target = pos + new Vector3(0f, -0.5f, -2f);
        Vector3 up = ForwardPbrMath.IsFinite(Up) && Up.LengthSquared() > 1e-8f ? Vector3.Normalize(Up) : Vector3.UnitY;
        Vector3 forward = Vector3.Normalize(target - pos);
        if (MathF.Abs(Vector3.Dot(forward, up)) > 0.999f)
            up = MathF.Abs(forward.Y) > 0.9f ? Vector3.UnitZ : Vector3.UnitY;
        float fov = float.IsFinite(VerticalFovDegrees) ? Math.Clamp(VerticalFovDegrees, 1f, 179f) : 60f;
        float near = float.IsFinite(NearClip) && NearClip > 0f ? NearClip : 0.05f;
        float far = float.IsFinite(FarClip) && FarClip > near ? FarClip : near + 500f;
        return new ForwardPbrCamera(pos, target, up, fov, near, far);
    }

    /// <summary>Right-handed [0, 1] depth NDC view-projection, consistent with CameraProjection3D.</summary>
    public Matrix4x4 CreateViewProjection(uint width, uint height)
    {
        ForwardPbrCamera c = Sanitized();
        float aspect = width == 0 || height == 0 ? 1f : (float)width / height;
        Matrix4x4 view = Matrix4x4.CreateLookAt(c.Position, c.Target, c.Up);
        Matrix4x4 projection = Matrix4x4.CreatePerspectiveFieldOfView(
            c.VerticalFovDegrees * (MathF.PI / 180f), aspect, c.NearClip, c.FarClip);
        return view * projection;
    }
}

/// <summary>Pure CPU helpers for the main directional light shadow projection and PBR matrix upload layout.</summary>
public static class ForwardPbrMath
{
    /// <summary>Default slanted sun travel direction when no DirectionalLight component exists.</summary>
    public static readonly Vector3 DefaultLightDirection = Vector3.Normalize(new Vector3(-0.5f, -1.0f, -0.4f));

    public static bool IsFinite(Vector3 v) =>
        float.IsFinite(v.X) && float.IsFinite(v.Y) && float.IsFinite(v.Z);

    public static Vector3 NormalizeOr(Vector3 v, Vector3 fallback)
    {
        if (!IsFinite(v)) return fallback;
        float lenSq = v.LengthSquared();
        return lenSq > 1e-12f ? v / MathF.Sqrt(lenSq) : fallback;
    }

    /// <summary>Light travel direction = Transform.Rotation (Rx*Ry*Rz, row-vector) applied to local forward (0, 0, -1).</summary>
    public static Vector3 GetLightDirection(Transform transform)
    {
        if (transform == null) return DefaultLightDirection;
        Vector3 euler = SceneTransformMath.ToVector3(transform.Rotation);
        if (!IsFinite(euler)) return DefaultLightDirection;
        Matrix4x4 rotation = Matrix4x4.CreateRotationX(euler.X)
            * Matrix4x4.CreateRotationY(euler.Y)
            * Matrix4x4.CreateRotationZ(euler.Z);
        return NormalizeOr(Vector3.TransformNormal(new Vector3(0f, 0f, -1f), rotation), DefaultLightDirection);
    }

    /// <summary>
    /// Orthographic main-light view-projection with [0, 1] NDC depth (near = 0.01, far = 4*extent + 0.01)
    /// and texel snapping of the focus centre in light space to reduce shadow shimmer.
    /// </summary>
    public static Matrix4x4 CreateLightViewProjection(
        Vector3 lightTravelDirection, Vector3 focusCenter, float shadowOrthoExtent, float shadowMapSize)
    {
        Vector3 direction = NormalizeOr(lightTravelDirection, DefaultLightDirection);
        Vector3 center = IsFinite(focusCenter) ? focusCenter : Vector3.Zero;
        float extent = float.IsFinite(shadowOrthoExtent) ? Math.Clamp(shadowOrthoExtent, 0.1f, 4096f) : 15.0f;
        float mapSize = float.IsFinite(shadowMapSize) && shadowMapSize >= 1f ? shadowMapSize : 2048f;
        float distance = extent * 2.0f;
        Vector3 up = MathF.Abs(direction.Y) > 0.99f ? Vector3.UnitX : Vector3.UnitY;
        Vector3 eye = center - direction * distance;
        Matrix4x4 view = Matrix4x4.CreateLookAt(eye, center, up);

        float texelSize = (2.0f * extent) / mapSize;
        Vector3 centerInLight = Vector3.Transform(center, view);
        float snappedX = MathF.Round(centerInLight.X / texelSize) * texelSize;
        float snappedY = MathF.Round(centerInLight.Y / texelSize) * texelSize;
        float offsetX = snappedX - centerInLight.X;
        float offsetY = snappedY - centerInLight.Y;

        Matrix4x4 projection = Matrix4x4.CreateOrthographic(2.0f * extent, 2.0f * extent, 0.01f, distance * 2.0f + 0.01f);
        projection.M41 += offsetX / extent;
        projection.M42 += offsetY / extent;
        return view * projection;
    }

    /// <summary>Projects a world position through lightVP into shadow UV (v = 0 top) and [0, 1] depth.</summary>
    public static bool TryProjectToShadowUv(Matrix4x4 lightVP, Vector3 worldPosition, out Vector2 uv, out float depth)
    {
        Vector4 clip = Vector4.Transform(new Vector4(worldPosition, 1f), lightVP);
        if (MathF.Abs(clip.W) < 1e-8f)
        {
            uv = default;
            depth = 0f;
            return false;
        }
        float invW = 1f / clip.W;
        float ndcX = clip.X * invW;
        float ndcY = clip.Y * invW;
        float ndcZ = clip.Z * invW;
        uv = new Vector2(ndcX * 0.5f + 0.5f, 0.5f - ndcY * 0.5f);
        depth = ndcZ;
        return float.IsFinite(uv.X) && float.IsFinite(uv.Y) && float.IsFinite(depth);
    }

    /// <summary>
    /// Upload layout for the world normal transform. The CPU uploads inverse(model) and the shader
    /// computes mul(normalMatrix, normal) (transposed matrices use mul(M, v), see SkinnedLit).
    /// </summary>
    public static Matrix4x4 ComputeNormalMatrixUpload(Matrix4x4 model)
    {
        return Matrix4x4.Invert(model, out Matrix4x4 inverse) ? inverse : Matrix4x4.Identity;
    }
}

/// <summary>Project registration helper: IProjectRendering.RegisterPipelines -> RegisterGraph -> ForwardPbrRenderer.</summary>
public static class ForwardPbrPipelines
{
    public static void Register(RenderPipelines pipelines, Func<ForwardPbrRenderer> factory = null)
    {
        ArgumentNullException.ThrowIfNull(pipelines);
        Func<ForwardPbrRenderer> create = factory ?? (() => new ForwardPbrRenderer());
        pipelines.RegisterGraph(ViewportPurpose.Preview, () => create());
        pipelines.RegisterGraph(ViewportPurpose.Game, () => create());
    }
}

/// <summary>
/// Single-graph forward PBR renderer (RENDER-01):
///   Pass 1: 2048x2048 E_D32_SFLOAT main directional shadow depth map (no extra submits);
///   Pass 2: ForwardPbr shading sampling base color / normal / metallic-roughness / 3x3 PCF shadow.
/// Uploads ride on the same frame.Graph via ScheduleData; steady-state frames allocate zero ShaderStructs
/// and perform zero extra synchronous GPU submissions.
/// </summary>
public sealed class ForwardPbrRenderer : IViewportPipeline
{
    public const string DefaultForwardShaderPath = "Shaders/ForwardPbr";
    public const string DefaultShadowShaderPath = "Shaders/ShadowDepth";
    public const string ForwardParamBlockName = "pbrParams";
    public const string ShadowParamBlockName = "shadowParams";
    public const string ShadowDepthImageName = "forward_pbr_shadow_depth";
    public const string ShadowLinearDepthImageName = "forward_pbr_shadow_linear_depth";
    public const string ForwardDepthImageName = "forward_pbr_depth";
    public const uint ShadowMapSize = 2048;

    private const uint InitialObjectCapacity = 64;
    private const int DeferredRetireFrames = 4;
    private const int UnresolvedRetryFrames = 30;

    [StructLayout(LayoutKind.Explicit, Size = 208)]
    private struct SceneLightUniform
    {
        public const uint Stride = 208;
        [FieldOffset(0)] public Matrix4x4 ViewProj;
        [FieldOffset(64)] public Matrix4x4 LightVP;
        [FieldOffset(128)] public Vector4 CameraPosAmbientIntensity;
        [FieldOffset(144)] public Vector4 LightDirIntensity;
        [FieldOffset(160)] public Vector4 LightColorShadowTexel;
        [FieldOffset(176)] public Vector4 AmbientColorShadowDepthBias;
        [FieldOffset(192)] public Vector4 ShadowParams;
    }

    [StructLayout(LayoutKind.Explicit, Size = 160)]
    private struct ObjectUniform
    {
        public const uint Stride = 160;
        [FieldOffset(0)] public Matrix4x4 Model;
        [FieldOffset(64)] public Matrix4x4 NormalMatrix;
        [FieldOffset(128)] public Vector4 BaseColorFactor;
        [FieldOffset(144)] public Vector4 MaterialParams;
    }

    private sealed class CachedMesh
    {
        public Gfx.GPUBuffer PositionBuffer;
        public Gfx.GPUBuffer AttributeBuffer;
        public Gfx.GPUBuffer IndexBuffer;
        public int VertexCount;
        public uint IndexCount;
        public long Stamp;
    }

    private sealed class CachedTexture
    {
        public Gfx.GPUTexture Texture;
        public string ResolvedFullPath;
        public long Stamp;
        public int NextRetryFrame;
    }

    private sealed class CachedMaterial
    {
        public string CacheKey;
        public string ResolvedFullPath;
        public long Stamp;
        public int NextRetryFrame;
        public Vector4 BaseColorFactor = Vector4.One;
        public float MetallicFactor;
        public float RoughnessFactor = 0.5f;
        public float AlphaCutoff;
        public bool DoubleSided;
        public bool CastShadows = true;
        public bool ReceiveShadows = true;
        public AssetRef<Texture2D> BaseColorTexture;
        public AssetRef<Texture2D> NormalTexture;
        public AssetRef<Texture2D> MetallicRoughnessTexture;
        public Gfx.ShaderStruct ForwardParams;
        public Gfx.ShaderStruct ShadowParams;
        public Gfx.GPUTexture BoundBaseColor;
        public Gfx.GPUTexture BoundNormal;
        public Gfx.GPUTexture BoundMetallicRoughness;
        public Gfx.GPUTexture ShadowBoundBaseColor;
        public byte ShadowBinding;
        public float MaterialFlags;
    }

    private struct DrawEntry
    {
        public CachedMesh Mesh;
        public Matrix4x4 Model;
        public CachedMaterial Material;
    }

    private readonly string m_forwardShaderPath;
    private readonly string m_shadowShaderPath;
    private readonly ShaderInfo m_forwardShaderInfo;
    private readonly ShaderInfo m_shadowShaderInfo;
    private readonly Dictionary<string, CachedMesh> m_meshes = new(StringComparer.Ordinal);
    private readonly Dictionary<string, CachedTexture> m_textures = new(StringComparer.Ordinal);
    private readonly Dictionary<string, CachedMaterial> m_materials = new(StringComparer.Ordinal);
    private readonly List<DrawEntry> m_draws = new();
    private readonly Queue<(int RetireAt, Gfx.GPUBuffer Buffer)> m_retiredBuffers = new();
    private readonly Queue<(int RetireAt, Gfx.GPUTexture Texture)> m_retiredTextures = new();

    private string m_forwardStructTypeName;
    private string m_shadowStructTypeName;
    private string m_contentRoot;
    private AssetDatabase m_assetDatabase;

    private Gfx.GPUBuffer m_sceneLightBuffer;
    private Gfx.GPUBuffer m_objectBuffer;
    private Gfx.GPUBuffer m_drawIndexBuffer;
    private uint m_objectCapacity;
    private ObjectUniform[] m_stagingObjects = Array.Empty<ObjectUniform>();
    private uint[] m_drawIndices = Array.Empty<uint>();

    private Gfx.GPUTexture m_whiteTexture;
    private Gfx.GPUTexture m_flatNormalTexture;
    private Gfx.GPUTexture m_shadowFallbackTexture;

    private int m_frameCounter;
    private bool m_disposed;
    private static readonly Gfx.TextureSamplerDescriptor MaterialSampler = new()
    {
        magFilterMode = Gfx.ETextureSamplerFilterMode.eLinear,
        minFilterMode = Gfx.ETextureSamplerFilterMode.eLinear,
        mipmapFilterMode = Gfx.ETextureSamplerFilterMode.eLinear,
        addressModeU = Gfx.ETextureSamplerAddressMode.eRepeat,
        addressModeV = Gfx.ETextureSamplerAddressMode.eRepeat,
        addressModeW = Gfx.ETextureSamplerAddressMode.eRepeat,
        boarderColor = Gfx.ETextureSamplerBorderColor.eTransparentBlack,
        integerFormat = false,
    };

    private static readonly Gfx.TextureSamplerDescriptor ShadowSampler = new()
    {
        magFilterMode = Gfx.ETextureSamplerFilterMode.eNearest,
        minFilterMode = Gfx.ETextureSamplerFilterMode.eNearest,
        mipmapFilterMode = Gfx.ETextureSamplerFilterMode.eNearest,
        addressModeU = Gfx.ETextureSamplerAddressMode.eClampToEdge,
        addressModeV = Gfx.ETextureSamplerAddressMode.eClampToEdge,
        addressModeW = Gfx.ETextureSamplerAddressMode.eClampToEdge,
        boarderColor = Gfx.ETextureSamplerBorderColor.eOpaqueWhite,
        integerFormat = false,
    };

    private static readonly Gfx.GPUTextureView ShadowDepthView = new()
    {
        aspect = ETextureAspect.eDepth,
        baseMip = 0u,
        mipCount = 1u,
        baseLayer = 0u,
        layerCount = 1u,
        swizzle = new Gfx.GPUTextureSwizzle
        {
            r = EColorChannel.eR,
            g = EColorChannel.eG,
            b = EColorChannel.eB,
            a = EColorChannel.eA,
        },
    };

    private static readonly VertexInputsDescriptor PositionStreamLayout = new()
    {
        stride = Mesh.PositionStreamStride,
        perInstance = false,
        attributes = new[]
        {
            new VertexAttribute { semanticName = "POSITION", format = VertexInputFormat.eR32G32B32_SFloat, offset = 0 },
        },
    };

    // Single Slang module serves both shadow paths, so the Opaque batch aliases TEXCOORD0 onto the
    // same 12B PositionStream (the fragment never samples when alphaCutoff <= 0); see ShadowDepth.slang.
    private static readonly VertexInputsDescriptor OpaqueShadowPositionLayout = new()
    {
        stride = Mesh.PositionStreamStride,
        perInstance = false,
        attributes = new[]
        {
            new VertexAttribute { semanticName = "POSITION", format = VertexInputFormat.eR32G32B32_SFloat, offset = 0 },
            new VertexAttribute { semanticName = "TEXCOORD", format = VertexInputFormat.eR32G32_SFloat, offset = 0, sematicIndex = 0 },
        },
    };

    private static readonly VertexInputsDescriptor ShadowUvStreamLayout = new()
    {
        stride = Mesh.AttributeStreamStride,
        perInstance = false,
        attributes = new[]
        {
            new VertexAttribute { semanticName = "TEXCOORD", format = VertexInputFormat.eR32G32_SFloat, offset = 12, sematicIndex = 0 },
        },
    };

    private static readonly VertexInputsDescriptor AttributeStreamLayout = new()
    {
        stride = Mesh.AttributeStreamStride,
        perInstance = false,
        attributes = new[]
        {
            new VertexAttribute { semanticName = "NORMAL", format = VertexInputFormat.eR32G32B32_SFloat, offset = 0 },
            new VertexAttribute { semanticName = "TEXCOORD", format = VertexInputFormat.eR32G32_SFloat, offset = 12, sematicIndex = 0 },
            new VertexAttribute { semanticName = "TANGENT", format = VertexInputFormat.eR32G32B32A32_SFloat, offset = 20 },
        },
    };

    private static readonly VertexInputsDescriptor DrawIndexStreamLayout = new()
    {
        stride = sizeof(uint),
        perInstance = true,
        attributes = new[]
        {
            new VertexAttribute { semanticName = "TEXCOORD", format = VertexInputFormat.eR32_UInt, offset = 0, sematicIndex = 1 },
        },
    };

    public ForwardPbrRenderer(string forwardShaderPath = DefaultForwardShaderPath, string shadowShaderPath = DefaultShadowShaderPath)
    {
        m_forwardShaderPath = string.IsNullOrWhiteSpace(forwardShaderPath) ? DefaultForwardShaderPath : forwardShaderPath;
        m_shadowShaderPath = string.IsNullOrWhiteSpace(shadowShaderPath) ? DefaultShadowShaderPath : shadowShaderPath;
        m_forwardShaderInfo = new ShaderInfo { path = m_forwardShaderPath };
        m_shadowShaderInfo = new ShaderInfo { path = m_shadowShaderPath };
    }

    /// <summary>Optional camera provider; defaults to a scene Camera entity or <see cref="ForwardPbrCamera.Default"/>.</summary>
    public Func<ViewportFrame, Scene, ForwardPbrCamera> CameraProvider { get; set; }

    /// <summary>Color attachment clear color for the forward pass.</summary>
    public Vector3 ClearColor { get; set; } = new Vector3(0.02f, 0.03f, 0.05f);

    public int LastDrawCount { get; private set; }
    public int LastShadowCasterCount { get; private set; }
    public bool LastShadowEnabled { get; private set; }
    /// <summary>Extra synchronous GPU submissions outside frame.Graph; always 0.</summary>
    public int LastExtraUploadSubmissions { get; private set; }
    /// <summary>Device.CreateShaderStruct calls during the last frame (0 in steady state).</summary>
    public int LastShaderStructAllocations { get; private set; }

    public bool Render(ViewportFrame frame)
    {
        if (m_disposed || frame == null) return true;
        if (frame.Width == 0 || frame.Height == 0) return true;

        Gfx.CRenderBackend device = frame.Device;
        Gfx.GPUGraph graph = frame.Graph;
        m_frameCounter++;
        DrainRetired();

        LastExtraUploadSubmissions = 0;
        int structAllocs = 0;
        LastShaderStructAllocations = 0;

        string forwardType = ResolveStructTypeName(device, ref m_forwardStructTypeName, m_forwardShaderPath, ForwardParamBlockName);
        string shadowType = ResolveStructTypeName(device, ref m_shadowStructTypeName, m_shadowShaderPath, ShadowParamBlockName);
        if (string.IsNullOrEmpty(forwardType) || string.IsNullOrEmpty(shadowType))
        {
            frame.Diagnostic = "ForwardPbr: shader root parameter block not found";
            return false;
        }

        m_assetDatabase = ResolveAssetDatabase();
        Scene scene = frame.GetSceneSnapshot();
        m_contentRoot = ResolveContentRoot(scene, m_assetDatabase);

        SceneComponentRegistry registry = SceneComponentRegistry.Active;
        ForwardPbrCamera camera = ResolveCamera(frame, scene);
        Matrix4x4 viewProjection = camera.CreateViewProjection(frame.Width, frame.Height);
        ResolveLight(scene, registry, out DirectionalLight light, out Vector3 lightDir);

        m_draws.Clear();
        CollectDraws(device, graph, scene, registry);
        int drawCount = m_draws.Count;
        LastDrawCount = drawCount;

        if (drawCount == 0)
        {
            LastShadowCasterCount = 0;
            LastShadowEnabled = false;
            Vector3 clear = ClearColor;
            graph.Rast(RenderPass.New(frame.Color,
                AttachmentConfig.Clear(GraphicsClearValue.ClearColor(clear.X, clear.Y, clear.Z, 1f))));
            return true;
        }

        int casterCount = 0;
        for (int i = 0; i < drawCount; ++i)
            if (m_draws[i].Material.CastShadows) casterCount++;
        bool shadowsActive = light.CastShadows && casterCount > 0;
        LastShadowCasterCount = casterCount;
        LastShadowEnabled = shadowsActive;

        Matrix4x4 lightVP = ForwardPbrMath.CreateLightViewProjection(lightDir, camera.Target, light.ShadowOrthoExtent, ShadowMapSize);

        EnsureUniformBuffers(device, graph, drawCount, out bool objectsRebuilt);
        Gfx.BufferHandle sceneLightHandle = Gfx.BufferHandle.FromGPUBuffer(m_sceneLightBuffer);
        Gfx.BufferHandle objectHandle = Gfx.BufferHandle.FromGPUBuffer(m_objectBuffer);
        Gfx.BufferHandle drawIndexHandle = Gfx.BufferHandle.FromGPUBuffer(m_drawIndexBuffer);
        if (objectsRebuilt)
        {
            foreach (CachedMaterial cached in m_materials.Values)
            {
                cached.ForwardParams?.SetBuffer("objects", objectHandle, 0u);
                cached.ShadowParams?.SetBuffer("objects", objectHandle, 0u);
            }
        }

        EnsureFallbackTextures(device, graph);

        // Resolve material textures and ShaderStructs (steady-state zero allocations).
        for (int i = 0; i < drawCount; ++i)
        {
            EnsureMaterialParamsGraph(device, graph, m_draws[i].Material, forwardType, shadowType,
                sceneLightHandle, objectHandle, shadowsActive, ref structAllocs);
        }

        // Upload global scene light uniform.
        float shadowTexel = 1f / ShadowMapSize;
        var lightData = new SceneLightUniform
        {
            ViewProj = Matrix4x4.Transpose(viewProjection),
            LightVP = Matrix4x4.Transpose(lightVP),
            CameraPosAmbientIntensity = new Vector4(camera.Position.X, camera.Position.Y, camera.Position.Z, SanitizeAmbientIntensity(light.AmbientIntensity)),
            LightDirIntensity = new Vector4(lightDir.X, lightDir.Y, lightDir.Z, SanitizeIntensity(light.Intensity)),
            LightColorShadowTexel = new Vector4(light.Color.X, light.Color.Y, light.Color.Z, shadowTexel),
            AmbientColorShadowDepthBias = new Vector4(light.AmbientColor.X, light.AmbientColor.Y, light.AmbientColor.Z, SanitizeDepthBias(light.ShadowDepthBias)),
            ShadowParams = new Vector4(SanitizeNormalBias(light.ShadowNormalBias), ShadowMapSize, shadowsActive ? 1f : 0f, 0f),
        };
        graph.ScheduleData(sceneLightHandle, MemoryMarshal.AsBytes(MemoryMarshal.CreateReadOnlySpan(ref lightData, 1)), 0);

        // Upload per-instance object uniforms (model / normal matrix / material params).
        for (int i = 0; i < drawCount; ++i)
        {
            DrawEntry draw = m_draws[i];
            CachedMaterial material = draw.Material;
            m_stagingObjects[i] = new ObjectUniform
            {
                Model = Matrix4x4.Transpose(draw.Model),
                NormalMatrix = ForwardPbrMath.ComputeNormalMatrixUpload(draw.Model),
                BaseColorFactor = material.BaseColorFactor,
                MaterialParams = new Vector4(material.MetallicFactor, material.RoughnessFactor, material.AlphaCutoff, material.MaterialFlags),
            };
        }
        graph.ScheduleData(objectHandle, MemoryMarshal.AsBytes(m_stagingObjects.AsSpan(0, drawCount)), 0);

        // Pass 1: main directional shadow depth pass: a real E_D32_SFLOAT depth attachment with explicit
        // depth test/write/eLess, plus a minimal single-channel E_R32_SFLOAT linear-depth color attachment.
        // The native graph-record decoder rejects an empty color vector from RenderPass.New(ImageHandle[], depth)
        // (BAD_BLOCK_PAYLOAD), so design D2 sanctioned fallback of attaching the minimal single-channel
        // E_R32_SFLOAT target alongside the real E_D32_SFLOAT depth target is used instead.
        if (shadowsActive)
        {
            Gfx.ImageHandle shadowImage = Gfx.ImageHandle.FromName(ShadowDepthImageName);
            graph.AllocImage(shadowImage, new Gfx.GPUTextureDescriptor
            {
                format = ETextureFormat.E_D32_SFLOAT,
                textureType = ETextureType.e2D,
                width = ShadowMapSize,
                height = ShadowMapSize,
                layers = 1,
                mipLevels = 1,
                samples = EMultiSampleCount.e1,
            });
            Gfx.ImageHandle shadowLinear = Gfx.ImageHandle.FromName(ShadowLinearDepthImageName);
            graph.AllocImage(shadowLinear, new Gfx.GPUTextureDescriptor
            {
                format = ETextureFormat.E_R32_SFLOAT,
                textureType = ETextureType.e2D,
                width = ShadowMapSize,
                height = ShadowMapSize,
                layers = 1,
                mipLevels = 1,
                samples = EMultiSampleCount.e1,
            });

            var shadowStates = ScriptRenderGraph.CreatePipelineStates();
            shadowStates.depthStencilStates.depthTestEnable = true;
            shadowStates.depthStencilStates.depthWriteEnable = true;
            shadowStates.depthStencilStates.depthCompareOp = ECompareOp.eLess;
            shadowStates.rasterizationStates.cullMode = ECullMode.eNone;

            var shadowColorAttach = AttachmentConfig.Clear(GraphicsClearValue.ClearColor(1f, 1f, 1f, 1f));
            var shadowPass = RenderPass.New(shadowLinear, shadowImage, shadowColorAttach, AttachmentConfig.ClearDepthStencil())
                .SetPipelineState(shadowStates);

            var shadowBatches = new Dictionary<CachedMaterial, DrawCallBatch>();
            var shadowBatchOrder = new List<DrawCallBatch>();
            for (int i = 0; i < drawCount; ++i)
            {
                DrawEntry draw = m_draws[i];
                CachedMaterial material = draw.Material;
                if (!material.CastShadows || material.ShadowParams == null) continue;

                if (!shadowBatches.TryGetValue(material, out DrawCallBatch batch))
                {
                    bool alphaTest = material.AlphaCutoff > 0f;
                    batch = DrawCallBatch.New()
                        .SetPipelineState(shadowStates)
                        .SetShaderInfo(m_shadowShaderInfo)
                        .SetParam(ShadowParamBlockName, material.ShadowParams)
                        .VertexStream("positions", alphaTest ? PositionStreamLayout : OpaqueShadowPositionLayout)
                        .VertexStream("drawIdx", DrawIndexStreamLayout);
                    if (alphaTest) batch.VertexStream("uvs", ShadowUvStreamLayout);
                    shadowBatches[material] = batch;
                    shadowBatchOrder.Add(batch);
                }

                DrawCall call = DrawCall.New()
                    .SetVertexBuffer("positions", Gfx.BufferHandle.FromGPUBuffer(draw.Mesh.PositionBuffer))
                    .SetIndexBuffer(EIndexBufferType.e32, Gfx.BufferHandle.FromGPUBuffer(draw.Mesh.IndexBuffer));
                if (material.AlphaCutoff > 0f)
                    call.SetVertexBuffer("uvs", Gfx.BufferHandle.FromGPUBuffer(draw.Mesh.AttributeBuffer));
                call.SetVertexBuffer("drawIdx", drawIndexHandle)
                    .DrawIndexed(draw.Mesh.IndexCount, 1u, 0u, 0, (uint)i);
                batch.DrawCall(call);
            }
            for (int i = 0; i < shadowBatchOrder.Count; ++i) shadowPass.Batch(shadowBatchOrder[i]);
            graph.Rast(shadowPass);
        }

        // Pass 2: forward PBR shading pass.
        Gfx.ImageHandle depth = Gfx.ImageHandle.FromName(ForwardDepthImageName);
        graph.AllocImage(depth, new Gfx.GPUTextureDescriptor
        {
            format = ETextureFormat.E_D32_SFLOAT,
            textureType = ETextureType.e2D,
            width = frame.Width,
            height = frame.Height,
            layers = 1,
            mipLevels = 1,
            samples = EMultiSampleCount.e1,
        });
        var states = ScriptRenderGraph.CreatePipelineStates();
        states.depthStencilStates.depthTestEnable = true;
        states.depthStencilStates.depthWriteEnable = true;
        states.depthStencilStates.depthCompareOp = ECompareOp.eLess;
        states.rasterizationStates.cullMode = ECullMode.eNone;

        Vector3 clearColor = ClearColor;
        var colorAttach = AttachmentConfig.Clear(
            GraphicsClearValue.ClearColor(clearColor.X, clearColor.Y, clearColor.Z, 1f));
        var pass = RenderPass.New(frame.Color, depth, colorAttach, AttachmentConfig.ClearDepthStencil())
            .SetPipelineState(states);

        var forwardBatches = new Dictionary<CachedMaterial, DrawCallBatch>();
        var forwardBatchOrder = new List<DrawCallBatch>();
        for (int i = 0; i < drawCount; ++i)
        {
            DrawEntry draw = m_draws[i];
            CachedMaterial material = draw.Material;

            if (!forwardBatches.TryGetValue(material, out DrawCallBatch batch))
            {
                batch = DrawCallBatch.New()
                    .SetPipelineState(states)
                    .SetShaderInfo(m_forwardShaderInfo)
                    .SetParam(ForwardParamBlockName, material.ForwardParams)
                    .VertexStream("positions", PositionStreamLayout)
                    .VertexStream("attributes", AttributeStreamLayout)
                    .VertexStream("drawIdx", DrawIndexStreamLayout);
                forwardBatches[material] = batch;
                forwardBatchOrder.Add(batch);
            }

            DrawCall call = DrawCall.New()
                .SetVertexBuffer("positions", Gfx.BufferHandle.FromGPUBuffer(draw.Mesh.PositionBuffer))
                .SetVertexBuffer("attributes", Gfx.BufferHandle.FromGPUBuffer(draw.Mesh.AttributeBuffer))
                .SetVertexBuffer("drawIdx", drawIndexHandle)
                .SetIndexBuffer(EIndexBufferType.e32, Gfx.BufferHandle.FromGPUBuffer(draw.Mesh.IndexBuffer))
                .DrawIndexed(draw.Mesh.IndexCount, 1u, 0u, 0, (uint)i);
            batch.DrawCall(call);
        }
        for (int i = 0; i < forwardBatchOrder.Count; ++i) pass.Batch(forwardBatchOrder[i]);

        graph.Rast(pass);
        LastShaderStructAllocations = structAllocs;
        return true;
    }
    private static string ResolveStructTypeName(Gfx.CRenderBackend device, ref string cache, string shaderPath, string blockName)
    {
        if (!string.IsNullOrEmpty(cache)) return cache;
        var root = device.FindShaderRootStructData(shaderPath);
        if (root?.m_SubStructReferences == null) return null;
        var block = root.m_SubStructReferences.FirstOrDefault(r => r.m_Name == blockName);
        if (string.IsNullOrEmpty(block.m_StructTypeName)) return null;
        cache = block.m_StructTypeName;
        return cache;
    }

    private static AssetDatabase ResolveAssetDatabase()
    {
        try { return AssetDatabase.Current; }
        catch { return null; }
    }

    private static string ResolveContentRoot(Scene scene, AssetDatabase db)
    {
        if (!string.IsNullOrWhiteSpace(scene?.ContentRoot)) return scene.ContentRoot;
        if (db == null) return null;
        try { return db.Registry?.GetResourceRootPath(); }
        catch { return null; }
    }

    private static string NormalizeKey(string key)
    {
        if (string.IsNullOrWhiteSpace(key)) return string.Empty;
        return key.Replace('\\', '/').TrimStart('/');
    }

    private static string CombineContentPath(string contentRoot, string relativePath)
    {
        if (string.IsNullOrWhiteSpace(contentRoot) || string.IsNullOrWhiteSpace(relativePath)) return null;
        string rel = relativePath.Replace('\\', '/').Trim();
        if (rel.Length == 0 || rel.StartsWith("/", StringComparison.Ordinal) || rel.Contains(':')) return null;
        string[] parts = rel.Split('/');
        for (int i = 0; i < parts.Length; ++i)
        {
            if (parts[i].Length == 0 || parts[i] == "." || parts[i] == "..") return null;
        }
        return Path.Combine(contentRoot, rel.Replace('/', Path.DirectorySeparatorChar));
    }

    // Reference cache identity preserves full AssetRef semantics: GUID wins when present so guid-only and
    // stale-path+guid references share one cache entry; otherwise the normalized relative key is used.
    internal static string ReferenceCacheKey<T>(in AssetRef<T> reference) where T : Scripting.Generated.Bindings.ResourceManagement.ResourceBase
    {
        if (!string.IsNullOrEmpty(reference.Guid)) return "g:" + reference.Guid.ToLowerInvariant();
        string key = NormalizeKey(reference.Key);
        return key.Length == 0 ? string.Empty : "k:" + key;
    }

    /// <summary>
    /// Resolves a full AssetRef (key and/or guid) through the public AssetDatabase.ResolveReference contract
    /// relative to the scene content root. Returns false for empty, missing, conflicting or unsafe references.
    /// </summary>
    internal static bool TryResolveReferencePath(
        AssetDatabase db, string contentRoot, string key, string guid,
        out string resolvedRelativePath, out string resolvedFullPath)
    {
        resolvedRelativePath = null;
        resolvedFullPath = null;
        if (db == null || string.IsNullOrWhiteSpace(contentRoot)) return false;
        if (string.IsNullOrWhiteSpace(key) && string.IsNullOrWhiteSpace(guid)) return false;
        try
        {
            AssetReferenceResolution resolution = db.ResolveReference(contentRoot, key, guid);
            if (resolution == null) return false;
            string resolvedPath = null;
            if (resolution.Kind == AssetReferenceResolutionKind.ResolvedByGuid ||
                resolution.Kind == AssetReferenceResolutionKind.ResolvedByPathFallback)
            {
                resolvedPath = resolution.ResolvedPath;
            }
            else if (resolution.Kind == AssetReferenceResolutionKind.Conflict &&
                resolution.ConflictingPaths != null && resolution.ConflictingPaths.Count == 1)
            {
                // Single-root sourceless export layout (CAAssets only, no AssetArtifacts.json/.meta): the public
                // identity index claims an embedded-header .mat GUID once as asset and once as product from the
                // SAME relative path, so ResolveReference reports a single-candidate Conflict. Genuine duplicate
                // GUID conflicts always carry two or more distinct candidate paths and stay rejected below.
                string candidate = resolution.ConflictingPaths[0];
                string candidateFull = CombineContentPath(contentRoot, candidate);
                if (candidateFull != null && File.Exists(candidateFull))
                    resolvedPath = NormalizeKey(candidate);
            }
            if (string.IsNullOrEmpty(resolvedPath)) return false;
            string fullPath = CombineContentPath(contentRoot, resolvedPath);
            if (fullPath == null) return false;
            resolvedRelativePath = resolvedPath;
            resolvedFullPath = fullPath;
            return true;
        }
        catch (Exception)
        {
            return false;
        }
    }

    /// <summary>
    /// Loads a PbrMaterial through the public AssetDatabase.ResolveReference contract plus the embedded-header
    /// codec (no hand-built asset paths). Used by the renderer cache and by tests.
    /// </summary>
    internal static bool TryLoadMaterial(
        AssetDatabase db, string contentRoot, in AssetRef<PbrMaterial> reference,
        out PbrMaterial material, out string resolvedFullPath, out long stamp)
    {
        material = null;
        resolvedFullPath = null;
        stamp = 0;
        if (reference.IsEmpty) return false;
        if (!TryResolveReferencePath(db, contentRoot, reference.Key, reference.Guid, out string resolvedRel, out string fullPath))
            return false;
        try
        {
            if (!File.Exists(fullPath)) return false;
            resolvedFullPath = fullPath;
            stamp = File.GetLastWriteTimeUtc(fullPath).Ticks;
            byte[] bytes = File.ReadAllBytes(fullPath);
            material = GeneratedAssetCodec.Decode(bytes, resolvedRel) as PbrMaterial;
            return material != null;
        }
        catch (Exception)
        {
            return false;
        }
    }

    private static float SanitizeIntensity(float v) => float.IsFinite(v) && v > 0f ? MathF.Min(v, 1000f) : 0f;
    private static float SanitizeAmbientIntensity(float v) => float.IsFinite(v) && v > 0f ? MathF.Min(v, 1000f) : 0f;
    private static float SanitizeDepthBias(float v) => float.IsFinite(v) ? Math.Clamp(v, 0f, 0.2f) : 0.0015f;
    private static float SanitizeNormalBias(float v) => float.IsFinite(v) ? Math.Clamp(v, 0f, 1f) : 0.02f;

    private ForwardPbrCamera ResolveCamera(ViewportFrame frame, Scene scene)
    {
        if (CameraProvider != null)
            return CameraProvider(frame, scene).Sanitized();
        if (scene?.Entities != null)
        {
            Entity cameraEntity = null;
            string selected = SceneRuntime.SelectedCameraId;
            if (!string.IsNullOrEmpty(selected)) cameraEntity = scene.FindEntity(selected);
            if (cameraEntity?.Camera == null || cameraEntity.Transform == null)
            {
                cameraEntity = null;
                foreach (Entity entity in scene.Entities)
                {
                    if (entity?.Camera != null && entity.Transform != null)
                    {
                        cameraEntity = entity;
                        break;
                    }
                }
            }
            if (cameraEntity?.Camera is Camera cam && cameraEntity.Transform != null && cam.InvalidField == null)
            {
                Vector3 position = SceneTransformMath.ToVector3(cameraEntity.Transform.Position);
                Vector3 euler = SceneTransformMath.ToVector3(cameraEntity.Transform.Rotation);
                Matrix4x4 rotation = Matrix4x4.CreateRotationX(euler.X)
                    * Matrix4x4.CreateRotationY(euler.Y)
                    * Matrix4x4.CreateRotationZ(euler.Z);
                Vector3 forward = ForwardPbrMath.NormalizeOr(Vector3.TransformNormal(new Vector3(0f, 0f, -1f), rotation), new Vector3(0f, 0f, -1f));
                Vector3 up = ForwardPbrMath.NormalizeOr(Vector3.TransformNormal(Vector3.UnitY, rotation), Vector3.UnitY);
                return new ForwardPbrCamera(position, position + forward, up, cam.VerticalFovDegrees, cam.NearClip, cam.FarClip).Sanitized();
            }
        }
        return ForwardPbrCamera.Default.Sanitized();
    }

    private static void ResolveLight(Scene scene, SceneComponentRegistry registry, out DirectionalLight light, out Vector3 lightDir)
    {
        light = new DirectionalLight();
        lightDir = ForwardPbrMath.DefaultLightDirection;
        if (scene?.Entities != null && registry != null)
        {
            foreach (Entity entity in scene.Entities)
            {
                if (entity == null) continue;
                if (entity.TryGetComponent(out DirectionalLight candidate, registry))
                {
                    light = candidate;
                    lightDir = ForwardPbrMath.GetLightDirection(entity.Transform);
                    break;
                }
            }
        }
        if (!ForwardPbrMath.IsFinite(lightDir)) lightDir = ForwardPbrMath.DefaultLightDirection;
        light.Color = ForwardPbrMath.IsFinite(light.Color) ? Vector3.Max(light.Color, Vector3.Zero) : Vector3.One;
        light.AmbientColor = ForwardPbrMath.IsFinite(light.AmbientColor) ? Vector3.Max(light.AmbientColor, Vector3.Zero) : new Vector3(0.18f, 0.22f, 0.28f);
    }

    private void CollectDraws(Gfx.CRenderBackend device, Gfx.GPUGraph graph, Scene scene, SceneComponentRegistry registry)
    {
        if (scene?.Entities == null) return;
        Dictionary<string, Matrix4x4> worlds = SceneTransformMath.SolveWorldMatrices(scene);
        foreach (Entity entity in scene.Entities)
        {
            if (entity?.MeshRenderer == null) continue;
            string meshKey = NormalizeKey(entity.MeshRenderer.MeshPath);
            if (meshKey.Length == 0) continue;
            CachedMesh mesh = ResolveMesh(device, graph, meshKey);
            if (mesh == null) continue;

            Matrix4x4 model = Matrix4x4.Identity;
            if (entity.Transform != null)
            {
                model = SceneTransformMath.CreateModelMatrix(
                    SceneTransformMath.ToVector3(entity.Transform.Position),
                    SceneTransformMath.ToVector3(entity.Transform.Rotation),
                    SceneTransformMath.ToVector3(entity.Transform.Scale));
            }
            if (worlds.TryGetValue(entity.Id, out Matrix4x4 world)) model = world;
            if (!IsFiniteMatrix(model)) continue;

            AssetRef<PbrMaterial> materialRef = default;
            if (registry != null && entity.TryGetComponent(out PbrMaterialBinding binding, registry) && !binding.Material.IsEmpty)
                materialRef = binding.Material;

            m_draws.Add(new DrawEntry
            {
                Mesh = mesh,
                Model = model,
                Material = GetOrLoadMaterial(m_assetDatabase, m_contentRoot, materialRef),
            });
        }
    }

    private static bool IsFiniteMatrix(Matrix4x4 m) =>
        float.IsFinite(m.M11) && float.IsFinite(m.M12) && float.IsFinite(m.M13) && float.IsFinite(m.M14) &&
        float.IsFinite(m.M21) && float.IsFinite(m.M22) && float.IsFinite(m.M23) && float.IsFinite(m.M24) &&
        float.IsFinite(m.M31) && float.IsFinite(m.M32) && float.IsFinite(m.M33) && float.IsFinite(m.M34) &&
        float.IsFinite(m.M41) && float.IsFinite(m.M42) && float.IsFinite(m.M43) && float.IsFinite(m.M44);

    private CachedMesh ResolveMesh(Gfx.CRenderBackend device, Gfx.GPUGraph graph, string key)
    {
        string fullPath = CombineContentPath(m_contentRoot, key);
        if (fullPath == null || !File.Exists(fullPath)) return null;
        long stamp = File.GetLastWriteTimeUtc(fullPath).Ticks;
        if (m_meshes.TryGetValue(key, out CachedMesh cached) && cached.Stamp == stamp)
            return cached;

        Mesh mesh;
        try
        {
            mesh = Mesh.ParseMesh(File.ReadAllBytes(fullPath), key);
        }
        catch (Exception)
        {
            return null;
        }
        int vertexCount = mesh.VertexCount;
        uint indexCount = (uint)mesh.IndexCount;
        if (vertexCount <= 0 || indexCount == 0) return null;

        byte[] positions = mesh.HasPositionStream ? mesh.PositionStream : ExtractPositionsFromV1(mesh);
        if (positions == null || positions.Length < vertexCount * (int)Mesh.PositionStreamStride) return null;
        byte[] attributes = mesh.HasAttributeStream && mesh.AttributeStream.Length >= vertexCount * (int)Mesh.AttributeStreamStride
            ? mesh.AttributeStream
            : BuildDefaultAttributes(vertexCount);
        if (mesh.IndexData == null || mesh.IndexData.Length < (int)indexCount * sizeof(uint)) return null;

        if (cached != null)
        {
            RetireMesh(cached);
            m_meshes.Remove(key);
        }

        var entry = new CachedMesh
        {
            PositionBuffer = device.CreateGPUBuffer(EBufferUsage.eVertexBuffer | EBufferUsage.eDataDst, (ulong)vertexCount, Mesh.PositionStreamStride),
            AttributeBuffer = device.CreateGPUBuffer(EBufferUsage.eVertexBuffer | EBufferUsage.eDataDst, (ulong)vertexCount, Mesh.AttributeStreamStride),
            IndexBuffer = device.CreateGPUBuffer(EBufferUsage.eIndexBuffer | EBufferUsage.eDataDst, indexCount, sizeof(uint)),
            VertexCount = vertexCount,
            IndexCount = indexCount,
            Stamp = stamp,
        };
        graph.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(entry.PositionBuffer), positions.AsSpan(0, vertexCount * (int)Mesh.PositionStreamStride), 0);
        graph.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(entry.AttributeBuffer), attributes.AsSpan(0, vertexCount * (int)Mesh.AttributeStreamStride), 0);
        graph.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(entry.IndexBuffer), mesh.IndexData.AsSpan(0, (int)indexCount * sizeof(uint)), 0);
        m_meshes[key] = entry;
        return entry;
    }

    private static byte[] ExtractPositionsFromV1(Mesh mesh)
    {
        if (mesh.VertexData == null || mesh.VertexData.Length < mesh.VertexCount * (int)Mesh.VertexStride) return null;
        byte[] dst = new byte[mesh.VertexCount * (int)Mesh.PositionStreamStride];
        for (int i = 0; i < mesh.VertexCount; ++i)
            Buffer.BlockCopy(mesh.VertexData, i * (int)Mesh.VertexStride, dst, i * (int)Mesh.PositionStreamStride, 12);
        return dst;
    }

    private static byte[] BuildDefaultAttributes(int vertexCount)
    {
        byte[] dst = new byte[vertexCount * (int)Mesh.AttributeStreamStride];
        Span<byte> span = dst;
        for (int i = 0; i < vertexCount; ++i)
        {
            int o = i * (int)Mesh.AttributeStreamStride;
            BinaryPrimitives.WriteSingleLittleEndian(span.Slice(o + 4), 1f);   // normal = (0, 1, 0)
            BinaryPrimitives.WriteSingleLittleEndian(span.Slice(o + 20), 1f);  // tangent = (1, 0, 0, 0)
        }
        return dst;
    }

    private CachedMaterial GetOrLoadMaterial(AssetDatabase db, string contentRoot, in AssetRef<PbrMaterial> reference)
    {
        string cacheKey = ReferenceCacheKey(reference);
        m_materials.TryGetValue(cacheKey, out CachedMaterial cached);
        if (cached == null)
        {
            cached = new CachedMaterial { CacheKey = cacheKey };
            m_materials[cacheKey] = cached;
            ApplyMaterialDefaults(cached);
        }
        if (cacheKey.Length == 0 || db == null || string.IsNullOrWhiteSpace(contentRoot)) return cached;

        // Hot path: once resolved, only the resolved file stamp is probed per frame (no identity-index rebuild).
        if (!string.IsNullOrEmpty(cached.ResolvedFullPath))
        {
            try
            {
                if (File.Exists(cached.ResolvedFullPath) &&
                    File.GetLastWriteTimeUtc(cached.ResolvedFullPath).Ticks == cached.Stamp)
                    return cached;
            }
            catch (Exception)
            {
            }
        }
        else if (cached.NextRetryFrame != 0 && m_frameCounter < cached.NextRetryFrame)
        {
            return cached;
        }

        bool loaded = TryLoadMaterial(db, contentRoot, reference, out PbrMaterial material, out string resolvedFullPath, out long stamp);

        if (resolvedFullPath != null)
        {
            cached.ResolvedFullPath = resolvedFullPath;
            cached.Stamp = stamp;
            cached.NextRetryFrame = 0;
            ApplyMaterialDefaults(cached);
            if (loaded) ApplyMaterialFields(cached, material);
            return cached;
        }

        // Missing / conflicting / not-yet-imported reference: safe default material, retried periodically.
        cached.ResolvedFullPath = null;
        cached.Stamp = 0;
        cached.NextRetryFrame = m_frameCounter + UnresolvedRetryFrames;
        ApplyMaterialDefaults(cached);
        return cached;
    }

    private static void ApplyMaterialDefaults(CachedMaterial target)
    {
        target.BaseColorFactor = Vector4.One;
        target.MetallicFactor = 0f;
        target.RoughnessFactor = 0.5f;
        target.AlphaCutoff = 0f;
        target.DoubleSided = false;
        target.CastShadows = true;
        target.ReceiveShadows = true;
        target.BaseColorTexture = default;
        target.NormalTexture = default;
        target.MetallicRoughnessTexture = default;
    }

    private static void ApplyMaterialFields(CachedMaterial target, PbrMaterial material)
    {
        target.BaseColorFactor = ForwardPbrMath.IsFinite(new Vector3(material.BaseColorFactor.X, material.BaseColorFactor.Y, material.BaseColorFactor.Z)) &&
            float.IsFinite(material.BaseColorFactor.W)
            ? material.BaseColorFactor
            : Vector4.One;
        target.MetallicFactor = float.IsFinite(material.MetallicFactor) ? Math.Clamp(material.MetallicFactor, 0f, 1f) : 0f;
        target.RoughnessFactor = float.IsFinite(material.RoughnessFactor) ? Math.Clamp(material.RoughnessFactor, 0.04f, 1f) : 0.5f;
        target.AlphaCutoff = float.IsFinite(material.AlphaCutoff) ? Math.Clamp(material.AlphaCutoff, 0f, 1f) : 0f;
        target.DoubleSided = material.DoubleSided;
        target.CastShadows = material.CastShadows;
        target.ReceiveShadows = material.ReceiveShadows;
        target.BaseColorTexture = material.BaseColorTexture;
        target.NormalTexture = material.NormalTexture;
        target.MetallicRoughnessTexture = material.MetallicRoughnessTexture;
    }
    private void EnsureFallbackTextures(Gfx.CRenderBackend device, Gfx.GPUGraph graph)
    {
        if (m_whiteTexture == null)
            m_whiteTexture = CreateUploadTexture(device, graph, 1, 1, new byte[] { 255, 255, 255, 255 });
        if (m_flatNormalTexture == null)
            m_flatNormalTexture = CreateUploadTexture(device, graph, 1, 1, new byte[] { 128, 128, 255, 255 });
        if (m_shadowFallbackTexture == null)
            m_shadowFallbackTexture = CreateUploadFloatTexture(device, graph, 1f);
    }

    private static Gfx.GPUTexture CreateUploadTexture(Gfx.CRenderBackend device, Gfx.GPUGraph graph, int width, int height, byte[] rgba)
    {
        Gfx.GPUTexture texture = device.CreateGPUTexture(new Gfx.GPUTextureDescriptor
        {
            format = ETextureFormat.E_R8G8B8A8_UNORM,
            textureType = ETextureType.e2D,
            width = (uint)width,
            height = (uint)height,
            layers = 1,
            mipLevels = 1,
            samples = EMultiSampleCount.e1,
        }, ETextureAccessType.eTransferDst | ETextureAccessType.eSampled);
        Gfx.ImageHandle handle = Gfx.ImageHandle.FromGPUTexture(texture);
        graph.ScheduleData(handle, rgba.AsSpan(), 0);
        graph.Finalize(handle, ETextureAccessType.eSampled);
        return texture;
    }

    private static Gfx.GPUTexture CreateUploadFloatTexture(Gfx.CRenderBackend device, Gfx.GPUGraph graph, float value)
    {
        Gfx.GPUTexture texture = device.CreateGPUTexture(new Gfx.GPUTextureDescriptor
        {
            format = ETextureFormat.E_R32_SFLOAT,
            textureType = ETextureType.e2D,
            width = 1,
            height = 1,
            layers = 1,
            mipLevels = 1,
            samples = EMultiSampleCount.e1,
        }, ETextureAccessType.eTransferDst | ETextureAccessType.eSampled);
        Gfx.ImageHandle handle = Gfx.ImageHandle.FromGPUTexture(texture);
        float[] data = { value };
        graph.ScheduleData(handle, MemoryMarshal.AsBytes(data.AsSpan()), 0);
        graph.Finalize(handle, ETextureAccessType.eSampled);
        return texture;
    }

    private Gfx.GPUTexture ResolveMaterialTexture(
        AssetDatabase db, string contentRoot, Gfx.CRenderBackend device, Gfx.GPUGraph graph,
        in AssetRef<Texture2D> reference, Gfx.GPUTexture fallback, out bool usedUserTexture)
    {
        usedUserTexture = false;
        if (reference.IsEmpty || db == null || string.IsNullOrWhiteSpace(contentRoot)) return fallback;
        string cacheKey = ReferenceCacheKey(reference);
        m_textures.TryGetValue(cacheKey, out CachedTexture cached);

        if (cached != null)
        {
            if (cached.Texture != null && !string.IsNullOrEmpty(cached.ResolvedFullPath))
            {
                try
                {
                    if (File.Exists(cached.ResolvedFullPath) &&
                        File.GetLastWriteTimeUtc(cached.ResolvedFullPath).Ticks == cached.Stamp)
                    {
                        usedUserTexture = true;
                        return cached.Texture;
                    }
                }
                catch (Exception)
                {
                }
            }
            else if (cached.NextRetryFrame != 0 && m_frameCounter < cached.NextRetryFrame)
            {
                return fallback;
            }
        }
        else
        {
            cached = new CachedTexture { NextRetryFrame = m_frameCounter + UnresolvedRetryFrames };
            m_textures[cacheKey] = cached;
        }

        // Resolve through the public AssetDatabase.Prepare<Texture2D> contract: covers the editor dual-root
        // layout (CAAssets + CAResources + AssetArtifacts.json) and sourceless single-root exports for
        // .png+guid, guid-only, stale path+guid and .tex references. No hand-written CATX parsing.
        Texture2D prepared = null;
        try { prepared = db.Prepare<Texture2D>(contentRoot, reference); }
        catch (Exception) { prepared = null; }

        bool valid = prepared != null && prepared.Width > 0 && prepared.Height > 0 &&
            prepared.Format == ETextureFormat.E_R8G8B8A8_UNORM && prepared.Pixels != null &&
            (long)prepared.Pixels.Length == (long)prepared.Width * prepared.Height * 4L;
        if (!valid)
        {

            if (cached.Texture != null)
            {
                RetireTexture(cached.Texture);
                cached.Texture = null;
            }
            cached.ResolvedFullPath = null;
            cached.Stamp = 0;
            cached.NextRetryFrame = m_frameCounter + UnresolvedRetryFrames;
            return fallback;
        }

        // Resolution probe only feeds the hot-reload stamp; pixel data always comes from Prepare<Texture2D>.
        cached.ResolvedFullPath = null;
        cached.Stamp = 0;
        if (TryResolveReferencePath(db, contentRoot, reference.Key, reference.Guid, out _, out string probeFullPath))
        {
            try
            {
                if (File.Exists(probeFullPath))
                {
                    cached.ResolvedFullPath = probeFullPath;
                    cached.Stamp = File.GetLastWriteTimeUtc(probeFullPath).Ticks;
                }
            }
            catch (Exception)
            {
            }
        }
        if (cached.Texture != null) RetireTexture(cached.Texture);
        cached.Texture = CreateUploadTexture(device, graph, prepared.Width, prepared.Height, prepared.Pixels);
        cached.NextRetryFrame = 0;
        usedUserTexture = true;
        return cached.Texture;
    }

    private void EnsureUniformBuffers(Gfx.CRenderBackend device, Gfx.GPUGraph graph, int drawCount, out bool objectsRebuilt)
    {
        objectsRebuilt = false;
        if (m_sceneLightBuffer == null)
        {
            m_sceneLightBuffer = device.CreateGPUBuffer(
                EBufferUsage.eStructuredBuffer | EBufferUsage.eDataDst, 1, SceneLightUniform.Stride);
        }
        if (m_objectBuffer != null && m_objectCapacity >= (uint)drawCount) return;

        uint nextCap = m_objectCapacity == 0
            ? Math.Max(InitialObjectCapacity, (uint)drawCount)
            : Math.Max((uint)drawCount, m_objectCapacity * 2u);
        if (m_objectBuffer != null)
            m_retiredBuffers.Enqueue((m_frameCounter + DeferredRetireFrames, m_objectBuffer));
        if (m_drawIndexBuffer != null)
            m_retiredBuffers.Enqueue((m_frameCounter + DeferredRetireFrames, m_drawIndexBuffer));
        m_objectBuffer = device.CreateGPUBuffer(
            EBufferUsage.eStructuredBuffer | EBufferUsage.eDataDst, nextCap, ObjectUniform.Stride);
        m_drawIndexBuffer = device.CreateGPUBuffer(
            EBufferUsage.eVertexBuffer | EBufferUsage.eDataDst, nextCap, sizeof(uint));
        m_objectCapacity = nextCap;
        m_stagingObjects = new ObjectUniform[nextCap];
        m_drawIndices = new uint[nextCap];
        for (uint i = 0; i < nextCap; ++i) m_drawIndices[i] = i;
        graph.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(m_drawIndexBuffer), MemoryMarshal.AsBytes(m_drawIndices.AsSpan()), 0);
        objectsRebuilt = true;
    }

    private void EnsureMaterialParamsGraph(
        Gfx.CRenderBackend device, Gfx.GPUGraph graph, CachedMaterial material,
        string forwardStructType, string shadowStructType,
        Gfx.BufferHandle sceneLightHandle, Gfx.BufferHandle objectHandle,
        bool shadowsActive, ref int structAllocs)
    {
        Gfx.GPUTexture baseColor = ResolveMaterialTexture(m_assetDatabase, m_contentRoot, device, graph, material.BaseColorTexture, m_whiteTexture, out _);
        Gfx.GPUTexture normal = ResolveMaterialTexture(m_assetDatabase, m_contentRoot, device, graph, material.NormalTexture, m_flatNormalTexture, out bool hasNormal);
        Gfx.GPUTexture metallicRoughness = ResolveMaterialTexture(m_assetDatabase, m_contentRoot, device, graph, material.MetallicRoughnessTexture, m_whiteTexture, out _);

        if (material.ForwardParams == null)
        {
            Gfx.ShaderStruct param = device.CreateShaderStruct(forwardStructType);
            param.SetBuffer("sceneLight", sceneLightHandle, 0u);
            param.SetBuffer("objects", objectHandle, 0u);
            param.SetSampler("texSampler", MaterialSampler, 0u);
            param.SetSampler("shadowSampler", ShadowSampler, 0u);
            param.SetImage("baseColorTex", baseColor, 0u);
            param.SetImage("normalTex", normal, 0u);
            param.SetImage("metallicRoughnessTex", metallicRoughness, 0u);
            param.SetImage("shadowTex", m_shadowFallbackTexture, 0u);
            material.ForwardParams = param;
            material.BoundBaseColor = baseColor;
            material.BoundNormal = normal;
            material.BoundMetallicRoughness = metallicRoughness;
            material.ShadowBinding = 1;
            ++structAllocs;
        }
        else
        {
            if (!ReferenceEquals(material.BoundBaseColor, baseColor))
            {
                material.ForwardParams.SetImage("baseColorTex", baseColor, 0u);
                material.BoundBaseColor = baseColor;
            }
            if (!ReferenceEquals(material.BoundNormal, normal))
            {
                material.ForwardParams.SetImage("normalTex", normal, 0u);
                material.BoundNormal = normal;
            }
            if (!ReferenceEquals(material.BoundMetallicRoughness, metallicRoughness))
            {
                material.ForwardParams.SetImage("metallicRoughnessTex", metallicRoughness, 0u);
                material.BoundMetallicRoughness = metallicRoughness;
            }
        }

        byte desiredShadowBinding = shadowsActive ? (byte)2 : (byte)1;
        if (material.ShadowBinding != desiredShadowBinding)
        {
            if (shadowsActive)
                material.ForwardParams.SetImage("shadowTex", Gfx.ImageHandle.FromName(ShadowDepthImageName), ShadowDepthView, 0u);
            else
                material.ForwardParams.SetImage("shadowTex", m_shadowFallbackTexture, 0u);
            material.ShadowBinding = desiredShadowBinding;
        }

        if (shadowsActive && material.CastShadows)
        {
            if (material.ShadowParams == null)
            {
                Gfx.ShaderStruct shadowParam = device.CreateShaderStruct(shadowStructType);
                shadowParam.SetBuffer("sceneLight", sceneLightHandle, 0u);
                shadowParam.SetBuffer("objects", objectHandle, 0u);
                shadowParam.SetSampler("texSampler", MaterialSampler, 0u);
                shadowParam.SetImage("baseColorTex", baseColor, 0u);
                material.ShadowParams = shadowParam;
                material.ShadowBoundBaseColor = baseColor;
                ++structAllocs;
            }
            else if (!ReferenceEquals(material.ShadowBoundBaseColor, baseColor))
            {
                material.ShadowParams.SetImage("baseColorTex", baseColor, 0u);
                material.ShadowBoundBaseColor = baseColor;
            }
        }

        uint flags = 0u;
        if (hasNormal) flags |= 1u;
        if (material.ReceiveShadows) flags |= 2u;
        material.MaterialFlags = flags;
    }

    private void DrainRetired()
    {
        while (m_retiredBuffers.Count > 0 && m_retiredBuffers.Peek().RetireAt <= m_frameCounter)
            m_retiredBuffers.Dequeue().Buffer?.Dispose();
        while (m_retiredTextures.Count > 0 && m_retiredTextures.Peek().RetireAt <= m_frameCounter)
            m_retiredTextures.Dequeue().Texture?.Dispose();
    }

    private void RetireMesh(CachedMesh mesh)
    {
        if (mesh == null) return;
        int retireAt = m_frameCounter + DeferredRetireFrames;
        if (mesh.PositionBuffer != null) m_retiredBuffers.Enqueue((retireAt, mesh.PositionBuffer));
        if (mesh.AttributeBuffer != null) m_retiredBuffers.Enqueue((retireAt, mesh.AttributeBuffer));
        if (mesh.IndexBuffer != null) m_retiredBuffers.Enqueue((retireAt, mesh.IndexBuffer));
    }

    private void RetireTexture(Gfx.GPUTexture texture)
    {
        if (texture != null)
            m_retiredTextures.Enqueue((m_frameCounter + DeferredRetireFrames, texture));
    }

    public void Dispose()
    {
        if (m_disposed) return;
        m_disposed = true;
        while (m_retiredBuffers.Count > 0) m_retiredBuffers.Dequeue().Buffer?.Dispose();
        while (m_retiredTextures.Count > 0) m_retiredTextures.Dequeue().Texture?.Dispose();
        foreach (CachedMesh mesh in m_meshes.Values) RetireMeshDispose(mesh);
        m_meshes.Clear();
        foreach (CachedTexture texture in m_textures.Values) texture.Texture?.Dispose();
        m_textures.Clear();
        foreach (CachedMaterial material in m_materials.Values)
        {
            material.ForwardParams?.Dispose();
            material.ShadowParams?.Dispose();
        }
        m_materials.Clear();
        m_whiteTexture?.Dispose();
        m_whiteTexture = null;
        m_flatNormalTexture?.Dispose();
        m_flatNormalTexture = null;
        m_shadowFallbackTexture?.Dispose();
        m_shadowFallbackTexture = null;
        m_sceneLightBuffer?.Dispose();
        m_sceneLightBuffer = null;
        m_objectBuffer?.Dispose();
        m_objectBuffer = null;
        m_drawIndexBuffer?.Dispose();
        m_drawIndexBuffer = null;
        m_objectCapacity = 0;
        m_stagingObjects = Array.Empty<ObjectUniform>();
        m_drawIndices = Array.Empty<uint>();
    }

    private static void RetireMeshDispose(CachedMesh mesh)
    {
        mesh?.PositionBuffer?.Dispose();
        mesh?.AttributeBuffer?.Dispose();
        mesh?.IndexBuffer?.Dispose();
    }
}