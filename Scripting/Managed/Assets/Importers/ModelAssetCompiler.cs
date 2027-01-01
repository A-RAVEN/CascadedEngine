using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Numerics;
using System.Threading;
using Scripting.Generated.Bindings;

namespace Scripting.Managed.Assets.Importers
{
    /// <summary>
    /// 统一模型/骨骼/动画编译后端（ANIM-01 D1）：
    /// - 消费所有 IModelFormatParser 产出的格式无关 ImportedSceneIR + ModelImportSettings；
    /// - 统一执行：缩放与坐标规范化、权重归一化与 4 骨骼截断、拓扑排序骨骼（parent &lt; i）、
    ///   targetSkeletonGuid 跨文件关节名重映射（显式拒绝循环依赖）、确定性二进制写出
    ///   （CAMH v1/v2、CASK v1、CAAN v1、CATX）与往返自检；
    /// - 严守 ASSET-06 禁令：绝不将 .scene 或 .mat 写入 AssetArtifacts.json。
    /// </summary>
    public sealed class ModelAssetCompiler : IMultiProductSourceReimporter
    {
        public const string DefaultImporterId = "builtin.model-compiler";

        private static readonly object ParserGate = new();
        private static readonly List<IModelFormatParser> RegisteredParsers = new()
        {
            new ObjFormatParser(),
            new GltfFormatParser(),
        };

        public static void RegisterParser(IModelFormatParser parser)
        {
            ArgumentNullException.ThrowIfNull(parser);
            if (string.IsNullOrWhiteSpace(parser.FormatId) || parser.Extensions == null || parser.Extensions.Count == 0)
                throw new ArgumentException("IModelFormatParser 必须声明 FormatId 与 Extensions", nameof(parser));
            lock (ParserGate)
            {
                RegisteredParsers.RemoveAll(p => string.Equals(p.FormatId, parser.FormatId, StringComparison.OrdinalIgnoreCase));
                RegisteredParsers.Add(parser);
            }
        }

        public static IModelFormatParser FindParserForExtension(string extension)
        {
            if (string.IsNullOrWhiteSpace(extension)) return null;
            string ext = extension.Trim();
            if (!ext.StartsWith('.')) ext = "." + ext;
            lock (ParserGate)
            {
                foreach (var p in RegisteredParsers)
                    foreach (string e in p.Extensions)
                        if (string.Equals(e, ext, StringComparison.OrdinalIgnoreCase))
                            return p;
            }
            return null;
        }

        public string ImporterId => DefaultImporterId;
        public IReadOnlyList<string> SourceExtensions { get; } = new[] { ".gltf", ".glb" };
        public string ProductExtension => ".mesh";
        public IReadOnlyList<string> AdditionalProductExtensions { get; } = new[] { ".skel", ".anim", ".tex" };
        public int ImporterVersion => 1;

        public static string ManagedSubDirectoryFor(string relativeSourcePath)
        {
            string norm = (relativeSourcePath ?? string.Empty).Replace('\\', '/').Trim('/');
            int slash = norm.LastIndexOf('/');
            string dir = slash >= 0 ? norm[..slash] : string.Empty;
            string stem = Path.GetFileNameWithoutExtension(norm);
            if (string.IsNullOrWhiteSpace(stem)) stem = "Model";
            string safeStem = SanitizeFileStem(stem);
            return string.IsNullOrEmpty(dir) ? $".imported/{safeStem}" : $"{dir}/.imported/{safeStem}";
        }

        public string GetProductRelativePath(string relativeSourcePath)
        {
            string stem = SanitizeFileStem(Path.GetFileNameWithoutExtension(relativeSourcePath ?? "Model"));
            return $"{ManagedSubDirectoryFor(relativeSourcePath)}/{stem}.mesh";
        }

        public void Import(AssetReimportContext context, CancellationToken ct)
        {
            var multi = new MultiProductReimportContext(
                ProjectRoot: Path.GetDirectoryName(Path.TrimEndingDirectorySeparator(context.AssetRoot)) ?? string.Empty,
                SourceRoot: context.SourceRoot,
                AssetRoot: context.AssetRoot,
                RelativeSourcePath: context.RelativeSourcePath,
                SourceFullPath: context.SourceFullPath,
                MetaFullPath: context.MetaFullPath,
                CurrentManifest: AssetArtifactManifest.Empty,
                ExistingSubAssetGuids: new Dictionary<string, string>());
            ImportMulti(multi, ct);
        }

        /// <summary>供 ObjAutoReimporter 复用的薄后端入口：从 ImportedSceneIR 编译 100% 兼容的 CAMH v1 静态网格。</summary>
        internal static Mesh CompileSingleStaticCamhV1(ImportedSceneIR ir, string sourceLabel)
        {
            if (ir == null || ir.Meshes == null || ir.Meshes.Count == 0)
                throw new AssetFormatException(sourceLabel, "模型中间表示不含任何网格");
            var srcMesh = ir.Meshes[0];
            int vCount = srcMesh.Positions.Length;
            int iCount = srcMesh.Indices.Length;
            byte[] vBytes = new byte[vCount * (int)Mesh.VertexStride];
            for (int i = 0; i < vCount; ++i)
            {
                int off = i * (int)Mesh.VertexStride;
                Vector3 p = srcMesh.Positions[i];
                Vector3 c = i < srcMesh.Colors.Length ? srcMesh.Colors[i] : Vector3.One;
                BinaryPrimitives.WriteSingleLittleEndian(vBytes.AsSpan(off + (int)Mesh.PositionOffset), p.X);
                BinaryPrimitives.WriteSingleLittleEndian(vBytes.AsSpan(off + (int)Mesh.PositionOffset + 4), p.Y);
                BinaryPrimitives.WriteSingleLittleEndian(vBytes.AsSpan(off + (int)Mesh.PositionOffset + 8), p.Z);
                BinaryPrimitives.WriteSingleLittleEndian(vBytes.AsSpan(off + (int)Mesh.ColorOffset), c.X);
                BinaryPrimitives.WriteSingleLittleEndian(vBytes.AsSpan(off + (int)Mesh.ColorOffset + 4), c.Y);
                BinaryPrimitives.WriteSingleLittleEndian(vBytes.AsSpan(off + (int)Mesh.ColorOffset + 8), c.Z);
            }
            byte[] iBytes = new byte[iCount * 4];
            for (int i = 0; i < iCount; ++i)
                BinaryPrimitives.WriteUInt32LittleEndian(iBytes.AsSpan(i * 4), srcMesh.Indices[i]);
            return new Mesh
            {
                VertexCount = vCount,
                IndexCount = iCount,
                VertexData = vBytes,
                IndexData = iBytes,
            };
        }

        public MultiProductImportResult ImportMulti(MultiProductReimportContext context, CancellationToken ct)
        {
            ct.ThrowIfCancellationRequested();
            string ext = Path.GetExtension(context.RelativeSourcePath);
            var parser = FindParserForExtension(ext)
                ?? throw new AssetFormatException(context.RelativeSourcePath, $"没有已注册的模型格式前端处理后缀 {ext}");

            ImportedSceneIR ir = parser.Parse(context.SourceFullPath, ct);
            ct.ThrowIfCancellationRequested();

            ModelImportSettings settings = ModelImportSettings.ReadFromMeta(context.MetaFullPath);
            string settingsHash = settings.ComputeCanonicalHash();
            float scale = settings.ScaleFactor * (ir.CoordinateSystem?.UnitScale ?? 1.0f);
            if (!float.IsFinite(scale) || scale <= 0f) scale = 1.0f;

            // Compute external dependency hashes (relative to CAResources/ root).
            var extHashes = new Dictionary<string, string>(StringComparer.Ordinal);
            string srcDirRel = Path.GetDirectoryName(context.RelativeSourcePath)?.Replace('\\', '/') ?? string.Empty;
            string srcDirFull = Path.GetDirectoryName(Path.GetFullPath(context.SourceFullPath)) ?? string.Empty;
            if (ir.ExternalDependencies != null)
            {
                foreach (string relFromDir in ir.ExternalDependencies)
                {
                    string depRelFromSourceRoot = string.IsNullOrEmpty(srcDirRel)
                        ? relFromDir
                        : $"{srcDirRel}/{relFromDir}";
                    string depFull = Path.Combine(srcDirFull, relFromDir.Replace('/', Path.DirectorySeparatorChar));
                    if (File.Exists(depFull))
                    {
                        extHashes[depRelFromSourceRoot] = AssetArtifactManifest.ComputeFileSha256(depFull);
                    }
                }
            }

            string outDirRel = ManagedSubDirectoryFor(context.RelativeSourcePath);
            string sourceStem = SanitizeFileStem(Path.GetFileNameWithoutExtension(context.RelativeSourcePath));
            var products = new List<ImportedSubProduct>();
            var diagnostics = new List<string>();
            var usedRelPaths = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

            string MakeUniqueRel(string fileNameWithoutExt, string extension)
            {
                string safe = SanitizeFileStem(fileNameWithoutExt);
                string candidate = $"{outDirRel}/{safe}{extension}";
                int suffix = 1;
                while (!usedRelPaths.Add(candidate))
                {
                    candidate = $"{outDirRel}/{safe}_{suffix}{extension}";
                    suffix++;
                }
                return candidate;
            }

            // 1. Textures (embedded or external PNGs -> CATX .tex)
            var texSubKeyByIndex = new Dictionary<int, string>();
            var usedTexKeys = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            if (settings.ImportTextures && ir.Textures != null && ir.Textures.Count > 0)
            {
                for (int ti = 0; ti < ir.Textures.Count; ++ti)
                {
                    ct.ThrowIfCancellationRequested();
                    var tex = ir.Textures[ti];
                    if (tex.RawBytes == null || tex.RawBytes.Length < 8) continue;
                    // Only decode PNG images deterministically via built-in PngDecoder.
                    bool isPng = tex.RawBytes[0] == 0x89 && tex.RawBytes[1] == 0x50 &&
                                 tex.RawBytes[2] == 0x4E && tex.RawBytes[3] == 0x47;
                    if (!isPng)
                    {
                        diagnostics.Add($"跳过非 PNG 内嵌贴图 '{tex.Name}'（mime={tex.MimeType}）");
                        continue;
                    }
                    DecodedPng decoded = PngDecoder.Decode(tex.RawBytes, $"{context.RelativeSourcePath}#{tex.Name}");
                    var texAsset = new Texture2D
                    {
                        Width = decoded.Width,
                        Height = decoded.Height,
                        Format = ETextureFormat.E_R8G8B8A8_UNORM,
                        Pixels = decoded.Pixels,
                    };
                    byte[] texBytes = texAsset.Serialize();
                    _ = Texture2D.Parse(texBytes, tex.Name);

                    string safeName = SanitizeFileStem(string.IsNullOrWhiteSpace(tex.Name) ? $"Tex_{ti}" : tex.Name);
                    string baseKey = $"tex:{safeName}";
                    string subKey = baseKey;
                    int dup = 1;
                    while (!usedTexKeys.Add(subKey)) subKey = $"{baseKey}_{dup++}";
                    string relPath = MakeUniqueRel(safeName, ".tex");
                    WriteProductAtomic(context.AssetRoot, relPath, texBytes, out string sha, out long size);
                    texSubKeyByIndex[ti] = relPath;
                    products.Add(new ImportedSubProduct(
                        subKey, relPath, "texture", "sub", Array.Empty<string>(), sha, size));
                }
            }

            // 2. Skeleton (CASK v1, topological sort parent[i] < i)
            Skeleton compiledSkeleton = null;
            int[] oldToNewJointOrder = null;
            Dictionary<int, int> nodeIndexToSortedJoint = null;
            string ownSkeletonGuid = string.Empty;
            bool hasSkins = !settings.ImportAsStatic && ir.Skins != null && ir.Skins.Count > 0;
            if (settings.ImportSkeleton && hasSkins)
            {
                var skin = ir.Skins[0];
                compiledSkeleton = BuildTopologicalSkeleton(ir, skin, scale, context.RelativeSourcePath,
                    out oldToNewJointOrder, out nodeIndexToSortedJoint);
                byte[] skelBytes = compiledSkeleton.Serialize();
                _ = Skeleton.Parse(skelBytes, $"{context.RelativeSourcePath}#skeleton");

                string skelRel = MakeUniqueRel("Skeleton", ".skel");
                WriteProductAtomic(context.AssetRoot, skelRel, skelBytes, out string sha, out long size);
                string skelSubKey = "skeleton";
                if (context.ExistingSubAssetGuids != null && context.ExistingSubAssetGuids.TryGetValue(skelSubKey, out string existingSkelGuid))
                    ownSkeletonGuid = existingSkelGuid;
                products.Add(new ImportedSubProduct(
                    skelSubKey, skelRel, "skeleton", "sub", Array.Empty<string>(), sha, size));
            }

            // 3. Meshes (CAMH v2: PositionStream + AttributeStream + Submeshes + MaterialSlots + optional 24B SkinStream)
            bool primaryAssigned = false;
            var usedMeshKeys = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            if (settings.ImportMeshes && ir.Meshes != null && ir.Meshes.Count > 0)
            {
                var materialSlots = BuildMaterialSlots(ir.Materials, texSubKeyByIndex);
                for (int mi = 0; mi < ir.Meshes.Count; ++mi)
                {
                    ct.ThrowIfCancellationRequested();
                    var srcMesh = ir.Meshes[mi];
                    if (srcMesh.Positions == null || srcMesh.Positions.Length == 0 || srcMesh.Indices == null || srcMesh.Indices.Length == 0)
                        continue;

                    bool includeSkin = !settings.ImportAsStatic && srcMesh.HasSkinning && compiledSkeleton != null;
                    Mesh compiledMesh = CompileMeshV2(srcMesh, materialSlots, scale, includeSkin, oldToNewJointOrder,
                        compiledSkeleton?.JointCount ?? 0, context.RelativeSourcePath);
                    byte[] meshBytes = compiledMesh.Serialize();
                    _ = Mesh.Parse(meshBytes, $"{context.RelativeSourcePath}#{srcMesh.Name}");

                    string baseSubKey = ir.Meshes.Count == 1
                        ? "mesh"
                        : $"mesh:{SanitizeFileStem(string.IsNullOrWhiteSpace(srcMesh.Name) ? $"Mesh_{mi}" : srcMesh.Name)}";
                    string subKey = baseSubKey;
                    int meshDup = 1;
                    while (!usedMeshKeys.Add(subKey)) subKey = $"{baseSubKey}_{meshDup++}";
                    string fileStem = ir.Meshes.Count == 1
                        ? sourceStem
                        : (string.IsNullOrWhiteSpace(srcMesh.Name) ? $"{sourceStem}_{mi}" : srcMesh.Name);
                    string relPath = MakeUniqueRel(fileStem, ".mesh");
                    WriteProductAtomic(context.AssetRoot, relPath, meshBytes, out string sha, out long size);

                    string role = !primaryAssigned ? "primary" : "sub";
                    primaryAssigned = true;
                    products.Add(new ImportedSubProduct(
                        subKey, relPath, "mesh", role, Array.Empty<string>(), sha, size));
                }
            }

            // 4. Animations (CAAN v1: SoA tracks, CubicSpline triplets, optional targetSkeletonGuid retargeting)
            if (settings.ImportAnimations && ir.Animations != null && ir.Animations.Count > 0)
            {
                Skeleton targetSkeleton = compiledSkeleton;
                string targetSkeletonGuid = ownSkeletonGuid;
                var animDeps = new List<string>();

                if (!string.IsNullOrWhiteSpace(settings.TargetSkeletonGuid))
                {
                    if (!AssetMeta.TryNormalizeGuid(settings.TargetSkeletonGuid, out string normTargetGuid))
                        throw new AssetFormatException(context.RelativeSourcePath, $"targetSkeletonGuid 非法：{settings.TargetSkeletonGuid}");
                    var targetEntry = context.CurrentManifest?.FindByGuid(normTargetGuid);
                    if (targetEntry == null)
                        throw new AssetFormatException(context.RelativeSourcePath,
                            $"找不到 targetSkeletonGuid={normTargetGuid} 对应的目标骨架（请先导入目标骨架资源）");
                    if (string.Equals(targetEntry.SourcePath, context.RelativeSourcePath, StringComparison.OrdinalIgnoreCase))
                        throw new AssetFormatException(context.RelativeSourcePath,
                            $"检测到循环依赖：targetSkeletonGuid={normTargetGuid} 指向当前源文件自身");
                    if (!targetEntry.ProductPath.EndsWith(".skel", StringComparison.OrdinalIgnoreCase))
                        throw new AssetFormatException(context.RelativeSourcePath,
                            $"targetSkeletonGuid={normTargetGuid} 指向的产物不是 .skel：{targetEntry.ProductPath}");
                    string skelFull = AssetDatabase.AuthoringPath(context.AssetRoot, targetEntry.ProductPath);
                    if (!File.Exists(skelFull))
                        throw new AssetFormatException(context.RelativeSourcePath,
                            $"目标骨架磁盘文件缺失：CAAssets/{targetEntry.ProductPath}");

                    targetSkeleton = Skeleton.Parse(File.ReadAllBytes(skelFull), targetEntry.ProductPath);
                    targetSkeletonGuid = normTargetGuid;
                    animDeps.Add(normTargetGuid);
                }

                var usedAnimKeys = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
                for (int ai = 0; ai < ir.Animations.Count; ++ai)
                {
                    ct.ThrowIfCancellationRequested();
                    var srcClip = ir.Animations[ai];
                    AnimationClip clip = CompileAnimationClip(
                        srcClip, ir, targetSkeleton, nodeIndexToSortedJoint,
                        string.IsNullOrWhiteSpace(settings.TargetSkeletonGuid) ? string.Empty : targetSkeletonGuid,
                        scale, out int matchedJoints, out int totalJoints);
                    if (totalJoints > 0 && matchedJoints < totalJoints)
                    {
                        diagnostics.Add($"剪辑 '{srcClip.Name}' 骨架关节匹配率：{matchedJoints}/{totalJoints}");
                    }
                    byte[] animBytes = clip.Serialize();
                    _ = AnimationClip.Parse(animBytes, $"{context.RelativeSourcePath}#{srcClip.Name}");

                    string safeClip = SanitizeFileStem(string.IsNullOrWhiteSpace(srcClip.Name) ? $"Clip_{ai}" : srcClip.Name);
                    string subKey = $"anim:{safeClip}";
                    int kSuffix = 1;
                    while (!usedAnimKeys.Add(subKey))
                    {
                        subKey = $"anim:{safeClip}_{kSuffix++}";
                    }
                    string relPath = MakeUniqueRel(safeClip, ".anim");
                    WriteProductAtomic(context.AssetRoot, relPath, animBytes, out string sha, out long size);

                    string role = !primaryAssigned ? "primary" : "sub";
                    primaryAssigned = true;
                    products.Add(new ImportedSubProduct(
                        subKey, relPath, "animation", role, animDeps.ToArray(), sha, size));
                }
            }

            if (products.Count == 0)
                throw new AssetFormatException(context.RelativeSourcePath, "模型导入后未生成任何有效运行时产物（请检查源内容或 ImportSettings）");

            return new MultiProductImportResult(products, extHashes, settingsHash, diagnostics);
        }

        private static Skeleton BuildTopologicalSkeleton(
            ImportedSceneIR ir,
            ImportedSkin skin,
            float scale,
            string sourcePath,
            out int[] oldToNewJointOrder,
            out Dictionary<int, int> nodeIndexToSortedJoint)
        {
            int count = skin.JointNodeIndices.Length;
            if (count == 0)
                throw new AssetFormatException(sourcePath, "骨骼不包含任何关节");

            var nodeToOldJoint = new Dictionary<int, int>(count);
            for (int i = 0; i < count; ++i)
            {
                int nodeIdx = skin.JointNodeIndices[i];
                if (!nodeToOldJoint.TryAdd(nodeIdx, i))
                    throw new AssetFormatException(sourcePath, $"骨骼包含重复关节节点 {nodeIdx}");
            }

            // Compute raw parent in old joint index space by climbing node ancestors until hitting another joint.
            var oldParents = new int[count];
            for (int i = 0; i < count; ++i)
            {
                int cur = ir.Nodes[skin.JointNodeIndices[i]].ParentIndex;
                int parentJoint = -1;
                while (cur >= 0)
                {
                    if (nodeToOldJoint.TryGetValue(cur, out int pj))
                    {
                        parentJoint = pj;
                        break;
                    }
                    cur = ir.Nodes[cur].ParentIndex;
                }
                oldParents[i] = parentJoint;
            }

            // Topological sort (Kahn / deterministic DFS preserving original order among siblings).
            var sortedOldIndices = new List<int>(count);
            var visited = new byte[count]; // 0=unvisited, 1=visiting, 2=done
            void Visit(int oldIdx)
            {
                if (visited[oldIdx] == 2) return;
                if (visited[oldIdx] == 1)
                    throw new AssetFormatException(sourcePath, $"骨骼父子关系存在环（关节索引 {oldIdx}）");
                visited[oldIdx] = 1;
                int p = oldParents[oldIdx];
                if (p >= 0) Visit(p);
                visited[oldIdx] = 2;
                sortedOldIndices.Add(oldIdx);
            }
            for (int i = 0; i < count; ++i) Visit(i);

            oldToNewJointOrder = new int[count];
            for (int newIdx = 0; newIdx < count; ++newIdx)
                oldToNewJointOrder[sortedOldIndices[newIdx]] = newIdx;

            nodeIndexToSortedJoint = new Dictionary<int, int>(count);
            var parents = new int[count];
            var names = new string[count];
            var translations = new Vector3[count];
            var rotations = new Quaternion[count];
            var scales = new Vector3[count];
            var ibms = new Matrix4x4[count];

            Matrix4x4 scaleM = Matrix4x4.CreateScale(scale);
            Matrix4x4 invScaleM = Matrix4x4.CreateScale(1.0f / scale);

            for (int newIdx = 0; newIdx < count; ++newIdx)
            {
                int oldIdx = sortedOldIndices[newIdx];
                int nodeIdx = skin.JointNodeIndices[oldIdx];
                var node = ir.Nodes[nodeIdx];
                nodeIndexToSortedJoint[nodeIdx] = newIdx;
                parents[newIdx] = oldParents[oldIdx] >= 0 ? oldToNewJointOrder[oldParents[oldIdx]] : -1;
                names[newIdx] = string.IsNullOrWhiteSpace(node.Name) ? $"Joint_{newIdx}" : node.Name;
                translations[newIdx] = node.LocalTranslation * scale;
                rotations[newIdx] = node.LocalRotation;
                scales[newIdx] = node.LocalScale;
                Matrix4x4 rawIbm = oldIdx < skin.InverseBindMatrices.Length ? skin.InverseBindMatrices[oldIdx] : Matrix4x4.Identity;
                // Under uniform scale S: worldM' = invS * worldM * S => invBind' = invS * rawIbm * S.
                ibms[newIdx] = MathF.Abs(scale - 1.0f) < 1e-6f ? rawIbm : (invScaleM * rawIbm * scaleM);
            }

            var skeleton = new Skeleton
            {
                ParentIndices = parents,
                JointNames = names,
                BindLocalTranslations = translations,
                BindLocalRotations = rotations,
                BindLocalScales = scales,
                InverseBindMatrices = ibms,
            };
            skeleton.Validate(sourcePath);
            return skeleton;
        }

        private static MeshMaterialSlot[] BuildMaterialSlots(
            IReadOnlyList<ImportedMaterial> materials,
            Dictionary<int, string> texRelByIndex)
        {
            if (materials == null || materials.Count == 0) return Array.Empty<MeshMaterialSlot>();
            var slots = new MeshMaterialSlot[materials.Count];
            for (int i = 0; i < materials.Count; ++i)
            {
                var m = materials[i];
                string texKey = m.BaseColorTextureIndex >= 0 && texRelByIndex.TryGetValue(m.BaseColorTextureIndex, out string rel)
                    ? rel : string.Empty;
                slots[i] = new MeshMaterialSlot(
                    m.Name, m.BaseColorFactor, m.MetallicFactor, m.RoughnessFactor, m.SurfaceFlags, m.AlphaCutoff, texKey);
            }
            return slots;
        }

        private static Mesh CompileMeshV2(
            ImportedMesh src,
            MeshMaterialSlot[] materialSlots,
            float scale,
            bool includeSkin,
            int[] oldToNewJointOrder,
            int jointCount,
            string sourcePath)
        {
            int vCount = src.Positions.Length;
            int iCount = src.Indices.Length;

            byte[] v1Data = new byte[vCount * (int)Mesh.VertexStride];
            byte[] posStream = new byte[vCount * (int)Mesh.PositionStreamStride];
            byte[] attrStream = new byte[vCount * (int)Mesh.AttributeStreamStride];
            byte[] skinStream = includeSkin ? new byte[vCount * (int)Mesh.SkinStreamStride] : Array.Empty<byte>();

            for (int i = 0; i < vCount; ++i)
            {
                Vector3 p = src.Positions[i] * scale;
                Vector3 c = i < src.Colors.Length ? src.Colors[i] : Vector3.One;
                Vector3 n = i < src.Normals.Length ? src.Normals[i] : Vector3.UnitY;
                float nLen = n.Length();
                n = nLen > 1e-6f ? n / nLen : Vector3.UnitY;
                Vector2 uv = i < src.TexCoords0.Length ? src.TexCoords0[i] : Vector2.Zero;
                Vector4 tan = i < src.Tangents.Length ? src.Tangents[i] : new Vector4(1, 0, 0, 1);

                // v1 compatible stream (24B: pos + color)
                int v1Off = i * (int)Mesh.VertexStride;
                BinaryPrimitives.WriteSingleLittleEndian(v1Data.AsSpan(v1Off + 0), p.X);
                BinaryPrimitives.WriteSingleLittleEndian(v1Data.AsSpan(v1Off + 4), p.Y);
                BinaryPrimitives.WriteSingleLittleEndian(v1Data.AsSpan(v1Off + 8), p.Z);
                BinaryPrimitives.WriteSingleLittleEndian(v1Data.AsSpan(v1Off + 12), c.X);
                BinaryPrimitives.WriteSingleLittleEndian(v1Data.AsSpan(v1Off + 16), c.Y);
                BinaryPrimitives.WriteSingleLittleEndian(v1Data.AsSpan(v1Off + 20), c.Z);

                // v2 Position-Only stream (12B: float3)
                int pOff = i * (int)Mesh.PositionStreamStride;
                BinaryPrimitives.WriteSingleLittleEndian(posStream.AsSpan(pOff + 0), p.X);
                BinaryPrimitives.WriteSingleLittleEndian(posStream.AsSpan(pOff + 4), p.Y);
                BinaryPrimitives.WriteSingleLittleEndian(posStream.AsSpan(pOff + 8), p.Z);

                // v2 Attribute stream (36B: Normal float3 + UV0 float2 + Tangent float4)
                int aOff = i * (int)Mesh.AttributeStreamStride;
                BinaryPrimitives.WriteSingleLittleEndian(attrStream.AsSpan(aOff + 0), n.X);
                BinaryPrimitives.WriteSingleLittleEndian(attrStream.AsSpan(aOff + 4), n.Y);
                BinaryPrimitives.WriteSingleLittleEndian(attrStream.AsSpan(aOff + 8), n.Z);
                BinaryPrimitives.WriteSingleLittleEndian(attrStream.AsSpan(aOff + 12), uv.X);
                BinaryPrimitives.WriteSingleLittleEndian(attrStream.AsSpan(aOff + 16), uv.Y);
                BinaryPrimitives.WriteSingleLittleEndian(attrStream.AsSpan(aOff + 20), tan.X);
                BinaryPrimitives.WriteSingleLittleEndian(attrStream.AsSpan(aOff + 24), tan.Y);
                BinaryPrimitives.WriteSingleLittleEndian(attrStream.AsSpan(aOff + 28), tan.Z);
                BinaryPrimitives.WriteSingleLittleEndian(attrStream.AsSpan(aOff + 32), tan.W);

                if (includeSkin)
                {
                    int jb = i * 4;
                    ushort j0 = RemapJoint(src.JointIndices[jb + 0], oldToNewJointOrder, jointCount, sourcePath);
                    ushort j1 = RemapJoint(src.JointIndices[jb + 1], oldToNewJointOrder, jointCount, sourcePath);
                    ushort j2 = RemapJoint(src.JointIndices[jb + 2], oldToNewJointOrder, jointCount, sourcePath);
                    ushort j3 = RemapJoint(src.JointIndices[jb + 3], oldToNewJointOrder, jointCount, sourcePath);

                    float w0 = MathF.Max(0f, src.JointWeights[jb + 0]);
                    float w1 = MathF.Max(0f, src.JointWeights[jb + 1]);
                    float w2 = MathF.Max(0f, src.JointWeights[jb + 2]);
                    float w3 = MathF.Max(0f, src.JointWeights[jb + 3]);
                    float wSum = w0 + w1 + w2 + w3;
                    if (wSum > 1e-6f)
                    {
                        float inv = 1.0f / wSum;
                        w0 *= inv; w1 *= inv; w2 *= inv; w3 *= inv;
                    }
                    else
                    {
                        j0 = 0; j1 = 0; j2 = 0; j3 = 0;
                        w0 = 1f; w1 = 0f; w2 = 0f; w3 = 0f;
                    }

                    int sOff = i * (int)Mesh.SkinStreamStride;
                    BinaryPrimitives.WriteUInt16LittleEndian(skinStream.AsSpan(sOff + 0), j0);
                    BinaryPrimitives.WriteUInt16LittleEndian(skinStream.AsSpan(sOff + 2), j1);
                    BinaryPrimitives.WriteUInt16LittleEndian(skinStream.AsSpan(sOff + 4), j2);
                    BinaryPrimitives.WriteUInt16LittleEndian(skinStream.AsSpan(sOff + 6), j3);
                    BinaryPrimitives.WriteSingleLittleEndian(skinStream.AsSpan(sOff + 8), w0);
                    BinaryPrimitives.WriteSingleLittleEndian(skinStream.AsSpan(sOff + 12), w1);
                    BinaryPrimitives.WriteSingleLittleEndian(skinStream.AsSpan(sOff + 16), w2);
                    BinaryPrimitives.WriteSingleLittleEndian(skinStream.AsSpan(sOff + 20), w3);
                }
            }

            byte[] iData = new byte[iCount * 4];
            for (int i = 0; i < iCount; ++i)
                BinaryPrimitives.WriteUInt32LittleEndian(iData.AsSpan(i * 4), src.Indices[i]);

            MeshSubmesh[] submeshes = src.Submeshes != null && src.Submeshes.Count > 0
                ? src.Submeshes.Select(sm => new MeshSubmesh(sm.FirstIndex, sm.IndexCount, sm.MaterialIndex, sm.SurfaceFlags, sm.AlphaCutoff)).ToArray()
                : new[] { new MeshSubmesh(0, iCount, -1, MeshSubmeshSurfaceFlags.Opaque, 0.5f) };

            return new Mesh
            {
                VertexCount = vCount,
                IndexCount = iCount,
                VertexData = v1Data,
                IndexData = iData,
                PositionStream = posStream,
                AttributeStream = attrStream,
                SkinStream = skinStream,
                Submeshes = submeshes,
                MaterialSlots = materialSlots,
            };
        }

        private static ushort RemapJoint(ushort oldJoint, int[] oldToNew, int jointCount, string sourcePath)
        {
            if (oldToNew == null || oldToNew.Length == 0) return oldJoint;
            if (oldJoint >= oldToNew.Length)
                throw new AssetFormatException(sourcePath, $"顶点蒙皮关节索引 {oldJoint} 超出骨骼关节数 {jointCount}");
            return (ushort)oldToNew[oldJoint];
        }

        private static AnimationClip CompileAnimationClip(
            ImportedAnimationClip srcClip,
            ImportedSceneIR ir,
            Skeleton targetSkeleton,
            Dictionary<int, int> nodeIndexToSortedJoint,
            string targetSkeletonGuid,
            float scale,
            out int matchedJoints,
            out int totalJoints)
        {
            // Group channels by joint key (node index if targeting own skeleton, otherwise joint name).
            var tracksByKey = new Dictionary<string, AnimationJointTrack>(StringComparer.Ordinal);
            var orderedTracks = new List<AnimationJointTrack>();
            matchedJoints = 0;
            totalJoints = 0;

            foreach (var ch in srcClip.Channels)
            {
                string jointName = ch.TargetJointName;
                if (string.IsNullOrWhiteSpace(jointName) && ch.TargetNodeIndex >= 0 && ch.TargetNodeIndex < ir.Nodes.Count)
                    jointName = ir.Nodes[ch.TargetNodeIndex].Name;
                if (string.IsNullOrWhiteSpace(jointName)) continue;

                int resolvedJointIdx = -1;
                if (string.IsNullOrEmpty(targetSkeletonGuid) && nodeIndexToSortedJoint != null &&
                    nodeIndexToSortedJoint.TryGetValue(ch.TargetNodeIndex, out int ownIdx))
                {
                    resolvedJointIdx = ownIdx;
                }
                else if (targetSkeleton != null)
                {
                    resolvedJointIdx = targetSkeleton.FindJointIndex(jointName);
                }

                string groupKey = resolvedJointIdx >= 0 ? $"#{resolvedJointIdx}:{jointName}" : $"name:{jointName}";
                if (!tracksByKey.TryGetValue(groupKey, out var track))
                {
                    track = new AnimationJointTrack
                    {
                        JointName = jointName,
                        JointIndex = resolvedJointIdx,
                    };
                    tracksByKey[groupKey] = track;
                    orderedTracks.Add(track);
                    totalJoints++;
                    if (resolvedJointIdx >= 0) matchedJoints++;
                }

                if (ch.Path == "translation")
                {
                    track.TranslationInterpolation = ch.Interpolation;
                    track.TranslationTimes = ch.Times.ToArray();
                    track.TranslationValues = MathF.Abs(scale - 1.0f) < 1e-6f
                        ? ch.Vec3Values.ToArray()
                        : ch.Vec3Values.Select(v => v * scale).ToArray();
                }
                else if (ch.Path == "rotation")
                {
                    track.RotationInterpolation = ch.Interpolation;
                    track.RotationTimes = ch.Times.ToArray();
                    track.RotationValues = ch.QuatValues.ToArray();
                }
                else if (ch.Path == "scale")
                {
                    track.ScaleInterpolation = ch.Interpolation;
                    track.ScaleTimes = ch.Times.ToArray();
                    track.ScaleValues = ch.Vec3Values.ToArray();
                }
            }

            // Deterministic track ordering by (JointIndex >= 0 ? JointIndex : int.MaxValue, JointName)
            orderedTracks.Sort((a, b) =>
            {
                int ai = a.JointIndex >= 0 ? a.JointIndex : int.MaxValue;
                int bi = b.JointIndex >= 0 ? b.JointIndex : int.MaxValue;
                int cmp = ai.CompareTo(bi);
                return cmp != 0 ? cmp : StringComparer.Ordinal.Compare(a.JointName, b.JointName);
            });

            return new AnimationClip
            {
                Duration = srcClip.Duration,
                DefaultLoop = true,
                TargetSkeletonGuid = targetSkeletonGuid ?? string.Empty,
                Tracks = orderedTracks.ToArray(),
                Events = Array.Empty<AnimationEvent>(),
            };
        }

        private static void WriteProductAtomic(string assetRoot, string relPath, byte[] bytes, out string sha256, out long size)
        {
            string full = AssetDatabase.AuthoringPath(assetRoot, relPath);
            string parent = Path.GetDirectoryName(full);
            if (!string.IsNullOrEmpty(parent))
                Directory.CreateDirectory(parent);
            AssetMeta.WriteBytesAtomic(full, bytes);
            sha256 = AssetArtifactManifest.ComputeFileSha256(full);
            size = bytes.Length;
        }

        internal static string SanitizeFileStem(string raw)
        {
            if (string.IsNullOrWhiteSpace(raw)) return "Item";
            var invalid = Path.GetInvalidFileNameChars();
            var chars = new char[raw.Length];
            int n = 0;
            foreach (char ch in raw.Trim())
            {
                if (ch == '/' || ch == '\\' || ch == ':' || ch == '.' || Array.IndexOf(invalid, ch) >= 0 || ch < 0x20)
                    chars[n++] = '_';
                else
                    chars[n++] = ch;
            }
            string cleaned = new string(chars, 0, n).Trim('_', ' ');
            return string.IsNullOrEmpty(cleaned) ? "Item" : cleaned;
        }
    }
}
