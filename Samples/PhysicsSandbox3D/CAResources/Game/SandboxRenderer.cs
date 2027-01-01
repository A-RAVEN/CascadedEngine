using System;
using System.Collections.Generic;
using System.Linq;
using System.Numerics;
using System.Runtime.InteropServices;
using Cascaded.Jolt;
using Cascaded.Math3D;
using Cascaded.RuntimeUI;
using Scripting.Generated.Bindings;
using Scripting.Generated.Graph;
using Scripting.Managed;
using Scripting.Managed.Scene;
using Gfx = Scripting.Generated.Bindings.GraphicsBackend;

namespace Cascaded.Samples.PhysicsSandbox3D;

internal sealed class SandboxRenderer(SandboxProject project) : IViewportPipeline, IViewportReloadState
{
    private const string LitShaderPath = "Shaders/SandboxLit";
    private const string ParamBlockName = "sceneParams";

    [StructLayout(LayoutKind.Explicit, Size = 64)]
    private struct CameraUniform
    {
        public const int Stride = 64;
        [FieldOffset(0)] public Matrix4x4 ViewProj;
        public static CameraUniform Create(Matrix4x4 vp) => new() { ViewProj = Matrix4x4.Transpose(vp) };
    }

    [StructLayout(LayoutKind.Explicit, Size = 80)]
    private struct ObjectUniform
    {
        public const int Stride = 80;
        [FieldOffset(0)] public Matrix4x4 Model;
        [FieldOffset(64)] public Vector4 Tint;
        public static ObjectUniform Create(Matrix4x4 m, Vector4 tint) => new()
        {
            Model = Matrix4x4.Transpose(m),
            Tint = tint,
        };
    }

    private sealed class BufferEntry : IDisposable
    {
        internal Gfx.GPUBuffer Buffer;
        internal byte[] Bytes;
        internal bool StaticUploaded;
        public void Dispose() => Buffer?.Dispose();
    }

    private sealed class CachedParam : IDisposable
    {
        internal Gfx.ShaderStruct Struct;
        internal Gfx.GPUBuffer CameraBuf;
        internal Gfx.GPUBuffer ObjectBuf;
        public void Dispose() => Struct?.Dispose();
    }

    private sealed record DrawItem(
        string Id,
        string GeometryKey,
        ProceduralMeshes.LitMesh Mesh,
        Matrix4x4 Model,
        Vector4 Tint,
        bool Overlay = false);

    private readonly SceneViewCamera3D previewCamera = new();
    private readonly TransformGizmo3D gizmo = new();
    private readonly RuntimeUiGpuRenderer uiRenderer = new();
    private readonly Dictionary<string, BufferEntry> buffers = new(StringComparer.Ordinal);
    private readonly Dictionary<string, ProceduralMeshes.LitMesh> meshCache = new(StringComparer.Ordinal);
    private readonly Dictionary<string, CachedParam> paramCache = new(StringComparer.Ordinal);
    private Gfx.CRenderBackend cachedDevice;
    private string cachedStructTypeName;
    private string gizmoEntityId;
    private Vector3 gizmoLastPos, gizmoLastRot, gizmoLastScale;
    private bool gizmoHasPendingEdit;
    private int generation = -1;
    private bool cameraFitted;

    public byte[] SaveViewportState() => previewCamera.SaveState(generation);

    public void RestoreViewportState(byte[] bytes)
    {
        if (bytes != null && previewCamera.RestoreState(bytes, out int restored))
        {
            generation = restored;
            cameraFitted = true;
        }
    }

    private static Vector3 ColorForEntity(Entity entity, bool hasRb, bool hasChar, bool hasSphere)
    {
        if (hasChar) return new Vector3(0.20f, 0.72f, 0.96f);
        if (hasSphere) return new Vector3(0.92f, 0.36f, 0.48f);
        if (hasRb)
        {
            if (entity.Name != null && entity.Name.Contains("Right", StringComparison.OrdinalIgnoreCase))
                return new Vector3(0.24f, 0.78f, 0.64f);
            return new Vector3(0.94f, 0.68f, 0.24f);
        }
        if (entity.Name != null && entity.Name.Contains("Steep", StringComparison.OrdinalIgnoreCase))
            return new Vector3(0.84f, 0.32f, 0.26f);
        if (entity.Name != null && entity.Name.Contains("Ramp", StringComparison.OrdinalIgnoreCase))
            return new Vector3(0.86f, 0.56f, 0.28f);
        if (entity.Name != null && entity.Name.Contains("Ground", StringComparison.OrdinalIgnoreCase))
            return new Vector3(0.46f, 0.54f, 0.48f);
        return new Vector3(0.72f, 0.74f, 0.78f);
    }

    private List<DrawItem> BuildSceneDraws(Scene scene, TransformHierarchyResult hierarchy)
    {
        var list = new List<DrawItem>();
        if (scene == null) return list;
        var reg = SceneComponentRegistry.Active;

        foreach (var entity in scene.Entities)
        {
            if (entity == null || string.IsNullOrEmpty(entity.Id)) continue;
            if (!hierarchy.TryGetWorldMatrix(entity.Id, out var model))
            {
                var t = entity.Transform ?? Transform.Identity();
                model = Space3D.CreateModelMatrix(
                    new Vector3(t.Position.x, t.Position.y, t.Position.z),
                    new Vector3(t.Rotation.x, t.Rotation.y, t.Rotation.z),
                    new Vector3(t.Scale.x, t.Scale.y, t.Scale.z));
            }

            bool hasRb = reg != null && reg.Find(RigidBody3D.ComponentId) != null &&
                         entity.TryGetComponent<RigidBody3D>(out _, reg);
            CharacterMotor3D motor = default;
            bool hasChar = reg != null && reg.Find(CharacterMotor3D.ComponentId) != null &&
                           entity.TryGetComponent<CharacterMotor3D>(out motor, reg);
            BoxCollider3D box = default;
            bool hasBox = !hasChar && reg != null && reg.Find(BoxCollider3D.ComponentId) != null &&
                          entity.TryGetComponent<BoxCollider3D>(out box, reg);
            SphereCollider3D sphere = default;
            bool hasSphere = !hasChar && !hasBox && reg != null && reg.Find(SphereCollider3D.ComponentId) != null &&
                             entity.TryGetComponent<SphereCollider3D>(out sphere, reg);
            CapsuleCollider3D capsule = default;
            bool hasCapsule = !hasChar && !hasBox && !hasSphere && reg != null && reg.Find(CapsuleCollider3D.ComponentId) != null &&
                              entity.TryGetComponent<CapsuleCollider3D>(out capsule, reg);

            var color = ColorForEntity(entity, hasRb, hasChar, hasSphere);
            string colorKey = $"{color.X:F2},{color.Y:F2},{color.Z:F2}";
            ProceduralMeshes.LitMesh mesh;
            string geomKey;
            if (hasChar)
            {
                geomKey = $"char:{entity.Id}:{motor.HalfHeight:F3}:{motor.Radius:F3}:{colorKey}";
                if (!meshCache.TryGetValue(geomKey, out mesh))
                {
                    mesh = ProceduralMeshes.CreateCapsule(motor.HalfHeight, motor.Radius, Vector3.Zero, color);
                    meshCache[geomKey] = mesh;
                }
            }
            else if (hasBox)
            {
                geomKey = $"box:{entity.Id}:{box.HalfExtents.X:F3}:{box.HalfExtents.Y:F3}:{box.HalfExtents.Z:F3}:{box.Center.X:F3}:{box.Center.Y:F3}:{box.Center.Z:F3}:{colorKey}";
                if (!meshCache.TryGetValue(geomKey, out mesh))
                {
                    mesh = ProceduralMeshes.CreateBox(box.HalfExtents, box.Center, color);
                    meshCache[geomKey] = mesh;
                }
            }
            else if (hasSphere)
            {
                geomKey = $"sph:{entity.Id}:{sphere.Radius:F3}:{sphere.Center.X:F3}:{sphere.Center.Y:F3}:{sphere.Center.Z:F3}:{colorKey}";
                if (!meshCache.TryGetValue(geomKey, out mesh))
                {
                    mesh = ProceduralMeshes.CreateSphere(sphere.Radius, sphere.Center, color);
                    meshCache[geomKey] = mesh;
                }
            }
            else if (hasCapsule)
            {
                geomKey = $"cap:{entity.Id}:{capsule.HalfHeight:F3}:{capsule.Radius:F3}:{capsule.Center.X:F3}:{capsule.Center.Y:F3}:{capsule.Center.Z:F3}:{colorKey}";
                if (!meshCache.TryGetValue(geomKey, out mesh))
                {
                    mesh = ProceduralMeshes.CreateCapsule(capsule.HalfHeight, capsule.Radius, capsule.Center, color);
                    meshCache[geomKey] = mesh;
                }
            }
            else
            {
                continue;
            }

            list.Add(new DrawItem(entity.Id, geomKey, mesh, model, Vector4.One));
        }
        return list;
    }

    private static Bounds3D ComputeFocusBounds(List<DrawItem> draws, string selectedId)
    {
        var bounds = Bounds3D.Empty;
        foreach (var d in draws)
        {
            if (d.Overlay) continue;
            if (selectedId != null && d.Id != selectedId) continue;
            if (selectedId == null && d.GeometryKey.StartsWith("box:", StringComparison.Ordinal) &&
                d.Mesh.LocalBounds.Extents.X > 15f)
                continue; // Frame play props instead of huge 50m ground plane
            bounds = bounds.Encapsulate(d.Mesh.LocalBounds.Transform(d.Model));
        }
        if (!bounds.IsValid)
            return Bounds3D.FromCenterHalfExtents(new Vector3(0f, 1.5f, 0f), new Vector3(8f, 3f, 8f));
        return bounds;
    }

    public bool Render(ViewportFrame frame)
    {
        var scene = frame.GetSceneSnapshot();
        var hierarchy = SceneTransformHierarchy.Solve(scene);
        var draws = BuildSceneDraws(scene, hierarchy);

        if (generation != frame.DocumentGeneration)
        {
            generation = frame.DocumentGeneration;
            cameraFitted = false;
        }

        Matrix4x4 viewProjection;
        Vector3 clearColor;

        if (frame.Purpose == ViewportPurpose.Preview)
        {
            clearColor = new Vector3(0.46f, 0.64f, 0.84f); // Crisp sky blue
            if (!cameraFitted && frame.Height > 0)
            {
                previewCamera.Frame(ComputeFocusBounds(draws, null), (float)frame.Width / frame.Height, resetOrientation: true);
                previewCamera.Navigate(new CameraNavigationInput(0, 0, -55, 35, 0, 0, 0, 0, 0, 0, 0, false, false, false, false), frame.Height);
                cameraFitted = true;
            }

            var nav = frame.Navigation;
            if (nav.FrameSelectedPressed && frame.Height > 0)
                previewCamera.Frame(ComputeFocusBounds(draws, frame.SelectedEntityId), (float)frame.Width / frame.Height, resetOrientation: false);

            previewCamera.Navigate(new CameraNavigationInput(
                nav.RightDragX, nav.RightDragY,
                nav.AltLeftDragX, nav.AltLeftDragY,
                nav.MiddleDragX, nav.MiddleDragY,
                nav.Wheel,
                nav.MoveRight, nav.MoveUp, nav.MoveForward,
                nav.DeltaSeconds,
                nav.RightHeld, nav.FastModifier, nav.SlowModifier, nav.FrameSelectedPressed, nav.CameraSpeed), frame.Height);

            var viewMat = previewCamera.ViewMatrix();
            viewProjection = CameraProjection3D.CreateViewProjection(
                viewMat, previewCamera.FieldOfViewDegrees, frame.Width, frame.Height,
                previewCamera.NearClip, previewCamera.FarClip);

            HandlePreviewGizmoAndPicking(frame, scene, hierarchy, draws, viewProjection);
        }
        else
        {
            clearColor = new Vector3(0.42f, 0.62f, 0.86f);
            var playCam = project.ActivePlayCamera;
            if (playCam != null)
            {
                viewProjection = playCam.ViewProjection(frame.Width, frame.Height);
            }
            else
            {
                var fallbackView = Matrix4x4.CreateLookAt(new Vector3(0f, 5.5f, 11f), new Vector3(0f, 1f, 0f), Space3D.Up);
                viewProjection = CameraProjection3D.CreateViewProjection(fallbackView, 60f, frame.Width, frame.Height, 0.1f, 200f);
            }
        }

        if (!SubmitDraws(frame, draws, viewProjection, clearColor))
            return false;

        if (frame.Purpose == ViewportPurpose.Game)
            return project.RenderPlayUiOverlay(frame, uiRenderer);

        return true;
    }

    private void HandlePreviewGizmoAndPicking(
        ViewportFrame frame,
        Scene scene,
        TransformHierarchyResult hierarchy,
        List<DrawItem> draws,
        Matrix4x4 viewProjection)
    {
        var nav = frame.Navigation;
        var snap = frame.Snap;
        gizmo.TranslateSnap = snap.Enabled ? snap.TranslateStep : 0f;
        gizmo.RotateSnapDegrees = snap.Enabled ? snap.RotateDegreesStep : 0f;
        gizmo.ScaleSnap = snap.Enabled ? snap.ScaleStep : 0f;
        if (nav.ToolTranslatePressed) gizmo.Mode = GizmoMode.Translate;
        else if (nav.ToolRotatePressed) gizmo.Mode = GizmoMode.Rotate;
        else if (nav.ToolScalePressed) gizmo.Mode = GizmoMode.Scale;

        Entity selected = !string.IsNullOrEmpty(frame.SelectedEntityId)
            ? scene?.Entities.Find(e => e?.Id == frame.SelectedEntityId)
            : null;

        if (gizmo.IsDragging && (selected == null || selected.Id != gizmoEntityId))
        {
            gizmo.EndDrag();
            gizmoEntityId = null;
            gizmoHasPendingEdit = false;
        }

        bool gizmoConsumed = false;
        if (!gizmo.IsDragging && !nav.Hovered)
            gizmo.ClearHover();

        if (selected != null && hierarchy.TryGetWorldMatrix(selected.Id, out var selectedWorld))
        {
            var pivot = selectedWorld.Translation;
            if (gizmo.IsDragging)
            {
                gizmoConsumed = true;
                float clampedX = Math.Clamp(nav.PointerX, 0f, Math.Max(0f, frame.Width - 1f));
                float clampedY = Math.Clamp(nav.PointerY, 0f, Math.Max(0f, frame.Height - 1f));
                bool hasDragRay = RayPicking3D.TryCreateViewportRay(clampedX, clampedY,
                    frame.Width, frame.Height, viewProjection, out var dragRay, out _);

                if (nav.CancelPressed)
                {
                    if (gizmo.CancelDrag(out var rPos, out var rRot, out var rScale))
                        frame.RequestTransformEdit(selected.Id, TransformEditPhase.Cancel,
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
                        frame.RequestTransformEdit(selected.Id, TransformEditPhase.Commit,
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
                        frame.RequestTransformEdit(selected.Id, TransformEditPhase.Preview,
                            SceneValues.Vec(pPos.X, pPos.Y, pPos.Z),
                            SceneValues.Vec(pRot.X, pRot.Y, pRot.Z),
                            SceneValues.Vec(pScale.X, pScale.Y, pScale.Z));
                    }
                }
                else
                {
                    if (gizmoHasPendingEdit && gizmo.CancelDrag(out var rPos, out var rRot, out var rScale))
                        frame.RequestTransformEdit(selected.Id, TransformEditPhase.Cancel,
                            SceneValues.Vec(rPos.X, rPos.Y, rPos.Z),
                            SceneValues.Vec(rRot.X, rRot.Y, rRot.Z),
                            SceneValues.Vec(rScale.X, rScale.Y, rScale.Z));
                    else
                        gizmo.EndDrag();
                    gizmoEntityId = null;
                    gizmoHasPendingEdit = false;
                }
            }
            else if (RayPicking3D.TryCreateViewportRay(nav.PointerX, nav.PointerY, frame.Width, frame.Height, viewProjection, out var ptrRay, out _))
            {
                if (nav.Hovered) gizmo.UpdateHover(ptrRay, previewCamera.Eye, pivot, selectedWorld);
                else gizmo.ClearHover();

                if (nav.LeftPressed)
                {
                    var t = selected.Transform ?? Transform.Identity();
                    var lPos = new Vector3(t.Position.x, t.Position.y, t.Position.z);
                    var lRot = new Vector3(t.Rotation.x, t.Rotation.y, t.Rotation.z);
                    var lScale = new Vector3(t.Scale.x, t.Scale.y, t.Scale.z);
                    if (!hierarchy.TryGetParentWorldMatrix(selected.Id, out var parentWorld))
                        parentWorld = Matrix4x4.Identity;
                    if (gizmo.TryBeginDrag(ptrRay, previewCamera.Eye, pivot, lPos, lRot, lScale, parentWorld, out _))
                    {
                        gizmoEntityId = selected.Id;
                        gizmoLastPos = lPos; gizmoLastRot = lRot; gizmoLastScale = lScale;
                        gizmoHasPendingEdit = false;
                        gizmoConsumed = true;
                    }
                }
            }
        }

        if (!gizmoConsumed && nav.LeftClicked)
        {
            string picked = null;
            if (RayPicking3D.TryCreateViewportRay(nav.PointerX, nav.PointerY, frame.Width, frame.Height, viewProjection, out var ray, out float maxDist))
            {
                float bestDist = maxDist;
                foreach (var d in draws)
                {
                    if (d.Overlay) continue;
                    if (RayPicking3D.TryPickMesh(ray, bestDist, d.Model, d.Mesh.LocalBounds,
                        d.Mesh.Vertices, ProceduralMeshes.FloatsPerVertex, d.Mesh.Indices, out float dist, out _, out _) &&
                        dist < bestDist)
                    {
                        bestDist = dist;
                        picked = d.Id;
                    }
                }
            }
            frame.RequestSelection(picked);
        }

        if (selected != null && hierarchy.TryGetWorldMatrix(selected.Id, out var gizmoWorld))
        {
            gizmo.BuildOverlayMesh(previewCamera.Eye, gizmoWorld.Translation, out var gVerts6, out var gIndices, gizmoWorld);
            if (gIndices.Length > 0)
            {
                draws.Add(new DrawItem("__sandbox_gizmo__", "gizmo:overlay",
                    ProceduralMeshes.LiftUnlitOverlay(gVerts6, gIndices), Matrix4x4.Identity, Vector4.One, Overlay: true));
            }
        }
    }

    private bool SubmitDraws(ViewportFrame frame, List<DrawItem> draws, Matrix4x4 viewProjection, Vector3 clearColor)
    {
        var graph = frame.Graph;
        var clear = AttachmentConfig.Clear(GraphicsClearValue.ClearColor(clearColor.X, clearColor.Y, clearColor.Z, 1f));
        if (draws.Count == 0)
        {
            graph.Rast(RenderPass.New(frame.Color, clear));
            return true;
        }

        if (!ReferenceEquals(cachedDevice, frame.Device) || string.IsNullOrEmpty(cachedStructTypeName))
        {
            foreach (var p in paramCache.Values) p.Dispose();
            paramCache.Clear();
            cachedDevice = frame.Device;
            var root = frame.Device.FindShaderRootStructData(LitShaderPath);
            if (root == null)
            {
                frame.Diagnostic = $"Sandbox shader '{LitShaderPath}' is not mounted.";
                return false;
            }
            var blockRef = root.m_SubStructReferences?.FirstOrDefault(r => r.m_Name == ParamBlockName) ?? default;
            if (string.IsNullOrEmpty(blockRef.m_StructTypeName))
            {
                frame.Diagnostic = $"Sandbox shader '{LitShaderPath}' missing parameter block '{ParamBlockName}'.";
                return false;
            }
            cachedStructTypeName = blockRef.m_StructTypeName;
        }
        string structTypeName = cachedStructTypeName;

        var staged = new Dictionary<string, BufferEntry>(StringComparer.Ordinal);
        var used = new HashSet<string>(StringComparer.Ordinal);
        var writes = new List<(string Key, BufferEntry Entry, byte[] Bytes, bool New, BufferEntry Replaced, bool StaticGeometry)>();
        var pending = new List<BufferEntry>();

        BufferEntry StageBuffer(string key, ReadOnlySpan<byte> bytes, uint stride, EBufferUsage usage, bool staticGeometry)
        {
            if (!used.Add(key)) return staged[key];
            buffers.TryGetValue(key, out var prev);
            var entry = prev;
            bool replace = entry == null || entry.Buffer.GetDescriptor().count * stride != (ulong)bytes.Length;
            if (replace)
            {
                var buf = frame.Device.CreateGPUBuffer(usage | EBufferUsage.eDataDst, (ulong)bytes.Length / stride, stride);
                entry = new BufferEntry { Buffer = buf };
                pending.Add(entry);
            }
            staged[key] = entry;
            if (replace || (staticGeometry ? !entry.StaticUploaded : (entry.Bytes == null || !bytes.SequenceEqual(entry.Bytes))))
                writes.Add((key, entry, bytes.ToArray(), replace, replace ? prev : null, staticGeometry));
            return entry;
        }

        var orderedDraws = draws.Where(d => !d.Overlay).Concat(draws.Where(d => d.Overlay)).ToList();
        try
        {
            var camData = CameraUniform.Create(viewProjection);
            StageBuffer("camera", MemoryMarshal.AsBytes(MemoryMarshal.CreateReadOnlySpan(ref camData, 1)),
                CameraUniform.Stride, EBufferUsage.eStructuredBuffer, staticGeometry: false);

            for (int i = 0; i < orderedDraws.Count; ++i)
            {
                var d = orderedDraws[i];
                bool isStaticMesh = !d.Overlay;
                StageBuffer("v:" + d.GeometryKey, MemoryMarshal.AsBytes(d.Mesh.Vertices.AsSpan()),
                    ProceduralMeshes.VertexStride, EBufferUsage.eVertexBuffer, staticGeometry: isStaticMesh);
                StageBuffer("i:" + d.GeometryKey, MemoryMarshal.AsBytes(d.Mesh.Indices.AsSpan()),
                    sizeof(uint), EBufferUsage.eIndexBuffer, staticGeometry: isStaticMesh);
                var objData = ObjectUniform.Create(d.Model, d.Tint);
                StageBuffer($"o:{d.Id}#{i}", MemoryMarshal.AsBytes(MemoryMarshal.CreateReadOnlySpan(ref objData, 1)),
                    ObjectUniform.Stride, EBufferUsage.eStructuredBuffer, staticGeometry: false);
            }

            // Merge buffer uploads directly into frame.Graph (zero extra synchronous GPU submit).
            if (writes.Count > 0)
            {
                foreach (var w in writes)
                {
                    graph.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(w.Entry.Buffer), w.Bytes, 0, true);
                    if (w.New) buffers[w.Key] = w.Entry;
                    w.Entry.StaticUploaded = w.StaticGeometry;
                    w.Entry.Bytes = w.StaticGeometry ? null : w.Bytes;
                    w.Replaced?.Dispose();
                }
                pending.Clear();
            }
        }
        finally
        {
            foreach (var p in pending) p.Dispose();
        }

        var depth = Gfx.ImageHandle.FromName("sandbox_depth");
        graph.AllocImage(depth, new Gfx.GPUTextureDescriptor
        {
            format = ETextureFormat.E_D32_SFLOAT,
            textureType = ETextureType.e2D,
            width = frame.Width,
            height = frame.Height,
            layers = 1,
            mipLevels = 1,
            samples = EMultiSampleCount.e1,
        });

        var sceneStates = ScriptRenderGraph.CreatePipelineStates();
        sceneStates.depthStencilStates.depthTestEnable = true;
        sceneStates.depthStencilStates.depthWriteEnable = true;
        sceneStates.depthStencilStates.depthCompareOp = ECompareOp.eLess;

        var overlayStates = ScriptRenderGraph.CreatePipelineStates();
        overlayStates.depthStencilStates.depthTestEnable = false;
        overlayStates.depthStencilStates.depthWriteEnable = false;

        var pass = RenderPass.New(frame.Color, depth, clear, AttachmentConfig.ClearDepthStencil())
            .SetPipelineState(sceneStates);

        var layout = new VertexInputsDescriptor
        {
            stride = ProceduralMeshes.VertexStride,
            attributes = new[]
            {
                new VertexAttribute { semanticName = "POSITION", format = VertexInputFormat.eR32G32B32_SFloat, offset = 0 },
                new VertexAttribute { semanticName = "NORMAL", format = VertexInputFormat.eR32G32B32_SFloat, offset = 12 },
                new VertexAttribute { semanticName = "COLOR", format = VertexInputFormat.eR32G32B32_SFloat, offset = 24 },
            },
        };

        Gfx.BufferHandle Buf(string key) => Gfx.BufferHandle.FromGPUBuffer(buffers[key].Buffer);
        var camEntry = buffers["camera"];
        var camBuf = Gfx.BufferHandle.FromGPUBuffer(camEntry.Buffer);
        var usedParams = new HashSet<string>(StringComparer.Ordinal);
        for (int i = 0; i < orderedDraws.Count; ++i)
        {
            var d = orderedDraws[i];
            string objKey = $"o:{d.Id}#{i}";
            usedParams.Add(objKey);
            var objEntry = buffers[objKey];
            if (!paramCache.TryGetValue(objKey, out var cached))
            {
                cached = new CachedParam { Struct = frame.Device.CreateShaderStruct(structTypeName) };
                paramCache[objKey] = cached;
            }
            if (!ReferenceEquals(cached.CameraBuf, camEntry.Buffer))
            {
                cached.Struct.SetBuffer("camera", camBuf, 0);
                cached.CameraBuf = camEntry.Buffer;
            }
            if (!ReferenceEquals(cached.ObjectBuf, objEntry.Buffer))
            {
                cached.Struct.SetBuffer("objectData", Gfx.BufferHandle.FromGPUBuffer(objEntry.Buffer), 0);
                cached.ObjectBuf = objEntry.Buffer;
            }

            var call = DrawCall.New()
                .SetVertexBuffer("vertices", Buf("v:" + d.GeometryKey))
                .SetIndexBuffer(EIndexBufferType.e32, Buf("i:" + d.GeometryKey))
                .DrawIndexed((uint)d.Mesh.Indices.Length);

            pass.Batch(DrawCallBatch.New()
                .SetPipelineState(d.Overlay ? overlayStates : sceneStates)
                .SetShaderInfo(new ShaderInfo { path = LitShaderPath })
                .SetParam(ParamBlockName, cached.Struct)
                .VertexStream("vertices", layout)
                .DrawCall(call));
        }
        graph.Rast(pass);

        foreach (var k in paramCache.Keys.Where(k => !usedParams.Contains(k)).ToArray())
        {
            paramCache[k].Dispose();
            paramCache.Remove(k);
        }
        foreach (var k in buffers.Keys.Where(k => !used.Contains(k)).ToArray())
        {
            buffers[k].Dispose();
            buffers.Remove(k);
        }
        var usedMeshKeys = new HashSet<string>(StringComparer.Ordinal);
        for (int i = 0; i < orderedDraws.Count; ++i) usedMeshKeys.Add(orderedDraws[i].GeometryKey);
        foreach (var k in meshCache.Keys.Where(k => !usedMeshKeys.Contains(k)).ToArray())
            meshCache.Remove(k);
        return true;
    }

    public void Dispose()
    {
        uiRenderer.Dispose();
        foreach (var p in paramCache.Values) p.Dispose();
        paramCache.Clear();
        meshCache.Clear();
        foreach (var b in buffers.Values) b.Dispose();
        buffers.Clear();
    }
}
