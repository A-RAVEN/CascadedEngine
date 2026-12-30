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

internal sealed class ObjAutoReimporter : ISourceAssetReimporter
{
    public string ImporterId => "builtin.obj-to-mesh";
    public IReadOnlyList<string> SourceExtensions { get; } = new[] { ".obj" };
    public string ProductExtension => ".mesh";

    public string GetProductRelativePath(string relativeSourcePath) =>
        SourceImporterEnvironment.MirrorPath(relativeSourcePath, ".obj", ".mesh");

    public void Import(AssetReimportContext context, CancellationToken ct)
    {
        ct.ThrowIfCancellationRequested();
        byte[] sourceBytes = File.ReadAllBytes(context.SourceFullPath);
        ct.ThrowIfCancellationRequested();
        ParsedObjMesh parsed = ObjParser.Parse(sourceBytes, context.RelativeSourcePath);
        var mesh = new Mesh
        {
            VertexData = parsed.VertexData,
            IndexData = parsed.IndexData,
            VertexCount = parsed.VertexCount,
            IndexCount = parsed.IndexCount,
        };
        byte[] productBytes = mesh.Serialize();
        _ = Mesh.Parse(productBytes, context.RelativeProductPath);
        ct.ThrowIfCancellationRequested();
        string parent = Path.GetDirectoryName(context.ProductFullPath);
        if (!string.IsNullOrEmpty(parent))
            Directory.CreateDirectory(parent);
        AssetMeta.WriteBytesAtomic(context.ProductFullPath, productBytes);
    }
}
