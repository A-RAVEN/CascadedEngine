using System;
using System.IO;
using System.Linq;
using System.Numerics;
using System.Runtime.InteropServices;
using Cascaded.Rendering;
using Scripting.Managed;
using Scripting.Managed.Assets;
using Scripting.Managed.Editor;

/// <summary>
/// ED-12 unit tests:
/// 1) DebugLineVertex 28B layout, all 9 DebugDraw3D primitives (exact vertex counts, NaN rejection, depth/overlay channels);
/// 2) Capacity truncation at MaxVerticesPerChannel (65536) without throwing & steady-state 0 B GC allocation;
/// 3) EditorPreferencesStore DebugDraw* round-trip + legacy JSON backward-compatible defaults;
/// 4) PKG-03 strict isolation (Scripting.Editor & Scripting.Managed never reference Cascaded.Rendering);
/// 5) Templates/3D CAMH v2 UnitCube.mesh + Ground/Hero/Accent PbrMaterial .mat validity.
/// </summary>
internal static class DebugDrawAndTemplateTests
{
    private static void Check(bool cond, string message)
    {
        if (!cond) throw new InvalidOperationException("DebugDrawAndTemplateTests: " + message);
    }

    internal static void Run()
    {
        DebugDraw_Layout_Primitives_And_NanSafety();
        DebugDraw_CapacityTruncation_And_ZeroAllocSteadyState();
        EditorPreferences_DebugDraw_RoundTrip_And_LegacyDefaults();
        Pkg03_AssemblyIsolation();
        Template3D_PrebuiltMeshAndMaterials_Valid();
        Console.WriteLine("PASS: ED-12 DebugDrawAndTemplateTests (28B vertex, 9 primitives, 65536 cap, 0B steady-state GC, EditorPreferences DebugDraw round-trip, PKG-03 isolation, Templates/3D CAMH v2 + PBR .mat)");
    }

    private static void DebugDraw_Layout_Primitives_And_NanSafety()
    {
        Check(Marshal.SizeOf<DebugLineVertex>() == 28 && DebugLineVertex.Stride == 28,
            $"DebugLineVertex must be 28 bytes, got {Marshal.SizeOf<DebugLineVertex>()}");

        var draw = new DebugDraw3D();
        Check(draw.IsEmpty && draw.TotalVertexCount == 0, "fresh DebugDraw3D must be empty");

        var red = new Vector4(1f, 0f, 0f, 1f);
        draw.DrawLine(Vector3.Zero, Vector3.UnitX, red);
        Check(draw.DepthTestedVertexCount == 2 && draw.OverlayVertexCount == 0, "DrawLine depth count");

        draw.DrawRay(Vector3.Zero, new Vector3(0f, 2f, 0f), 3f, red, overlay: true);
        Check(draw.OverlayVertexCount == 2, "DrawRay overlay count");

        draw.Clear();
        draw.DrawCross(Vector3.Zero, 1f, red);
        Check(draw.DepthTestedVertexCount == 6, "DrawCross expected 6 verts");

        draw.Clear();
        draw.DrawBox(Vector3.Zero, Vector3.One, Quaternion.Identity, red);
        Check(draw.DepthTestedVertexCount == 24, "DrawBox expected 24 verts (12 edges)");

        draw.Clear();
        draw.DrawWireSphere(Vector3.Zero, 2f, red, segments: 16);
        Check(draw.DepthTestedVertexCount == 3 * 16 * 2, $"DrawWireSphere expected 96 verts, got {draw.DepthTestedVertexCount}");

        draw.Clear();
        draw.DrawCapsule(Vector3.Zero, 0.5f, 1.0f, Quaternion.Identity, red, segments: 12);
        // 2 rings (12*2*2=48) + 4 ribs (8) + 4 half-arcs (6*2*4=48) = 104 vertices
        Check(draw.DepthTestedVertexCount == 104, $"DrawCapsule expected 104 verts, got {draw.DepthTestedVertexCount}");

        draw.Clear();
        draw.DrawCone(Vector3.Zero, -Vector3.UnitZ, 4f, 0.4f, red, segments: 16);
        Check(draw.DepthTestedVertexCount == (16 + 4) * 2, $"DrawCone expected 40 verts, got {draw.DepthTestedVertexCount}");

        draw.Clear();
        Matrix4x4 vp = Matrix4x4.CreateLookAt(new Vector3(0f, 2f, 5f), Vector3.Zero, Vector3.UnitY)
            * Matrix4x4.CreatePerspectiveFieldOfView(MathF.PI / 3f, 16f / 9f, 0.1f, 20f);
        Check(Matrix4x4.Invert(vp, out Matrix4x4 invVp), "invert VP");
        draw.DrawFrustum(invVp, red);
        Check(draw.DepthTestedVertexCount == 24, $"DrawFrustum expected 24 verts, got {draw.DepthTestedVertexCount}");

        draw.Clear();
        draw.DrawGrid(Vector3.Zero, halfCount: 4, cellSize: 1f, majorEvery: 2, red, red);
        Check(draw.DepthTestedVertexCount == (2 * 4 + 1) * 4, $"DrawGrid expected 36 verts, got {draw.DepthTestedVertexCount}");

        // NaN / Inf inputs must be silently ignored without poisoning vertex buffers.
        draw.Clear();
        draw.DrawLine(new Vector3(float.NaN, 0f, 0f), Vector3.One, red);
        draw.DrawRay(Vector3.Zero, Vector3.Zero, 1f, red);
        draw.DrawWireSphere(Vector3.Zero, -1f, red);
        draw.DrawCone(Vector3.Zero, Vector3.UnitY, 2f, float.PositiveInfinity, red);
        Check(draw.IsEmpty, "invalid/NaN primitives must emit 0 vertices");

        // Regression for Finding 1: SpotLight with OuterConeDegrees < 0.5f must never throw in EmitSceneVisualizations.
        var reg = new Scripting.Managed.Scene.SceneComponentRegistry();
        RenderingSceneComponents.Register(reg);
        var scene = new Scripting.Managed.Scene.Scene { Name = "SpotEdge" };
        var spotEntity = new Scripting.Managed.Scene.Entity
        {
            Id = "spot-1",
            Name = "NarrowSpot",
            Transform = Scripting.Managed.Scene.Transform.Identity(),
        };
        spotEntity.AddComponent(new SpotLight { Enabled = true, Range = 8f, InnerConeDegrees = 10f, OuterConeDegrees = 0f }, reg);
        scene.Entities.Add(spotEntity);
        var spotEntityTiny = new Scripting.Managed.Scene.Entity
        {
            Id = "spot-2",
            Name = "TinySpot",
            Transform = Scripting.Managed.Scene.Transform.Identity(),
        };
        spotEntityTiny.AddComponent(new SpotLight { Enabled = true, Range = 5f, InnerConeDegrees = 0.1f, OuterConeDegrees = 0.25f }, reg);
        scene.Entities.Add(spotEntityTiny);
        var spotDraw = new DebugDraw3D();
        DebugLineRenderer.EmitSceneVisualizations(
            spotDraw,
            new DebugDrawOptions(true, false, true, false, false, false),
            scene,
            reg,
            null,
            16f / 9f);
        Check(spotDraw.TotalVertexCount > 0, "Narrow SpotLight visualization must clamp safely without throwing");
    }

    private static void DebugDraw_CapacityTruncation_And_ZeroAllocSteadyState()
    {
        var draw = new DebugDraw3D();
        var c = new Vector4(0.2f, 0.8f, 0.4f, 1f);
        for (int i = 0; i < DebugDraw3D.MaxVerticesPerChannel; ++i)
            draw.DrawLine(Vector3.Zero, Vector3.UnitY, c);
        Check(draw.DepthTestedVertexCount == DebugDraw3D.MaxVerticesPerChannel,
            $"Depth channel must truncate cleanly at {DebugDraw3D.MaxVerticesPerChannel}, got {draw.DepthTestedVertexCount}");
        Check((draw.DepthTestedVertexCount & 1) == 0, "Vertex count must remain even for line list");

        // Warm up steady-state pool, then assert 0 B heap allocation across Clear + Draw cycles.
        var steady = new DebugDraw3D();
        for (int w = 0; w < 3; ++w)
        {
            steady.Clear();
            steady.DrawGrid(Vector3.Zero, 8, 1f, 4, c, c);
            steady.DrawWireSphere(Vector3.UnitY, 1.5f, c, 16);
            steady.DrawCross(Vector3.Zero, 0.5f, c, overlay: true);
        }
        long before = GC.GetAllocatedBytesForCurrentThread();
        for (int f = 0; f < 10; ++f)
        {
            steady.Clear();
            steady.DrawGrid(Vector3.Zero, 8, 1f, 4, c, c);
            steady.DrawWireSphere(Vector3.UnitY, 1.5f, c, 16);
            steady.DrawCross(Vector3.Zero, 0.5f, c, overlay: true);
        }
        long after = GC.GetAllocatedBytesForCurrentThread();
        Check(after == before, $"Steady-state Clear()+Draw allocated {after - before} bytes (expected 0)");
    }

    private static void EditorPreferences_DebugDraw_RoundTrip_And_LegacyDefaults()
    {
        string tempDir = Path.Combine(Path.GetTempPath(), "cascaded-ed12-prefs-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(tempDir);
        string prevNoPrefs = Environment.GetEnvironmentVariable(EditorPreferencesStore.NoPrefsVariable);
        try
        {
            Environment.SetEnvironmentVariable(EditorPreferencesStore.NoPrefsVariable, null);
            var store = EditorPreferencesStore.Open(tempDir);
            Check(store.Current.DebugDrawEnabled && store.Current.DebugDrawShowGrid &&
                  store.Current.DebugDrawShowLights && store.Current.DebugDrawShowCameras &&
                  !store.Current.DebugDrawShowColliders && !store.Current.DebugDrawShowSkeletons,
                  "default EditorPreferences DebugDraw flags mismatch");

            var updated = store.Current.Clone();
            updated.DebugDrawEnabled = false;
            updated.DebugDrawShowGrid = false;
            updated.DebugDrawShowColliders = true;
            updated.DebugDrawShowSkeletons = true;
            Check(store.Update(updated, nowMs: 1000) && store.Flush(), "EditorPreferencesStore flush failed");

            var reloaded = EditorPreferencesStore.Open(tempDir);
            Check(!reloaded.Current.DebugDrawEnabled && !reloaded.Current.DebugDrawShowGrid &&
                  reloaded.Current.DebugDrawShowColliders && reloaded.Current.DebugDrawShowSkeletons &&
                  reloaded.Current.DebugDrawShowLights && reloaded.Current.DebugDrawShowCameras,
                  "EditorPreferencesStore DebugDraw round-trip mismatch");

            // Legacy JSON lacking debugDraw* keys must load cleanly with PreviewDefault values and 0 warnings.
            File.WriteAllText(reloaded.FilePath, "{\"schemaVersion\":1,\"snapEnabled\":true,\"snapPresetIndex\":2}\n");
            var legacy = EditorPreferencesStore.Open(tempDir);
            Check(legacy.Current.SnapEnabled && legacy.Current.DebugDrawEnabled &&
                  legacy.Current.DebugDrawShowGrid && legacy.Current.DebugDrawShowLights &&
                  legacy.Current.DebugDrawShowCameras && !legacy.Current.DebugDrawShowSkeletons &&
                  string.IsNullOrEmpty(legacy.LastWarning),
                  $"Legacy preferences JSON failed clean DebugDraw defaults: warn='{legacy.LastWarning}'");
        }
        finally
        {
            Environment.SetEnvironmentVariable(EditorPreferencesStore.NoPrefsVariable, prevNoPrefs);
            if (Directory.Exists(tempDir)) Directory.Delete(tempDir, recursive: true);
        }
    }

    private static void Pkg03_AssemblyIsolation()
    {
        var editorRefs = typeof(ImGuiEditorShell).Assembly.GetReferencedAssemblies()
            .Select(a => a.Name ?? string.Empty).ToHashSet(StringComparer.OrdinalIgnoreCase);
        Check(!editorRefs.Contains("Cascaded.Rendering"), "PKG-03 violation: Scripting.Editor must NOT reference Cascaded.Rendering");
        Check(!editorRefs.Contains("Cascaded.Animation"), "PKG-03 violation: Scripting.Editor must NOT reference Cascaded.Animation");
        Check(!editorRefs.Contains("Cascaded.Jolt"), "PKG-03 violation: Scripting.Editor must NOT reference Cascaded.Jolt");

        var managedRefs = typeof(DebugDraw3D).Assembly.GetReferencedAssemblies()
            .Select(a => a.Name ?? string.Empty).ToHashSet(StringComparer.OrdinalIgnoreCase);
        Check(!managedRefs.Contains("Cascaded.Rendering"), "PKG-03 violation: Scripting.Managed must NOT reference Cascaded.Rendering");
        Check(!managedRefs.Contains("Scripting.Editor"), "PKG-03 violation: Scripting.Managed must NOT reference Scripting.Editor");
    }

    private static void Template3D_PrebuiltMeshAndMaterials_Valid()
    {
        string cur = AppContext.BaseDirectory;
        string repoRoot = null;
        for (int i = 0; i < 8 && !string.IsNullOrEmpty(cur); ++i)
        {
            if (Directory.Exists(Path.Combine(cur, "Templates", "3D")))
            {
                repoRoot = cur;
                break;
            }
            cur = Path.GetDirectoryName(cur);
        }
        Check(!string.IsNullOrEmpty(repoRoot), "Could not locate repo root for Templates/3D check");

        string meshPath = Path.Combine(repoRoot, "Templates", "3D", "CAAssets", "Meshes", "UnitCube.mesh");
        Check(File.Exists(meshPath), "Missing Templates/3D/CAAssets/Meshes/UnitCube.mesh");
        Mesh cube = Mesh.ParseMesh(File.ReadAllBytes(meshPath), meshPath);
        Check(cube.VertexCount == 24 && cube.IndexCount == 36 && cube.HasPositionStream && cube.HasAttributeStream &&
              cube.Submeshes != null && cube.Submeshes.Length == 1,
              $"UnitCube.mesh unexpected payload: verts={cube.VertexCount} idx={cube.IndexCount}");

        RenderingSceneComponents.Register(new Scripting.Managed.Scene.SceneComponentRegistry());
        foreach (string matName in new[] { "Ground.mat", "Hero.mat", "Accent.mat" })
        {
            string matPath = Path.Combine(repoRoot, "Templates", "3D", "CAAssets", "Materials", matName);
            Check(File.Exists(matPath), $"Missing Templates/3D/CAAssets/Materials/{matName}");
            object decoded = GeneratedAssetCodec.Decode(File.ReadAllBytes(matPath), matPath, out _);
            Check(decoded is PbrMaterial, $"Failed to decode {matName} as PbrMaterial");
        }

        string oldBasicLit = Path.Combine(repoRoot, "Templates", "3D", "CAResources", "Shaders", "BasicLit.slang");
        Check(!File.Exists(oldBasicLit), "Legacy Templates/3D/CAResources/Shaders/BasicLit.slang must be removed");
    }
}
