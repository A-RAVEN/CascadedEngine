using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.IO;
using System.Numerics;
using System.Threading;

namespace Scripting.Managed.Assets.Importers
{
    /// <summary>
    /// OBJ 薄格式前端（ANIM-01 D1）：仅解析源 .obj 几何为格式无关的 ImportedSceneIR，
    /// 不接触 CAAssets/、.meta、AssetArtifacts.json 或 CAMH 序列化。
    /// </summary>
    public sealed class ObjFormatParser : IModelFormatParser
    {
        public string FormatId => "obj";
        public IReadOnlyList<string> Extensions { get; } = new[] { ".obj" };

        public ImportedSceneIR Parse(string sourceFullPath, CancellationToken ct)
        {
            ct.ThrowIfCancellationRequested();
            if (string.IsNullOrWhiteSpace(sourceFullPath) || !File.Exists(sourceFullPath))
                throw new FileNotFoundException($"找不到 OBJ 源文件：{sourceFullPath}", sourceFullPath);

            byte[] bytes = File.ReadAllBytes(sourceFullPath);
            ct.ThrowIfCancellationRequested();
            string label = Path.GetFileName(sourceFullPath);
            ParsedObjMesh parsed = ObjParser.Parse(bytes, label);

            var positions = new Vector3[parsed.VertexCount];
            var colors = new Vector3[parsed.VertexCount];
            ReadOnlySpan<byte> vSpan = parsed.VertexData;
            int stride = (int)Mesh.VertexStride;
            for (int i = 0; i < parsed.VertexCount; ++i)
            {
                int b = i * stride;
                float px = BinaryPrimitives.ReadSingleLittleEndian(vSpan.Slice(b + (int)Mesh.PositionOffset));
                float py = BinaryPrimitives.ReadSingleLittleEndian(vSpan.Slice(b + (int)Mesh.PositionOffset + 4));
                float pz = BinaryPrimitives.ReadSingleLittleEndian(vSpan.Slice(b + (int)Mesh.PositionOffset + 8));
                float cx = BinaryPrimitives.ReadSingleLittleEndian(vSpan.Slice(b + (int)Mesh.ColorOffset));
                float cy = BinaryPrimitives.ReadSingleLittleEndian(vSpan.Slice(b + (int)Mesh.ColorOffset + 4));
                float cz = BinaryPrimitives.ReadSingleLittleEndian(vSpan.Slice(b + (int)Mesh.ColorOffset + 8));
                positions[i] = new Vector3(px, py, pz);
                colors[i] = new Vector3(cx, cy, cz);
            }

            var indices = new uint[parsed.IndexCount];
            ReadOnlySpan<byte> iSpan = parsed.IndexData;
            for (int i = 0; i < parsed.IndexCount; ++i)
                indices[i] = BinaryPrimitives.ReadUInt32LittleEndian(iSpan.Slice(i * 4));

            string stem = Path.GetFileNameWithoutExtension(sourceFullPath);
            var mesh = new ImportedMesh
            {
                Name = string.IsNullOrWhiteSpace(stem) ? "Mesh" : stem,
                Positions = positions,
                Colors = colors,
                Indices = indices,
                Submeshes = new[]
                {
                    new ImportedSubmesh
                    {
                        FirstIndex = 0,
                        IndexCount = indices.Length,
                        MaterialIndex = -1,
                        SurfaceFlags = MeshSubmeshSurfaceFlags.Opaque,
                        AlphaCutoff = 0.5f,
                    }
                },
            };

            return new ImportedSceneIR
            {
                FormatId = FormatId,
                CoordinateSystem = new SourceCoordinateSystem(SourceCoordinateHandedness.RightHandedYUp, 1.0f),
                Nodes = new[]
                {
                    new ImportedNode
                    {
                        Name = mesh.Name,
                        ParentIndex = -1,
                        MeshIndex = 0,
                    }
                },
                Meshes = new[] { mesh },
            };
        }
    }
}
