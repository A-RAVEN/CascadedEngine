using System;
using System.IO;
using System.Runtime.InteropServices;
using Legacy = Cascaded.Samples.Mesh3D.Shaders.SceneColor;

internal static partial class Capture
{
    delegate void Writer<T>(ReadOnlySpan<T> records, Span<byte> destination) where T : unmanaged;

    static void Save<T>(string path, T[] records, int stride, Writer<T> write) where T : unmanaged
    {
        var bytes = new byte[13 + 2 * stride + 17];
        Array.Fill(bytes, (byte)0xa5);
        foreach (var delta in new[] { -1, 1 })
        {
            var invalid = bytes.AsSpan(13, 2 * stride + delta);
            try
            {
                write(records, invalid);
                throw new Exception("Incorrect destination size accepted");
            }
            catch (ArgumentException) { }
            if (Array.Exists(bytes, b => b != 0xa5))
                throw new Exception("Wrote on size error");
        }
        write([], Span<byte>.Empty);
        write(records, bytes.AsSpan(13, 2 * stride));
        File.WriteAllBytes(path, bytes);
    }

    static void SaveLegacy(string path, TestMesh.CameraData[] input)
    {
        var records = Array.ConvertAll(input, x => Legacy.CameraData.Create(x.ViewProjMatrix));
        File.WriteAllBytes(path, MemoryMarshal.AsBytes(records.AsSpan()).ToArray());
    }

    static void SaveLegacy(string path, TestMesh.SceneObject[] input)
    {
        var records = Array.ConvertAll(input, x => Legacy.SceneObject.Create(x.Model, x.Tint));
        File.WriteAllBytes(path, MemoryMarshal.AsBytes(records.AsSpan()).ToArray());
    }
}
