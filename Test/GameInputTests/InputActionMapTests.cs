using System;
using System.Collections.Generic;
using System.IO;
using System.Numerics;
using Scripting.Managed;
using Scripting.Managed.Input;

/// <summary>
/// INPUT-01a declarative InputActionMap, dynamic physical channel pool, per-binding waitForRelease rebinding,
/// immutable snapshot retention, atomic JSON persistence / corrupt fallback, and IGamepadInputProvider tests.
/// </summary>
internal static class InputActionMapTests
{
    private static void Check(bool cond, string message)
    {
        if (!cond) throw new InvalidOperationException("InputActionMapTests: " + message);
    }

    internal static void Run()
    {
        Validation_And_SchemaV1Json_AtomicSave_CorruptFallback();
        MultiBindingOr_Modifiers_And_Composites_WithShortTapPreservation();
        RuntimeRebind_NewHeldKey_SharedHeldKey_And_MultiBindingRemoval();
        FocusLoss_ImmutableSnapshotRetention_And_GameInputSystemLifecycle();
        GamepadProvider_AnalogDeadzone_Buttons_And_DisconnectZeroing();
        Console.WriteLine("PASS: INPUT-01a InputActionMapTests (validation/JSON/atomic save/fallback, OR/modifiers/1D+2D composites+short-tap, safe rebind incl. shared held W, focus loss, immutable snapshots, GameInputSystem lifecycle, IGamepadInputProvider)");
    }

    private sealed class FakeInputSource
    {
        private readonly Dictionary<(int Source, int Code), uint> counts = new();
        private readonly Dictionary<(int Source, int Code), bool> down = new();

        public uint Read(int source, int code) => counts.TryGetValue((source, code), out uint v) ? v : 0u;

        public void SetKey(int key, bool isDown) => Set((int)InputDeviceKind.Keyboard, key, isDown);
        public void SetMouse(int button, bool isDown) => Set((int)InputDeviceKind.Mouse, button, isDown);

        public void TapKey(int key)
        {
            SetKey(key, true);
            SetKey(key, false);
        }

        public void Set(int source, int code, bool isDown)
        {
            var k = (source, code);
            bool cur = down.TryGetValue(k, out bool d) && d;
            if (cur == isDown) return;
            down[k] = isDown;
            counts[k] = (counts.TryGetValue(k, out uint c) ? c : 0u) + 1u;
        }
    }

    private sealed class FakeGamepad : IGamepadInputProvider
    {
        public bool Connected { get; set; }
        public Dictionary<int, ButtonState> Buttons { get; } = new();
        public Dictionary<int, float> Axes { get; } = new();

        public ButtonState SampleButton(int code) => Buttons.TryGetValue(code, out var b) ? b : default;
        public float SampleAxis(int axisCode) => Axes.TryGetValue(axisCode, out float v) ? v : 0f;
    }

    private static void Validation_And_SchemaV1Json_AtomicSave_CorruptFallback()
    {
        var badKindMap = new InputActionMap("Bad")
            .AddAxis2D("Move", InputBinding.Composite1D(InputControl.Key(InputKeys.A), InputControl.Key(InputKeys.D)));
        Check(!badKindMap.Validate(out string err1) && !string.IsNullOrEmpty(err1),
            "Axis2D with Composite1D must fail validation");

        var badCodeMap = new InputActionMap("BadCode")
            .AddButton("Fire", InputBinding.Key(-5));
        Check(!badCodeMap.Validate(out _), "negative key code must fail validation");

        var map = new InputActionMap("TestMap")
            .AddAxis2D("Move", InputBinding.Composite2D(
                InputControl.Key(InputKeys.W), InputControl.Key(InputKeys.S),
                InputControl.Key(InputKeys.A), InputControl.Key(InputKeys.D)))
            .AddAxis1D("Throttle", InputBinding.Composite1D(InputControl.Key(InputKeys.Q), InputControl.Key(InputKeys.E)))
            .AddButton("Attack", InputBinding.Key(InputKeys.J), InputBinding.Mouse(InputMouseButtons.Left))
            .AddButton("QuickSave", InputBinding.Key(InputKeys.S, InputModifiers.Ctrl | InputModifiers.Shift));
        Check(map.Validate(out string validErr), "valid map failed: " + validErr);

        // TryRebind rejects mismatched kind or out-of-range index without mutating.
        Check(!map.TryRebind("Attack", 0, InputBinding.Composite1D(InputControl.Key(InputKeys.A), InputControl.Key(InputKeys.D)), out _),
            "Button rebind with Composite1D must fail");
        Check(!map.TryRebind("Attack", 5, InputBinding.Key(InputKeys.U), out _),
            "out of range binding index must fail");
        Check(map.Find("Attack").Bindings[0].Control.Code == InputKeys.J, "failed TryRebind must not mutate");

        string json = map.ToJson();
        Check(InputActionMap.TryFromJson(json, out var roundTripped, out string rtErr), "JSON round-trip failed: " + rtErr);
        Check(roundTripped.Name == "TestMap" && roundTripped.Actions.Count == 4, "round-trip action count mismatch");
        Check(roundTripped.Find("QuickSave").Bindings[0].Modifiers == (InputModifiers.Ctrl | InputModifiers.Shift),
            "modifier flags round-trip mismatch");

        // Reject missing "code" field inside a JSON control object (must not default silently to 0).
        string missingCodeJson = "{\"schemaVersion\":1,\"name\":\"Bad\",\"actions\":[{\"name\":\"Fire\",\"kind\":\"Button\",\"bindings\":[{\"kind\":\"Digital\",\"control\":{\"device\":\"Keyboard\"}}]}]}";
        Check(!InputActionMap.TryFromJson(missingCodeJson, out _, out _), "control missing code must fail JSON parsing");

        // Reject unsupported schemaVersion.
        string badVerJson = json.Replace("\"schemaVersion\": 1", "\"schemaVersion\": 99");
        Check(!InputActionMap.TryFromJson(badVerJson, out _, out _), "unsupported schemaVersion must fail");

        string tempDir = Path.Combine(Path.GetTempPath(), "cascaded-input01a-test-" + Guid.NewGuid().ToString("N"));
        try
        {
            string cfgPath = Path.Combine(tempDir, "nested", "bindings.json");
            map.Save(cfgPath);
            Check(File.Exists(cfgPath), "atomic Save did not create file");
            Check(Directory.GetFiles(Path.GetDirectoryName(cfgPath), "*.tmp").Length == 0, "temp file leaked after atomic Save");

            var loaded = InputActionMap.LoadOrDefault(cfgPath, () => new InputActionMap("Fallback"), out bool usedFallback);
            Check(!usedFallback && loaded.Name == "TestMap" && loaded.Actions.Count == 4, "LoadOrDefault valid file failed");

            // Corrupt JSON falls back cleanly without throwing.
            File.WriteAllText(cfgPath, "{ broken json !!!");
            var fb1 = InputActionMap.LoadOrDefault(cfgPath, () => new InputActionMap("Fallback"), out bool usedFb1);
            Check(usedFb1 && fb1.Name == "Fallback", "corrupt JSON must fall back");

            // Unsupported version on disk falls back cleanly.
            File.WriteAllText(cfgPath, badVerJson);
            var fb2 = InputActionMap.LoadOrDefault(cfgPath, () => new InputActionMap("Fallback"), out bool usedFb2);
            Check(usedFb2 && fb2.Name == "Fallback", "bad schemaVersion on disk must fall back");

            // Missing file & invalid path characters fall back cleanly.
            var fb3 = InputActionMap.LoadOrDefault(Path.Combine(tempDir, "missing.json"), () => new InputActionMap("Fallback"), out bool usedFb3);
            Check(usedFb3 && fb3.Name == "Fallback", "missing file must fall back");
            var fb4 = InputActionMap.LoadOrDefault("bad\0path\\file.json", () => new InputActionMap("Fallback"), out bool usedFb4);
            Check(usedFb4 && fb4.Name == "Fallback", "invalid path must fall back");
        }
        finally
        {
            if (Directory.Exists(tempDir)) Directory.Delete(tempDir, recursive: true);
        }
    }

    private static void MultiBindingOr_Modifiers_And_Composites_WithShortTapPreservation()
    {
        var src = new FakeInputSource();
        var gi = new GameInput((int)InputDeviceKind.Keyboard, InputKeys.W);
        var map = new InputActionMap("Gameplay")
            .AddButton("Attack", InputBinding.Key(InputKeys.J), InputBinding.Mouse(InputMouseButtons.Left))
            .AddButton("HeavyAttack", InputBinding.Key(InputKeys.J, InputModifiers.Shift))
            .AddAxis1D("Strafe", InputBinding.Composite1D(InputControl.Key(InputKeys.Q), InputControl.Key(InputKeys.E)))
            .AddAxis2D("Move", InputBinding.Composite2D(
                InputControl.Key(InputKeys.W), InputControl.Key(InputKeys.S),
                InputControl.Key(InputKeys.A), InputControl.Key(InputKeys.D)));
        gi.SetActionMap(map);
        gi.RouteTo(src.Read);

        // Multi-binding OR (J + MouseLeft): pressing MouseLeft while J is held does NOT emit a second Pressed edge.
        src.SetKey(InputKeys.J, true);
        var a1 = gi.BeginUpdate(0.016).Actions;
        Check(a1.TryGetId("Attack", out var attackId) && attackId.IsValid, "TryGetId Attack");
        Check(a1.Get(attackId).Button == new ButtonState(true, true, false), $"J press: {a1.Get(attackId).Button}");
        Check(a1.GetButton("HeavyAttack") == default, "HeavyAttack without Shift must not fire");

        src.SetMouse(InputMouseButtons.Left, true);
        var a2 = gi.BeginUpdate(0.016).Actions;
        Check(a2.Get(attackId).Button == new ButtonState(false, true, false), $"OR second bind held: {a2.Get(attackId).Button}");

        src.SetKey(InputKeys.J, false);
        var a3 = gi.BeginUpdate(0.016).Actions;
        Check(a3.Get(attackId).Button == new ButtonState(false, true, false), $"OR release first bind stays held: {a3.Get(attackId).Button}");

        src.SetMouse(InputMouseButtons.Left, false);
        var a4 = gi.BeginUpdate(0.016).Actions;
        Check(a4.Get(attackId).Button == new ButtonState(false, false, true), $"OR release last bind emits Released: {a4.Get(attackId).Button}");

        // Modifier binding (Shift + J): works with RightShift too, releases cleanly if Shift drops before J.
        src.SetKey(InputKeys.RightShift, true);
        gi.BeginUpdate(0.016);
        src.SetKey(InputKeys.J, true);
        var m1 = gi.BeginUpdate(0.016).Actions;
        Check(m1.GetButton("HeavyAttack") == new ButtonState(true, true, false), $"Shift+J press: {m1.GetButton("HeavyAttack")}");
        src.SetKey(InputKeys.RightShift, false);
        var m2 = gi.BeginUpdate(0.016).Actions;
        Check(m2.GetButton("HeavyAttack") == new ButtonState(false, false, true), $"Shift dropped releases HeavyAttack: {m2.GetButton("HeavyAttack")}");
        // Re-holding Shift while J is still down must NOT phantom-fire HeavyAttack.
        src.SetKey(InputKeys.RightShift, true);
        var m3 = gi.BeginUpdate(0.016).Actions;
        Check(m3.GetButton("HeavyAttack") == default, $"Re-holding Shift while J down must not fire: {m3.GetButton("HeavyAttack")}");
        src.SetKey(InputKeys.RightShift, false);
        src.SetKey(InputKeys.J, false);
        gi.BeginUpdate(0.016);

        // Composite1D cancel-out + same-frame short tap preservation.
        src.SetKey(InputKeys.E, true);
        var c1 = gi.BeginUpdate(0.016).Actions;
        Check(MathF.Abs(c1.GetAxis1D("Strafe") - 1f) < 1e-5f && c1.GetButton("Strafe") == new ButtonState(true, true, false), "Strafe +1");
        src.SetKey(InputKeys.Q, true);
        var c2 = gi.BeginUpdate(0.016).Actions;
        Check(MathF.Abs(c2.GetAxis1D("Strafe")) < 1e-5f, "Opposite Composite1D keys must cancel to 0");
        src.SetKey(InputKeys.Q, false);
        src.SetKey(InputKeys.E, false);
        gi.BeginUpdate(0.016);

        src.TapKey(InputKeys.E);
        var cTap = gi.BeginUpdate(0.016).Actions;
        Check(cTap.GetButton("Strafe") == new ButtonState(true, false, true),
            $"Composite1D single-frame short tap must preserve Pressed+Released: {cTap.GetButton("Strafe")}");

        // Composite2D diagonal normalization (length == 1) + same-frame short tap preservation.
        src.SetKey(InputKeys.W, true);
        src.SetKey(InputKeys.D, true);
        var d1 = gi.BeginUpdate(0.016).Actions;
        Vector2 diag = d1.GetAxis2D("Move");
        float invSqrt2 = 1f / MathF.Sqrt(2f);
        Check(MathF.Abs(diag.X - invSqrt2) < 1e-4f && MathF.Abs(diag.Y - invSqrt2) < 1e-4f &&
              MathF.Abs(diag.Length() - 1f) < 1e-4f, $"Diagonal Composite2D not normalized: {diag}");
        src.SetKey(InputKeys.W, false);
        src.SetKey(InputKeys.D, false);
        gi.BeginUpdate(0.016);

        src.TapKey(InputKeys.A);
        var dTap = gi.BeginUpdate(0.016).Actions;
        Check(dTap.GetButton("Move") == new ButtonState(true, false, true),
            $"Composite2D single-frame short tap must preserve Pressed+Released: {dTap.GetButton("Move")}");
    }

    private static void RuntimeRebind_NewHeldKey_SharedHeldKey_And_MultiBindingRemoval()
    {
        var src = new FakeInputSource();
        var gi = new GameInput((int)InputDeviceKind.Keyboard, InputKeys.W);
        var map = new InputActionMap("RebindTest")
            .AddAxis2D("Move", InputBinding.Composite2D(
                InputControl.Key(InputKeys.W), InputControl.Key(InputKeys.S),
                InputControl.Key(InputKeys.A), InputControl.Key(InputKeys.D)))
            .AddButton("Attack", InputBinding.Key(InputKeys.J), InputBinding.Mouse(InputMouseButtons.Left));
        gi.SetActionMap(map);
        gi.RouteTo(src.Read);

        // Case 1: Shared already-held physical key! Hold W (Move active), then rebind Attack[0] J -> W.
        // Move MUST remain continuously Held; Attack MUST waitForRelease (no ghost trigger until W releases & re-presses).
        src.SetKey(InputKeys.W, true);
        var f1 = gi.BeginUpdate(0.016).Actions;
        Check(f1.GetAxis2D("Move").Y > 0.99f && f1.GetButton("Move").Held, "W held before rebind");

        Check(gi.TryRebind("Attack", 0, InputBinding.Key(InputKeys.W), out string rebindErr), "rebind J->W failed: " + rebindErr);
        var f2 = gi.BeginUpdate(0.016).Actions;
        Check(f2.GetAxis2D("Move").Y > 0.99f && f2.GetButton("Move") == new ButtonState(false, true, false),
            $"Rebinding Attack->W must NOT interrupt held Move: {f2.Get("Move")}");
        Check(f2.GetButton("Attack") == default,
            $"Attack rebound to already-held shared W must NOT ghost-trigger: {f2.GetButton("Attack")}");

        // Release W: Move releases cleanly, Attack consumes waitForRelease without emitting spurious Released.
        src.SetKey(InputKeys.W, false);
        var f3 = gi.BeginUpdate(0.016).Actions;
        Check(f3.GetButton("Move") == new ButtonState(false, false, true), $"Move release after shared W: {f3.GetButton("Move")}");
        Check(f3.GetButton("Attack") == default, $"Attack release of waitForRelease must stay neutral: {f3.GetButton("Attack")}");

        // Fresh press W: BOTH Move and Attack activate cleanly.
        src.SetKey(InputKeys.W, true);
        var f4 = gi.BeginUpdate(0.016).Actions;
        Check(f4.GetAxis2D("Move").Y > 0.99f && f4.GetButton("Attack") == new ButtonState(true, true, false),
            $"Fresh W press must fire Move+Attack: Move={f4.Get("Move")} Attack={f4.Get("Attack")}");
        src.SetKey(InputKeys.W, false);
        gi.BeginUpdate(0.016);

        // Case 2: Independent newly-added physical key U already held BEFORE rebinding Attack[0] -> U.
        src.SetKey(InputKeys.U, true);
        Check(gi.TryRebind("Attack", 0, InputBinding.Key(InputKeys.U), out _), "rebind -> U");
        var u1 = gi.BeginUpdate(0.016).Actions;
        Check(u1.GetButton("Attack") == default, $"New held key U must waitForRelease: {u1.GetButton("Attack")}");
        src.SetKey(InputKeys.U, false);
        var u2 = gi.BeginUpdate(0.016).Actions;
        Check(u2.GetButton("Attack") == default, $"Releasing held U clears waitForRelease silently: {u2.GetButton("Attack")}");
        src.SetKey(InputKeys.U, true);
        var u3 = gi.BeginUpdate(0.016).Actions;
        Check(u3.GetButton("Attack") == new ButtonState(true, true, false), $"Fresh U press fires Attack: {u3.GetButton("Attack")}");

        // Case 3: Multi-binding removal while ANOTHER binding is still held must NOT emit premature Released.
        src.SetMouse(InputMouseButtons.Left, true);
        var m1 = gi.BeginUpdate(0.016).Actions;
        Check(m1.GetButton("Attack") == new ButtonState(false, true, false), "Both U and MouseLeft held");
        // Rebind U -> I while MouseLeft remains held: Attack stays Held, NO Released edge.
        Check(gi.TryRebind("Attack", 0, InputBinding.Key(InputKeys.I), out _), "rebind U->I");
        var m2 = gi.BeginUpdate(0.016).Actions;
        Check(m2.GetButton("Attack") == new ButtonState(false, true, false),
            $"Removing one held binding while MouseLeft still held must NOT emit Released: {m2.GetButton("Attack")}");

        // Case 4: Removing the LAST held binding (MouseLeft -> O) must cleanly emit Released on next frame (never stick).
        Check(gi.TryRebind("Attack", 1, InputBinding.Key(InputKeys.O), out _), "rebind MouseLeft->O");
        var m3 = gi.BeginUpdate(0.016).Actions;
        Check(m3.GetButton("Attack") == new ButtonState(false, false, true),
            $"Removing last held binding must cleanly emit Released: {m3.GetButton("Attack")}");
        var m4 = gi.BeginUpdate(0.016).Actions;
        Check(m4.GetButton("Attack") == default, "Released edge after binding removal must not stick or replay");

        // Case 5 (Adversarial A2a/A2b): Focus-regain with held Space (routeWaitForRelease=true) + TryRebind to Space
        // must NOT double-consume transitions on same-frame up->down or up->down->up.
        var src2 = new FakeInputSource();
        var gi2 = new GameInput((int)InputDeviceKind.Keyboard, InputKeys.W);
        gi2.SetActionMap(new InputActionMap("FocusRebind")
            .AddButton("Jump", InputBinding.Key(InputKeys.Space))
            .AddButton("Attack", InputBinding.Key(InputKeys.J)));
        src2.SetKey(InputKeys.Space, true);
        gi2.RouteTo(src2.Read); // Space is down -> routeWaitForRelease = true
        Check(gi2.TryRebind("Attack", 0, InputBinding.Key(InputKeys.Space), out _), "rebind Attack->Space on focus regain");
        src2.SetKey(InputKeys.Space, false);
        src2.SetKey(InputKeys.Space, true); // same-frame up -> down
        var fr1 = gi2.BeginUpdate(0.016).Actions;
        Check(fr1.GetButton("Jump") == new ButtonState(true, true, false) &&
              fr1.GetButton("Attack") == new ButtonState(true, true, false),
              $"Focus-regain + rebind swallowed fresh press: Jump={fr1.GetButton("Jump")} Attack={fr1.GetButton("Attack")}");

        // Same setup with same-frame up -> down -> up (must report Pressed+Released, never spurious Released-only).
        var src2b = new FakeInputSource();
        var gi2b = new GameInput((int)InputDeviceKind.Keyboard, InputKeys.W);
        gi2b.SetActionMap(new InputActionMap("FocusRebindTap")
            .AddButton("Jump", InputBinding.Key(InputKeys.Space))
            .AddButton("Attack", InputBinding.Key(InputKeys.J)));
        src2b.SetKey(InputKeys.Space, true);
        gi2b.RouteTo(src2b.Read);
        Check(gi2b.TryRebind("Attack", 0, InputBinding.Key(InputKeys.Space), out _), "rebind tap");
        src2b.SetKey(InputKeys.Space, false);
        src2b.SetKey(InputKeys.Space, true);
        src2b.SetKey(InputKeys.Space, false);
        var fr2 = gi2b.BeginUpdate(0.016).Actions;
        Check(fr2.GetButton("Attack") == new ButtonState(true, false, true),
              $"Focus-regain + rebind tap mismatch: {fr2.GetButton("Attack")}");

        // Case 6 (Adversarial A3): Direct RouteTo(srcA -> srcB) must clear stale binding-level waitForRelease from srcA.
        var srcA = new FakeInputSource();
        var srcB = new FakeInputSource();
        var gi3 = new GameInput((int)InputDeviceKind.Keyboard, InputKeys.W);
        gi3.SetActionMap(new InputActionMap("DirectRouteSwitch")
            .AddAxis2D("Move", InputBinding.Composite2D(
                InputControl.Key(InputKeys.W), InputControl.Key(InputKeys.S),
                InputControl.Key(InputKeys.A), InputControl.Key(InputKeys.D)))
            .AddButton("Attack", InputBinding.Key(InputKeys.J)));
        gi3.RouteTo(srcA.Read);
        srcA.SetKey(InputKeys.W, true);
        gi3.BeginUpdate(0.016);
        Check(gi3.TryRebind("Attack", 0, InputBinding.Key(InputKeys.W), out _), "rebind Attack->W on srcA");
        // Direct switch srcA -> srcB where W is NOT down on srcB; first press on srcB must fire Attack immediately.
        gi3.RouteTo(srcB.Read);
        srcB.SetKey(InputKeys.W, true);
        var dr = gi3.BeginUpdate(0.016).Actions;
        Check(dr.GetButton("Attack") == new ButtonState(true, true, false),
              $"Direct RouteTo(A->B) leaked stale WaitPrimary onto srcB: {dr.GetButton("Attack")}");
    }

    private static void FocusLoss_ImmutableSnapshotRetention_And_GameInputSystemLifecycle()
    {
        var src = new FakeInputSource();
        var gi = new GameInput((int)InputDeviceKind.Keyboard, InputKeys.W);
        var map = new InputActionMap("FocusTest")
            .AddButton("Jump", InputBinding.Key(InputKeys.Space));
        gi.SetActionMap(map);
        gi.RouteTo(src.Read);

        src.SetKey(InputKeys.Space, true);
        InputActionSnapshot retained = gi.BeginUpdate(0.016).Actions;
        Check(retained.GetButton("Jump") == new ButtonState(true, true, false), "Jump pressed");

        // Lose focus (RouteTo(null)) -> next snapshot emits Released, while retained snapshot stays unchanged.
        gi.RouteTo(null);
        InputActionSnapshot lost = gi.BeginUpdate(0.016).Actions;
        Check(lost.GetButton("Jump") == new ButtonState(false, false, true), $"Focus loss must release held Jump: {lost.GetButton("Jump")}");
        Check(retained.GetButton("Jump") == new ButtonState(true, true, false), "Retained older snapshot was mutated!");

        // Regain focus while Space is still down -> must wait for release.
        gi.RouteTo(src.Read);
        var refocus = gi.BeginUpdate(0.016).Actions;
        Check(refocus.GetButton("Jump") == default, "Held key on focus regain must waitForRelease");

        // GameInputSystem session lifecycle: attach, rebind, reset, and automatic detach/cleanup on Lifetime.Finish().
        var session = new GameSession();
        session.Input.RouteTo(src.Read);
        session.BeginUpdate(0.016); // attaches session & registers Lifetime detach
        var defaults = new InputActionMap("SessionMap").AddButton("Fire", InputBinding.Key(InputKeys.F));
        GameInputSystem.SetActionMap(defaults, defaults);
        Check(GameInputSystem.CurrentActionMap?.Find("Fire")?.Bindings[0].Control.Code == InputKeys.F, "Session map set");
        Check(GameInputSystem.TryRebind("Fire", 0, InputBinding.Key(InputKeys.G), out _), "GameInputSystem.TryRebind");
        Check(GameInputSystem.CurrentActionMap?.Find("Fire")?.Bindings[0].Control.Code == InputKeys.G, "Session map rebound");
        Check(GameInputSystem.ResetToDefault(), "GameInputSystem.ResetToDefault");
        Check(GameInputSystem.CurrentActionMap?.Find("Fire")?.Bindings[0].Control.Code == InputKeys.F, "Session map reset");

        // Offscreen multi-tick loop (Host.cs:607 calls CloseWindow() every frame when offscreen and window == null)
        // must NOT detach GameInputSystem or wipe the session's InputActionMap.
        session.CloseWindow();
        var offscreenCtx = session.BeginUpdate(0.016);
        Check(GameInputSystem.CurrentActionMap?.Find("Fire")?.Bindings[0].Control.Code == InputKeys.F &&
              offscreenCtx.Actions.Count == 1,
              "Offscreen CloseWindow() wiped active session InputActionMap");

        // Ending the play session automatically clears GameInputSystem state (no cross-session leakage).
        session.Lifetime.Finish();
        Check(GameInputSystem.CurrentActionMap == null, "GameInputSystem leaked action map after session ended");
    }

    private static void GamepadProvider_AnalogDeadzone_Buttons_And_DisconnectZeroing()
    {
        var gp = new FakeGamepad { Connected = true };
        var gi = new GameInput((int)InputDeviceKind.Keyboard, InputKeys.W);
        gi.GamepadProvider = gp;
        var map = new InputActionMap("GamepadTest")
            .AddButton("Confirm", InputBinding.Digital(InputControl.GamepadButton(0)))
            .AddAxis1D("LookX", InputBinding.AnalogAxis(InputControl.GamepadAxis(2), deadzone: 0.20f))
            .AddAxis2D("DPad", InputBinding.Composite2D(
                InputControl.GamepadButton(10), InputControl.GamepadButton(11),
                InputControl.GamepadButton(12), InputControl.GamepadButton(13)));
        gi.SetActionMap(map);

        // Inside deadzone -> 0; DPad Up+Right via Gamepad Composite2D -> normalized diagonal.
        gp.Axes[2] = 0.15f;
        gp.Buttons[0] = new ButtonState(true, true, false);
        gp.Buttons[10] = new ButtonState(true, true, false);
        gp.Buttons[13] = new ButtonState(true, true, false);
        var s1 = gi.BeginUpdate(0.016).Actions;
        Check(MathF.Abs(s1.GetAxis1D("LookX")) < 1e-5f && !s1.GetButton("LookX").Held, "Inside deadzone must be 0");
        Check(s1.GetButton("Confirm") == new ButtonState(true, true, false), "Gamepad digital button");
        float invSqrt2 = 1f / MathF.Sqrt(2f);
        Check(MathF.Abs(s1.GetAxis2D("DPad").X - invSqrt2) < 1e-4f && MathF.Abs(s1.GetAxis2D("DPad").Y - invSqrt2) < 1e-4f &&
              s1.GetButton("DPad") == new ButtonState(true, true, false),
              $"Gamepad Composite2D DPad mismatch: {s1.Get("DPad")}");

        // Outside deadzone -> rescaled smoothly to (0, 1]
        gp.Axes[2] = 0.60f; // (0.6 - 0.2) / 0.8 = 0.5
        gp.Buttons[0] = new ButtonState(false, true, false);
        var s2 = gi.BeginUpdate(0.016).Actions;
        Check(MathF.Abs(s2.GetAxis1D("LookX") - 0.5f) < 1e-4f && s2.GetButton("LookX") == new ButtonState(true, true, false),
            $"Deadzone rescaling mismatch: {s2.Get("LookX")}");

        // Disconnect -> zeroes axis & cleanly releases held button/axis without sticking.
        gp.Connected = false;
        var s3 = gi.BeginUpdate(0.016).Actions;
        Check(MathF.Abs(s3.GetAxis1D("LookX")) < 1e-5f && s3.GetButton("LookX") == new ButtonState(false, false, true),
            $"Gamepad disconnect must zero and release axis: {s3.Get("LookX")}");
        Check(s3.GetButton("Confirm") == new ButtonState(false, false, true),
            $"Gamepad disconnect must release held button: {s3.GetButton("Confirm")}");
    }
}
