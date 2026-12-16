using System;
using System.Runtime.InteropServices;
using Scripting.Generated.Bindings;
using Scripting.Generated.Graph;
using Scripting.Managed;
using Gfx = Scripting.Generated.Bindings.GraphicsBackend;

namespace Gallery;

public sealed class TriangleExample : IViewportPipeline
{
    public bool Render(ViewportFrame frame)
    {
        float unit = Math.Min(frame.Width, frame.Height);
        float x = unit / frame.Width, y = unit / frame.Height;
        float[] vertices = {
            // Position          Linear RGB
            -.85f*x, -.68f*y,    .02f, .92f, .82f,
                0,    .80f*y,   1.00f, .30f, .42f,
             .85f*x, -.68f*y,    .35f, .23f, 1.00f
        };
        var layout = new VertexInputsDescriptor { stride = 20, attributes = new[] {
            new VertexAttribute { semanticName = "POSITION", format = VertexInputFormat.eR32G32_SFloat },
            new VertexAttribute { semanticName = "COLOR", format = VertexInputFormat.eR32G32B32_SFloat, offset = 8 }
        } };

        var buffer = Gfx.BufferHandle.FromName("vertices");
        frame.Graph.AllocBuffer(buffer, new Gfx.GPUBufferDescriptor { count = 3, stride = 20 })
            .ScheduleData(buffer, MemoryMarshal.AsBytes(vertices.AsSpan()).ToArray(), 0, true);
        var draw = DrawCall.New().SetVertexBuffer("mesh", buffer).Draw(3);
        var batch = DrawCallBatch.New().VertexStream("mesh", layout).DrawCall(draw);
        var clear = AttachmentConfig.Clear(GraphicsClearValue.ClearColor(.04f, .07f, .13f, 1));
        frame.Graph.Rast(RenderPass.New(frame.Color, clear)
            .SetShaderInfo(new ShaderInfo { path = "Shaders/Triangle" }).Batch(batch));
        return true;
    }

    public void Dispose() { }
}
