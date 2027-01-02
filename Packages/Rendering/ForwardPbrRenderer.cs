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
    /// Extracts normalised world-space light travel direction (local forward (0, 0, -1)) from a solved
    /// row-vector world matrix (RENDER-03 M3: honours parent-child hierarchy transforms).
    /// </summary>
    public static Vector3 GetWorldLightDirection(Matrix4x4 world)
    {
        return NormalizeOr(Vector3.TransformNormal(new Vector3(0f, 0f, -1f), world), DefaultLightDirection);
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
        Register(pipelines, () => create(), () => create());
    }

    /// <summary>
    /// RENDER-02 D4: optional per-purpose factory overload. Lets projects inject an orbit Preview camera
    /// with ViewportFrame.AnimationPreview skinned draws while keeping the Game viewport on its gameplay
    /// camera / RuntimeUI overlay, without Scripting.Editor statically referencing Cascaded.Rendering.
    /// </summary>
    public static void Register(RenderPipelines pipelines, Func<IViewportPipeline> previewFactory, Func<IViewportPipeline> gameFactory)
    {
        ArgumentNullException.ThrowIfNull(pipelines);
        Func<IViewportPipeline> preview = previewFactory ?? (() => new ForwardPbrRenderer());
        Func<IViewportPipeline> game = gameFactory ?? (() => new ForwardPbrRenderer());
        pipelines.RegisterGraph(ViewportPurpose.Preview, preview);
        pipelines.RegisterGraph(ViewportPurpose.Game, game);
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
    public const string DefaultSkinnedForwardShaderPath = "Shaders/ForwardPbrSkinned";
    public const string DefaultSkinnedShadowShaderPath = "Shaders/ShadowDepthSkinned";
    public const string DefaultSkyShaderPath = "Shaders/SkyAtmosphere";
    public const string DefaultBloomShaderPath = "Shaders/BloomFilter";
    public const string DefaultPostProcessShaderPath = "Shaders/PostProcessToneMap";
    public const string ForwardParamBlockName = "pbrParams";
    public const string ShadowParamBlockName = "shadowParams";
    public const string SkinnedForwardParamBlockName = "pbrSkinnedParams";
    public const string SkinnedShadowParamBlockName = "shadowSkinnedParams";
    public const string SkyParamBlockName = "skyParams";
    public const string BloomParamBlockName = "bloomParams";
    public const string PostProcessParamBlockName = "postParams";
    public const string ShadowDepthImageName = "forward_pbr_shadow_depth";
    public const string ShadowLinearDepthImageName = "forward_pbr_shadow_linear_depth";
    public const string ForwardDepthImageName = "forward_pbr_depth";
    public const string HdrColorImageName = "forward_pbr_hdr_color";
    public const string BloomAImageName = "forward_pbr_bloom_a";
    public const string BloomBImageName = "forward_pbr_bloom_b";
    public const uint ShadowMapSize = 2048;
    public const int MaxLocalLights = 32;

    private const uint InitialObjectCapacity = 64;
    internal const uint InitialSkinMatrixCapacity = 256;
    internal const uint InitialSkinnedObjectCapacity = 64;
    private const int DeferredRetireFrames = 4;
    private const int UnresolvedRetryFrames = 30;

    // RENDER-03 B1: 320 bytes (208 B legacy + 64 B invViewProj + 3x16 B sky/IBL/localLightCount),
    // matching PbrCommon.hslang's PbrSceneLight layout byte-for-byte.
    [StructLayout(LayoutKind.Explicit, Size = 320)]
    internal struct SceneLightUniform
    {
        public const uint Stride = 320;
        [FieldOffset(0)] public Matrix4x4 ViewProj;
        [FieldOffset(64)] public Matrix4x4 LightVP;
        [FieldOffset(128)] public Vector4 CameraPosAmbientIntensity;
        [FieldOffset(144)] public Vector4 LightDirIntensity;
        [FieldOffset(160)] public Vector4 LightColorShadowTexel;
        [FieldOffset(176)] public Vector4 AmbientColorShadowDepthBias;
        [FieldOffset(192)] public Vector4 ShadowParams;
        [FieldOffset(208)] public Matrix4x4 InvViewProj;
        [FieldOffset(272)] public Vector4 SkyZenithEnvIntensity;
        [FieldOffset(288)] public Vector4 SkyHorizonSunDisk;
        [FieldOffset(304)] public Vector4 GroundColorLocalLightCount;
    }

    // RENDER-03 D2: 64 bytes matching PbrCommon.hslang's PbrLocalLight layout.
    [StructLayout(LayoutKind.Explicit, Size = 64)]
    internal struct LocalLightUniform
    {
        public const uint Stride = 64;
        [FieldOffset(0)] public Vector4 PositionRange;
        [FieldOffset(16)] public Vector4 ColorIntensity;
        [FieldOffset(32)] public Vector4 DirectionType;
        [FieldOffset(48)] public Vector4 SpotCosParams;
    }

    [StructLayout(LayoutKind.Explicit, Size = 32)]
    private struct BloomConfigUniform
    {
        public const uint Stride = 32;
        [FieldOffset(0)] public Vector4 Params;
        [FieldOffset(16)] public Vector4 TexelSize;
    }

    [StructLayout(LayoutKind.Explicit, Size = 32)]
    private struct ToneMapConfigUniform
    {
        public const uint Stride = 32;
        [FieldOffset(0)] public Vector4 ExposureBloomClear;
        [FieldOffset(16)] public Vector4 ClearColor;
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

    // RENDER-02: 176-byte skinned object record matching PbrCommon.hslang's PbrSkinnedObjectData
    // (model / normalMatrix / baseColorFactor / materialParams + uint4 skinInfo).
    [StructLayout(LayoutKind.Explicit, Size = 176)]
    private struct SkinnedObjectUniform
    {
        public const uint Stride = 176;
        [FieldOffset(0)] public Matrix4x4 Model;
        [FieldOffset(64)] public Matrix4x4 NormalMatrix;
        [FieldOffset(128)] public Vector4 BaseColorFactor;
        [FieldOffset(144)] public Vector4 MaterialParams;
        [FieldOffset(160)] public uint SkinMatrixOffset;
        [FieldOffset(164)] public uint JointCount;
        [FieldOffset(168)] public uint SkinPad0;
        [FieldOffset(172)] public uint SkinPad1;
    }

    private sealed class CachedMesh
    {
        public Gfx.GPUBuffer PositionBuffer;
        public Gfx.GPUBuffer AttributeBuffer;
        public Gfx.GPUBuffer SkinBuffer;
        public Gfx.GPUBuffer IndexBuffer;
        public int VertexCount;
        public uint IndexCount;
        public long Stamp;
        public Mesh SourceMesh;
        public int UploadedPositionLength;
        public int UploadedAttributeLength;
        public int UploadedIndexLength;
        public int UploadedSkinLength;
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
        public Gfx.ShaderStruct SkinnedForwardParams;
        public Gfx.ShaderStruct SkinnedShadowParams;
        public Gfx.GPUTexture BoundBaseColor;
        public Gfx.GPUTexture BoundNormal;
        public Gfx.GPUTexture BoundMetallicRoughness;
        public Gfx.GPUTexture ShadowBoundBaseColor;
        public Gfx.GPUTexture SkinnedBoundBaseColor;
        public Gfx.GPUTexture SkinnedBoundNormal;
        public Gfx.GPUTexture SkinnedBoundMetallicRoughness;
        public Gfx.GPUTexture SkinnedShadowBoundBaseColor;
        public byte ShadowBinding;
        public byte SkinnedShadowBinding;
        public int SkinnedForwardObjectGeneration = -1;
        public int SkinnedForwardSkinGeneration = -1;
        public int SkinnedShadowObjectGeneration = -1;
        public int SkinnedShadowSkinGeneration = -1;
        // Per-frame resolved textures/flags (avoids re-resolving when a material is shared by static + skinned draws).
        public int FramePrepared = -1;
        public Gfx.GPUTexture FrameBaseColor;
        public Gfx.GPUTexture FrameNormal;
        public Gfx.GPUTexture FrameMetallicRoughness;
        public bool FrameHasNormal;
        public float MaterialFlags;
    }

    private struct DrawEntry
    {
        public CachedMesh Mesh;
        public Matrix4x4 Model;
        public CachedMaterial Material;
    }

    private struct SkinnedDrawEntry
    {
        public CachedMesh Mesh;
        public Matrix4x4 Model;
        public CachedMaterial Material;
        public ReadOnlyMemory<Matrix4x4> CpuSkinMatrices;
    }

    private readonly string m_forwardShaderPath;
    private readonly string m_shadowShaderPath;
    private readonly string m_skinnedForwardShaderPath;
    private readonly string m_skinnedShadowShaderPath;
    private readonly string m_skyShaderPath;
    private readonly string m_bloomShaderPath;
    private readonly string m_postProcessShaderPath;
    private readonly ShaderInfo m_forwardShaderInfo;
    private readonly ShaderInfo m_shadowShaderInfo;
    private readonly ShaderInfo m_skinnedForwardShaderInfo;
    private readonly ShaderInfo m_skinnedShadowShaderInfo;
    private readonly ShaderInfo m_skyShaderInfo;
    private readonly ShaderInfo m_bloomShaderInfo;
    private readonly ShaderInfo m_postProcessShaderInfo;
    private readonly Dictionary<string, CachedMesh> m_meshes = new(StringComparer.Ordinal);
    private readonly Dictionary<string, CachedMesh> m_memoryMeshes = new(StringComparer.Ordinal);
    private readonly Dictionary<string, CachedTexture> m_textures = new(StringComparer.Ordinal);
    private readonly Dictionary<string, CachedMaterial> m_materials = new(StringComparer.Ordinal);
    private readonly List<DrawEntry> m_draws = new();
    private readonly List<ForwardPbrSkinnedDraw> m_skinnedDraws = new();
    private readonly List<SkinnedDrawEntry> m_skinnedEntries = new();
    private readonly Queue<(int RetireAt, Gfx.GPUBuffer Buffer)> m_retiredBuffers = new();
    private readonly Queue<(int RetireAt, Gfx.GPUTexture Texture)> m_retiredTextures = new();

    private string m_forwardStructTypeName;
    private string m_shadowStructTypeName;
    private string m_skinnedForwardStructTypeName;
    private string m_skinnedShadowStructTypeName;
    private string m_skyStructTypeName;
    private string m_bloomStructTypeName;
    private string m_postProcessStructTypeName;
    private string m_contentRoot;
    private AssetDatabase m_assetDatabase;

    private Gfx.GPUBuffer m_sceneLightBuffer;
    private Gfx.GPUBuffer m_localLightBuffer;
    private readonly LocalLightUniform[] m_stagingLocalLights = new LocalLightUniform[MaxLocalLights];
    private Gfx.GPUBuffer m_fullscreenTriangleBuffer;
    private Gfx.GPUBuffer m_bloomExtractConfigBuffer;
    private Gfx.GPUBuffer m_bloomHorizConfigBuffer;
    private Gfx.GPUBuffer m_bloomVertConfigBuffer;
    private Gfx.GPUBuffer m_toneMapConfigBuffer;
    private Gfx.ShaderStruct m_skyParams;
    private Gfx.ShaderStruct m_bloomExtractParams;
    private Gfx.ShaderStruct m_bloomHorizParams;
    private Gfx.ShaderStruct m_bloomVertParams;
    private Gfx.ShaderStruct m_toneMapParams;
    private byte m_toneMapBloomBinding;
    private Gfx.GPUBuffer m_objectBuffer;
    private Gfx.GPUBuffer m_drawIndexBuffer;
    private uint m_objectCapacity;
    private ObjectUniform[] m_stagingObjects = Array.Empty<ObjectUniform>();
    private uint[] m_drawIndices = Array.Empty<uint>();

    // RENDER-02: single on-demand 2x-growing skin matrix buffer + skinned object/draw-index buffers.
    private Gfx.GPUBuffer m_skinMatrixBuffer;
    private Gfx.GPUBuffer m_skinnedObjectBuffer;
    private Gfx.GPUBuffer m_skinnedDrawIndexBuffer;
    private uint m_skinMatrixCapacity;
    private uint m_skinnedObjectCapacity;
    private int m_skinMatrixBufferGeneration;
    private int m_skinnedObjectBufferGeneration;
    private Matrix4x4[] m_stagingSkinMatrices = Array.Empty<Matrix4x4>();
    private SkinnedObjectUniform[] m_stagingSkinnedObjects = Array.Empty<SkinnedObjectUniform>();
    private uint[] m_skinnedDrawIndices = Array.Empty<uint>();

    private Gfx.GPUTexture m_whiteTexture;
    private Gfx.GPUTexture m_blackTexture;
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

    private static readonly Gfx.TextureSamplerDescriptor PostProcessSampler = new()
    {
        magFilterMode = Gfx.ETextureSamplerFilterMode.eLinear,
        minFilterMode = Gfx.ETextureSamplerFilterMode.eLinear,
        mipmapFilterMode = Gfx.ETextureSamplerFilterMode.eNearest,
        addressModeU = Gfx.ETextureSamplerAddressMode.eClampToEdge,
        addressModeV = Gfx.ETextureSamplerAddressMode.eClampToEdge,
        addressModeW = Gfx.ETextureSamplerAddressMode.eClampToEdge,
        boarderColor = Gfx.ETextureSamplerBorderColor.eTransparentBlack,
        integerFormat = false,
    };

    private static readonly VertexInputsDescriptor FullscreenTriangleLayout = new()
    {
        stride = 16,
        perInstance = false,
        attributes = new[]
        {
            new VertexAttribute { semanticName = "POSITION", format = VertexInputFormat.eR32G32_SFloat, offset = 0 },
            new VertexAttribute { semanticName = "TEXCOORD", format = VertexInputFormat.eR32G32_SFloat, offset = 8, sematicIndex = 0 },
        },
    };

    private static readonly float[] FullscreenTriangleVertices =
    {
        -1f, -1f, 0f,  1f,
         3f, -1f, 2f,  1f,
        -1f,  3f, 0f, -1f,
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

    private static readonly Gfx.GPUTextureView ColorImageView = new()
    {
        aspect = ETextureAspect.eDefault,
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

    // 24B Mesh.SkinStream: 4 x ushort joints packed as two eR32_UInt attributes + float4 weights
    // (identical to SkinnedMeshGpuRenderer, zero C++ RHI format changes).
    private static readonly VertexInputsDescriptor SkinStreamLayout = new()
    {
        stride = Mesh.SkinStreamStride,
        perInstance = false,
        attributes = new[]
        {
            new VertexAttribute { semanticName = "BLENDINDICES", format = VertexInputFormat.eR32_UInt, offset = 0, sematicIndex = 0 },
            new VertexAttribute { semanticName = "BLENDINDICES", format = VertexInputFormat.eR32_UInt, offset = 4, sematicIndex = 1 },
            new VertexAttribute { semanticName = "BLENDWEIGHT", format = VertexInputFormat.eR32G32B32A32_SFloat, offset = 8, sematicIndex = 0 },
        },
    };

    public ForwardPbrRenderer(string forwardShaderPath = DefaultForwardShaderPath, string shadowShaderPath = DefaultShadowShaderPath,
        string skinnedForwardShaderPath = DefaultSkinnedForwardShaderPath, string skinnedShadowShaderPath = DefaultSkinnedShadowShaderPath,
        string skyShaderPath = DefaultSkyShaderPath, string bloomShaderPath = DefaultBloomShaderPath,
        string postProcessShaderPath = DefaultPostProcessShaderPath)
    {
        m_forwardShaderPath = string.IsNullOrWhiteSpace(forwardShaderPath) ? DefaultForwardShaderPath : forwardShaderPath;
        m_shadowShaderPath = string.IsNullOrWhiteSpace(shadowShaderPath) ? DefaultShadowShaderPath : shadowShaderPath;
        m_skinnedForwardShaderPath = string.IsNullOrWhiteSpace(skinnedForwardShaderPath) ? DefaultSkinnedForwardShaderPath : skinnedForwardShaderPath;
        m_skinnedShadowShaderPath = string.IsNullOrWhiteSpace(skinnedShadowShaderPath) ? DefaultSkinnedShadowShaderPath : skinnedShadowShaderPath;
        m_skyShaderPath = string.IsNullOrWhiteSpace(skyShaderPath) ? DefaultSkyShaderPath : skyShaderPath;
        m_bloomShaderPath = string.IsNullOrWhiteSpace(bloomShaderPath) ? DefaultBloomShaderPath : bloomShaderPath;
        m_postProcessShaderPath = string.IsNullOrWhiteSpace(postProcessShaderPath) ? DefaultPostProcessShaderPath : postProcessShaderPath;
        m_forwardShaderInfo = new ShaderInfo { path = m_forwardShaderPath };
        m_shadowShaderInfo = new ShaderInfo { path = m_shadowShaderPath };
        m_skinnedForwardShaderInfo = new ShaderInfo { path = m_skinnedForwardShaderPath };
        m_skinnedShadowShaderInfo = new ShaderInfo { path = m_skinnedShadowShaderPath };
        m_skyShaderInfo = new ShaderInfo { path = m_skyShaderPath };
        m_bloomShaderInfo = new ShaderInfo { path = m_bloomShaderPath };
        m_postProcessShaderInfo = new ShaderInfo { path = m_postProcessShaderPath };
    }

    /// <summary>Optional camera provider; defaults to a scene Camera entity or <see cref="ForwardPbrCamera.Default"/>.</summary>
    public Func<ViewportFrame, Scene, ForwardPbrCamera> CameraProvider { get; set; }

    /// <summary>
    /// RENDER-02 D1: optional zero-allocation collector for pure-data skinned PBR draws. The renderer clears its
    /// internal reused list then invokes this callback once per frame (same frame.Graph static + skinned merge).
    /// </summary>
    public Action<ViewportFrame, Scene, List<ForwardPbrSkinnedDraw>> CollectSkinnedDraws { get; set; }

    /// <summary>Color attachment clear color for the forward pass.</summary>
    public Vector3 ClearColor { get; set; } = new Vector3(0.02f, 0.03f, 0.05f);

    /// <summary>When false the forward pass loads the existing color attachment (for RuntimeUI / debug overlays).</summary>
    public bool ClearColorTarget { get; set; } = true;

    public int LastDrawCount { get; private set; }
    public int LastSkinnedDrawCount { get; private set; }
    public int LastUploadedSkinMatrixCount { get; private set; }
    public uint SkinMatrixBufferCapacity => m_skinMatrixCapacity;
    public int LastShadowCasterCount { get; private set; }
    public bool LastShadowEnabled { get; private set; }
    public int LastLocalLightCount { get; private set; }
    public bool LastSkyRendered { get; private set; }
    public bool LastBloomActive { get; private set; }
    public int LastDebugLineVertexCount => m_debugLineRenderer.LastRenderedVertexCount;
    private readonly DebugLineRenderer m_debugLineRenderer = new();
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
        LastSkinnedDrawCount = 0;
        LastUploadedSkinMatrixCount = 0;

        string forwardType = ResolveStructTypeName(device, ref m_forwardStructTypeName, m_forwardShaderPath, ForwardParamBlockName);
        string shadowType = ResolveStructTypeName(device, ref m_shadowStructTypeName, m_shadowShaderPath, ShadowParamBlockName);
        string postType = ResolveStructTypeName(device, ref m_postProcessStructTypeName, m_postProcessShaderPath, PostProcessParamBlockName);
        if (string.IsNullOrEmpty(forwardType) || string.IsNullOrEmpty(shadowType) || string.IsNullOrEmpty(postType))
        {
            frame.Diagnostic = "ForwardPbr: shader root parameter block not found";
            return false;
        }

        m_assetDatabase = ResolveAssetDatabase();
        Scene scene = frame.GetSceneSnapshot();
        m_contentRoot = ResolveContentRoot(scene, m_assetDatabase);

        SceneComponentRegistry registry = SceneComponentRegistry.Active;
        Dictionary<string, Matrix4x4> worlds = scene?.Entities != null
            ? SceneTransformMath.SolveWorldMatrices(scene)
            : null;
        ForwardPbrCamera camera = ResolveCamera(frame, scene, worlds);
        Matrix4x4 viewProjection = camera.CreateViewProjection(frame.Width, frame.Height);
        Matrix4x4 invViewProjection = Matrix4x4.Invert(viewProjection, out Matrix4x4 invVP) ? invVP : Matrix4x4.Identity;
        ResolveLight(scene, registry, worlds, out DirectionalLight light, out Vector3 lightDir);
        ResolveEnvironmentLighting(scene, registry, out EnvironmentLighting envLight, out bool hasEnvLight);
        int localLightCount = CollectLocalLights(scene, registry, worlds, m_stagingLocalLights);
        LastLocalLightCount = localLightCount;

        bool renderSky = hasEnvLight && envLight.RenderSky;
        string skyType = null;
        if (renderSky)
        {
            skyType = ResolveStructTypeName(device, ref m_skyStructTypeName, m_skyShaderPath, SkyParamBlockName);
            if (string.IsNullOrEmpty(skyType))
                renderSky = false;
        }
        LastSkyRendered = renderSky;

        float exposure = hasEnvLight ? SanitizeExposure(envLight.Exposure) : 1.0f;
        float bloomThreshold = hasEnvLight ? SanitizeNonNegative(envLight.BloomThreshold, 1.25f) : 1.25f;
        float bloomIntensity = hasEnvLight ? SanitizeNonNegative(envLight.BloomIntensity, 0f) : 0f;
        bool bloomActive = bloomIntensity > 0f;
        string bloomType = null;
        if (bloomActive)
        {
            bloomType = ResolveStructTypeName(device, ref m_bloomStructTypeName, m_bloomShaderPath, BloomParamBlockName);
            if (string.IsNullOrEmpty(bloomType))
            {
                bloomActive = false;
                bloomIntensity = 0f;
            }
        }
        LastBloomActive = bloomActive;

        m_draws.Clear();
        CollectDraws(device, graph, scene, registry, worlds);
        int drawCount = m_draws.Count;
        LastDrawCount = drawCount;

        // RENDER-02: collect pure-data skinned submissions (reused list -> zero steady-state allocations).
        m_skinnedDraws.Clear();
        CollectSkinnedDraws?.Invoke(frame, scene, m_skinnedDraws);
        m_skinnedEntries.Clear();
        for (int i = 0; i < m_skinnedDraws.Count; ++i)
        {
            ForwardPbrSkinnedDraw submission = m_skinnedDraws[i];
            if (!IsFiniteMatrix(submission.Model)) continue;
            CachedMesh skinnedMesh = ResolveSkinnedMesh(device, graph, submission);
            if (skinnedMesh == null) continue;
            m_skinnedEntries.Add(new SkinnedDrawEntry
            {
                Mesh = skinnedMesh,
                Model = submission.Model,
                Material = GetOrLoadMaterial(m_assetDatabase, m_contentRoot, submission.Material),
                CpuSkinMatrices = submission.CpuSkinMatrices,
            });
        }
        int skinnedCount = m_skinnedEntries.Count;
        LastSkinnedDrawCount = skinnedCount;

        string skinnedForwardType = null;
        string skinnedShadowType = null;
        if (skinnedCount > 0)
        {
            skinnedForwardType = ResolveStructTypeName(device, ref m_skinnedForwardStructTypeName, m_skinnedForwardShaderPath, SkinnedForwardParamBlockName);
            skinnedShadowType = ResolveStructTypeName(device, ref m_skinnedShadowStructTypeName, m_skinnedShadowShaderPath, SkinnedShadowParamBlockName);
            if (string.IsNullOrEmpty(skinnedForwardType) || string.IsNullOrEmpty(skinnedShadowType))
            {
                frame.Diagnostic = "ForwardPbr: skinned shader root parameter block not found";
                return false;
            }
        }

        DebugLineRenderer.EmitSceneVisualizations(
            frame.DebugDraw,
            frame.DebugDrawOptions,
            scene,
            registry,
            worlds,
            (float)frame.Width / Math.Max(1u, frame.Height));
        bool hasDebugLines = frame.DebugDraw != null && !frame.DebugDraw.IsEmpty;

        if (drawCount == 0 && skinnedCount == 0 && !renderSky)
        {
            LastShadowCasterCount = 0;
            LastShadowEnabled = false;
            LastBloomActive = false;
            Vector3 clear = ClearColor;
            if (ClearColorTarget)
            {
                graph.Rast(RenderPass.New(frame.Color,
                    AttachmentConfig.Clear(GraphicsClearValue.ClearColor(clear.X, clear.Y, clear.Z, 1f))));
            }
            else
            {
                graph.Rast(RenderPass.New(frame.Color,
                    AttachmentConfig.Create(EAttachmentLoadOp.eLoad, EAttachmentStoreOp.eStore)));
            }
            if (hasDebugLines)
            {
                m_debugLineRenderer.RecordPass(frame, frame.DebugDraw, viewProjection, default, hasDepthTarget: false);
                LastShaderStructAllocations = m_debugLineRenderer.LastShaderStructAllocations;
            }
            else
            {
                m_debugLineRenderer.RecordPass(frame, null, viewProjection, default, hasDepthTarget: false);
            }
            return true;
        }

        int casterCount = 0;
        for (int i = 0; i < drawCount; ++i)
            if (m_draws[i].Material.CastShadows) casterCount++;
        for (int i = 0; i < skinnedCount; ++i)
            if (m_skinnedEntries[i].Material.CastShadows) casterCount++;
        bool shadowsActive = light.CastShadows && casterCount > 0;
        LastShadowCasterCount = casterCount;
        LastShadowEnabled = shadowsActive;

        Matrix4x4 lightVP = ForwardPbrMath.CreateLightViewProjection(lightDir, camera.Target, light.ShadowOrthoExtent, ShadowMapSize);

        if (m_sceneLightBuffer == null)
        {
            m_sceneLightBuffer = device.CreateGPUBuffer(
                EBufferUsage.eStructuredBuffer | EBufferUsage.eDataDst, 1, SceneLightUniform.Stride);
        }
        if (m_localLightBuffer == null)
        {
            m_localLightBuffer = device.CreateGPUBuffer(
                EBufferUsage.eStructuredBuffer | EBufferUsage.eDataDst, MaxLocalLights, LocalLightUniform.Stride);
        }
        if (m_fullscreenTriangleBuffer == null)
        {
            m_fullscreenTriangleBuffer = device.CreateGPUBuffer(
                EBufferUsage.eVertexBuffer | EBufferUsage.eDataDst, 3, 16);
            graph.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(m_fullscreenTriangleBuffer),
                MemoryMarshal.AsBytes(FullscreenTriangleVertices.AsSpan()), 0);
        }
        Gfx.BufferHandle sceneLightHandle = Gfx.BufferHandle.FromGPUBuffer(m_sceneLightBuffer);
        Gfx.BufferHandle localLightHandle = Gfx.BufferHandle.FromGPUBuffer(m_localLightBuffer);
        Gfx.BufferHandle fullscreenHandle = Gfx.BufferHandle.FromGPUBuffer(m_fullscreenTriangleBuffer);
        Gfx.BufferHandle objectHandle = default;
        Gfx.BufferHandle drawIndexHandle = default;
        if (drawCount > 0)
        {
            EnsureUniformBuffers(device, graph, drawCount, out bool objectsRebuilt);
            objectHandle = Gfx.BufferHandle.FromGPUBuffer(m_objectBuffer);
            drawIndexHandle = Gfx.BufferHandle.FromGPUBuffer(m_drawIndexBuffer);
            if (objectsRebuilt)
            {
                foreach (CachedMaterial cached in m_materials.Values)
                {
                    cached.ForwardParams?.SetBuffer("objects", objectHandle, 0u);
                    cached.ShadowParams?.SetBuffer("objects", objectHandle, 0u);
                }
            }
        }

        // RENDER-02: on-demand skinned buffers; a single 2x-growing skin matrix buffer + skinned objects.
        Gfx.BufferHandle skinnedObjectHandle = default;
        Gfx.BufferHandle skinMatrixHandle = default;
        Gfx.BufferHandle skinnedDrawIndexHandle = default;
        if (skinnedCount > 0)
        {
            EnsureSkinnedBuffers(device, graph, skinnedCount, out bool skinRebuilt, out bool skinnedObjectsRebuilt);
            skinnedObjectHandle = Gfx.BufferHandle.FromGPUBuffer(m_skinnedObjectBuffer);
            skinMatrixHandle = Gfx.BufferHandle.FromGPUBuffer(m_skinMatrixBuffer);
            skinnedDrawIndexHandle = Gfx.BufferHandle.FromGPUBuffer(m_skinnedDrawIndexBuffer);
            if (skinRebuilt || skinnedObjectsRebuilt)
                RebindSkinnedMaterialBuffers(skinnedObjectHandle, skinMatrixHandle, skinnedObjectsRebuilt, skinRebuilt);
        }

        EnsureFallbackTextures(device, graph);

        // Resolve material textures/flags once per material per frame (shared by static + skinned draws).
        for (int i = 0; i < drawCount; ++i)
            EnsureMaterialFrameResources(device, graph, m_draws[i].Material);
        for (int i = 0; i < skinnedCount; ++i)
            EnsureMaterialFrameResources(device, graph, m_skinnedEntries[i].Material);

        // Create static / skinned ShaderStructs lazily (steady-state zero allocations; static-only scenes never
        // allocate skinned structs, and skinned-only scenes never allocate static structs).
        for (int i = 0; i < drawCount; ++i)
        {
            EnsureStaticMaterialParams(device, m_draws[i].Material, forwardType, shadowType,
                sceneLightHandle, objectHandle, localLightHandle, shadowsActive, ref structAllocs);
        }
        for (int i = 0; i < skinnedCount; ++i)
        {
            EnsureSkinnedMaterialParams(device, m_skinnedEntries[i].Material, skinnedForwardType, skinnedShadowType,
                sceneLightHandle, skinnedObjectHandle, skinMatrixHandle, localLightHandle, shadowsActive, ref structAllocs);
        }

        EnsurePostProcessParams(device, sceneLightHandle, renderSky ? skyType : null, bloomActive ? bloomType : null,
            postType, bloomActive, ref structAllocs);

        // Upload global scene light uniform (320 bytes).
        float shadowTexel = 1f / ShadowMapSize;
        float envIntensity = hasEnvLight ? SanitizeAmbientIntensity(envLight.EnvironmentIntensity) : 0f;
        float sunDiskSize = hasEnvLight ? Math.Clamp(float.IsFinite(envLight.SunDiskSize) ? envLight.SunDiskSize : 0.025f, 0.002f, 0.5f) : 0.025f;
        var lightData = new SceneLightUniform
        {
            ViewProj = Matrix4x4.Transpose(viewProjection),
            LightVP = Matrix4x4.Transpose(lightVP),
            CameraPosAmbientIntensity = new Vector4(camera.Position.X, camera.Position.Y, camera.Position.Z, SanitizeAmbientIntensity(light.AmbientIntensity)),
            LightDirIntensity = new Vector4(lightDir.X, lightDir.Y, lightDir.Z, SanitizeIntensity(light.Intensity)),
            LightColorShadowTexel = new Vector4(light.Color.X, light.Color.Y, light.Color.Z, shadowTexel),
            AmbientColorShadowDepthBias = new Vector4(light.AmbientColor.X, light.AmbientColor.Y, light.AmbientColor.Z, SanitizeDepthBias(light.ShadowDepthBias)),
            ShadowParams = new Vector4(SanitizeNormalBias(light.ShadowNormalBias), ShadowMapSize, shadowsActive ? 1f : 0f, 0f),
            InvViewProj = Matrix4x4.Transpose(invViewProjection),
            SkyZenithEnvIntensity = new Vector4(envLight.SkyZenithColor.X, envLight.SkyZenithColor.Y, envLight.SkyZenithColor.Z, envIntensity),
            SkyHorizonSunDisk = new Vector4(envLight.SkyHorizonColor.X, envLight.SkyHorizonColor.Y, envLight.SkyHorizonColor.Z, sunDiskSize),
            GroundColorLocalLightCount = new Vector4(envLight.GroundColor.X, envLight.GroundColor.Y, envLight.GroundColor.Z, localLightCount),
        };
        graph.ScheduleData(sceneLightHandle, MemoryMarshal.AsBytes(MemoryMarshal.CreateReadOnlySpan(ref lightData, 1)), 0);

        // Upload active local lights (at least 1 zero-intensity dummy record when count == 0).
        int uploadLights = Math.Max(1, localLightCount);
        if (localLightCount == 0) m_stagingLocalLights[0] = default;
        graph.ScheduleData(localLightHandle, MemoryMarshal.AsBytes(m_stagingLocalLights.AsSpan(0, uploadLights)), 0);

        // Upload per-instance static object uniforms (model / normal matrix / material params).
        if (drawCount > 0)
        {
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
        }

        if (skinnedCount > 0)
        {
            // Pack skinned objects + skin matrices into reusable staging arrays: each CPU (row-vector) skin
            // matrix is transposed exactly once before upload; empty slices fall back to one identity slot.
            int matrixCursor = 0;
            for (int i = 0; i < skinnedCount; ++i)
            {
                SkinnedDrawEntry draw = m_skinnedEntries[i];
                uint jointCount = PackSkinMatricesForUpload(draw.CpuSkinMatrices.Span, m_stagingSkinMatrices.AsSpan(matrixCursor));
                m_stagingSkinnedObjects[i] = new SkinnedObjectUniform
                {
                    Model = Matrix4x4.Transpose(draw.Model),
                    NormalMatrix = ForwardPbrMath.ComputeNormalMatrixUpload(draw.Model),
                    BaseColorFactor = draw.Material.BaseColorFactor,
                    MaterialParams = new Vector4(draw.Material.MetallicFactor, draw.Material.RoughnessFactor, draw.Material.AlphaCutoff, draw.Material.MaterialFlags),
                    SkinMatrixOffset = (uint)matrixCursor,
                    JointCount = jointCount,
                };
                matrixCursor += (int)jointCount;
            }
            LastUploadedSkinMatrixCount = matrixCursor;
            graph.ScheduleData(skinMatrixHandle, MemoryMarshal.AsBytes(m_stagingSkinMatrices.AsSpan(0, matrixCursor)), 0);
            graph.ScheduleData(skinnedObjectHandle, MemoryMarshal.AsBytes(m_stagingSkinnedObjects.AsSpan(0, skinnedCount)), 0);
        }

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

            var shadowStatesCulled = ScriptRenderGraph.CreatePipelineStates();
            shadowStatesCulled.depthStencilStates.depthTestEnable = true;
            shadowStatesCulled.depthStencilStates.depthWriteEnable = true;
            shadowStatesCulled.depthStencilStates.depthCompareOp = ECompareOp.eLess;
            shadowStatesCulled.rasterizationStates.cullMode = ECullMode.eBack;

            var shadowStatesDoubleSided = shadowStatesCulled;
            shadowStatesDoubleSided.rasterizationStates.cullMode = ECullMode.eNone;

            var shadowColorAttach = AttachmentConfig.Clear(GraphicsClearValue.ClearColor(1f, 1f, 1f, 1f));
            var shadowPass = RenderPass.New(shadowLinear, shadowImage, shadowColorAttach, AttachmentConfig.ClearDepthStencil())
                .SetPipelineState(shadowStatesCulled);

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
                        .SetPipelineState(material.DoubleSided ? shadowStatesDoubleSided : shadowStatesCulled)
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

            // RENDER-02: skinned shadow batches recorded into the same Pass 1 / same 2048x2048 depth map.
            // Opaque uses 3 streams (Position+aliased UV, SkinStream, DrawIndex); AlphaTest adds ShadowUvStream.
            var skinnedShadowBatches = new Dictionary<CachedMaterial, DrawCallBatch>();
            var skinnedShadowBatchOrder = new List<DrawCallBatch>();
            for (int i = 0; i < skinnedCount; ++i)
            {
                SkinnedDrawEntry draw = m_skinnedEntries[i];
                CachedMaterial material = draw.Material;
                if (!material.CastShadows || material.SkinnedShadowParams == null || draw.Mesh.SkinBuffer == null) continue;

                if (!skinnedShadowBatches.TryGetValue(material, out DrawCallBatch batch))
                {
                    bool alphaTest = material.AlphaCutoff > 0f;
                    batch = DrawCallBatch.New()
                        .SetPipelineState(material.DoubleSided ? shadowStatesDoubleSided : shadowStatesCulled)
                        .SetShaderInfo(m_skinnedShadowShaderInfo)
                        .SetParam(SkinnedShadowParamBlockName, material.SkinnedShadowParams)
                        .VertexStream("positions", alphaTest ? PositionStreamLayout : OpaqueShadowPositionLayout)
                        .VertexStream("skin", SkinStreamLayout)
                        .VertexStream("drawIdx", DrawIndexStreamLayout);
                    if (alphaTest) batch.VertexStream("uvs", ShadowUvStreamLayout);
                    skinnedShadowBatches[material] = batch;
                    skinnedShadowBatchOrder.Add(batch);
                }

                DrawCall call = DrawCall.New()
                    .SetVertexBuffer("positions", Gfx.BufferHandle.FromGPUBuffer(draw.Mesh.PositionBuffer))
                    .SetVertexBuffer("skin", Gfx.BufferHandle.FromGPUBuffer(draw.Mesh.SkinBuffer))
                    .SetIndexBuffer(EIndexBufferType.e32, Gfx.BufferHandle.FromGPUBuffer(draw.Mesh.IndexBuffer));
                if (material.AlphaCutoff > 0f)
                    call.SetVertexBuffer("uvs", Gfx.BufferHandle.FromGPUBuffer(draw.Mesh.AttributeBuffer));
                call.SetVertexBuffer("drawIdx", skinnedDrawIndexHandle)
                    .DrawIndexed(draw.Mesh.IndexCount, 1u, 0u, 0, (uint)i);
                batch.DrawCall(call);
            }
            for (int i = 0; i < skinnedShadowBatchOrder.Count; ++i) shadowPass.Batch(skinnedShadowBatchOrder[i]);
            graph.Rast(shadowPass);
        }

        // Pass 2: HDR forward PBR shading (+ optional procedural sky) into RGBA16F target.
        Gfx.ImageHandle hdrColor = Gfx.ImageHandle.FromName(HdrColorImageName);
        graph.AllocImage(hdrColor, new Gfx.GPUTextureDescriptor
        {
            format = ETextureFormat.E_R16G16B16A16_SFLOAT,
            textureType = ETextureType.e2D,
            width = frame.Width,
            height = frame.Height,
            layers = 1,
            mipLevels = 1,
            samples = EMultiSampleCount.e1,
        });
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
        var statesCulled = ScriptRenderGraph.CreatePipelineStates();
        statesCulled.depthStencilStates.depthTestEnable = true;
        statesCulled.depthStencilStates.depthWriteEnable = true;
        statesCulled.depthStencilStates.depthCompareOp = ECompareOp.eLess;
        statesCulled.rasterizationStates.cullMode = ECullMode.eBack;

        var statesDoubleSided = statesCulled;
        statesDoubleSided.rasterizationStates.cullMode = ECullMode.eNone;

        // Clear HDR alpha = 0 so untouched background pixels are distinguished from shaded geometry/sky (alpha = 1).
        var hdrClearAttach = AttachmentConfig.Clear(GraphicsClearValue.ClearColor(0f, 0f, 0f, 0f));
        var pass = RenderPass.New(hdrColor, depth, hdrClearAttach, AttachmentConfig.ClearDepthStencil())
            .SetPipelineState(statesCulled);

        var forwardBatches = new Dictionary<CachedMaterial, DrawCallBatch>();
        var forwardBatchOrder = new List<DrawCallBatch>();
        for (int i = 0; i < drawCount; ++i)
        {
            DrawEntry draw = m_draws[i];
            CachedMaterial material = draw.Material;

            if (!forwardBatches.TryGetValue(material, out DrawCallBatch batch))
            {
                batch = DrawCallBatch.New()
                    .SetPipelineState(material.DoubleSided ? statesDoubleSided : statesCulled)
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

        // RENDER-02: skinned forward PBR batches recorded into the same Pass 2 HDR color/depth target.
        var skinnedForwardBatches = new Dictionary<CachedMaterial, DrawCallBatch>();
        var skinnedForwardBatchOrder = new List<DrawCallBatch>();
        for (int i = 0; i < skinnedCount; ++i)
        {
            SkinnedDrawEntry draw = m_skinnedEntries[i];
            CachedMaterial material = draw.Material;
            if (material.SkinnedForwardParams == null || draw.Mesh.SkinBuffer == null) continue;

            if (!skinnedForwardBatches.TryGetValue(material, out DrawCallBatch batch))
            {
                batch = DrawCallBatch.New()
                    .SetPipelineState(material.DoubleSided ? statesDoubleSided : statesCulled)
                    .SetShaderInfo(m_skinnedForwardShaderInfo)
                    .SetParam(SkinnedForwardParamBlockName, material.SkinnedForwardParams)
                    .VertexStream("positions", PositionStreamLayout)
                    .VertexStream("attributes", AttributeStreamLayout)
                    .VertexStream("skin", SkinStreamLayout)
                    .VertexStream("drawIdx", DrawIndexStreamLayout);
                skinnedForwardBatches[material] = batch;
                skinnedForwardBatchOrder.Add(batch);
            }

            DrawCall call = DrawCall.New()
                .SetVertexBuffer("positions", Gfx.BufferHandle.FromGPUBuffer(draw.Mesh.PositionBuffer))
                .SetVertexBuffer("attributes", Gfx.BufferHandle.FromGPUBuffer(draw.Mesh.AttributeBuffer))
                .SetVertexBuffer("skin", Gfx.BufferHandle.FromGPUBuffer(draw.Mesh.SkinBuffer))
                .SetVertexBuffer("drawIdx", skinnedDrawIndexHandle)
                .SetIndexBuffer(EIndexBufferType.e32, Gfx.BufferHandle.FromGPUBuffer(draw.Mesh.IndexBuffer))
                .DrawIndexed(draw.Mesh.IndexCount, 1u, 0u, 0, (uint)i);
            batch.DrawCall(call);
        }
        for (int i = 0; i < skinnedForwardBatchOrder.Count; ++i) pass.Batch(skinnedForwardBatchOrder[i]);

        // RENDER-03: procedural sky background drawn at z = 1.0 with eLEqual and depthWriteEnable = false.
        if (renderSky && m_skyParams != null)
        {
            var skyStates = ScriptRenderGraph.CreatePipelineStates();
            skyStates.depthStencilStates.depthTestEnable = true;
            skyStates.depthStencilStates.depthWriteEnable = false;
            skyStates.depthStencilStates.depthCompareOp = ECompareOp.eLEqual;
            skyStates.rasterizationStates.cullMode = ECullMode.eNone;
            pass.Batch(DrawCallBatch.New()
                .SetPipelineState(skyStates)
                .SetShaderInfo(m_skyShaderInfo)
                .SetParam(SkyParamBlockName, m_skyParams)
                .VertexStream("quad", FullscreenTriangleLayout)
                .DrawCall(DrawCall.New().SetVertexBuffer("quad", fullscreenHandle).Draw(3)));
        }

        graph.Rast(pass);

        var fullscreenStates = ScriptRenderGraph.CreatePipelineStates();
        fullscreenStates.depthStencilStates.depthTestEnable = false;
        fullscreenStates.depthStencilStates.depthWriteEnable = false;
        fullscreenStates.rasterizationStates.cullMode = ECullMode.eNone;

        // Pass 3 (optional): half-resolution Bloom extract + separable 9-tap H/V blur (bypassed when BloomIntensity <= 0).
        if (bloomActive && m_bloomExtractParams != null && m_bloomHorizParams != null && m_bloomVertParams != null)
        {
            uint bw = Math.Max(1u, frame.Width / 2u);
            uint bh = Math.Max(1u, frame.Height / 2u);
            Gfx.ImageHandle bloomA = Gfx.ImageHandle.FromName(BloomAImageName);
            Gfx.ImageHandle bloomB = Gfx.ImageHandle.FromName(BloomBImageName);
            var bloomDesc = new Gfx.GPUTextureDescriptor
            {
                format = ETextureFormat.E_R16G16B16A16_SFLOAT,
                textureType = ETextureType.e2D,
                width = bw,
                height = bh,
                layers = 1,
                mipLevels = 1,
                samples = EMultiSampleCount.e1,
            };
            graph.AllocImage(bloomA, bloomDesc);
            graph.AllocImage(bloomB, bloomDesc);

            float softKnee = MathF.Max(bloomThreshold * 0.5f, 0.05f);
            var extractCfg = new BloomConfigUniform
            {
                Params = new Vector4(bloomThreshold, softKnee, 0f, 0f),
                TexelSize = new Vector4(1f / frame.Width, 1f / frame.Height, 0f, 0f),
            };
            var horizCfg = new BloomConfigUniform
            {
                Params = new Vector4(bloomThreshold, softKnee, 1f, 0f),
                TexelSize = new Vector4(1f / bw, 1f / bh, 0f, 0f),
            };
            var vertCfg = new BloomConfigUniform
            {
                Params = new Vector4(bloomThreshold, softKnee, 2f, 0f),
                TexelSize = new Vector4(1f / bw, 1f / bh, 0f, 0f),
            };
            graph.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(m_bloomExtractConfigBuffer),
                MemoryMarshal.AsBytes(MemoryMarshal.CreateReadOnlySpan(ref extractCfg, 1)), 0);
            graph.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(m_bloomHorizConfigBuffer),
                MemoryMarshal.AsBytes(MemoryMarshal.CreateReadOnlySpan(ref horizCfg, 1)), 0);
            graph.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(m_bloomVertConfigBuffer),
                MemoryMarshal.AsBytes(MemoryMarshal.CreateReadOnlySpan(ref vertCfg, 1)), 0);

            var bloomClear = AttachmentConfig.Clear(GraphicsClearValue.ClearColor(0f, 0f, 0f, 1f));
            graph.Rast(RenderPass.New(bloomA, bloomClear)
                .SetPipelineState(fullscreenStates)
                .Batch(DrawCallBatch.New()
                    .SetPipelineState(fullscreenStates)
                    .SetShaderInfo(m_bloomShaderInfo)
                    .SetParam(BloomParamBlockName, m_bloomExtractParams)
                    .VertexStream("quad", FullscreenTriangleLayout)
                    .DrawCall(DrawCall.New().SetVertexBuffer("quad", fullscreenHandle).Draw(3))));

            graph.Rast(RenderPass.New(bloomB, bloomClear)
                .SetPipelineState(fullscreenStates)
                .Batch(DrawCallBatch.New()
                    .SetPipelineState(fullscreenStates)
                    .SetShaderInfo(m_bloomShaderInfo)
                    .SetParam(BloomParamBlockName, m_bloomHorizParams)
                    .VertexStream("quad", FullscreenTriangleLayout)
                    .DrawCall(DrawCall.New().SetVertexBuffer("quad", fullscreenHandle).Draw(3))));

            graph.Rast(RenderPass.New(bloomA, bloomClear)
                .SetPipelineState(fullscreenStates)
                .Batch(DrawCallBatch.New()
                    .SetPipelineState(fullscreenStates)
                    .SetShaderInfo(m_bloomShaderInfo)
                    .SetParam(BloomParamBlockName, m_bloomVertParams)
                    .VertexStream("quad", FullscreenTriangleLayout)
                    .DrawCall(DrawCall.New().SetVertexBuffer("quad", fullscreenHandle).Draw(3))));
        }

        // Pass 4: fullscreen HDR -> LDR ACES ToneMap + sRGB output into frame.Color.
        Vector3 clearColor = ClearColor;
        var toneMapCfg = new ToneMapConfigUniform
        {
            ExposureBloomClear = new Vector4(exposure, bloomActive ? bloomIntensity : 0f, ClearColorTarget ? 1f : 0f, 0f),
            ClearColor = new Vector4(clearColor.X, clearColor.Y, clearColor.Z, 1f),
        };
        graph.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(m_toneMapConfigBuffer),
            MemoryMarshal.AsBytes(MemoryMarshal.CreateReadOnlySpan(ref toneMapCfg, 1)), 0);

        var outputAttach = ClearColorTarget
            ? AttachmentConfig.Clear(GraphicsClearValue.ClearColor(clearColor.X, clearColor.Y, clearColor.Z, 1f))
            : AttachmentConfig.Create(EAttachmentLoadOp.eLoad, EAttachmentStoreOp.eStore);
        graph.Rast(RenderPass.New(frame.Color, outputAttach)
            .SetPipelineState(fullscreenStates)
            .Batch(DrawCallBatch.New()
                .SetPipelineState(fullscreenStates)
                .SetShaderInfo(m_postProcessShaderInfo)
                .SetParam(PostProcessParamBlockName, m_toneMapParams)
                .VertexStream("quad", FullscreenTriangleLayout)
                .DrawCall(DrawCall.New().SetVertexBuffer("quad", fullscreenHandle).Draw(3))));

        // Pass 5 (optional, ED-12): crisp 3D debug wireframe lines rendered after ToneMap using Pass 2 depth buffer.
        if (hasDebugLines)
        {
            m_debugLineRenderer.RecordPass(frame, frame.DebugDraw, viewProjection, depth, hasDepthTarget: true);
            structAllocs += m_debugLineRenderer.LastShaderStructAllocations;
        }
        else
        {
            m_debugLineRenderer.RecordPass(frame, null, viewProjection, default, hasDepthTarget: false);
        }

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
    private static float SanitizeExposure(float v) => float.IsFinite(v) && v > 0f ? Math.Clamp(v, 0.01f, 64f) : 1.0f;
    private static float SanitizeNonNegative(float v, float fallback) => float.IsFinite(v) ? Math.Clamp(v, 0f, 1000f) : fallback;
    private static float SanitizeDepthBias(float v) => float.IsFinite(v) ? Math.Clamp(v, 0f, 0.2f) : 0.0015f;
    private static float SanitizeNormalBias(float v) => float.IsFinite(v) ? Math.Clamp(v, 0f, 1f) : 0.02f;

    private ForwardPbrCamera ResolveCamera(ViewportFrame frame, Scene scene, Dictionary<string, Matrix4x4> worlds)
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
                Matrix4x4 world = Matrix4x4.Identity;
                if (worlds != null && !string.IsNullOrEmpty(cameraEntity.Id) && worlds.TryGetValue(cameraEntity.Id, out Matrix4x4 solved) && IsFiniteMatrix(solved))
                {
                    world = solved;
                }
                else
                {
                    world = SceneTransformMath.CreateModelMatrix(
                        SceneTransformMath.ToVector3(cameraEntity.Transform.Position),
                        SceneTransformMath.ToVector3(cameraEntity.Transform.Rotation),
                        Vector3.One);
                }
                Vector3 position = world.Translation;
                Vector3 forward = ForwardPbrMath.NormalizeOr(Vector3.TransformNormal(new Vector3(0f, 0f, -1f), world), new Vector3(0f, 0f, -1f));
                Vector3 up = ForwardPbrMath.NormalizeOr(Vector3.TransformNormal(Vector3.UnitY, world), Vector3.UnitY);
                return new ForwardPbrCamera(position, position + forward, up, cam.VerticalFovDegrees, cam.NearClip, cam.FarClip).Sanitized();
            }
        }
        return ForwardPbrCamera.Default.Sanitized();
    }

    private static void ResolveLight(Scene scene, SceneComponentRegistry registry, Dictionary<string, Matrix4x4> worlds,
        out DirectionalLight light, out Vector3 lightDir)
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
                    if (worlds != null && !string.IsNullOrEmpty(entity.Id) && worlds.TryGetValue(entity.Id, out Matrix4x4 world) && IsFiniteMatrix(world))
                        lightDir = ForwardPbrMath.GetWorldLightDirection(world);
                    else
                        lightDir = ForwardPbrMath.GetLightDirection(entity.Transform);
                    break;
                }
            }
        }
        if (!ForwardPbrMath.IsFinite(lightDir)) lightDir = ForwardPbrMath.DefaultLightDirection;
        light.Color = ForwardPbrMath.IsFinite(light.Color) ? Vector3.Max(light.Color, Vector3.Zero) : Vector3.One;
        light.AmbientColor = ForwardPbrMath.IsFinite(light.AmbientColor) ? Vector3.Max(light.AmbientColor, Vector3.Zero) : new Vector3(0.18f, 0.22f, 0.28f);
    }

    internal static void ResolveEnvironmentLighting(Scene scene, SceneComponentRegistry registry,
        out EnvironmentLighting env, out bool hasEnv)
    {
        env = new EnvironmentLighting();
        hasEnv = false;
        if (scene?.Entities != null && registry != null)
        {
            foreach (Entity entity in scene.Entities)
            {
                if (entity == null) continue;
                if (entity.TryGetComponent(out EnvironmentLighting candidate, registry))
                {
                    env = candidate;
                    hasEnv = true;
                    break;
                }
            }
        }
        env.SkyZenithColor = ForwardPbrMath.IsFinite(env.SkyZenithColor) ? Vector3.Max(env.SkyZenithColor, Vector3.Zero) : new Vector3(0.14f, 0.30f, 0.62f);
        env.SkyHorizonColor = ForwardPbrMath.IsFinite(env.SkyHorizonColor) ? Vector3.Max(env.SkyHorizonColor, Vector3.Zero) : new Vector3(0.55f, 0.70f, 0.88f);
        env.GroundColor = ForwardPbrMath.IsFinite(env.GroundColor) ? Vector3.Max(env.GroundColor, Vector3.Zero) : new Vector3(0.16f, 0.14f, 0.12f);
    }

    /// <summary>
    /// Deterministically collects up to <see cref="MaxLocalLights"/> active PointLight / SpotLight
    /// components using solved world matrices (honouring parent-child hierarchy).
    /// </summary>
    internal static int CollectLocalLights(
        Scene scene, SceneComponentRegistry registry, Dictionary<string, Matrix4x4> worlds,
        Span<LocalLightUniform> destination)
    {
        if (scene?.Entities == null || registry == null || destination.Length == 0) return 0;
        int limit = Math.Min(MaxLocalLights, destination.Length);
        int count = 0;

        foreach (Entity entity in scene.Entities)
        {
            if (entity == null || count >= limit) break;
            Matrix4x4 world = Matrix4x4.Identity;
            if (worlds != null && !string.IsNullOrEmpty(entity.Id) && worlds.TryGetValue(entity.Id, out Matrix4x4 solved))
            {
                world = solved;
            }
            else if (entity.Transform != null)
            {
                world = SceneTransformMath.CreateModelMatrix(
                    SceneTransformMath.ToVector3(entity.Transform.Position),
                    SceneTransformMath.ToVector3(entity.Transform.Rotation),
                    SceneTransformMath.ToVector3(entity.Transform.Scale));
            }
            if (!IsFiniteMatrix(world)) continue;
            Vector3 worldPos = world.Translation;
            if (!ForwardPbrMath.IsFinite(worldPos)) continue;

            if (entity.TryGetComponent(out PointLight pl, registry) && pl.Enabled && count < limit)
            {
                float intensity = SanitizeIntensity(pl.Intensity);
                float range = float.IsFinite(pl.Range) && pl.Range > 1e-4f ? MathF.Min(pl.Range, 10000f) : 0f;
                Vector3 color = ForwardPbrMath.IsFinite(pl.Color) ? Vector3.Max(pl.Color, Vector3.Zero) : Vector3.Zero;
                if (intensity > 0f && range > 0f && color.LengthSquared() > 0f)
                {
                    destination[count++] = new LocalLightUniform
                    {
                        PositionRange = new Vector4(worldPos, range),
                        ColorIntensity = new Vector4(color, intensity),
                        DirectionType = new Vector4(0f, -1f, 0f, 0f), // type = 0 (Point)
                        SpotCosParams = Vector4.Zero,
                    };
                }
            }

            if (entity.TryGetComponent(out SpotLight sl, registry) && sl.Enabled && count < limit)
            {
                float intensity = SanitizeIntensity(sl.Intensity);
                float range = float.IsFinite(sl.Range) && sl.Range > 1e-4f ? MathF.Min(sl.Range, 10000f) : 0f;
                Vector3 color = ForwardPbrMath.IsFinite(sl.Color) ? Vector3.Max(sl.Color, Vector3.Zero) : Vector3.Zero;
                if (intensity > 0f && range > 0f && color.LengthSquared() > 0f)
                {
                    float innerDeg = float.IsFinite(sl.InnerConeDegrees) ? Math.Clamp(sl.InnerConeDegrees, 0.5f, 89f) : 20f;
                    float outerDeg = float.IsFinite(sl.OuterConeDegrees) ? Math.Clamp(sl.OuterConeDegrees, innerDeg, 89.5f) : 35f;
                    float cosInner = MathF.Cos(innerDeg * (MathF.PI / 180f));
                    float cosOuter = MathF.Cos(outerDeg * (MathF.PI / 180f));
                    float invSpan = 1f / MathF.Max(cosInner - cosOuter, 1e-4f);
                    Vector3 worldDir = ForwardPbrMath.GetWorldLightDirection(world);
                    destination[count++] = new LocalLightUniform
                    {
                        PositionRange = new Vector4(worldPos, range),
                        ColorIntensity = new Vector4(color, intensity),
                        DirectionType = new Vector4(worldDir, 1f), // type = 1 (Spot)
                        SpotCosParams = new Vector4(cosOuter, invSpan, 0f, 0f),
                    };
                }
            }
        }
        return count;
    }

    private void CollectDraws(Gfx.CRenderBackend device, Gfx.GPUGraph graph, Scene scene, SceneComponentRegistry registry,
        Dictionary<string, Matrix4x4> worlds)
    {
        if (scene?.Entities == null) return;
        worlds ??= SceneTransformMath.SolveWorldMatrices(scene);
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
            SourceMesh = mesh,
            UploadedPositionLength = positions.Length,
            UploadedAttributeLength = attributes.Length,
            UploadedIndexLength = mesh.IndexData.Length,
            UploadedSkinLength = mesh.HasSkinning ? mesh.SkinStream.Length : 0,
        };
        graph.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(entry.PositionBuffer), positions.AsSpan(0, vertexCount * (int)Mesh.PositionStreamStride), 0);
        graph.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(entry.AttributeBuffer), attributes.AsSpan(0, vertexCount * (int)Mesh.AttributeStreamStride), 0);
        graph.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(entry.IndexBuffer), mesh.IndexData.AsSpan(0, (int)indexCount * sizeof(uint)), 0);
        m_meshes[key] = entry;
        return entry;
    }

    private CachedMesh ResolveSkinnedMesh(Gfx.CRenderBackend device, Gfx.GPUGraph graph, in ForwardPbrSkinnedDraw submission)
    {
        CachedMesh mesh;
        if (submission.Mesh != null)
        {
            string memoryKey = NormalizeKey(submission.MeshKey);
            if (memoryKey.Length == 0)
                memoryKey = "#" + System.Runtime.CompilerServices.RuntimeHelpers.GetHashCode(submission.Mesh)
                    .ToString(System.Globalization.CultureInfo.InvariantCulture);
            mesh = ResolveMemoryMesh(device, graph, memoryKey, submission.Mesh);
        }
        else
        {
            string diskKey = NormalizeKey(submission.MeshKey);
            if (diskKey.Length == 0) return null;
            mesh = ResolveMesh(device, graph, diskKey);
        }
        if (mesh == null) return null;
        if (!EnsureSkinBuffer(device, graph, mesh)) return null;
        return mesh;
    }

    private CachedMesh ResolveMemoryMesh(Gfx.CRenderBackend device, Gfx.GPUGraph graph, string key, Mesh mesh)
    {
        if (mesh == null || mesh.VertexCount <= 0 || mesh.IndexCount <= 0) return null;
        if (m_memoryMeshes.TryGetValue(key, out CachedMesh cached) && IsSameMemoryMesh(cached, mesh))
            return cached;

        int vertexCount = mesh.VertexCount;
        uint indexCount = (uint)mesh.IndexCount;
        byte[] positions = mesh.HasPositionStream ? mesh.PositionStream : ExtractPositionsFromV1(mesh);
        if (positions == null || positions.Length < vertexCount * (int)Mesh.PositionStreamStride) return null;
        byte[] attributes = mesh.HasAttributeStream && mesh.AttributeStream.Length >= vertexCount * (int)Mesh.AttributeStreamStride
            ? mesh.AttributeStream
            : BuildDefaultAttributes(vertexCount);
        if (mesh.IndexData == null || mesh.IndexData.Length < (int)indexCount * sizeof(uint)) return null;

        if (cached != null)
        {
            RetireMesh(cached);
            m_memoryMeshes.Remove(key);
        }

        var entry = new CachedMesh
        {
            PositionBuffer = device.CreateGPUBuffer(EBufferUsage.eVertexBuffer | EBufferUsage.eDataDst, (ulong)vertexCount, Mesh.PositionStreamStride),
            AttributeBuffer = device.CreateGPUBuffer(EBufferUsage.eVertexBuffer | EBufferUsage.eDataDst, (ulong)vertexCount, Mesh.AttributeStreamStride),
            IndexBuffer = device.CreateGPUBuffer(EBufferUsage.eIndexBuffer | EBufferUsage.eDataDst, indexCount, sizeof(uint)),
            VertexCount = vertexCount,
            IndexCount = indexCount,
            Stamp = 0,
            SourceMesh = mesh,
            UploadedPositionLength = positions.Length,
            UploadedAttributeLength = attributes.Length,
            UploadedIndexLength = mesh.IndexData.Length,
            UploadedSkinLength = mesh.HasSkinning ? mesh.SkinStream.Length : 0,
        };
        graph.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(entry.PositionBuffer), positions.AsSpan(0, vertexCount * (int)Mesh.PositionStreamStride), 0);
        graph.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(entry.AttributeBuffer), attributes.AsSpan(0, vertexCount * (int)Mesh.AttributeStreamStride), 0);
        graph.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(entry.IndexBuffer), mesh.IndexData.AsSpan(0, (int)indexCount * sizeof(uint)), 0);
        m_memoryMeshes[key] = entry;
        return entry;
    }

    private static bool IsSameMemoryMesh(CachedMesh cached, Mesh mesh)
    {
        if (cached == null || cached.SourceMesh == null || !ReferenceEquals(cached.SourceMesh, mesh)) return false;
        if (cached.VertexCount != mesh.VertexCount || cached.IndexCount != (uint)mesh.IndexCount) return false;
        if (cached.UploadedPositionLength != (mesh.HasPositionStream ? mesh.PositionStream.Length : 0)) return false;
        if (cached.UploadedAttributeLength != (mesh.HasAttributeStream ? mesh.AttributeStream.Length : 0)) return false;
        if (cached.UploadedIndexLength != (mesh.IndexData?.Length ?? 0)) return false;
        if (cached.UploadedSkinLength != (mesh.HasSkinning ? mesh.SkinStream.Length : 0)) return false;
        return true;
    }

    private bool EnsureSkinBuffer(Gfx.CRenderBackend device, Gfx.GPUGraph graph, CachedMesh mesh)
    {
        if (mesh == null || mesh.VertexCount <= 0) return false;
        if (mesh.SkinBuffer != null) return true;
        int requiredBytes = mesh.VertexCount * (int)Mesh.SkinStreamStride;
        Mesh source = mesh.SourceMesh;
        byte[] skin = source != null && source.HasSkinning && source.SkinStream != null && source.SkinStream.Length >= requiredBytes
            ? source.SkinStream
            : BuildIdentitySkinStream(mesh.VertexCount);
        mesh.SkinBuffer = device.CreateGPUBuffer(
            EBufferUsage.eVertexBuffer | EBufferUsage.eDataDst, (ulong)mesh.VertexCount, Mesh.SkinStreamStride);
        graph.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(mesh.SkinBuffer), skin.AsSpan(0, requiredBytes), 0);
        return true;
    }

    private static byte[] BuildIdentitySkinStream(int vertexCount)
    {
        // Zero weights (0,0,0,0) trigger PbrEvaluateSkinMatrix's wSum <= 1e-5 fallback to the identity matrix,
        // so unskinned meshes always stay in bind pose even when CpuSkinMatrices is non-empty.
        return new byte[vertexCount * (int)Mesh.SkinStreamStride];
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
        if (m_blackTexture == null)
            m_blackTexture = CreateUploadTexture(device, graph, 1, 1, new byte[] { 0, 0, 0, 255 });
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
            if (cached.Texture != null)
            {
                if (string.IsNullOrEmpty(cached.ResolvedFullPath))
                {
                    // Prepare<Texture2D> succeeded without a probe file path (e.g. legacy .png key without manifest):
                    // keep reusing the uploaded GPU texture instead of re-uploading every frame.
                    usedUserTexture = true;
                    return cached.Texture;
                }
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

    internal static uint NextBufferCapacity(uint currentCapacity, uint requiredCount, uint initialCapacity)
    {
        if (requiredCount <= currentCapacity) return currentCapacity;
        return currentCapacity == 0
            ? Math.Max(initialCapacity, requiredCount)
            : Math.Max(requiredCount, currentCapacity * 2u);
    }

    internal static uint PackSkinMatricesForUpload(ReadOnlySpan<Matrix4x4> cpuSkinMatrices, Span<Matrix4x4> destination)
    {
        if (cpuSkinMatrices.Length <= 0)
        {
            if (destination.Length < 1) throw new ArgumentException("Skin matrix staging slice too small", nameof(destination));
            destination[0] = Matrix4x4.Identity;
            return 1u;
        }
        if (destination.Length < cpuSkinMatrices.Length)
            throw new ArgumentException("Skin matrix staging slice too small", nameof(destination));
        for (int i = 0; i < cpuSkinMatrices.Length; ++i)
            destination[i] = Matrix4x4.Transpose(cpuSkinMatrices[i]);
        return (uint)cpuSkinMatrices.Length;
    }

    private void EnsureSkinnedBuffers(Gfx.CRenderBackend device, Gfx.GPUGraph graph, int skinnedCount,
        out bool skinRebuilt, out bool objectsRebuilt)
    {
        int totalSkinMatrices = 0;
        for (int i = 0; i < skinnedCount; ++i)
        {
            int length = m_skinnedEntries[i].CpuSkinMatrices.Length;
            totalSkinMatrices += length > 0 ? length : 1;
        }
        uint requiredMatrices = (uint)Math.Max(1, totalSkinMatrices);
        uint requiredObjects = (uint)Math.Max(1, skinnedCount);

        skinRebuilt = false;
        if (m_skinMatrixBuffer == null || m_skinMatrixCapacity < requiredMatrices)
        {
            uint nextCap = NextBufferCapacity(m_skinMatrixCapacity, requiredMatrices, InitialSkinMatrixCapacity);
            if (m_skinMatrixBuffer != null)
                m_retiredBuffers.Enqueue((m_frameCounter + DeferredRetireFrames, m_skinMatrixBuffer));
            m_skinMatrixBuffer = device.CreateGPUBuffer(
                EBufferUsage.eStructuredBuffer | EBufferUsage.eDataDst, nextCap, 64);
            m_skinMatrixCapacity = nextCap;
            m_stagingSkinMatrices = new Matrix4x4[nextCap];
            ++m_skinMatrixBufferGeneration;
            skinRebuilt = true;
        }

        objectsRebuilt = false;
        if (m_skinnedObjectBuffer == null || m_skinnedObjectCapacity < requiredObjects)
        {
            uint nextCap = NextBufferCapacity(m_skinnedObjectCapacity, requiredObjects, InitialSkinnedObjectCapacity);
            if (m_skinnedObjectBuffer != null)
                m_retiredBuffers.Enqueue((m_frameCounter + DeferredRetireFrames, m_skinnedObjectBuffer));
            if (m_skinnedDrawIndexBuffer != null)
                m_retiredBuffers.Enqueue((m_frameCounter + DeferredRetireFrames, m_skinnedDrawIndexBuffer));
            m_skinnedObjectBuffer = device.CreateGPUBuffer(
                EBufferUsage.eStructuredBuffer | EBufferUsage.eDataDst, nextCap, SkinnedObjectUniform.Stride);
            m_skinnedDrawIndexBuffer = device.CreateGPUBuffer(
                EBufferUsage.eVertexBuffer | EBufferUsage.eDataDst, nextCap, sizeof(uint));
            m_skinnedObjectCapacity = nextCap;
            m_stagingSkinnedObjects = new SkinnedObjectUniform[nextCap];
            m_skinnedDrawIndices = new uint[nextCap];
            for (uint i = 0; i < nextCap; ++i) m_skinnedDrawIndices[i] = i;
            ++m_skinnedObjectBufferGeneration;
            objectsRebuilt = true;
            graph.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(m_skinnedDrawIndexBuffer), MemoryMarshal.AsBytes(m_skinnedDrawIndices.AsSpan()), 0);
        }
    }

    private void RebindSkinnedMaterialBuffers(Gfx.BufferHandle skinnedObjectHandle, Gfx.BufferHandle skinMatrixHandle,
        bool objectsRebuilt, bool skinRebuilt)
    {
        foreach (CachedMaterial cached in m_materials.Values)
        {
            if (cached.SkinnedForwardParams != null)
            {
                if (objectsRebuilt)
                {
                    cached.SkinnedForwardParams.SetBuffer("objects", skinnedObjectHandle, 0u);
                    cached.SkinnedForwardObjectGeneration = m_skinnedObjectBufferGeneration;
                }
                if (skinRebuilt)
                {
                    cached.SkinnedForwardParams.SetBuffer("skinMatrices", skinMatrixHandle, 0u);
                    cached.SkinnedForwardSkinGeneration = m_skinMatrixBufferGeneration;
                }
            }
            if (cached.SkinnedShadowParams != null)
            {
                if (objectsRebuilt)
                {
                    cached.SkinnedShadowParams.SetBuffer("objects", skinnedObjectHandle, 0u);
                    cached.SkinnedShadowObjectGeneration = m_skinnedObjectBufferGeneration;
                }
                if (skinRebuilt)
                {
                    cached.SkinnedShadowParams.SetBuffer("skinMatrices", skinMatrixHandle, 0u);
                    cached.SkinnedShadowSkinGeneration = m_skinMatrixBufferGeneration;
                }
            }
        }
    }

    private void EnsureMaterialFrameResources(Gfx.CRenderBackend device, Gfx.GPUGraph graph, CachedMaterial material)
    {
        if (material.FramePrepared == m_frameCounter) return;
        Gfx.GPUTexture baseColor = ResolveMaterialTexture(m_assetDatabase, m_contentRoot, device, graph, material.BaseColorTexture, m_whiteTexture, out _);
        Gfx.GPUTexture normal = ResolveMaterialTexture(m_assetDatabase, m_contentRoot, device, graph, material.NormalTexture, m_flatNormalTexture, out bool hasNormal);
        Gfx.GPUTexture metallicRoughness = ResolveMaterialTexture(m_assetDatabase, m_contentRoot, device, graph, material.MetallicRoughnessTexture, m_whiteTexture, out _);
        material.FrameBaseColor = baseColor;
        material.FrameNormal = normal;
        material.FrameMetallicRoughness = metallicRoughness;
        material.FrameHasNormal = hasNormal;
        uint flags = 0u;
        if (hasNormal) flags |= 1u;
        if (material.ReceiveShadows) flags |= 2u;
        material.MaterialFlags = flags;
        material.FramePrepared = m_frameCounter;
    }

    private void EnsureStaticMaterialParams(
        Gfx.CRenderBackend device, CachedMaterial material,
        string forwardStructType, string shadowStructType,
        Gfx.BufferHandle sceneLightHandle, Gfx.BufferHandle objectHandle, Gfx.BufferHandle localLightHandle,
        bool shadowsActive, ref int structAllocs)
    {
        Gfx.GPUTexture baseColor = material.FrameBaseColor;
        Gfx.GPUTexture normal = material.FrameNormal;
        Gfx.GPUTexture metallicRoughness = material.FrameMetallicRoughness;

        if (material.ForwardParams == null)
        {
            Gfx.ShaderStruct param = device.CreateShaderStruct(forwardStructType);
            param.SetBuffer("sceneLight", sceneLightHandle, 0u);
            param.SetBuffer("objects", objectHandle, 0u);
            param.SetBuffer("localLights", localLightHandle, 0u);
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
    }

    private void EnsureSkinnedMaterialParams(
        Gfx.CRenderBackend device, CachedMaterial material,
        string skinnedForwardStructType, string skinnedShadowStructType,
        Gfx.BufferHandle sceneLightHandle, Gfx.BufferHandle skinnedObjectHandle, Gfx.BufferHandle skinMatrixHandle,
        Gfx.BufferHandle localLightHandle, bool shadowsActive, ref int structAllocs)
    {
        Gfx.GPUTexture baseColor = material.FrameBaseColor;
        Gfx.GPUTexture normal = material.FrameNormal;
        Gfx.GPUTexture metallicRoughness = material.FrameMetallicRoughness;

        if (material.SkinnedForwardParams == null)
        {
            Gfx.ShaderStruct param = device.CreateShaderStruct(skinnedForwardStructType);
            param.SetBuffer("sceneLight", sceneLightHandle, 0u);
            param.SetBuffer("objects", skinnedObjectHandle, 0u);
            param.SetBuffer("skinMatrices", skinMatrixHandle, 0u);
            param.SetBuffer("localLights", localLightHandle, 0u);
            param.SetSampler("texSampler", MaterialSampler, 0u);
            param.SetSampler("shadowSampler", ShadowSampler, 0u);
            param.SetImage("baseColorTex", baseColor, 0u);
            param.SetImage("normalTex", normal, 0u);
            param.SetImage("metallicRoughnessTex", metallicRoughness, 0u);
            param.SetImage("shadowTex", m_shadowFallbackTexture, 0u);
            material.SkinnedForwardParams = param;
            material.SkinnedBoundBaseColor = baseColor;
            material.SkinnedBoundNormal = normal;
            material.SkinnedBoundMetallicRoughness = metallicRoughness;
            material.SkinnedShadowBinding = 1;
            material.SkinnedForwardObjectGeneration = m_skinnedObjectBufferGeneration;
            material.SkinnedForwardSkinGeneration = m_skinMatrixBufferGeneration;
            ++structAllocs;
        }
        else
        {
            if (!ReferenceEquals(material.SkinnedBoundBaseColor, baseColor))
            {
                material.SkinnedForwardParams.SetImage("baseColorTex", baseColor, 0u);
                material.SkinnedBoundBaseColor = baseColor;
            }
            if (!ReferenceEquals(material.SkinnedBoundNormal, normal))
            {
                material.SkinnedForwardParams.SetImage("normalTex", normal, 0u);
                material.SkinnedBoundNormal = normal;
            }
            if (!ReferenceEquals(material.SkinnedBoundMetallicRoughness, metallicRoughness))
            {
                material.SkinnedForwardParams.SetImage("metallicRoughnessTex", metallicRoughness, 0u);
                material.SkinnedBoundMetallicRoughness = metallicRoughness;
            }
            if (material.SkinnedForwardObjectGeneration != m_skinnedObjectBufferGeneration)
            {
                material.SkinnedForwardParams.SetBuffer("objects", skinnedObjectHandle, 0u);
                material.SkinnedForwardObjectGeneration = m_skinnedObjectBufferGeneration;
            }
            if (material.SkinnedForwardSkinGeneration != m_skinMatrixBufferGeneration)
            {
                material.SkinnedForwardParams.SetBuffer("skinMatrices", skinMatrixHandle, 0u);
                material.SkinnedForwardSkinGeneration = m_skinMatrixBufferGeneration;
            }
        }

        byte desiredShadowBinding = shadowsActive ? (byte)2 : (byte)1;
        if (material.SkinnedShadowBinding != desiredShadowBinding)
        {
            if (shadowsActive)
                material.SkinnedForwardParams.SetImage("shadowTex", Gfx.ImageHandle.FromName(ShadowDepthImageName), ShadowDepthView, 0u);
            else
                material.SkinnedForwardParams.SetImage("shadowTex", m_shadowFallbackTexture, 0u);
            material.SkinnedShadowBinding = desiredShadowBinding;
        }

        if (shadowsActive && material.CastShadows)
        {
            if (material.SkinnedShadowParams == null)
            {
                Gfx.ShaderStruct shadowParam = device.CreateShaderStruct(skinnedShadowStructType);
                shadowParam.SetBuffer("sceneLight", sceneLightHandle, 0u);
                shadowParam.SetBuffer("objects", skinnedObjectHandle, 0u);
                shadowParam.SetBuffer("skinMatrices", skinMatrixHandle, 0u);
                shadowParam.SetSampler("texSampler", MaterialSampler, 0u);
                shadowParam.SetImage("baseColorTex", baseColor, 0u);
                material.SkinnedShadowParams = shadowParam;
                material.SkinnedShadowBoundBaseColor = baseColor;
                material.SkinnedShadowObjectGeneration = m_skinnedObjectBufferGeneration;
                material.SkinnedShadowSkinGeneration = m_skinMatrixBufferGeneration;
                ++structAllocs;
            }
            else
            {
                if (!ReferenceEquals(material.SkinnedShadowBoundBaseColor, baseColor))
                {
                    material.SkinnedShadowParams.SetImage("baseColorTex", baseColor, 0u);
                    material.SkinnedShadowBoundBaseColor = baseColor;
                }
                if (material.SkinnedShadowObjectGeneration != m_skinnedObjectBufferGeneration)
                {
                    material.SkinnedShadowParams.SetBuffer("objects", skinnedObjectHandle, 0u);
                    material.SkinnedShadowObjectGeneration = m_skinnedObjectBufferGeneration;
                }
                if (material.SkinnedShadowSkinGeneration != m_skinMatrixBufferGeneration)
                {
                    material.SkinnedShadowParams.SetBuffer("skinMatrices", skinMatrixHandle, 0u);
                    material.SkinnedShadowSkinGeneration = m_skinMatrixBufferGeneration;
                }
            }
        }
    }

    private void EnsurePostProcessParams(
        Gfx.CRenderBackend device, Gfx.BufferHandle sceneLightHandle,
        string skyStructType, string bloomStructType, string postStructType,
        bool bloomActive, ref int structAllocs)
    {
        if (!string.IsNullOrEmpty(skyStructType) && m_skyParams == null)
        {
            m_skyParams = device.CreateShaderStruct(skyStructType);
            m_skyParams.SetBuffer("sceneLight", sceneLightHandle, 0u);
            ++structAllocs;
        }

        if (bloomActive && !string.IsNullOrEmpty(bloomStructType))
        {
            if (m_bloomExtractConfigBuffer == null)
                m_bloomExtractConfigBuffer = device.CreateGPUBuffer(EBufferUsage.eStructuredBuffer | EBufferUsage.eDataDst, 1, BloomConfigUniform.Stride);
            if (m_bloomHorizConfigBuffer == null)
                m_bloomHorizConfigBuffer = device.CreateGPUBuffer(EBufferUsage.eStructuredBuffer | EBufferUsage.eDataDst, 1, BloomConfigUniform.Stride);
            if (m_bloomVertConfigBuffer == null)
                m_bloomVertConfigBuffer = device.CreateGPUBuffer(EBufferUsage.eStructuredBuffer | EBufferUsage.eDataDst, 1, BloomConfigUniform.Stride);

            if (m_bloomExtractParams == null)
            {
                m_bloomExtractParams = device.CreateShaderStruct(bloomStructType);
                m_bloomExtractParams.SetBuffer("config", Gfx.BufferHandle.FromGPUBuffer(m_bloomExtractConfigBuffer), 0u);
                m_bloomExtractParams.SetImage("srcTex", Gfx.ImageHandle.FromName(HdrColorImageName), ColorImageView, 0u);
                m_bloomExtractParams.SetSampler("linearSampler", PostProcessSampler, 0u);
                ++structAllocs;
            }
            if (m_bloomHorizParams == null)
            {
                m_bloomHorizParams = device.CreateShaderStruct(bloomStructType);
                m_bloomHorizParams.SetBuffer("config", Gfx.BufferHandle.FromGPUBuffer(m_bloomHorizConfigBuffer), 0u);
                m_bloomHorizParams.SetImage("srcTex", Gfx.ImageHandle.FromName(BloomAImageName), ColorImageView, 0u);
                m_bloomHorizParams.SetSampler("linearSampler", PostProcessSampler, 0u);
                ++structAllocs;
            }
            if (m_bloomVertParams == null)
            {
                m_bloomVertParams = device.CreateShaderStruct(bloomStructType);
                m_bloomVertParams.SetBuffer("config", Gfx.BufferHandle.FromGPUBuffer(m_bloomVertConfigBuffer), 0u);
                m_bloomVertParams.SetImage("srcTex", Gfx.ImageHandle.FromName(BloomBImageName), ColorImageView, 0u);
                m_bloomVertParams.SetSampler("linearSampler", PostProcessSampler, 0u);
                ++structAllocs;
            }
        }

        if (m_toneMapConfigBuffer == null)
            m_toneMapConfigBuffer = device.CreateGPUBuffer(EBufferUsage.eStructuredBuffer | EBufferUsage.eDataDst, 1, ToneMapConfigUniform.Stride);
        if (m_toneMapParams == null)
        {
            m_toneMapParams = device.CreateShaderStruct(postStructType);
            m_toneMapParams.SetBuffer("config", Gfx.BufferHandle.FromGPUBuffer(m_toneMapConfigBuffer), 0u);
            m_toneMapParams.SetImage("hdrTex", Gfx.ImageHandle.FromName(HdrColorImageName), ColorImageView, 0u);
            m_toneMapParams.SetImage("bloomTex", m_blackTexture, 0u);
            m_toneMapParams.SetSampler("linearSampler", PostProcessSampler, 0u);
            m_toneMapBloomBinding = 1;
            ++structAllocs;
        }
        byte desiredBloomBinding = bloomActive ? (byte)2 : (byte)1;
        if (m_toneMapBloomBinding != desiredBloomBinding)
        {
            if (bloomActive)
                m_toneMapParams.SetImage("bloomTex", Gfx.ImageHandle.FromName(BloomAImageName), ColorImageView, 0u);
            else
                m_toneMapParams.SetImage("bloomTex", m_blackTexture, 0u);
            m_toneMapBloomBinding = desiredBloomBinding;
        }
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
        if (mesh.SkinBuffer != null) m_retiredBuffers.Enqueue((retireAt, mesh.SkinBuffer));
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
        foreach (CachedMesh mesh in m_memoryMeshes.Values) RetireMeshDispose(mesh);
        m_memoryMeshes.Clear();
        foreach (CachedTexture texture in m_textures.Values) texture.Texture?.Dispose();
        m_textures.Clear();
        foreach (CachedMaterial material in m_materials.Values)
        {
            material.ForwardParams?.Dispose();
            material.ShadowParams?.Dispose();
            material.SkinnedForwardParams?.Dispose();
            material.SkinnedShadowParams?.Dispose();
        }
        m_materials.Clear();
        m_debugLineRenderer.Dispose();
        m_skyParams?.Dispose();
        m_skyParams = null;
        m_bloomExtractParams?.Dispose();
        m_bloomExtractParams = null;
        m_bloomHorizParams?.Dispose();
        m_bloomHorizParams = null;
        m_bloomVertParams?.Dispose();
        m_bloomVertParams = null;
        m_toneMapParams?.Dispose();
        m_toneMapParams = null;
        m_toneMapBloomBinding = 0;
        m_whiteTexture?.Dispose();
        m_whiteTexture = null;
        m_blackTexture?.Dispose();
        m_blackTexture = null;
        m_flatNormalTexture?.Dispose();
        m_flatNormalTexture = null;
        m_shadowFallbackTexture?.Dispose();
        m_shadowFallbackTexture = null;
        m_sceneLightBuffer?.Dispose();
        m_sceneLightBuffer = null;
        m_localLightBuffer?.Dispose();
        m_localLightBuffer = null;
        m_fullscreenTriangleBuffer?.Dispose();
        m_fullscreenTriangleBuffer = null;
        m_bloomExtractConfigBuffer?.Dispose();
        m_bloomExtractConfigBuffer = null;
        m_bloomHorizConfigBuffer?.Dispose();
        m_bloomHorizConfigBuffer = null;
        m_bloomVertConfigBuffer?.Dispose();
        m_bloomVertConfigBuffer = null;
        m_toneMapConfigBuffer?.Dispose();
        m_toneMapConfigBuffer = null;
        m_objectBuffer?.Dispose();
        m_objectBuffer = null;
        m_drawIndexBuffer?.Dispose();
        m_drawIndexBuffer = null;
        m_skinMatrixBuffer?.Dispose();
        m_skinMatrixBuffer = null;
        m_skinnedObjectBuffer?.Dispose();
        m_skinnedObjectBuffer = null;
        m_skinnedDrawIndexBuffer?.Dispose();
        m_skinnedDrawIndexBuffer = null;
        m_objectCapacity = 0;
        m_skinMatrixCapacity = 0;
        m_skinnedObjectCapacity = 0;
        m_skinMatrixBufferGeneration = 0;
        m_skinnedObjectBufferGeneration = 0;
        m_stagingObjects = Array.Empty<ObjectUniform>();
        m_drawIndices = Array.Empty<uint>();
        m_stagingSkinMatrices = Array.Empty<Matrix4x4>();
        m_stagingSkinnedObjects = Array.Empty<SkinnedObjectUniform>();
        m_skinnedDrawIndices = Array.Empty<uint>();
        m_skinnedDraws.Clear();
        m_skinnedEntries.Clear();
    }

    private static void RetireMeshDispose(CachedMesh mesh)
    {
        mesh?.PositionBuffer?.Dispose();
        mesh?.AttributeBuffer?.Dispose();
        mesh?.SkinBuffer?.Dispose();
        mesh?.IndexBuffer?.Dispose();
    }
}