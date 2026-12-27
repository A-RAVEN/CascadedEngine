using System;
using System.IO;
using System.Linq;
using System.Numerics;
using System.Runtime.InteropServices;
using Cascaded.Jolt;
using Cascaded.Math3D;
using Scripting.Managed;
using Scripting.Managed.Scene;

internal static unsafe class Program
{
    private delegate nint OpenPoolFn(uint workers);
    private delegate void ClosePoolFn(nint manager);
    private delegate nint WorkersFn();

    private static int Main(string[] args)
    {
        if (args.Length < 3)
        {
            Console.Error.WriteLine("Usage: PhysicsSandboxTests <WorkerTestHost.dll> <CascadedJoltNative.dll> <Sandbox.scene>");
            return 2;
        }
        string workerHostPath = Path.GetFullPath(args[0]);
        string joltDllPath = Path.GetFullPath(args[1]);
        string scenePath = Path.GetFullPath(args[2]);

        NativeLibrary.SetDllImportResolver(typeof(JoltRuntime).Assembly, (name, _, _) =>
            name.Contains("CascadedJoltNative", StringComparison.OrdinalIgnoreCase)
                ? NativeLibrary.Load(joltDllPath)
                : IntPtr.Zero);

        nint hostDll = NativeLibrary.Load(workerHostPath);
        var openPool = Marshal.GetDelegateForFunctionPointer<OpenPoolFn>(NativeLibrary.GetExport(hostDll, "OpenPool"));
        var closePool = Marshal.GetDelegateForFunctionPointer<ClosePoolFn>(NativeLibrary.GetExport(hostDll, "ClosePool"));
        var workersFn = Marshal.GetDelegateForFunctionPointer<WorkersFn>(NativeLibrary.GetExport(hostDll, "Workers"));
        nint openScope = NativeLibrary.GetExport(hostDll, "OpenScope");
        nint closeScope = NativeLibrary.GetExport(hostDll, "CloseScope");

        nint manager = openPool(2);
        try
        {
            NativeWorkers.Install(manager, workersFn(), openScope, closeScope);
            var workers = new NativeWorkers();

            var registry = new SceneComponentRegistry();
            JoltSceneComponents.Register(registry);
            var editorDoc = SceneCodec.Load(scenePath);
            var origPlayer = editorDoc.Entities.Single(e => e.Name == "Player").Transform.Position;
            var origCrate = editorDoc.Entities.Single(e => e.Name == "CrateForward").Transform.Position;

            using var runtime = JoltRuntime.Create(workers);

            (Vector3 playerPos, Vector3 cratePos, float jumpPeak, Vector3 steepPos, float camPullFrac) RunPlay()
            {
                var playCopy = SceneCodec.Load(scenePath);
                using var sw = JoltSceneWorld.Create(runtime, playCopy, registry);
                var player = playCopy.Entities.Single(e => e.Name == "Player");
                var crate = playCopy.Entities.Single(e => e.Name == "CrateForward");
                var ctrl = CharacterController3D.Attach(sw, player, registry: registry);
                var clock = new FixedStepClock(1.0 / 60.0);

                // 1. Settle onto Ground
                for (int i = 0; i < 45; ++i)
                    sw.Step(clock, 1.0 / 60.0, beforePhysicsStep: s => ctrl.StepFixed((float)s.FixedDeltaSeconds));
                if (!ctrl.State.IsGrounded)
                    throw new Exception($"Sandbox player failed to land: {ctrl.State}");

                // 2. Hold W (move forward along -Z) to push CrateForward
                float crateStartZ = crate.Transform.Position.z;
                ctrl.LatchInput(new CharacterInput3D(0f, 1f, false));
                for (int i = 0; i < 90; ++i)
                    sw.Step(clock, 1.0 / 60.0, beforePhysicsStep: s => ctrl.StepFixed((float)s.FixedDeltaSeconds));
                float cratePushDz = crateStartZ - crate.Transform.Position.z;
                if (cratePushDz < 0.5f)
                    throw new Exception($"Sandbox player did not push CrateForward (-Z): dz={cratePushDz}");

                // 3. Jump with Space and land cleanly
                float preJumpY = ctrl.State.Position.Y;
                float peakY = preJumpY;
                ctrl.LatchInput(new CharacterInput3D(0f, 0f, true));
                for (int i = 0; i < 75; ++i)
                {
                    if (i > 0) ctrl.LatchInput(new CharacterInput3D(0f, 0f, false));
                    sw.Step(clock, 1.0 / 60.0, beforePhysicsStep: s =>
                    {
                        var st = ctrl.StepFixed((float)s.FixedDeltaSeconds);
                        if (st.Position.Y > peakY) peakY = st.Position.Y;
                    });
                }
                if (peakY - preJumpY < 1.2f || !ctrl.State.IsGrounded)
                    throw new Exception($"Sandbox jump failed: gain={peakY - preJumpY}, grounded={ctrl.State.IsGrounded}");

                // 4. Walk +X (D) toward GentleRamp30 and climb it
                // First step back to z=0 then walk +X onto GentleRamp30 (x in [2.5..10], z in [-2.5..2.5])
                ctrl.LatchInput(new CharacterInput3D(1f, -0.5f, false));
                for (int i = 0; i < 160; ++i)
                    sw.Step(clock, 1.0 / 60.0, beforePhysicsStep: s => ctrl.StepFixed((float)s.FixedDeltaSeconds));
                if (ctrl.State.Position.Y < preJumpY + 0.6f || ctrl.State.Position.X < 4.5f)
                    throw new Exception($"Sandbox GentleRamp30 climb failed: pos={ctrl.State.Position}");

                // 5. SteepWall65 blocking check (65 deg wall at x=4.0, y=1.5, z=-5.5):
                // Spawn a second character right in front of SteepWall65 and push +X into it; must NOT climb over it.
                var steepScene = SceneCodec.Load(scenePath);
                var steepPlayer = steepScene.Entities.Single(e => e.Name == "Player");
                steepPlayer.Transform.Position = SceneValues.Vec(1.6f, 1.0f, -5.5f);
                using var steepWorld = JoltSceneWorld.Create(runtime, steepScene, registry);
                var steepCtrl = CharacterController3D.Attach(steepWorld, steepPlayer, registry: registry);
                var steepClock = new FixedStepClock(1.0 / 60.0);
                for (int i = 0; i < 30; ++i)
                    steepWorld.Step(steepClock, 1.0 / 60.0, beforePhysicsStep: s => steepCtrl.StepFixed((float)s.FixedDeltaSeconds));
                float steepBaseY = steepCtrl.State.Position.Y;
                steepCtrl.LatchInput(new CharacterInput3D(1f, 0f, false));
                for (int i = 0; i < 90; ++i)
                    steepWorld.Step(steepClock, 1.0 / 60.0, beforePhysicsStep: s => steepCtrl.StepFixed((float)s.FixedDeltaSeconds));
                if (steepCtrl.State.Position.Y > steepBaseY + 0.5f || steepCtrl.State.Position.X > 4.2f)
                    throw new Exception($"Sandbox SteepWall65 failed to block character: pos={steepCtrl.State.Position}, baseY={steepBaseY}");

                // 6. Third-person camera static-obstacle SweepSphere pull-in against SteepWall65:
                var camTarget = new Vector3(2.2f, 1.5f, -5.5f);
                var camDesiredOffset = new Vector3(4.5f, 0.2f, 0.0f);
                bool hitWall = steepWorld.SweepSphere(camTarget, 0.25f, camDesiredOffset, out var camHit,
                    PhysicsLayers.Mask(PhysicsLayers.Static));
                if (!hitWall || camHit.Fraction <= 0.05f || camHit.Fraction >= 0.85f)
                    throw new Exception($"ThirdPersonCamera3D SweepSphere did not pull in against SteepWall65: hit={hitWall}, frac={camHit.Fraction}");

                return (ctrl.State.Position,
                    new Vector3(crate.Transform.Position.x, crate.Transform.Position.y, crate.Transform.Position.z),
                    peakY,
                    steepCtrl.State.Position,
                    camHit.Fraction);
            }

            var r1 = RunPlay();
            var r2 = RunPlay();
            if (Vector3.Distance(r1.playerPos, r2.playerPos) > 1e-3f || Vector3.Distance(r1.cratePos, r2.cratePos) > 1e-3f)
                throw new Exception($"Sandbox repeat play diverged: {r1} vs {r2}");

            var afterPlayer = editorDoc.Entities.Single(e => e.Name == "Player").Transform.Position;
            var afterCrate = editorDoc.Entities.Single(e => e.Name == "CrateForward").Transform.Position;
            if (afterPlayer.x != origPlayer.x || afterPlayer.y != origPlayer.y || afterCrate.z != origCrate.z)
                throw new Exception("Sandbox play mutated editor document");

            Console.WriteLine($"PASS PhysicsSandboxTests (Sandbox.scene): pushCrateZ={r1.cratePos.Z:F2}, jumpPeak={r1.jumpPeak:F2}, rampPos={r1.playerPos}, steepBlockedX={r1.steepPos.X:F2}, camPullFrac={r1.camPullFrac:F2}, repeat=MATCH");
            return 0;
        }
        finally
        {
            closePool(manager);
        }
    }
}
