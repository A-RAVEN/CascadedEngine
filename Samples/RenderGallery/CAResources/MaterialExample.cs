using System.Numerics;
using System;
using System.Runtime.InteropServices;
using Scripting.Generated.Bindings;
using Scripting.Generated.Graph;
using Scripting.Managed;
using Gfx = Scripting.Generated.Bindings.GraphicsBackend;

namespace Gallery;

public sealed class MaterialExample : IViewportPipeline
{
    private static readonly float[] Quad = { -1,-1, -1,1, 1,1,  -1,-1, 1,1, 1,-1 };

    public bool Render(ViewportFrame frame)
    {
        var layout = new VertexInputsDescriptor { stride = 8, attributes = new[] {
            new VertexAttribute { semanticName = "POSITION", format = VertexInputFormat.eR32G32_SFloat }
        } };
        var mesh = Gfx.BufferHandle.FromName("quad");
        frame.Graph.AllocBuffer(mesh, new Gfx.GPUBufferDescriptor { count = 6, stride = 8 })
            .ScheduleData(mesh, MemoryMarshal.AsBytes(Quad.AsSpan()).ToArray(), 0, true);

        var draw = DrawCall.New().SetVertexBuffer("mesh", mesh).Draw(6);
        using var matte = Surface(frame, "matte", -1, new Vector4(1, .30f, .10f, 0));
        using var gloss = Surface(frame, "gloss", 1, new Vector4(.05f, .74f, .99f, 1));
        const string name = Shaders.Material.SurfaceResources.Name;
        var clear = AttachmentConfig.Clear(GraphicsClearValue.ClearColor(.04f, .07f, .13f, 1));
        frame.Graph.Rast(RenderPass.New(frame.Color, clear)
            .SetShaderInfo(new ShaderInfo { path = "Shaders/Material" })
            .Batch(DrawCallBatch.New().VertexStream("mesh", layout).SetParam(name, matte).DrawCall(draw))
            .Batch(DrawCallBatch.New().VertexStream("mesh", layout).SetParam(name, gloss).DrawCall(draw)));
        return true;
    }

    private static Gfx.ShaderStruct Surface(ViewportFrame frame, string name, float side, Vector4 colorAndGloss)
    {
        float radius = Math.Min(.42f * frame.Width, .80f * frame.Height);
        var place = new Vector4(radius / frame.Width, radius / frame.Height, side * .48f, 0);
        var data = Shaders.Material.Surface.Create(colorAndGloss, place);
        var bytes = MemoryMarshal.AsBytes(MemoryMarshal.CreateReadOnlySpan(ref data, 1));
        var buffer = Gfx.BufferHandle.FromName(name);
        frame.Graph.AllocBuffer(buffer, new Gfx.GPUBufferDescriptor { count = 1, stride = (uint)bytes.Length })
            .ScheduleData(buffer, bytes.ToArray(), 0, true);
        return new Shaders.Material.SurfaceResources { Data = buffer }.Create(frame.Device, "Project");
    }

    public void Dispose() { }
}
