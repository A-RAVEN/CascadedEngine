using System;
using System.Numerics;
using Scripting.Managed.Assets;

namespace Cascaded.Rendering;

/// <summary>
/// Pure-data skinned forward PBR draw submission (RENDER-02 D1).
/// Packages/Rendering intentionally knows nothing about Cascaded.Animation: callers hand over
/// CPU skin matrices plus either a memory <see cref="Mesh"/> (procedural meshes) or a disk
/// <see cref="MeshKey"/> resolved from the scene content root. The existing 24B CAMH v2
/// <c>Mesh.SkinStream</c> (4 x ushort joints + float4 weights) is consumed as-is, with zero RHI
/// format changes and zero static reference to <c>Cascaded.Animation.dll</c>.
/// </summary>
public readonly record struct ForwardPbrSkinnedDraw(
    string MeshKey,
    Mesh Mesh,
    Matrix4x4 Model,
    AssetRef<PbrMaterial> Material,
    ReadOnlyMemory<Matrix4x4> CpuSkinMatrices);
