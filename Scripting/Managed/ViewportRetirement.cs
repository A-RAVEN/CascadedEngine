using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Runtime.InteropServices;
using Scripting.Generated.Bindings.GraphicsBackend;

namespace Scripting.Managed;

// CSharpHost validates the generated graph token before submission. Tickets
// represent actual H2 completion sets, never a predicted frame or fence value.
internal sealed class ViewportTicket : IDisposable
{
    [DllImport("CSharpHost", CallingConvention = CallingConvention.Cdecl)]
    private static extern nint SubmitViewportGraph(nuint graphSelf, ulong token);
    [DllImport("CSharpHost", CallingConvention = CallingConvention.Cdecl)]
    private static extern nint ReserveViewportUI();
    [DllImport("CSharpHost", CallingConvention = CallingConvention.Cdecl)]
    private static extern nint ReserveViewportCapture();
    [DllImport("CSharpHost", CallingConvention = CallingConvention.Cdecl)]
    private static extern int WaitViewportGraph(nint ticket, ulong timeoutNs);
    [DllImport("CSharpHost", CallingConvention = CallingConvention.Cdecl)]
    private static extern void ReleaseViewportGraph(nint ticket);

    private nint handle;
    private ViewportTicket(nint value) => handle = value != 0 ? value :
        throw new InvalidOperationException("Viewport submission or reservation failed");
    internal static ViewportTicket Submit(GPUGraph graph) =>
        new(SubmitViewportGraph((nuint)graph.NativeSelf, (ulong)graph.Token));
    internal static ViewportTicket ReserveCapture() => new(ReserveViewportCapture());
    internal static ViewportTicket ReserveUI() => new(ReserveViewportUI());

    internal int Query(bool wait) => WaitViewportGraph(handle, wait ? ulong.MaxValue : 0);
    public void Dispose()
    {
        if (handle != 0) ReleaseViewportGraph(handle);
        handle = 0;
    }
}

internal sealed class ViewportSlot
{
    internal ScriptRenderTarget Staging;
    internal ScriptRenderGraph Presentation;
    internal ScriptShaderStruct Source;
    internal ScriptRenderGraph EmptyPresentation;
    private readonly List<ViewportTicket> tickets = new(2);
    private bool open;
    private int readers;
    internal void Begin()
    {
        if (open || readers != 0 || tickets.Count != 0)
            throw new InvalidOperationException("Viewport output is still in use");
        open = true;
    }

    internal void Produce(GPUGraph graph) => tickets.Add(ViewportTicket.Submit(graph));

    internal void Reserve()
    {
        if (!open) throw new InvalidOperationException("Reader registration is closed");
        ++readers;
    }

    internal void Seal() => open = false;

    internal void Resolve(ViewportTicket ticket)
    {
        if (readers == 0) throw new InvalidOperationException("Unreserved viewport reader");
        if (ticket != null) tickets.Add(ticket);
        --readers;
    }

    internal bool Pending
    {
        get
        {
            if (open || readers != 0) return true;
            foreach (var ticket in tickets)
            {
                int state = ticket.Query(false);
                if (state == -1) throw new InvalidOperationException("Viewport completion failed");
                if (state != 1) return true;
            }
            return false;
        }
    }

    internal void WaitForCapture()
    {
        foreach (var ticket in tickets)
            if (ticket.Query(true) != 1) throw new InvalidOperationException("Screenshot source unavailable");
    }

    internal long Retire(bool exiting = false)
    {
        if (open || readers != 0)
            throw new InvalidOperationException("Schedule or cancel every viewport consumer before retirement");
        long waitNs = 0;
        foreach (var ticket in tickets)
        {
            int state = ticket.Query(false);
            // Never wait on a cancelled reservation or invent a signal for a
            // failed submission. H2 owns quarantine of accepted commands.
            if (state < 0 && exiting) continue;
            if (state == 0)
            {
                long start = Stopwatch.GetTimestamp();
                state = ticket.Query(true);
                waitNs += Stopwatch.GetElapsedTime(start).Ticks * 100;
            }
            if (state != 1)
                throw new InvalidOperationException(state == -2 ? "UI reader not scheduled" : "Viewport completion failed");
        }
        foreach (var ticket in tickets) ticket.Dispose();
        tickets.Clear();
        return waitNs;
    }

    internal void Release()
    {
        Retire(exiting: true);
        EmptyPresentation?.Dispose();
        Presentation?.Dispose();
        Source?.Dispose();
        Staging?.Dispose();
        EmptyPresentation = Presentation = null;
        Source = null;
        Staging = null;
    }
}
