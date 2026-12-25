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
        var projection = new SceneView(System.Numerics.Matrix4x4.Identity, 90, 1, 10).ViewProjection(320, 240);
        foreach (var (z, expected) in new[] { (-1f, 0f), (-10f, 1f) })
        {
            var projected = System.Numerics.Vector4.Transform(new System.Numerics.Vector4(0, 0, z, 1), projection);
            if (MathF.Abs(projected.Z / projected.W - expected) > .00001f) throw new Exception("Camera depth range");
        }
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
