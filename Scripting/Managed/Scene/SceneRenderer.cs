using System;
using System.Collections.Generic;
using System.Linq;
using System.Numerics;
using System.Runtime.InteropServices;
using Scripting.Generated.Bindings;
using Scripting.Generated.Bindings.Cawindow;
using Scripting.Generated.Bindings.GraphicsBackend;
using Scripting.Managed.Assets;

namespace Scripting.Managed.Scene
{
    internal sealed class SceneRenderer : IDisposable
    {
        private readonly ScriptRenderBackend m_Backend;
        private readonly IWindow m_Window;
        private readonly Vector3 m_ClearColor;
        private ScriptRenderTarget m_OffscreenTarget;
        private ScriptRenderTarget m_WindowTarget;
        private ScriptRenderTarget m_CaptureTarget;
        private ScriptRenderGraph m_Graph;
        private readonly Dictionary<string, float[]> meshCache = new(StringComparer.Ordinal);
        private int m_RenderedEntities;
        private int m_RenderedVertices;
        private int m_ShaderGroups;
        private bool m_Disposed;

        internal SceneRenderer(ScriptRenderBackend backend, IWindow window, ScriptRenderTarget offscreenTarget,
            Vector3? clearColor = null)
        {
            m_Backend = backend;
            m_Window = window;
            m_ClearColor = clearColor ?? Vector3.UnitZ;
            m_OffscreenTarget = offscreenTarget;
        }

        /// <summary>图对象地址（读数用；图不存在时 0）。</summary>
        internal ulong GraphSelf => m_Graph == null ? 0UL : (ulong)(long)m_Graph.NativeSelf;

        /// <summary>图的对象句柄（读数用；图不存在时 0）。</summary>
        internal ulong GraphToken => m_Graph == null ? 0UL : m_Graph.Token;

        /// <summary>离屏捕获纹理地址（读数用；未建图时 0）。</summary>
        internal ulong CaptureSelf => m_CaptureTarget == null ? 0UL : m_CaptureTarget.CaptureTextureSelf;

        /// <summary>离屏捕获纹理的对象句柄（读数用；未建图时 0）。</summary>
        internal ulong CaptureToken => m_CaptureTarget == null ? 0UL : m_CaptureTarget.CaptureTextureToken;

        internal uint PassCount => m_Graph == null ? 0u : m_Graph.GetPassCount();

        internal int PresentCount => m_Graph == null ? 0 : m_Graph.PresentCount;

        internal uint CaptureWidth => m_CaptureTarget == null ? 0u : m_CaptureTarget.GetWidth();

        internal uint CaptureHeight => m_CaptureTarget == null ? 0u : m_CaptureTarget.GetHeight();

        /// <summary>最近一次翻译进图里的实体数（带 MeshRenderer 的那些）。</summary>
        internal int RenderedEntities => m_RenderedEntities;

        /// <summary>最近一次翻译进图里的三角形流顶点总数。</summary>
        internal int RenderedVertices => m_RenderedVertices;
        internal int GeometryUploads { get; private set; }
        internal int MeshReads { get; private set; }

        /// <summary>最近一次翻译出来的着色器分组数（= 图里 pass 数的一半）。</summary>
        internal int ShaderGroups => m_ShaderGroups;

        /// <summary>第一个被翻译顶点的位置分量（读数用：证明 Position / Scale 真施加到了顶点上）。</summary>
        internal float FirstVertexX;
        internal float FirstVertexY;
        internal float FirstVertexZ;


        private sealed record Draw(string Id, string Name, string Shader, string Geometry, float[] Vertices,
            Matrix4x4 Model, Vector4 Tint);

        private sealed class BufferEntry : IDisposable
        {
            internal ScriptBuffer Buffer;
            internal byte[] Bytes;
            internal float[] ImmutableMesh;
            public void Dispose() => Buffer?.Dispose();
        }

        private readonly Dictionary<string, BufferEntry> buffers = new(StringComparer.Ordinal);
        private readonly List<ScriptShaderStruct> parameters = new();
        private List<(string, string, ScriptBuffer)> layout;
        private const string CameraBuffer = "view";

        internal bool Render(Scene scene, ScriptTaskScope activation, out string error, out bool submitted)
            => Render(scene, activation.DataGate, activation.Token, () => SceneRuntime.CurrentView(scene), out error, out submitted);

        internal bool Render(Scene scene, SceneView view, ScriptRenderTarget target, object gate, out string error, out bool submitted)
        {
            SetTarget(target);
            return Render(scene, gate, default, () => view, out error, out submitted);
        }

        private bool Render(Scene scene, object gate, System.Threading.CancellationToken token,
            Func<SceneView> viewSource, out string error, out bool submitted)
        {
            error = string.Empty;
            submitted = false;
            try
            {
                SceneView view;
                List<Draw> draws;
                lock (gate)
                {
                    if (token.IsCancellationRequested) return true;
                    view = viewSource();
                    draws = Snapshot(scene, out error);
                }
                m_RenderedEntities = draws.Count;
                m_RenderedVertices = draws.Sum(d => d.Vertices.Length / 6);
                m_ShaderGroups = draws.Select(d => d.Shader).Distinct().Count();
                if (draws.Count == 0)
                {
                    FirstVertexX = FirstVertexY = FirstVertexZ = 0;
                }
                else
                {
                    var first = draws[0];
                    var point = Vector3.Transform(new(first.Vertices[0], first.Vertices[1], first.Vertices[2]), first.Model);
                    (FirstVertexX, FirstVertexY, FirstVertexZ) = (point.X, point.Y, point.Z);
                }
                if (!EnsureTargets()) return true;
                Update(draws, view.ViewProjection(CaptureWidth, CaptureHeight));
                if (m_Backend.SubmitGraph(m_Graph) != 0) throw new SceneRenderException(m_Backend.GetLastError());
                m_Backend.WaitIdle();
                submitted = true;
                if (draws.Count == 0 && error.Length != 0)
                {
                    error = "场景渲染：" + error;
                    return false;
                }
                return true;
            }
            catch (Exception ex)
            {
                error = "场景渲染：" + ex.Message;
                return false;
            }
        }

        private readonly Dictionary<string, bool> shaderAvailability = new(StringComparer.Ordinal);

        private List<Draw> Snapshot(Scene scene, out string diagnostics)
        {
            List<Draw> draws = new();
            var missing = new HashSet<string>(StringComparer.Ordinal);
            diagnostics = string.Empty;
            if (scene == null) return draws;
            foreach (Entity entity in scene.Entities)
            {
                if (entity == null) throw new SceneRenderException("Null scene entity");
                if (entity.MeshRenderer is not MeshRenderer renderer) continue;
                string source = renderer.MeshPath;
                if (renderer.GeometryError() is string invalid)
                    throw new SceneRenderException($"Entity {entity.Name} ({entity.Id}), mesh '{source}': {invalid}");
                float[] vertices;
                if (source == null)
                {
                    vertices = new float[18];
                    for (int i = 0; i < 3; ++i)
                    {
                        Array.Copy(renderer.Vertices, i * 3, vertices, i * 6, 3);
                        Array.Fill(vertices, 1f, i * 6 + 3, 3);
                    }
                }
                else if (!meshCache.TryGetValue(source, out vertices))
                {
                    try { vertices = AssetDatabase.Current.ReadMeshTriangles(source); }
                    catch (Exception ex) { throw new SceneRenderException($"Entity {entity.Name} ({entity.Id}), mesh {source}: {ex.Message}", ex); }
                    meshCache[source] = vertices;
                    ++MeshReads;
                }
                if (vertices.Length == 0) continue;
                var tint = SceneRuntime.SelfTestMode == "bad-color" ? Vector3.UnitZ : SceneView.Vector(renderer.Color);
                var reference = ShaderReference.Parse(renderer.ShaderPath);
                if (reference is { Library: "Project", Entry: "Shaders/Test/TestSimpleTriangle" })
                    reference = new("Project", "Shaders/SceneColor");
                string shader = reference.ToString();
                if (!shaderAvailability.TryGetValue(shader, out bool available))
                    shaderAvailability[shader] = available = m_Backend.FindRootStructData(shader) != null;
                if (!available)
                {
                    missing.Add($"Entity {entity.Name} ({entity.Id}), shader '{reference.Library}::{reference.Entry}': 着色器路径没有登记");
                    continue;
                }
                draws.Add(new(entity.Id, entity.Name, shader, source == null ? "inline:" + entity.Id : "mesh:" + source,
                    vertices, SceneView.Model(entity.Transform ?? Transform.Identity()), new Vector4(tint, 1)));
            }
            diagnostics = string.Join("\n", missing);
            return draws;
        }

        internal void SetTarget(ScriptRenderTarget target)
        {
            if (m_OffscreenTarget == target) return;
            ReleaseTargets();
            m_OffscreenTarget = target;
        }

        private bool EnsureTargets()
        {
            if (m_OffscreenTarget != null)
            {
                m_CaptureTarget = m_OffscreenTarget;
                return CaptureWidth > 0 && CaptureHeight > 0;
            }
            var (width, height) = m_Window.GetWindowSize();
            if (width <= 0 || height <= 0) return false;
            if (m_WindowTarget != null && m_WindowTarget.Width == width && m_WindowTarget.Height == height &&
                m_CaptureTarget != null) return true;
            ReleaseTargets();
            m_WindowTarget = m_Backend.GetWindowTarget(m_Window) ?? throw new SceneRenderException(m_Backend.GetLastError());
            m_CaptureTarget = m_Backend.CreateCaptureTarget(m_WindowTarget.Width, m_WindowTarget.Height)
                ?? throw new SceneRenderException(m_Backend.GetLastError());
            return true;
        }

        private void Update(List<Draw> draws, Matrix4x4 viewProjection)
        {
            var next = new List<(string, string, ScriptBuffer)>();
            var used = new HashSet<string>();
            var writes = new List<(BufferEntry Entry, byte[] Bytes, bool Geometry)>();
            void UpdateBuffer(string key, ReadOnlySpan<byte> bytes, uint stride, EBufferUsage usage)
            {
                if (!used.Add(key)) return;
                if (!buffers.TryGetValue(key, out var entry) || entry.Buffer.Descriptor.count * stride != (ulong)bytes.Length)
                {
                    var descriptor = new GPUBufferDescriptor { count = (ulong)bytes.Length / stride, stride = stride };
                    var buffer = m_Backend.CreateBuffer(descriptor, usage | EBufferUsage.eDataDst)
                        ?? throw new SceneRenderException(m_Backend.GetLastError());
                    entry?.Dispose();
                    buffers[key] = entry = new BufferEntry { Buffer = buffer };
                }
                if (bytes.SequenceEqual(entry.Bytes)) return;
                writes.Add((entry, bytes.ToArray(), usage == EBufferUsage.eVertexBuffer));
            }

            Matrix4x4 matrix = Matrix4x4.Transpose(viewProjection);
            if (draws.Count > 0)
                UpdateBuffer(CameraBuffer, MemoryMarshal.AsBytes(MemoryMarshal.CreateReadOnlySpan(ref matrix, 1)), 64, EBufferUsage.eStructuredBuffer);
            Span<float> objectValues = stackalloc float[20];
            foreach (var draw in draws)
            {
                if (buffers.TryGetValue(draw.Geometry, out var cached) && ReferenceEquals(cached.ImmutableMesh, draw.Vertices))
                    used.Add(draw.Geometry);
                else
                {
                    UpdateBuffer(draw.Geometry, MemoryMarshal.AsBytes(draw.Vertices.AsSpan()), 24, EBufferUsage.eVertexBuffer);
                }
                var model = Matrix4x4.Transpose(draw.Model);
                MemoryMarshal.Write(MemoryMarshal.AsBytes(objectValues), in model);
                draw.Tint.CopyTo(objectValues[16..]);
                UpdateBuffer("object:" + draw.Id, MemoryMarshal.AsBytes(objectValues), 80, EBufferUsage.eStructuredBuffer);
                next.Add((draw.Id, draw.Shader, buffers[draw.Geometry].Buffer));
            }
            if (writes.Count > 0)
            {
                using var upload = GPUGraph.Create();
                foreach (var write in writes) ScriptUpload.ScheduleData(upload, write.Entry.Buffer.Handle, write.Bytes);
                m_Backend.Native.ExecuteGraph(upload);
                m_Backend.Native.WaitIdle();
                foreach (var write in writes)
                {
                    write.Entry.Bytes = write.Bytes;
                    if (write.Geometry) ++GeometryUploads;
                }
                foreach (var draw in draws)
                {
                    if (!draw.Geometry.StartsWith("mesh:", StringComparison.Ordinal)) continue;
                    var mesh = buffers[draw.Geometry];
                    mesh.ImmutableMesh = draw.Vertices;
                    mesh.Bytes = null;
                }
            }
            if (layout == null || !next.SequenceEqual(layout))
            {
                ReleaseGraph();
                m_Graph = m_Backend.CreateGraph() ?? throw new SceneRenderException(m_Backend.GetLastError());
                if (m_WindowTarget != null) AddView(m_WindowTarget, "WindowDepth", draws);
                AddView(m_CaptureTarget, "CaptureDepth", draws);
                if (m_WindowTarget != null && m_Graph.Present(m_WindowTarget) != 0)
                    throw new SceneRenderException(m_Graph.GetLastError());
                layout = next;
            }
            ReleaseUnused(used);
        }

        private void AddView(ScriptRenderTarget target, string depthName, List<Draw> draws)
        {
            if (draws.Count == 0)
            {
                m_Graph.AddSceneClear(target, m_ClearColor);
                return;
            }
            var depth = ImageHandle.FromName(depthName);
            m_Graph.Native.AllocImage(depth, new GPUTextureDescriptor { format = ETextureFormat.E_D32_SFLOAT,
                textureType = ETextureType.e2D, width = target.Width, height = target.Height,
                layers = 1, mipLevels = 1, samples = EMultiSampleCount.e1 });
            bool clear = true;
            foreach (var group in draws.GroupBy(d => d.Shader))
            {
                var root = m_Backend.FindRootStructData(group.Key);
                foreach (var draw in group)
                {
                    string context = $"Entity {draw.Name} ({draw.Id}), shader '{group.Key}'";
                    if (root == null) throw new SceneRenderException(context + ": 着色器路径没有登记");
                    var block = root.m_SubStructReferences?.FirstOrDefault(r => r.m_Name == "sceneParams") ?? default;
                    if (string.IsNullOrEmpty(block.m_StructTypeName)) throw new SceneRenderException(context + ": missing sceneParams");
                    var param = m_Backend.CreateShaderStruct(new ShaderReference(ShaderReference.Parse(group.Key).Library, block.m_StructTypeName).ToString()) ?? throw new SceneRenderException(context + ": " + m_Backend.GetLastError());
                    parameters.Add(param);
                    if (param.SetBuffer("camera", buffers[CameraBuffer].Buffer) != 0 ||
                        param.SetBuffer("objectData", buffers["object:" + draw.Id].Buffer) != 0)
                        throw new SceneRenderException(context + ": " + param.GetLastError());
                    if (m_Graph.AddSceneDraw(target, depth, clear, m_ClearColor, group.Key, buffers[draw.Geometry].Buffer, param) != 0)
                        throw new SceneRenderException(context + ": " + m_Graph.GetLastError());
                    clear = false;
                }
            }
        }

        private void ReleaseUnused(HashSet<string> used)
        {
            foreach (string key in buffers.Keys.Where(k => !used.Contains(k)).ToArray())
            {
                buffers[key].Dispose();
                buffers.Remove(key);
            }
        }

        private void ReleaseGraph()
        {
            layout = null;
            m_Graph?.Dispose();
            m_Graph = null;
            foreach (var param in parameters) param.Dispose();
            parameters.Clear();
        }

        private void ReleaseTargets()
        {
            ReleaseGraph();
            if (m_OffscreenTarget == null) m_CaptureTarget?.Dispose();
            m_CaptureTarget = null;
            m_WindowTarget?.Dispose();
            m_WindowTarget = null;
        }

        public void Dispose()
        {
            if (m_Disposed) return;
            m_Disposed = true;
            ReleaseTargets();
            ReleaseUnused(new());
            meshCache.Clear();
        }
    }
}
