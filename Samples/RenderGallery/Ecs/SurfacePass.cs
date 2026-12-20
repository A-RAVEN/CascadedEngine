using System;
using System.Collections.Generic;
using System.Numerics;
using System.Runtime.InteropServices;
using Scripting.Generated.Bindings;
using Scripting.Generated.Graph;
using Scripting.Managed;
using Gfx = Scripting.Generated.Bindings.GraphicsBackend;

namespace Gallery;

internal static class SurfacePass
{
    private static readonly float[] Quad = { -1,-1, -1,1, 1,1, -1,-1, 1,1, 1,-1 };

    internal static void Record(ViewportFrame frame, SurfaceList surfaces)
    {
        var mesh = Gfx.BufferHandle.FromName("quad");
        frame.Graph.AllocBuffer(mesh, new Gfx.GPUBufferDescriptor { count = 6, stride = 8 })
            .ScheduleData(mesh, MemoryMarshal.AsBytes(Quad.AsSpan()), 0);
        var layout = new VertexInputsDescriptor { stride = 8, attributes = new[] {
            new VertexAttribute { semanticName = "POSITION", format = VertexInputFormat.eR32G32_SFloat }
        } };
        var draw = DrawCall.New().SetVertexBuffer("mesh", mesh).Draw(6);
        var clear = AttachmentConfig.Clear(GraphicsClearValue.ClearColor(.04f, .07f, .13f, 1));
        var pass = RenderPass.New(frame.Color, clear).SetShaderInfo(new ShaderInfo { path = "Shaders/Material" });
        var parameters = new List<Gfx.ShaderStruct>(surfaces.Draws.Count);
        try
        {
            float extent = .20f * Math.Min(frame.Width, frame.Height);
            foreach (var item in surfaces.Draws)
            {
                var place = new Vector4(extent / frame.Width, extent / frame.Height, item.Position.X, item.Position.Y);
                var data = Shaders.Material.Surface.Create(new Vector4(item.Color, 0), place);
                var bytes = MemoryMarshal.AsBytes(MemoryMarshal.CreateReadOnlySpan(ref data, 1));
                var buffer = Gfx.BufferHandle.FromName($"surface-{item.Key}");
                frame.Graph.AllocBuffer(buffer, new Gfx.GPUBufferDescriptor { count = 1, stride = (uint)bytes.Length })
                    .ScheduleData(buffer, bytes, 0);
                var block = new Shaders.Material.SurfaceResources { Data = buffer }.Create(frame.Device, "Project");
                parameters.Add(block);
                pass.Batch(DrawCallBatch.New().VertexStream("mesh", layout)
                    .SetParam(Shaders.Material.SurfaceResources.Name, block).DrawCall(draw));
            }
            frame.Graph.Rast(pass);
        }
        finally
        {
            foreach (var block in parameters) block.Dispose();
        }
    }
}
