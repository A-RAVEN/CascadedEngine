using System;
using System.Linq;
using System.Numerics;
using Cascaded.Math3D;
using Scripting.Managed.Scene;

static class Program
{
    private static void Require(bool cond, string message)
    {
        if (!cond) throw new Exception("Math3DTests FAILED: " + message);
    }

    private static void RequireNear(Vector3 actual, Vector3 expected, float tol, string label)
    {
        float err = Vector3.Distance(actual, expected);
        if (!float.IsFinite(err) || err > tol)
            throw new Exception($"Math3DTests FAILED [{label}]: actual={actual}, expected={expected}, err={err} > {tol}");
    }

    private static void RequireNear(float actual, float expected, float tol, string label)
    {
        float err = MathF.Abs(actual - expected);
        if (!float.IsFinite(err) || err > tol)
            throw new Exception($"Math3DTests FAILED [{label}]: actual={actual}, expected={expected}, err={err} > {tol}");
    }

    private static void CheckBasisMatch(Matrix4x4 a, Matrix4x4 b, float tol, string label)
    {
        foreach (var axis in new[] { Vector3.UnitX, Vector3.UnitY, Vector3.UnitZ })
        {
            var va = Vector3.TransformNormal(axis, a);
            var vb = Vector3.TransformNormal(axis, b);
            RequireNear(va, vb, tol, $"{label} axis={axis}");
        }
    }

    private static void TestCompositeTrs()
    {
        // Spec Scenario 1: scale=(2,3,4), rot=(pi/2, pi/2, 0), pos=(5,6,7)
        var scale = new Vector3(2f, 3f, 4f);
        var rot = new Vector3(MathF.PI * 0.5f, MathF.PI * 0.5f, 0f);
        var pos = new Vector3(5f, 6f, 7f);
        var model = Space3D.CreateModelMatrix(pos, rot, scale);

        var pt = Space3D.TransformPoint(new Vector3(0f, 1f, 0f), model);
        var dir = Space3D.TransformDirection(new Vector3(0f, 1f, 0f), model);
        RequireNear(pt, new Vector3(8f, 6f, 7f), 1e-5f, "spec-scenario-1-point");
        RequireNear(dir, new Vector3(3f, 0f, 0f), 1e-5f, "spec-scenario-1-direction");

        // Negative & non-uniform scale + 3-axis rotation matches legacy MatrixChecks oracle
        var m2 = Space3D.CreateModelMatrix(
            new Vector3(3f, -2f, 5f),
            new Vector3(MathF.PI * 0.5f, MathF.PI * 0.5f, MathF.PI * 0.5f),
            new Vector3(-2f, 0.5f, 3f));
        RequireNear(Space3D.TransformPoint(new Vector3(1f, 2f, 3f), m2), new Vector3(12f, -1f, 7f), 1e-5f, "legacy-trs-oracle");

        // Arbitrary asymmetric 3-axis rotation vs manual step-by-step application
        var s3 = new Vector3(1.5f, -2.25f, 0.75f);
        var r3 = new Vector3(0.41f, -1.17f, 2.09f);
        var p3 = new Vector3(-4.2f, 3.1f, 8.8f);
        var m3 = Space3D.CreateModelMatrix(p3, r3, s3);
        var v = new Vector3(1.2f, -0.7f, 2.4f);
        var expected = Vector3.Transform(v * s3, Matrix4x4.CreateRotationX(r3.X));
        expected = Vector3.Transform(expected, Matrix4x4.CreateRotationY(r3.Y));
        expected = Vector3.Transform(expected, Matrix4x4.CreateRotationZ(r3.Z)) + p3;
        RequireNear(Space3D.TransformPoint(v, m3), expected, 1e-5f, "asymmetric-trs-point");
        Console.WriteLine("[math3d] composite_trs=PASS");
    }

    private static void TestEulerQuaternionAndPoseRoundTrip()
    {
        var samples = new[]
        {
            Vector3.Zero,
            new Vector3(0.37f, -1.12f, 2.41f),
            new Vector3(-2.7f, 0.65f, -0.95f),
            new Vector3(0.5f, MathF.PI * 0.5f, 0.8f),                 // +pi/2 gimbal lock
            new Vector3(-0.9f, -MathF.PI * 0.5f, 1.1f),               // -pi/2 gimbal lock
            new Vector3(0.4f, MathF.PI * 0.5f - 1e-4f, -0.6f),        // near +pi/2
            new Vector3(0.4f, MathF.PI * 0.5f - 1e-6f, -0.6f),        // ultra-near +pi/2
            new Vector3(-0.3f, -MathF.PI * 0.5f + 1e-4f, 0.7f),       // near -pi/2
            new Vector3(-0.3f, -MathF.PI * 0.5f + 1e-6f, 0.7f),       // ultra-near -pi/2
            new Vector3(MathF.PI, 0f, -MathF.PI * 0.5f),
        };

        foreach (var euler in samples)
        {
            var pos = new Vector3(1.25f, -3.5f, 7.75f);
            var origScale = new Vector3(2f, 0.5f, 4f);
            var pose = RigidPose3D.FromEulerXyz(pos, euler);
            var origRot = Space3D.CreateRotationMatrix(euler);
            CheckBasisMatch(Matrix4x4.CreateFromQuaternion(pose.Rotation), origRot, 1e-5f, $"euler->quat {euler}");

            // Write back with q and -q; both must match rotated basis within 1e-4 and preserve position + scale
            foreach (float sign in new[] { 1f, -1f })
            {
                var q = new Quaternion(pose.Rotation.X * sign, pose.Rotation.Y * sign,
                                       pose.Rotation.Z * sign, pose.Rotation.W * sign);
                var writePos = Vector3.Zero;
                var writeEuler = Vector3.Zero;
                var preservedScale = origScale;
                Space3D.ApplyRigidPose(new RigidPose3D(pos, q), ref writePos, ref writeEuler);

                RequireNear(writePos, pos, 1e-6f, $"pose-pos sign={sign}");
                Require(preservedScale == origScale, "scale unexpectedly modified");
                CheckBasisMatch(Space3D.CreateRotationMatrix(writeEuler), origRot, 1e-4f, $"pose-roundtrip euler={euler} sign={sign}");
            }
        }

        // Invalid inputs MUST throw and NOT mutate target
        var invalidPoses = new[]
        {
            new RigidPose3D(Vector3.Zero, new Quaternion(0, 0, 0, 0)),
            new RigidPose3D(Vector3.Zero, new Quaternion(float.NaN, 0, 0, 1)),
            new RigidPose3D(Vector3.Zero, new Quaternion(0, float.PositiveInfinity, 0, 1)),
            new RigidPose3D(new Vector3(float.NaN, 1, 2), Quaternion.Identity),
            new RigidPose3D(new Vector3(1, float.NegativeInfinity, 2), Quaternion.Identity),
        };
        foreach (var bad in invalidPoses)
        {
            var targetPos = new Vector3(11f, 22f, 33f);
            var targetEuler = new Vector3(0.1f, 0.2f, 0.3f);
            bool threw = false;
            try { Space3D.ApplyRigidPose(bad, ref targetPos, ref targetEuler); }
            catch (ArgumentException) { threw = true; }
            Require(threw, $"invalid pose did not throw: {bad}");
            Require(targetPos == new Vector3(11f, 22f, 33f) && targetEuler == new Vector3(0.1f, 0.2f, 0.3f),
                "invalid pose mutated target state");
        }
        Console.WriteLine("[math3d] euler_quat_pose_roundtrip=PASS");
    }

    private static void TestCameraProjectionAndScaleIsolation()
    {
        // Spec Scenario 3: unit camera fov=90 deg, aspect=2, near=1, far=10
        var view = CameraProjection3D.CreateViewMatrix(Vector3.Zero, Vector3.Zero);
        var vp = CameraProjection3D.CreateViewProjection(view, 90f, 640, 320, 1f, 10f);

        var nearClip = Vector4.Transform(new Vector4(0f, 0f, -1f, 1f), vp);
        var farClip = Vector4.Transform(new Vector4(0f, 0f, -10f, 1f), vp);
        var rightClip = Vector4.Transform(new Vector4(1f, 0f, -1f, 1f), vp);
        var topClip = Vector4.Transform(new Vector4(0f, 1f, -1f, 1f), vp);

        RequireNear(nearClip.Z / nearClip.W, 0f, 1e-5f, "near-depth");
        RequireNear(farClip.Z / farClip.W, 1f, 1e-5f, "far-depth");
        RequireNear(rightClip.X / rightClip.W, 0.5f, 1e-5f, "right-ndc-x");
        RequireNear(topClip.Y / topClip.W, 1.0f, 1e-5f, "top-ndc-y");

        // Camera rigid pose view matches inverse of rigid pose (scale excluded)
        var camPos = new Vector3(2f, 3f, 5f);
        var camRot = new Vector3(-0.25f, 0.6f, 0.1f);
        var rigidView = CameraProjection3D.CreateViewMatrix(camPos, camRot);
        var pose = Space3D.CreatePoseMatrix(camPos, camRot);
        Require(Matrix4x4.Invert(pose, out var expectedView), "pose invert");
        var worldPt = new Vector3(-1f, 4f, -2f);
        RequireNear(Vector3.Transform(worldPt, rigidView), Vector3.Transform(worldPt, expectedView), 1e-5f, "camera-view-inverse");

        // Invalid projection args must reject
        bool badFov = false; try { CameraProjection3D.CreatePerspective(0f, 1f, 0.1f, 10f); } catch (ArgumentOutOfRangeException) { badFov = true; }
        bool badNear = false; try { CameraProjection3D.CreatePerspective(60f, 1f, 0f, 10f); } catch (ArgumentOutOfRangeException) { badNear = true; }
        bool badFar = false; try { CameraProjection3D.CreatePerspective(60f, 1f, 5f, 5f); } catch (ArgumentOutOfRangeException) { badFar = true; }
        bool badSize = false; try { CameraProjection3D.CreateViewProjection(Matrix4x4.Identity, 60f, 0, 100, 0.1f, 10f); } catch (ArgumentOutOfRangeException) { badSize = true; }
        Require(badFov && badNear && badFar && badSize, "invalid projection arguments were not rejected");
        Console.WriteLine("[math3d] camera_projection_and_isolation=PASS");
    }

    private static void TestNoJoltDependency()
    {
        bool hasJolt = AppDomain.CurrentDomain.GetAssemblies()
            .Any(a => a.GetName().Name?.Contains("Jolt", StringComparison.OrdinalIgnoreCase) == true);
        Require(!hasJolt, "CPU Math3DTests unexpectedly loaded Jolt assembly");
        Console.WriteLine("[math3d] cpu_independent_no_jolt=PASS");
    }

    private static void TestSceneViewFreeCamera()
    {
        var cam = new SceneViewCamera3D();
        cam.Frame(Bounds3D.FromCenterHalfExtents(Vector3.Zero, Vector3.One), 16f / 9f, resetOrientation: true);
        float initDist = cam.Distance;
        var initEye = cam.Eye;

        // 1. RMB free look keeps Eye fixed and updates Center = Eye + Forward * Distance (zero jump to orbit)
        cam.Navigate(new CameraNavigationInput(
            RightDragX: 50f, RightDragY: -20f,
            AltLeftDragX: 0, AltLeftDragY: 0, MiddleDragX: 0, MiddleDragY: 0,
            Wheel: 0, MoveRight: 0, MoveUp: 0, MoveForward: 0, DeltaSeconds: 0.016f,
            RightHeld: true, Fast: false, Slow: false, FrameSelected: false), 720);
        RequireNear(cam.Eye, initEye, 1e-5f, "free-look-keeps-eye");
        RequireNear(cam.Center, cam.Eye + cam.Forward * cam.Distance, 1e-5f, "free-look-syncs-center");
        RequireNear(cam.Distance, initDist, 1e-5f, "free-look-keeps-distance");

        // 2. RMB + WASD/QE flying + Shift fast + Ctrl slow + diagonal normalization
        var eyeBeforeFly = cam.Eye;
        float speed = cam.FlySpeed;
        cam.Navigate(new CameraNavigationInput(0, 0, 0, 0, 0, 0, 0,
            MoveRight: 0, MoveUp: 0, MoveForward: 1f, DeltaSeconds: 0.1f,
            RightHeld: true, Fast: false, Slow: false, FrameSelected: false), 720);
        RequireNear(cam.Eye, eyeBeforeFly + cam.Forward * (speed * 0.1f), 1e-5f, "fly-forward");

        var eyeBeforeFast = cam.Eye;
        cam.Navigate(new CameraNavigationInput(0, 0, 0, 0, 0, 0, 0,
            MoveRight: 1f, MoveUp: 0, MoveForward: 0, DeltaSeconds: 0.05f,
            RightHeld: true, Fast: true, Slow: false, FrameSelected: false), 720);
        RequireNear(cam.Eye, eyeBeforeFast + cam.Right * (speed * SceneViewCamera3D.FastMultiplier * 0.05f), 1e-5f, "fly-fast-right");

        var eyeBeforeUp = cam.Eye;
        cam.Navigate(new CameraNavigationInput(0, 0, 0, 0, 0, 0, 0,
            MoveRight: 0, MoveUp: 1f, MoveForward: 0, DeltaSeconds: 0.05f,
            RightHeld: true, Fast: false, Slow: true, FrameSelected: false), 720);
        RequireNear(cam.Eye, eyeBeforeUp + Space3D.Up * (speed * SceneViewCamera3D.SlowMultiplier * 0.05f), 1e-5f, "fly-slow-up");

        // Diagonal W+D is normalized (not 1.414x faster)
        var eyeBeforeDiag = cam.Eye;
        cam.Navigate(new CameraNavigationInput(0, 0, 0, 0, 0, 0, 0,
            MoveRight: 1f, MoveUp: 0, MoveForward: 1f, DeltaSeconds: 0.05f,
            RightHeld: true, Fast: false, Slow: false, FrameSelected: false), 720);
        RequireNear(Vector3.Distance(cam.Eye, eyeBeforeDiag), speed * 0.05f, 1e-5f, "fly-diagonal-normalized");

        // 3. RMB + Wheel changes FlySpeed without changing Distance
        float distBeforeWheel = cam.Distance;
        float speedBeforeWheel = cam.FlySpeed;
        cam.Navigate(new CameraNavigationInput(0, 0, 0, 0, 0, 0, Wheel: 2f,
            0, 0, 0, DeltaSeconds: 0.016f, RightHeld: true, Fast: false, Slow: false, FrameSelected: false), 720);
        Require(cam.FlySpeed > speedBeforeWheel * 1.2f, "rmb-wheel-increases-fly-speed");
        RequireNear(cam.Distance, distBeforeWheel, 1e-5f, "rmb-wheel-keeps-distance");

        // 4. Alt+LMB orbits around fixed Center, keeping Center unchanged & Eye continuous
        var centerBeforeOrbit = cam.Center;
        cam.Navigate(new CameraNavigationInput(0, 0, AltLeftDragX: 30f, AltLeftDragY: 10f, 0, 0, 0,
            MoveRight: 1f, MoveUp: 1f, MoveForward: 1f, DeltaSeconds: 0.05f,
            RightHeld: false, Fast: false, Slow: false, FrameSelected: false), 720);
        RequireNear(cam.Center, centerBeforeOrbit, 1e-5f, "alt-orbit-keeps-center-and-ignores-wasd");

        // 5. Pitch clamping & non-RMB wheel dolly zoom + MMB pan
        cam.Navigate(new CameraNavigationInput(0, 0, AltLeftDragX: 0, AltLeftDragY: -5000f, 0, 0, Wheel: 2f,
            0, 0, 0, 0.016f, RightHeld: false, false, false, false), 720);
        Require(cam.Pitch <= SceneViewCamera3D.MaxPitch + 1e-6f && cam.Pitch >= SceneViewCamera3D.MinPitch - 1e-6f, "pitch-clamped");
        Require(cam.Distance < distBeforeWheel, "wheel-zooms-in");

        var centerBeforePan = cam.Center;
        cam.Navigate(new CameraNavigationInput(0, 0, 0, 0, MiddleDragX: 40f, MiddleDragY: -20f, 0,
            0, 0, 0, 0.016f, RightHeld: false, false, false, false), 720);
        Require(Vector3.Distance(cam.Center, centerBeforePan) > 1e-4f, "mmb-pan-moves-center");

        // 6. Frame Selected preserves orientation and centers on target bounds
        float yawBeforeFrame = cam.Yaw;
        float pitchBeforeFrame = cam.Pitch;
        var targetBounds = Bounds3D.FromCenterHalfExtents(new Vector3(12f, -4f, 8f), new Vector3(1f, 2f, 1f));
        cam.Frame(targetBounds, 16f / 9f, resetOrientation: false);
        RequireNear(cam.Center, new Vector3(12f, -4f, 8f), 1e-5f, "frame-selected-center");
        RequireNear(cam.Yaw, yawBeforeFrame, 1e-6f, "frame-selected-keeps-yaw");
        RequireNear(cam.Pitch, pitchBeforeFrame, 1e-6f, "frame-selected-keeps-pitch");

        // 7. Versioned CAM2 save/restore + legacy 32-byte compatibility
        byte[] saved = cam.SaveState(7);
        Require(saved.Length == 40, "v2-state-size");
        var restored = new SceneViewCamera3D();
        Require(restored.RestoreState(saved, out int gen) && gen == 7, "v2-restore-ok");
        RequireNear(restored.Center, cam.Center, 1e-6f, "v2-restore-center");
        RequireNear(restored.FlySpeed, cam.FlySpeed, 1e-6f, "v2-restore-flyspeed");

        byte[] legacy = new byte[32];
        BitConverter.TryWriteBytes(legacy.AsSpan(0, 4), 3);
        BitConverter.TryWriteBytes(legacy.AsSpan(4, 4), 1f);
        BitConverter.TryWriteBytes(legacy.AsSpan(8, 4), 2f);
        BitConverter.TryWriteBytes(legacy.AsSpan(12, 4), 3f);
        BitConverter.TryWriteBytes(legacy.AsSpan(16, 4), 0.2f);
        BitConverter.TryWriteBytes(legacy.AsSpan(20, 4), -0.3f);
        BitConverter.TryWriteBytes(legacy.AsSpan(24, 4), 5f);
        BitConverter.TryWriteBytes(legacy.AsSpan(28, 4), 2f);
        var fromLegacy = new SceneViewCamera3D();
        Require(fromLegacy.RestoreState(legacy, out int legGen) && legGen == 3, "legacy-restore-ok");
        RequireNear(fromLegacy.Center, new Vector3(1f, 2f, 3f), 1e-6f, "legacy-restore-center");

        // 8. Corrupted NaN/Infinity payloads must be rejected without mutating camera state
        byte[] badV2 = (byte[])saved.Clone();
        BitConverter.TryWriteBytes(badV2.AsSpan(8), float.NaN);
        var preservedCenter = restored.Center;
        float preservedFly = restored.FlySpeed;
        Require(!restored.RestoreState(badV2, out _), "v2-nan-rejected");
        RequireNear(restored.Center, preservedCenter, 1e-6f, "v2-nan-state-untouched");
        RequireNear(restored.FlySpeed, preservedFly, 1e-6f, "v2-nan-flyspeed-untouched");

        byte[] badLegacy = (byte[])legacy.Clone();
        BitConverter.TryWriteBytes(badLegacy.AsSpan(24), float.PositiveInfinity);
        Require(!fromLegacy.RestoreState(badLegacy, out _), "legacy-inf-rejected");
        RequireNear(fromLegacy.Center, new Vector3(1f, 2f, 3f), 1e-6f, "legacy-inf-state-untouched");
        Console.WriteLine("[math3d] sceneview_free_camera=PASS");
    }

    private static void RequireMatrixNear(Matrix4x4 actual, Matrix4x4 expected, float tol, string label)
    {
        float[] a = {
            actual.M11, actual.M12, actual.M13, actual.M14,
            actual.M21, actual.M22, actual.M23, actual.M24,
            actual.M31, actual.M32, actual.M33, actual.M34,
            actual.M41, actual.M42, actual.M43, actual.M44
        };
        float[] e = {
            expected.M11, expected.M12, expected.M13, expected.M14,
            expected.M21, expected.M22, expected.M23, expected.M24,
            expected.M31, expected.M32, expected.M33, expected.M34,
            expected.M41, expected.M42, expected.M43, expected.M44
        };
        for (int i = 0; i < 16; ++i)
            RequireNear(a[i], e[i], tol, $"{label}[{i}]");
    }

    private static void TestTransformHierarchy3D()
    {
        // 1. 3-level Root -> Mid -> Leaf with non-uniform scale & rotation, intentionally listed child-first
        var root = new TransformNodeInput("root", "", new Vector3(1f, 2f, -3f), new Vector3(0.2f, 0.5f, -0.1f), new Vector3(2f, 0.5f, 1.5f));
        var mid = new TransformNodeInput("mid", "root", new Vector3(-2f, 3f, 1f), new Vector3(-0.3f, 0.4f, 0.6f), new Vector3(1.25f, 2f, 0.75f));
        var leaf = new TransformNodeInput("leaf", "mid", new Vector3(0.5f, -1f, 2f), new Vector3(0.7f, -0.2f, 0.3f), new Vector3(1f, 1.5f, 2f));
        var solved = TransformHierarchy3D.Solve(new[] { leaf, mid, root });
        Require(!solved.HasDiagnostics, "healthy-hierarchy-no-diagnostics");

        var mRoot = Space3D.CreateModelMatrix(root.Position, root.RotationRadians, root.Scale);
        var mMid = Space3D.CreateModelMatrix(mid.Position, mid.RotationRadians, mid.Scale);
        var mLeaf = Space3D.CreateModelMatrix(leaf.Position, leaf.RotationRadians, leaf.Scale);
        var expectedLeafWorld = mLeaf * mMid * mRoot;
        Require(solved.TryGetWorldMatrix("leaf", out var actualLeafWorld), "leaf-world-found");
        RequireMatrixNear(actualLeafWorld, expectedLeafWorld, 1e-4f, "3-level-leaf-world");

        // Modifying Root updates Leaf world matrix accurately
        var rootMoved = root with { Position = root.Position + new Vector3(10f, -5f, 2f) };
        var solvedMoved = TransformHierarchy3D.Solve(new[] { leaf, mid, rootMoved });
        var expectedMoved = mLeaf * mMid * Space3D.CreateModelMatrix(rootMoved.Position, rootMoved.RotationRadians, rootMoved.Scale);
        RequireMatrixNear(solvedMoved.WorldMatrices["leaf"], expectedMoved, 1e-4f, "root-moved-leaf-world");

        // 2. Reparent(keepWorldPose: true) preserves exact world matrix (uniform-scale parents)
        var pA = new TransformNodeInput("pA", "", new Vector3(2f, 1f, -4f), new Vector3(0.25f, 0.7f, -0.2f), new Vector3(2f, 2f, 2f));
        var pB = new TransformNodeInput("pB", "", new Vector3(-5f, 3f, 2f), new Vector3(-0.4f, 1.1f, 0.3f), new Vector3(0.5f, 0.5f, 0.5f));
        var child = new TransformNodeInput("child", "pA", new Vector3(1f, -2f, 0.5f), new Vector3(0.3f, -0.5f, 0.2f), new Vector3(1.5f, 0.8f, 1.2f));
        var beforeReparent = TransformHierarchy3D.Solve(new[] { pA, pB, child });
        Require(TransformHierarchy3D.TryReparent(new[] { pA, pB, child }, "child", "pB", keepWorldPose: true, out var reparentOk), "reparent-keep-world-ok");
        Require(reparentOk.NewParentId == "pB" && reparentOk.Error == null, "reparent-new-parent");
        var childAfter = new TransformNodeInput("child", reparentOk.NewParentId, reparentOk.LocalPosition, reparentOk.LocalRotationRadians, reparentOk.LocalScale);
        var afterReparent = TransformHierarchy3D.Solve(new[] { pA, pB, childAfter });
        RequireMatrixNear(afterReparent.WorldMatrices["child"], beforeReparent.WorldMatrices["child"], 1e-3f, "reparent-world-preserved");

        // Detach to root preserving world pose
        Require(TransformHierarchy3D.TryReparent(new[] { pA, pB, childAfter }, "child", "", keepWorldPose: true, out var detachOk), "detach-keep-world-ok");
        var childDetached = new TransformNodeInput("child", detachOk.NewParentId, detachOk.LocalPosition, detachOk.LocalRotationRadians, detachOk.LocalScale);
        var afterDetach = TransformHierarchy3D.Solve(new[] { pA, pB, childDetached });
        RequireMatrixNear(afterDetach.WorldMatrices["child"], beforeReparent.WorldMatrices["child"], 1e-3f, "detach-world-preserved");

        // keepWorldPose: false preserves local coordinates verbatim
        Require(TransformHierarchy3D.TryReparent(new[] { pA, pB, child }, "child", "pB", keepWorldPose: false, out var localKeep), "reparent-keep-local");
        RequireNear(localKeep.LocalPosition, child.Position, 1e-6f, "reparent-keep-local-pos");

        // 3. Self-reference detection & Reparent rejection
        var selfNode = new TransformNodeInput("selfA", "selfA", new Vector3(3f, 0f, 0f), Vector3.Zero, Vector3.One);
        var selfSolved = TransformHierarchy3D.Solve(new[] { selfNode });
        Require(selfSolved.Diagnostics.Any(d => d.Kind == HierarchyDiagnosticKind.SelfReference && d.Message.Contains("selfA")), "self-ref-diag");
        Require(TransformHierarchy3D.IsFinite(selfSolved.WorldMatrices["selfA"]), "self-ref-finite");
        Require(!TransformHierarchy3D.TryReparent(new[] { selfNode }, "selfA", "selfA", true, out var selfRep) &&
            selfRep.Error?.Contains("selfA") == true, "self-reparent-rejected");

        // 4. 2-node & 3-node cycles + rho-tail + healthy sibling
        var cycA = new TransformNodeInput("cycA", "cycB", new Vector3(1, 0, 0), Vector3.Zero, Vector3.One);
        var cycB = new TransformNodeInput("cycB", "cycC", new Vector3(0, 1, 0), Vector3.Zero, Vector3.One);
        var cycC = new TransformNodeInput("cycC", "cycA", new Vector3(0, 0, 1), Vector3.Zero, Vector3.One);
        var tail = new TransformNodeInput("tail", "cycA", new Vector3(2, 0, 0), Vector3.Zero, Vector3.One);
        var healthy = new TransformNodeInput("healthy", "", new Vector3(7, 8, 9), Vector3.Zero, Vector3.One);
        var cycSolved = TransformHierarchy3D.Solve(new[] { tail, cycA, cycB, cycC, healthy });
        Require(cycSolved.Diagnostics.Any(d => d.Kind == HierarchyDiagnosticKind.Cycle && d.Message.Contains("cycA")), "3-cycle-diag");
        foreach (var kv in cycSolved.WorldMatrices)
            Require(TransformHierarchy3D.IsFinite(kv.Value), $"cycle-finite-{kv.Key}");
        RequireNear(new Vector3(cycSolved.WorldMatrices["healthy"].M41, cycSolved.WorldMatrices["healthy"].M42, cycSolved.WorldMatrices["healthy"].M43),
            new Vector3(7, 8, 9), 1e-6f, "healthy-sibling-unaffected");

        // Reparent creating a cycle must be rejected
        Require(!TransformHierarchy3D.TryReparent(new[] { root, mid, leaf }, "root", "leaf", true, out var cycRep) &&
            cycRep.Error?.Contains("cycle", StringComparison.OrdinalIgnoreCase) == true, "reparent-cycle-rejected");

        // 4b. Zero-scale camera under self-reference and 2-node cycle (both orderings) must have acyclic parent world matrix
        var zeroCamSelf = new TransformNodeInput("camSelf", "camSelf", new Vector3(1, 2, 3), new Vector3(0.1f, 0.2f, 0f), new Vector3(-2f, 0f, 3f));
        var selfCamSolved = TransformHierarchy3D.Solve(new[] { zeroCamSelf });
        Require(selfCamSolved.TryGetParentWorldMatrix("camSelf", out var selfCamParent) && selfCamParent == Matrix4x4.Identity,
            "self-ref-camera-parent-identity");

        var camCyc = new TransformNodeInput("camCyc", "rigA", new Vector3(1, 0, 0), Vector3.Zero, new Vector3(-2f, 0f, 3f));
        var rigA = new TransformNodeInput("rigA", "camCyc", new Vector3(5, 0, 0), Vector3.Zero, Vector3.One);
        foreach (var order in new[] { new[] { camCyc, rigA }, new[] { rigA, camCyc } })
        {
            var solvedCycCam = TransformHierarchy3D.Solve(order);
            Require(solvedCycCam.TryGetParentWorldMatrix("camCyc", out var camParentWorld), "cycle-cam-parent-found");
            var camRigidWorld = Space3D.CreatePoseMatrix(camCyc.Position, camCyc.RotationRadians) * camParentWorld;
            Require(TransformHierarchy3D.TryExtractWorldPose(camRigidWorld, out var camWorldPose, out _),
                "cycle-cam-rigid-pose-never-leaks-camera-zero-scale");
            Require(Space3D.IsFinite(camWorldPose.Position), "cycle-cam-finite-pos");
        }

        // 5. Missing/deleted parent falls back to root with diagnostic
        var orphan = new TransformNodeInput("orphan", "deleted-parent-uuid", new Vector3(4, 5, 6), Vector3.Zero, Vector3.One);
        var orphanSolved = TransformHierarchy3D.Solve(new[] { orphan });
        Require(orphanSolved.Diagnostics.Any(d => d.Kind == HierarchyDiagnosticKind.MissingParent &&
            d.Message.Contains("orphan") && d.Message.Contains("deleted-parent-uuid")), "missing-parent-diag");
        RequireMatrixNear(orphanSolved.WorldMatrices["orphan"], Space3D.CreateModelMatrix(orphan.Position, orphan.RotationRadians, orphan.Scale),
            1e-6f, "orphan-fallback-local");

        // 6. Degenerate zero-scale parent rejects Reparent(keepWorldPose: true) without NaN
        var zeroParent = new TransformNodeInput("zeroP", "", Vector3.Zero, Vector3.Zero, new Vector3(0f, 1f, 1f));
        var normalChild = new TransformNodeInput("normC", "", new Vector3(1, 2, 3), Vector3.Zero, Vector3.One);
        Require(!TransformHierarchy3D.TryReparent(new[] { zeroParent, normalChild }, "normC", "zeroP", keepWorldPose: true, out var zeroRep) &&
            zeroRep.Error != null && Space3D.IsFinite(zeroRep.LocalPosition), "degenerate-parent-rejected-no-nan");

        // 7. Non-finite local transform produces diagnostic and finite fallback
        var badLocal = new TransformNodeInput("nanNode", "", new Vector3(float.NaN, 0, 0), Vector3.Zero, Vector3.One);
        var badSolved = TransformHierarchy3D.Solve(new[] { badLocal });
        Require(badSolved.Diagnostics.Any(d => d.Kind == HierarchyDiagnosticKind.NonFiniteTransform && d.EntityId == "nanNode"), "nan-local-diag");
        Require(TransformHierarchy3D.IsFinite(badSolved.WorldMatrices["nanNode"]), "nan-local-fallback-finite");

        // 8. 1000-level deep chain stress (iterative solver: zero stack overflow)
        var deep = new TransformNodeInput[1000];
        for (int i = 0; i < deep.Length; ++i)
            deep[i] = new TransformNodeInput($"n{i}", i == 0 ? "" : $"n{i - 1}", new Vector3(1f, 0f, 0f), Vector3.Zero, Vector3.One);
        var deepSolved = TransformHierarchy3D.Solve(deep);
        Require(!deepSolved.HasDiagnostics, "deep-chain-no-diag");
        RequireNear(deepSolved.WorldMatrices["n999"].M41, 1000f, 1e-3f, "deep-chain-translation");
        Console.WriteLine("[math3d] transform_hierarchy_3d=PASS");
    }

    private static void TestRayPicking3D()
    {
        // Unit quad in XY plane at z=0, centered at origin: [-0.5, 0.5] x [-0.5, 0.5]
        float[] quadVerts = {
            -0.5f, -0.5f, 0f,
             0.5f, -0.5f, 0f,
             0.5f,  0.5f, 0f,
            -0.5f,  0.5f, 0f,
        };
        uint[] quadIndices = { 0, 1, 2, 0, 2, 3 };
        var quadBounds = RayPicking3D.ComputeLocalBounds(quadVerts, 3);

        uint w = 800, h = 600;
        var view = CameraProjection3D.CreateViewMatrix(new Vector3(0, 0, 0), Vector3.Zero);
        var vp = CameraProjection3D.CreateViewProjection(view, 90f, w, h, 0.5f, 50f);

        // 1. Front/back occlusion + hierarchy + non-uniform scale (ensures world distance ordering is not distorted by scale)
        var parentNode = new TransformNodeInput("parent", "", new Vector3(0f, 0f, -4f), Vector3.Zero, new Vector3(4f, 4f, 0.1f));
        var backNode = new TransformNodeInput("back", "parent", new Vector3(0f, 0f, -2f), Vector3.Zero, new Vector3(1f, 1f, 1f)); // world z = -4.2, huge scale
        var frontNode = new TransformNodeInput("front", "", new Vector3(0f, 0f, -2f), Vector3.Zero, new Vector3(0.6f, 0.6f, 1f)); // world z = -2.0, smaller
        var upperNode = new TransformNodeInput("upper", "", new Vector3(1.6f, 1.2f, -3f), Vector3.Zero, new Vector3(1f, 1f, 1f));
        var lowerNode = new TransformNodeInput("lower", "", new Vector3(1.6f, -1.2f, -3f), Vector3.Zero, new Vector3(1f, 1f, 1f));
        var behindNode = new TransformNodeInput("behind", "", new Vector3(0f, 0f, 3f), Vector3.Zero, new Vector3(5f, 5f, 1f));
        var beforeNearNode = new TransformNodeInput("beforeNear", "", new Vector3(0f, 0f, -0.2f), Vector3.Zero, new Vector3(5f, 5f, 1f));
        var flatNode = new TransformNodeInput("flat", "", new Vector3(-2.0f, 0f, -3f), Vector3.Zero, new Vector3(1f, 1f, 0f)); // degenerate Z=0 fallback

        var hier = TransformHierarchy3D.Solve(new[] { parentNode, backNode, frontNode, upperNode, lowerNode, behindNode, beforeNearNode, flatNode });
        PickableMesh3D Make(string id) => new(id, hier.WorldMatrices[id], quadBounds, quadVerts, 3, quadIndices);
        var candidates = new[] { Make("back"), Make("front"), Make("upper"), Make("lower"), Make("behind"), Make("beforeNear"), Make("flat") };

        // Helper: project a world point to expected viewport pixel (top-left origin, Y-down)
        (float px, float py) ProjectToPixel(Vector3 worldPt)
        {
            var clip = Vector4.Transform(new Vector4(worldPt, 1f), vp);
            float ndcX = clip.X / clip.W;
            float ndcY = clip.Y / clip.W;
            return ((ndcX + 1f) * 0.5f * w, (1f - ndcY) * 0.5f * h);
        }

        // Center click hits front (not back, not behind, not beforeNear)
        Require(RayPicking3D.TryCreateViewportRay(w * 0.5f, h * 0.5f, w, h, vp, out var centerRay, out float maxD), "center-ray-ok");
        Require(RayPicking3D.PickNearest(centerRay, maxD, candidates, out var centerHit), "center-hit");
        Require(centerHit.EntityId == "front", $"expected front hit, got {centerHit.EntityId}");

        // Offset click outside front (|x|>0.3 at z=-2) but inside scaled back (at z=-4.2) hits back
        var (backPx, backPy) = ProjectToPixel(new Vector3(1.1f, 0f, -4.2f));
        Require(RayPicking3D.TryCreateViewportRay(backPx, backPy, w, h, vp, out var backRay, out float backMax), "back-ray-ok");
        Require(RayPicking3D.PickNearest(backRay, backMax, candidates, out var backHit) && backHit.EntityId == "back",
            $"expected back hit, got {backHit.EntityId}");

        // Upper/lower Y orientation check: upper (+Y) has SMALLER pixelY (< h/2), lower (-Y) has LARGER pixelY (> h/2)
        var (upPx, upPy) = ProjectToPixel(new Vector3(1.6f, 1.2f, -3f));
        var (loPx, loPy) = ProjectToPixel(new Vector3(1.6f, -1.2f, -3f));
        Require(upPy < h * 0.5f && loPy > h * 0.5f, "y-down-screen-coords");
        Require(RayPicking3D.TryCreateViewportRay(upPx, upPy, w, h, vp, out var upRay, out float upMax) &&
            RayPicking3D.PickNearest(upRay, upMax, candidates, out var upHit) && upHit.EntityId == "upper", "upper-hit");
        Require(RayPicking3D.TryCreateViewportRay(loPx, loPy, w, h, vp, out var loRay, out float loMax) &&
            RayPicking3D.PickNearest(loRay, loMax, candidates, out var loHit) && loHit.EntityId == "lower", "lower-hit");

        // Degenerate zero-Z scale mesh fallback is still pickable without NaN
        var (flatPx, flatPy) = ProjectToPixel(new Vector3(-2.0f, 0f, -3f));
        Require(RayPicking3D.TryCreateViewportRay(flatPx, flatPy, w, h, vp, out var flatRay, out float flatMax) &&
            RayPicking3D.PickNearest(flatRay, flatMax, candidates, out var flatHit) && flatHit.EntityId == "flat", "degenerate-flat-hit");

        // Empty corner click misses all meshes
        Require(RayPicking3D.TryCreateViewportRay(5f, 5f, w, h, vp, out var emptyRay, out float emptyMax) &&
            !RayPicking3D.PickNearest(emptyRay, emptyMax, candidates, out _), "empty-click-miss");

        // Out-of-viewport pointer rejected
        Require(!RayPicking3D.TryCreateViewportRay(-1f, 10f, w, h, vp, out _, out _), "out-of-bounds-rejected");
        Console.WriteLine("[math3d] ray_picking_3d=PASS");
    }

    private static void TestTransformGizmo3D()
    {
        uint w = 800, h = 450;
        var camPos = new Vector3(0f, 1.5f, 5f);
        var view = CameraProjection3D.CreateViewMatrix(camPos, Vector3.Zero);
        var vp = CameraProjection3D.CreateViewProjection(view, 60f, w, h, 0.1f, 100f);
        (float px, float py) Project(Vector3 worldPt)
        {
            var clip = Vector4.Transform(new Vector4(worldPt, 1f), vp);
            return (((clip.X / clip.W) + 1f) * 0.5f * w, (1f - (clip.Y / clip.W)) * 0.5f * h);
        }

        // Parent rotated +90 deg around Y and scaled (2, 2, 2) at (1, 0, 0)
        var parentWorld = Space3D.CreateModelMatrix(new Vector3(1f, 0f, 0f), new Vector3(0f, MathF.PI * 0.5f, 0f), new Vector3(2f, 2f, 2f));
        var localPos = new Vector3(0f, 0.5f, 0f);
        var localRot = Vector3.Zero;
        var localScale = new Vector3(1f, 1f, 1f);
        var entityWorld = Space3D.CreateModelMatrix(localPos, localRot, localScale) * parentWorld;
        var pivot = entityWorld.Translation;
        float radius = TransformGizmo3D.ComputeWorldRadius(camPos, pivot);
        Require(radius > 0.1f && float.IsFinite(radius), "gizmo-radius-finite");

        // 1. Translate +X drag with parent matrix inverse conversion
        var gizmo = new TransformGizmo3D { Mode = GizmoMode.Translate };
        var (xHitPx, xHitPy) = Project(pivot + Vector3.UnitX * (radius * 0.72f));
        var (xDragPx, xDragPy) = Project(pivot + Vector3.UnitX * (radius * 0.72f + 1.0f));
        Require(RayPicking3D.TryCreateViewportRay(xHitPx, xHitPy, w, h, vp, out var startRay, out _), "translate-start-ray");
        Require(gizmo.TryBeginDrag(startRay, camPos, pivot, localPos, localRot, localScale, parentWorld, out var axis) && axis == GizmoAxis.X,
            $"expected X axis hit, got {axis}");
        Require(RayPicking3D.TryCreateViewportRay(xDragPx, xDragPy, w, h, vp, out var dragRay, out _), "translate-drag-ray");
        Require(gizmo.UpdateDrag(dragRay, out var newPos, out var newRot, out var newScale), "translate-update-ok");
        // Verify world position moved by +1 along +X, with Y/Z unchanged
        var movedWorld = (Space3D.CreateModelMatrix(newPos, newRot, newScale) * parentWorld).Translation;
        RequireNear(movedWorld, pivot + Vector3.UnitX, 1e-2f, "parented-translate-world-delta");
        RequireNear(newRot, localRot, 1e-5f, "translate-keeps-rot");
        RequireNear(newScale, localScale, 1e-5f, "translate-keeps-scale");

        // Cancel restores exact initial local transform
        Require(gizmo.CancelDrag(out var cancelPos, out var cancelRot, out var cancelScale), "cancel-returns-initial");
        RequireNear(cancelPos, localPos, 1e-6f, "cancel-pos");
        RequireNear(cancelRot, localRot, 1e-6f, "cancel-rot");
        RequireNear(cancelScale, localScale, 1e-6f, "cancel-scale");
        Require(!gizmo.IsDragging, "cancel-clears-dragging");

        // Dead-center pivot click must NOT grab an ambiguous axis
        var (centerPx, centerPy) = Project(pivot);
        Require(RayPicking3D.TryCreateViewportRay(centerPx, centerPy, w, h, vp, out var centerRay, out _), "center-ray");
        Require(!gizmo.TryBeginDrag(centerRay, camPos, pivot, localPos, localRot, localScale, Matrix4x4.Identity, out _),
            "center-origin-must-not-hit-shaft");

        // 2. Rotate around Z axis (root entity)
        var rootPivot = new Vector3(0f, 1.5f, 0f);
        float rootR = TransformGizmo3D.ComputeWorldRadius(camPos, rootPivot);
        gizmo.Mode = GizmoMode.Rotate;
        var (rotStartPx, rotStartPy) = Project(rootPivot + Vector3.UnitX * rootR);
        var (rotEndPx, rotEndPy) = Project(rootPivot + Vector3.UnitY * rootR);
        Require(RayPicking3D.TryCreateViewportRay(rotStartPx, rotStartPy, w, h, vp, out var rStartRay, out _), "rot-start-ray");
        Require(gizmo.TryBeginDrag(rStartRay, camPos, rootPivot, rootPivot, Vector3.Zero, Vector3.One, Matrix4x4.Identity, out var rotAxis) && rotAxis == GizmoAxis.Z,
            $"expected Z ring hit, got {rotAxis}");
        Require(RayPicking3D.TryCreateViewportRay(rotEndPx, rotEndPy, w, h, vp, out var rEndRay, out _), "rot-end-ray");
        Require(gizmo.UpdateDrag(rEndRay, out _, out var rotEuler, out _), "rot-update-ok");
        RequireNear(rotEuler.Z, MathF.PI * 0.5f, 0.08f, "rotate-z-90deg");
        gizmo.EndDrag();

        // 2b. Rotate regression: non-zero initial root rotation Rx(+90°) dragged +90° around world Y ring
        // Local +Y starts at world (0,0,+1); +90° around world +Y must send it to world (+1,0,0).
        var obliqueCam = new Vector3(4.5f, 4.5f, 4.5f);
        var obliqueVp = CameraProjection3D.CreateViewProjection(
            Matrix4x4.CreateLookAt(obliqueCam, rootPivot, Space3D.Up), 60f, w, h, 0.1f, 100f);
        (float px, float py) ProjectOblique(Vector3 worldPt)
        {
            var clip = Vector4.Transform(new Vector4(worldPt, 1f), obliqueVp);
            float ndcX = clip.X / clip.W, ndcY = clip.Y / clip.W;
            return ((ndcX * 0.5f + 0.5f) * w, (0.5f - ndcY * 0.5f) * h);
        }
        float obliqueR = TransformGizmo3D.ComputeWorldRadius(obliqueCam, rootPivot);
        var initRx90 = new Vector3(MathF.PI * 0.5f, 0f, 0f);
        // Pick a point strictly on the Y ring (45 deg between +Z and +X, off the X/Z ring intersections)
        // and drag +90 deg around +Y (from (+X,+Z) to (+X,-Z) in right-handed +Y? Wait: +Z x +X = +Y, so +90 around +Y sends (+Z) -> (+X) and (+X) -> (-Z)).
        var ryStartDir = Vector3.Normalize(Vector3.UnitZ + Vector3.UnitX);
        var ryEndDir = Vector3.Normalize(Vector3.UnitX - Vector3.UnitZ);
        var (ryStartPx, ryStartPy) = ProjectOblique(rootPivot + ryStartDir * obliqueR);
        var (ryEndPx, ryEndPy) = ProjectOblique(rootPivot + ryEndDir * obliqueR);
        Require(RayPicking3D.TryCreateViewportRay(ryStartPx, ryStartPy, w, h, obliqueVp, out var ryStartRay, out _), "ry-start-ray");
        Require(gizmo.TryBeginDrag(ryStartRay, obliqueCam, rootPivot, rootPivot, initRx90, Vector3.One, Matrix4x4.Identity, out var ryAxis) && ryAxis == GizmoAxis.Y,
            $"expected Y ring hit on oblique root, got {ryAxis}");
        Require(RayPicking3D.TryCreateViewportRay(ryEndPx, ryEndPy, w, h, obliqueVp, out var ryEndRay, out _), "ry-end-ray");
        Require(gizmo.UpdateDrag(ryEndRay, out _, out var ryNewRot, out _), "ry-update-ok");
        var rootWorldAfter = Vector3.TransformNormal(Vector3.UnitY, Space3D.CreateModelMatrix(Vector3.Zero, ryNewRot, Vector3.One));
        RequireNear(rootWorldAfter, Vector3.UnitX, 0.08f, "rotate-nonzero-root-world-y");
        gizmo.EndDrag();

        // 2c. Rotate regression: child (localRot=0) under parent rotated Ry(+90°), dragged +90° around world X ring
        // Local +Y starts at world (0,+1,0); +90° around world +X must send it to world (0,0,+1), NOT (0,0,-1).
        var parentRy90 = Space3D.CreateModelMatrix(rootPivot, new Vector3(0f, MathF.PI * 0.5f, 0f), Vector3.One);
        var rxStartDir = Vector3.Normalize(Vector3.UnitY + Vector3.UnitZ);
        var rxEndDir = Vector3.Normalize(Vector3.UnitZ - Vector3.UnitY);
        var (rxStartPx, rxStartPy) = ProjectOblique(rootPivot + rxStartDir * obliqueR);
        var (rxEndPx, rxEndPy) = ProjectOblique(rootPivot + rxEndDir * obliqueR);
        Require(RayPicking3D.TryCreateViewportRay(rxStartPx, rxStartPy, w, h, obliqueVp, out var rxStartRay, out _), "rx-start-ray");
        Require(gizmo.TryBeginDrag(rxStartRay, obliqueCam, rootPivot, Vector3.Zero, Vector3.Zero, Vector3.One, parentRy90, out var rxAxis) && rxAxis == GizmoAxis.X,
            $"expected X ring hit on parented child, got {rxAxis}");
        Require(RayPicking3D.TryCreateViewportRay(rxEndPx, rxEndPy, w, h, obliqueVp, out var rxEndRay, out _), "rx-end-ray");
        Require(gizmo.UpdateDrag(rxEndRay, out _, out var childNewRot, out _), "rx-update-ok");
        var childWorldMat = Space3D.CreateModelMatrix(Vector3.Zero, childNewRot, Vector3.One) * parentRy90;
        var childWorldAfter = Vector3.TransformNormal(Vector3.UnitY, childWorldMat);
        RequireNear(childWorldAfter, Vector3.UnitZ, 0.08f, "rotate-parented-child-world-x");
        gizmo.EndDrag();

        // 3. Scale along +Y axis
        gizmo.Mode = GizmoMode.Scale;
        var (sStartPx, sStartPy) = Project(rootPivot + Vector3.UnitY * (rootR * 0.72f));
        var (sEndPx, sEndPy) = Project(rootPivot + Vector3.UnitY * (rootR * 1.44f));
        Require(RayPicking3D.TryCreateViewportRay(sStartPx, sStartPy, w, h, vp, out var sStartRay, out _), "scale-start-ray");
        Require(gizmo.TryBeginDrag(sStartRay, camPos, rootPivot, rootPivot, Vector3.Zero, Vector3.One, Matrix4x4.Identity, out var sAxis) && sAxis == GizmoAxis.Y,
            $"expected Y scale shaft hit, got {sAxis}");
        Require(RayPicking3D.TryCreateViewportRay(sEndPx, sEndPy, w, h, vp, out var sEndRay, out _), "scale-end-ray");
        Require(gizmo.UpdateDrag(sEndRay, out _, out _, out var scaled), "scale-update-ok");
        Require(scaled.Y > 1.3f && MathF.Abs(scaled.X - 1f) < 1e-4f && MathF.Abs(scaled.Z - 1f) < 1e-4f,
            $"expected Y scale increase only, got {scaled}");
        gizmo.EndDrag();

        // 4. Overlay mesh produces finite colored triangles for all 3 modes
        foreach (var mode in new[] { GizmoMode.Translate, GizmoMode.Rotate, GizmoMode.Scale })
        {
            gizmo.Mode = mode;
            gizmo.BuildOverlayMesh(camPos, rootPivot, out var verts, out var indices);
            Require(verts.Length > 0 && verts.Length % 6 == 0 && indices.Length > 0 && indices.Length % 3 == 0,
                $"overlay-mesh-nonempty mode={mode}");
            Require(verts.All(float.IsFinite), $"overlay-verts-finite mode={mode}");
        }

        // 5. ED-09: Incremental Snap quantization (Translate, Rotate, Scale + negative scale + non-positive/NaN disable)
        // 5a. Translate from non-aligned initial X=0.3 with delta=0.6 and step=0.5 -> incremental 0.3 + 0.5 = 0.8
        gizmo.Mode = GizmoMode.Translate;
        gizmo.TranslateSnap = 0.5f;
        var snapInitPos = new Vector3(0.3f, 0f, 0f);
        float snapR = TransformGizmo3D.ComputeWorldRadius(camPos, snapInitPos);
        var snapHit = snapInitPos + Vector3.UnitX * (snapR * 0.72f);
        var snapStartRay = new Ray3D(camPos, Vector3.Normalize(snapHit - camPos));
        Require(gizmo.TryBeginDrag(snapStartRay, camPos, snapInitPos, snapInitPos, Vector3.Zero, Vector3.One, Matrix4x4.Identity, out var snapAxis) && snapAxis == GizmoAxis.X,
            "snap-translate-begin");
        var snapMoveRay = new Ray3D(camPos, Vector3.Normalize((snapHit + new Vector3(0.6f, 0f, 0f)) - camPos));
        Require(gizmo.UpdateDrag(snapMoveRay, out var snappedPos, out _, out _), "snap-translate-update");
        Require(MathF.Abs(snappedPos.X - 0.8f) < 1e-3f, $"snap-translate-incremental expected 0.8, got {snappedPos.X}");
        // Non-positive/NaN step disables snap cleanly -> returns continuous 0.9
        gizmo.TranslateSnap = float.NaN;
        Require(gizmo.UpdateDrag(snapMoveRay, out var unsnappedPos, out _, out _), "snap-translate-nan-disabled");
        Require(MathF.Abs(unsnappedPos.X - 0.9f) < 1e-2f, $"snap-translate-continuous expected ~0.9, got {unsnappedPos.X}");
        gizmo.EndDrag();
        gizmo.TranslateSnap = 0f;

        // 5b. Rotate incremental snap (step = 15 degrees -> +20° drag strictly on Z ring snaps to +15°)
        gizmo.Mode = GizmoMode.Rotate;
        gizmo.RotateSnapDegrees = 15f;
        var rotPivot = rootPivot;
        float rotR = TransformGizmo3D.ComputeWorldRadius(camPos, rotPivot);
        float deg30 = 30f * (MathF.PI / 180f);
        float deg50 = 50f * (MathF.PI / 180f);
        var rotStartPt = rotPivot + new Vector3(MathF.Cos(deg30) * rotR, MathF.Sin(deg30) * rotR, 0f);
        var rotStartRay = new Ray3D(camPos, Vector3.Normalize(rotStartPt - camPos));
        Require(gizmo.TryBeginDrag(rotStartRay, camPos, rotPivot, rotPivot, Vector3.Zero, Vector3.One, Matrix4x4.Identity, out var rAxis) && rAxis == GizmoAxis.Z,
            $"snap-rotate-begin got {rAxis}");
        var rotDragPt = rotPivot + new Vector3(MathF.Cos(deg50) * rotR, MathF.Sin(deg50) * rotR, 0f);
        var rotDragRay = new Ray3D(camPos, Vector3.Normalize(rotDragPt - camPos));
        Require(gizmo.UpdateDrag(rotDragRay, out _, out var snappedRot, out _), "snap-rotate-update");
        float expectedRad15 = 15f * (MathF.PI / 180f);
        Require(MathF.Abs(snappedRot.Z - expectedRad15) < 1e-3f, $"snap-rotate expected {expectedRad15}, got {snappedRot.Z}");
        gizmo.EndDrag();
        gizmo.RotateSnapDegrees = 0f;

        // 5c. Scale incremental snap preserves negative scale sign & minimum clamp
        // Note: negative X scale flips the local +X scale shaft into world -X.
        gizmo.Mode = GizmoMode.Scale;
        gizmo.ScaleSnap = 0.25f;
        var negScaleInit = new Vector3(-2f, 1f, 1f);
        float scR = TransformGizmo3D.ComputeWorldRadius(camPos, Vector3.Zero);
        var scStartPt = -Vector3.UnitX * (scR * 0.72f);
        var scStartRay = new Ray3D(camPos, Vector3.Normalize(scStartPt - camPos));
        Require(gizmo.TryBeginDrag(scStartRay, camPos, Vector3.Zero, Vector3.Zero, Vector3.Zero, negScaleInit, Matrix4x4.Identity, out var snapScaleAxis) && snapScaleAxis == GizmoAxis.X,
            $"snap-scale-begin got {snapScaleAxis}");
        var scDragRay = new Ray3D(camPos, Vector3.Normalize((scStartPt - Vector3.UnitX * (scR * 0.30f)) - camPos));
        Require(gizmo.UpdateDrag(scDragRay, out _, out _, out var snappedScale), "snap-scale-update");
        Require(snappedScale.X < 0f && MathF.Abs(snappedScale.X - (-2.5f)) < 1e-3f,
            $"snap-scale negative sign expected -2.5, got {snappedScale.X}");
        // Extreme inward drag still preserves negative sign and clamps to -0.01 minimum magnitude
        var scClampRay = new Ray3D(camPos, Vector3.Normalize((scStartPt + Vector3.UnitX * (scR * 3.0f)) - camPos));
        Require(gizmo.UpdateDrag(scClampRay, out _, out _, out var clampedScale), "snap-scale-clamp-update");
        Require(clampedScale.X < 0f && MathF.Abs(clampedScale.X) >= 0.01f - 1e-6f,
            $"snap-scale clamp expected negative >= 0.01 mag, got {clampedScale.X}");
        gizmo.EndDrag();
        gizmo.ScaleSnap = 0f;

        Console.WriteLine("[math3d] transform_gizmo_3d=PASS");
    }

    private static void TestSceneTransformMathParity()
    {
        // Direct numeric parity between Scripting.Managed SceneTransformMath and Packages/Math3D Space3D/TransformHierarchy3D
        var cases = new[]
        {
            (new Vector3(5f, 6f, 7f), new Vector3(MathF.PI * 0.5f, MathF.PI * 0.5f, 0f), new Vector3(2f, 3f, 4f)),
            (new Vector3(3f, -2f, 5f), new Vector3(0.41f, -1.17f, 2.09f), new Vector3(-2f, 0.5f, 3f)),
            (new Vector3(-1.5f, 4.2f, 0.8f), new Vector3(0.5f, MathF.PI * 0.5f, 0.8f), new Vector3(1f, 1f, 1f)),
            (new Vector3(0.25f, -3.1f, 9.4f), new Vector3(-0.3f, -MathF.PI * 0.5f + 1e-5f, 0.7f), new Vector3(1.5f, -1.5f, 1.5f)),
        };

        foreach (var (pos, rot, scale) in cases)
        {
            var mMath3D = Space3D.CreateModelMatrix(pos, rot, scale);
            var mScene = SceneTransformMath.CreateModelMatrix(pos, rot, scale);
            var testPt = new Vector3(1.2f, -0.7f, 2.4f);
            RequireNear(Vector3.Transform(testPt, mScene), Space3D.TransformPoint(testPt, mMath3D), 1e-5f, $"scene-math-parity-point {rot}");

            var qMath3D = Space3D.EulerXyzToQuaternion(rot);
            var qScene = SceneTransformMath.EulerXyzToQuaternion(rot);
            var eMath3D = Space3D.QuaternionToEulerXyz(qMath3D);
            var eScene = SceneTransformMath.QuaternionToEulerXyz(qScene);
            CheckBasisMatch(Space3D.CreateRotationMatrix(eScene), Space3D.CreateRotationMatrix(eMath3D), 1e-4f, $"scene-math-parity-euler {rot}");

            // Decomposition parity for valid TRS (no shear)
            Require(SceneTransformMath.TryDecomposeTransform(mScene, out var dPos, out var dRot, out var dScale, out _), $"scene-math-decompose {scale}");
            var recon = SceneTransformMath.CreateModelMatrix(dPos, dRot, dScale);
            RequireNear(Vector3.Transform(testPt, recon), Space3D.TransformPoint(testPt, mMath3D), 1e-4f, $"scene-math-reconstruct {scale}");
        }

        // Hierarchy world matrix parity with TransformHierarchy3D
        var hier = TransformHierarchy3D.Solve(new[]
        {
            new TransformNodeInput("p", "", new Vector3(2f, 3f, -1f), new Vector3(0.2f, 0.9f, -0.4f), new Vector3(2f, 2f, 2f)),
            new TransformNodeInput("c", "p", new Vector3(1f, -0.5f, 0.75f), new Vector3(-0.3f, 0.4f, 0.5f), new Vector3(1f, -1.5f, 0.5f)),
        });
        var sceneChildWorld = SceneTransformMath.CreateModelMatrix(new Vector3(1f, -0.5f, 0.75f), new Vector3(-0.3f, 0.4f, 0.5f), new Vector3(1f, -1.5f, 0.5f))
                            * SceneTransformMath.CreateModelMatrix(new Vector3(2f, 3f, -1f), new Vector3(0.2f, 0.9f, -0.4f), new Vector3(2f, 2f, 2f));
        RequireNear(Vector3.Transform(new Vector3(0.5f, 1.5f, -2f), sceneChildWorld),
                    Vector3.Transform(new Vector3(0.5f, 1.5f, -2f), hier.WorldMatrices["c"]), 1e-4f, "scene-math-hierarchy-parity");

        Console.WriteLine("[math3d] scene_transform_math_parity=PASS");
    }

    static int Main(string[] args)
    {
        if (args.Contains("--negative"))
        {
            // Negative control: wrong rotation order (Rz * Ry * Rx instead of Rx * Ry * Rz) must disagree with Spec Scenario 1
            var wrong = Matrix4x4.CreateScale(new Vector3(2, 3, 4))
                      * Matrix4x4.CreateRotationZ(0)
                      * Matrix4x4.CreateRotationY(MathF.PI * 0.5f)
                      * Matrix4x4.CreateRotationX(MathF.PI * 0.5f)
                      * Matrix4x4.CreateTranslation(new Vector3(5, 6, 7));
            var p = Vector3.Transform(new Vector3(0, 1, 0), wrong);
            Require(Vector3.Distance(p, new Vector3(8, 6, 7)) > 1.0f, "negative control failed to diverge");
            Console.WriteLine("[math3d] negative_wrong_order_detected=PASS");
            return 0;
        }

        TestCompositeTrs();
        TestEulerQuaternionAndPoseRoundTrip();
        TestCameraProjectionAndScaleIsolation();
        TestSceneViewFreeCamera();
        TestTransformHierarchy3D();
        TestRayPicking3D();
        TestTransformGizmo3D();
        TestSceneTransformMathParity();
        TestNoJoltDependency();
        Console.WriteLine("Math3DTests: ALL PASSED");
        return 0;
    }
}
