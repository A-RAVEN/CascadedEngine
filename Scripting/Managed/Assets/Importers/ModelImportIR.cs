using System;
using System.Collections.Generic;
using System.Globalization;
using System.Numerics;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Threading;

namespace Scripting.Managed.Assets.Importers
{
    public enum SourceCoordinateHandedness
    {
        RightHandedYUp = 0,
        LeftHandedYUp = 1,
        RightHandedZUp = 2,
    }

    public sealed record SourceCoordinateSystem(
        SourceCoordinateHandedness Handedness = SourceCoordinateHandedness.RightHandedYUp,
        float UnitScale = 1.0f);

    public sealed class ImportedNode
    {
        public string Name { get; init; } = string.Empty;
        public int ParentIndex { get; set; } = -1;
        public Vector3 LocalTranslation { get; init; } = Vector3.Zero;
        public Quaternion LocalRotation { get; init; } = Quaternion.Identity;
        public Vector3 LocalScale { get; init; } = Vector3.One;
        public int MeshIndex { get; init; } = -1;
        public int SkinIndex { get; init; } = -1;
    }

    public sealed class ImportedSubmesh
    {
        public int FirstIndex { get; init; }
        public int IndexCount { get; init; }
        public int MaterialIndex { get; init; } = -1;
        public MeshSubmeshSurfaceFlags SurfaceFlags { get; init; } = MeshSubmeshSurfaceFlags.Opaque;
        public float AlphaCutoff { get; init; } = 0.5f;
    }

    public sealed class ImportedMesh
    {
        public string Name { get; init; } = string.Empty;
        public Vector3[] Positions { get; init; } = Array.Empty<Vector3>();
        public Vector3[] Normals { get; init; } = Array.Empty<Vector3>();
        public Vector2[] TexCoords0 { get; init; } = Array.Empty<Vector2>();
        public Vector4[] Tangents { get; init; } = Array.Empty<Vector4>();
        public Vector3[] Colors { get; init; } = Array.Empty<Vector3>();
        /// <summary>可选 4 骨骼索引（长度 = Positions.Length * 4，静态网格为空）。</summary>
        public ushort[] JointIndices { get; init; } = Array.Empty<ushort>();
        /// <summary>可选 4 骨骼权重（长度 = Positions.Length * 4，静态网格为空）。</summary>
        public float[] JointWeights { get; init; } = Array.Empty<float>();
        public uint[] Indices { get; init; } = Array.Empty<uint>();
        public IReadOnlyList<ImportedSubmesh> Submeshes { get; init; } = Array.Empty<ImportedSubmesh>();
        public bool HasSkinning => JointIndices.Length > 0 && JointWeights.Length > 0;
    }

    public sealed class ImportedSkin
    {
        public string Name { get; init; } = string.Empty;
        public int SkeletonRootNodeIndex { get; init; } = -1;
        public int[] JointNodeIndices { get; init; } = Array.Empty<int>();
        /// <summary>行向量约定的逆绑定矩阵（与 SceneTransformMath.cs Local * ParentWorld 一致）。</summary>
        public Matrix4x4[] InverseBindMatrices { get; init; } = Array.Empty<Matrix4x4>();
    }

    public sealed class ImportedAnimationChannel
    {
        public int TargetNodeIndex { get; init; } = -1;
        public string TargetJointName { get; init; } = string.Empty;
        /// <summary>"translation" | "rotation" | "scale"</summary>
        public string Path { get; init; } = string.Empty;
        public AnimationInterpolation Interpolation { get; init; } = AnimationInterpolation.Linear;
        public float[] Times { get; init; } = Array.Empty<float>();
        public Vector3[] Vec3Values { get; init; } = Array.Empty<Vector3>();
        public Quaternion[] QuatValues { get; init; } = Array.Empty<Quaternion>();
    }

    public sealed class ImportedAnimationClip
    {
        public string Name { get; init; } = string.Empty;
        public float Duration { get; init; }
        public IReadOnlyList<ImportedAnimationChannel> Channels { get; init; } = Array.Empty<ImportedAnimationChannel>();
    }

    public sealed class ImportedMaterial
    {
        public string Name { get; init; } = string.Empty;
        public Vector4 BaseColorFactor { get; init; } = Vector4.One;
        public float MetallicFactor { get; init; } = 0.0f;
        public float RoughnessFactor { get; init; } = 1.0f;
        public MeshSubmeshSurfaceFlags SurfaceFlags { get; init; } = MeshSubmeshSurfaceFlags.Opaque;
        public float AlphaCutoff { get; init; } = 0.5f;
        public int BaseColorTextureIndex { get; init; } = -1;
    }

    public sealed class ImportedTexture
    {
        public string Name { get; init; } = string.Empty;
        public string MimeType { get; init; } = string.Empty;
        public byte[] RawBytes { get; init; } = Array.Empty<byte>();
        public string ExternalRelativePath { get; init; } = string.Empty;
    }

    /// <summary>
    /// 格式无关的统一模型/骨骼/动画中间表示（ANIM-01 D1）：
    /// 由各格式前端（ObjFormatParser / GltfFormatParser / 未来 FbxFormatParser）产出，
    /// 交由唯一编译后端 ModelAssetCompiler 统一写出受管二进制子产物。
    /// </summary>
    public sealed class ImportedSceneIR
    {
        public string FormatId { get; init; } = string.Empty;
        public SourceCoordinateSystem CoordinateSystem { get; init; } = new();
        /// <summary>前端实际读取到的外部文件相对路径（相对于源模型文件所在目录，正斜杠），供增量失效与热重载路由。</summary>
        public IReadOnlyList<string> ExternalDependencies { get; init; } = Array.Empty<string>();
        public IReadOnlyList<ImportedNode> Nodes { get; init; } = Array.Empty<ImportedNode>();
        public IReadOnlyList<ImportedMesh> Meshes { get; init; } = Array.Empty<ImportedMesh>();
        public IReadOnlyList<ImportedSkin> Skins { get; init; } = Array.Empty<ImportedSkin>();
        public IReadOnlyList<ImportedAnimationClip> Animations { get; init; } = Array.Empty<ImportedAnimationClip>();
        public IReadOnlyList<ImportedMaterial> Materials { get; init; } = Array.Empty<ImportedMaterial>();
        public IReadOnlyList<ImportedTexture> Textures { get; init; } = Array.Empty<ImportedTexture>();
    }

    /// <summary>
    /// 模型格式前端契约（ANIM-01 D1 强红线）：
    /// 实现严禁访问 CAAssets/、严禁读写 .meta 或 AssetArtifacts.json、严禁序列化 CAMH/CASK/CAAN。
    /// </summary>
    public interface IModelFormatParser
    {
        string FormatId { get; }
        IReadOnlyList<string> Extensions { get; }
        ImportedSceneIR Parse(string sourceFullPath, CancellationToken ct);
    }

    /// <summary>通用模型导入设置（可从源 .meta 的 importSettings 段读取并纳入确定性 importHash）。</summary>
    public sealed record ModelImportSettings(
        bool ImportMeshes = true,
        bool ImportSkeleton = true,
        bool ImportAnimations = true,
        bool ImportTextures = true,
        bool ImportAsStatic = false,
        string TargetSkeletonGuid = "",
        float ScaleFactor = 1.0f)
    {
        public static readonly ModelImportSettings Default = new();

        public string ComputeCanonicalHash()
        {
            string normGuid = string.IsNullOrWhiteSpace(TargetSkeletonGuid)
                ? string.Empty
                : (AssetMeta.TryNormalizeGuid(TargetSkeletonGuid, out string g) ? g : TargetSkeletonGuid.Trim().ToLowerInvariant());
            string scaleStr = ScaleFactor.ToString("R", CultureInfo.InvariantCulture);
            string payload =
                $"m={(ImportMeshes ? 1 : 0)}|s={(ImportSkeleton ? 1 : 0)}|a={(ImportAnimations ? 1 : 0)}|" +
                $"t={(ImportTextures ? 1 : 0)}|st={(ImportAsStatic ? 1 : 0)}|ts={normGuid}|sc={scaleStr}";
            return Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(payload))).ToLowerInvariant();
        }

        public static ModelImportSettings ReadFromMeta(string metaFullPath)
        {
            if (string.IsNullOrWhiteSpace(metaFullPath) || !System.IO.File.Exists(metaFullPath))
                return Default;
            try
            {
                using var doc = JsonDocument.Parse(System.IO.File.ReadAllBytes(metaFullPath));
                if (doc.RootElement.ValueKind != JsonValueKind.Object ||
                    !doc.RootElement.TryGetProperty("importSettings", out var el) ||
                    el.ValueKind != JsonValueKind.Object)
                    return Default;
                return FromJsonElement(el);
            }
            catch (Exception)
            {
                return Default;
            }
        }

        public static ModelImportSettings FromJsonElement(JsonElement el)
        {
            bool importMeshes = ReadBool(el, "importMeshes", true);
            bool importSkeleton = ReadBool(el, "importSkeleton", true);
            bool importAnimations = ReadBool(el, "importAnimations", true);
            bool importTextures = ReadBool(el, "importTextures", true);
            bool importAsStatic = ReadBool(el, "importAsStatic", false);
            string targetSkeletonGuid = string.Empty;
            if (el.TryGetProperty("targetSkeletonGuid", out var tg) && tg.ValueKind == JsonValueKind.String)
                targetSkeletonGuid = tg.GetString()?.Trim() ?? string.Empty;
            float scaleFactor = 1.0f;
            if (el.TryGetProperty("scaleFactor", out var sc) && sc.ValueKind == JsonValueKind.Number &&
                sc.TryGetSingle(out float parsedScale) && float.IsFinite(parsedScale) && parsedScale > 0f)
                scaleFactor = parsedScale;
            return new ModelImportSettings(importMeshes, importSkeleton, importAnimations, importTextures,
                importAsStatic, targetSkeletonGuid, scaleFactor);
        }

        private static bool ReadBool(JsonElement obj, string prop, bool fallback) =>
            obj.TryGetProperty(prop, out var val) && (val.ValueKind == JsonValueKind.True || val.ValueKind == JsonValueKind.False)
                ? val.GetBoolean()
                : fallback;
    }
}
