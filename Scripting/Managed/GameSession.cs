using Scripting.Generated.Bindings.Cawindow;
using Scripting.Managed.Scene;

namespace Scripting.Managed
{
    internal sealed class GameSession
    {
        private const int DesktopKeyboard = 1; // cawindow::InputSource::Keyboard
        private readonly GameInput input = new(DesktopKeyboard, forwardControl: 'W');
        private IWindow window;
        private IWindowSystem owner;
        // NewWindow returns a weak handle. The native event pump can collect a
        // closed window before the next managed update observes its close flag.
        private unsafe bool WindowAlive => window != null &&
            IWindowBindings.ResolveTargetHandle(owner.NativeSelf.ToPointer(), (ulong)window.Token) != null;
        internal bool WindowClosing => window != null && (!WindowAlive || window.WindowShouldClose());

        internal GameUpdateContext BeginUpdate(double deltaSeconds)
        {
            if (WindowClosing) input.RouteTo(null, previousTargetAlive: WindowAlive);
            return input.BeginUpdate(deltaSeconds);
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
            if (window == null) return;
            bool alive = WindowAlive;
            input.RouteTo(null, previousTargetAlive: alive);
            if (alive) window.CloseWindow();
            window.Dispose();
            window = null;
            owner = null;
        }
    }
}
