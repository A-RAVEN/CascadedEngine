using System;
using System.Numerics;
using System.Runtime.InteropServices;
using Scripting.Generated.Bindings.GraphicsBackend;
using Scripting.Managed;

public sealed class WindowPanelFixture : IGameScript, IProjectRendering
{
    public void RegisterPipelines(RenderPipelines pipelines) =>
        pipelines.Register(ViewportPurpose.Preview, () => new Triangle());
    public void OnEngineReady() { }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update) { }

    private sealed class Triangle : IViewportPipeline
    {
        public bool Render(ViewportFrame frame)
        {
            var device = ScriptRenderBackend.Current;
            using var graph = device.CreateGraph();
            float[] vertices = { -.25f,-.25f,0,1,0,0, .25f,-.25f,0,1,0,0, 0,.5f,0,1,0,0 };
            if (graph.AddBuffer("vertices", new GPUBufferDescriptor { count = 3, stride = 24 },
                    MemoryMarshal.AsBytes(vertices.AsSpan()).ToArray()) != 0 ||
                graph.SetPositionColorStream("vertices", 24, 0, 12) != 0 ||
                frame.AddTrianglePass(graph, "Shaders/Test/TestSimpleTriangle", "vertices", "vertices", 3,
                    new Vector4(0,.5f,0,1)) != 0 || device.SubmitGraph(graph) != 0)
                throw new Exception(graph.GetLastError() + device.GetLastError());
            var mode = Environment.GetEnvironmentVariable("CASCADED_VIEWPORT_ACTION");
            if (mode == "partial") throw new Exception("Rejected after submission");
            return mode != "skip";
        }
        public void Dispose() { }
    }
}
