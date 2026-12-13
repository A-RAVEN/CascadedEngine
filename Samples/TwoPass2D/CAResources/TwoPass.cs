using System;
using System.Runtime.InteropServices;
using Scripting.Generated.Bindings;
using Scripting.Generated.Graph;
using Scripting.Managed;
using Gfx = Scripting.Generated.Bindings.GraphicsBackend;

public sealed class TwoPass : IViewportPipeline
{
    private Gfx.GPUTexture intermediate;
    private Gfx.GPUBuffer screen, indices;
    private static readonly float[] spriteVertices = { -.5f, -.5f, 0, .5f, .5f, -.5f };
    private static readonly float[] screenVertices = { -1, -1, -1, 3, 3, -1 };
    private static readonly uint[] screenIndices = { 0, 1, 2 };

    public bool Render(ViewportFrame frame)
    {
        var graph = frame.Graph;
        var device = frame.Device;
        var size = intermediate?.GetDescriptor();
        if (size?.width != frame.Width || size?.height != frame.Height)
        {
            var replacement = device.CreateGPUTexture(new Gfx.GPUTextureDescriptor {
                format = ETextureFormat.E_R8G8B8A8_UNORM, textureType = ETextureType.e2D,
                width = frame.Width, height = frame.Height, layers = 1, mipLevels = 1, samples = EMultiSampleCount.e1
            }, ETextureAccessType.eRT | ETextureAccessType.eSampled);
            intermediate?.Dispose();
            intermediate = replacement;
        }
        if (screen == null) UploadScreen(device);

        var layout = new VertexInputsDescriptor { stride = 8, attributes = new[] {
            new VertexAttribute { semanticName = "POSITION", format = VertexInputFormat.eR32G32_SFloat } } };
        var sprite = Gfx.BufferHandle.FromName("sprite");
        graph.AllocBuffer(sprite, new Gfx.GPUBufferDescriptor { count = 3, stride = 8 })
            .ScheduleData(sprite, MemoryMarshal.AsBytes(spriteVertices.AsSpan()).ToArray(), 0, true);

        // Draw the sprite into an intermediate texture.
        var red = AttachmentConfig.Clear(GraphicsClearValue.ClearColor(1, 0, 0, 1));
        graph.Rast(RenderPass.New(Gfx.ImageHandle.FromGPUTexture(intermediate), red)
            .SetShaderInfo(new ShaderInfo { path = "Shaders/Fill" })
            .Batch(DrawCallBatch.New().VertexStream("xy", layout)
                .DrawCall(DrawCall.New().SetVertexBuffer("xy", sprite).Draw(3))));

        // Sample that texture on an indexed full-screen triangle.
        using var source = device.CreateShaderStruct("Source");
        source.SetImage("image", intermediate, 0);
        graph.Rast(RenderPass.New(frame.Color, AttachmentConfig.Clear(GraphicsClearValue.ClearColor(0, 0, 0, 0)))
            .SetShaderInfo(new ShaderInfo { path = "Shaders/Composite" })
            .SetParam("source", source)
            .Batch(DrawCallBatch.New().VertexStream("xy", layout)
                .DrawCall(DrawCall.New().SetVertexBuffer("xy", Gfx.BufferHandle.FromGPUBuffer(screen))
                    .SetIndexBuffer(EIndexBufferType.e32, Gfx.BufferHandle.FromGPUBuffer(indices))
                    .DrawIndexed(3))));
        return true;
    }

    private void UploadScreen(Gfx.CRenderBackend device)
    {
        try
        {
            screen = device.CreateGPUBuffer(EBufferUsage.eVertexBuffer | EBufferUsage.eDataDst, 3, 8);
            indices = device.CreateGPUBuffer(EBufferUsage.eIndexBuffer | EBufferUsage.eDataDst, 3, 4);
            using var upload = Gfx.GPUGraph.Create();
            upload.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(screen), MemoryMarshal.AsBytes(screenVertices.AsSpan()).ToArray(), 0, true)
                .ScheduleData(Gfx.BufferHandle.FromGPUBuffer(indices), MemoryMarshal.AsBytes(screenIndices.AsSpan()).ToArray(), 0, true);
            device.ExecuteGraph(upload);
            device.WaitIdle();
        }
        catch
        {
            screen?.Dispose();
            indices?.Dispose();
            screen = indices = null;
            throw;
        }
    }

    public void Dispose()
    {
        intermediate?.Dispose();
        screen?.Dispose();
        indices?.Dispose();
    }
}
