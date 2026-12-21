using System;
using System.Collections.Generic;
using Scripting.Generated.Bindings;
using Scripting.Generated.Bindings.GraphicsBackend;

namespace Scripting.Managed;

internal static partial class GraphBuilderProbe
{
    // The native tester executes the same old graph before and after a replacement.
    // Each recording therefore retains its own target and sampled image until drop/done.
    private sealed class DualFrame : IDisposable
    {
        internal GPUGraph Graph;
        internal GPUTexture Target, Albedo;
        internal ulong Stride;

        internal string Readings(string prefix) =>
            $" {prefix}Graph={Graph.NativeSelf} {prefix}Target={Target.NativeSelf} {prefix}Stride={Stride}";

        public void Dispose()
        {
            Graph?.Dispose();
            Target?.Dispose();
            Albedo?.Dispose();
        }
    }

    private sealed class DualSide(string name, byte red) : IDisposable
    {
        private readonly List<DualFrame> frames = new();
        internal IntPtr Owner { get; private set; }
        internal int Count => frames.Count;
        internal DualFrame Latest => frames[^1];

        private CRenderBackend Open()
        {
            var device = Host.OpenNamedRenderBackend(name) ?? throw new InvalidOperationException($"Missing {name}");
            if (Owner == 0) Owner = device.NativeSelf;
            if (Owner == device.NativeSelf) return device;
            device.Dispose();
            throw new InvalidOperationException($"Owner changed for {name}");
        }

        internal void CheckAbsent()
        {
            using var device = Host.OpenNamedRenderBackend(name);
            if (device != null) throw new InvalidOperationException($"Retired {name} is still registered");
        }

        internal void Prepare()
        {
            using var device = Open();
            // Dispose each submitted graph immediately. Alternate named owners
            // in both orders and ensure a zero-work call never inherits a result.
            using (var probe = Storage(device, 4))
            {
                using (var write = device.CreateRecordingGraph())
                {
                    write.ScheduleData(BufferHandle.FromGPUBuffer(probe), new byte[] { red, 1, 2, 3 }, 0, true);
                    var accepted = device.ExecuteGraphWithResult(write);
                    if (accepted.status != GraphStatus.Success || accepted.error != GraphError.None || accepted.submissions != 1)
                        throw new InvalidOperationException($"Upload on {name}: {accepted.status}/{accepted.error}/{accepted.submissions}");
                }
                using var empty = device.CreateRecordingGraph();
                var result = device.ExecuteGraphWithResult(empty);
                if (result.status != GraphStatus.Empty || result.error != GraphError.None || result.submissions != 0)
                    throw new InvalidOperationException($"Empty on {name}: {result.status}/{result.error}/{result.submissions}");
                EngineLog.Write($"[outcome] {name} managed accepted=1 empty=0");
            }
            var frame = new DualFrame();
            frames.Add(frame);
            var desc = new GPUTextureDescriptor
            {
                width = 1, height = 1, layers = 1, mipLevels = 1, samples = EMultiSampleCount.e1,
                format = ETextureFormat.E_R8G8B8A8_UNORM, textureType = ETextureType.e2D
            };
            frame.Albedo = device.CreateGPUTexture(desc, ETextureAccessType.eSampled | ETextureAccessType.eTransferDst);
            desc.width = 4;
            frame.Target = device.CreateGPUTexture(desc, ETextureAccessType.eRT | ETextureAccessType.eTransferSrc);
            frame.Graph = device.CreateRecordingGraph();
            frame.Graph.ScheduleData(ImageHandle.FromGPUTexture(frame.Albedo), stackalloc byte[] { red, 0, 0, 255 }, 0);
        }

        internal void Record(IGameModules modules, GPUTexture foreign = null)
        {
            using var device = Open();
            var record = modules.Get<Func<CRenderBackend, GPUGraph, ImageHandle, GPUTexture, GPUTexture, ulong>>();
            Latest.Stride = record(device, Latest.Graph, ImageHandle.FromGPUTexture(Latest.Target), Latest.Albedo, foreign);
            EngineLog.Write($"[dual-record] name={name} owner={Owner} red={red} graph={Latest.Graph.NativeSelf}");
        }

        public void Dispose()
        {
            foreach (var frame in frames) frame.Dispose();
            frames.Clear();
        }
    }

    private static DualSide first, second;
    private static ScriptRenderBackend warmedDefault;

    internal static void RecordDual(IGameModules modules, string phase)
    {
        string readings = $"[托管 读数] probe=dual-{phase}";
        switch (phase)
        {
            case "warm":
                if (first != null) throw new InvalidOperationException("Dual probe already active");
                var vulkan = new DualSide("RenderBackend_Vulkan", 193);
                var d3d12 = new DualSide("RenderBackend_D3D12", 223);
                (first, second) = Environment.GetEnvironmentVariable("CASCADED_DUAL_FIRST") switch
                {
                    "vulkan" => (vulkan, d3d12),
                    "d3d12" => (d3d12, vulkan),
                    _ => throw new InvalidOperationException("Missing or invalid CASCADED_DUAL_FIRST")
                };
                first.Prepare();
                second.Prepare();
                warmedDefault = ScriptRenderBackend.Current;
                if (first.Owner == second.Owner || warmedDefault.Native.NativeSelf != second.Owner)
                    throw new InvalidOperationException("Expected two owners with the second registered as default");
                first.Record(modules, second.Latest.Albedo);
                second.Record(modules, first.Latest.Albedo);
                readings += first.Latest.Readings("first") + second.Latest.Readings("second");
                break;
            case "new":
            case "retry":
                second.Prepare();
                second.Record(modules);
                readings += first.Latest.Readings("first") + second.Latest.Readings("second");
                break;
            case "drop":
                readings += $" released={second.Count}";
                second.Dispose();
                break;
            case "invalidate":
            case "survive":
                second.CheckAbsent();
                var current = Host.BoundRenderBackend;
                if (!warmedDefault.Native.Disposed || current != null && current.Native.NativeSelf != first.Owner)
                    throw new InvalidOperationException("Retired default backend is still cached");
                if (phase == "survive")
                {
                    first.Prepare();
                    first.Record(modules);
                    readings += first.Latest.Readings("first");
                }
                readings += $" defaultOwner={current?.Native.NativeSelf ?? 0} oldDisposed=1";
                break;
            case "done":
                readings += $" released={(first?.Count ?? 0) + (second?.Count ?? 0)}";
                ReleaseDual();
                break;
            default:
                throw new InvalidOperationException($"Unknown dual probe phase {phase}");
        }
        EngineLog.Write(readings);
    }

    private static void ReleaseDual()
    {
        second?.Dispose();
        first?.Dispose();
        first = second = null;
        warmedDefault = null;
    }
}
