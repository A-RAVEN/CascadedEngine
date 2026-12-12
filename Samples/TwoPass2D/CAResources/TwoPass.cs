using System;
using System.Numerics;
using System.Runtime.InteropServices;
using Scripting.Generated.Bindings;
using Scripting.Generated.Bindings.GraphicsBackend;
using Scripting.Managed;

public sealed class TwoPass : IViewportPipeline
{
    private readonly ScriptRenderBackend device = ScriptRenderBackend.Current;
    private ScriptRenderTarget intermediate;
    private ScriptShaderStruct source;
    private ScriptRenderGraph graph;
    private ScriptBuffer screen, indices;
    private static readonly float[] vertices = { -0.5f,-0.5f, 0,0.5f, 0.5f,-0.5f, -1,-1, -1,3, 3,-1 };

    public bool Render(ViewportFrame frame)
    {
        device.WaitIdle();
        graph?.Dispose();
        if (intermediate?.GetWidth() != frame.Width || intermediate.GetHeight() != frame.Height)
        {
            source?.Dispose();
            intermediate?.Dispose();
            intermediate = device.CreateCaptureTarget(frame.Width, frame.Height) ?? throw new Exception(device.GetLastError());
            source = device.CreateShaderStruct("Source") ?? throw new Exception(device.GetLastError());
            Check(source.SetTargetImage("image", intermediate), source.GetLastError);
        }
        graph = device.CreateGraph() ?? throw new Exception(device.GetLastError());
        const string stream = "xy";
        graph.SetVertexStream(stream, new VertexInputsDescriptor { stride = 8, attributes = new[] {
            new VertexAttribute { semanticName = "POSITION", format = VertexInputFormat.eR32G32_SFloat } } });
        var descriptor = new GPUBufferDescriptor { count = 3, stride = 8 };
        Check(graph.AddBuffer("sprite", descriptor, MemoryMarshal.AsBytes(vertices.AsSpan(0, 6)).ToArray()), graph.GetLastError);
        if (screen == null)
        {
            screen = device.CreateBuffer(descriptor, EBufferUsage.eVertexBuffer | EBufferUsage.eDataDst)
                ?? throw new Exception(device.GetLastError());
            indices = device.CreateBuffer(new GPUBufferDescriptor { count = 3, stride = 4 },
                EBufferUsage.eIndexBuffer | EBufferUsage.eDataDst) ?? throw new Exception(device.GetLastError());
            device.UploadBuffer(screen, MemoryMarshal.AsBytes(vertices.AsSpan(6)).ToArray());
            device.UploadBuffer(indices, MemoryMarshal.AsBytes(new uint[] {0, 1, 2}.AsSpan()).ToArray());
        }
        Check(graph.AddTrianglePass(intermediate, "Shaders/Fill", stream, "sprite", 3, 1, 0, 0, 1), graph.GetLastError);
        Check(graph.AddDraw(frame, "Shaders/Composite", stream, screen, null,
            EAttachmentLoadOp.eClear, EAttachmentStoreOp.eStore, Vector4.Zero, "source", source, indices), graph.GetLastError);
        Check(device.SubmitGraph(graph), device.GetLastError);
        return true;
    }

    private static void Check(int status, Func<string> error)
    {
        if (status != 0) throw new InvalidOperationException(error());
    }

    public void Dispose()
    {
        device.WaitIdle();
        graph?.Dispose();
        source?.Dispose();
        intermediate?.Dispose();
        screen?.Dispose();
        indices?.Dispose();
    }
}
