using System;
using System.Numerics;
using Cascaded.Jolt;
using Cascaded.Math3D;
using Scripting.Managed;
using Scripting.Managed.Scene;

public sealed class Game : IGameScript, IWorkerConsumer
{
    private NativeWorkers workers;
    private JoltRuntime runtime;
    private JoltWorld persistent;
    private JoltWorld temporary;
    private PlayLifetime previous;

    public void InitializeWorkers(NativeWorkers value) => workers = value;

    public void OnEngineReady()
    {
        runtime = JoltRuntime.Create(workers);
        persistent = runtime.CreateWorld();
        persistent.AddBox(new(0, -0.5f, 0), new(10, 0.5f, 10), false);
        var body = persistent.AddBox(new(0, 5, 0), new(0.5f), true);
        // Add an off-center dynamic box colliding with the first box edge to induce real 3D rotation
        var tumbler = persistent.AddBox(new(0.85f, 7.5f, 0.35f), new(0.5f), true);
        float start = body.Pose.Position.Y;
        for (int i = 0; i < 240; ++i) persistent.Step(1f / 60);
        float end = body.Pose.Position.Y;
        if (start != 5 || Math.Abs(end - 0.5f) > 0.03f) throw new Exception($"Unexpected height {end}");
        Console.WriteLine($"Jolt height {start} -> {end}, tolerance 0.03");

        // 3D-01: Verify real JoltPose -> RigidPose3D -> Transform Euler round-trip (q and -q) preserving scale
        foreach (var joltPose in new[] { body.Pose, tumbler.Pose })
        {
            var origMatrix = Matrix4x4.CreateFromQuaternion(Quaternion.Normalize(joltPose.Rotation));
            foreach (float sign in new[] { 1f, -1f })
            {
                var q = new Quaternion(joltPose.Rotation.X * sign, joltPose.Rotation.Y * sign,
                                       joltPose.Rotation.Z * sign, joltPose.Rotation.W * sign);
                var t = Transform.Identity();
                t.Scale = SceneValues.Vec(2f, 3f, 4f);
                var pos = Vector3.Zero;
                var euler = Vector3.Zero;
                Space3D.ApplyRigidPose(new RigidPose3D(joltPose.Position, q), ref pos, ref euler);
                t.Position = SceneValues.Vec(pos.X, pos.Y, pos.Z);
                t.Rotation = SceneValues.Vec(euler.X, euler.Y, euler.Z);
                if (t.Scale.x != 2f || t.Scale.y != 3f || t.Scale.z != 4f)
                    throw new Exception("Jolt pose writeback altered scale");
                var recon = Space3D.CreateRotationMatrix(euler);
                foreach (var axis in new[] { Vector3.UnitX, Vector3.UnitY, Vector3.UnitZ })
                {
                    float err = Vector3.Distance(Vector3.TransformNormal(axis, origMatrix),
                                                 Vector3.TransformNormal(axis, recon));
                    if (err > 1e-4f) throw new Exception($"Jolt pose axis mismatch {err}");
                }
            }
        }
        Console.WriteLine($"Jolt 3D-01 pose round-trip verified (tumbler pos={tumbler.Pose.Position}, rot={tumbler.Pose.Rotation})");
        if (Environment.GetEnvironmentVariable("JOLT_REJECT_CANDIDATE") == "1")
            throw new Exception("Jolt candidate failure");
    }

    public void OnStart()
    {
        // Keep the following updates active after the drop test has gone to sleep.
        persistent.AddBox(new(2, 10, 0), new(0.5f), true);
        persistent.Step(1f / 60);
    }

    public void OnUpdate(GameUpdateContext update)
    {
        persistent.Step(1f / 60);
        if (update.Play == null || update.Play == previous) return;
        if (temporary != null)
        {
            try { temporary.Step(1f / 60); throw new Exception("World survived play"); }
            catch (ObjectDisposedException) {}
        }
        temporary = runtime.CreateWorld();
        if (!update.Play.TryRegister(temporary)) throw new Exception("Inactive play");
        temporary.Step(1f / 60);
        previous = update.Play;
    }
}
