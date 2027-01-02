using System;
using Scripting.Generated.Bindings.Cawindow;
// PKG-03: pure runtime (decoupled from Scripting.Generated.Bindings.ImguiDisplay)
using Scripting.Managed.Scene;

namespace Scripting.Managed
{
    /// <summary>
    /// 维度无关的原生独立窗口 UI/导航输入采样器：
    /// 复用既有 IWindow::GetKeyTransitionCount(Mouse/Keyboard) 与 GetMouseX/Y（Win32 1:1 物理客户区坐标），
    /// 同时服务独立播放器主窗（CascadedPlayer.exe）与编辑器「模式:独立窗」试玩窗。
    /// </summary>
    internal sealed class StandaloneWindowNavigationTracker
    {
        private const int DesktopKeyboard = 1; // cawindow::InputSource::Keyboard
        private const int DesktopMouse = 2;    // cawindow::InputSource::Mouse
        private const int LeftMouseButton = 0; // GLFW_MOUSE_BUTTON_LEFT
        private const int EscapeKey = 256;     // GLFW_KEY_ESCAPE

        private struct EdgeChannel
        {
            private readonly int source;
            private readonly int control;
            private uint cursor;
            private bool held;
            private bool waitForRelease;

            public EdgeChannel(int source, int control)
            {
                this.source = source;
                this.control = control;
                cursor = 0;
                held = false;
                waitForRelease = false;
            }

            public void RouteTo(Func<int, int, uint> next)
            {
                held = false;
                cursor = next?.Invoke(source, control) ?? 0;
                waitForRelease = (cursor & 1) != 0;
            }

            public ButtonState Sample(Func<int, int, uint> reader, bool active)
            {
                if (!active || reader == null)
                {
                    bool wasHeld = held;
                    held = false;
                    waitForRelease = false;
                    return new ButtonState(false, false, wasHeld);
                }
                uint current = reader(source, control);
                uint changes = unchecked(current - cursor);
                cursor = current;
                if (changes == 0)
                    return new ButtonState(false, held, false);
                if (waitForRelease)
                {
                    waitForRelease = false;
                    if (--changes == 0)
                        return new ButtonState(false, held, false);
                }
                bool down = (current & 1) != 0;
                bool pressed = changes >= 2 || down;
                bool released = changes >= 2 || !down;
                held = down;
                return new ButtonState(pressed, held, released);
            }
        }

        private EdgeChannel leftButton = new(DesktopMouse, LeftMouseButton);
        private EdgeChannel escapeKey = new(DesktopKeyboard, EscapeKey);
        private object activeOwner;
        private bool wasFocused;

        internal void Reset()
        {
            activeOwner = null;
            wasFocused = false;
            leftButton.RouteTo(null);
            escapeKey.RouteTo(null);
        }

        internal ViewportInputState Sample(
            object sourceOwner,
            bool focused,
            int width,
            int height,
            float mouseX,
            float mouseY,
            Func<int, int, uint> transitionReader,
            double deltaSeconds)
        {
            bool ownerChanged = !ReferenceEquals(activeOwner, sourceOwner);
            if (ownerChanged)
            {
                activeOwner = sourceOwner;
                leftButton.RouteTo(focused ? transitionReader : null);
                escapeKey.RouteTo(focused ? transitionReader : null);
                wasFocused = focused;
            }
            else if (focused && !wasFocused)
            {
                leftButton.RouteTo(transitionReader);
                escapeKey.RouteTo(transitionReader);
                wasFocused = true;
            }
            else if (!focused && wasFocused)
            {
                wasFocused = false;
            }

            var left = leftButton.Sample(transitionReader, focused);
            var esc = escapeKey.Sample(transitionReader, focused);

            bool validSize = width > 0 && height > 0;
            bool inBounds = validSize && mouseX >= 0f && mouseY >= 0f && mouseX < width && mouseY < height;
            bool hovered = focused && inBounds;

            ViewportNavFlags flags = ViewportNavFlags.None;
            if (focused) flags |= ViewportNavFlags.Focused;
            if (hovered) flags |= ViewportNavFlags.Hovered;
            if (left.Pressed) flags |= ViewportNavFlags.LeftPressed;
            if (left.Held) flags |= ViewportNavFlags.LeftDown;
            if (left.Released) flags |= ViewportNavFlags.LeftReleased;
            if (left.Released && inBounds) flags |= ViewportNavFlags.LeftClicked;
            if (esc.Pressed) flags |= ViewportNavFlags.CancelPressed;

            return new ViewportInputState
            {
                x = 0f,
                y = 0f,
                width = Math.Max(0, width),
                height = Math.Max(0, height),
                pointerX = mouseX,
                pointerY = mouseY,
                deltaSeconds = (float)Math.Clamp(deltaSeconds, 0.0, 0.25),
                navFlags = (uint)flags,
            };
        }
    }

    internal sealed class GameSession
    {
        private const int DesktopKeyboard = 1; // cawindow::InputSource::Keyboard
        private const int SpaceKey = 32;       // CA_KEY_SPACE
        private const int EscapeKey = 256;     // GLFW_KEY_ESCAPE
        private const int AttackKey = 'J';     // GLFW_KEY_J (74)
        private const int DodgeKey = 'K';      // GLFW_KEY_K (75)
        private const int LeftShiftKey = 340;  // GLFW_KEY_LEFT_SHIFT
        private const int RightShiftKey = 344; // GLFW_KEY_RIGHT_SHIFT
        private readonly GameInput input = new(DesktopKeyboard,
            forwardControl: 'W', backwardControl: 'S', leftControl: 'A', rightControl: 'D', jumpControl: SpaceKey,
            sprintLeftControl: LeftShiftKey, sprintRightControl: RightShiftKey,
            attackControl: AttackKey, dodgeControl: DodgeKey, pauseControl: EscapeKey);
        private bool inputSystemAttached;
        internal GameInput Input => input;
        private readonly StandaloneWindowNavigationTracker standaloneNav = new();
        internal readonly RenderViewport Viewport = new(
            Environment.GetEnvironmentVariable("CASCADED_PIPELINE_PROBE") == "1" &&
            Environment.GetEnvironmentVariable("CASCADED_TEST_VIEWPORT_PURPOSE") == "preview"
                ? ViewportPurpose.Preview : ViewportPurpose.Game);
        internal readonly PlayLifetime Lifetime = new();
        internal readonly FixedStepClock Simulation = new();
        private GameModuleInstances modules;

        internal void StartModules(GameModules plan)
        {
            if (modules != null || plan == null) return;
            var instances = plan.Create();
            if (instances != GameModuleInstances.Empty && !Lifetime.TryRegister(instances))
            {
                instances.Dispose();
                throw new InvalidOperationException("游戏会话已结束");
            }
            modules = instances;
        }
        private ScriptRenderTarget windowTarget;
        private IWindow window;
        private bool ownsWindow;
        private bool dockedInputRouted;

        internal IWindow EnsureStandaloneWindow(IWindowSystem windows, int width, int height, string title, bool visible, bool fullscreen = false)
        {
            if (window != null && WindowAlive && !window.WindowShouldClose()) return window;
            if (windows is null or { Disposed: true })
                throw new SceneRenderException("独立播放器：窗口系统未就绪");
            int clampedW = Math.Clamp(width, 320, 7680);
            int clampedH = Math.Clamp(height, 240, 4320);
            string windowTitle = string.IsNullOrWhiteSpace(title) ? "CascadedPlayer" : title;
            // Headless/quiet runs never pass fullscreen: the visible flag gates the borderless path too.
            bool useFullscreen = visible && (fullscreen ||
                Environment.GetEnvironmentVariable("CASCADED_PLAYER_FULLSCREEN") == "1");
            CloseWindow(detachInputSystem: false);
            if (useFullscreen)
            {
                int monX = 0, monY = 0, monW = clampedW, monH = clampedH;
                if (windows.GetMonitorCount() > 0)
                {
                    var monitor = windows.GetMonitor(0);
                    var rect = monitor.m_MonitorRect;
                    int rw = (int)Math.Round(rect.width);
                    int rh = (int)Math.Round(rect.height);
                    if (rw > 0 && rh > 0)
                    {
                        monX = (int)Math.Round(rect.x);
                        monY = (int)Math.Round(rect.y);
                        monW = Math.Clamp(rw, 320, 7680);
                        monH = Math.Clamp(rh, 240, 4320);
                    }
                }
                window = windows.NewWindow(monW, monH, windowTitle, true, true, false, false)
                    ?? throw new SceneRenderException("独立播放器：建立无边框全屏主窗口失败");
                window.SetWindowPos(monX, monY);
            }
            else
            {
                window = windows.NewWindow(clampedW, clampedH, windowTitle, visible, visible, true, false)
                    ?? throw new SceneRenderException("独立播放器：建立主窗口失败");
            }
            ownsWindow = true;
            owner = windows;
            standaloneNav.Reset();
            input.RouteTo(window.GetKeyTransitionCount);
            return window;
        }

        internal ViewportInputState SampleStandaloneWindowNavigation(IWindow surface, double deltaSeconds)
        {
            if (surface is null or { Disposed: true })
            {
                standaloneNav.Reset();
                return default;
            }
            var (w, h) = surface.GetWindowSize();
            bool focused = surface.GetWindowFocus();
            float mx = surface.GetMouseX();
            float my = surface.GetMouseY();
            return standaloneNav.Sample(surface, focused, w, h, mx, my, surface.GetKeyTransitionCount, deltaSeconds);
        }

        internal void Render(ScriptRenderBackend backend, IWindow surface, ScriptRenderTarget offscreen,
            ViewportInputState navigation = default)
        {
            Viewport.Executions = Viewport.LastPresentCount = 0;
            var target = offscreen;
            uint renderWidth = 0, renderHeight = 0;
            if (surface != null)
            {
                var (width, height) = surface.GetWindowSize();
                if (width <= 0 || height <= 0 || surface.GetWindowMinimized())
                {
                    if (Viewport.HasLiveOutput)
                    {
                        backend.WaitIdle();
                        Viewport.ReleaseOutput();
                    }
                    return;
                }
                if (windowTarget == null)
                {
                    windowTarget = backend.GetWindowTarget(surface) ?? throw new SceneRenderException(backend.GetLastError());
                }
                target = windowTarget;
                renderWidth = (uint)width;
                renderHeight = (uint)height;
            }
            else if (target != null)
            {
                renderWidth = target.GetWidth();
                renderHeight = target.GetHeight();
            }
            if (target == null || renderWidth == 0 || renderHeight == 0)
            {
                if (Viewport.HasLiveOutput)
                {
                    backend.WaitIdle();
                    Viewport.ReleaseOutput();
                }
                return;
            }
            bool drawn = Viewport.Draw(target, renderWidth, renderHeight, out _,
                SceneRuntime.Snapshot, SceneRuntime.Generation, navigation);
            Viewport.Finish(backend, target, drawn);
            Viewport.LastPresentCount = target.IsBackbuffer() ? 1 : 0;
        }

        internal void ReleaseSurfaces()
        {
            if (windowTarget != null)
                ScriptRenderBackend.Current?.WaitIdle();
            Viewport.Dispose();
            windowTarget?.Dispose();
            windowTarget = null;
        }

        internal void RouteDockedInput(IWindow hostWindow, bool allowInput)
        {
            bool canRoute = allowInput && hostWindow is { Disposed: false };
            if (canRoute)
            {
                if (!dockedInputRouted)
                {
                    input.RouteTo(hostWindow.GetKeyTransitionCount);
                    dockedInputRouted = true;
                }
            }
            else if (dockedInputRouted)
            {
                bool alive = hostWindow is { Disposed: false };
                input.RouteTo(null, previousTargetAlive: alive);
                dockedInputRouted = false;
            }
        }

        private IWindowSystem owner;
        // NewWindow returns a weak handle. The native event pump can collect a
        // closed window before the next managed update observes its close flag.
        private unsafe bool WindowAlive => window != null && (!ownsWindow
            ? !window.Disposed
            : owner != null && IWindowBindings.ResolveTargetHandle(owner.NativeSelf.ToPointer(), (ulong)window.Token) != null);
        internal bool HasWindow => window != null;
        internal bool WindowClosing => window != null && (!WindowAlive || window.WindowShouldClose());

        internal GameUpdateContext BeginUpdate(double deltaSeconds)
        {
            EnsureInputSystemAttached();
            if (WindowClosing) input.RouteTo(null, previousTargetAlive: WindowAlive);
            return input.BeginUpdate(deltaSeconds) with
            {
                Modules = modules ?? GameModuleInstances.Empty,
                Simulation = Simulation
            };
        }

        internal void EnsureInputSystemAttached()
        {
            GameInputSystem.AttachSession(this);
            if (!inputSystemAttached)
            {
                inputSystemAttached = true;
                Lifetime.TryRegister(new SessionDetachHandle(this));
            }
        }

        private sealed class SessionDetachHandle : IDisposable
        {
            private GameSession session;
            public SessionDetachHandle(GameSession session) => this.session = session;
            public void Dispose()
            {
                var s = System.Threading.Interlocked.Exchange(ref session, null);
                if (s != null) GameInputSystem.DetachSession(s);
            }
        }

        internal IWindow GetPresentationWindow(IWindowSystem windows, IWindow host)
        {
            if (window != null) return WindowClosing ? null : window;
            if (windows == null || host == null) throw new SceneRenderException("场景渲染：宿主没有绑定窗口，取不到场景窗口该用的尺寸");
            var (width, height) = host.GetWindowSize();
            if (width <= 0 || height <= 0) return null;
            window = windows.NewWindow(width, height, "C# 场景窗口", true, true, true, false)
                ?? throw new SceneRenderException("建立游戏窗口失败");
            ownsWindow = true;
            owner = windows;
            standaloneNav.Reset();
            input.RouteTo(window.GetKeyTransitionCount);
            return window;
        }

        internal void CloseWindow(bool detachInputSystem = true)
        {
            standaloneNav.Reset();
            if (dockedInputRouted)
            {
                input.RouteTo(null, previousTargetAlive: false);
                dockedInputRouted = false;
            }
            if (window == null)
            {
                if (detachInputSystem) GameInputSystem.DetachSession(this);
                return;
            }
            ReleaseSurfaces();
            bool alive = WindowAlive;
            input.RouteTo(null, previousTargetAlive: alive);
            if (ownsWindow)
            {
                if (alive) window.CloseWindow();
                window.Dispose();
            }
            window = null;
            ownsWindow = false;
            owner = null;
            if (detachInputSystem) GameInputSystem.DetachSession(this);
        }
    }

    /// <summary>
    /// Thread-safe, session-bound managed entry point for registering, rebinding, saving, and resetting
    /// declarative <see cref="Scripting.Managed.Input.InputActionMap"/> configurations (INPUT-01a).
    /// Automatically detaches and clears state when the active play session ends.
    /// </summary>
    public static class GameInputSystem
    {
        private static readonly object Gate = new();
        private static GameSession activeSession;
        private static Scripting.Managed.Input.InputActionMap pendingMap;
        private static Scripting.Managed.Input.InputActionMap defaultMap;
        private static Scripting.Managed.Input.IGamepadInputProvider pendingGamepad;

        public static Scripting.Managed.Input.InputActionMap CurrentActionMap
        {
            get
            {
                lock (Gate)
                {
                    if (activeSession != null) return activeSession.Input.GetActionMapClone();
                    return pendingMap?.Clone();
                }
            }
        }

        public static void SetActionMap(
            Scripting.Managed.Input.InputActionMap map,
            Scripting.Managed.Input.InputActionMap defaults = null)
        {
            if (map != null && !map.Validate(out string err))
                throw new ArgumentException("Invalid InputActionMap: " + err, nameof(map));
            if (defaults != null && !defaults.Validate(out string dErr))
                throw new ArgumentException("Invalid default InputActionMap: " + dErr, nameof(defaults));

            lock (Gate)
            {
                if (defaults != null)
                    defaultMap = defaults.Clone();
                else if (map != null && defaultMap == null)
                    defaultMap = map.Clone();
                else if (map == null)
                    defaultMap = null;

                if (activeSession != null)
                {
                    activeSession.Input.SetActionMap(map);
                    pendingMap = null;
                }
                else
                {
                    pendingMap = map?.Clone();
                }
            }
        }

        public static bool TryRebind(
            string actionName,
            int bindingIndex,
            Scripting.Managed.Input.InputBinding newBinding,
            out string error)
        {
            lock (Gate)
            {
                if (activeSession != null)
                    return activeSession.Input.TryRebind(actionName, bindingIndex, newBinding, out error);
                if (pendingMap == null)
                {
                    error = "No active InputActionMap is registered.";
                    return false;
                }
                return pendingMap.TryRebind(actionName, bindingIndex, newBinding, out error);
            }
        }

        public static void SaveActionMap(string path)
        {
            var current = CurrentActionMap
                ?? throw new InvalidOperationException("No active InputActionMap to save.");
            current.Save(path);
        }

        public static bool ResetToDefault()
        {
            lock (Gate)
            {
                if (defaultMap == null) return false;
                var clone = defaultMap.Clone();
                if (activeSession != null)
                {
                    activeSession.Input.SetActionMap(clone);
                    pendingMap = null;
                }
                else
                {
                    pendingMap = clone;
                }
                return true;
            }
        }

        public static void SetGamepadProvider(Scripting.Managed.Input.IGamepadInputProvider provider)
        {
            lock (Gate)
            {
                pendingGamepad = provider;
                if (activeSession != null)
                    activeSession.Input.GamepadProvider = provider;
            }
        }

        internal static void AttachSession(GameSession session)
        {
            if (session == null) return;
            lock (Gate)
            {
                if (ReferenceEquals(activeSession, session)) return;
                activeSession = session;
                if (pendingMap != null)
                {
                    session.Input.SetActionMap(pendingMap);
                    pendingMap = null;
                }
                if (pendingGamepad != null)
                    session.Input.GamepadProvider = pendingGamepad;
            }
        }

        internal static void DetachSession(GameSession session)
        {
            lock (Gate)
            {
                if (session != null && !ReferenceEquals(activeSession, session))
                    return;
                activeSession?.Input.SetActionMap(null);
                activeSession = null;
                pendingMap = null;
                defaultMap = null;
                pendingGamepad = null;
            }
        }
    }
}
