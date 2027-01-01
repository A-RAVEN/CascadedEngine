using System;
using System.Collections.Generic;
using System.IO;
using System.Threading;
using Scripting.Generated.Bindings;

namespace Scripting.Managed.Assets.Importers;

internal sealed class PngAutoReimporter : ISourceAssetReimporter
{
    public string ImporterId => "builtin.png-to-tex";
    public IReadOnlyList<string> SourceExtensions { get; } = new[] { ".png" };
    public string ProductExtension => ".tex";

    public string GetProductRelativePath(string relativeSourcePath) =>
        TextureImport.ProductKey(relativeSourcePath);

    public void Import(AssetReimportContext context, CancellationToken ct)
    {
        ct.ThrowIfCancellationRequested();
        byte[] sourceBytes = File.ReadAllBytes(context.SourceFullPath);
        ct.ThrowIfCancellationRequested();
        DecodedPng decoded = PngDecoder.Decode(sourceBytes, context.RelativeSourcePath);
        var texture = new Texture2D
        {
            Width = decoded.Width,
            Height = decoded.Height,
            Format = ETextureFormat.E_R8G8B8A8_UNORM,
            Pixels = decoded.Pixels,
        };
        byte[] productBytes = texture.Serialize();
        // Verify product round-trips cleanly before touching target file.
        _ = Texture2D.Parse(productBytes, context.RelativeProductPath);
        ct.ThrowIfCancellationRequested();
        string parent = Path.GetDirectoryName(context.ProductFullPath);
        if (!string.IsNullOrEmpty(parent))
            Directory.CreateDirectory(parent);
        AssetMeta.WriteBytesAtomic(context.ProductFullPath, productBytes);
    }
}

/// <summary>
/// OBJ 自动重导入器（ANIM-01 D1）：路由经由薄前端 ObjFormatParser → ImportedSceneIR →
/// ModelAssetCompiler.CompileSingleStaticCamhV1，保持既有 .obj 单产物路径与 CAMH v1 100% 回归一致。
/// </summary>
internal sealed class ObjAutoReimporter : ISourceAssetReimporter
{
    private static readonly ObjFormatParser Parser = new();

    public string ImporterId => "builtin.obj-to-mesh";
    public IReadOnlyList<string> SourceExtensions { get; } = new[] { ".obj" };
    public string ProductExtension => ".mesh";

    public string GetProductRelativePath(string relativeSourcePath) =>
        SourceImporterEnvironment.MirrorPath(relativeSourcePath, ".obj", ".mesh");

    public void Import(AssetReimportContext context, CancellationToken ct)
    {
        ct.ThrowIfCancellationRequested();
        ImportedSceneIR ir = Parser.Parse(context.SourceFullPath, ct);
        ct.ThrowIfCancellationRequested();
        Mesh mesh = ModelAssetCompiler.CompileSingleStaticCamhV1(ir, context.RelativeSourcePath);
        byte[] productBytes = mesh.Serialize();
        _ = Mesh.Parse(productBytes, context.RelativeProductPath);
        ct.ThrowIfCancellationRequested();
        string parent = Path.GetDirectoryName(context.ProductFullPath);
        if (!string.IsNullOrEmpty(parent))
            Directory.CreateDirectory(parent);
        AssetMeta.WriteBytesAtomic(context.ProductFullPath, productBytes);
    }
}
