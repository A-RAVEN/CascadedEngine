using System;
using System.Collections.Generic;
using System.Linq;
using System.Runtime.CompilerServices;
using Scripting.Generated.Bindings;
using Scripting.Generated.Bindings.GraphicsBackend;
using Scripting.Generated.Graph;
using ComputeBatch = Scripting.Generated.Graph.ComputeBatch;
using ComputeDispatch = Scripting.Generated.Graph.ComputeDispatch;
using Mirror = Scripting.Generated.Bindings.GraphicsBackend;

namespace Scripting.Managed;

internal static partial class GraphBuilderProbe
{
    private static GPUGraph parameterGraph;
    private static readonly GPUBuffer[] parameterOutputs = new GPUBuffer[4];
    private static GPUGraph sharedParameterGraph;
    private static GPUBuffer sharedParameterOutput;

    private static GPUBuffer Storage(CRenderBackend device, ulong count) =>
        device.CreateGPUBuffer(new GPUBufferDescriptor { count = count, stride = 4 },
            EBufferUsage.eStructuredBuffer | EBufferUsage.eUnorderedAccess | EBufferUsage.eDataSrc | EBufferUsage.eDataDst);

    private static void RecordParameterGraph(IGameModules modules, CRenderBackend device)
    {
        parameterGraph = device.CreateRecordingGraph();
        var outputs = new BufferHandle[parameterOutputs.Length];
        for (int i = 0; i < outputs.Length; ++i)
        {
            parameterOutputs[i] = Storage(device, 1);
            outputs[i] = BufferHandle.FromGPUBuffer(parameterOutputs[i]);
            // Visible in the transfer list in SetParam A/B, dictionary A/B order.
            parameterGraph.ScheduleData(outputs[i], new byte[] { 9, 11, 13, 15 }, 0, true);
        }
        modules.Get<Action<CRenderBackend, GPUGraph, BufferHandle[]>>()(device, parameterGraph, outputs);
        sharedParameterGraph = device.CreateRecordingGraph();
        sharedParameterOutput = Storage(device, 1);
        var sharedOutput = BufferHandle.FromGPUBuffer(sharedParameterOutput);
        sharedParameterGraph.ScheduleData(sharedOutput, new byte[] { 21, 23, 25, 27 }, 0, true);
        modules.Get<Action<CRenderBackend, GPUGraph, BufferHandle>>()(device, sharedParameterGraph, sharedOutput);
        VerifyParameterRollback(device);
        VerifyMirrorParameters(device, outputs[0]);
        MeasureParameters(device);
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static WeakReference RejectSecondParameter(CRenderBackend device, ComputeBatch batch, ShaderInfo shader)
    {
        using var owner = Storage(device, 12);
        using var first = device.CreateShaderStruct("TestComputeBufferParams")
            .SetBuffer("RWVertexBuffer", BufferHandle.FromGPUBuffer(owner), 0);
        using var second = device.CreateShaderStruct("TestComputeBufferParams");
        second.Dispose();
        try
        {
            batch.Dispatch(shader, "computeMain", 1, 1, 1, new Dictionary<string, ShaderStruct>
            {
                ["computeParams"] = first, ["invalid"] = second
            });
        }
        catch (ObjectDisposedException) { return new WeakReference(owner); }
        throw new InvalidOperationException("Disposed second entry was accepted");
    }

    private static void VerifyParameterRollback(CRenderBackend device)
    {
        var shader = new ShaderInfo { path = "Shaders/Test/TestComputeVertexBuffer" };
        using var prefix = Storage(device, 12);
        using var shared = Storage(device, 12);
        using var block = device.CreateShaderStruct("TestComputeBufferParams")
            .SetBuffer("RWVertexBuffer", BufferHandle.FromGPUBuffer(prefix), 0);
        var batch = ComputeBatch.New().Dispatch(ComputeDispatch.Create(shader, 1, 1, 1)
            .SetParam("computeParams", block));
        var bytes = batch.Encode();
        var mark = batch.Buffer.Mark();
        var abandoned = RejectSecondParameter(device, batch, shader);
        GC.Collect(GC.MaxGeneration, GCCollectionMode.Forced, true);
        if (abandoned.IsAlive || mark != batch.Buffer.Mark() || !bytes.SequenceEqual(batch.Encode()))
            throw new InvalidOperationException("Failed dictionary dispatch left references, bytes or a use site");

        block.SetBuffer("RWVertexBuffer", BufferHandle.FromGPUBuffer(shared), 0);
        var retry = new Dictionary<string, ShaderStruct> { ["computeParams"] = block };
        batch.Dispatch(shader, "computeMain", 1, 1, 1, retry)
            .Dispatch(ComputeDispatch.Create(shader, 1, 1, 1).SetParam("computeParams", block));
        var child = ComputeBatch.New().Dispatch(ComputeDispatch.Create(shader, 1, 1, 1)
            .SetParam("computeParams", block));
        block.Dispose();
        using var scratch = device.CreateRecordingGraph();
        scratch.Comp(batch).Comp(child);
        var before = scratch.GetPassIndices();
        shared.Dispose();
        void Reject(ComputeBatch record, int dispatch)
        {
            try { scratch.Comp(record); }
            catch (InvalidOperationException ex) when (ex.Message.Contains($"Dispatch[{dispatch}]") &&
                ex.Message.Contains("GPUBuffer"))
            {
                if (before.Length == 2 && before.SequenceEqual(scratch.GetPassIndices())) return;
                throw new InvalidOperationException("Disposed parameter buffer changed graph", ex);
            }
            throw new InvalidOperationException("Disposed parameter buffer was accepted");
        }
        Reject(batch, 1);
        Reject(child, 0);
        EngineLog.Write("[graph-params] verified rollback bytes and owners, disposed GPUBuffer at Dispatch[1] and Dispatch[0]");
    }

    // Exercise the public mirror overloads independently of the fluent command
    // recorder. The raster and compute shaders both read source.tint.green.
    private static void VerifyMirrorParameters(CRenderBackend device, BufferHandle output)
    {
        using var graph = device.CreateRecordingGraph();
        using var retired = Storage(device, 1);
        using var live = Storage(device, 1);
        using var tint = device.CreateShaderStruct("ManagedTint")
            .SetBuffer("green", BufferHandle.FromGPUBuffer(retired), 0);
        using var source = device.CreateShaderStruct("ManagedInput").SetStruct("tint", tint, 0);
        using var frozen = source.Snapshot();
        using var validTint = device.CreateShaderStruct("ManagedTint")
            .SetBuffer("green", BufferHandle.FromGPUBuffer(live), 0);
        using var validSource = device.CreateShaderStruct("ManagedInput").SetStruct("tint", validTint, 0);
        using var destination = device.CreateShaderStruct("ManagedOutput").SetBuffer("result", output, 0);
        var first = new Dictionary<string, ShaderStruct> { ["source"] = validSource };
        var second = new Dictionary<string, ShaderStruct>();
        Mirror.ComputeDispatch Dispatch(Dictionary<string, ShaderStruct> blocks) => new()
        {
            m_ShaderInfo = new ShaderInfo { path = "Shaders/Test/TestSnapshot" },
            kernelName = "computeMain", shaderStructs = blocks, x = 1, y = 1, z = 1
        };
        var compute = new Mirror.ComputeBatch
        {
            shaderStructs = new() { ["source"] = source, ["destination"] = destination },
            dispatchs = new[] { Dispatch(first), Dispatch(second) }
        };
        var area = new Mirror.ViewRectData { width = 64, height = 64 };
        Mirror.DrawCallBatch Batch(Dictionary<string, ShaderStruct> blocks) => new()
        {
            pipelineStateDesc = ScriptPipelineDefaults.CreatePipelineDesc(string.Empty),
            shaderStructs = blocks, m_ViewPort = area, m_Sissor = area,
            m_DrawCalls = new[] { new Mirror.DrawCall
            {
                m_IndexBufferData = new() { indexBufferHandle = BufferHandle.Invalid },
                m_DrawInfo = new() { vertexCount = 3, instanceCount = 1 },
                m_ViewPort = area, m_Sissor = area
            } }
        };
        var raster = new Mirror.RenderPass
        {
            m_PipelineStates = ScriptPipelineDefaults.CreatePipelineDesc("Shaders/Test/TestSnapshotRaster"),
            shaderStructs = new() { ["source"] = frozen },
            m_DrawCallBatches = new[] { Batch(first), Batch(second) },
            m_Attachments = new[] { targets[0].Image },
            m_AttachmentConfigs = new[] { new Mirror.AttachmentConfig
                { loadOp = EAttachmentLoadOp.eClear, storeOp = EAttachmentStoreOp.eStore } }
        };
        void Reject(Action append, string site)
        {
            var before = graph.GetPassIndices();
            try { append(); }
            catch (InvalidOperationException ex) when (ex.Message.Contains(site) &&
                ex.Message.Contains("source") && ex.Message.Contains("GPUBuffer"))
            {
                if (before.SequenceEqual(graph.GetPassIndices())) return;
                throw new InvalidOperationException($"Rejected mirror changed graph at {site}", ex);
            }
            throw new InvalidOperationException($"Mirror accepted disposed resource at {site}");
        }

        retired.Dispose();
        Reject(() => graph.Comp(compute), "Dispatch[1]");
        Reject(() => graph.Rast(raster), "Batch[1]");
        second["source"] = validSource;
        graph.Comp(compute).Rast(raster);
        if (graph.GetPassIndices().Length != 2) throw new InvalidOperationException("Mirror retry lost a pass");

        // Invert the failure: a stale local must take precedence over a live parent.
        compute.shaderStructs["source"] = raster.shaderStructs["source"] = validSource;
        first["source"] = frozen;
        Reject(() => graph.AddPass(compute), "Dispatch[0]");
        Reject(() => graph.AddPass(raster), "Batch[0]");
        first.Clear();
        graph.AddPass(compute).AddPass(raster);
        if (graph.GetPassIndices().Length != 4) throw new InvalidOperationException("Mirror AddPass retry failed");
        EngineLog.Write("[graph-params] verified mirror AddPass/Rast/Comp nested resource rejection, overrides and retries");
    }

    private static void MeasureParameters(CRenderBackend device)
    {
        const int count = 64;
        using var owner = Storage(device, 12);
        using var block = device.CreateShaderStruct("TestComputeBufferParams")
            .SetBuffer("RWVertexBuffer", BufferHandle.FromGPUBuffer(owner), 0);
        var shader = new ShaderInfo { path = "Shaders/Test/TestComputeVertexBuffer" };
        var empty = new Dictionary<string, ShaderStruct>();
        var values = new Dictionary<string, ShaderStruct> { ["computeParams"] = block };
        var records = new ComputeBatch[count];
        foreach (bool dictionary in new[] { false, true })
        for (int round = -1; round < 5; ++round)
        for (int variant = 0; variant < 2; ++variant)
        {
            bool parameters = ((variant + round) & 1) != 0;
            long start = GC.GetAllocatedBytesForCurrentThread();
            for (int i = 0; i < count; ++i)
            {
                var batch = records[i] = ComputeBatch.New();
                if (dictionary)
                    batch.Dispatch(shader, "computeMain", 1, 1, 1, parameters ? values : empty);
                else
                {
                    var dispatch = ComputeDispatch.Create(shader, 1, 1, 1);
                    if (parameters) dispatch.SetParam("computeParams", block);
                    batch.Dispatch(dispatch);
                }
            }
            long built = GC.GetAllocatedBytesForCurrentThread();
            long payload = 0;
            foreach (var record in records) payload += record.Encode().Length;
            long packed = GC.GetAllocatedBytesForCurrentThread();
            if (round < 0) continue;
            EngineLog.Write($"[graph-params] api={(dictionary ? "dictionary" : "setter")} round={round} " +
                $"params={(parameters ? 1 : 0)} count={count} build={built-start} encode={packed-built} payload={payload}");
        }
    }
}
