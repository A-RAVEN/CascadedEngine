using System;
using System.Linq;
using Scripting.Generated.Bindings.GraphicsBackend;
using Scripting.Generated.Graph;

namespace Scripting.Managed;

// Native tests inspect and execute the first two graphs after Tick returns.
// Keep test-only handles and malformed payloads out of the public game API.
internal static class GraphBuilderProbe
{
    private static readonly GPUGraph[] graphs = new GPUGraph[3];
    private static readonly ScriptRenderTarget[] targets = new ScriptRenderTarget[3];

    internal static void Record(IGameModules modules, ScriptRenderBackend device)
    {
        var record = modules.Get<Action<CRenderBackend, GPUGraph[], ImageHandle[]>>();
        for (int i = 0; i < graphs.Length; i++)
        {
            graphs[i] = GPUGraph.Create();
            targets[i] = device.CreateCaptureTarget(64, 64) ?? throw new InvalidOperationException(device.GetLastError());
        }
        record(device.Native, graphs.ToArray(), targets.Select(target => target.Image).ToArray());
        VerifyRejectedRecords(graphs[2]);
        EngineLog.Write($"[托管 读数] probe=generated-graph graphSelf={graphs[0].NativeSelf} " +
            $"extraGraphSelf={graphs[1].NativeSelf} snapshotGraphSelf={graphs[2].NativeSelf}");
    }

    private static void VerifyRejectedRecords(GPUGraph graph)
    {
        var before = graph.GetPassIndices();
        void Reject(string reason, byte[] payload, bool compute = false)
        {
            try { GraphCommands.SubmitRaw(graph, compute, payload); }
            catch (GPUGraphException ex)
            {
                if (before.Length == 1 && before.SequenceEqual(graph.GetPassIndices())) return;
                throw new InvalidOperationException($"{reason} changed the graph", ex);
            }
            throw new InvalidOperationException($"{reason} accepted");
        }

        var valid = Generated.Graph.RenderPass.New(targets[0].Image);
        var bytes = valid.Encode();
        Reject("truncated header", bytes[..5]);
        Reject("truncated record", bytes[..^1]);
        Reject("wrong destination", bytes, true);
        Array.Clear(bytes, 12, 4);
        Reject("unknown factory ID", bytes);
        Reject("attachment index out of bounds",
            valid.SetAttachmentConfig(5, Generated.Graph.AttachmentConfig.Clear()).Encode());
    }

    internal static void Release()
    {
        foreach (var graph in graphs) graph?.Dispose();
        foreach (var target in targets) target?.Dispose();
        Array.Clear(graphs);
        Array.Clear(targets);
    }
}
