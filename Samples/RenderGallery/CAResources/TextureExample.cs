using System;
using System.Runtime.InteropServices;
using Scripting.Generated.Bindings;
using Scripting.Generated.Graph;
using Scripting.Managed;
using Gfx = Scripting.Generated.Bindings.GraphicsBackend;

namespace Gallery;

public sealed class TextureExample : IViewportPipeline
{
    private Gfx.GPUTexture texture;

    public bool Render(ViewportFrame frame)
    {
        if (texture == null)
        {
            texture = frame.Device.CreateGPUTexture(new Gfx.GPUTextureDescriptor {
                format = ETextureFormat.E_R8G8B8A8_UNORM, textureType = ETextureType.e2D,
                width = 16, height = 16, layers = 1, mipLevels = 1, samples = EMultiSampleCount.e1
            }, ETextureAccessType.eTransferDst | ETextureAccessType.eSampled);
            Span<byte> pixels = stackalloc byte[16 * 16 * 4];
            PixelArt(pixels);
            frame.Graph.ScheduleData(Gfx.ImageHandle.FromGPUTexture(texture), pixels, 0);
        }

        float radius = .8f * Math.Min(frame.Width, frame.Height);
        float x = radius / frame.Width, y = radius / frame.Height;
        float[] vertices = {
            // XY and UV. The texture origin is the top left.
            -x,-y, 0,1,   -x, y, 0,0,    x, y, 1,0,
            -x,-y, 0,1,    x, y, 1,0,    x,-y, 1,1
        };
        var layout = new VertexInputsDescriptor { stride = 16, attributes = new[] {
            new VertexAttribute { semanticName = "POSITION", format = VertexInputFormat.eR32G32_SFloat },
            new VertexAttribute { semanticName = "TEXCOORD", format = VertexInputFormat.eR32G32_SFloat, offset = 8 }
        } };
        var buffer = Gfx.BufferHandle.FromName("vertices");
        frame.Graph.AllocBuffer(buffer, new Gfx.GPUBufferDescriptor { count = 6, stride = 16 })
            .ScheduleData(buffer, MemoryMarshal.AsBytes(vertices.AsSpan()), 0);

        using var sprite = new Shaders.Sprite.SpriteResources { Image = texture }.Create(frame.Device, "Project");
        var clear = AttachmentConfig.Clear(GraphicsClearValue.ClearColor(.04f, .07f, .13f, 1));
        frame.Graph.Rast(RenderPass.New(frame.Color, clear)
            .SetShaderInfo(new ShaderInfo { path = "Shaders/Sprite" })
            .SetParam(Shaders.Sprite.SpriteResources.Name, sprite)
            .Batch(DrawCallBatch.New().VertexStream("mesh", layout)
                .DrawCall(DrawCall.New().SetVertexBuffer("mesh", buffer).Draw(6))));
        return true;
    }

    // A tiny RGBA texture that needs no asset importer.
    private static void PixelArt(Span<byte> pixels)
    {
        string[] rows = {
            "................",
            ".......oo.......",
            "...+...oo.......",
            "..+++..ww....+..",
            "...+.wwwwww.....",
            "....wwwwwwww....",
            "...wwnnnnnnww...",
            "..twnntnntnnwt..",
            "..twnntnntnnwt..",
            "..twnnnnnnnnwt..",
            "...wwwttttwww...",
            "....wwwwwwww..+.",
            "......twwt......",
            ".....tttttt.....",
            "....tt....tt....",
            "................"
        };
        int i = 0;
        foreach (var row in rows)
        foreach (char key in row)
        {
            var (r, g, b) = key switch {
                'o' => (255, 139, 55), 'w' => (242, 247, 255), 't' => (40, 238, 208),
                'n' => (11, 22, 48), '+' => (255, 215, 96), _ => (68, 61, 155)
            };
            pixels[i++] = (byte)r;
            pixels[i++] = (byte)g;
            pixels[i++] = (byte)b;
            pixels[i++] = 255;
        }
    }

    public void Dispose() => texture?.Dispose();
}
