using System;
using Scripting.Managed;
using Scripting.Managed.Scene;

namespace Cascaded.Samples.Mesh3D;

internal sealed class MatrixChecks : IGameScript
{
    public void OnEngineReady()
    {
        if (Environment.GetEnvironmentVariable("CASCADED_CSHARP_SCENE_PROBE") != "1") return;
        var transform = Transform.Identity();
        transform.Scale = SceneValues.Vec(-2, .5f, 3);
        transform.Rotation = SceneValues.Vec(MathF.PI / 2, MathF.PI / 2, MathF.PI / 2);
        transform.Position = SceneValues.Vec(3, -2, 5);
        var p = System.Numerics.Vector3.Transform(new(1, 2, 3), SceneView.Model(transform));
        if (System.Numerics.Vector3.Distance(p, new(12, -1, 7)) > .00001f)
            throw new Exception("Model TRS rotation order: " + p);
        var projection = new SceneView(System.Numerics.Matrix4x4.Identity, 90, 1, 10).ViewProjection(640, 320);
        foreach (var (z, expected) in new[] { (-1f, 0f), (-10f, 1f) })
        {
            var projected = System.Numerics.Vector4.Transform(new System.Numerics.Vector4(0, 0, z, 1), projection);
            if (MathF.Abs(projected.Z / projected.W - expected) > .00001f) throw new Exception("Camera depth range");
        }
        var rightProjected = System.Numerics.Vector4.Transform(new System.Numerics.Vector4(1, 0, -1, 1), projection);
        if (MathF.Abs(rightProjected.X / rightProjected.W - 0.5f) > .00001f)
            throw new Exception("Camera aspect NDC X: " + (rightProjected.X / rightProjected.W));

        // Verify camera scale isolation via SceneView.FromEntity
        var camScene = new Scene();
        var camA = camScene.AddEntity("CamUnit");
        camA.Camera = new Camera();
        camA.Transform.Position = SceneValues.Vec(1, 2, 3);
        camA.Transform.Rotation = SceneValues.Vec(0.2f, -0.4f, 0.1f);
        var camB = camScene.AddEntity("CamScaled");
        camB.Camera = new Camera();
        camB.Transform.Position = camA.Transform.Position;
        camB.Transform.Rotation = camA.Transform.Rotation;
        camB.Transform.Scale = SceneValues.Vec(5, -3, 0.25f);
        var vpA = SceneView.FromEntity(camScene, camA.Id).ViewProjection(640, 320);
        var vpB = SceneView.FromEntity(camScene, camB.Id).ViewProjection(640, 320);
        var probePt = new System.Numerics.Vector4(0.5f, -0.5f, -3f, 1f);
        if (System.Numerics.Vector4.Distance(System.Numerics.Vector4.Transform(probePt, vpA),
            System.Numerics.Vector4.Transform(probePt, vpB)) > 1e-5f)
            throw new Exception("Camera scale leaked into view-projection");
    }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update)
    {
        if (Environment.GetEnvironmentVariable("CASCADED_SCOPED_TASK_TEST") == "1")
            CascadedGame.ScopedTaskAcceptance.Tick();
        // Fixture commands remain usable when both legacy probes are disabled.
        if (Environment.GetEnvironmentVariable("MESH_FIXTURE_SCENE") is { Length: > 0 } file)
            SceneRuntime.Register(SceneCodec.Load(file));
        string phase = Environment.GetEnvironmentVariable("MESH_FIXTURE_PHASE")
            ?? Environment.GetEnvironmentVariable("CASCADED_SCENE_MESH_PHASE");
        if (!string.IsNullOrEmpty(phase)) CascadedGame.SceneMeshAcceptance.Step(phase, update.Input);
    }
}
