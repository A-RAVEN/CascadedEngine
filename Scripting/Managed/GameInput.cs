using System;
using System.Collections.Generic;
using System.Numerics;
using Scripting.Managed.Input;

namespace Scripting.Managed
{
    public readonly record struct ButtonState(bool Pressed, bool Held, bool Released);

    public sealed record PlayerInputSnapshot(
        ulong Update,
        ButtonState MoveForward,
        ButtonState MoveBackward,
        ButtonState MoveLeft,
        ButtonState MoveRight,
        ButtonState Jump,
        ButtonState Sprint = default,
        ButtonState PrimaryAttack = default,
        ButtonState Dodge = default,
        ButtonState PausePressed = default)
    {
        public PlayerInputSnapshot(ulong update, ButtonState moveForward)
            : this(update, moveForward, default, default, default, default) { }
    }

    public readonly record struct GameUpdateContext(double DeltaSeconds, PlayerInputSnapshot Input)
    {
        public PlayLifetime Play { get; internal init; }
        /// <summary>当前游戏会话的模块。编辑器空闲帧没有会话实例。</summary>
        public IGameModules Modules { get; internal init; } = GameModuleInstances.Empty;
        /// <summary>当前游戏会话的固定步长模拟时钟；工程在 OnUpdate 中显式调用 Advance 决定更新顺序。</summary>
        public FixedStepClock Simulation { get; internal init; }
        /// <summary>当前帧声明式输入动作的不可变快照（INPUT-01a）。未配置映射时为 InputActionSnapshot.Empty。</summary>
        public InputActionSnapshot Actions { get; internal init; } = InputActionSnapshot.Empty;
    }

    // A local player's assigned source is stable across changes of input target.
    // The desktop adapter reads counters filtered by that target's native route.
    internal sealed class GameInput
    {
        private struct ButtonChannel
        {
            public readonly int Control;
            private uint cursor;
            private bool held, pressed, released, waitForRelease;

            public ButtonChannel(int control) => Control = control;

            public void RouteTo(int source, Func<int, int, uint> previous, Func<int, int, uint> next, bool previousTargetAlive)
            {
                if (Control < 0) return;
                if (previousTargetAlive) ReadChanges(source, previous);
                released |= held;
                held = false;
                cursor = next?.Invoke(source, Control) ?? 0;
                // Activating a target while a key is down requires a fresh press.
                waitForRelease = (cursor & 1) != 0;
            }

            public ButtonState Consume(int source, Func<int, int, uint> reader)
            {
                if (Control < 0) return default;
                ReadChanges(source, reader);
                var state = new ButtonState(pressed, held, released);
                pressed = released = false;
                return state;
            }

            private void ReadChanges(int source, Func<int, int, uint> reader)
            {
                if (reader == null || Control < 0) return;
                uint current = reader(source, Control);
                uint changes = unchecked(current - cursor);
                cursor = current;
                if (changes == 0) return;
                if (waitForRelease)
                {
                    waitForRelease = false;
                    if (--changes == 0) return;
                }
                bool down = (current & 1) != 0;
                pressed |= changes >= 2 || down;
                released |= changes >= 2 || !down;
                held = down;
            }
        }

        private readonly record struct PhysicalKey(int Source, int Code);

        private sealed class PhysicalChannel
        {
            public readonly int Source;
            public readonly int Code;
            public uint Cursor;
            public bool Held;
            public bool PrevDown;
            public uint LastChanges;
            public ButtonState LastSample;
            public bool LastRouteReleased;
            private bool pendingPressed;
            private bool pendingReleased;
            private bool routeReleased;
            private bool routeWaitForRelease;
            public bool RouteWaitForRelease => routeWaitForRelease;

            public PhysicalChannel(int source, int code)
            {
                Source = source;
                Code = code;
            }

            public void InitializeFromLiveReader(Func<int, int, uint> reader)
            {
                if (reader == null) return;
                Cursor = reader(Source, Code);
                Held = (Cursor & 1) != 0;
                PrevDown = Held;
                routeWaitForRelease = false;
            }

            public void RouteTo(Func<int, int, uint> previous, Func<int, int, uint> next, bool previousTargetAlive)
            {
                if (previousTargetAlive && previous != null)
                    AccumulateChanges(previous);
                routeReleased |= Held;
                Held = false;
                PrevDown = false;
                LastChanges = 0;
                Cursor = next?.Invoke(Source, Code) ?? 0;
                routeWaitForRelease = (Cursor & 1) != 0;
            }

            public void SampleFrame(Func<int, int, uint> reader)
            {
                PrevDown = (Cursor & 1) != 0;
                LastChanges = 0;
                if (reader != null)
                    AccumulateChanges(reader);
                LastSample = new ButtonState(pendingPressed, Held, pendingReleased);
                LastRouteReleased = routeReleased;
                routeReleased = false;
                pendingPressed = false;
                pendingReleased = false;
            }

            private void AccumulateChanges(Func<int, int, uint> reader)
            {
                uint current = reader(Source, Code);
                uint changes = unchecked(current - Cursor);
                Cursor = current;
                if (changes == 0) return;
                if (routeWaitForRelease)
                {
                    routeWaitForRelease = false;
                    if (--changes == 0) return;
                }
                LastChanges += changes;
                bool down = (current & 1) != 0;
                pendingPressed |= changes >= 2 || down;
                pendingReleased |= changes >= 2 || !down;
                Held = down;
            }
        }

        private sealed class BindingRuntime
        {
            public readonly InputBinding Binding;
            public PhysicalChannel PrimaryChannel;
            public PhysicalChannel NegChannel;
            public PhysicalChannel PosChannel;
            public PhysicalChannel UpChannel;
            public PhysicalChannel DownChannel;
            public PhysicalChannel LeftChannel;
            public PhysicalChannel RightChannel;

            public bool WaitPrimary;
            public bool WaitNeg;
            public bool WaitPos;
            public bool WaitUp;
            public bool WaitDown;
            public bool WaitLeft;
            public bool WaitRight;
            public bool ActiveHeld;

            public BindingRuntime(InputBinding binding) => Binding = binding;

            public void ClearWaits()
            {
                WaitPrimary = WaitNeg = WaitPos = WaitUp = WaitDown = WaitLeft = WaitRight = false;
            }
        }

        private sealed class ActionRuntime
        {
            public readonly string Name;
            public readonly InputActionKind Kind;
            public readonly BindingRuntime[] Bindings;
            public bool WasHeld;

            public ActionRuntime(string name, InputActionKind kind, BindingRuntime[] bindings)
            {
                Name = name;
                Kind = kind;
                Bindings = bindings;
            }
        }

        private static readonly PhysicalKey ModLeftShift = new((int)InputDeviceKind.Keyboard, InputKeys.LeftShift);
        private static readonly PhysicalKey ModRightShift = new((int)InputDeviceKind.Keyboard, InputKeys.RightShift);
        private static readonly PhysicalKey ModLeftCtrl = new((int)InputDeviceKind.Keyboard, InputKeys.LeftControl);
        private static readonly PhysicalKey ModRightCtrl = new((int)InputDeviceKind.Keyboard, InputKeys.RightControl);
        private static readonly PhysicalKey ModLeftAlt = new((int)InputDeviceKind.Keyboard, InputKeys.LeftAlt);
        private static readonly PhysicalKey ModRightAlt = new((int)InputDeviceKind.Keyboard, InputKeys.RightAlt);

        private readonly int source;
        private ButtonChannel forward, backward, left, right, jump;
        // Additive action channels (Sprint is a logical OR of left/right Shift key channels).
        private ButtonChannel sprintLeft, sprintRight, primaryAttack, dodge, pause;
        private bool sprintHeld;
        private Func<int, int, uint> readTransitions;
        private ulong update;

        // INPUT-01a: dynamic physical channel pool + declarative action map runtime.
        private readonly object actionLock = new();
        private readonly Dictionary<PhysicalKey, PhysicalChannel> actionChannels = new();
        private readonly List<PhysicalChannel> actionChannelList = new();
        private InputActionMap activeMap;
        private ActionRuntime[] actionRuntimes = Array.Empty<ActionRuntime>();
        private IReadOnlyDictionary<string, int> actionNameToIndex = new Dictionary<string, int>(0, StringComparer.OrdinalIgnoreCase);
        private int actionRevision;
        private bool trackModifiers;
        private IGamepadInputProvider gamepadProvider;

        internal GameInput(int source, int forwardControl)
            : this(source, forwardControl, -1, -1, -1, -1) { }

        internal GameInput(int source, int forwardControl, int backwardControl, int leftControl, int rightControl, int jumpControl)
            : this(source, forwardControl, backwardControl, leftControl, rightControl, jumpControl, -1, -1, -1, -1, -1) { }

        internal GameInput(
            int source,
            int forwardControl, int backwardControl, int leftControl, int rightControl, int jumpControl,
            int sprintLeftControl, int sprintRightControl, int attackControl, int dodgeControl, int pauseControl)
        {
            this.source = source;
            forward = new ButtonChannel(forwardControl);
            backward = new ButtonChannel(backwardControl);
            left = new ButtonChannel(leftControl);
            right = new ButtonChannel(rightControl);
            jump = new ButtonChannel(jumpControl);
            sprintLeft = new ButtonChannel(sprintLeftControl);
            sprintRight = new ButtonChannel(sprintRightControl);
            primaryAttack = new ButtonChannel(attackControl);
            dodge = new ButtonChannel(dodgeControl);
            pause = new ButtonChannel(pauseControl);
        }

        internal IGamepadInputProvider GamepadProvider
        {
            get { lock (actionLock) return gamepadProvider; }
            set { lock (actionLock) gamepadProvider = value; }
        }

        internal InputActionMap GetActionMapClone()
        {
            lock (actionLock) return activeMap?.Clone();
        }

        internal int ActionMapRevision
        {
            get { lock (actionLock) return actionRevision; }
        }

        internal void SetActionMap(InputActionMap map)
        {
            if (map != null && !map.Validate(out string error))
                throw new ArgumentException("Invalid InputActionMap: " + error, nameof(map));

            lock (actionLock)
            {
                if (map == null)
                {
                    activeMap = null;
                    actionRuntimes = Array.Empty<ActionRuntime>();
                    actionNameToIndex = new Dictionary<string, int>(0, StringComparer.OrdinalIgnoreCase);
                    actionChannels.Clear();
                    actionChannelList.Clear();
                    trackModifiers = false;
                    actionRevision++;
                    return;
                }

                InputActionMap cloned = map.Clone();
                var prevByName = new Dictionary<string, ActionRuntime>(actionRuntimes.Length, StringComparer.OrdinalIgnoreCase);
                for (int i = 0; i < actionRuntimes.Length; ++i)
                    prevByName[actionRuntimes[i].Name] = actionRuntimes[i];

                // Determine all physical keys required by the new map.
                var neededKeys = new HashSet<PhysicalKey>();
                bool needsMods = false;
                for (int i = 0; i < cloned.Actions.Count; ++i)
                {
                    var def = cloned.Actions[i];
                    for (int j = 0; j < def.Bindings.Count; ++j)
                    {
                        var b = def.Bindings[j];
                        CollectControlKey(b.Control, neededKeys);
                        CollectControlKey(b.Negative, neededKeys);
                        CollectControlKey(b.Positive, neededKeys);
                        CollectControlKey(b.Up, neededKeys);
                        CollectControlKey(b.Down, neededKeys);
                        CollectControlKey(b.Left, neededKeys);
                        CollectControlKey(b.Right, neededKeys);
                        if (b.Kind == InputBindingKind.Digital && b.Modifiers != InputModifiers.None)
                            needsMods = true;
                    }
                }
                if (needsMods)
                {
                    neededKeys.Add(ModLeftShift);
                    neededKeys.Add(ModRightShift);
                    neededKeys.Add(ModLeftCtrl);
                    neededKeys.Add(ModRightCtrl);
                    neededKeys.Add(ModLeftAlt);
                    neededKeys.Add(ModRightAlt);
                }

                // Preserve existing physical channels (cursors/held) for keys still referenced; drop unused ones.
                var toRemove = new List<PhysicalKey>();
                foreach (var kv in actionChannels)
                {
                    if (!neededKeys.Contains(kv.Key))
                        toRemove.Add(kv.Key);
                }
                for (int i = 0; i < toRemove.Count; ++i)
                    actionChannels.Remove(toRemove[i]);

                foreach (var key in neededKeys)
                {
                    if (!actionChannels.ContainsKey(key))
                    {
                        var ch = new PhysicalChannel(key.Source, key.Code);
                        ch.InitializeFromLiveReader(readTransitions);
                        actionChannels[key] = ch;
                    }
                }

                actionChannelList.Clear();
                foreach (var ch in actionChannels.Values)
                    actionChannelList.Add(ch);
                trackModifiers = needsMods;

                var newRuntimes = new ActionRuntime[cloned.Actions.Count];
                var newIndex = new Dictionary<string, int>(cloned.Actions.Count, StringComparer.OrdinalIgnoreCase);

                for (int i = 0; i < cloned.Actions.Count; ++i)
                {
                    var def = cloned.Actions[i];
                    newIndex[def.Name] = i;
                    prevByName.TryGetValue(def.Name, out ActionRuntime prevAction);

                    // Match unchanged bindings by exact value equality (first-unused match) so untouched bindings
                    // keep their held/wait state while any added or modified binding enforces waitForRelease if down.
                    bool[] prevUsed = prevAction != null ? new bool[prevAction.Bindings.Length] : null;
                    var runBindings = new BindingRuntime[def.Bindings.Count];
                    for (int j = 0; j < def.Bindings.Count; ++j)
                    {
                        InputBinding b = def.Bindings[j];
                        BindingRuntime reused = null;
                        if (prevAction != null)
                        {
                            for (int k = 0; k < prevAction.Bindings.Length; ++k)
                            {
                                if (!prevUsed[k] && prevAction.Bindings[k].Binding == b)
                                {
                                    prevUsed[k] = true;
                                    reused = prevAction.Bindings[k];
                                    break;
                                }
                            }
                        }

                        var rt = new BindingRuntime(b);
                        BindChannels(rt);
                        if (reused != null)
                        {
                            rt.WaitPrimary = reused.WaitPrimary;
                            rt.WaitNeg = reused.WaitNeg;
                            rt.WaitPos = reused.WaitPos;
                            rt.WaitUp = reused.WaitUp;
                            rt.WaitDown = reused.WaitDown;
                            rt.WaitLeft = reused.WaitLeft;
                            rt.WaitRight = reused.WaitRight;
                            rt.ActiveHeld = reused.ActiveHeld;
                        }
                        else
                        {
                            // New or modified binding: require a fresh release+press if the bound control is already down.
                            rt.WaitPrimary = IsControlPhysicallyDown(rt.PrimaryChannel);
                            rt.WaitNeg = IsControlPhysicallyDown(rt.NegChannel);
                            rt.WaitPos = IsControlPhysicallyDown(rt.PosChannel);
                            rt.WaitUp = IsControlPhysicallyDown(rt.UpChannel);
                            rt.WaitDown = IsControlPhysicallyDown(rt.DownChannel);
                            rt.WaitLeft = IsControlPhysicallyDown(rt.LeftChannel);
                            rt.WaitRight = IsControlPhysicallyDown(rt.RightChannel);
                            rt.ActiveHeld = false;
                        }
                        runBindings[j] = rt;
                    }

                    var actionRt = new ActionRuntime(def.Name, def.Kind, runBindings)
                    {
                        WasHeld = prevAction != null && prevAction.WasHeld,
                    };
                    newRuntimes[i] = actionRt;
                }

                activeMap = cloned;
                actionRuntimes = newRuntimes;
                actionNameToIndex = newIndex;
                actionRevision++;
            }
        }

        internal bool TryRebind(string actionName, int bindingIndex, InputBinding newBinding, out string error)
        {
            lock (actionLock)
            {
                if (activeMap == null)
                {
                    error = "No active InputActionMap is registered.";
                    return false;
                }
                InputActionMap copy = activeMap.Clone();
                if (!copy.TryRebind(actionName, bindingIndex, newBinding, out error))
                    return false;
                SetActionMap(copy);
                return true;
            }
        }

        private static void CollectControlKey(InputControl control, HashSet<PhysicalKey> set)
        {
            if (control.Code < 0) return;
            if (control.Device == InputDeviceKind.Keyboard || control.Device == InputDeviceKind.Mouse)
                set.Add(new PhysicalKey((int)control.Device, control.Code));
        }

        private PhysicalChannel ResolveChannel(InputControl control)
        {
            if (control.Code < 0) return null;
            if (control.Device != InputDeviceKind.Keyboard && control.Device != InputDeviceKind.Mouse)
                return null;
            return actionChannels.TryGetValue(new PhysicalKey((int)control.Device, control.Code), out var ch) ? ch : null;
        }

        private void BindChannels(BindingRuntime rt)
        {
            switch (rt.Binding.Kind)
            {
                case InputBindingKind.Digital:
                    rt.PrimaryChannel = ResolveChannel(rt.Binding.Control);
                    break;
                case InputBindingKind.Composite1D:
                    rt.NegChannel = ResolveChannel(rt.Binding.Negative);
                    rt.PosChannel = ResolveChannel(rt.Binding.Positive);
                    break;
                case InputBindingKind.Composite2D:
                    rt.UpChannel = ResolveChannel(rt.Binding.Up);
                    rt.DownChannel = ResolveChannel(rt.Binding.Down);
                    rt.LeftChannel = ResolveChannel(rt.Binding.Left);
                    rt.RightChannel = ResolveChannel(rt.Binding.Right);
                    break;
            }
        }

        private bool IsControlPhysicallyDown(PhysicalChannel ch)
        {
            if (ch == null || ch.RouteWaitForRelease) return false;
            if (ch.Held) return true;
            if (readTransitions != null && (readTransitions(ch.Source, ch.Code) & 1) != 0)
                return true;
            return false;
        }

        internal void RouteTo(Func<int, int, uint> target, bool previousTargetAlive = true)
        {
            if (target == readTransitions) return;
            var previous = readTransitions;
            forward.RouteTo(source, previous, target, previousTargetAlive);
            backward.RouteTo(source, previous, target, previousTargetAlive);
            left.RouteTo(source, previous, target, previousTargetAlive);
            right.RouteTo(source, previous, target, previousTargetAlive);
            jump.RouteTo(source, previous, target, previousTargetAlive);
            sprintLeft.RouteTo(source, previous, target, previousTargetAlive);
            sprintRight.RouteTo(source, previous, target, previousTargetAlive);
            primaryAttack.RouteTo(source, previous, target, previousTargetAlive);
            dodge.RouteTo(source, previous, target, previousTargetAlive);
            pause.RouteTo(source, previous, target, previousTargetAlive);
            sprintHeld = false;

            lock (actionLock)
            {
                readTransitions = target;
                for (int i = 0; i < actionChannelList.Count; ++i)
                    actionChannelList[i].RouteTo(previous, target, previousTargetAlive);
                // Any route transition (focus loss OR direct A->B switch) resets binding-level waits;
                // PhysicalChannel.RouteTo already enforces routeWaitForRelease for keys held on the new target.
                for (int i = 0; i < actionRuntimes.Length; ++i)
                {
                    var bindings = actionRuntimes[i].Bindings;
                    for (int j = 0; j < bindings.Length; ++j)
                        bindings[j].ClearWaits();
                }
            }
        }

        private ButtonState CombineSprint(ButtonState leftShift, ButtonState rightShift)
        {
            bool held = leftShift.Held || rightShift.Held;
            // Rising edge of the aggregate: pressing Shift while the other Shift is already held is not a new press.
            bool pressed = (leftShift.Pressed && !rightShift.Held) || (rightShift.Pressed && !leftShift.Held) || (held && !sprintHeld);
            bool released = !held && (leftShift.Released || rightShift.Released || sprintHeld);
            sprintHeld = held;
            return new ButtonState(pressed, held, released);
        }

        private bool IsModifierKeyHeld(PhysicalKey key) =>
            actionChannels.TryGetValue(key, out var ch) && ch.Held;

        private bool AreModifiersHeld(InputModifiers mods)
        {
            if (mods == InputModifiers.None) return true;
            if ((mods & InputModifiers.Shift) != 0 && !(IsModifierKeyHeld(ModLeftShift) || IsModifierKeyHeld(ModRightShift)))
                return false;
            if ((mods & InputModifiers.Ctrl) != 0 && !(IsModifierKeyHeld(ModLeftCtrl) || IsModifierKeyHeld(ModRightCtrl)))
                return false;
            if ((mods & InputModifiers.Alt) != 0 && !(IsModifierKeyHeld(ModLeftAlt) || IsModifierKeyHeld(ModRightAlt)))
                return false;
            return true;
        }

        private static ButtonState ConsumePhysicalChannel(PhysicalChannel ch, ref bool waitForRelease, bool bindingWasHeld)
        {
            if (ch == null) return default;
            if (!waitForRelease)
            {
                var s = ch.LastSample;
                return bindingWasHeld && ch.LastRouteReleased
                    ? new ButtonState(s.Pressed, s.Held, true)
                    : s;
            }

            uint changes = ch.LastChanges;
            if (changes == 0)
            {
                if (!ch.Held) waitForRelease = false;
                return default;
            }

            if (ch.PrevDown)
            {
                // Key was down at cursor start; the first transition is the release we were waiting for.
                uint rem = changes - 1;
                waitForRelease = false;
                if (rem == 0) return default;
                bool down = ch.Held;
                return new ButtonState(rem >= 2 || down, down, rem >= 2 || !down);
            }
            else
            {
                // Key transitioned down during this frame before sampling; require release (second transition).
                if (changes == 1) return default;
                uint rem = changes - 2;
                waitForRelease = false;
                if (rem == 0) return default;
                bool down = ch.Held;
                return new ButtonState(rem >= 2 || down, down, rem >= 2 || !down);
            }
        }

        private InputActionSnapshot SampleActions(ulong frameUpdate)
        {
            lock (actionLock)
            {
                if (actionRuntimes.Length == 0)
                    return InputActionSnapshot.Empty;

                // Sample each tracked physical key/mouse channel exactly once per frame.
                for (int i = 0; i < actionChannelList.Count; ++i)
                    actionChannelList[i].SampleFrame(readTransitions);

                var states = new InputActionState[actionRuntimes.Length];
                var gp = gamepadProvider;
                bool gpConnected = gp != null && gp.Connected;

                for (int i = 0; i < actionRuntimes.Length; ++i)
                {
                    ActionRuntime action = actionRuntimes[i];
                    bool anyHeld = false;
                    bool anyPressed = false;
                    bool anyReleased = false;
                    bool anyCycleReleased = false;
                    bool anyPersistentHold = false;
                    float axis1D = 0f;
                    Vector2 axis2D = Vector2.Zero;

                    for (int j = 0; j < action.Bindings.Length; ++j)
                    {
                        BindingRuntime rt = action.Bindings[j];
                        InputBinding b = rt.Binding;
                        bool prevBindingHeld = rt.ActiveHeld;
                        ButtonState bState = default;

                        switch (b.Kind)
                        {
                            case InputBindingKind.Digital:
                            {
                                ButtonState raw;
                                if (b.Control.Device == InputDeviceKind.Gamepad)
                                {
                                    if (gpConnected)
                                    {
                                        raw = gp.SampleButton(b.Control.Code);
                                    }
                                    else
                                    {
                                        raw = new ButtonState(false, false, prevBindingHeld);
                                    }
                                }
                                else
                                {
                                    raw = ConsumePhysicalChannel(rt.PrimaryChannel, ref rt.WaitPrimary, prevBindingHeld);
                                }

                                if (b.Modifiers != InputModifiers.None)
                                {
                                    if (AreModifiersHeld(b.Modifiers))
                                    {
                                        bool pressed = raw.Pressed;
                                        bool held = raw.Held && (prevBindingHeld || raw.Pressed);
                                        bool released = (prevBindingHeld && (!held || raw.Released)) || (pressed && raw.Released);
                                        bState = new ButtonState(pressed, held, released);
                                    }
                                    else
                                    {
                                        bState = new ButtonState(false, false, prevBindingHeld);
                                    }
                                }
                                else
                                {
                                    bState = raw;
                                }
                                rt.ActiveHeld = bState.Held;
                                break;
                            }

                            case InputBindingKind.Composite1D:
                            {
                                ButtonState neg = b.Negative.Device == InputDeviceKind.Gamepad
                                    ? (gpConnected ? gp.SampleButton(b.Negative.Code) : default)
                                    : ConsumePhysicalChannel(rt.NegChannel, ref rt.WaitNeg, prevBindingHeld);
                                ButtonState pos = b.Positive.Device == InputDeviceKind.Gamepad
                                    ? (gpConnected ? gp.SampleButton(b.Positive.Code) : default)
                                    : ConsumePhysicalChannel(rt.PosChannel, ref rt.WaitPos, prevBindingHeld);

                                axis1D += (pos.Held ? 1f : 0f) - (neg.Held ? 1f : 0f);
                                bool cHeld = neg.Held || pos.Held;
                                bool cPressed = neg.Pressed || pos.Pressed;
                                bool cReleased = neg.Released || pos.Released;
                                bState = new ButtonState(cPressed, cHeld, cReleased);
                                rt.ActiveHeld = cHeld;
                                break;
                            }

                            case InputBindingKind.Composite2D:
                            {
                                ButtonState up = b.Up.Device == InputDeviceKind.Gamepad
                                    ? (gpConnected ? gp.SampleButton(b.Up.Code) : default)
                                    : ConsumePhysicalChannel(rt.UpChannel, ref rt.WaitUp, prevBindingHeld);
                                ButtonState down = b.Down.Device == InputDeviceKind.Gamepad
                                    ? (gpConnected ? gp.SampleButton(b.Down.Code) : default)
                                    : ConsumePhysicalChannel(rt.DownChannel, ref rt.WaitDown, prevBindingHeld);
                                ButtonState leftBtn = b.Left.Device == InputDeviceKind.Gamepad
                                    ? (gpConnected ? gp.SampleButton(b.Left.Code) : default)
                                    : ConsumePhysicalChannel(rt.LeftChannel, ref rt.WaitLeft, prevBindingHeld);
                                ButtonState rightBtn = b.Right.Device == InputDeviceKind.Gamepad
                                    ? (gpConnected ? gp.SampleButton(b.Right.Code) : default)
                                    : ConsumePhysicalChannel(rt.RightChannel, ref rt.WaitRight, prevBindingHeld);

                                float dx = (rightBtn.Held ? 1f : 0f) - (leftBtn.Held ? 1f : 0f);
                                float dy = (up.Held ? 1f : 0f) - (down.Held ? 1f : 0f);
                                axis2D += new Vector2(dx, dy);

                                bool cHeld = up.Held || down.Held || leftBtn.Held || rightBtn.Held;
                                bool cPressed = up.Pressed || down.Pressed || leftBtn.Pressed || rightBtn.Pressed;
                                bool cReleased = up.Released || down.Released || leftBtn.Released || rightBtn.Released;
                                bState = new ButtonState(cPressed, cHeld, cReleased);
                                rt.ActiveHeld = cHeld;
                                break;
                            }

                            case InputBindingKind.AnalogAxis:
                            {
                                float val = 0f;
                                if (gpConnected && b.Control.Device == InputDeviceKind.Gamepad)
                                {
                                    float rawVal = gp.SampleAxis(b.Control.Code);
                                    if (float.IsFinite(rawVal))
                                    {
                                        float clamped = Math.Clamp(rawVal, -1f, 1f);
                                        float abs = MathF.Abs(clamped);
                                        if (abs > b.Deadzone)
                                        {
                                            float norm = (abs - b.Deadzone) / MathF.Max(1e-5f, 1f - b.Deadzone);
                                            val = MathF.Sign(clamped) * Math.Clamp(norm, 0f, 1f);
                                        }
                                    }
                                }
                                axis1D += val;
                                bool active = MathF.Abs(val) > 1e-4f;
                                bool pressed = active && !prevBindingHeld;
                                bool released = !active && prevBindingHeld;
                                bState = new ButtonState(pressed, active, released);
                                rt.ActiveHeld = active;
                                break;
                            }
                        }

                        if (bState.Held) anyHeld = true;
                        if (bState.Pressed) anyPressed = true;
                        if (bState.Released) anyReleased = true;
                        if (bState.Pressed && bState.Released) anyCycleReleased = true;
                        if (prevBindingHeld && bState.Held && !bState.Released) anyPersistentHold = true;
                    }

                    bool actionHeld = anyHeld;
                    bool actionPressed = (anyPressed && (!action.WasHeld || !anyPersistentHold)) || (actionHeld && !action.WasHeld);
                    bool actionReleased = (!actionHeld && (anyReleased || action.WasHeld)) || (anyCycleReleased && !anyPersistentHold);
                    action.WasHeld = actionHeld;

                    float finalAxis1D = action.Kind == InputActionKind.Axis1D ? Math.Clamp(axis1D, -1f, 1f) : 0f;
                    Vector2 finalAxis2D = Vector2.Zero;
                    if (action.Kind == InputActionKind.Axis2D)
                    {
                        float lenSq = axis2D.LengthSquared();
                        finalAxis2D = lenSq > 1f ? axis2D / MathF.Sqrt(lenSq) : axis2D;
                    }

                    states[i] = new InputActionState(
                        new ButtonState(actionPressed, actionHeld, actionReleased),
                        finalAxis1D,
                        finalAxis2D);
                }

                return new InputActionSnapshot(frameUpdate, actionRevision, states, actionNameToIndex);
            }
        }

        internal GameUpdateContext BeginUpdate(double deltaSeconds)
        {
            ulong nextUpdate = ++update;
            var snapshot = new PlayerInputSnapshot(
                nextUpdate,
                forward.Consume(source, readTransitions),
                backward.Consume(source, readTransitions),
                left.Consume(source, readTransitions),
                right.Consume(source, readTransitions),
                jump.Consume(source, readTransitions),
                CombineSprint(sprintLeft.Consume(source, readTransitions), sprintRight.Consume(source, readTransitions)),
                primaryAttack.Consume(source, readTransitions),
                dodge.Consume(source, readTransitions),
                pause.Consume(source, readTransitions));
            var actions = SampleActions(nextUpdate);
            return new GameUpdateContext(deltaSeconds, snapshot)
            {
                Actions = actions,
            };
        }
    }
}
