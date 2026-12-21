using System;
using System.Collections.Generic;
using System.Linq;
using System.Runtime.CompilerServices;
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
using SceneObject = Cascaded.Samples.Mesh3D.Shaders.SceneColor.SceneObject;
using ProbeData = Tester.ProbeData;
using RenderPass = Scripting.Generated.Graph.RenderPass;

// This assembly references only the public SDK. The test host owns execution and readback.
public sealed class Game : IGameScript, IProjectModules
{
    public void RegisterModules(GameModules modules)
    {
        modules.Add<Action<CRenderBackend, GPUGraph, ImageHandle>>(() => RecordTyped);
        modules.Add<Action<CRenderBackend, GPUGraph[], ImageHandle[]>>(() => Record);
        modules.Add<Action<CRenderBackend, GPUGraph, BufferHandle[]>>(() => RecordParameters);
        modules.Add<Action<CRenderBackend, GPUGraph, BufferHandle>>(() => RecordSharedParameterParents);
        modules.Add<Action<CRenderBackend, GPUGraph, GPUGraph>>(() => RecordUploads);
        modules.Add<Func<CRenderBackend, GPUGraph, ImageHandle, GPUTexture, GPUTexture, ulong>>(() => RecordDual);
    }

    public void OnEngineReady() { }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update) { }

    private static ProbeData ProbeRecord(int a, int b, int weight, int u, int v, int blue, int other)
    {
        var value = new ProbeData
        {
            Tint = new(0, 0, blue / 255f, 1),
            Pair = Tester.SamplePair.Create(new(u / 255f, v / 255f), weight / 255f)
        };
        value.Axes[0] = other / 255f;
        value.Axes[1] = (other + 1) / 255f;
        value.Axes[2] = a / 255f;
        value.Axes[3] = b / 255f;
        value.Axes[4] = (other + 2) / 255f;
        value.Axes[5] = (other + 3) / 255f;
        return value;
    }

    private static ulong RecordDual(CRenderBackend device, GPUGraph graph, ImageHandle target,
        GPUTexture albedo, GPUTexture foreign)
    {
        Span<ProbeData> records = stackalloc ProbeData[] {
            ProbeRecord(17, 29, 41, 53, 67, 79, 1),
            ProbeRecord(97, 109, 127, 139, 151, 163, 5)
        };
        using var objects = Tester.Drawing.Probe.CreateObjects(device, "Shared", 2);
        graph.ScheduleData(objects, records);
        using var probe = Tester.Drawing.Probe.Create(device, "Shared");
        probe.Objects = objects;
        probe.LinearSampler = new TextureSamplerDescriptor
        {
            magFilterMode = ETextureSamplerFilterMode.eNearest,
            minFilterMode = ETextureSamplerFilterMode.eNearest,
            mipmapFilterMode = ETextureSamplerFilterMode.eNearest,
            addressModeU = ETextureSamplerAddressMode.eClampToEdge,
            addressModeV = ETextureSamplerAddressMode.eClampToEdge,
            addressModeW = ETextureSamplerAddressMode.eClampToEdge
        };
        probe.Albedo = albedo;
        if (foreign != null)
        {
            // First validate a complete block. Only the texture's owner changes.
            _ = (ShaderStruct)probe;
            try
            {
                probe.Albedo = foreign;
                throw new InvalidOperationException("Accepted another backend's albedo");
            }
            catch (ShaderStructException ex) when (ex.Code == 1015 && ex.Message.Contains("albedo") &&
                ex.Message.Contains("different or expired backend owner"))
            {
                EngineLog.Write($"[dual-owner] rejected {ex.Message}");
            }
            probe.Albedo = albedo;
        }
        graph.Rast(RenderPass.New(target, AttachmentConfig.Clear(GraphicsClearValue.ClearColor(1, 0, 1, 0)))
            .SetShaderInfo(new ShaderInfo { path = "Shared::Shaders/Test/Probe" })
            .SetParam("probe", probe)
            .Batch(DrawCallBatch.New().DrawCall(DrawCall.New().Draw(3))));
        return objects.Resource.GetDescriptor().stride;
    }

    private static void RecordUploads(CRenderBackend device, GPUGraph graph, GPUGraph matrices)
    {
        var a = new System.Numerics.Matrix4x4(2,3,4,0, 5,6,-7,0, 8,9,11,0, 13,-17,19,1);
        var b = new System.Numerics.Matrix4x4(3,-4,5,0, -6,8,9,0, 11,12,15,0, 16,17,18,1);
        Span<SceneObject> legacy = stackalloc SceneObject[] { SceneObject.Create(a, default), SceneObject.Create(b, default) };
        using var oldBuffer = device.CreateGPUBuffer(EBufferUsage.eStructuredBuffer | EBufferUsage.eDataDst, 2, SceneObject.Stride);
        matrices.ScheduleData(BufferHandle.FromGPUBuffer(oldBuffer), MemoryMarshal.AsBytes(legacy), 0);
        using var transforms = Tester.Drawing.Probe.CreateObjects(device, "Project", 2);
        Span<ProbeData> logical = stackalloc ProbeData[] {
            ProbeData.Create(a, default, default, default, default), new ProbeData { Transform = b }
        };
        matrices.ScheduleData(transforms, logical);
        legacy.Clear();
        logical.Clear();

        using var target = Tester.Drawing.Probe.CreateObjects(device, "Project", 3);
        var handle = BufferHandle.FromGPUBuffer(target.Resource);
        Span<byte> prefix = stackalloc byte[] { 0x12, 0x34, 0x56, 0x78 };
        graph.ScheduleData(handle, prefix, 0);
        prefix.Clear();
        var before = graph.GetPassIndices();
        void CheckUnchanged()
        {
            if (graph.PendingUploadBytes() != 0 || !before.SequenceEqual(graph.GetPassIndices()))
                throw new InvalidOperationException("Shader upload left pending storage or changed graph stages");
        }
        CheckUnchanged();

        foreach (ulong capacity in new[] { 0UL, ulong.MaxValue })
        {
            try
            {
                using var invalid = Tester.Drawing.Probe.CreateObjects(device, "Project", capacity);
                throw new InvalidOperationException($"Accepted shader buffer capacity {capacity}");
            }
            catch (CRenderBackendException ex) when (ex.Message.Contains("invalid shader buffer capacity")) { }
            CheckUnchanged();
        }

        Span<ProbeData> storage = stackalloc ProbeData[4];
        storage.Clear();
        var records = storage[1..3];
        for (int i = 0; i < records.Length; ++i)
        {
            records[i].Axes[2] = 10 + i;
            records[i].Axes[3] = 20 + i;
            records[i].Samples[2].Y = 30 + i;
            records[i].Pair.Weight = 40 + i;
        }
        graph.ScheduleData(target, ReadOnlySpan<ProbeData>.Empty, 3);
        CheckUnchanged();
        foreach (var (length, first) in new[] { (0, 4UL), (2, 2UL), (2, ulong.MaxValue) })
        {
            try
            {
                graph.ScheduleData(target, records[..length], first);
                throw new InvalidOperationException($"Accepted {length} records at {first}");
            }
            catch (GPUGraphException ex) when (ex.Message.Contains("Shader upload outside buffer capacity")) { }
            CheckUnchanged();
        }

        // Inject a partial write through the public writer contract. The generated
        // factory supplies the real writer for the retry on this same graph.
        var failure = new InvalidOperationException("Injected shader writer failure");
        ulong pending = 0;
        void FailAfterOne(ReadOnlySpan<ProbeData> batch, Span<byte> destination)
        {
            pending = graph.PendingUploadBytes();
            if (batch.Length != 2 || pending == 0 || pending != 2UL * target.Stride ||
                pending != (ulong)destination.Length)
                throw new InvalidOperationException("Expected a single owned reservation for two records");
            destination[..(int)target.Stride].Fill(0xa5);
            throw failure;
        }
        using var block = device.CreateShaderStruct("Project::ProbeParameters");
        using var faulty = ShaderBuffer<ProbeData>.Create(device, block, "#0:objects", 3, FailAfterOne);
        CheckUnchanged();
        try
        {
            graph.ScheduleData(faulty, records, 1);
            throw new InvalidOperationException("Shader writer failure was swallowed");
        }
        catch (InvalidOperationException ex) when (ReferenceEquals(ex, failure)) { }
        CheckUnchanged();

        graph.ScheduleData(target, records, 1);
        storage.Clear();
        Span<byte> suffix = stackalloc byte[] { 0x90, 0xab, 0xcd, 0xef };
        graph.ScheduleData(handle, suffix, 4);
        suffix.Clear();
        CheckUnchanged();
        EngineLog.Write($"[typed] managed shader upload pending=0/{pending}/0, empty and overflow checked, retry recorded");
    }

    private static void Record(CRenderBackend device, GPUGraph[] graphs, ImageHandle[] colors)
    {
        TwoTriangles(graphs[0], graphs[2], colors[0]);
        ComputeAndDraw(device, graphs[1], colors[1], colors[2]);
        CheckRejectedAppend(device, graphs[2], colors[0]);
        CheckSharedBuffers(device, colors[0]);
    }

    // Inspected through the native snapshot after all managed resources are released.
    private static void RecordTyped(CRenderBackend device, GPUGraph graph, ImageHandle target)
    {
        GPUTexture Make(uint width) => device.CreateGPUTexture(new GPUTextureDescriptor {
            width = width, height = 1, layers = 1, mipLevels = 1, samples = EMultiSampleCount.e1,
            format = ETextureFormat.E_R8G8B8A8_UNORM, textureType = ETextureType.e2D
        }, ETextureAccessType.eSampled | ETextureAccessType.eTransferDst);
        using var a = Make(3);
        using var b = Make(5);
        using var c = Make(7);
        using var weights = device.CreateGPUBuffer(EBufferUsage.eStructuredBuffer | EBufferUsage.eDataDst, 11, 4);
        using var scene = Tester.Typed.Scene.Create(device, "Project");
        var light = scene.Light;
        scene.Materials[0].Albedo = a;
        scene.Materials[1].Albedo = b;
        scene.Light.Gain = .375f;
        scene.Weights = weights;
        var pass = RenderPass.New(target, Blue()).SetShaderInfo(new ShaderInfo { path = "Shaders/Test/Typed" });
        try
        {
            pass.SetParam("scene", scene);
            throw new InvalidOperationException("Accepted incomplete scene");
        }
        catch (ShaderStructException ex) when (ex.Code == 1015 && ex.Message.Contains("materials[2].albedo")) {}
        try
        {
            scene.Materials[3].Albedo = c;
            throw new InvalidOperationException("Accepted invalid material index");
        }
        catch (ArgumentOutOfRangeException) {}
        scene.Materials[2].Albedo = c;
        if (light.Gain != .375f) throw new InvalidOperationException("Typed value lost");
        ShaderStruct raw = scene;
        GPUBuffer Storage() => device.CreateGPUBuffer(EBufferUsage.eStructuredBuffer | EBufferUsage.eDataDst, 4, 4);
        using (var old = Storage())
        {
            scene.Weights = old;
            raw.SetBuffer("weights", BufferHandle.FromGPUBuffer(weights), 0);
        }
        graph.Rast(RenderPass.New(target, Blue()).SetShaderInfo(new ShaderInfo { path = "Shaders/Test/Typed" })
            .SetParam("scene", scene).Batch(DrawCallBatch.New().DrawCall(DrawCall.New().Draw(3))));
        using (var old = Storage())
        {
            raw.SetBuffer("weights", BufferHandle.FromGPUBuffer(old), 0);
            scene.Weights = weights;
        }
        using var child = device.CreateShaderStruct("TypedMaterial");
        child.SetImage("albedo", b, 0);
        using (var old = Make(17))
        {
            scene.Materials[0].Albedo = old;
            raw.SetStruct("materials", child, 0);
        }
        using var sibling = Tester.Typed.Scene.Create(device, "Project");
        sibling.Materials[0].Albedo = a;
        sibling.Materials[1].Albedo = b;
        sibling.Materials[2].Albedo = c;
        sibling.Weights = weights;
        ((ShaderStruct)sibling).SetStruct("materials", child, 0);
        using (var invalid = Make(19)) scene.Materials[0].Albedo = invalid;
        try
        {
            graph.Rast(RenderPass.New(target, Blue()).SetShaderInfo(new ShaderInfo { path = "Shaders/Test/Typed" })
                .SetParam("scene", sibling).Batch(DrawCallBatch.New().DrawCall(DrawCall.New().Draw(3))));
            throw new InvalidOperationException("Linked sibling missed invalid image");
        }
        catch (InvalidOperationException ex) when (ex.Message.Contains("Batch[0] parameter scene references a disposed GPUTexture")) {}
        child.SetImage("albedo", a, 0);
        Console.WriteLine("[typed] verified shared child credential rejection");

        pass.SetParam("scene", scene);
        light.Gain = 1f;
        scene.Materials[2].Albedo = a;
        scene.Dispose();
        using var fresh = Tester.Typed.Scene.Create(device, "Project");
        for (int i = 0; i < 2; ++i)
        {
            try
            {
                light.Gain = 77f;
                throw new InvalidOperationException("Disposed parent accepted a child write");
            }
            catch (ObjectDisposedException) {}
        }
        if (fresh.Light.Gain != 0) throw new InvalidOperationException("Sibling object modified");
        graph.Rast(pass.Batch(DrawCallBatch.New().DrawCall(DrawCall.New().Draw(3))));
        Console.WriteLine("[typed] managed rejected materials[2].albedo, index 3 and disposed child");
    }

    private static void RecordParameters(CRenderBackend device, GPUGraph graph, BufferHandle[] outputs)
    {
        var shader = new ShaderInfo { path = "Shaders/Test/TestSnapshot" };
        BufferHandle Green(string name, byte channel)
        {
            var input = BufferHandle.FromName(name);
            graph.AllocBuffer(input, new GPUBufferDescriptor { count = 1, stride = 4 })
                .ScheduleData(input, new byte[] { channel, 0, 0, 0 }, 0, true);
            return input;
        }
        var a = Green("greenA", 37);
        var b = Green("greenB", 103);
        var c = Green("greenC", 211);
        using var tint = device.CreateShaderStruct("ManagedTint");
        using var source = device.CreateShaderStruct("ManagedInput").SetStruct("tint", tint, 0);
        using var destination = device.CreateShaderStruct("ManagedOutput");
        void Select(uint color, BufferHandle green, int index)
        {
            tint.SetValue("color", color, 0).SetBuffer("green", green, 0);
            destination.SetBuffer("result", outputs[index], 0);
        }

        // The first call inherits both parameters. The second overrides both.
        // Delay even the child append until after the source has been released.
        Select(255u, a, 0);
        var setters = ComputeBatch.New().SetParam("source", source).SetParam("destination", destination);
        Select(0xff0000u, b, 1);
        var second = ComputeDispatch.New().SetParam("source", source).SetParam("destination", destination)
            .SetShader(shader).Dispatch(1, 1, 1);

        var dictionary = ComputeBatch.New();
        var entries = new Dictionary<string, ShaderStruct> { ["source"] = source, ["destination"] = destination };
        Select(255u, a, 2);
        dictionary.Dispatch(shader, "computeMain", 1, 1, 1, entries);
        Select(0xff0000u, b, 3);
        entries["destination"] = null;
        try
        {
            dictionary.Dispatch(shader, "computeMain", 1, 1, 1, entries);
            throw new InvalidOperationException("Invalid second dictionary entry accepted");
        }
        catch (ArgumentNullException) { }
        entries["destination"] = destination;
        dictionary.Dispatch(shader, "computeMain", 1, 1, 1, entries);
        entries.Clear();
        Select(0x990055u, c, 0);
        tint.Dispose();
        source.Dispose();
        destination.Dispose();
        try
        {
            setters.SetParam("source", source);
            throw new InvalidOperationException("Disposed source accepted for a new SetParam");
        }
        catch (ObjectDisposedException) { }
        try
        {
            entries["source"] = source;
            dictionary.Dispatch(shader, "computeMain", 1, 1, 1, entries);
            throw new InvalidOperationException("Disposed source accepted for a new dictionary dispatch");
        }
        catch (ObjectDisposedException) { }
        setters.Dispatch(ComputeDispatch.Create(shader, 1, 1, 1)).Dispatch(second);
        graph.Comp(setters).Comp(dictionary);
        EngineLog.Write("[graph-params] delayed SetParam and dictionary retry after release, new writes rejected");
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static (ComputeBatch Survivor, WeakReference First, WeakReference Child) ReplayFirstParameterParent(
        CRenderBackend device, GPUGraph graph, BufferHandle output, BufferHandle green, BufferHandle changedGreen)
    {
        ComputeDispatch child;
        ComputeBatch first, survivor;
        using (var tint = device.CreateShaderStruct("ManagedTint")
            .SetValue("color", 255u, 0).SetBuffer("green", green, 0))
        using (var source = device.CreateShaderStruct("ManagedInput").SetStruct("tint", tint, 0))
        using (var destination = device.CreateShaderStruct("ManagedOutput").SetBuffer("result", output, 0))
        {
            child = ComputeDispatch.Create(new ShaderInfo { path = "Shaders/Test/TestSnapshot" }, 1, 1, 1)
                .SetParam("source", source).SetParam("destination", destination);
            first = ComputeBatch.New().Dispatch(child);
            survivor = ComputeBatch.New().Dispatch(child);
            tint.SetValue("color", 0xff0000u, 0).SetBuffer("green", changedGreen, 0);
        }

        graph.Comp(first);
        if (graph.GetPassIndices().Length != 1)
            throw new InvalidOperationException("First shared parameter parent did not replay");
        return (survivor, new WeakReference(first), new WeakReference(child));
    }

    private static void RecordSharedParameterParents(CRenderBackend device, GPUGraph graph, BufferHandle output)
    {
        var green = BufferHandle.FromName("sharedParentGreen");
        var changedGreen = BufferHandle.FromName("changedParentGreen");
        var descriptor = new GPUBufferDescriptor { count = 1, stride = 4 };
        graph.AllocBuffer(green, descriptor).ScheduleData(green, new byte[] { 37, 0, 0, 0 }, 0, true);
        graph.AllocBuffer(changedGreen, descriptor).ScheduleData(changedGreen, new byte[] { 103, 0, 0, 0 }, 0, true);

        ComputeBatch survivor;
        WeakReference first, child;
        using (var firstGraph = device.CreateRecordingGraph())
        {
            firstGraph.AllocBuffer(green, descriptor);
            firstGraph.AllocBuffer(changedGreen, descriptor);
            (survivor, first, child) = ReplayFirstParameterParent(device, firstGraph, output, green, changedGreen);
        }

        // The surviving parent now owns the only remaining managed record of the dispatch.
        GC.Collect(GC.MaxGeneration, GCCollectionMode.Forced, blocking: true);
        GC.WaitForPendingFinalizers();
        if (first.IsAlive || child.IsAlive)
            throw new InvalidOperationException("First shared parameter parent or child builder survived collection");
        graph.Comp(survivor);
        EngineLog.Write("[graph-params] shared-parent replayed after collecting first parent and child builder");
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

    private static void TwoTriangles(GPUGraph graph, GPUGraph snapshot, ImageHandle target)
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
            // The second graph addresses the right triangle with base vertex 2.
            if (name == "right") data = new float[12].Concat(data).ToArray();
            snapshot.AllocBuffer(handle, new GPUBufferDescriptor { count = (ulong)(data.Length / 6), stride = 24 })
                .ScheduleData(handle, MemoryMarshal.AsBytes(data.AsSpan()).ToArray(), 0, true);
            return handle;
        }

        var left = Upload("left", -.5f, 1, 0);
        var right = Upload("right", .5f, 0, 1);
        var draw = DrawCall.New().SetVertexBuffer("v", left).Draw(3);
        var batch = ColorBatch().DrawCall(draw);
        draw.SetVertexBuffer("v", right);
        batch.DrawCall(draw);
        var pass = ColorPass(target).Batch(batch);
        graph.Rast(pass);

        var ib = BufferHandle.FromName("ib");
        uint[] indices = { 0, 0, 0, 1, 2 };
        snapshot.AllocBuffer(ib, new GPUBufferDescriptor { count = 5, stride = 4 })
            .ScheduleData(ib, MemoryMarshal.AsBytes(indices.AsSpan()).ToArray(), 0, true);
        draw.SetIndexBuffer(EIndexBufferType.e32, ib, 4).DrawIndexed(3, 2, 1, 2, 3);
        batch.DrawCall(draw);
        pass.SetAttachmentConfig(0, AttachmentConfig.Clear(GraphicsClearValue.ClearColor(0, 0, 0, 1)))
            .Batch(batch);
        snapshot.Rast(pass);
        batch.DrawCall(DrawCall.New().Draw(99));
        pass.Batch(batch);
    }

    private static void ComputeAndDraw(CRenderBackend device, GPUGraph graph, ImageHandle first, ImageHandle second)
    {
        var quad = BufferHandle.FromName("quad");
        var ib = BufferHandle.FromName("ib");
        var depth = ImageHandle.FromName("depth");
        uint[] indices = { 0, 0, 1, 2, 2, 3, 0 };
        graph.AllocBuffer(quad, new GPUBufferDescriptor { count = 12, stride = 4 })
            .AllocBuffer(ib, new GPUBufferDescriptor { count = 7, stride = 4 })
            .ScheduleData(ib, MemoryMarshal.AsBytes(indices.AsSpan()).ToArray(), 0, true)
            .AllocImage(depth, new GPUTextureDescriptor {
                format = ETextureFormat.E_D32_SFLOAT, textureType = ETextureType.e2D,
                width = 64, height = 64, layers = 1, mipLevels = 1, samples = EMultiSampleCount.e1
            });

        // Drop the managed parameter handle before execution. The graph must keep its references alive.
        using var parameters = device.CreateShaderStruct("TestComputeBufferParams");
        CheckShaderValueType(parameters);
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

    private static void CheckShaderValueType(ShaderStruct parameters)
    {
        const float original = 1.25f;
        parameters.SetValue("time", original, 0);
        if (parameters.ReadFloat("time", 0) != original)
            throw new InvalidOperationException("Float write did not reach time");

        // A method group requires a matching uint overload. A plain call could silently widen to float.
        Func<string, uint, uint, ShaderStruct> setUInt = parameters.SetValue;
        try { setUInt("time", 0x40400000u, 0); }
        catch (ShaderStructException ex) when (ex.Code == 1015 && ex.Message.Contains("time") &&
            ex.Message.Contains("float32") && ex.Message.Contains("uint32"))
        {
            if (parameters.ReadFloat("time", 0) != original)
                throw new InvalidOperationException("Rejected uint32 write changed time", ex);
            EngineLog.Write($"[graph-fixture] uint32 rejected, time preserved at 1.25. {ex.Message}");
            return;
        }
        throw new InvalidOperationException("ShaderStruct accepted uint32 for float32 time");
    }

    private static void CheckRejectedAppend(CRenderBackend device, GPUGraph graph, ImageHandle target)
    {
        var before = graph.GetPassIndices();
        var buffer = device.CreateGPUBuffer(new GPUBufferDescriptor { count = 3, stride = 24 },
            EBufferUsage.eVertexBuffer | EBufferUsage.eDataDst);
        var stale = BufferHandle.FromGPUBuffer(buffer);
        buffer.Dispose();
        var invalid = ColorPass(target).Batch(ColorBatch()
            .DrawCall(DrawCall.New().SetVertexBuffer("v", BufferHandle.FromName("left")).Draw(3))
            .DrawCall(DrawCall.New().SetVertexBuffer("v", stale).Draw(3)));
        try { graph.Rast(invalid); }
        catch (InvalidOperationException ex) when (ex.Message.Contains("Batch[0]") && ex.Message.Contains("Draw[1]"))
        {
            if (before.Length == 2 && graph.GetPassIndices().SequenceEqual(before)) return;
            throw new InvalidOperationException("Stale buffer changed the graph", ex);
        }
        throw new InvalidOperationException("A disposed buffer was accepted");
    }

    private static void CheckSharedBuffers(CRenderBackend device, ImageHandle target)
    {
        GPUBuffer Allocate() => device.CreateGPUBuffer(new GPUBufferDescriptor { count = 3, stride = 24 },
            EBufferUsage.eVertexBuffer | EBufferUsage.eDataDst);
        using var shared = Allocate();
        using var distinct = Allocate();
        using var scratch = GPUGraph.Create();
        var sharedHandle = BufferHandle.FromGPUBuffer(shared);
        var draw = DrawCall.New().SetVertexBuffer("v", sharedHandle).Draw(3);
        var prefix = DrawCall.New().SetVertexBuffer("v", BufferHandle.FromName("prefix")).Draw(3);
        var batch = ColorBatch().DrawCall(prefix).DrawCall(draw).DrawCall(draw);
        var first = ColorPass(target).Batch(batch);
        var second = ColorPass(target).Batch(ColorBatch().DrawCall(prefix)).Batch(batch);
        // A second handle wrapper denotes the same owner. A distinct resource
        // added later must not be retained by either of the frozen parents.
        batch.DrawCall(DrawCall.New().SetVertexBuffer("v", BufferHandle.FromGPUBuffer(shared)).Draw(3));
        draw.SetVertexBuffer("v", BufferHandle.FromGPUBuffer(distinct));
        batch.DrawCall(draw);
        var third = ColorPass(target).Batch(batch);
        var fourth = ColorPass(target).Batch(ColorBatch().DrawCall(prefix))
            .Batch(ColorBatch().DrawCall(draw));
        scratch.Rast(first).Rast(second).Rast(third).Rast(fourth);

        void Reject(RenderPass pass, int batchIndex, int drawIndex)
        {
            var before = scratch.GetPassIndices();
            try { scratch.Rast(pass); }
            catch (InvalidOperationException ex) when (ex.Message.Contains($"Batch[{batchIndex}]") &&
                ex.Message.Contains($"Draw[{drawIndex}]") && ex.Message.Contains("GPUBuffer"))
            {
                if (before.SequenceEqual(scratch.GetPassIndices())) return;
                throw new InvalidOperationException("Rejected resource changed scratch graph", ex);
            }
            throw new InvalidOperationException("Disposed GPUBuffer accepted");
        }

        distinct.Dispose();
        Reject(third, 0, 4);
        Reject(fourth, 1, 0);
        scratch.Rast(first).Rast(second);
        shared.Dispose();
        Reject(first, 0, 1);
        Reject(second, 1, 1);
        if (scratch.GetPassIndices().Length != 6)
            throw new InvalidOperationException("Unexpected successful append count");
    }
}
