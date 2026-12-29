using System;
using System.Runtime.InteropServices;
using Scripting.Generated.Bindings;
using Scripting.Generated.Graph;
using Scripting.Managed;
using Gfx = Scripting.Generated.Bindings.GraphicsBackend;

public sealed class GameProject : IGameScript, IProjectRendering
{
    public void RegisterPipelines(RenderPipelines registrations)
    {
        registrations.RegisterGraph(ViewportPurpose.Preview, () => new Quad2DPipeline());
        registrations.RegisterGraph(ViewportPurpose.Game, () => new Quad2DPipeline());
    }

    public void OnEngineReady() { }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update) { }
}

internal sealed class Quad2DPipeline : IViewportPipeline
{
    // Two triangles forming a vibrant centered quad: x, y, r, g, b
    private static readonly float[] QuadVertices =
    {
        -0.55f, -0.55f,  0.18f, 0.80f, 0.94f,
         0.55f, -0.55f,  0.96f, 0.62f, 0.24f,
         0.55f,  0.55f,  0.34f, 0.88f, 0.56f,

        -0.55f, -0.55f,  0.18f, 0.80f, 0.94f,
         0.55f,  0.55f,  0.34f, 0.88f, 0.56f,
        -0.55f,  0.55f,  0.92f, 0.34f, 0.52f,
    };

    public bool Render(ViewportFrame frame)
    {
        var layout = new VertexInputsDescriptor
        {
            stride = 20,
            attributes = new[]
            {
                new VertexAttribute { semanticName = "POSITION", format = VertexInputFormat.eR32G32_SFloat, offset = 0 },
                new VertexAttribute { semanticName = "COLOR", format = VertexInputFormat.eR32G32B32_SFloat, offset = 8 },
            },
        };

        var vbuf = Gfx.BufferHandle.FromName("quad2d_vertices");
        frame.Graph
            .AllocBuffer(vbuf, new Gfx.GPUBufferDescriptor { count = 6, stride = 20 })
            .ScheduleData(vbuf, MemoryMarshal.AsBytes(QuadVertices.AsSpan()).ToArray(), 0, true);

        var clear = AttachmentConfig.Clear(GraphicsClearValue.ClearColor(0.09f, 0.14f, 0.20f, 1.0f));
        frame.Graph.Rast(RenderPass.New(frame.Color, clear)
            .SetShaderInfo(new ShaderInfo { path = "Shaders/Quad2D" })
            .Batch(DrawCallBatch.New()
                .VertexStream("quad", layout)
                .DrawCall(DrawCall.New().SetVertexBuffer("quad", vbuf).Draw(6))));
        return true;
    }

    public void Dispose() { }
}
