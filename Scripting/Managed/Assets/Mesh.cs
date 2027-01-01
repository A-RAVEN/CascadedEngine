using System;
using System.Buffers.Binary;
using System.IO;
using System.Numerics;
using System.Text;
using Scripting.Generated.Bindings.ResourceManagement;

namespace Scripting.Managed.Assets
{
    [Flags]
    public enum MeshSubmeshSurfaceFlags : uint
    {
        None = 0,
        Opaque = 1u << 0,
        AlphaTest = 1u << 1,
        DoubleSided = 1u << 2,
        Blend = 1u << 3,
    }

    public readonly record struct MeshSubmesh(
        int FirstIndex,
        int IndexCount,
        int MaterialSlot,
        MeshSubmeshSurfaceFlags SurfaceFlags,
        float AlphaCutoff);

    public sealed record MeshMaterialSlot(
        string Name,
        Vector4 BaseColorFactor,
        float MetallicFactor,
        float RoughnessFactor,
        MeshSubmeshSurfaceFlags SurfaceFlags,
        float AlphaCutoff,
        string BaseColorTextureKey);

    /// <summary>
    /// C# 网格资源（CAMH v1/v2 向后兼容）：
    /// - v1（32B 固定头 + 24B/顶点 pos+color + uint32 索引）：静态 OBJ 网格零变化、100% 字节兼容；
    /// - v2（同 32B 头部 formatVersion=2 + v1 兼容段 + 扩展段）：追加光追友好分离 PositionStream（12B/顶点）、
    ///   AttributeStream（36B/顶点：Normal float3 + UV0 float2 + Tangent float4）、SubmeshTable（含 Opaque/AlphaTest/
    ///   DoubleSided 标志）、可选 24B SkinStream（ushort4 Joints + float4 Weights，静态网格 0 字节）与只读材质槽表。
    /// </summary>
    public sealed class Mesh : ResourceBase
    {
        /// <summary>v1 格式版本（静态兼容默认输出）。</summary>
        public const int FormatVersion = 1;

        /// <summary>v2 格式版本（含分离位置流 / 属性流 / Submesh / 可选蒙皮流）。</summary>
        public const int FormatVersionV2 = 2;

        /// <summary>文件魔数 `CAMH`（网格）。</summary>
        public static readonly byte[] Magic = { (byte)'C', (byte)'A', (byte)'M', (byte)'H' };

        // CAMH v1 文件中的步长与字段偏移。
        public const uint VertexStride = 24;
        public const uint PositionOffset = 0;
        public const uint ColorOffset = 12;

        // CAMH v2 分离流步长（与 ANIM-02 SkinnedLit.slang 及光追 BLAS 对齐）。
        public const uint PositionStreamStride = 12;  // float3 position
        public const uint AttributeStreamStride = 36; // float3 normal + float2 uv0 + float4 tangent
        public const uint SkinStreamStride = 24;      // ushort4 joints (8B) + float4 weights (16B)

        /// <summary>固定头部字节数：魔数 4 + 版本 4 + 两个计数 8 + 两个长度 16。</summary>
        public const int HeaderSize = 32;

        [Flags]
        private enum V2SectionFlags : uint
        {
            None = 0,
            PositionStream = 1u << 0,
            AttributeStream = 1u << 1,
            SkinStream = 1u << 2,
            Submeshes = 1u << 3,
            MaterialSlots = 1u << 4,
        }

        /// <summary>顶点字节：每个顶点 = 位置 float3（偏移 0）+ 颜色 float3（偏移 12），共 24 字节。</summary>
        public byte[] VertexData = Array.Empty<byte>();

        /// <summary>索引字节：uint32 索引。</summary>
        public byte[] IndexData = Array.Empty<byte>();

        public int VertexCount;
        public int IndexCount;

        /// <summary>v2 分离位置流（12B/顶点 float3[]，面向光追 BLAS 与深度/阴影 Pass）。</summary>
        public byte[] PositionStream = Array.Empty<byte>();

        /// <summary>v2 属性流（36B/顶点：Normal float3 + UV0 float2 + Tangent float4）。</summary>
        public byte[] AttributeStream = Array.Empty<byte>();

        /// <summary>v2 可选蒙皮流（24B/顶点：ushort4 Joints + float4 Weights；静态网格为空数组 0 字节）。</summary>
        public byte[] SkinStream = Array.Empty<byte>();

        /// <summary>v2 Submesh 范围与表面标志（Opaque / AlphaTest / DoubleSided）。</summary>
        public MeshSubmesh[] Submeshes = Array.Empty<MeshSubmesh>();

        /// <summary>v2 只读材质槽元数据（供拖放实例化与 Extract 生成用户独立 .mat）。</summary>
        public MeshMaterialSlot[] MaterialSlots = Array.Empty<MeshMaterialSlot>();

        public bool HasPositionStream => PositionStream != null && PositionStream.Length > 0;
        public bool HasAttributeStream => AttributeStream != null && AttributeStream.Length > 0;
        public bool HasSkinning => SkinStream != null && SkinStream.Length > 0;
        public bool HasV2Extensions =>
            HasPositionStream ||
            HasAttributeStream ||
            HasSkinning ||
            (Submeshes != null && Submeshes.Length > 0) ||
            (MaterialSlots != null && MaterialSlots.Length > 0);

        /// <summary>解析结果（先解析、后经门面新建并填数据；见 design D6）。</summary>
        internal readonly struct Payload
        {
            public readonly int Version;
            public readonly int VertexCount;
            public readonly int IndexCount;
            public readonly byte[] VertexData;
            public readonly byte[] IndexData;
            public readonly byte[] PositionStream;
            public readonly byte[] AttributeStream;
            public readonly byte[] SkinStream;
            public readonly MeshSubmesh[] Submeshes;
            public readonly MeshMaterialSlot[] MaterialSlots;

            public Payload(
                int vertexCount,
                int indexCount,
                byte[] vertexData,
                byte[] indexData,
                int version = FormatVersion,
                byte[] positionStream = null,
                byte[] attributeStream = null,
                byte[] skinStream = null,
                MeshSubmesh[] submeshes = null,
                MeshMaterialSlot[] materialSlots = null)
            {
                Version = version;
                VertexCount = vertexCount;
                IndexCount = indexCount;
                VertexData = vertexData;
                IndexData = indexData;
                PositionStream = positionStream ?? Array.Empty<byte>();
                AttributeStream = attributeStream ?? Array.Empty<byte>();
                SkinStream = skinStream ?? Array.Empty<byte>();
                Submeshes = submeshes ?? Array.Empty<MeshSubmesh>();
                MaterialSlots = materialSlots ?? Array.Empty<MeshMaterialSlot>();
            }
        }

        private static uint[] ReadTriangleIndices(Payload mesh, string path)
        {
            if (mesh.IndexCount % 3 != 0)
                throw new AssetFormatException(path, $"Invalid triangle index count: {mesh.IndexCount}");

            var indices = new uint[mesh.IndexCount];
            for (int i = 0; i < mesh.IndexCount; ++i)
            {
                uint index = BinaryPrimitives.ReadUInt32LittleEndian(mesh.IndexData.AsSpan(i * sizeof(uint)));
                if (index >= mesh.VertexCount)
                    throw new AssetFormatException(path, $"Index {index} at {i} exceeds vertex range [0, {mesh.VertexCount})");
                indices[i] = index;
            }
            return indices;
        }

        internal static (float[] Vertices, uint[] Indices) ReadIndexed(Payload mesh, string path)
        {
            var indices = ReadTriangleIndices(mesh, path);
            var vertices = new float[mesh.VertexData.Length / sizeof(float)];
            for (int i = 0; i < vertices.Length; ++i)
                vertices[i] = BinaryPrimitives.ReadSingleLittleEndian(mesh.VertexData.AsSpan(i * sizeof(float)));
            return (vertices, indices);
        }

        internal static float[] ExpandTriangles(Payload mesh, string path)
        {
            if ((long)mesh.IndexCount * VertexStride > Array.MaxLength)
                throw new AssetFormatException(path, $"Invalid triangle index count: {mesh.IndexCount}");
            var indices = ReadTriangleIndices(mesh, path);
            const int floatsPerVertex = (int)VertexStride / sizeof(float);
            var vertices = new float[mesh.IndexCount * floatsPerVertex];
            for (int i = 0; i < indices.Length; ++i)
            {
                var source = mesh.VertexData.AsSpan((int)(indices[i] * VertexStride), (int)VertexStride);
                for (int field = 0; field < floatsPerVertex; ++field)
                    vertices[i * floatsPerVertex + field] = BinaryPrimitives.ReadSingleLittleEndian(source.Slice(field * sizeof(float)));
            }
            return vertices;
        }

        internal void ApplyPayload(Payload data)
        {
            VertexCount = data.VertexCount;
            IndexCount = data.IndexCount;
            VertexData = data.VertexData;
            IndexData = data.IndexData;
            PositionStream = data.PositionStream;
            AttributeStream = data.AttributeStream;
            SkinStream = data.SkinStream;
            Submeshes = data.Submeshes;
            MaterialSlots = data.MaterialSlots;
        }

        /// <summary>公开解析入口，供可选运行时包（如 Cascaded.Animation）读取 CAMH v1/v2 网格。</summary>
        public static Mesh ParseMesh(byte[] bytes, string sourcePath)
        {
            var payload = Parse(bytes, sourcePath);
            var mesh = new Mesh();
            mesh.ApplyPayload(payload);
            return mesh;
        }

        public override byte[] Serialize()
        {
            byte[] vertexData = VertexData ?? Array.Empty<byte>();
            byte[] indexData = IndexData ?? Array.Empty<byte>();
            if (!HasV2Extensions)
            {
                byte[] bytes = new byte[HeaderSize + vertexData.Length + indexData.Length];
                Magic.CopyTo(bytes, 0);
                BinaryPrimitives.WriteUInt32LittleEndian(bytes.AsSpan(4), (uint)FormatVersion);
                BinaryPrimitives.WriteInt32LittleEndian(bytes.AsSpan(8), VertexCount);
                BinaryPrimitives.WriteInt32LittleEndian(bytes.AsSpan(12), IndexCount);
                BinaryPrimitives.WriteUInt64LittleEndian(bytes.AsSpan(16), (ulong)vertexData.Length);
                BinaryPrimitives.WriteUInt64LittleEndian(bytes.AsSpan(24), (ulong)indexData.Length);
                vertexData.CopyTo(bytes, HeaderSize);
                indexData.CopyTo(bytes, HeaderSize + vertexData.Length);
                return bytes;
            }

            using var ms = new MemoryStream(HeaderSize + vertexData.Length + indexData.Length + 256);
            using var bw = new BinaryWriter(ms, Encoding.UTF8, leaveOpen: true);
            bw.Write(Magic);
            bw.Write((uint)FormatVersionV2);
            bw.Write(VertexCount);
            bw.Write(IndexCount);
            bw.Write((ulong)vertexData.Length);
            bw.Write((ulong)indexData.Length);
            bw.Write(vertexData);
            bw.Write(indexData);

            V2SectionFlags flags = V2SectionFlags.None;
            if (HasPositionStream) flags |= V2SectionFlags.PositionStream;
            if (HasAttributeStream) flags |= V2SectionFlags.AttributeStream;
            if (HasSkinning) flags |= V2SectionFlags.SkinStream;
            if (Submeshes != null && Submeshes.Length > 0) flags |= V2SectionFlags.Submeshes;
            if (MaterialSlots != null && MaterialSlots.Length > 0) flags |= V2SectionFlags.MaterialSlots;
            bw.Write((uint)flags);

            if ((flags & V2SectionFlags.PositionStream) != 0)
            {
                bw.Write((ulong)PositionStream.Length);
                bw.Write(PositionStream);
            }
            if ((flags & V2SectionFlags.AttributeStream) != 0)
            {
                bw.Write((ulong)AttributeStream.Length);
                bw.Write(AttributeStream);
            }
            if ((flags & V2SectionFlags.SkinStream) != 0)
            {
                bw.Write((ulong)SkinStream.Length);
                bw.Write(SkinStream);
            }
            if ((flags & V2SectionFlags.Submeshes) != 0)
            {
                bw.Write(Submeshes.Length);
                for (int i = 0; i < Submeshes.Length; ++i)
                {
                    var sm = Submeshes[i];
                    bw.Write(sm.FirstIndex);
                    bw.Write(sm.IndexCount);
                    bw.Write(sm.MaterialSlot);
                    bw.Write((uint)sm.SurfaceFlags);
                    bw.Write(sm.AlphaCutoff);
                }
            }
            if ((flags & V2SectionFlags.MaterialSlots) != 0)
            {
                bw.Write(MaterialSlots.Length);
                for (int i = 0; i < MaterialSlots.Length; ++i)
                {
                    var mat = MaterialSlots[i];
                    WriteUtf8String(bw, mat.Name ?? string.Empty);
                    bw.Write(mat.BaseColorFactor.X);
                    bw.Write(mat.BaseColorFactor.Y);
                    bw.Write(mat.BaseColorFactor.Z);
                    bw.Write(mat.BaseColorFactor.W);
                    bw.Write(mat.MetallicFactor);
                    bw.Write(mat.RoughnessFactor);
                    bw.Write((uint)mat.SurfaceFlags);
                    bw.Write(mat.AlphaCutoff);
                    WriteUtf8String(bw, mat.BaseColorTextureKey ?? string.Empty);
                }
            }
            bw.Flush();
            return ms.ToArray();
        }

        /// <summary>
        /// 解析一个网格文件（兼容 CAMH v1 与 v2）。魔数不符 / 版本非法 / 长度越界 / 计数与字节长度不一致都抛
        /// `AssetFormatException` 并点名路径与原因。
        /// </summary>
        internal static Payload Parse(byte[] bytes, string sourcePath)
        {
            if (bytes == null || bytes.Length < HeaderSize)
            {
                throw new AssetFormatException(sourcePath,
                    $"文件长度是 {(bytes == null ? 0 : bytes.Length)} 字节，不足网格固定头部 {HeaderSize} 字节");
            }
            for (int index = 0; index < Magic.Length; ++index)
            {
                if (bytes[index] != Magic[index])
                {
                    throw new AssetFormatException(sourcePath,
                        "魔数不是 CAMH（网格文件头不符）");
                }
            }
            uint version = BinaryPrimitives.ReadUInt32LittleEndian(bytes.AsSpan(4));
            if (version != (uint)FormatVersion && version != (uint)FormatVersionV2)
            {
                throw new AssetFormatException(sourcePath,
                    $"formatVersion 是 {version}，只支持 {FormatVersion} 或 {FormatVersionV2}");
            }
            int vertexCount = BinaryPrimitives.ReadInt32LittleEndian(bytes.AsSpan(8));
            int indexCount = BinaryPrimitives.ReadInt32LittleEndian(bytes.AsSpan(12));
            ulong vertexLength = BinaryPrimitives.ReadUInt64LittleEndian(bytes.AsSpan(16));
            ulong indexLength = BinaryPrimitives.ReadUInt64LittleEndian(bytes.AsSpan(24));
            if (vertexCount < 0 || indexCount < 0)
            {
                throw new AssetFormatException(sourcePath,
                    $"计数非法：顶点 {vertexCount}、索引 {indexCount}（不允许负数）");
            }
            ulong expectedVertexLength = (ulong)vertexCount * VertexStride;
            if (vertexLength != expectedVertexLength)
            {
                throw new AssetFormatException(sourcePath,
                    $"顶点字节长度 {vertexLength} 与 顶点数×步长 = {expectedVertexLength} 不符（步长 {VertexStride}）");
            }
            ulong expectedIndexLength = (ulong)indexCount * 4UL;
            if (indexLength != expectedIndexLength)
            {
                throw new AssetFormatException(sourcePath,
                    $"索引字节长度 {indexLength} 与 索引数×4 = {expectedIndexLength} 不符（uint32 索引）");
            }
            ulong remaining = (ulong)(bytes.Length - HeaderSize);
            ulong declared = vertexLength + indexLength;
            if (version == (uint)FormatVersion)
            {
                if (declared != remaining)
                {
                    throw new AssetFormatException(sourcePath,
                        $"两段载荷合计 {declared} 越界：文件剩余 {remaining} 字节");
                }
                byte[] v1Verts = new byte[(int)vertexLength];
                byte[] v1Indices = new byte[(int)indexLength];
                Array.Copy(bytes, HeaderSize, v1Verts, 0, v1Verts.Length);
                Array.Copy(bytes, HeaderSize + v1Verts.Length, v1Indices, 0, v1Indices.Length);
                return new Payload(vertexCount, indexCount, v1Verts, v1Indices, FormatVersion);
            }

            if (declared > remaining)
            {
                throw new AssetFormatException(sourcePath,
                    $"v2 基础载荷合计 {declared} 越界：文件剩余 {remaining} 字节");
            }

            byte[] vertexData = new byte[(int)vertexLength];
            byte[] indexData = new byte[(int)indexLength];
            Array.Copy(bytes, HeaderSize, vertexData, 0, vertexData.Length);
            Array.Copy(bytes, HeaderSize + vertexData.Length, indexData, 0, indexData.Length);

            int offset = HeaderSize + vertexData.Length + indexData.Length;
            ReadOnlySpan<byte> span = bytes;
            if (bytes.Length - offset < 4)
                throw new AssetFormatException(sourcePath, "CAMH v2 缺少扩展段标志");
            var flags = (V2SectionFlags)BinaryPrimitives.ReadUInt32LittleEndian(span.Slice(offset));
            offset += 4;
            const uint knownFlagMask = (uint)(V2SectionFlags.PositionStream | V2SectionFlags.AttributeStream |
                V2SectionFlags.SkinStream | V2SectionFlags.Submeshes | V2SectionFlags.MaterialSlots);
            if (((uint)flags & ~knownFlagMask) != 0)
                throw new AssetFormatException(sourcePath, $"CAMH v2 包含未知段标志：0x{(uint)flags:X}");

            byte[] posStream = Array.Empty<byte>();
            byte[] attrStream = Array.Empty<byte>();
            byte[] skinStream = Array.Empty<byte>();
            MeshSubmesh[] submeshes = Array.Empty<MeshSubmesh>();
            MeshMaterialSlot[] materialSlots = Array.Empty<MeshMaterialSlot>();

            if ((flags & V2SectionFlags.PositionStream) != 0)
            {
                posStream = ReadStreamBytes(span, ref offset, (ulong)vertexCount * PositionStreamStride, "PositionStream", sourcePath);
            }
            if ((flags & V2SectionFlags.AttributeStream) != 0)
            {
                attrStream = ReadStreamBytes(span, ref offset, (ulong)vertexCount * AttributeStreamStride, "AttributeStream", sourcePath);
            }
            if ((flags & V2SectionFlags.SkinStream) != 0)
            {
                skinStream = ReadStreamBytes(span, ref offset, (ulong)vertexCount * SkinStreamStride, "SkinStream", sourcePath);
            }
            if ((flags & V2SectionFlags.Submeshes) != 0)
            {
                int count = ReadInt32(span, ref offset, sourcePath);
                if (count < 0 || count > 65536 || (long)count * 20 > bytes.Length - offset)
                    throw new AssetFormatException(sourcePath, $"CAMH v2 Submesh 数量非法：{count}");
                submeshes = new MeshSubmesh[count];
                for (int i = 0; i < count; ++i)
                {
                    int first = ReadInt32(span, ref offset, sourcePath);
                    int idxCount = ReadInt32(span, ref offset, sourcePath);
                    int matSlot = ReadInt32(span, ref offset, sourcePath);
                    var surfFlags = (MeshSubmeshSurfaceFlags)ReadUInt32(span, ref offset, sourcePath);
                    float cutoff = ReadSingle(span, ref offset, sourcePath);
                    if (first < 0 || idxCount < 0 || (long)first + idxCount > indexCount)
                        throw new AssetFormatException(sourcePath, $"CAMH v2 Submesh[{i}] 索引范围 [{first}, {first + idxCount}) 越界（IndexCount={indexCount}）");
                    if (!float.IsFinite(cutoff))
                        throw new AssetFormatException(sourcePath, $"CAMH v2 Submesh[{i}] AlphaCutoff 非有限数");
                    submeshes[i] = new MeshSubmesh(first, idxCount, matSlot, surfFlags, cutoff);
                }
            }
            if ((flags & V2SectionFlags.MaterialSlots) != 0)
            {
                int count = ReadInt32(span, ref offset, sourcePath);
                if (count < 0 || count > 4096)
                    throw new AssetFormatException(sourcePath, $"CAMH v2 MaterialSlots 数量非法：{count}");
                materialSlots = new MeshMaterialSlot[count];
                for (int i = 0; i < count; ++i)
                {
                    string name = ReadUtf8String(span, ref offset, sourcePath);
                    float r = ReadSingle(span, ref offset, sourcePath);
                    float g = ReadSingle(span, ref offset, sourcePath);
                    float b = ReadSingle(span, ref offset, sourcePath);
                    float a = ReadSingle(span, ref offset, sourcePath);
                    float metallic = ReadSingle(span, ref offset, sourcePath);
                    float roughness = ReadSingle(span, ref offset, sourcePath);
                    var surfFlags = (MeshSubmeshSurfaceFlags)ReadUInt32(span, ref offset, sourcePath);
                    float cutoff = ReadSingle(span, ref offset, sourcePath);
                    string texKey = ReadUtf8String(span, ref offset, sourcePath);
                    materialSlots[i] = new MeshMaterialSlot(
                        name, new Vector4(r, g, b, a), metallic, roughness, surfFlags, cutoff, texKey);
                }
            }

            if (offset != bytes.Length)
                throw new AssetFormatException(sourcePath, $"CAMH v2 含多余尾部字节（已读 {offset}，总长 {bytes.Length}）");

            return new Payload(vertexCount, indexCount, vertexData, indexData, FormatVersionV2,
                posStream, attrStream, skinStream, submeshes, materialSlots);
        }

        private static byte[] ReadStreamBytes(ReadOnlySpan<byte> span, ref int offset, ulong expectedBytes, string name, string path)
        {
            if (span.Length - offset < 8)
                throw new AssetFormatException(path, $"CAMH v2 {name} 长度字段截断");
            ulong len = BinaryPrimitives.ReadUInt64LittleEndian(span.Slice(offset));
            offset += 8;
            if (len != expectedBytes)
                throw new AssetFormatException(path, $"CAMH v2 {name} 字节数 {len} 与期望 {expectedBytes} 不符");
            if (len > (ulong)(span.Length - offset))
                throw new AssetFormatException(path, $"CAMH v2 {name} 载荷越界");
            byte[] data = span.Slice(offset, (int)len).ToArray();
            offset += (int)len;
            return data;
        }

        private static void WriteUtf8String(BinaryWriter bw, string value)
        {
            byte[] utf8 = Encoding.UTF8.GetBytes(value ?? string.Empty);
            bw.Write(utf8.Length);
            bw.Write(utf8);
        }

        private static int ReadInt32(ReadOnlySpan<byte> span, ref int offset, string path)
        {
            if (span.Length - offset < 4) throw new AssetFormatException(path, "CAMH v2 意外截断");
            int v = BinaryPrimitives.ReadInt32LittleEndian(span.Slice(offset));
            offset += 4;
            return v;
        }

        private static uint ReadUInt32(ReadOnlySpan<byte> span, ref int offset, string path)
        {
            if (span.Length - offset < 4) throw new AssetFormatException(path, "CAMH v2 意外截断");
            uint v = BinaryPrimitives.ReadUInt32LittleEndian(span.Slice(offset));
            offset += 4;
            return v;
        }

        private static float ReadSingle(ReadOnlySpan<byte> span, ref int offset, string path)
        {
            if (span.Length - offset < 4) throw new AssetFormatException(path, "CAMH v2 意外截断");
            float v = BinaryPrimitives.ReadSingleLittleEndian(span.Slice(offset));
            offset += 4;
            return v;
        }

        private static string ReadUtf8String(ReadOnlySpan<byte> span, ref int offset, string path)
        {
            int len = ReadInt32(span, ref offset, path);
            if (len < 0 || len > span.Length - offset)
                throw new AssetFormatException(path, $"CAMH v2 字符串长度非法：{len}");
            string s = Encoding.UTF8.GetString(span.Slice(offset, len));
            offset += len;
            return s;
        }
    }
}
