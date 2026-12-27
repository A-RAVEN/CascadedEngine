using System;
using System.Linq;
using System.Numerics;
using System.Text.Json;
using Cascaded.Jolt;
using Cascaded.Math3D;
using Scripting.Managed;
using Scripting.Managed.Scene;

public sealed class Game : IGameScript, IWorkerConsumer, IProjectSceneComponents
{
    private NativeWorkers workers;
    private JoltRuntime runtime;
    private JoltWorld persistent;
    private JoltSceneWorld temporaryScene;
    private PlayLifetime previous;

    public void InitializeWorkers(NativeWorkers value) => workers = value;

    public void RegisterSceneComponents(SceneComponentRegistry registry) =>
        JoltSceneComponents.Register(registry);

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
        Verify3D11SceneBodies();
        Verify3D12SpatialQueries();
        if (Environment.GetEnvironmentVariable("JOLT_REJECT_CANDIDATE") == "1")
            throw new Exception("Jolt candidate failure");
    }

    private void Verify3D11SceneBodies()
    {
        var registry = new SceneComponentRegistry();
        JoltSceneComponents.Register(registry);
        registry.Register(new SceneComponentCodec<TransformParentStub>(
            "transform.parent", 1, "Fixture/TransformParent", static () => new TransformParentStub(),
            new ComponentField<TransformParentStub, string>("ParentId", FieldFormats.String,
                static c => c.ParentId, static (c, v) => { c.ParentId = v; return c; })));

        var editorDoc = Scene.Create("PhysicsSandbox");
        var ground = editorDoc.AddEntity("ground");
        ground.Transform.Position = SceneValues.Vec(0, -0.5f, 0);
        ground.AddComponent(new BoxCollider3D { HalfExtents = new Vector3(25, 0.5f, 25), Friction = 0.3f }, registry);

        var rampRoot = editorDoc.AddEntity("rampRoot");
        rampRoot.Transform.Position = SceneValues.Vec(0, 1.5f, 0);
        var ramp = editorDoc.AddEntity("ramp");
        ramp.Transform.Rotation = SceneValues.Vec(0, 0, -MathF.PI / 6f); // -30 deg slope downward toward +X
        ramp.AddComponent(new TransformParentStub { ParentId = rampRoot.Id }, registry);
        ramp.AddComponent(new BoxCollider3D { HalfExtents = new Vector3(3.5f, 0.25f, 2.0f), Friction = 0.05f }, registry);

        var box = editorDoc.AddEntity("box");
        box.Transform.Position = SceneValues.Vec(0, 3.0f, 0);
        box.Transform.Scale = SceneValues.Vec(2f, 1f, 1f);
        box.AddComponent(new BoxCollider3D { HalfExtents = new Vector3(0.5f, 0.5f, 0.5f), Friction = 0.05f }, registry);
        box.AddComponent(new RigidBody3D { Motion = BodyMotionType.Dynamic, Mass = 2f, LinearDamping = 0.01f }, registry);

        var sphere = editorDoc.AddEntity("sphere");
        sphere.Transform.Position = SceneValues.Vec(-8f, 4.0f, 0);
        sphere.AddComponent(new SphereCollider3D { Radius = 0.5f }, registry);
        sphere.AddComponent(new RigidBody3D { Motion = BodyMotionType.Dynamic, Mass = 1f }, registry);

        var capsule = editorDoc.AddEntity("capsule");
        capsule.Transform.Position = SceneValues.Vec(-12f, 4.0f, 0);
        capsule.AddComponent(new CapsuleCollider3D { HalfHeight = 0.5f, Radius = 0.35f }, registry);
        capsule.AddComponent(new RigidBody3D { Motion = BodyMotionType.Dynamic, Mass = 1f }, registry);

        var invalid = editorDoc.AddEntity("invalid");
        invalid.AddComponent(new BoxCollider3D { HalfExtents = new Vector3(-1f, 0.5f, 0.5f) }, registry);

        string tmpDir = Environment.GetEnvironmentVariable("CASCADED_TMP_DIR")
            ?? System.IO.Path.Combine(System.IO.Directory.GetCurrentDirectory(), "tmp");
        System.IO.Directory.CreateDirectory(tmpDir);
        string tempScenePath = System.IO.Path.Combine(tmpDir, $"cascaded-jolt-3d11-{Guid.NewGuid():N}.scene");
        Scene play1, play2;
        try
        {
            SceneCodec.Save(editorDoc, tempScenePath);
            play1 = SceneCodec.Load(tempScenePath);
            play2 = SceneCodec.Load(tempScenePath);
        }
        finally
        {
            try { System.IO.File.Delete(tempScenePath); } catch { }
        }

        Vector3 RunPlay(Scene playCopy, out int bodyCount, out string[] diags)
        {
            using var sceneWorld = JoltSceneWorld.Create(runtime, playCopy, registry);
            bodyCount = sceneWorld.TrackedBodyCount;
            diags = sceneWorld.Diagnostics.ToArray();
            var clock = new FixedStepClock(1.0 / 60.0);
            for (int i = 0; i < 240; ++i)
                sceneWorld.Step(clock, 1.0 / 60.0);

            var simBox = playCopy.Entities.Single(e => e.Name == "box");
            var simSphere = playCopy.Entities.Single(e => e.Name == "sphere");
            var simCapsule = playCopy.Entities.Single(e => e.Name == "capsule");
            if (simBox.Transform.Scale.x != 2f || simBox.Transform.Scale.y != 1f || simBox.Transform.Scale.z != 1f)
                throw new Exception("3D-11 writeback altered dynamic box scale");
            if (simBox.Transform.Position.x <= 1.5f)
                throw new Exception($"3D-11 box did not slide down rotated ramp: x={simBox.Transform.Position.x}");
            if (MathF.Abs(simSphere.Transform.Position.y - 0.5f) > 0.06f)
                throw new Exception($"3D-11 sphere settle height unexpected: y={simSphere.Transform.Position.y}");
            if (MathF.Abs(simCapsule.Transform.Position.y - 0.85f) > 0.06f)
                throw new Exception($"3D-11 capsule settle height unexpected: y={simCapsule.Transform.Position.y}");
            var finalPos = new Vector3(simBox.Transform.Position.x, simBox.Transform.Position.y, simBox.Transform.Position.z);
            sceneWorld.Dispose();
            bool threwDisposed = false;
            try { sceneWorld.StepFixed(1f / 60f); }
            catch (ObjectDisposedException) { threwDisposed = true; }
            if (!threwDisposed) throw new Exception("3D-11 disposed JoltSceneWorld accepted StepFixed");
            return finalPos;
        }

        var pos1 = RunPlay(play1, out int count1, out var diags1);
        if (count1 != 5) throw new Exception($"3D-11 expected 5 valid bodies, got {count1}");
        if (!diags1.Any(d => d.Contains(invalid.Id)))
            throw new Exception($"3D-11 missing diagnostic for invalid entity {invalid.Id}");
        if (box.Transform.Position.x != 0f || box.Transform.Position.y != 3.0f)
            throw new Exception("3D-11 play mutated source editor document");

        var pos2 = RunPlay(play2, out _, out _);
        if (Vector3.Distance(pos1, pos2) > 1e-4f)
            throw new Exception($"3D-11 repeat play diverged: {pos1} vs {pos2}");
        Console.WriteLine($"Jolt 3D-11 scene bodies verified (bodies={count1}, rampSlideBox={pos1}, diags={diags1.Length})");
    }

    private void Verify3D12SpatialQueries()
    {
        var registry = new SceneComponentRegistry();
        JoltSceneComponents.Register(registry);
        var scene = Scene.Create("SpatialQueries");

        // Stack three boxes along -Z on distinct object layers: Layer 2 at z=-2, Layer 1 at z=-5, Layer 0 at z=-8
        var nearChar = scene.AddEntity("near-char");
        nearChar.Transform.Position = SceneValues.Vec(0, 1, -2);
        nearChar.AddComponent(new BoxCollider3D { HalfExtents = new Vector3(1, 1, 0.5f), Layer = PhysicsLayers.Character }, registry);

        var midDyn = scene.AddEntity("mid-dyn");
        midDyn.Transform.Position = SceneValues.Vec(0, 1, -5);
        midDyn.AddComponent(new BoxCollider3D { HalfExtents = new Vector3(1, 1, 0.5f), Layer = PhysicsLayers.Dynamic }, registry);
        midDyn.AddComponent(new RigidBody3D { Motion = BodyMotionType.Dynamic, GravityFactor = 0f }, registry);

        var farStatic = scene.AddEntity("far-static");
        farStatic.Transform.Position = SceneValues.Vec(0, 1, -8);
        farStatic.AddComponent(new BoxCollider3D { HalfExtents = new Vector3(1, 1, 0.5f), Layer = PhysicsLayers.Static }, registry);

        // 30-degree slope at x=+10 for capsule/sphere/box sweeps
        var slope = scene.AddEntity("slope30");
        slope.Transform.Position = SceneValues.Vec(10, 0, 0);
        slope.Transform.Rotation = SceneValues.Vec(0, 0, MathF.PI / 6f); // +30 deg around Z
        slope.AddComponent(new BoxCollider3D { HalfExtents = new Vector3(5, 0.25f, 5), Layer = PhysicsLayers.Static }, registry);

        using var sceneWorld = JoltSceneWorld.Create(runtime, scene, registry);
        if (!sceneWorld.TryGetBody(nearChar.Id, out var nearBody)) throw new Exception("3D-12 missing nearChar body");

        // 1. Raycast closest & RaycastAll sorted order
        if (!sceneWorld.Raycast(new Vector3(0, 1, 0), -Vector3.UnitZ, 20f, out var hitAll) || hitAll.EntityId != nearChar.Id)
            throw new Exception($"3D-12 expected near-char hit, got {hitAll.EntityId}");
        var allHits = sceneWorld.RaycastAll(new Vector3(0, 1, 0), -Vector3.UnitZ, 20f);
        if (allHits.Length != 3 || allHits[0].EntityId != nearChar.Id || allHits[1].EntityId != midDyn.Id || allHits[2].EntityId != farStatic.Id)
            throw new Exception($"3D-12 RaycastAll order mismatch: {string.Join(",", allHits.Select(h => h.EntityId))}");
        if (!(allHits[0].Distance < allHits[1].Distance && allHits[1].Distance < allHits[2].Distance))
            throw new Exception("3D-12 RaycastAll distances not ascending");

        // 2. Single-layer mask skips nearer bodies on other layers
        if (!sceneWorld.Raycast(new Vector3(0, 1, 0), -Vector3.UnitZ, 20f, out var staticOnly, PhysicsLayers.Mask(PhysicsLayers.Static)) ||
            staticOnly.EntityId != farStatic.Id || staticOnly.ObjectLayer != PhysicsLayers.Static)
            throw new Exception($"3D-12 static layer mask failed: {staticOnly.EntityId}");

        // 3. ignoreBodyId skips near-char and hits mid-dyn
        if (!sceneWorld.Raycast(new Vector3(0, 1, 0), -Vector3.UnitZ, 20f, out var ignoredHit, PhysicsLayers.AllMask, nearBody.Id) ||
            ignoredHit.EntityId != midDyn.Id)
            throw new Exception($"3D-12 ignoreBodyId failed: {ignoredHit.EntityId}");

        // 4. Empty direction misses
        if (sceneWorld.Raycast(new Vector3(0, 1, 0), Vector3.UnitZ, 20f, out _))
            throw new Exception("3D-12 ray into empty +Z unexpectedly hit");

        // 5. Capsule, Sphere, Box sweeps onto 30-degree slope verify outward normal (~30 deg from +Y)
        if (!sceneWorld.SweepCapsule(new Vector3(10, 4, 0), Quaternion.Identity, 0.5f, 0.35f, new Vector3(0, -10, 0), out var capHit) ||
            capHit.EntityId != slope.Id)
            throw new Exception($"3D-12 SweepCapsule missed slope: {capHit.EntityId}");
        float slopeDeg = MathF.Acos(Math.Clamp(capHit.WorldNormal.Y, -1f, 1f)) * (180f / MathF.PI);
        if (MathF.Abs(slopeDeg - 30f) > 1.5f)
            throw new Exception($"3D-12 SweepCapsule normal angle expected ~30 deg, got {slopeDeg:F2} (n={capHit.WorldNormal})");

        if (!sceneWorld.SweepSphere(new Vector3(10, 4, 0), 0.4f, new Vector3(0, -10, 0), out var sphHit) ||
            sphHit.EntityId != slope.Id)
            throw new Exception("3D-12 SweepSphere missed slope");

        if (!sceneWorld.SweepBox(new Vector3(10, 4, 0), Quaternion.Identity, new Vector3(0.4f), new Vector3(0, -10, 0), out var boxHit) ||
            boxHit.EntityId != slope.Id)
            throw new Exception("3D-12 SweepBox missed slope");

        // 6. OverlapSphere layer filtering
        var overlapAll = sceneWorld.OverlapSphere(new Vector3(0, 1, -3.5f), 2.5f, PhysicsLayers.AllMask);
        if (!overlapAll.Any(o => o.EntityId == nearChar.Id) || !overlapAll.Any(o => o.EntityId == midDyn.Id))
            throw new Exception("3D-12 OverlapSphere missing expected entities");
        var overlapDyn = sceneWorld.OverlapSphere(new Vector3(0, 1, -3.5f), 2.5f, PhysicsLayers.Mask(PhysicsLayers.Dynamic));
        if (overlapDyn.Length != 1 || overlapDyn[0].EntityId != midDyn.Id)
            throw new Exception($"3D-12 OverlapSphere layer mask failed (count={overlapDyn.Length})");

        // 7. Removing body immediately makes raycast pass through to next body
        if (!sceneWorld.RemoveEntityBody(nearChar.Id))
            throw new Exception("3D-12 RemoveEntityBody failed");
        if (!sceneWorld.Raycast(new Vector3(0, 1, 0), -Vector3.UnitZ, 20f, out var afterRemove) || afterRemove.EntityId != midDyn.Id)
            throw new Exception($"3D-12 raycast still hit removed body: {afterRemove.EntityId}");

        // 8. Invalid query args rejected; disposed world throws ObjectDisposedException
        bool rejected = false;
        try { sceneWorld.Raycast(Vector3.Zero, Vector3.Zero, 10f, out _); }
        catch (ArgumentOutOfRangeException) { rejected = true; }
        if (!rejected) throw new Exception("3D-12 zero direction raycast not rejected");

        sceneWorld.Dispose();
        bool threwDisposed = false;
        try { sceneWorld.Raycast(Vector3.Zero, -Vector3.UnitZ, 10f, out _); }
        catch (ObjectDisposedException) { threwDisposed = true; }
        if (!threwDisposed) throw new Exception("3D-12 disposed world accepted Raycast");

        Console.WriteLine($"Jolt 3D-12 spatial queries verified (allHits={allHits.Length}, slopeAngle={slopeDeg:F2}deg)");
    }

    private struct TransformParentStub
    {
        public string ParentId = string.Empty;
        public TransformParentStub() { }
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
        if (temporaryScene != null)
        {
            try { temporaryScene.StepFixed(1f / 60); throw new Exception("SceneWorld survived play"); }
            catch (ObjectDisposedException) {}
        }
        var reg = new SceneComponentRegistry();
        JoltSceneComponents.Register(reg);
        var playScene = Scene.Create("PlaySession");
        var g = playScene.AddEntity("g");
        g.Transform.Position = SceneValues.Vec(0, -0.5f, 0);
        g.AddComponent(new BoxCollider3D { HalfExtents = new Vector3(5, 0.5f, 5) }, reg);
        var b = playScene.AddEntity("b");
        b.Transform.Position = SceneValues.Vec(0, 2, 0);
        b.AddComponent(new BoxCollider3D { HalfExtents = new Vector3(0.5f) }, reg);
        b.AddComponent(new RigidBody3D(), reg);
        temporaryScene = JoltSceneWorld.Create(runtime, playScene, reg);
        if (!update.Play.TryRegister(temporaryScene)) throw new Exception("Inactive play");
        temporaryScene.Step(update.Simulation ?? new FixedStepClock(), 1.0 / 60.0);
        previous = update.Play;
    }
}
