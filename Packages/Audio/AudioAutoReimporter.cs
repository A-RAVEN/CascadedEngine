using System;
using System.Collections.Generic;
using System.Threading;
using Scripting.Managed.Assets;

namespace Cascaded.Audio;

/// <summary>
/// 音频可选包自动重导入器（.wav/.ogg/.mp3/.flac + 可选 .meta → .aud）。
/// 通过公开 AssetTypeCapabilities.RegisterReimporter 契约接入编辑器，零反向依赖。
/// </summary>
public sealed class AudioAutoReimporter : ISourceAssetReimporter
{
    public const string Id = "audio.caau";
    private static readonly AudioAutoReimporter Shared = new();

    public string ImporterId => Id;
    public IReadOnlyList<string> SourceExtensions { get; } = new[] { ".wav", ".ogg", ".mp3", ".flac" };
    public string ProductExtension => ".aud";

    public string GetProductRelativePath(string relativeSourcePath) =>
        AudioSourceImporter.MirrorAudPath(relativeSourcePath);

    public void Import(AssetReimportContext context, CancellationToken ct)
    {
        ct.ThrowIfCancellationRequested();
        AudioSourceImporter.ImportFile(context.SourceRoot, context.AssetRoot, context.RelativeSourcePath);
    }

    public static void Register()
    {
        try
        {
            AssetTypeCapabilities.RegisterReimporter(Shared);
        }
        catch (ArgumentException)
        {
            // Idempotent when called multiple times in a non-staged test process.
        }
    }

    public static bool Unregister() => AssetTypeCapabilities.UnregisterReimporter(Id);
}
