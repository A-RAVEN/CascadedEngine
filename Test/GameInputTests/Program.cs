using System;
using Scripting.Managed;

internal sealed class RecordingScript : IGameScript, Scripting.Managed.Scene.IProjectSceneComponents
{
    public void RegisterSceneComponents(Scripting.Managed.Scene.SceneComponentRegistry registry) =>
        Cascaded.Generated.GameInputTests.SceneComponents.Register(registry);
    internal GameUpdateContext Last;
    public void OnEngineReady() { }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update) => Last = update;
}

internal static class Program
{
    private static void Check(bool ok, string message)
    {
        if (!ok) throw new InvalidOperationException(message);
    }

    private static void Main(string[] args)
    {
        if (Array.IndexOf(args, "--script-compiler") >= 0) GameScriptCompilerTests.Run();
        AssetAuthoringTests.Run();
        AssetCapabilitiesTests.Run();
        AssetIdentityTests.Run();
        SceneInstancingTests.Run();
        ReferenceTests.Run();
        EditorPlayTests.Run();
        FixedStepTests.Run();
        ComponentPersistenceTests.Run();
        const int device = 17;
        const int button = 3;
        var input = new GameInput(device, forwardControl: button);
        uint count = 0;
        bool down = false;
        void SetButton(bool value)
        {
            if (down == value) return;
            down = value;
            count++;
        }
        uint Read(int source, int control)
        {
            Check(source == device && control == button, "source assignment or binding changed");
            return count;
        }

        input.RouteTo(Read);
        SetButton(true);
        SetButton(true);
        SetButton(false);
        var first = new RecordingScript();
        var second = new RecordingScript();
        var scripts = new[] { first, second };
        GameAssembly.DispatchUpdate(scripts, input.BeginUpdate(.025));
        var retained = first.Last.Input;
        Check(ReferenceEquals(retained, second.Last.Input) && first.Last.DeltaSeconds == .025 &&
              retained.MoveForward == new ButtonState(true, false, true), "shared short press");

        GameAssembly.DispatchUpdate(scripts, input.BeginUpdate(.016));
        Check(second.Last.Input.Update == retained.Update + 1 && second.Last.Input.MoveForward == default &&
              retained.MoveForward.Released, "edges replayed or older snapshot changed");

        SetButton(true);
        Check(input.BeginUpdate(.016).Input.MoveForward.Held, "held");
        input.RouteTo(null);
        Check(input.BeginUpdate(.016).Input.MoveForward == new ButtonState(false, false, true), "target revoked");
        input.RouteTo(Read);
        Check(input.BeginUpdate(.016).Input.MoveForward == default, "held key reactivated on target change");
        SetButton(false);
        SetButton(true);
        Check(input.BeginUpdate(.016).Input.MoveForward == new ButtonState(true, true, false), "fresh press");

        // 3D-13: 5-action gameplay input snapshot (W/S/A/D/Space) with independent edge tracking & target switch.
        var counts = new System.Collections.Generic.Dictionary<int, uint>
        {
            ['W'] = 0, ['S'] = 0, ['A'] = 0, ['D'] = 0, [32] = 0
        };
        var multi = new GameInput(device, 'W', 'S', 'A', 'D', 32);
        multi.RouteTo((src, ctrl) => { Check(src == device, "multi source"); return counts[ctrl]; });
        counts['D'] = 1; // held right
        counts['S'] = 1; // held backward
        counts['A'] = 2; // short press left
        counts[32] = 2;  // short press jump (down+up in one frame)
        var sMulti = multi.BeginUpdate(.016).Input;
        Check(sMulti.MoveRight == new ButtonState(true, true, false) &&
              sMulti.MoveBackward == new ButtonState(true, true, false) &&
              sMulti.MoveLeft == new ButtonState(true, false, true) &&
              sMulti.Jump == new ButtonState(true, false, true) &&
              sMulti.MoveForward == default,
              "5-action edge snapshot mismatch");
        counts['S'] = 2; // release backward
        var sReleaseBack = multi.BeginUpdate(.016).Input;
        Check(sReleaseBack.MoveBackward == new ButtonState(false, false, true) &&
              sReleaseBack.MoveRight == new ButtonState(false, true, false) &&
              sReleaseBack.MoveLeft == default && sReleaseBack.Jump == default,
              "5-action MoveBackward release mismatch");
        multi.RouteTo(null);
        var sRevoked = multi.BeginUpdate(.016).Input;
        Check(sRevoked.MoveRight == new ButtonState(false, false, true) &&
              sRevoked.MoveBackward == default && sRevoked.MoveLeft == default && sRevoked.Jump == default,
              "5-action target revoke did not release held MoveRight");
        // Re-routing while 'D' is still held must wait for release before firing again.
        multi.RouteTo((_, ctrl) => counts[ctrl]);
        Check(multi.BeginUpdate(.016).Input.MoveRight == default, "held MoveRight fired without fresh press");
        // PKG-01: StandaloneWindowNavigationTracker unit test (single-frame fast click, drag hold, focus loss, Esc edge, 1:1 coords)
        var navTracker = new StandaloneWindowNavigationTracker();
        uint mouseLeft = 0, escCount = 0;
        uint ReadNav(int src, int key) => (src, key) switch
        {
            (2, 0) => mouseLeft,
            (1, 256) => escCount,
            _ => 0,
        };
        static ViewportNavigation ToNav(Scripting.Generated.Bindings.ImguiDisplay.SceneViewRect r) => new(
            r.orbitX, r.orbitY, r.altOrbitX, r.altOrbitY, r.panX, r.panY, r.zoom,
            r.moveRight, r.moveUp, r.moveForward, r.deltaSeconds, r.pointerX, r.pointerY,
            (ViewportNavFlags)r.navFlags);

        var navOwner = new object();
        var n0 = ToNav(navTracker.Sample(navOwner, true, 1280, 720, 120f, 80f, ReadNav, 0.016));
        Check(n0.Focused && n0.Hovered && !n0.LeftPressed && !n0.LeftDown && !n0.LeftReleased && !n0.CancelPressed &&
              n0.PointerX == 120f && n0.PointerY == 80f && MathF.Abs(n0.DeltaSeconds - 0.016f) < 1e-5f,
              "standalone nav initial frame");

        // Single-frame fast click (down + up -> mouseLeft += 2) + Esc tap (escCount += 2)
        mouseLeft += 2;
        escCount += 2;
        var nFast = ToNav(navTracker.Sample(navOwner, true, 1280, 720, 120f, 80f, ReadNav, 0.016));
        Check(nFast.LeftPressed && nFast.LeftReleased && nFast.LeftClicked && !nFast.LeftDown && nFast.CancelPressed,
              "standalone nav single-frame fast click & Esc edge");

        // Next frame: edges must NOT replay
        var nNext = ToNav(navTracker.Sample(navOwner, true, 1280, 720, 120f, 80f, ReadNav, 0.016));
        Check(!nNext.LeftPressed && !nNext.LeftReleased && !nNext.LeftDown && !nNext.CancelPressed,
              "standalone nav no edge replay");

        // Hold drag then lose focus -> emits LeftReleased and clears LeftDown
        mouseLeft += 1;
        var nHold = ToNav(navTracker.Sample(navOwner, true, 1280, 720, 200f, 90f, ReadNav, 0.016));
        Check(nHold.LeftPressed && nHold.LeftDown && !nHold.LeftReleased, "standalone nav drag start");
        var nLost = ToNav(navTracker.Sample(navOwner, false, 1280, 720, 200f, 90f, ReadNav, 0.016));
        Check(!nLost.Focused && !nLost.Hovered && !nLost.LeftDown && nLost.LeftReleased, "standalone nav focus loss releases drag");

        Console.WriteLine("PASS: windowless source, two scripts, short press, snapshot retention, target switch, 5-action input and standalone nav");
    }
}
