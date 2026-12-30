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

using Cascaded.Math3D;
using Scripting.Managed;
using Scripting.Managed.Scene;

namespace Cascaded.Samples.Mesh3D
{
    internal readonly record struct MeshItem(Entity Source, Matrix4x4 Model, Vector3 Color, string Error = null);
    internal delegate IEnumerable<MeshItem> MeshQuery(Scene snapshot, int generation);

    internal sealed class SceneRenderer : IViewportPipeline, IViewportReloadState
    {
        private readonly MeshQuery query;
        private readonly IDisposable hotReloadSub;
        private readonly Dictionary<string, (float[] Vertices, uint[] Indices, Bounds3D LocalBounds)> meshCache = new(StringComparer.Ordinal);
        private static readonly uint[] Triangle = { 0, 1, 2 };
        private readonly EditorSceneCamera camera = new();
        private readonly TransformGizmo3D gizmo = new();
        private string gizmoEntityId;
        private Vector3 gizmoLastPos, gizmoLastRot, gizmoLastScale;
        private bool gizmoHasPendingEdit;
        private int generation = -1;
        private int GeometryUploads, MeshReads;
        private Vector3 m_ClearColor;
        private string uploadFailure;

        internal SceneRenderer(MeshQuery query = null)
        {
            this.query = query;
            hotReloadSub = AssetHotReloadHub.Subscribe(OnAssetsReloaded);
        }

        private void OnAssetsReloaded(AssetReloadEvent ev)
        {
            if (ev == null) return;
            foreach (string rel in ev.ChangedAssetPaths.Concat(ev.DeletedAssetPaths))
            {
                if (string.IsNullOrWhiteSpace(rel)) continue;
                if (!rel.EndsWith(".mesh", StringComparison.OrdinalIgnoreCase)) continue;
                string norm = rel.Replace('\\', '/').TrimStart('/');
                meshCache.Remove(norm);
                foreach (string k in meshCache.Keys.Where(k => string.Equals(k, norm, StringComparison.OrdinalIgnoreCase)).ToArray())
                    meshCache.Remove(k);
            }
        }

        private sealed record Draw(string Id, string Name, string Shader, string Geometry, float[] Vertices, uint[] Indices,
            Bounds3D LocalBounds, Matrix4x4 Model, Vector4 Tint, Material Binding, bool Overlay = false);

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
            internal Array ImmutableMesh;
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

        public byte[] SaveViewportState() => camera.Save(generation);

        public void RestoreViewportState(byte[] bytes)
        {
            if (bytes != null && camera.Restore(bytes, out int restored))
                generation = restored;
        }

        public bool Render(ViewportFrame frame)
        {
            if (uploadFailure is string failure)
            {
                frame.Diagnostic = failure;
                return false;
            }
            var scene = frame.GetSceneSnapshot();
            var hierarchy = SceneTransformHierarchy.Solve(scene);
            if (generation != frame.DocumentGeneration)
            {
                ReleaseUnused(new());
                meshCache.Clear();
                GeometryUploads = MeshReads = 0;
                if (frame.Purpose == ViewportPurpose.Preview)
                    camera.Fit(scene, hierarchy, (float)frame.Width / frame.Height);
                generation = frame.DocumentGeneration;
            }
            if (scene == null && frame.Purpose == ViewportPurpose.Game) return false;
            SceneView view;
            if (frame.Purpose == ViewportPurpose.Preview)
            {
                camera.Navigate(frame.Navigation, scene, hierarchy, frame.SelectedEntityId, frame.Width, frame.Height);
                view = camera.View();
                m_ClearColor = new Vector3(59, 65, 69) / 255f;
            }
            else
            {
                view = SceneRuntime.SelectedCameraId is string id ? SceneView.FromEntity(scene, id, hierarchy) : SceneView.Compatibility;
                m_ClearColor = Vector3.UnitZ;
            }
            var draws = Snapshot(frame.Device, scene, hierarchy, out string diagnostic, out bool shaderFailure);
            if (hierarchy.HasDiagnostics)
            {
                string hierarchyDiag = string.Join("; ", hierarchy.Diagnostics.Select(d => d.Message));
                diagnostic = diagnostic.Length == 0 ? hierarchyDiag : diagnostic + "; " + hierarchyDiag;
            }
            if (diagnostic.Length != 0)
            {
                if (draws.Count == 0 && shaderFailure) throw new SceneRenderException(diagnostic);
                frame.Diagnostic = diagnostic;
            }
            var viewProjection = view.ViewProjection(frame.Width, frame.Height);
            if (frame.Purpose == ViewportPurpose.Preview)
            {
                var nav = frame.Navigation;
                if (nav.ToolTranslatePressed) gizmo.Mode = GizmoMode.Translate;
                else if (nav.ToolRotatePressed) gizmo.Mode = GizmoMode.Rotate;
                else if (nav.ToolScalePressed) gizmo.Mode = GizmoMode.Scale;

                Entity selectedEntity = !string.IsNullOrEmpty(frame.SelectedEntityId)
                    ? scene?.Entities.Find(e => e?.Id == frame.SelectedEntityId)
                    : null;

                if (gizmo.IsDragging && (selectedEntity == null || selectedEntity.Id != gizmoEntityId))
                {
                    gizmo.EndDrag();
                    gizmoEntityId = null;
                    gizmoHasPendingEdit = false;
                }

                bool gizmoConsumedPointer = false;
                if (!gizmo.IsDragging && !nav.Hovered)
                    gizmo.ClearHover();
                // Handle active drag termination/updates even if pointer moved outside SceneView bounds.
                if (selectedEntity != null && hierarchy.TryGetWorldMatrix(selectedEntity.Id, out var selectedWorld))
                {
                    var pivot = selectedWorld.Translation;
                    if (gizmo.IsDragging)
                    {
                        gizmoConsumedPointer = true;
                        float clampedX = Math.Clamp(nav.PointerX, 0f, Math.Max(0f, frame.Width - 1f));
                        float clampedY = Math.Clamp(nav.PointerY, 0f, Math.Max(0f, frame.Height - 1f));
                        bool hasDragRay = RayPicking3D.TryCreateViewportRay(clampedX, clampedY,
                            frame.Width, frame.Height, viewProjection, out var dragRay, out _);

                        var snap = frame.Snap;
                        gizmo.TranslateSnap = snap.Enabled ? snap.TranslateStep : 0f;
                        gizmo.RotateSnapDegrees = snap.Enabled ? snap.RotateDegreesStep : 0f;
                        gizmo.ScaleSnap = snap.Enabled ? snap.ScaleStep : 0f;
                        if (nav.CancelPressed)
                        {
                            if (gizmo.CancelDrag(out var rPos, out var rRot, out var rScale))
                                frame.RequestTransformEdit(selectedEntity.Id, TransformEditPhase.Cancel,
                                    SceneValues.Vec(rPos.X, rPos.Y, rPos.Z),
                                    SceneValues.Vec(rRot.X, rRot.Y, rRot.Z),
                                    SceneValues.Vec(rScale.X, rScale.Y, rScale.Z));
                            gizmoEntityId = null;
                            gizmoHasPendingEdit = false;
                        }
                        else if (nav.LeftReleased)
                        {
                            if (hasDragRay && gizmo.UpdateDrag(dragRay, out var cPos, out var cRot, out var cScale))
                            {
                                gizmoLastPos = cPos; gizmoLastRot = cRot; gizmoLastScale = cScale;
                                gizmoHasPendingEdit = true;
                            }
                            if (gizmoHasPendingEdit)
                            {
                                frame.RequestTransformEdit(selectedEntity.Id, TransformEditPhase.Commit,
                                    SceneValues.Vec(gizmoLastPos.X, gizmoLastPos.Y, gizmoLastPos.Z),
                                    SceneValues.Vec(gizmoLastRot.X, gizmoLastRot.Y, gizmoLastRot.Z),
                                    SceneValues.Vec(gizmoLastScale.X, gizmoLastScale.Y, gizmoLastScale.Z));
                            }
                            gizmo.EndDrag();
                            gizmoEntityId = null;
                            gizmoHasPendingEdit = false;
                        }
                        else if (nav.LeftDown)
                        {
                            if (hasDragRay && gizmo.UpdateDrag(dragRay, out var pPos, out var pRot, out var pScale))
                            {
                                gizmoLastPos = pPos; gizmoLastRot = pRot; gizmoLastScale = pScale;
                                gizmoHasPendingEdit = true;
                                frame.RequestTransformEdit(selectedEntity.Id, TransformEditPhase.Preview,
                                    SceneValues.Vec(pPos.X, pPos.Y, pPos.Z),
                                    SceneValues.Vec(pRot.X, pRot.Y, pRot.Z),
                                    SceneValues.Vec(pScale.X, pScale.Y, pScale.Z));
                            }
                        }
                        else
                        {
                            if (gizmoHasPendingEdit && gizmo.CancelDrag(out var rPos, out var rRot, out var rScale))
                                frame.RequestTransformEdit(selectedEntity.Id, TransformEditPhase.Cancel,
                                    SceneValues.Vec(rPos.X, rPos.Y, rPos.Z),
                                    SceneValues.Vec(rRot.X, rRot.Y, rRot.Z),
                                    SceneValues.Vec(rScale.X, rScale.Y, rScale.Z));
                            else
                                gizmo.EndDrag();
                            gizmoEntityId = null;
                            gizmoHasPendingEdit = false;
                        }
                    }
                    else if (RayPicking3D.TryCreateViewportRay(nav.PointerX, nav.PointerY,
                        frame.Width, frame.Height, viewProjection, out var ptrRay, out _))
                    {
                        if (nav.Hovered)
                            gizmo.UpdateHover(ptrRay, camera.Eye, pivot, selectedWorld);
                        else
                            gizmo.ClearHover();
                        if (nav.LeftPressed)
                        {
                            var t = selectedEntity.Transform ?? Transform.Identity();
                            var lPos = new Vector3(t.Position.x, t.Position.y, t.Position.z);
                            var lRot = new Vector3(t.Rotation.x, t.Rotation.y, t.Rotation.z);
                            var lScale = new Vector3(t.Scale.x, t.Scale.y, t.Scale.z);
                            if (!hierarchy.TryGetParentWorldMatrix(selectedEntity.Id, out var parentWorld))
                                parentWorld = Matrix4x4.Identity;
                            if (gizmo.TryBeginDrag(ptrRay, camera.Eye, pivot, lPos, lRot, lScale, parentWorld, out _))
                            {
                                gizmoEntityId = selectedEntity.Id;
                                gizmoLastPos = lPos; gizmoLastRot = lRot; gizmoLastScale = lScale;
                                gizmoHasPendingEdit = false;
                                gizmoConsumedPointer = true;
                            }
                        }
                    }
                }

                if (!gizmoConsumedPointer && nav.LeftClicked)
                {
                    string pickedEntity = null;
                    if (RayPicking3D.TryCreateViewportRay(nav.PointerX, nav.PointerY,
                        frame.Width, frame.Height, viewProjection, out var ray, out float maxDistance))
                    {
                        float bestDistance = maxDistance;
                        foreach (var draw in draws)
                        {
                            if (draw.Overlay) continue;
                            if (RayPicking3D.TryPickMesh(ray, bestDistance, draw.Model, draw.LocalBounds,
                                draw.Vertices, 6, draw.Indices, out float dist, out _, out _) && dist < bestDistance)
                            {
                                bestDistance = dist;
                                pickedEntity = draw.Id;
                            }
                        }
                    }
                    frame.RequestSelection(pickedEntity);
                }

                // Append project-side 3D gizmo overlay draw when an entity is selected in Preview
                if (selectedEntity != null && hierarchy.TryGetWorldMatrix(selectedEntity.Id, out var gizmoWorld))
                {
                    var gizmoShaderRef = new ShaderReference("Project", "Shaders/SceneColor");
                    var resolvedGizmo = Resolve(frame.Device, gizmoShaderRef);
                    if (resolvedGizmo.Binding != null)
                    {
                        gizmo.BuildOverlayMesh(camera.Eye, gizmoWorld.Translation, out var gVerts, out var gIndices, gizmoWorld);
                        if (gIndices.Length > 0)
                        {
                            draws.Add(new("__gizmo_overlay__", "Gizmo", gizmoShaderRef.ToString(), "gizmo:overlay",
                                gVerts, gIndices, Bounds3D.Empty, Matrix4x4.Identity, Vector4.One,
                                resolvedGizmo.Binding, Overlay: true));
                        }
                    }
                }
            }
            if (!Update(frame, draws, viewProjection)) return false;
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

        private static IEnumerable<MeshItem> Original(Scene scene, TransformHierarchyResult hierarchy)
        {
            foreach (var entity in scene.Entities)
            {
                if (entity == null) throw new SceneRenderException("Null scene entity");
                if (entity.MeshRenderer is MeshRenderer renderer)
                {
                    var model = hierarchy != null && hierarchy.TryGetWorldMatrix(entity.Id, out var world)
                        ? world
                        : SceneView.Model(entity.Transform ?? Transform.Identity());
                    yield return new(entity, model, SceneView.Vector(renderer.Color));
                }
            }
        }

        private List<Draw> Snapshot(Gfx.CRenderBackend device, Scene scene, TransformHierarchyResult hierarchy, out string diagnostics, out bool shaderFailure)
        {
            shaderFailure = false;
            List<Draw> draws = new();
            // The binding borrows this viewport's device. Share it only within this snapshot.
            var bindings = new Dictionary<string, (Material Binding, string Error)>(StringComparer.Ordinal);
            var missing = new HashSet<string>(StringComparer.Ordinal);
            diagnostics = string.Empty;
            var items = query != null ? query(scene, generation) : scene == null ? Array.Empty<MeshItem>() : Original(scene, hierarchy);
            foreach (var item in items)
            {
                if (item.Error != null) { missing.Add(item.Error); continue; }
                Entity entity = item.Source;
                MeshRenderer renderer = entity.MeshRenderer;
                string source = renderer.MeshPath;
                if (renderer.GeometryError() is string invalid)
                    throw new SceneRenderException($"Entity {entity.Name} ({entity.Id}), mesh '{source}': {invalid}");
                (float[] Vertices, uint[] Indices, Bounds3D LocalBounds) mesh;
                if (source == null)
                {
                    var verts = new float[18];
                    for (int i = 0; i < 3; ++i)
                    {
                        Array.Copy(renderer.Vertices, i * 3, verts, i * 6, 3);
                        Array.Fill(verts, 1f, i * 6 + 3, 3);
                    }
                    mesh = (verts, Triangle, RayPicking3D.ComputeLocalBounds(verts, 6));
                }
                else if (!meshCache.TryGetValue(source, out mesh))
                {
                    (float[] Vertices, uint[] Indices) loaded;
                    try { loaded = AssetDatabase.Current.ReadIndexedMesh(source); }
                    catch (Exception ex) { throw new SceneRenderException($"Entity {entity.Name} ({entity.Id}), mesh {source}: {ex.Message}", ex); }
                    mesh = (loaded.Vertices, loaded.Indices, RayPicking3D.ComputeLocalBounds(loaded.Vertices, 6));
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
                    mesh.Vertices, mesh.Indices, mesh.LocalBounds, item.Model, new Vector4(tint, 1),
                    resolved.Binding));
            }
            diagnostics = string.Join("\n", missing);
            return draws;
        }

        private bool Update(ViewportFrame frame, List<Draw> draws, Matrix4x4 viewProjection)
        {
            var used = new HashSet<BufferKey>();
            var writes = new List<(BufferKey Key, BufferEntry Entry, byte[] Bytes, bool Geometry, bool New, BufferEntry Replaced)>();
            var typedWrites = new List<(Action<Gfx.GPUGraph> Schedule, Action Commit, Action Invalidate)>();
            var meshes = new List<(BufferEntry Vertices, BufferEntry Indices, float[] VertexData, uint[] IndexData)>();
            var pending = new List<IDisposable>();

            BufferEntry UpdateBuffer(BufferKey key, ReadOnlySpan<byte> bytes, uint stride, EBufferUsage usage)
            {
                if (!used.Add(key)) return null;
                buffers.TryGetValue(key, out var previous);
                var entry = previous;
                bool replace = entry == null || entry.Buffer.GetDescriptor().count * stride != (ulong)bytes.Length;
                if (replace)
                {
                    var buffer = frame.Device.CreateGPUBuffer(usage | EBufferUsage.eDataDst, (ulong)bytes.Length / stride, stride);
                    entry = new BufferEntry { Buffer = buffer };
                    pending.Add(entry);
                }
                if (!bytes.SequenceEqual(entry.Bytes))
                    writes.Add((key, entry, bytes.ToArray(), usage == EBufferUsage.eVertexBuffer, replace, replace ? previous : null));
                return entry;
            }

            void UpdateTyped<T>(BufferKey key, Dictionary<BufferKey, TypedEntry<T>> cache, T value,
                Func<Gfx.CRenderBackend, string, ulong, Gfx.ShaderBuffer<T>> create) where T : unmanaged
            {
                if (!used.Add(key)) return;
                bool created = !cache.TryGetValue(key, out var entry);
                if (created)
                {
                    entry = new TypedEntry<T>(create(frame.Device, key.Type.Library, 1));
                    pending.Add(entry);
                }
                if (entry.Uploaded is T previous && previous.Equals(value)) return;
                typedWrites.Add((graph => graph.ScheduleData(entry.Buffer, [value]), () =>
                {
                    if (created) cache.Add(key, entry);
                    entry.Uploaded = value;
                }, () => entry.Uploaded = null));
            }

            void Prepare()
            {
                foreach (var draw in draws)
                {
                    var vertices = new BufferKey(draw.Geometry);
                    if (!used.Contains(vertices))
                    {
                        var indices = new BufferKey("indices:" + draw.Geometry);
                        if (buffers.TryGetValue(vertices, out var vertex) && ReferenceEquals(vertex.ImmutableMesh, draw.Vertices) &&
                            buffers.TryGetValue(indices, out var index) && ReferenceEquals(index.ImmutableMesh, draw.Indices))
                        {
                            used.Add(vertices);
                            used.Add(indices);
                        }
                        else
                        {
                            vertex = UpdateBuffer(vertices, MemoryMarshal.AsBytes(draw.Vertices.AsSpan()), Mesh.VertexStride, EBufferUsage.eVertexBuffer);
                            index = UpdateBuffer(indices, MemoryMarshal.AsBytes(draw.Indices.AsSpan()), sizeof(uint), EBufferUsage.eIndexBuffer);
                            if (draw.Geometry.StartsWith("mesh:", StringComparison.Ordinal))
                                meshes.Add((vertex, index, draw.Vertices, draw.Indices));
                        }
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
            }

            try
            {
                Prepare();
                if (writes.Count > 0 || typedWrites.Count > 0)
                {
                    using var upload = Gfx.GPUGraph.Create();
                    foreach (var write in writes)
                        upload.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(write.Entry.Buffer), write.Bytes, 0, true);
                    foreach (var write in typedWrites) write.Schedule(upload);
                    var outcome = frame.Device.ExecuteGraphWithResult(upload);
                    if (outcome.status != Gfx.GraphStatus.Success || outcome.error != Gfx.GraphError.None || outcome.submissions == 0)
                    {
                        string diagnostic = $"Mesh3D upload failed: {outcome.status}/{outcome.error}/{outcome.submissions}";
                        bool safe = outcome.submissions == 0 &&
                            (outcome.status == Gfx.GraphStatus.Rejected && outcome.error == Gfx.GraphError.Validation ||
                             outcome.status == Gfx.GraphStatus.Failed && outcome.error == Gfx.GraphError.Recording);
                        if (!safe)
                        {
                            uploadFailure = diagnostic + "; renderer requires recreation";
                            foreach (var write in writes)
                            {
                                write.Entry.Bytes = null;
                                write.Entry.ImmutableMesh = null;
                            }
                            foreach (var write in typedWrites) write.Invalidate();
                        }
                        frame.Diagnostic = uploadFailure ?? diagnostic;
                        return false;
                    }

                    // The backend retains submitted work and orders later draws on these same buffers.
                    foreach (var write in typedWrites) write.Commit();
                    foreach (var write in writes)
                    {
                        if (write.New) buffers[write.Key] = write.Entry;
                        write.Entry.Bytes = write.Bytes;
                        if (write.Geometry) ++GeometryUploads;
                    }
                    foreach (var mesh in meshes)
                    {
                        mesh.Vertices.ImmutableMesh = mesh.VertexData;
                        mesh.Vertices.Bytes = null;
                        mesh.Indices.ImmutableMesh = mesh.IndexData;
                        mesh.Indices.Bytes = null;
                    }
                    pending.Clear();
                    foreach (var write in writes) write.Replaced?.Dispose();
                }
            }
            finally
            {
                foreach (var entry in pending) entry.Dispose();
            }
            AddView(frame, draws, typedWrites.Count);
            ReleaseUnused(used);
            return true;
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
            var overlayStates = ScriptRenderGraph.CreatePipelineStates();
            overlayStates.depthStencilStates.depthTestEnable = false;
            overlayStates.depthStencilStates.depthWriteEnable = false;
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
                // Emit all opaque scene groups before any unlit overlay draws so multi-shader scenes never occlude gizmos.
                var orderedGroups = draws.Where(d => !d.Overlay).GroupBy(d => d.Shader)
                    .Concat(draws.Where(d => d.Overlay).GroupBy(d => d.Shader));
                foreach (var group in orderedGroups)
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
                        pass.Batch(DrawCallBatch.New().SetPipelineState(draw.Overlay ? overlayStates : states)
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
            hotReloadSub?.Dispose();
            ReleaseUnused(new());
            meshCache.Clear();
        }
    }
}
