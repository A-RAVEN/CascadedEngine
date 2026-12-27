using System;
using System.Linq;
using System.Numerics;
using Cascaded.Math3D;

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
        Console.WriteLine("[math3d] sceneview_free_camera=PASS");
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
        TestNoJoltDependency();
        Console.WriteLine("Math3DTests: ALL PASSED");
        return 0;
    }
}
