using System;
using System.Runtime.InteropServices;
using Scripting.Generated.Bindings.GraphicsBackend;
using Scripting.Generated.Graph;
using Pass = Scripting.Generated.Graph.RenderPass;
using Attachment = Scripting.Generated.Graph.AttachmentConfig;

namespace Scripting.Managed;

// Only runs on the first marked frame of the isolated viewport experiment.
internal static class ViewportLifetimeProbe
{
    [DllImport("CSharpHost", CallingConvention = CallingConvention.Cdecl)]
    private static extern int FinishViewportUI(nint result);

    private static void MustReject(Action use)
    {
        try { use(); }
        catch (InvalidOperationException) { return; }
        throw new InvalidOperationException("Expired viewport use was accepted");
    }

    internal static Action Retain(ViewportFrame frame)
    {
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
        };
    }

    internal static void DelayReaders()
    {
        var a = new ViewportSlot();
        var b = new ViewportSlot();
        try
        {
            a.Begin();
            a.Reserve(); // postponed UI
            a.Reserve(); // cancelled readback
            a.Seal();
            MustReject(() => a.Retire());
            a.Resolve(ViewportTicket.ReserveUI());
            a.Resolve(null);
            b.Begin();
            b.Seal();
            b.Retire();
            MustReject(() => a.Retire()); // UI graph hasn't been scheduled
            if (!a.Pending || b.Pending || FinishViewportUI(0) != 1)
                throw new InvalidOperationException("Viewport reservations crossed slots");
            a.Retire();
            a.Begin();
            a.Seal();
        }
        finally { a.Release(); b.Release(); }
    }
}
