using System;
using Scripting.Generated.Bindings.GraphicsBackend;
using Scripting.Generated.Graph;
using Pass = Scripting.Generated.Graph.RenderPass;
using Attachment = Scripting.Generated.Graph.AttachmentConfig;

namespace Scripting.Managed;

// Verify borrowed aliases while the host still owns the original graph.
internal static class ViewportLifetimeProbe
{
    private static readonly bool Enabled = Environment.GetEnvironmentVariable("CASCADED_PIPELINE_PROBE") == "1";

    private static void MustReject(Action use)
    {
        try { use(); }
        catch (InvalidOperationException) { return; }
        throw new InvalidOperationException("Expired viewport use was accepted");
    }

    internal static Action RetainForTest(ViewportFrame frame)
    {
        if (!Enabled || Environment.GetEnvironmentVariable("CASCADED_VIEWPORT_ACTION") != "draw")
            return null;
        var graph = frame.Graph;
        var device = frame.Device;
        var color = frame.Color;
        var nested = Pass.New(color, color, Attachment.Clear(GraphicsClearValue.ClearColor(0, 0, 0, 1)),
            Attachment.ClearDepthStencil());
        return () =>
        {
            // The native lease is still alive, and the host hasn't inspected
            // or submitted its graph yet. Only callback credentials have expired.
            MustReject(() => _ = frame.Graph);
            MustReject(() => graph.GetPassIndices());
            MustReject(() => device.WaitIdle());
            MustReject(() => Pass.New(color));
            using var other = GPUGraph.Create();
            MustReject(() => other.Rast(nested));
            if (other.GetPassIndices().Length != 0)
                throw new InvalidOperationException("Attachment escaped its callback");
            EngineLog.Write("viewport-return-guard passed");
        };
    }
}
