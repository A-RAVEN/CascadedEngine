using System;
using System.Collections.Generic;
using System.Linq;
using System.Numerics;
using System.Runtime.InteropServices;
using Scripting.Generated.Bindings;
using Scripting.Generated.Bindings.Cawindow;
using Scripting.Generated.Bindings.GraphicsBackend;
using Scripting.Managed.Assets;

using Scripting.Managed;
using Scripting.Managed.Scene;

namespace Cascaded.Samples.Mesh3D
{
    internal sealed class SceneRenderer : IViewportPipeline, IViewportReloadState
    {
        private readonly ScriptRenderBackend m_Backend = ScriptRenderBackend.Current;
        private readonly Dictionary<string, float[]> meshCache = new(StringComparer.Ordinal);
        private readonly EditorSceneCamera camera = new();
        private int generation = -1;
        private int GeometryUploads, MeshReads;
        private ScriptRenderGraph m_Graph;
        private Vector3 m_ClearColor;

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
        private const string CameraBuffer = "view";

        public byte[] SaveViewportState()
        {
            var values = camera.Capture();
            byte[] bytes = new byte[32];
            BitConverter.TryWriteBytes(bytes.AsSpan(), generation);
            MemoryMarshal.AsBytes(values.AsSpan()).CopyTo(bytes.AsSpan(4));
            return bytes;
        }

        public void RestoreViewportState(byte[] bytes)
        {
            if (bytes.Length != 32) return;
            generation = BitConverter.ToInt32(bytes);
            camera.Restore(MemoryMarshal.Cast<byte, float>(bytes.AsSpan(4)).ToArray());
        }

        public bool Render(ViewportFrame frame)
        {
            var scene = frame.GetSceneSnapshot();
            if (generation != frame.DocumentGeneration)
            {
                ReleaseUnused(new());
                meshCache.Clear();
                GeometryUploads = MeshReads = 0;
                if (frame.Purpose == ViewportPurpose.Preview)
                    camera.Fit(scene, (float)frame.Width / frame.Height);
                generation = frame.DocumentGeneration;
            }
            if (scene == null && frame.Purpose == ViewportPurpose.Game) return false;
            SceneView view;
            if (frame.Purpose == ViewportPurpose.Preview)
            {
                camera.Navigate(frame.Pointer, frame.Height);
                view = camera.View();
                m_ClearColor = new Vector3(59, 65, 69) / 255f;
            }
            else
            {
                view = SceneRuntime.SelectedCameraId is string id ? SceneView.FromEntity(scene, id) : SceneView.Compatibility;
                m_ClearColor = Vector3.UnitZ;
            }
            var draws = Snapshot(scene, out string diagnostic);
            if (diagnostic.Length != 0)
            {
                if (draws.Count == 0) throw new SceneRenderException(diagnostic);
                frame.Diagnostic = diagnostic;
            }
            Update(frame, draws, view.ViewProjection(frame.Width, frame.Height));
            if (m_Backend.SubmitGraph(m_Graph) != 0) throw new SceneRenderException(m_Backend.GetLastError());
            m_Backend.WaitIdle();
            if (frame.Purpose == ViewportPurpose.Game && (Environment.GetEnvironmentVariable("CASCADED_SCENE_MESH_PHASE") != null ||
                Environment.GetEnvironmentVariable("CASCADED_CSHARP_SCENE_PROBE") == "1" ||
                Environment.GetEnvironmentVariable("CASCADED_SCOPED_TASK_TEST") == "1"))
            {
                var point = Vector3.Zero;
                if (draws.Count > 0)
                {
                    var draw = draws[0];
                    point = Vector3.Transform(new(draw.Vertices[0],draw.Vertices[1],draw.Vertices[2]), draw.Model);
                }
                EngineLog.Write($"[托管 读数] probe=mesh-sample rendered={draws.Count} vertices={draws.Sum(d => d.Vertices.Length / 6)} " +
                    $"meshReads={MeshReads} geometryUploads={GeometryUploads} shaderGroups={draws.Select(d => d.Shader).Distinct().Count()} " +
                    $"v0xMicros={Math.Round(point.X*1000000)} v0yMicros={Math.Round(point.Y*1000000)} v0zMicros={Math.Round(point.Z*1000000)}");
            }
            return true;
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
                var tint = Environment.GetEnvironmentVariable("CASCADED_CSHARP_SCENE_SELFTEST") == "bad-color" ? Vector3.UnitZ : SceneView.Vector(renderer.Color);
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

        private void Update(ViewportFrame frame, List<Draw> draws, Matrix4x4 viewProjection)
        {
            var used = new HashSet<string>();
            var writes = new List<(BufferEntry Entry, byte[] Bytes, bool Geometry)>();
            void UpdateBuffer(string key, ReadOnlySpan<byte> bytes, uint stride, EBufferUsage usage)
            {
                if (!used.Add(key)) return;
                if (!buffers.TryGetValue(key, out var entry) || entry.Buffer.GetDescriptor().count * stride != (ulong)bytes.Length)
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
            }
            if (writes.Count > 0)
            {
                foreach (var write in writes) m_Backend.UploadBuffer(write.Entry.Buffer, write.Bytes);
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
            ReleaseGraph();
            m_Graph = m_Backend.CreateGraph() ?? throw new SceneRenderException(m_Backend.GetLastError());
            AddView(frame, "depth", draws);
            ReleaseUnused(used);
        }

        private void AddView(ViewportFrame frame, string depthName, List<Draw> draws)
        {
            if (draws.Count == 0)
            {
                frame.Clear(m_Graph, new Vector4(m_ClearColor, 1));
                return;
            }
            m_Graph.SetPositionColorStream("vertices", 24, 0, 12);
            m_Graph.AllocateImage(depthName, new GPUTextureDescriptor { format = ETextureFormat.E_D32_SFLOAT,
                textureType = ETextureType.e2D, width = frame.Width, height = frame.Height,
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
                    if (m_Graph.AddDraw(frame, group.Key, "vertices", buffers[draw.Geometry].Buffer, depthName,
                        clear ? EAttachmentLoadOp.eClear : EAttachmentLoadOp.eLoad, EAttachmentStoreOp.eStore,
                        new Vector4(m_ClearColor, 1), "sceneParams", param) != 0)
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
            m_Graph?.Dispose();
            m_Graph = null;
            foreach (var param in parameters) param.Dispose();
            parameters.Clear();
        }

        public void Dispose()
        {
            ReleaseGraph();
            ReleaseUnused(new());
            meshCache.Clear();
        }
    }
}
