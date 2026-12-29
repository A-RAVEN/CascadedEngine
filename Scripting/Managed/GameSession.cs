using System;
using Scripting.Generated.Bindings.Cawindow;
using Scripting.Generated.Bindings.ImguiDisplay;
using Scripting.Managed.Scene;

namespace Scripting.Managed
{
    internal sealed class GameSession
    {
        private const int DesktopKeyboard = 1; // cawindow::InputSource::Keyboard
        private const int SpaceKey = 32;       // CA_KEY_SPACE
        private readonly GameInput input = new(DesktopKeyboard,
            forwardControl: 'W', backwardControl: 'S', leftControl: 'A', rightControl: 'D', jumpControl: SpaceKey);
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
        private bool dockedInputRouted;

        internal void Render(ScriptRenderBackend backend, IWindow surface, ScriptRenderTarget offscreen,
            SceneViewRect navigation = default)
        {
            Viewport.Executions = Viewport.LastPresentCount = 0;
            var target = offscreen;
            uint renderWidth = 0, renderHeight = 0;
            if (surface != null)
            {
                var (width, height) = surface.GetWindowSize();
                if (width <= 0 || height <= 0)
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
        private unsafe bool WindowAlive => window != null &&
            IWindowBindings.ResolveTargetHandle(owner.NativeSelf.ToPointer(), (ulong)window.Token) != null;
        internal bool HasWindow => window != null;
        internal bool WindowClosing => window != null && (!WindowAlive || window.WindowShouldClose());

        internal GameUpdateContext BeginUpdate(double deltaSeconds)
        {
            if (WindowClosing) input.RouteTo(null, previousTargetAlive: WindowAlive);
            return input.BeginUpdate(deltaSeconds) with
            {
                Modules = modules ?? GameModuleInstances.Empty,
                Simulation = Simulation
            };
        }

        internal IWindow GetPresentationWindow(IWindowSystem windows, IWindow host)
        {
            if (window != null) return WindowClosing ? null : window;
            if (windows == null || host == null) throw new SceneRenderException("场景渲染：宿主没有绑定窗口，取不到场景窗口该用的尺寸");
            var (width, height) = host.GetWindowSize();
            if (width <= 0 || height <= 0) return null;
            window = windows.NewWindow(width, height, "C# 场景窗口", true, true, true, false)
                ?? throw new SceneRenderException("建立游戏窗口失败");
            owner = windows;
            input.RouteTo(window.GetKeyTransitionCount);
            return window;
        }

        internal void CloseWindow()
        {
            if (dockedInputRouted)
            {
                input.RouteTo(null, previousTargetAlive: false);
                dockedInputRouted = false;
            }
            if (window == null) return;
            ReleaseSurfaces();
            bool alive = WindowAlive;
            input.RouteTo(null, previousTargetAlive: alive);
            if (alive) window.CloseWindow();
            window.Dispose();
            window = null;
            owner = null;
        }
    }
}
