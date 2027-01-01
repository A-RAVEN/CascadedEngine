using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Numerics;
using System.Text;
using System.Text.Json;
using System.Threading;

namespace Scripting.Managed.Assets.Importers
{
    /// <summary>
    /// 零第三方重依赖纯 C# glTF 2.0 / .glb 格式前端（ANIM-01 D2）：
    /// - 支持 .glb（0x46546C67 / version 2 / JSON + BIN chunk）与 .gltf（Base64 data URI + 安全外部 .bin/贴图）；
    /// - 严格校验外部 URI 不得穿越源目录/工程源根或经过符号链接，并将读取到的外部文件收集到 ExternalDependencies；
    /// - 完整解析 accessors/bufferViews（含 byteStride、u8/u16/u32/f32、normalized、sparse）、meshes、skins、
    ///   animations（STEP/LINEAR/CUBICSPLINE 三元组）、materials（alphaMode/doubleSided/PBR）与 images；
    /// - 严格不碰 CAAssets/、.meta、AssetArtifacts.json 与 CAMH/CASK/CAAN 序列化。
    /// </summary>
    public sealed class GltfFormatParser : IModelFormatParser
    {
        private const uint GlbMagic = 0x46546C67u;        // "glTF"
        private const uint GlbVersion = 2u;
        private const uint ChunkTypeJson = 0x4E4F534Au;   // "JSON"
        private const uint ChunkTypeBin = 0x004E4942u;    // "BIN\0"

        public string FormatId => "gltf";
        public IReadOnlyList<string> Extensions { get; } = new[] { ".gltf", ".glb" };

        private sealed class BufferViewDef
        {
            public int Buffer;
            public int ByteOffset;
            public int ByteLength;
            public int ByteStride;
        }

        private sealed class SparseIndicesDef
        {
            public int BufferView;
            public int ByteOffset;
            public int ComponentType;
        }

        private sealed class SparseValuesDef
        {
            public int BufferView;
            public int ByteOffset;
        }

        private sealed class AccessorDef
        {
            public int BufferView = -1;
            public int ByteOffset;
            public int ComponentType;
            public bool Normalized;
            public int Count;
            public string Type = string.Empty;
            public int SparseCount;
            public SparseIndicesDef SparseIndices;
            public SparseValuesDef SparseValues;
        }

        public ImportedSceneIR Parse(string sourceFullPath, CancellationToken ct)
        {
            ct.ThrowIfCancellationRequested();
            if (string.IsNullOrWhiteSpace(sourceFullPath) || !File.Exists(sourceFullPath))
                throw new FileNotFoundException($"找不到 glTF 源文件：{sourceFullPath}", sourceFullPath);
            if ((File.GetAttributes(sourceFullPath) & FileAttributes.ReparsePoint) != 0)
                throw new AssetFormatException(sourceFullPath, "不支持符号链接 glTF 文件");

            string sourceDir = Path.GetDirectoryName(Path.GetFullPath(sourceFullPath)) ?? string.Empty;
            string sourceBoundary = ResolveSafeSourceBoundary(sourceDir);
            byte[] rawBytes = File.ReadAllBytes(sourceFullPath);
            ct.ThrowIfCancellationRequested();

            byte[] jsonBytes;
            byte[] embeddedBin = null;
            bool isGlb = rawBytes.Length >= 4 && BinaryPrimitives.ReadUInt32LittleEndian(rawBytes.AsSpan(0, 4)) == GlbMagic;
            if (isGlb || sourceFullPath.EndsWith(".glb", StringComparison.OrdinalIgnoreCase))
            {
                ParseGlbContainer(rawBytes, sourceFullPath, out jsonBytes, out embeddedBin);
            }
            else
            {
                jsonBytes = rawBytes;
            }

            JsonDocument doc;
            try
            {
                doc = JsonDocument.Parse(jsonBytes);
            }
            catch (JsonException ex)
            {
                throw new AssetFormatException(sourceFullPath, $"glTF JSON 解析失败：{ex.Message}");
            }

            using (doc)
            {
                var root = doc.RootElement;
                if (root.ValueKind != JsonValueKind.Object)
                    throw new AssetFormatException(sourceFullPath, "glTF 根节点必须是 JSON 对象");

                ValidateAssetVersion(root, sourceFullPath);

                var externalDeps = new List<string>();
                var externalDepSet = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
                void RecordExternalDep(string relFromSourceDir)
                {
                    if (!string.IsNullOrEmpty(relFromSourceDir) && externalDepSet.Add(relFromSourceDir))
                        externalDeps.Add(relFromSourceDir);
                }

                // 1. Buffers
                var buffers = ParseBuffers(root, embeddedBin, sourceDir, sourceBoundary, sourceFullPath, RecordExternalDep, ct);

                // 2. BufferViews
                var bufferViews = ParseBufferViews(root, buffers, sourceFullPath);

                // 3. Accessors
                var accessors = ParseAccessors(root, bufferViews, sourceFullPath);

                // 4. Nodes (with parent links + cycle rejection)
                var nodes = ParseNodes(root, sourceFullPath);

                // 5. Images / Textures / Materials
                var textures = ParseTextures(root, buffers, bufferViews, sourceDir, sourceBoundary, sourceFullPath, RecordExternalDep, ct);
                var materials = ParseMaterials(root, textures.Count, sourceFullPath);

                // 6. Meshes
                var meshes = ParseMeshes(root, buffers, bufferViews, accessors, materials, sourceFullPath, ct);

                // 7. Skins
                var skins = ParseSkins(root, nodes, buffers, bufferViews, accessors, sourceFullPath);

                // 8. Animations
                var animations = ParseAnimations(root, nodes, buffers, bufferViews, accessors, sourceFullPath);

                externalDeps.Sort(StringComparer.Ordinal);
                return new ImportedSceneIR
                {
                    FormatId = FormatId,
                    CoordinateSystem = new SourceCoordinateSystem(SourceCoordinateHandedness.RightHandedYUp, 1.0f),
                    ExternalDependencies = externalDeps,
                    Nodes = nodes,
                    Meshes = meshes,
                    Skins = skins,
                    Animations = animations,
                    Materials = materials,
                    Textures = textures,
                };
            }
        }

        private static string ResolveSafeSourceBoundary(string sourceDir)
        {
            if (string.IsNullOrEmpty(sourceDir)) return string.Empty;
            string cur = Path.TrimEndingDirectorySeparator(Path.GetFullPath(sourceDir));
            // Walk up to CAResources if inside one; otherwise clamp strictly to sourceDir itself.
            string probe = cur;
            while (!string.IsNullOrEmpty(probe))
            {
                if (string.Equals(Path.GetFileName(probe), AssetArtifactManifest.ContentRootName, StringComparison.OrdinalIgnoreCase))
                    return probe;
                string parent = Path.GetDirectoryName(probe);
                if (string.IsNullOrEmpty(parent) || string.Equals(parent, probe, StringComparison.OrdinalIgnoreCase))
                    break;
                probe = parent;
            }
            return cur;
        }

        private static void ParseGlbContainer(byte[] bytes, string path, out byte[] jsonChunk, out byte[] binChunk)
        {
            jsonChunk = null;
            binChunk = null;
            if (bytes.Length < 12)
                throw new AssetFormatException(path, $"GLB 文件过短（{bytes.Length} 字节，不足 12 字节头部）");
            ReadOnlySpan<byte> span = bytes;
            uint magic = BinaryPrimitives.ReadUInt32LittleEndian(span.Slice(0, 4));
            if (magic != GlbMagic)
                throw new AssetFormatException(path, $"GLB 魔数非法：0x{magic:X8}（期望 0x{GlbMagic:X8}）");
            uint version = BinaryPrimitives.ReadUInt32LittleEndian(span.Slice(4, 4));
            if (version != GlbVersion)
                throw new AssetFormatException(path, $"不支持的 GLB 版本：{version}（仅支持 2）");
            uint declaredLength = BinaryPrimitives.ReadUInt32LittleEndian(span.Slice(8, 4));
            if (declaredLength < 12 || declaredLength > (uint)bytes.Length)
                throw new AssetFormatException(path, $"GLB 声明总长度 {declaredLength} 越界（文件实际 {bytes.Length} 字节）");

            int offset = 12;
            int chunkIndex = 0;
            while (offset < (int)declaredLength)
            {
                if ((int)declaredLength - offset < 8)
                    throw new AssetFormatException(path, $"GLB chunk[{chunkIndex}] 头部截断");
                uint chunkLen = BinaryPrimitives.ReadUInt32LittleEndian(span.Slice(offset, 4));
                uint chunkType = BinaryPrimitives.ReadUInt32LittleEndian(span.Slice(offset + 4, 4));
                offset += 8;
                if (chunkLen > (uint)((int)declaredLength - offset))
                    throw new AssetFormatException(path, $"GLB chunk[{chunkIndex}] 长度 {chunkLen} 超出容器边界");

                if (chunkIndex == 0)
                {
                    if (chunkType != ChunkTypeJson)
                        throw new AssetFormatException(path, $"GLB 首块必须为 JSON（实际 0x{chunkType:X8}）");
                    jsonChunk = span.Slice(offset, (int)chunkLen).ToArray();
                }
                else if (chunkType == ChunkTypeBin && binChunk == null)
                {
                    binChunk = span.Slice(offset, (int)chunkLen).ToArray();
                }
                offset += (int)chunkLen;
                chunkIndex++;
            }

            if (jsonChunk == null || jsonChunk.Length == 0)
                throw new AssetFormatException(path, "GLB 缺少 JSON chunk");
        }

        private static void ValidateAssetVersion(JsonElement root, string path)
        {
            if (!root.TryGetProperty("asset", out var asset) || asset.ValueKind != JsonValueKind.Object ||
                !asset.TryGetProperty("version", out var verEl) || verEl.ValueKind != JsonValueKind.String)
                throw new AssetFormatException(path, "glTF 缺少 asset.version");
            string ver = verEl.GetString() ?? string.Empty;
            if (!ver.StartsWith("2.", StringComparison.Ordinal))
                throw new AssetFormatException(path, $"不支持的 glTF 版本 '{ver}'（仅支持 2.x）");
        }

        private static byte[] ResolveExternalUri(
            string uri,
            string sourceDir,
            string sourceBoundary,
            string sourceFullPath,
            Action<string> recordExternalDep,
            out string normalizedRelFromDir,
            out string detectedMime)
        {
            normalizedRelFromDir = string.Empty;
            detectedMime = string.Empty;
            if (string.IsNullOrWhiteSpace(uri))
                throw new AssetFormatException(sourceFullPath, "glTF URI 为空");

            if (uri.StartsWith("data:", StringComparison.OrdinalIgnoreCase))
            {
                int comma = uri.IndexOf(',');
                if (comma < 0)
                    throw new AssetFormatException(sourceFullPath, "glTF data URI 格式非法（缺少逗号）");
                string header = uri.Substring(5, comma - 5);
                int semi = header.IndexOf(';');
                detectedMime = semi >= 0 ? header.Substring(0, semi).Trim() : header.Trim();
                bool isBase64 = header.IndexOf(";base64", StringComparison.OrdinalIgnoreCase) >= 0;
                string payload = uri.Substring(comma + 1);
                try
                {
                    return isBase64 ? Convert.FromBase64String(payload) : Encoding.UTF8.GetBytes(Uri.UnescapeDataString(payload));
                }
                catch (FormatException ex)
                {
                    throw new AssetFormatException(sourceFullPath, $"glTF data URI Base64 解码失败：{ex.Message}");
                }
            }

            string decoded;
            try { decoded = Uri.UnescapeDataString(uri); }
            catch (Exception) { decoded = uri; }

            if (decoded.Contains("://", StringComparison.Ordinal) || Path.IsPathRooted(decoded) ||
                decoded.StartsWith('/') || decoded.StartsWith('\\') || decoded.Contains(':'))
            {
                throw new AssetFormatException(sourceFullPath, $"glTF 外部 URI 禁止使用绝对路径或网络协议：{uri}");
            }

            string normalized = decoded.Replace('\\', '/');
            foreach (string seg in normalized.Split('/'))
            {
                if (seg == ".." || seg == "." || seg.Length == 0 || seg.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0)
                    throw new AssetFormatException(sourceFullPath, $"glTF 外部 URI 含非法或越界路径段：{uri}");
            }

            string full = Path.GetFullPath(Path.Combine(sourceDir, normalized.Replace('/', Path.DirectorySeparatorChar)));
            var cmp = OperatingSystem.IsWindows() ? StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal;
            string boundaryPrefix = Path.TrimEndingDirectorySeparator(sourceBoundary) + Path.DirectorySeparatorChar;
            string dirPrefix = Path.TrimEndingDirectorySeparator(sourceDir) + Path.DirectorySeparatorChar;
            if (!full.StartsWith(boundaryPrefix, cmp) || !full.StartsWith(dirPrefix, cmp))
                throw new AssetFormatException(sourceFullPath, $"glTF 外部 URI 越界逃逸源目录：{uri}");

            if (AssetArtifactPaths.HasReparsePointBelow(sourceDir, normalized))
                throw new AssetFormatException(sourceFullPath, $"glTF 外部 URI 路径含符号链接/重解析点：{uri}");

            if (!File.Exists(full))
                throw new AssetFormatException(sourceFullPath, $"找不到 glTF 引用的外部文件：{normalized}");

            normalizedRelFromDir = normalized;
            recordExternalDep(normalized);
            return File.ReadAllBytes(full);
        }

        private static List<byte[]> ParseBuffers(
            JsonElement root,
            byte[] embeddedBin,
            string sourceDir,
            string sourceBoundary,
            string path,
            Action<string> recordExternalDep,
            CancellationToken ct)
        {
            var result = new List<byte[]>();
            if (!root.TryGetProperty("buffers", out var arr) || arr.ValueKind != JsonValueKind.Array)
                return result;

            int idx = 0;
            foreach (var item in arr.EnumerateArray())
            {
                ct.ThrowIfCancellationRequested();
                if (item.ValueKind != JsonValueKind.Object)
                    throw new AssetFormatException(path, $"buffers[{idx}] 必须为对象");
                int byteLength = ReadRequiredInt(item, "byteLength", path, $"buffers[{idx}]");
                if (byteLength < 0)
                    throw new AssetFormatException(path, $"buffers[{idx}].byteLength 不能为负：{byteLength}");

                byte[] data;
                if (item.TryGetProperty("uri", out var uriEl) && uriEl.ValueKind == JsonValueKind.String)
                {
                    data = ResolveExternalUri(uriEl.GetString(), sourceDir, sourceBoundary, path, recordExternalDep, out _, out _);
                }
                else if (idx == 0 && embeddedBin != null)
                {
                    data = embeddedBin;
                }
                else
                {
                    throw new AssetFormatException(path, $"buffers[{idx}] 缺少 uri 且无内嵌 GLB BIN chunk");
                }

                if (data.Length < byteLength)
                    throw new AssetFormatException(path, $"buffers[{idx}] 实际字节数 {data.Length} 小于声明 byteLength={byteLength}");
                result.Add(data);
                idx++;
            }
            return result;
        }

        private static List<BufferViewDef> ParseBufferViews(JsonElement root, List<byte[]> buffers, string path)
        {
            var result = new List<BufferViewDef>();
            if (!root.TryGetProperty("bufferViews", out var arr) || arr.ValueKind != JsonValueKind.Array)
                return result;

            int idx = 0;
            foreach (var item in arr.EnumerateArray())
            {
                if (item.ValueKind != JsonValueKind.Object)
                    throw new AssetFormatException(path, $"bufferViews[{idx}] 必须为对象");
                int buffer = ReadRequiredInt(item, "buffer", path, $"bufferViews[{idx}]");
                int byteOffset = ReadOptionalInt(item, "byteOffset", 0);
                int byteLength = ReadRequiredInt(item, "byteLength", path, $"bufferViews[{idx}]");
                int byteStride = ReadOptionalInt(item, "byteStride", 0);

                if (buffer < 0 || buffer >= buffers.Count)
                    throw new AssetFormatException(path, $"bufferViews[{idx}].buffer={buffer} 越界");
                if (byteOffset < 0 || byteLength < 0 || (long)byteOffset + byteLength > buffers[buffer].Length)
                    throw new AssetFormatException(path, $"bufferViews[{idx}] 范围 [{byteOffset}, {(long)byteOffset + byteLength}) 超出 buffer[{buffer}] 长度 {buffers[buffer].Length}");
                if (byteStride < 0)
                    throw new AssetFormatException(path, $"bufferViews[{idx}].byteStride 不能为负");

                result.Add(new BufferViewDef
                {
                    Buffer = buffer,
                    ByteOffset = byteOffset,
                    ByteLength = byteLength,
                    ByteStride = byteStride,
                });
                idx++;
            }
            return result;
        }

        private static List<AccessorDef> ParseAccessors(JsonElement root, List<BufferViewDef> bufferViews, string path)
        {
            var result = new List<AccessorDef>();
            if (!root.TryGetProperty("accessors", out var arr) || arr.ValueKind != JsonValueKind.Array)
                return result;

            int idx = 0;
            foreach (var item in arr.EnumerateArray())
            {
                if (item.ValueKind != JsonValueKind.Object)
                    throw new AssetFormatException(path, $"accessors[{idx}] 必须为对象");
                var acc = new AccessorDef
                {
                    BufferView = ReadOptionalInt(item, "bufferView", -1),
                    ByteOffset = ReadOptionalInt(item, "byteOffset", 0),
                    ComponentType = ReadRequiredInt(item, "componentType", path, $"accessors[{idx}]"),
                    Normalized = ReadOptionalBool(item, "normalized", false),
                    Count = ReadRequiredInt(item, "count", path, $"accessors[{idx}]"),
                    Type = ReadRequiredString(item, "type", path, $"accessors[{idx}]"),
                };
                if (acc.Count < 0 || acc.ByteOffset < 0)
                    throw new AssetFormatException(path, $"accessors[{idx}] 含负 count 或 byteOffset");
                int elemBytes = ComponentByteSize(acc.ComponentType, path, $"accessors[{idx}]") * TypeComponentCount(acc.Type, path, $"accessors[{idx}]");
                if (acc.BufferView >= 0)
                {
                    if (acc.BufferView >= bufferViews.Count)
                        throw new AssetFormatException(path, $"accessors[{idx}].bufferView={acc.BufferView} 越界");
                    var bv = bufferViews[acc.BufferView];
                    int stride = bv.ByteStride > 0 ? bv.ByteStride : elemBytes;
                    if (stride < elemBytes)
                        throw new AssetFormatException(path, $"accessors[{idx}] byteStride={stride} 小于元素字节数 {elemBytes}");
                    long needed = acc.Count == 0 ? acc.ByteOffset : (long)acc.ByteOffset + (long)(acc.Count - 1) * stride + elemBytes;
                    if (needed > bv.ByteLength)
                        throw new AssetFormatException(path, $"accessors[{idx}] 读取越界：需要 {needed} 字节，bufferView 仅 {bv.ByteLength} 字节");
                }
                if (item.TryGetProperty("sparse", out var sp) && sp.ValueKind == JsonValueKind.Object)
                {
                    acc.SparseCount = ReadRequiredInt(sp, "count", path, $"accessors[{idx}].sparse");
                    if (acc.SparseCount < 0 || acc.SparseCount > acc.Count)
                        throw new AssetFormatException(path, $"accessors[{idx}].sparse.count 非法：{acc.SparseCount}");
                    if (!sp.TryGetProperty("indices", out var si) || si.ValueKind != JsonValueKind.Object ||
                        !sp.TryGetProperty("values", out var sv) || sv.ValueKind != JsonValueKind.Object)
                        throw new AssetFormatException(path, $"accessors[{idx}].sparse 缺少 indices 或 values");
                    acc.SparseIndices = new SparseIndicesDef
                    {
                        BufferView = ReadRequiredInt(si, "bufferView", path, $"accessors[{idx}].sparse.indices"),
                        ByteOffset = ReadOptionalInt(si, "byteOffset", 0),
                        ComponentType = ReadRequiredInt(si, "componentType", path, $"accessors[{idx}].sparse.indices"),
                    };
                    acc.SparseValues = new SparseValuesDef
                    {
                        BufferView = ReadRequiredInt(sv, "bufferView", path, $"accessors[{idx}].sparse.values"),
                        ByteOffset = ReadOptionalInt(sv, "byteOffset", 0),
                    };
                    if (acc.SparseIndices.BufferView < 0 || acc.SparseIndices.BufferView >= bufferViews.Count ||
                        acc.SparseValues.BufferView < 0 || acc.SparseValues.BufferView >= bufferViews.Count)
                        throw new AssetFormatException(path, $"accessors[{idx}].sparse bufferView 越界");
                    if (acc.SparseIndices.ByteOffset < 0 || acc.SparseValues.ByteOffset < 0)
                        throw new AssetFormatException(path, $"accessors[{idx}].sparse 含负 byteOffset");
                }
                result.Add(acc);
                idx++;
            }
            return result;
        }

        private static List<ImportedNode> ParseNodes(JsonElement root, string path)
        {
            var nodes = new List<ImportedNode>();
            if (!root.TryGetProperty("nodes", out var arr) || arr.ValueKind != JsonValueKind.Array)
                return nodes;

            var childLinks = new List<(int Parent, int Child)>();
            int idx = 0;
            foreach (var item in arr.EnumerateArray())
            {
                if (item.ValueKind != JsonValueKind.Object)
                    throw new AssetFormatException(path, $"nodes[{idx}] 必须为对象");
                string name = ReadOptionalString(item, "name", $"Node_{idx}");
                if (string.IsNullOrWhiteSpace(name)) name = $"Node_{idx}";

                Vector3 t = Vector3.Zero;
                Quaternion r = Quaternion.Identity;
                Vector3 s = Vector3.One;

                if (item.TryGetProperty("matrix", out var matEl) && matEl.ValueKind == JsonValueKind.Array)
                {
                    float[] m = ReadFloatArray(matEl, 16, path, $"nodes[{idx}].matrix");
                    // glTF column-major 16 floats read sequentially into System.Numerics row-vector Matrix4x4.
                    var mat = new Matrix4x4(
                        m[0], m[1], m[2], m[3],
                        m[4], m[5], m[6], m[7],
                        m[8], m[9], m[10], m[11],
                        m[12], m[13], m[14], m[15]);
                    if (!Matrix4x4.Decompose(mat, out s, out r, out t))
                    {
                        t = new Vector3(m[12], m[13], m[14]);
                        r = Quaternion.Identity;
                        s = Vector3.One;
                    }
                    else
                    {
                        r = NormalizeSafe(r);
                    }
                }
                else
                {
                    if (item.TryGetProperty("translation", out var tEl) && tEl.ValueKind == JsonValueKind.Array)
                    {
                        float[] v = ReadFloatArray(tEl, 3, path, $"nodes[{idx}].translation");
                        t = new Vector3(v[0], v[1], v[2]);
                    }
                    if (item.TryGetProperty("rotation", out var rEl) && rEl.ValueKind == JsonValueKind.Array)
                    {
                        float[] v = ReadFloatArray(rEl, 4, path, $"nodes[{idx}].rotation");
                        r = NormalizeSafe(new Quaternion(v[0], v[1], v[2], v[3]));
                    }
                    if (item.TryGetProperty("scale", out var sEl) && sEl.ValueKind == JsonValueKind.Array)
                    {
                        float[] v = ReadFloatArray(sEl, 3, path, $"nodes[{idx}].scale");
                        s = new Vector3(v[0], v[1], v[2]);
                    }
                }

                int meshIdx = ReadOptionalInt(item, "mesh", -1);
                int skinIdx = ReadOptionalInt(item, "skin", -1);
                nodes.Add(new ImportedNode
                {
                    Name = name,
                    ParentIndex = -1,
                    LocalTranslation = t,
                    LocalRotation = r,
                    LocalScale = s,
                    MeshIndex = meshIdx,
                    SkinIndex = skinIdx,
                });

                if (item.TryGetProperty("children", out var chEl) && chEl.ValueKind == JsonValueKind.Array)
                {
                    foreach (var c in chEl.EnumerateArray())
                    {
                        if (c.ValueKind != JsonValueKind.Number || !c.TryGetInt32(out int childIdx))
                            throw new AssetFormatException(path, $"nodes[{idx}].children 必须为整数");
                        childLinks.Add((idx, childIdx));
                    }
                }
                idx++;
            }

            foreach (var (parent, child) in childLinks)
            {
                if (child < 0 || child >= nodes.Count)
                    throw new AssetFormatException(path, $"nodes[{parent}].children 包含越界节点索引 {child}");
                if (child == parent)
                    throw new AssetFormatException(path, $"节点 {parent} 存在自环");
                if (nodes[child].ParentIndex != -1)
                    throw new AssetFormatException(path, $"节点 {child} 拥有多个父节点（{nodes[child].ParentIndex} 与 {parent}）");
                nodes[child].ParentIndex = parent;
            }

            // Reject cycles in node hierarchy explicitly.
            var state = new byte[nodes.Count]; // 0=unvisited, 1=visiting, 2=done
            for (int i = 0; i < nodes.Count; ++i)
            {
                if (state[i] == 2) continue;
                int cur = i;
                var visited = new List<int>();
                while (cur >= 0)
                {
                    if (state[cur] == 1)
                        throw new AssetFormatException(path, $"节点层级存在环（涉及节点 {cur} '{nodes[cur].Name}'）");
                    if (state[cur] == 2) break;
                    state[cur] = 1;
                    visited.Add(cur);
                    cur = nodes[cur].ParentIndex;
                }
                foreach (int v in visited) state[v] = 2;
            }
            return nodes;
        }

        private static List<ImportedTexture> ParseTextures(
            JsonElement root,
            List<byte[]> buffers,
            List<BufferViewDef> bufferViews,
            string sourceDir,
            string sourceBoundary,
            string path,
            Action<string> recordExternalDep,
            CancellationToken ct)
        {
            var images = new List<(string Name, string Mime, byte[] Bytes, string ExtPath)>();
            if (root.TryGetProperty("images", out var imgArr) && imgArr.ValueKind == JsonValueKind.Array)
            {
                int idx = 0;
                foreach (var img in imgArr.EnumerateArray())
                {
                    ct.ThrowIfCancellationRequested();
                    string name = ReadOptionalString(img, "name", $"Image_{idx}");
                    string mime = ReadOptionalString(img, "mimeType", string.Empty);
                    byte[] raw = Array.Empty<byte>();
                    string extPath = string.Empty;
                    if (img.TryGetProperty("bufferView", out var bvEl) && bvEl.ValueKind == JsonValueKind.Number && bvEl.TryGetInt32(out int bvIdx))
                    {
                        if (bvIdx < 0 || bvIdx >= bufferViews.Count)
                            throw new AssetFormatException(path, $"images[{idx}].bufferView={bvIdx} 越界");
                        var bv = bufferViews[bvIdx];
                        raw = new byte[bv.ByteLength];
                        Buffer.BlockCopy(buffers[bv.Buffer], bv.ByteOffset, raw, 0, bv.ByteLength);
                    }
                    else if (img.TryGetProperty("uri", out var uriEl) && uriEl.ValueKind == JsonValueKind.String)
                    {
                        raw = ResolveExternalUri(uriEl.GetString(), sourceDir, sourceBoundary, path, recordExternalDep, out extPath, out string uriMime);
                        if (string.IsNullOrEmpty(mime)) mime = uriMime;
                        if (string.IsNullOrWhiteSpace(name) || name == $"Image_{idx}")
                        {
                            string stem = Path.GetFileNameWithoutExtension(extPath);
                            if (!string.IsNullOrWhiteSpace(stem)) name = stem;
                        }
                    }
                    if (string.IsNullOrEmpty(mime) && raw.Length >= 8 &&
                        raw[0] == 0x89 && raw[1] == 0x50 && raw[2] == 0x4E && raw[3] == 0x47)
                        mime = "image/png";
                    images.Add((name, mime, raw, extPath));
                    idx++;
                }
            }

            var textures = new List<ImportedTexture>();
            if (root.TryGetProperty("textures", out var texArr) && texArr.ValueKind == JsonValueKind.Array)
            {
                int idx = 0;
                foreach (var tex in texArr.EnumerateArray())
                {
                    int src = ReadOptionalInt(tex, "source", -1);
                    if (src < 0 || src >= images.Count)
                    {
                        textures.Add(new ImportedTexture { Name = ReadOptionalString(tex, "name", $"Texture_{idx}") });
                    }
                    else
                    {
                        var img = images[src];
                        string name = ReadOptionalString(tex, "name", img.Name);
                        if (string.IsNullOrWhiteSpace(name)) name = $"Texture_{idx}";
                        textures.Add(new ImportedTexture
                        {
                            Name = name,
                            MimeType = img.Mime,
                            RawBytes = img.Bytes,
                            ExternalRelativePath = img.ExtPath,
                        });
                    }
                    idx++;
                }
            }
            return textures;
        }

        private static List<ImportedMaterial> ParseMaterials(JsonElement root, int textureCount, string path)
        {
            var materials = new List<ImportedMaterial>();
            if (!root.TryGetProperty("materials", out var arr) || arr.ValueKind != JsonValueKind.Array)
                return materials;

            int idx = 0;
            foreach (var mat in arr.EnumerateArray())
            {
                string name = ReadOptionalString(mat, "name", $"Material_{idx}");
                if (string.IsNullOrWhiteSpace(name)) name = $"Material_{idx}";
                Vector4 baseColor = Vector4.One;
                float metallic = 0.0f;
                float roughness = 1.0f;
                int baseColorTex = -1;

                if (mat.TryGetProperty("pbrMetallicRoughness", out var pbr) && pbr.ValueKind == JsonValueKind.Object)
                {
                    if (pbr.TryGetProperty("baseColorFactor", out var bcEl) && bcEl.ValueKind == JsonValueKind.Array)
                    {
                        float[] c = ReadFloatArray(bcEl, 4, path, $"materials[{idx}].baseColorFactor");
                        baseColor = new Vector4(c[0], c[1], c[2], c[3]);
                    }
                    metallic = ReadOptionalFloat(pbr, "metallicFactor", 1.0f);
                    roughness = ReadOptionalFloat(pbr, "roughnessFactor", 1.0f);
                    if (pbr.TryGetProperty("baseColorTexture", out var bct) && bct.ValueKind == JsonValueKind.Object)
                    {
                        int ti = ReadOptionalInt(bct, "index", -1);
                        if (ti >= 0 && ti < textureCount) baseColorTex = ti;
                    }
                }

                string alphaMode = ReadOptionalString(mat, "alphaMode", "OPAQUE");
                float alphaCutoff = ReadOptionalFloat(mat, "alphaCutoff", 0.5f);
                bool doubleSided = ReadOptionalBool(mat, "doubleSided", false);

                MeshSubmeshSurfaceFlags flags = alphaMode.ToUpperInvariant() switch
                {
                    "MASK" => MeshSubmeshSurfaceFlags.AlphaTest,
                    "BLEND" => MeshSubmeshSurfaceFlags.Blend,
                    _ => MeshSubmeshSurfaceFlags.Opaque,
                };
                if (doubleSided) flags |= MeshSubmeshSurfaceFlags.DoubleSided;

                materials.Add(new ImportedMaterial
                {
                    Name = name,
                    BaseColorFactor = baseColor,
                    MetallicFactor = metallic,
                    RoughnessFactor = roughness,
                    SurfaceFlags = flags,
                    AlphaCutoff = alphaCutoff,
                    BaseColorTextureIndex = baseColorTex,
                });
                idx++;
            }
            return materials;
        }

        private static List<ImportedMesh> ParseMeshes(
            JsonElement root,
            List<byte[]> buffers,
            List<BufferViewDef> bufferViews,
            List<AccessorDef> accessors,
            List<ImportedMaterial> materials,
            string path,
            CancellationToken ct)
        {
            var meshes = new List<ImportedMesh>();
            if (!root.TryGetProperty("meshes", out var arr) || arr.ValueKind != JsonValueKind.Array)
                return meshes;

            int meshIdx = 0;
            foreach (var meshEl in arr.EnumerateArray())
            {
                ct.ThrowIfCancellationRequested();
                string meshName = ReadOptionalString(meshEl, "name", $"Mesh_{meshIdx}");
                if (string.IsNullOrWhiteSpace(meshName)) meshName = $"Mesh_{meshIdx}";

                var allPos = new List<Vector3>();
                var allNorm = new List<Vector3>();
                var allUv = new List<Vector2>();
                var allTan = new List<Vector4>();
                var allCol = new List<Vector3>();
                var allJoints = new List<ushort>();
                var allWeights = new List<float>();
                var allIndices = new List<uint>();
                var submeshes = new List<ImportedSubmesh>();
                bool anySkin = false;

                if (!meshEl.TryGetProperty("primitives", out var prims) || prims.ValueKind != JsonValueKind.Array)
                {
                    meshIdx++;
                    continue;
                }

                int primIdx = 0;
                foreach (var prim in prims.EnumerateArray())
                {
                    int mode = ReadOptionalInt(prim, "mode", 4);
                    if (mode != 4)
                        throw new AssetFormatException(path, $"meshes[{meshIdx}].primitives[{primIdx}] 仅支持 TRIANGLES(mode=4)，实际 mode={mode}");
                    if (!prim.TryGetProperty("attributes", out var attrs) || attrs.ValueKind != JsonValueKind.Object)
                        throw new AssetFormatException(path, $"meshes[{meshIdx}].primitives[{primIdx}] 缺少 attributes");

                    int posAccIdx = ReadRequiredInt(attrs, "POSITION", path, $"meshes[{meshIdx}].primitives[{primIdx}].attributes");
                    Vector3[] pos = ReadVec3Accessor(posAccIdx, buffers, bufferViews, accessors, path);
                    int vCount = pos.Length;
                    if (vCount == 0) { primIdx++; continue; }

                    Vector3[] norm = attrs.TryGetProperty("NORMAL", out var nEl) && nEl.TryGetInt32(out int nIdx)
                        ? ReadVec3Accessor(nIdx, buffers, bufferViews, accessors, path)
                        : Enumerable.Repeat(Vector3.UnitY, vCount).ToArray();
                    Vector2[] uv = attrs.TryGetProperty("TEXCOORD_0", out var uvEl) && uvEl.TryGetInt32(out int uvIdx)
                        ? ReadVec2Accessor(uvIdx, buffers, bufferViews, accessors, path)
                        : new Vector2[vCount];
                    Vector4[] tan = attrs.TryGetProperty("TANGENT", out var tEl) && tEl.TryGetInt32(out int tIdx)
                        ? ReadVec4Accessor(tIdx, buffers, bufferViews, accessors, path)
                        : Enumerable.Repeat(new Vector4(1, 0, 0, 0), vCount).ToArray();
                    Vector3[] col = attrs.TryGetProperty("COLOR_0", out var cEl) && cEl.TryGetInt32(out int cIdx)
                        ? ReadColor3Accessor(cIdx, buffers, bufferViews, accessors, path)
                        : Enumerable.Repeat(Vector3.One, vCount).ToArray();

                    if (norm.Length != vCount || uv.Length != vCount || tan.Length != vCount || col.Length != vCount)
                        throw new AssetFormatException(path, $"meshes[{meshIdx}].primitives[{primIdx}] 顶点属性数量与 POSITION({vCount}) 不一致");

                    int jIdx = -1, wIdx = -1;
                    bool primHasSkin = attrs.TryGetProperty("JOINTS_0", out var jEl) && jEl.TryGetInt32(out jIdx) &&
                                       attrs.TryGetProperty("WEIGHTS_0", out var wEl) && wEl.TryGetInt32(out wIdx);
                    ushort[] joints = null;
                    float[] weights = null;
                    if (primHasSkin)
                    {
                        joints = ReadUShort4Accessor(jIdx, buffers, bufferViews, accessors, path);
                        weights = ReadFloat4Accessor(wIdx, buffers, bufferViews, accessors, path);
                        if (joints.Length != vCount * 4 || weights.Length != vCount * 4)
                            throw new AssetFormatException(path, $"meshes[{meshIdx}].primitives[{primIdx}] JOINTS_0/WEIGHTS_0 数量与顶点数不匹配");
                        anySkin = true;
                    }

                    uint baseVertex = (uint)allPos.Count;
                    if (anySkin && allJoints.Count < allPos.Count * 4)
                    {
                        int padVerts = allPos.Count - (allJoints.Count / 4);
                        for (int k = 0; k < padVerts; ++k)
                        {
                            allJoints.Add(0); allJoints.Add(0); allJoints.Add(0); allJoints.Add(0);
                            allWeights.Add(1f); allWeights.Add(0f); allWeights.Add(0f); allWeights.Add(0f);
                        }
                    }

                    allPos.AddRange(pos);
                    allNorm.AddRange(norm);
                    allUv.AddRange(uv);
                    allTan.AddRange(tan);
                    allCol.AddRange(col);
                    if (anySkin)
                    {
                        if (primHasSkin)
                        {
                            allJoints.AddRange(joints);
                            allWeights.AddRange(weights);
                        }
                        else
                        {
                            for (int k = 0; k < vCount; ++k)
                            {
                                allJoints.Add(0); allJoints.Add(0); allJoints.Add(0); allJoints.Add(0);
                                allWeights.Add(1f); allWeights.Add(0f); allWeights.Add(0f); allWeights.Add(0f);
                            }
                        }
                    }

                    int firstIndex = allIndices.Count;
                    if (prim.TryGetProperty("indices", out var idxEl) && idxEl.TryGetInt32(out int idxAccIdx))
                    {
                        uint[] primIndices = ReadIndexAccessor(idxAccIdx, buffers, bufferViews, accessors, path);
                        for (int k = 0; k < primIndices.Length; ++k)
                        {
                            if (primIndices[k] >= (uint)vCount)
                                throw new AssetFormatException(path, $"meshes[{meshIdx}].primitives[{primIdx}] 索引 {primIndices[k]} 越界（顶点数 {vCount}）");
                            allIndices.Add(baseVertex + primIndices[k]);
                        }
                    }
                    else
                    {
                        for (uint k = 0; k < (uint)vCount; ++k) allIndices.Add(baseVertex + k);
                    }
                    int indexCount = allIndices.Count - firstIndex;
                    if (indexCount % 3 != 0)
                        throw new AssetFormatException(path, $"meshes[{meshIdx}].primitives[{primIdx}] 三角形索引数 {indexCount} 不是 3 的倍数");

                    int matIdx = ReadOptionalInt(prim, "material", -1);
                    MeshSubmeshSurfaceFlags surfFlags = MeshSubmeshSurfaceFlags.Opaque;
                    float alphaCutoff = 0.5f;
                    if (matIdx >= 0 && matIdx < materials.Count)
                    {
                        surfFlags = materials[matIdx].SurfaceFlags;
                        alphaCutoff = materials[matIdx].AlphaCutoff;
                    }
                    submeshes.Add(new ImportedSubmesh
                    {
                        FirstIndex = firstIndex,
                        IndexCount = indexCount,
                        MaterialIndex = matIdx,
                        SurfaceFlags = surfFlags,
                        AlphaCutoff = alphaCutoff,
                    });
                    primIdx++;
                }

                meshes.Add(new ImportedMesh
                {
                    Name = meshName,
                    Positions = allPos.ToArray(),
                    Normals = allNorm.ToArray(),
                    TexCoords0 = allUv.ToArray(),
                    Tangents = allTan.ToArray(),
                    Colors = allCol.ToArray(),
                    JointIndices = anySkin ? allJoints.ToArray() : Array.Empty<ushort>(),
                    JointWeights = anySkin ? allWeights.ToArray() : Array.Empty<float>(),
                    Indices = allIndices.ToArray(),
                    Submeshes = submeshes,
                });
                meshIdx++;
            }
            return meshes;
        }

        private static List<ImportedSkin> ParseSkins(
            JsonElement root,
            List<ImportedNode> nodes,
            List<byte[]> buffers,
            List<BufferViewDef> bufferViews,
            List<AccessorDef> accessors,
            string path)
        {
            var skins = new List<ImportedSkin>();
            if (!root.TryGetProperty("skins", out var arr) || arr.ValueKind != JsonValueKind.Array)
                return skins;

            int idx = 0;
            foreach (var skinEl in arr.EnumerateArray())
            {
                string name = ReadOptionalString(skinEl, "name", $"Skeleton_{idx}");
                int skelRoot = ReadOptionalInt(skinEl, "skeleton", -1);
                if (!skinEl.TryGetProperty("joints", out var jArr) || jArr.ValueKind != JsonValueKind.Array)
                    throw new AssetFormatException(path, $"skins[{idx}] 缺少 joints 数组");
                var jointNodes = new List<int>();
                foreach (var j in jArr.EnumerateArray())
                {
                    if (!j.TryGetInt32(out int jn) || jn < 0 || jn >= nodes.Count)
                        throw new AssetFormatException(path, $"skins[{idx}].joints 包含非法节点索引");
                    jointNodes.Add(jn);
                }

                Matrix4x4[] ibms;
                if (skinEl.TryGetProperty("inverseBindMatrices", out var ibmEl) && ibmEl.TryGetInt32(out int ibmAccIdx))
                {
                    ibms = ReadMat4Accessor(ibmAccIdx, buffers, bufferViews, accessors, path);
                    if (ibms.Length != jointNodes.Count)
                        throw new AssetFormatException(path, $"skins[{idx}].inverseBindMatrices 数量 {ibms.Length} 与 joints 数量 {jointNodes.Count} 不符");
                }
                else
                {
                    ibms = Enumerable.Repeat(Matrix4x4.Identity, jointNodes.Count).ToArray();
                }

                skins.Add(new ImportedSkin
                {
                    Name = name,
                    SkeletonRootNodeIndex = skelRoot,
                    JointNodeIndices = jointNodes.ToArray(),
                    InverseBindMatrices = ibms,
                });
                idx++;
            }
            return skins;
        }

        private static List<ImportedAnimationClip> ParseAnimations(
            JsonElement root,
            List<ImportedNode> nodes,
            List<byte[]> buffers,
            List<BufferViewDef> bufferViews,
            List<AccessorDef> accessors,
            string path)
        {
            var clips = new List<ImportedAnimationClip>();
            if (!root.TryGetProperty("animations", out var arr) || arr.ValueKind != JsonValueKind.Array)
                return clips;

            int clipIdx = 0;
            foreach (var animEl in arr.EnumerateArray())
            {
                string name = ReadOptionalString(animEl, "name", $"Clip_{clipIdx}");
                if (string.IsNullOrWhiteSpace(name)) name = $"Clip_{clipIdx}";

                var samplers = new List<(int Input, int Output, AnimationInterpolation Interp)>();
                if (animEl.TryGetProperty("samplers", out var sampArr) && sampArr.ValueKind == JsonValueKind.Array)
                {
                    int si = 0;
                    foreach (var sEl in sampArr.EnumerateArray())
                    {
                        int inp = ReadRequiredInt(sEl, "input", path, $"animations[{clipIdx}].samplers[{si}]");
                        int outp = ReadRequiredInt(sEl, "output", path, $"animations[{clipIdx}].samplers[{si}]");
                        string interpStr = ReadOptionalString(sEl, "interpolation", "LINEAR");
                        var interp = interpStr.ToUpperInvariant() switch
                        {
                            "STEP" => AnimationInterpolation.Step,
                            "CUBICSPLINE" => AnimationInterpolation.CubicSpline,
                            "LINEAR" => AnimationInterpolation.Linear,
                            _ => throw new AssetFormatException(path, $"animations[{clipIdx}].samplers[{si}] 不支持的插值模式 '{interpStr}'"),
                        };
                        samplers.Add((inp, outp, interp));
                        si++;
                    }
                }

                var channels = new List<ImportedAnimationChannel>();
                float maxTime = 0f;
                if (animEl.TryGetProperty("channels", out var chArr) && chArr.ValueKind == JsonValueKind.Array)
                {
                    int ci = 0;
                    foreach (var cEl in chArr.EnumerateArray())
                    {
                        int samplerIdx = ReadRequiredInt(cEl, "sampler", path, $"animations[{clipIdx}].channels[{ci}]");
                        if (samplerIdx < 0 || samplerIdx >= samplers.Count)
                            throw new AssetFormatException(path, $"animations[{clipIdx}].channels[{ci}].sampler={samplerIdx} 越界");
                        if (!cEl.TryGetProperty("target", out var target) || target.ValueKind != JsonValueKind.Object)
                        {
                            ci++;
                            continue;
                        }
                        int targetNode = ReadOptionalInt(target, "node", -1);
                        string targetPath = ReadRequiredString(target, "path", path, $"animations[{clipIdx}].channels[{ci}].target");
                        if (targetNode < 0 || targetNode >= nodes.Count)
                        {
                            ci++;
                            continue;
                        }
                        if (targetPath != "translation" && targetPath != "rotation" && targetPath != "scale")
                        {
                            ci++;
                            continue; // e.g. morph weights skipped cleanly
                        }

                        var (inAcc, outAcc, interp) = samplers[samplerIdx];
                        float[] times = ReadScalarFloatAccessor(inAcc, buffers, bufferViews, accessors, path);
                        if (times.Length > 0 && times[times.Length - 1] > maxTime)
                            maxTime = times[times.Length - 1];

                        int expectedValues = interp == AnimationInterpolation.CubicSpline ? times.Length * 3 : times.Length;
                        if (targetPath == "rotation")
                        {
                            Vector4[] rawQ = ReadVec4Accessor(outAcc, buffers, bufferViews, accessors, path);
                            if (rawQ.Length != expectedValues)
                                throw new AssetFormatException(path, $"animations[{clipIdx}].channels[{ci}] 旋转值数量 {rawQ.Length} 与期望 {expectedValues} 不符");
                            var quats = new Quaternion[rawQ.Length];
                            for (int k = 0; k < rawQ.Length; ++k)
                            {
                                var q = new Quaternion(rawQ[k].X, rawQ[k].Y, rawQ[k].Z, rawQ[k].W);
                                // CubicSpline tangents (index % 3 != 1) must NOT be normalized!
                                bool isTangent = interp == AnimationInterpolation.CubicSpline && (k % 3 != 1);
                                quats[k] = isTangent ? q : NormalizeSafe(q);
                            }
                            channels.Add(new ImportedAnimationChannel
                            {
                                TargetNodeIndex = targetNode,
                                TargetJointName = nodes[targetNode].Name,
                                Path = targetPath,
                                Interpolation = interp,
                                Times = times,
                                QuatValues = quats,
                            });
                        }
                        else
                        {
                            Vector3[] vecs = ReadVec3Accessor(outAcc, buffers, bufferViews, accessors, path);
                            if (vecs.Length != expectedValues)
                                throw new AssetFormatException(path, $"animations[{clipIdx}].channels[{ci}] {targetPath} 值数量 {vecs.Length} 与期望 {expectedValues} 不符");
                            channels.Add(new ImportedAnimationChannel
                            {
                                TargetNodeIndex = targetNode,
                                TargetJointName = nodes[targetNode].Name,
                                Path = targetPath,
                                Interpolation = interp,
                                Times = times,
                                Vec3Values = vecs,
                            });
                        }
                        ci++;
                    }
                }

                clips.Add(new ImportedAnimationClip
                {
                    Name = name,
                    Duration = maxTime,
                    Channels = channels,
                });
                clipIdx++;
            }
            return clips;
        }

        // ---- Accessor Decoding Helpers (bounds-checked + sparse support) ----

        private static AccessorDef GetAccessor(int index, List<AccessorDef> accessors, string path)
        {
            if (index < 0 || index >= accessors.Count)
                throw new AssetFormatException(path, $"accessor 索引 {index} 越界（共 {accessors.Count}）");
            return accessors[index];
        }

        private static float[] ReadAccessorAsFloats(
            int accIndex,
            int expectedComponents,
            List<byte[]> buffers,
            List<BufferViewDef> bufferViews,
            List<AccessorDef> accessors,
            string path)
        {
            var acc = GetAccessor(accIndex, accessors, path);
            int comps = TypeComponentCount(acc.Type, path, $"accessor[{accIndex}]");
            if (comps != expectedComponents)
                throw new AssetFormatException(path, $"accessor[{accIndex}] 类型 '{acc.Type}' 分量数 {comps} != 期望 {expectedComponents}");

            float[] result = new float[acc.Count * comps];
            int compBytes = ComponentByteSize(acc.ComponentType, path, $"accessor[{accIndex}]");
            int elemBytes = compBytes * comps;

            if (acc.BufferView >= 0)
            {
                var bv = bufferViews[acc.BufferView];
                byte[] buf = buffers[bv.Buffer];
                int stride = bv.ByteStride > 0 ? bv.ByteStride : elemBytes;
                int baseOff = bv.ByteOffset + acc.ByteOffset;
                for (int i = 0; i < acc.Count; ++i)
                {
                    int off = baseOff + i * stride;
                    for (int c = 0; c < comps; ++c)
                    {
                        result[i * comps + c] = ReadComponentAsFloat(buf, off + c * compBytes, acc.ComponentType, acc.Normalized, path);
                    }
                }
            }

            if (acc.SparseCount > 0 && acc.SparseIndices != null && acc.SparseValues != null)
            {
                var idxBv = bufferViews[acc.SparseIndices.BufferView];
                var valBv = bufferViews[acc.SparseValues.BufferView];
                int idxSize = ComponentByteSize(acc.SparseIndices.ComponentType, path, $"accessor[{accIndex}].sparse.indices");
                int idxBase = idxBv.ByteOffset + acc.SparseIndices.ByteOffset;
                int valBase = valBv.ByteOffset + acc.SparseValues.ByteOffset;
                if ((long)acc.SparseIndices.ByteOffset + (long)acc.SparseCount * idxSize > idxBv.ByteLength ||
                    (long)acc.SparseValues.ByteOffset + (long)acc.SparseCount * elemBytes > valBv.ByteLength)
                    throw new AssetFormatException(path, $"accessor[{accIndex}].sparse 读取越界");

                for (int s = 0; s < acc.SparseCount; ++s)
                {
                    uint target = ReadUnsignedIntComponent(buffers[idxBv.Buffer], idxBase + s * idxSize, acc.SparseIndices.ComponentType, path);
                    if (target >= (uint)acc.Count)
                        throw new AssetFormatException(path, $"accessor[{accIndex}].sparse 索引 {target} 越界");
                    int valOff = valBase + s * elemBytes;
                    for (int c = 0; c < comps; ++c)
                    {
                        result[(int)target * comps + c] = ReadComponentAsFloat(
                            buffers[valBv.Buffer], valOff + c * compBytes, acc.ComponentType, acc.Normalized, path);
                    }
                }
            }

            return result;
        }

        private static float[] ReadScalarFloatAccessor(int accIdx, List<byte[]> b, List<BufferViewDef> bv, List<AccessorDef> a, string p) =>
            ReadAccessorAsFloats(accIdx, 1, b, bv, a, p);

        private static Vector2[] ReadVec2Accessor(int accIdx, List<byte[]> b, List<BufferViewDef> bv, List<AccessorDef> a, string p)
        {
            float[] f = ReadAccessorAsFloats(accIdx, 2, b, bv, a, p);
            var res = new Vector2[f.Length / 2];
            for (int i = 0; i < res.Length; ++i) res[i] = new Vector2(f[i * 2], f[i * 2 + 1]);
            return res;
        }

        private static Vector3[] ReadVec3Accessor(int accIdx, List<byte[]> b, List<BufferViewDef> bv, List<AccessorDef> a, string p)
        {
            float[] f = ReadAccessorAsFloats(accIdx, 3, b, bv, a, p);
            var res = new Vector3[f.Length / 3];
            for (int i = 0; i < res.Length; ++i) res[i] = new Vector3(f[i * 3], f[i * 3 + 1], f[i * 3 + 2]);
            return res;
        }

        private static Vector4[] ReadVec4Accessor(int accIdx, List<byte[]> b, List<BufferViewDef> bv, List<AccessorDef> a, string p)
        {
            float[] f = ReadAccessorAsFloats(accIdx, 4, b, bv, a, p);
            var res = new Vector4[f.Length / 4];
            for (int i = 0; i < res.Length; ++i) res[i] = new Vector4(f[i * 4], f[i * 4 + 1], f[i * 4 + 2], f[i * 4 + 3]);
            return res;
        }

        private static Vector3[] ReadColor3Accessor(int accIdx, List<byte[]> b, List<BufferViewDef> bv, List<AccessorDef> a, string p)
        {
            var acc = GetAccessor(accIdx, a, p);
            if (acc.Type == "VEC4")
            {
                var v4 = ReadVec4Accessor(accIdx, b, bv, a, p);
                var res = new Vector3[v4.Length];
                for (int i = 0; i < v4.Length; ++i) res[i] = new Vector3(v4[i].X, v4[i].Y, v4[i].Z);
                return res;
            }
            return ReadVec3Accessor(accIdx, b, bv, a, p);
        }

        private static float[] ReadFloat4Accessor(int accIdx, List<byte[]> b, List<BufferViewDef> bv, List<AccessorDef> a, string p) =>
            ReadAccessorAsFloats(accIdx, 4, b, bv, a, p);

        private static ushort[] ReadUShort4Accessor(int accIdx, List<byte[]> b, List<BufferViewDef> bv, List<AccessorDef> a, string p)
        {
            var acc = GetAccessor(accIdx, a, p);
            if (acc.Type != "VEC4")
                throw new AssetFormatException(p, $"JOINTS_0 accessor[{accIdx}] 必须为 VEC4");
            var res = new ushort[acc.Count * 4];
            if (acc.BufferView < 0) return res;
            var view = bv[acc.BufferView];
            byte[] buf = b[view.Buffer];
            int compBytes = ComponentByteSize(acc.ComponentType, p, $"accessor[{accIdx}]");
            int stride = view.ByteStride > 0 ? view.ByteStride : compBytes * 4;
            int baseOff = view.ByteOffset + acc.ByteOffset;
            for (int i = 0; i < acc.Count; ++i)
            {
                int off = baseOff + i * stride;
                for (int c = 0; c < 4; ++c)
                {
                    uint val = ReadUnsignedIntComponent(buf, off + c * compBytes, acc.ComponentType, p);
                    if (val > ushort.MaxValue)
                        throw new AssetFormatException(p, $"JOINTS_0 关节索引 {val} 超出 ushort 范围");
                    res[i * 4 + c] = (ushort)val;
                }
            }
            return res;
        }

        private static uint[] ReadIndexAccessor(int accIdx, List<byte[]> b, List<BufferViewDef> bv, List<AccessorDef> a, string p)
        {
            var acc = GetAccessor(accIdx, a, p);
            if (acc.Type != "SCALAR")
                throw new AssetFormatException(p, $"indices accessor[{accIdx}] 必须为 SCALAR");
            var res = new uint[acc.Count];
            if (acc.BufferView < 0) return res;
            var view = bv[acc.BufferView];
            byte[] buf = b[view.Buffer];
            int compBytes = ComponentByteSize(acc.ComponentType, p, $"accessor[{accIdx}]");
            int stride = view.ByteStride > 0 ? view.ByteStride : compBytes;
            int baseOff = view.ByteOffset + acc.ByteOffset;
            for (int i = 0; i < acc.Count; ++i)
                res[i] = ReadUnsignedIntComponent(buf, baseOff + i * stride, acc.ComponentType, p);
            return res;
        }

        private static Matrix4x4[] ReadMat4Accessor(int accIdx, List<byte[]> b, List<BufferViewDef> bv, List<AccessorDef> a, string p)
        {
            float[] f = ReadAccessorAsFloats(accIdx, 16, b, bv, a, p);
            var res = new Matrix4x4[f.Length / 16];
            for (int i = 0; i < res.Length; ++i)
            {
                int o = i * 16;
                // glTF column-major 16 floats sequentially == System.Numerics row-vector Matrix4x4.
                res[i] = new Matrix4x4(
                    f[o + 0], f[o + 1], f[o + 2], f[o + 3],
                    f[o + 4], f[o + 5], f[o + 6], f[o + 7],
                    f[o + 8], f[o + 9], f[o + 10], f[o + 11],
                    f[o + 12], f[o + 13], f[o + 14], f[o + 15]);
            }
            return res;
        }

        private static float ReadComponentAsFloat(byte[] buf, int offset, int componentType, bool normalized, string path)
        {
            ReadOnlySpan<byte> span = buf.AsSpan(offset);
            float val = componentType switch
            {
                5120 => normalized ? MathF.Max((sbyte)span[0] / 127f, -1f) : (sbyte)span[0],
                5121 => normalized ? span[0] / 255f : span[0],
                5122 => normalized ? MathF.Max(BinaryPrimitives.ReadInt16LittleEndian(span) / 32767f, -1f) : BinaryPrimitives.ReadInt16LittleEndian(span),
                5123 => normalized ? BinaryPrimitives.ReadUInt16LittleEndian(span) / 65535f : BinaryPrimitives.ReadUInt16LittleEndian(span),
                5125 => BinaryPrimitives.ReadUInt32LittleEndian(span),
                5126 => BinaryPrimitives.ReadSingleLittleEndian(span),
                _ => throw new AssetFormatException(path, $"不支持的 glTF componentType: {componentType}"),
            };
            if (!float.IsFinite(val))
                throw new AssetFormatException(path, "glTF accessor 包含 NaN/Infinity 数值");
            return val;
        }

        private static uint ReadUnsignedIntComponent(byte[] buf, int offset, int componentType, string path)
        {
            ReadOnlySpan<byte> span = buf.AsSpan(offset);
            return componentType switch
            {
                5121 => span[0],
                5123 => BinaryPrimitives.ReadUInt16LittleEndian(span),
                5125 => BinaryPrimitives.ReadUInt32LittleEndian(span),
                _ => throw new AssetFormatException(path, $"无符号索引不支持 componentType={componentType}"),
            };
        }

        private static int ComponentByteSize(int componentType, string path, string label) => componentType switch
        {
            5120 or 5121 => 1,
            5122 or 5123 => 2,
            5125 or 5126 => 4,
            _ => throw new AssetFormatException(path, $"{label} 不支持的 componentType={componentType}"),
        };

        private static int TypeComponentCount(string type, string path, string label) => type switch
        {
            "SCALAR" => 1,
            "VEC2" => 2,
            "VEC3" => 3,
            "VEC4" => 4,
            "MAT2" => 4,
            "MAT3" => 9,
            "MAT4" => 16,
            _ => throw new AssetFormatException(path, $"{label} 不支持的 accessor type='{type}'"),
        };

        private static Quaternion NormalizeSafe(Quaternion q)
        {
            float lenSq = q.LengthSquared();
            if (!float.IsFinite(lenSq) || lenSq < 1e-12f) return Quaternion.Identity;
            return Quaternion.Normalize(q);
        }

        private static int ReadRequiredInt(JsonElement obj, string prop, string path, string label)
        {
            if (!obj.TryGetProperty(prop, out var el) || el.ValueKind != JsonValueKind.Number || !el.TryGetInt32(out int v))
                throw new AssetFormatException(path, $"{label} 缺少整数属性 '{prop}'");
            return v;
        }

        private static int ReadOptionalInt(JsonElement obj, string prop, int fallback) =>
            obj.TryGetProperty(prop, out var el) && el.ValueKind == JsonValueKind.Number && el.TryGetInt32(out int v)
                ? v : fallback;

        private static float ReadOptionalFloat(JsonElement obj, string prop, float fallback) =>
            obj.TryGetProperty(prop, out var el) && el.ValueKind == JsonValueKind.Number && el.TryGetSingle(out float v) && float.IsFinite(v)
                ? v : fallback;

        private static bool ReadOptionalBool(JsonElement obj, string prop, bool fallback) =>
            obj.TryGetProperty(prop, out var el) && (el.ValueKind == JsonValueKind.True || el.ValueKind == JsonValueKind.False)
                ? el.GetBoolean() : fallback;

        private static string ReadRequiredString(JsonElement obj, string prop, string path, string label)
        {
            if (!obj.TryGetProperty(prop, out var el) || el.ValueKind != JsonValueKind.String)
                throw new AssetFormatException(path, $"{label} 缺少字符串属性 '{prop}'");
            return el.GetString() ?? string.Empty;
        }

        private static string ReadOptionalString(JsonElement obj, string prop, string fallback) =>
            obj.TryGetProperty(prop, out var el) && el.ValueKind == JsonValueKind.String
                ? (el.GetString() ?? fallback) : fallback;

        private static float[] ReadFloatArray(JsonElement arr, int count, string path, string label)
        {
            var res = new float[count];
            int i = 0;
            foreach (var item in arr.EnumerateArray())
            {
                if (i >= count) break;
                if (item.ValueKind != JsonValueKind.Number || !item.TryGetSingle(out float v) || !float.IsFinite(v))
                    throw new AssetFormatException(path, $"{label}[{i}] 不是有限浮点数");
                res[i++] = v;
            }
            if (i != count)
                throw new AssetFormatException(path, $"{label} 长度 {i} != 期望 {count}");
            return res;
        }
    }
}
