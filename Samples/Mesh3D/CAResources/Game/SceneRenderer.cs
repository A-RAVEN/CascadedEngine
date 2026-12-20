using System;
using System.Collections.Generic;
using System.Linq;
using System.Numerics;
using System.Runtime.InteropServices;
using Scripting.Generated.Bindings;
using Scripting.Generated.Graph;
using Gfx = Scripting.Generated.Bindings.GraphicsBackend;
using SceneColor = Cascaded.Samples.Mesh3D.Shaders.SceneColor;
using SceneParams = Cascaded.Samples.Mesh3D.Shaders.SceneColorV2.SceneParams;
using CameraData = Cascaded.Samples.Mesh3D.Shaders.CameraData;
using SceneObject = Cascaded.Samples.Mesh3D.Shaders.SceneObject;
using Scripting.Managed.Assets;

using Scripting.Managed;
using Scripting.Managed.Scene;

namespace Cascaded.Samples.Mesh3D
{
    internal readonly record struct MeshItem(Entity Source, Matrix4x4 Model, Vector3 Color, string Error = null);
    internal delegate IEnumerable<MeshItem> MeshQuery(Scene snapshot, int generation);

    internal sealed class SceneRenderer(MeshQuery query = null) : IViewportPipeline, IViewportReloadState
    {
        private readonly Dictionary<string, (float[] Vertices, uint[] Indices)> meshCache = new(StringComparer.Ordinal);
        private static readonly uint[] Triangle = { 0, 1, 2 };
        private readonly EditorSceneCamera camera = new();
        private int generation = -1;
        private int GeometryUploads, MeshReads;
        private Vector3 m_ClearColor;

        private sealed record Draw(string Id, string Name, string Shader, string Geometry, float[] Vertices, uint[] Indices,
            Matrix4x4 Model, Vector4 Tint, Material Binding);

        // This renderer belongs to a single viewport. Only parameters depend on a library generation.
        private readonly record struct BufferKey(string Slot, ShaderReference Type = default, ulong Version = 0,
            bool Typed = false);
        private sealed record Material(ShaderReference Type, ulong Version, SceneColor.SceneParameters.Binding Legacy)
        {
            internal BufferKey Camera => new("view", Type, Version, Legacy == null);
            internal BufferKey ObjectData(string id) => new("object:" + id, Type, Version, Legacy == null);
        }

        private sealed class BufferEntry : IDisposable
        {
            internal Gfx.GPUBuffer Buffer;
            internal byte[] Bytes;
            internal float[] ImmutableMesh;
            public void Dispose() => Buffer?.Dispose();
        }

        private sealed class TypedEntry<T>(Gfx.ShaderBuffer<T> buffer) : IDisposable where T : unmanaged
        {
            internal readonly Gfx.ShaderBuffer<T> Buffer = buffer;
            internal T? Uploaded;
            public void Dispose() => Buffer.Dispose();
        }

        private readonly Dictionary<BufferKey, BufferEntry> buffers = new();
        private readonly Dictionary<BufferKey, TypedEntry<CameraData>> cameras = new();
        private readonly Dictionary<BufferKey, TypedEntry<SceneObject>> objects = new();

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
            var draws = Snapshot(frame.Device, scene, out string diagnostic, out bool shaderFailure);
            if (diagnostic.Length != 0)
            {
                if (draws.Count == 0 && shaderFailure) throw new SceneRenderException(diagnostic);
                frame.Diagnostic = diagnostic;
            }
            Update(frame, draws, view.ViewProjection(frame.Width, frame.Height));
            if (frame.Purpose == ViewportPurpose.Game && (Environment.GetEnvironmentVariable("CASCADED_SCENE_MESH_PHASE") != null ||
                Environment.GetEnvironmentVariable("CASCADED_CSHARP_SCENE_PROBE") == "1" ||
                Environment.GetEnvironmentVariable("CASCADED_SCOPED_TASK_TEST") == "1"))
            {
                var point = Vector3.Zero;
                if (draws.Count > 0)
                {
                    var draw = draws[0];
                    int first = checked((int)draw.Indices[0] * 6);
                    point = Vector3.Transform(new(draw.Vertices[first],draw.Vertices[first+1],draw.Vertices[first+2]), draw.Model);
                }
                EngineLog.Write($"[托管 读数] probe=mesh-sample rendered={draws.Count} vertices={draws.Sum(d => d.Indices.Length)} " +
                    $"meshReads={MeshReads} geometryUploads={GeometryUploads} shaderGroups={draws.Select(d => d.Shader).Distinct().Count()} " +
                    $"v0xMicros={Math.Round(point.X*1000000)} v0yMicros={Math.Round(point.Y*1000000)} v0zMicros={Math.Round(point.Z*1000000)}");
            }
            return true;
        }

        private static (Material Binding, string Error) Resolve(
            Gfx.CRenderBackend device, ShaderReference reference)
        {
            try
            {
                var root = device.FindShaderRootStructData(reference.ToString());
                if (root == null) return (null, "着色器路径没有登记");
                const string name = SceneColor.SceneParameters.Name;
                var block = root.m_SubStructReferences?.FirstOrDefault(r => r.m_Name == name) ?? default;
                if (string.IsNullOrEmpty(block.m_StructTypeName)) return (null, $"missing {name}");
                var type = new ShaderReference(reference.Library, block.m_StructTypeName);
                // Keep the project's original key check, including its reimport and drift diagnostics.
                var verified = new SceneColor.SceneParameters.Binding(device, type);
                using var current = device.CreateShaderStruct(type.ToString());
                ulong version = current.GetLayoutGeneration();
                // The generated factory resolves one declared module. Other compatible
                // shaders may use the same type name at an entirely different path.
                if (version == 0 || reference.Entry != "Shaders/SceneColor" ||
                    type.Entry != SceneColor.SceneParameters.TypeName)
                    return (new Material(type, version, verified), null);

                // Verify the generated declaration before including this shader in the snapshot.
                using var blockCheck = SceneParams.Create(device, type.Library);
                return (new Material(type, version, null), null);
            }
            catch (Gfx.CRenderBackendException error) { return (null, error.Message); }
            catch (Gfx.ShaderStructException error) { return (null, error.Message); }
            catch (InvalidOperationException error) { return (null, error.Message); }
        }

        private static IEnumerable<MeshItem> Original(Scene scene)
        {
            foreach (var entity in scene.Entities)
            {
                if (entity == null) throw new SceneRenderException("Null scene entity");
                if (entity.MeshRenderer is MeshRenderer renderer)
                    yield return new(entity, SceneView.Model(entity.Transform ?? Transform.Identity()), SceneView.Vector(renderer.Color));
            }
        }

        private List<Draw> Snapshot(Gfx.CRenderBackend device, Scene scene, out string diagnostics, out bool shaderFailure)
        {
            shaderFailure = false;
            List<Draw> draws = new();
            // The binding borrows this viewport's device. Share it only within this snapshot.
            var bindings = new Dictionary<string, (Material Binding, string Error)>(StringComparer.Ordinal);
            var missing = new HashSet<string>(StringComparer.Ordinal);
            diagnostics = string.Empty;
            var items = query != null ? query(scene, generation) : scene == null ? Array.Empty<MeshItem>() : Original(scene);
            foreach (var item in items)
            {
                if (item.Error != null) { missing.Add(item.Error); continue; }
                Entity entity = item.Source;
                MeshRenderer renderer = entity.MeshRenderer;
                string source = renderer.MeshPath;
                if (renderer.GeometryError() is string invalid)
                    throw new SceneRenderException($"Entity {entity.Name} ({entity.Id}), mesh '{source}': {invalid}");
                (float[] Vertices, uint[] Indices) mesh;
                if (source == null)
                {
                    mesh = (new float[18], Triangle);
                    for (int i = 0; i < 3; ++i)
                    {
                        Array.Copy(renderer.Vertices, i * 3, mesh.Vertices, i * 6, 3);
                        Array.Fill(mesh.Vertices, 1f, i * 6 + 3, 3);
                    }
                }
                else if (!meshCache.TryGetValue(source, out mesh))
                {
                    try { mesh = AssetDatabase.Current.ReadIndexedMesh(source); }
                    catch (Exception ex) { throw new SceneRenderException($"Entity {entity.Name} ({entity.Id}), mesh {source}: {ex.Message}", ex); }
                    meshCache[source] = mesh;
                    ++MeshReads;
                }
                if (mesh.Indices.Length == 0) continue;
                var tint = Environment.GetEnvironmentVariable("CASCADED_CSHARP_SCENE_SELFTEST") == "bad-color" ? Vector3.UnitZ : item.Color;
                var reference = ShaderReference.Parse(renderer.ShaderPath);
                if (reference is { Library: "Project", Entry: "Shaders/Test/TestSimpleTriangle" })
                    reference = new("Project", "Shaders/SceneColor");
                string shader = reference.ToString();
                if (!bindings.TryGetValue(shader, out var resolved))
                    bindings[shader] = resolved = Resolve(device, reference);
                if (resolved.Binding == null)
                {
                    shaderFailure = true;
                    missing.Add($"Entity {entity.Name} ({entity.Id}), shader '{reference.Library}::{reference.Entry}': {resolved.Error}");
                    continue;
                }
                draws.Add(new(entity.Id, entity.Name, shader, source == null ? "inline:" + entity.Id : "mesh:" + source,
                    mesh.Vertices, mesh.Indices, item.Model, new Vector4(tint, 1),
                    resolved.Binding));
            }
            diagnostics = string.Join("\n", missing);
            return draws;
        }

        private void Update(ViewportFrame frame, List<Draw> draws, Matrix4x4 viewProjection)
        {
            var used = new HashSet<BufferKey>();
            var writes = new List<(BufferEntry Entry, byte[] Bytes, bool Geometry)>();
            var typedWrites = new List<(Action<Gfx.GPUGraph> Schedule, Action Commit)>();
            void UpdateBuffer(BufferKey key, ReadOnlySpan<byte> bytes, uint stride, EBufferUsage usage)
            {
                if (!used.Add(key)) return;
                if (!buffers.TryGetValue(key, out var entry) || entry.Buffer.GetDescriptor().count * stride != (ulong)bytes.Length)
                {
                    var buffer = frame.Device.CreateGPUBuffer(usage | EBufferUsage.eDataDst, (ulong)bytes.Length / stride, stride);
                    entry?.Dispose();
                    buffers[key] = entry = new BufferEntry { Buffer = buffer };
                }
                if (bytes.SequenceEqual(entry.Bytes)) return;
                writes.Add((entry, bytes.ToArray(), usage == EBufferUsage.eVertexBuffer));
            }

            void UpdateTyped<T>(BufferKey key, Dictionary<BufferKey, TypedEntry<T>> cache, T value,
                Func<Gfx.CRenderBackend, string, ulong, Gfx.ShaderBuffer<T>> create) where T : unmanaged
            {
                if (!used.Add(key)) return;
                if (!cache.TryGetValue(key, out var entry))
                    cache[key] = entry = new TypedEntry<T>(create(frame.Device, key.Type.Library, 1));
                if (entry.Uploaded is T previous && previous.Equals(value)) return;
                typedWrites.Add((graph => graph.ScheduleData(entry.Buffer, [value]), () => entry.Uploaded = value));
            }

            foreach (var draw in draws)
            {
                var vertices = new BufferKey(draw.Geometry);
                var indices = new BufferKey("indices:" + draw.Geometry);
                if (buffers.TryGetValue(vertices, out var cached) && ReferenceEquals(cached.ImmutableMesh, draw.Vertices))
                {
                    used.Add(vertices);
                    used.Add(indices);
                }
                else
                {
                    UpdateBuffer(vertices, MemoryMarshal.AsBytes(draw.Vertices.AsSpan()), Mesh.VertexStride, EBufferUsage.eVertexBuffer);
                    UpdateBuffer(indices, MemoryMarshal.AsBytes(draw.Indices.AsSpan()), sizeof(uint), EBufferUsage.eIndexBuffer);
                }
                var cameraKey = draw.Binding.Camera;
                var objectKey = draw.Binding.ObjectData(draw.Id);
                if (draw.Binding.Legacy == null)
                {
                    UpdateTyped(cameraKey, cameras, CameraData.Create(viewProjection), SceneParams.CreateCamera);
                    UpdateTyped(objectKey, objects, SceneObject.Create(draw.Model, draw.Tint), SceneParams.CreateObjectData);
                }
                else
                {
                    var view = SceneColor.CameraData.Create(viewProjection);
                    UpdateBuffer(cameraKey, MemoryMarshal.AsBytes(MemoryMarshal.CreateReadOnlySpan(ref view, 1)),
                        SceneColor.CameraData.Stride, EBufferUsage.eStructuredBuffer);
                    var data = SceneColor.SceneObject.Create(draw.Model, draw.Tint);
                    UpdateBuffer(objectKey, MemoryMarshal.AsBytes(MemoryMarshal.CreateReadOnlySpan(ref data, 1)),
                        SceneColor.SceneObject.Stride, EBufferUsage.eStructuredBuffer);
                }
            }
            if (writes.Count > 0 || typedWrites.Count > 0)
            {
                // Only cache data after the independent upload graph has completed.
                using var upload = Gfx.GPUGraph.Create();
                foreach (var write in writes)
                    upload.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(write.Entry.Buffer), write.Bytes, 0, true);
                foreach (var write in typedWrites) write.Schedule(upload);
                frame.Device.ExecuteGraph(upload);
                frame.Device.WaitIdle();
                foreach (var write in typedWrites) write.Commit();
                foreach (var write in writes)
                {
                    write.Entry.Bytes = write.Bytes;
                    if (write.Geometry) ++GeometryUploads;
                }
                foreach (var draw in draws)
                {
                    if (!draw.Geometry.StartsWith("mesh:", StringComparison.Ordinal)) continue;
                    var mesh = buffers[new(draw.Geometry)];
                    mesh.ImmutableMesh = draw.Vertices;
                    mesh.Bytes = null;
                    buffers[new("indices:" + draw.Geometry)].Bytes = null;
                }
            }
            AddView(frame, draws, typedWrites.Count);
            ReleaseUnused(used);
        }

        private void AddView(ViewportFrame frame, List<Draw> draws, int typedUploads)
        {
            var graph = frame.Graph;
            var clear = AttachmentConfig.Clear(GraphicsClearValue.ClearColor(m_ClearColor.X, m_ClearColor.Y, m_ClearColor.Z, 1));
            if (draws.Count == 0)
            {
                graph.Rast(RenderPass.New(frame.Color, clear));
                return;
            }

            var depth = Gfx.ImageHandle.FromName("depth");
            graph.AllocImage(depth, new Gfx.GPUTextureDescriptor {
                format = ETextureFormat.E_D32_SFLOAT, textureType = ETextureType.e2D,
                width = frame.Width, height = frame.Height, layers = 1, mipLevels = 1, samples = EMultiSampleCount.e1
            });
            var states = ScriptRenderGraph.CreatePipelineStates();
            states.depthStencilStates.depthTestEnable = true;
            states.depthStencilStates.depthWriteEnable = true;
            states.depthStencilStates.depthCompareOp = ECompareOp.eLess;
            var pass = RenderPass.New(frame.Color, depth, clear, AttachmentConfig.ClearDepthStencil())
                .SetPipelineState(states);
            var layout = new VertexInputsDescriptor { stride = Mesh.VertexStride, attributes = new[] {
                new VertexAttribute { semanticName = "POSITION", format = VertexInputFormat.eR32G32B32_SFloat, offset = Mesh.PositionOffset },
                new VertexAttribute { semanticName = "COLOR", format = VertexInputFormat.eR32G32B32_SFloat, offset = Mesh.ColorOffset }
            } };
            Gfx.BufferHandle Buffer(BufferKey key) => Gfx.BufferHandle.FromGPUBuffer(buffers[key].Buffer);

            // Object parameters vary per batch. All batches share one color and depth clear.
            var parameters = new List<IDisposable>(draws.Count);
            int typedDraws = 0;
            try
            {
                foreach (var group in draws.GroupBy(d => d.Shader))
                {
                    const string blockName = SceneColor.SceneParameters.Name;
                    foreach (var draw in group)
                    {
                        var binding = draw.Binding;
                        Gfx.ShaderStruct param;
                        if (binding.Legacy == null)
                        {
                            var scene = SceneParams.Create(frame.Device, binding.Type.Library);
                            parameters.Add(scene);
                            scene.Camera = cameras[binding.Camera].Buffer;
                            scene.ObjectData = objects[binding.ObjectData(draw.Id)].Buffer;
                            param = scene;
                            ++typedDraws;
                        }
                        else
                        {
                            param = binding.Legacy.Create(new SceneColor.SceneParameters
                            {
                                Camera = Buffer(binding.Camera),
                                ObjectData = Buffer(binding.ObjectData(draw.Id))
                            });
                            parameters.Add(param);
                        }
                        if (param.GetLayoutGeneration() != binding.Version)
                            throw new SceneRenderException($"Shader {draw.Shader} changed during frame recording");
                        var call = DrawCall.New().SetVertexBuffer("vertices", Buffer(new(draw.Geometry)))
                            .SetIndexBuffer(EIndexBufferType.e32, Buffer(new("indices:" + draw.Geometry)))
                            .DrawIndexed((uint)draw.Indices.Length);
                        pass.Batch(DrawCallBatch.New().SetPipelineState(states)
                            .SetShaderInfo(new ShaderInfo { path = group.Key })
                            .SetParam(blockName, param).VertexStream("vertices", layout).DrawCall(call));
                    }
                }
                graph.Rast(pass);
                if (Environment.GetEnvironmentVariable("CASCADED_PIPELINE_PROBE") == "1" ||
                    Environment.GetEnvironmentVariable("CASCADED_SCENE_MESH_PHASE") != null ||
                    Environment.GetEnvironmentVariable("CASCADED_SHADER_EDITOR_CASE") != null)
                {
                    var versions = draws.Select(d => $"{d.Binding.Type.Library}::{d.Binding.Type.Entry}@{d.Binding.Version}").Distinct();
                    EngineLog.Write($"[托管 读数] probe=mesh-parameters viewport={frame.Id} versions={string.Join(",", versions)} " +
                        $"typedUploads={typedUploads} typedDraws={typedDraws} legacyDraws={draws.Count - typedDraws}");
                }
            }
            finally
            {
                foreach (var param in parameters) param.Dispose();
            }
        }

        private void ReleaseUnused(HashSet<BufferKey> used)
        {
            void Prune<T>(Dictionary<BufferKey, T> cache) where T : IDisposable
            {
                foreach (var key in cache.Keys.Where(k => !used.Contains(k)).ToArray())
                {
                    cache[key].Dispose();
                    cache.Remove(key);
                }
            }
            Prune(buffers);
            Prune(cameras);
            Prune(objects);
        }

        public void Dispose()
        {
            ReleaseUnused(new());
            meshCache.Clear();
        }
    }
}
