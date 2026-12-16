using System;
using System.Numerics;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Gfx = Scripting.Generated.Bindings.GraphicsBackend;
using ShaderTypes = Scripting.Generated.Bindings.Shadercompilerslang;

namespace Checks;

internal static class Program
{
    private static readonly Matrix4x4 CpuMatrix = new(
         1,  2,  3,  4,
         5,  6,  7,  8,
         9, 10, 11, 12,
        13, 14, 15, 17);

    private static readonly float[] RowStorage =
        [1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15, 4, 8, 12, 17];
    private static readonly float[] ColumnStorage =
        [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 17];

    private static void Main()
    {
        Mesh3D();
        CompatibleProbe();
        Bindings();
        LayoutValidation();
        Console.WriteLine("PASS shader parameter storage, matrices, fixed arrays, nested values and resource signatures");
    }

    private static void Mesh3D()
    {
        Size<SceneColor.CameraData>(64, SceneColor.CameraData.Stride);
        Size<SceneColor.SceneObject>(80, SceneColor.SceneObject.Stride);
        Offset<SceneColor.CameraData>(nameof(SceneColor.CameraData.ViewProjMatrix), 0);
        Offset<SceneColor.SceneObject>(nameof(SceneColor.SceneObject.Model), 0);
        Offset<SceneColor.SceneObject>(nameof(SceneColor.SceneObject.Tint), 64);

        var camera = SceneColor.CameraData.Create(CpuMatrix);
        var tint = new Vector4(.25f, .5f, .75f, 1);
        var instance = SceneColor.SceneObject.Create(CpuMatrix, tint);
        Check(camera.ViewProjMatrix == Matrix4x4.Transpose(CpuMatrix) && instance.Model == camera.ViewProjMatrix,
            "row storage did not transpose the CPU matrix once");
        CheckFloats(camera, 0, RowStorage);
        CheckFloats(instance, 0, RowStorage);
        CheckFloats(instance, 64, [.25f, .5f, .75f, 1]);
    }

    private static void CompatibleProbe()
    {
        Size<Compatible.ProbeData>(128, Compatible.ProbeData.Stride);
        Size<Compatible.ProbeNested>(80, Compatible.ProbeNested.Stride);
        Offset<Compatible.ProbeData>(nameof(Compatible.ProbeData.Samples), 0);
        Offset<Compatible.ProbeData>(nameof(Compatible.ProbeData.Nested), 48);
        Offset<Compatible.ProbeNested>(nameof(Compatible.ProbeNested.Basis), 0);
        Offset<Compatible.ProbeNested>(nameof(Compatible.ProbeNested.Tint), 64);

        Compatible.ProbeData probe = default;
        probe.Samples[0].Value = new Vector4(1, 2, 3, 4);
        probe.Samples[1].Value = new Vector4(5, 6, 7, 8);
        probe.Samples[2].Value = new Vector4(9, 10, 11, 12);
        probe.Nested = Compatible.ProbeNested.Create(CpuMatrix, new Vector4(-1, -2, -3, -4));
        Check(probe.Nested.Basis == CpuMatrix, "column storage transposed the CPU matrix");
        CheckFloats(probe, 0, [1, 2, 3, 4]);
        CheckFloats(probe, 16, [5, 6, 7, 8]);
        CheckFloats(probe, 32, [9, 10, 11, 12]);
        CheckFloats(probe, 48, ColumnStorage);
        CheckFloats(probe, 112, [-1, -2, -3, -4]);
    }

    private static void Bindings()
    {
        Check(SceneColor.SceneParameters.Name == "sceneParams" && SceneColor.SceneParameters.TypeName == "SceneParameters",
            "scene block identifiers changed");
        Check(Compatible.ProbeParameters.Name == "probe" && Compatible.ProbeParameters.TypeName == "ProbeParameters",
            "probe block identifiers changed");
        var firstReference = new Scripting.Managed.ShaderReference("first-library", SceneColor.SceneParameters.TypeName);
        var secondReference = new Scripting.Managed.ShaderReference("second-library", SceneColor.SceneParameters.TypeName);
        Check(firstReference.ToString() == "first-library::SceneParameters" &&
            secondReference.ToString() == "second-library::SceneParameters", "resource types did not retain library qualification");

        Gfx.BufferHandle buffer = Gfx.BufferHandle.FromName("test buffer");
        Gfx.GPUTexture texture = null!;
        Gfx.TextureSamplerDescriptor sampler = default;
        var scene = new SceneColor.SceneParameters { Camera = buffer, ObjectData = buffer };
        var probe = new Compatible.ProbeParameters { Objects = buffer, Albedo = texture, LinearSampler = sampler };
        // Bind to the real API signature without creating a device in the CPU layout test.
        Func<Gfx.CRenderBackend, string, Gfx.ShaderStruct> sceneCreate = scene.Create;
        Func<Gfx.CRenderBackend, string, Gfx.ShaderStruct> probeCreate = probe.Create;
        Check(sceneCreate.Method.Name == "Create" && probeCreate.Method.Name == "Create", "missing resource factory");
        Required<SceneColor.SceneParameters>("Camera", typeof(Gfx.BufferHandle));
        Required<SceneColor.SceneParameters>("ObjectData", typeof(Gfx.BufferHandle));
        Required<Compatible.ProbeParameters>("Objects", typeof(Gfx.BufferHandle));
        Required<Compatible.ProbeParameters>("Albedo", typeof(Gfx.GPUTexture));
        Required<Compatible.ProbeParameters>("LinearSampler", typeof(Gfx.TextureSamplerDescriptor));

        const BindingFlags nested = BindingFlags.Public | BindingFlags.NonPublic;
        Check(typeof(SceneColor).GetNestedType("VertexInput", nested) == null &&
            typeof(SceneColor).GetNestedType("ColoredVertex", nested) == null, "stage interfaces escaped into parameter declarations");
    }

    private static void LayoutValidation()
    {
        var type = new Scripting.Managed.ShaderReference("Package", "CustomParameters");
        const ulong key = SceneColor.SceneParameters.LayoutKey;
        SceneColor.SceneParameters.ValidateLayout(type, key);
        foreach (var actual in new[] { 0UL, key ^ 1UL })
        {
            try
            {
                SceneColor.SceneParameters.ValidateLayout(type, actual);
                throw new Exception("Invalid layout accepted");
            }
            catch (InvalidOperationException error)
            {
                Check(error.Message.Contains("Package::CustomParameters") &&
                      error.Message.Contains(actual == 0 ? "Reimport" : "Regenerate") &&
                      error.Message.Contains($"{key:x16}") && error.Message.Contains($"{actual:x16}"),
                      "Incomplete shader layout diagnostic");
            }
        }

        // Exercise the generated codec using a non-trivial high bit, regardless of the fixture hash.
        var data = new ShaderTypes.ShaderStructData
        {
            m_StructUniforms = new ShaderTypes.ShaderStructUniforms(),
            m_ParameterLayoutKey = 0xfedcba9876543210UL
        };
        var codec = data.GetType().Assembly.GetType(data.GetType().FullName + "Codec", throwOnError: true)!;
        var encoded = (byte[])codec.GetMethod("Serialize")!.Invoke(null, [data])!;
        var decoded = (ShaderTypes.ShaderStructData)codec.GetMethod("Deserialize")!.Invoke(null, [encoded])!;
        Check(data.m_ParameterLayoutKey == decoded.m_ParameterLayoutKey, "64-bit binding codec lost layout key bits");
    }

    private static void Required<T>(string name, Type type)
    {
        var property = typeof(T).GetProperty(name);
        Check(property?.PropertyType == type && property.IsDefined(typeof(RequiredMemberAttribute), inherit: false),
            $"{typeof(T).Name}.{name} did not preserve the required resource type");
    }

    private static void Size<T>(int bytes, int stride) where T : unmanaged =>
        Check(Unsafe.SizeOf<T>() == bytes && stride == bytes, $"wrong size or stride for {typeof(T).Name}");

    private static void Offset<T>(string field, int bytes) where T : unmanaged =>
        Check(Marshal.OffsetOf<T>(field).ToInt64() == bytes, $"wrong offset for {typeof(T).Name}.{field}");

    private static void CheckFloats<T>(T value, int offset, ReadOnlySpan<float> expected) where T : unmanaged
    {
        var bytes = MemoryMarshal.AsBytes(MemoryMarshal.CreateReadOnlySpan(ref value, 1));
        var actual = MemoryMarshal.Cast<byte, float>(bytes.Slice(offset, expected.Length * sizeof(float)));
        Check(actual.SequenceEqual(expected), $"unexpected packed values at {typeof(T).Name}+{offset}");
    }

    private static void Check(bool ok, string detail)
    {
        if (!ok) throw new InvalidOperationException(detail);
    }
}
