using System;
using System.Linq;
using System.Runtime.InteropServices;
using Scripting.Generated.Bindings;
using Scripting.Generated.Bindings.GraphicsBackend;
using Scripting.Generated.Graph;
using Scripting.Managed;
using AttachmentConfig = Scripting.Generated.Graph.AttachmentConfig;
using ComputeBatch = Scripting.Generated.Graph.ComputeBatch;
using ComputeDispatch = Scripting.Generated.Graph.ComputeDispatch;
using DrawCall = Scripting.Generated.Graph.DrawCall;
using DrawCallBatch = Scripting.Generated.Graph.DrawCallBatch;
using RenderPass = Scripting.Generated.Graph.RenderPass;

// This assembly references only the public SDK. The test host owns execution and readback.
public sealed class Game : IGameScript, IProjectModules
{
    public void RegisterModules(GameModules modules) =>
        modules.Add<Action<CRenderBackend, GPUGraph[], ImageHandle[]>>(() => Record);

    public void OnEngineReady() { }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update) { }

    private static void Record(CRenderBackend device, GPUGraph[] graphs, ImageHandle[] colors)
    {
        TwoTriangles(graphs[0], colors[0]);
        ComputeAndDraw(device, graphs[1], colors[1], colors[2]);
        CheckSnapshots(device, graphs[2], colors[0]);
    }

    private static VertexAttribute Attribute(string name, uint offset) => new()
    {
        semanticName = name, format = VertexInputFormat.eR32G32B32_SFloat, offset = offset
    };

    private static DrawCallBatch ColorBatch() => DrawCallBatch.New().VertexStream("v",
        new VertexInputsDescriptor { stride = 24, attributes = new[] { Attribute("POSITION", 0), Attribute("COLOR", 12) } });

    private static AttachmentConfig Blue() =>
        AttachmentConfig.Clear(GraphicsClearValue.ClearColor(0, 0, 1, 1));

    private static RenderPass ColorPass(ImageHandle target) => RenderPass.New(target, Blue())
        .SetShaderInfo(new ShaderInfo { path = "Shaders/Test/TestSimpleTriangle" });

    private static void TwoTriangles(GPUGraph graph, ImageHandle target)
    {
        BufferHandle Upload(string name, float center, float red, float green)
        {
            var handle = BufferHandle.FromName(name);
            float[] data = {
                center - .25f, -.25f, .5f, red, green, 0,
                center + .25f, -.25f, .5f, red, green, 0,
                center,         .25f, .5f, red, green, 0
            };
            graph.AllocBuffer(handle, new GPUBufferDescriptor { count = 3, stride = 24 })
                .ScheduleData(handle, MemoryMarshal.AsBytes(data.AsSpan()).ToArray(), 0, true);
            return handle;
        }

        var left = Upload("left", -.5f, 1, 0);
        var right = Upload("right", .5f, 0, 1);
        graph.Rast(ColorPass(target).Batch(ColorBatch()
            .DrawCall(DrawCall.New().SetVertexBuffer("v", left).Draw(3))
            .DrawCall(DrawCall.New().SetVertexBuffer("v", right).Draw(3))));
    }

    private static void ComputeAndDraw(CRenderBackend device, GPUGraph graph, ImageHandle first, ImageHandle second)
    {
        var quad = BufferHandle.FromName("quad");
        var ib = BufferHandle.FromName("ib");
        var depth = ImageHandle.FromName("depth");
        uint[] indices = { 0, 0, 1, 2, 2, 3, 0 };
        graph.AllocBuffer(quad, new GPUBufferDescriptor { count = 4, stride = 12 })
            .AllocBuffer(ib, new GPUBufferDescriptor { count = 7, stride = 4 })
            .ScheduleData(ib, MemoryMarshal.AsBytes(indices.AsSpan()).ToArray(), 0, true)
            .AllocImage(depth, new GPUTextureDescriptor {
                format = ETextureFormat.E_D32_SFLOAT, textureType = ETextureType.e2D,
                width = 64, height = 64, layers = 1, mipLevels = 1, samples = EMultiSampleCount.e1
            });

        // Drop the managed parameter handle before execution. The graph must keep its references alive.
        using var parameters = device.CreateShaderStruct("TestComputeBufferParams");
        parameters.SetBuffer("RWVertexBuffer", quad, 0).SetValue("time", 0f, 0);
        var compute = new ShaderInfo { path = "Shaders/Test/TestComputeVertexBuffer" };
        graph.Comp(ComputeBatch.New().Dispatch(ComputeDispatch.Create(compute, 1, 1, 1)
            .SetParam("computeParams", parameters)));

        DrawCallBatch Half(uint offset) => DrawCallBatch.New()
            .VertexStream("v", new VertexInputsDescriptor { stride = 12, attributes = new[] { Attribute("POSITION", 0) } })
            .DrawCall(DrawCall.New().SetVertexBuffer("v", quad).SetIndexBuffer(EIndexBufferType.e32, ib)
                .DrawIndexed(3, 1, offset));
        graph.Rast(RenderPass.New(new[] { first, second }, depth)
            .SetAttachmentConfig(0, Blue())
            .SetAttachmentConfig(1, AttachmentConfig.Clear(GraphicsClearValue.ClearColor(0, 0, 0, 1)))
            .SetDepthAttachmentConfig(AttachmentConfig.ClearDepthStencil())
            .SetShaderInfo(new ShaderInfo { path = "Shaders/Test/TestGraphMrt" })
            .Batch(Half(1)).Batch(Half(4)));
    }

    private static void CheckSnapshots(CRenderBackend device, GPUGraph graph, ImageHandle target)
    {
        var draw = DrawCall.New().SetVertexBuffer("v", BufferHandle.FromName("a")).Draw(3);
        var batch = ColorBatch().DrawCall(draw);
        draw.SetVertexBuffer("v", BufferHandle.FromName("b"))
            .SetIndexBuffer(EIndexBufferType.e32, BufferHandle.FromName("ib"), 4)
            .DrawIndexed(3, 2, 1, 2, 3);
        batch.DrawCall(draw);
        var pass = ColorPass(target).Batch(batch);
        batch.DrawCall(DrawCall.New().Draw(99));
        graph.Rast(pass);

        var before = graph.GetPassIndices();
        var buffer = device.CreateGPUBuffer(new GPUBufferDescriptor { count = 3, stride = 24 },
            EBufferUsage.eVertexBuffer | EBufferUsage.eDataDst);
        var stale = BufferHandle.FromGPUBuffer(buffer);
        buffer.Dispose();
        var invalid = ColorPass(target).Batch(ColorBatch()
            .DrawCall(DrawCall.New().SetVertexBuffer("v", stale).Draw(3)));
        try { graph.Rast(invalid); }
        catch (InvalidOperationException ex) when (ex.Message.Contains("Batch[0]") && ex.Message.Contains("Draw[0]"))
        {
            if (before.Length == 1 && graph.GetPassIndices().SequenceEqual(before)) return;
            throw new InvalidOperationException("Stale buffer changed the graph", ex);
        }
        throw new InvalidOperationException("A disposed buffer was accepted");
    }
}
