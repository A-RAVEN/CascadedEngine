using System;
using Scripting.Generated.Bindings;
using Scripting.Generated.Bindings.Cawindow;

namespace Scripting.Managed
{
    internal sealed class UnreadableProbeException : Exception
    {
        public override string Message => throw new InvalidOperationException("secondary failure");
    }

    public static unsafe partial class Host
    {
        // Only the explicit test driver can create self-test windows or inject failures.
        private static bool WindowProbesEnabled =>
            Environment.GetEnvironmentVariable("CASCADED_CSHARP_WINDOW_PROBE") == "1";

        private static void RunWindowProbes()
        {
            if (s_system == null) return;
            if (!s_engineWindowClosed && WindowProbesEnabled)
            {
                ProbeWindowSize();
                ProbeExceptionMapping();
                ProbeMonitor();
                ProbeTargetDispose();
            }
            RunCallbackProbePhase();
        }

        private static void ResetWindowProbes()
        {
            s_windowProbed = s_exceptionProbed = s_monitorProbed = false;
            s_surfaceWindowProbed = s_targetDisposeProbed = false;
            s_lastCallbackPhase = string.Empty;
            s_callbackProbesRegistered = false;
        }

        private static bool s_windowProbed;
        private static bool s_surfaceWindowProbed;
        private static bool s_exceptionProbed;
        // csharp-render-binding-foundations 任务 1.3 / 3.3：目标释放与释放后调用只探一次
        private static bool s_targetDisposeProbed;

        // ---- 回调探针（本 change 任务 1.2 骨架；4.1–4.3 填实）----
        // 只在 `CASCADED_CSHARP_CALLBACK_PROBE=1` 时启用：`TestCSharpWindowCallbacks` 用它走到
        // "注册 10 类回调 → 引擎侧确定性触发 → 校验参数 / 生命周期 / 异常"这条路；其它用例不注册任何回调。
        private static bool s_callbackProbesRegistered;
        private static string s_lastCallbackPhase = string.Empty;
        private static Action<IWindow, bool> s_focusDelegate;
        private static IWindow s_savedBorrowWindow;
        private static int s_reentrancyCode = -1;
        private static int s_cbScrollGood;
        private static int s_cbFocus;
        private static int s_cbFocusNew;
        private static int s_cbCursorEnter;
        private static int s_cbCursorPos;
        private static int s_cbMouseButton;
        private static int s_cbScroll;
        private static int s_cbWindowClose;
        private static int s_cbWindowPos;
        private static int s_cbWindowSize;
        private static int s_cbKey;
        private static int s_cbChar;

        // ---- GetMonitor 两侧对拍（本 change 任务 3.2）----
        // 每个绑定周期只读一次：负数与不小于数量的编号必须抛 1006，有效编号的每个字段都要与 C++ 侧一致。
        private static bool s_monitorProbed;

        private static bool CallbackProbesEnabled =>
            Environment.GetEnvironmentVariable("CASCADED_CSHARP_CALLBACK_PROBE") == "1";

        private static string SelfTestMode =>
            Environment.GetEnvironmentVariable("CASCADED_CSHARP_SELFTEST") ?? string.Empty;

        /// <summary>
        /// 绑定到 IWindowSystem 表面对象之后注册 10 类回调（本 change 任务 4.1）。
        /// 公开 setter 都是 `void SetX(Action<...>)`：注册号 / 函数指针 / 用户令牌只在生成物 internal 层。
        /// </summary>
        private static void ProbeCallbacks()
        {
            if (!CallbackProbesEnabled || s_system == null || s_callbackProbesRegistered)
            {
                return;
            }
            s_callbackProbesRegistered = true;
            // 焦点回调会被替换，重绑时注册的必须是**当前那一个**（否则重绑后的行为会退回到旧委托）。
            if (s_focusDelegate == null)
            {
                s_focusDelegate = (window, value) =>
                {
                    ++s_cbFocus;
                    LogCallback("SetWindowFocusCallback", window, value ? 1 : 0);
                    ValidateCallbackWindow(window);
                };
            }
            s_system.SetWindowFocusCallback(s_focusDelegate);
            s_system.SetCursorEnterCallback((window, value) =>
            {
                ++s_cbCursorEnter;
                LogCallback("SetCursorEnterCallback", window, value ? 1 : 0);
                ValidateCallbackWindow(window);
            });
            s_system.SetCursorPosCallback((window, x, y) =>
            {
                ++s_cbCursorPos;
                LogCallback("SetCursorPosCallback", window, x, y);
                ValidateCallbackWindow(window);
            });
            s_system.SetMouseButtonCallback((window, button, action, mods) =>
            {
                ++s_cbMouseButton;
                LogCallback("SetMouseButtonCallback", window, button, action, mods);
                ValidateCallbackWindow(window);
            });
            s_system.SetScrollCallback((window, x, y) =>
            {
                ++s_cbScroll;
                LogCallback("SetScrollCallback", window, x, y);
                ValidateCallbackWindow(window);
            });
            s_system.SetWindowCloseCallback((window) =>
            {
                ++s_cbWindowClose;
                LogCallback("SetWindowCloseCallback", window);
                ValidateCallbackWindow(window);
            });
            s_system.SetWindowPosCallback((window, x, y) =>
            {
                ++s_cbWindowPos;
                LogCallback("SetWindowPosCallback", window, x, y);
                ValidateCallbackWindow(window);
            });
            s_system.SetWindowSizeCallback((window, x, y) =>
            {
                ++s_cbWindowSize;
                LogCallback("SetWindowSizeCallback", window, x, y);
                ValidateCallbackWindow(window);
            });
            s_system.SetKeyCallback((window, key, scanCode, action, mods) =>
            {
                ++s_cbKey;
                LogCallback("SetKeyCallback", window, key, scanCode, action, mods);
                ValidateCallbackWindow(window);
            });
            s_system.SetCharCallback((window, codepoint) =>
            {
                ++s_cbChar;
                LogCallback("SetCharCallback", window, codepoint);
                ValidateCallbackWindow(window);
            });
            if (IWindowSystemCallbackSlot.LiveKeepAliveCount != 10)
            {
                s_lastError = $"注册 10 类回调之后保活项是 {IWindowSystemCallbackSlot.LiveKeepAliveCount}，期望 10";
            }
            LogLine($"[托管侧 回调] 已注册 10 类，保活项 {IWindowSystemCallbackSlot.LiveKeepAliveCount}");
        }

        private static string PointerText(IWindow window)
        {
            return window == null ? "0x0" : "0x" + ((long)window.NativeSelf).ToString("x");
        }

        private static void LogCallback(string name, IWindow window, params object[] values)
        {
            LogLine($"[托管侧回调] {name} window={PointerText(window)} args=({string.Join(",", values)})");
        }

        /// <summary>回调里的窗口必须是真实的 `IWindow` 表面对象（尺寸 / 名字都与夹具一致），不是空壳。</summary>
        private static void ValidateCallbackWindow(IWindow window)
        {
            if (window == null)
            {
                s_lastError = "回调收到的窗口是 null";
                return;
            }
            var (width, height) = window.GetWindowSize();
            if (width != CallbackProbe.WindowWidth || height != CallbackProbe.WindowHeight)
            {
                s_lastError = $"回调窗口尺寸读到 {width} x {height}，期望 {CallbackProbe.WindowWidth} x {CallbackProbe.WindowHeight}";
            }
        }

        private static IWindowSystem errorSurface;
        private static int errorCallbacks, errorBaseline;
        private static bool reentrantDisposeBlocked, nestedErrorCaught;
        private static string ErrorText(int sequence) => $"回调{sequence}-" + new string('查', 139) + $"-末尾{sequence}";

        private static void CheckCallbackDelivery(string phase)
        {
            if (phase == "delivery-start")
            {
                // A second lease owns these registrations; the original surface still owns focus.
                errorBaseline = IWindowSystemCallbackSlot.LiveKeepAliveCount;
                errorSurface = new IWindowSystem(new IWindowSystemLease { Self = s_system.NativeSelf.ToPointer() });
                if (errorBaseline != 9 || s_cbScrollGood != 1) throw new InvalidOperationException("Missing recovered scroll");
                using var prior = new IWindowSystem(new IWindowSystemLease { Self = s_system.NativeSelf.ToPointer() });
                prior.SetCharCallback((_, _) => { });
                errorSurface.SetCharCallback(null);
                if (IWindowSystemCallbackSlot.LiveKeepAliveCount != errorBaseline - 1)
                    throw new InvalidOperationException("Cross-lease clear leaked");
                prior.SetCharCallback((_, _) => { });
                errorSurface.SetCharCallback((_, _) =>
                {
                    Expect(() => s_system.GetWindowCount(), 7, 7);
                    nestedErrorCaught = true;
                });
                errorSurface.SetScrollCallback((_, _, _) =>
                {
                    if (++errorCallbacks == 1)
                    {
                        try { errorSurface.Dispose(); }
                        catch (IWindowSystemException error) when (error.Code == 1004) { reentrantDisposeBlocked = true; }
                    }
                    throw new InvalidOperationException(ErrorText(errorCallbacks));
                });
                if (IWindowSystemCallbackSlot.LiveKeepAliveCount != errorBaseline)
                    throw new InvalidOperationException("Replacing a callback retained the previous owner");
                return;
            }

            void Expect(Action operation, int first, int last)
            {
                try { operation(); }
                catch (IWindowSystemException error) when (error.Code == 1003)
                {
                    int start = 0;
                    for (int i = first; i <= last; ++i)
                    {
                        string text = ErrorText(i);
                        int index = error.Message.IndexOf(text, start, StringComparison.Ordinal);
                        if (index < 0) throw new InvalidOperationException($"Lost error {i} at {phase}", error);
                        start = index + text.Length;
                    }
                    if (last != errorCallbacks || !reentrantDisposeBlocked)
                        throw new InvalidOperationException($"Unexpected callbacks or reentrant disposal at {phase}");
                    LogLine($"[delivery] {phase} errors={first}..{last} code={error.Code} chars={error.Message.Length}");
                    return;
                }
                throw new InvalidOperationException("Missing callback failure at " + phase);
            }
            switch (phase)
            {
                case "delivery-rejected":
                    void Reject(Action operation)
                    {
                        try { operation(); }
                        catch (IWindowSystemException ex) when (ex.Code == 1003 && ex.Message.Contains("C++")) { return; }
                        throw new InvalidOperationException("Missing setter failure");
                    }
                    Reject(() => s_system.SetScrollCallback((_, _, _) => { }));
                    Reject(() => s_system.SetScrollCallback(null));
                    LogLine("[setter] install and clear rejected");
                    break;
                case "delivery-query":
                    Expect(() => s_system.GetWindowCount(), 1, 1);
                    break;
                case "delivery-register":
                    Expect(() => errorSurface.SetScrollCallback((_, _, _) => { }), 2, 2);
                    break;
                case "delivery-clear":
                    Expect(() => errorSurface.SetScrollCallback(null), 3, 3);
                    break;
                case "delivery-create":
                    Expect(() => errorSurface.NewWindow(172, 131, "unexpected", false, false, false, false), 4, 4);
                    break;
                case "delivery-pump":
                    errorSurface.UpdateSystem(); // the native fixture raises two events inside this call
                    Expect(() => s_system.GetMonitorCount(), 5, 6);
                    break;
                case "delivery-nested":
                    errorSurface.UpdateSystem();
                    if (!nestedErrorCaught) throw new InvalidOperationException("Nested error was not delivered");
                    break;
                case "delivery-text":
                {
                    const string embedded = "前\0后\u001b0中\u001b1末\0尾";
                    int calls = 0;
                    s_system.SetScrollCallback((_, _, _) =>
                    {
                        ++calls;
                        if (calls == 1) throw new InvalidOperationException(embedded);
                        if (calls == 2) throw new UnreadableProbeException();
                        throw new InvalidOperationException(ErrorText(calls));
                    });
                    s_system.UpdateSystem();
                    string expected = "InvalidOperationException: " + embedded +
                        "\nUnreadableProbeException: exception message unavailable\nInvalidOperationException: " +
                        ErrorText(3) + "（错误码 1003）";
                    bool exact = false;
                    try { s_system.GetMonitorCount(); }
                    catch (IWindowSystemException ex) when (ex.Code == 1003) { exact = ex.Message == expected; }
                    if (calls != 3 || !exact || s_system.GetWindowCount() <= 0)
                        throw new InvalidOperationException("Callback diagnostic transport or recovery failed");
                    s_system.SetScrollCallback(null);
                    LogLine("[callback-text] embedded NUL, escape, throwing Message and next call verified");
                    break;
                }
                case "delivery-dispose":
                    Expect(() => errorSurface.Dispose(), 8, 8);
                    if (!errorSurface.Disposed || IWindowSystemCallbackSlot.LiveKeepAliveCount != errorBaseline - 2)
                        throw new InvalidOperationException("Dispose lost cleanup on error");
                    errorSurface.Dispose();
                    errorSurface = null;
                    break;
                default: throw new InvalidOperationException("Unknown delivery phase " + phase);
            }
            if (s_system.GetWindowCount() <= 0 ||
                IWindowSystemCallbackSlot.LiveKeepAliveCount != errorBaseline - (errorSurface == null ? 2 : 0))
                throw new InvalidOperationException("Callback recovery failed at " + phase);
        }

        /// <summary>
        /// 回调生命周期探针的阶段机（本 change 任务 4.1）：`TestCSharpWindowCallbacks` 在两次 Tick 之间
        /// 改环境变量 `CASCADED_CSHARP_CALLBACK_PHASE`，这里按阶段执行替换 / 置空 / 重绑后的断言。
        /// </summary>
        private static void RunCallbackProbePhase()
        {
            if (!CallbackProbesEnabled || s_system == null)
            {
                return;
            }
            string phase = Environment.GetEnvironmentVariable("CASCADED_CSHARP_CALLBACK_PHASE") ?? string.Empty;
            if (phase == s_lastCallbackPhase)
            {
                return;
            }
            s_lastCallbackPhase = phase;
            if (phase.StartsWith("delivery-", StringComparison.Ordinal)) CheckCallbackDelivery(phase);
            else if (phase == "pending-shutdown")
                s_system.SetScrollCallback((_, _, _) => throw new InvalidOperationException(ErrorText(9)));
            else if (phase == "verify-all")
            {
                if (s_cbFocus != 1 || s_cbCursorEnter != 1 || s_cbCursorPos != 1 || s_cbMouseButton != 1 ||
                    s_cbScroll != 1 || s_cbWindowClose != 1 || s_cbWindowPos != 1 || s_cbWindowSize != 1 ||
                    s_cbKey != 1 || s_cbChar != 1)
                {
                    s_lastError = $"10 类回调的调用次数不符：focus={s_cbFocus} enter={s_cbCursorEnter} pos={s_cbCursorPos} " +
                                  $"mouse={s_cbMouseButton} scroll={s_cbScroll} close={s_cbWindowClose} " +
                                  $"winpos={s_cbWindowPos} winsize={s_cbWindowSize} key={s_cbKey} char={s_cbChar}";
                    return;
                }
                LogLine("[托管侧 回调] 10 类各执行 1 次");
                // 替换焦点回调：先装新的、再注销旧的（design D2）
                s_focusDelegate = (window, value) =>
                {
                    ++s_cbFocusNew;
                    // 任务 4.2：保存回调里收到的窗口对象，回调返回后在 verify-replace 里再调用它
                    s_savedBorrowWindow = window;
                    // 任务 4.3：回调执行期间替换同一个注册必须失败（1004），而不许静默销毁正在执行的回调
                    try
                    {
                        s_system.SetWindowFocusCallback((ignoredWindow, ignoredValue) => { });
                        s_reentrancyCode = 0;
                    }
                    catch (IWindowSystemException ex)
                    {
                        s_reentrancyCode = ex.Code;
                    }
                    LogCallback("SetWindowFocusCallback", window, value ? 1 : 0);
                    ValidateCallbackWindow(window);
                };
                s_system.SetWindowFocusCallback(s_focusDelegate);
                if (IWindowSystemCallbackSlot.LiveKeepAliveCount != 10)
                {
                    s_lastError = $"替换回调之后保活项是 {IWindowSystemCallbackSlot.LiveKeepAliveCount}，期望 10";
                }
                // 置空光标进入回调
                s_system.SetCursorEnterCallback(null);
                if (IWindowSystemCallbackSlot.LiveKeepAliveCount != 9)
                {
                    s_lastError = $"置空回调之后保活项是 {IWindowSystemCallbackSlot.LiveKeepAliveCount}，期望 9";
                }
            }
            else if (phase == "verify-replace")
            {
                if (s_cbFocus != 1 || s_cbFocusNew != 1 || s_cbCursorEnter != 1)
                {
                    s_lastError = $"替换/置空之后调用次数不符：旧 focus={s_cbFocus} 新 focus={s_cbFocusNew} enter={s_cbCursorEnter}";
                }
                LogLine("[托管侧 回调] 替换后只有新委托执行、置空后旧委托不执行");
                // 任务 4.2：回调返回后，保存下来的窗口对象再调用任意方法必须抛明确的失效异常（1001）。
                if (s_savedBorrowWindow == null)
                {
                    s_lastError = "回调里没有保存到窗口对象（4.2 的借用失效用例没有素材）";
                }
                else
                {
                    try
                    {
                        var (width, height) = s_savedBorrowWindow.GetWindowSize();
                        s_lastError = $"保存的借用窗口在回调外仍能调用（读到 {width} x {height}，期望抛 1001）";
                    }
                    catch (IWindowException ex)
                    {
                        if (ex.Code != 1001)
                        {
                            s_lastError = $"借用窗口失效的错误码是 {ex.Code}，期望 1001";
                        }
                        else
                        {
                            LogLine("[托管侧 回调] 保存的借用窗口在回调外抛 IWindowException(1001)");
                        }
                    }
                    s_savedBorrowWindow = null;
                }
                // 任务 4.3：回调内替换自身的错误码必须是 1004（生成桥用活动标记挡下，不销毁正在执行的回调）
                if (s_reentrancyCode != 1004)
                {
                    s_lastError = $"回调内替换自身没有拿到 1004（实际 {s_reentrancyCode}）";
                }
                else
                {
                    LogLine("[托管侧 回调] 重入替换被挡下：IWindowSystemException(1004)");
                }
                // 任务 4.3：注册一个抛异常的滚动回调；下一次 UpdateSystem 必须上报 1003 且保留原文
                s_system.SetScrollCallback((window, x, y) =>
                {
                    ++s_cbScroll;
                    LogCallback("SetScrollCallback", window, x, y);
                    throw new InvalidOperationException(CallbackProbe.ThrowingExceptionText);
                });
            }
            else if (phase == "verify-exception")
            {
                try
                {
                    s_system.UpdateSystem();
                    s_lastError = "回调抛异常之后 UpdateSystem 没有抛出";
                }
                catch (IWindowSystemException ex)
                {
                    if (ex.Code != 1003)
                    {
                        s_lastError = $"回调异常上报的错误码是 {ex.Code}，期望 1003";
                    }
                    else if (!ex.Message.Contains(CallbackProbe.ThrowingExceptionText))
                    {
                        s_lastError = $"回调异常上报时丢了原始文本：{ex.Message}";
                    }
                    else
                    {
                        LogLine("[托管侧 回调] 回调异常在下一次 UpdateSystem 上报：Code=1003，原始文本保留");
                    }
                }
                // 错误槽已经取走：紧接着的一次 UpdateSystem 不许再抛
                s_system.UpdateSystem();
                // 异常之后正常回调仍能执行：重新注册一个不抛的滚动回调
                s_system.SetScrollCallback((window, x, y) =>
                {
                    ++s_cbScrollGood;
                    LogCallback("SetScrollCallback", window, x, y);
                    ValidateCallbackWindow(window);
                });
                LogLine("[托管侧 回调] 异常上报之后的下一次调用正常，正常回调已重新注册");
            }
            else if (phase == "verify-thread")
            {
                try
                {
                    s_system.UpdateSystem();
                    s_lastError = "跨线程回调之后 UpdateSystem 没有抛出";
                }
                catch (IWindowSystemException ex)
                {
                    if (ex.Code != 1005)
                    {
                        s_lastError = $"跨线程回调的错误码是 {ex.Code}，期望 1005";
                    }
                    else
                    {
                        LogLine("[托管侧 回调] 跨线程回调被拒绝：IWindowSystemException(1005)");
                    }
                }
                s_system.UpdateSystem();
                LogLine("[托管侧 回调] 跨线程错误上报之后的下一次调用正常");
            }
            else if (phase == "verify-rebind")
            {
                if (IWindowSystemCallbackSlot.LiveKeepAliveCount != 10)
                {
                    s_lastError = $"重绑之后保活项是 {IWindowSystemCallbackSlot.LiveKeepAliveCount}，期望 10";
                }
                LogLine("[托管侧 回调] 重绑完成：新表面对象注册了 10 类（旧对象的保活项已释放）");
            }
            else if (phase == "verify-rebind-done")
            {
                if (s_cbFocus != 1 || s_cbFocusNew != 2)
                {
                    s_lastError = $"重绑之后调用次数不符：旧 focus={s_cbFocus} 新 focus={s_cbFocusNew}（期望 1 / 2）";
                }
                if (IWindowSystemCallbackSlot.LiveKeepAliveCount != 10)
                {
                    s_lastError = $"重绑之后保活项是 {IWindowSystemCallbackSlot.LiveKeepAliveCount}，期望 10";
                }
                LogLine("[托管侧 回调] 重绑后旧窗口系统不再收到事件、新表面对象收到事件");
            }
        }

        /// <summary>
        /// 目标释放与释放后调用（csharp-render-binding-foundations 任务 1.3 / 3.3）。
        ///
        /// 用脚本建出来的那个窗口（`IWindowSystem.NewWindow` 的**弱返回句柄** → `IWindow` 目标表面对象）：
        /// 解析与释放都必须走目标接口入口。`Dispose` 只释放目标句柄、不关窗（窗口计数不变）；
        /// 释放后再次调用 MUST 抛 `ObjectDisposedException`，且不得进入原生 thunk。
        /// </summary>
        private static void ProbeTargetDispose()
        {
            if (s_targetDisposeProbed || s_system == null)
            {
                return;
            }
            s_targetDisposeProbed = true;
            // The dispose probe can create a temporary window when no script window exists.
            if (EditorHostBridge.IsEditorEnabled || GalleryWindow) return;
            int ownerCountBefore = s_system.GetWindowCount();
            IWindow borrowed = UserScript.LastCreated;
            if (borrowed == null || borrowed.Disposed)
            {
                // 脚本窗口的租约已经被上一份绑定释放过：另建一个临时窗口，读完尺寸就关掉、释放租约，
                // 再 UpdateSystem 把它回收 —— 全程结束后窗口计数必须回到原值。
                try
                {
                    borrowed = s_system.NewWindow(120, 80, "目标释放探针", false, false, false, false);
                    borrowed.GetWindowSize();
                    borrowed.CloseWindow();
                    borrowed.Dispose();
                    s_system.UpdateSystem();
                }
                catch (Exception ex)
                {
                    s_lastError = "目标表面获取/释放失败：" + ex.GetType().Name + ": " + ex.Message;
                    LogLine("[托管侧 目标释放] " + s_lastError);
                    return;
                }
            }
            else
            {
                borrowed.GetWindowSize();
                try
                {
                    borrowed.Dispose();
                }
                catch (Exception ex)
                {
                    // 把合法释放错接成发行者入口时，这里会真的抛 `<接口>Exception`（1001）——
                    // 那正是本任务要证明"Dispose 检查错误通道"的失败路径。
                    s_lastError = "目标表面 Dispose 报错：" + ex.GetType().Name + ": " + ex.Message;
                    LogLine("[托管侧 目标释放] " + s_lastError);
                    return;
                }
            }
            bool disposedThrew = false;
            try
            {
                borrowed.GetWindowSize();
            }
            catch (ObjectDisposedException)
            {
                disposedThrew = true;
            }
            catch (Exception ex)
            {
                s_lastError = "释放后调用抛了 " + ex.GetType().Name + "，期望 ObjectDisposedException：" + ex.Message;
                LogLine("[托管侧 目标释放] " + s_lastError);
                return;
            }
            int ownerCount = s_system.GetWindowCount();
            if (!disposedThrew)
            {
                s_lastError = "目标表面 Dispose 之后再次调用没有抛 ObjectDisposedException";
                LogLine("[托管侧 目标释放] " + s_lastError);
                return;
            }
            LogLine($"[托管侧 目标释放] disposed=ObjectDisposedException borrowedCount={ownerCountBefore} ownerCount={ownerCount}");
        }

        /// <summary>
        /// 异常映射（任务 5.8）：造一次失败 → 表面 MUST 抛 `<接口>Exception` 且 `Code` 等于码表里的值；
        /// 紧接着一次必成功的调用 MUST NOT 抛（每个入口先清错误码，D11）。
        /// 触发手段用表里的 `ReleaseHandle` 槽：拿一个从没发出去的句柄去释放，它按码表写 1001。
        /// </summary>
        private static void ProbeExceptionMapping()
        {
            if (!s_windowProbed || s_exceptionProbed)
            {
                return;
            }
            s_exceptionProbed = true;
            IWindowBindings.ReleaseHandle(s_boundWindowInstance, 0xDEADBEEFUL);
            try
            {
                IWindowBindings.ThrowIfFailed(s_boundWindowInstance);
                s_lastError = "一次失败调用之后，表面没有抛异常";
            }
            catch (IWindowException ex)
            {
                LogLine($"[托管侧] 异常码读数：{ex.GetType().Name} 的 Code = {ex.Code}（码表里 1001 = 句柄不可用）");
                if (ex.Code != 1001)
                {
                    s_lastError = $"抛出的异常码是 {ex.Code}，码表里应当是 1001";
                }
            }
            // 反向用例：上一次失败之后紧接着一次成功调用 —— 错误码按 self 清零，这里 MUST NOT 抛
            var (width, height) = s_window.GetWindowSize();
            LogLine($"[托管侧] 失败之后紧接着成功调用：{width} x {height}（没有抛）");
        }

        /// <summary>
        /// GetMonitor 两侧对拍（本 change 任务 3.2）：读 0 号显示器并把两个矩形与 DPI 打成固定格式，
        /// 由 `Tools/check_window_system_bindings.py` 与 C++ 侧同一行逐字段比对；随后用 -1 与
        /// `GetMonitorCount()` 两次调用，断言绑定层在进原生 clamp 之前就抛 `IWindowSystemException`
        /// 且错误码是 1006。
        ///
        /// 自检开关（只在 Debug 生效，见 CSharpHost/README.md）：
        ///   `CASCADED_CSHARP_SELFTEST=monitor-mismatch`     打印时把 m_MonitorRect.width 加 1，
        ///                                                    用来证明脚本真的会报字段错配；
        ///   `CASCADED_CSHARP_SELFTEST=monitor-skip-invalid` 跳过两次无效编号调用，用来证明脚本
        ///                                                    真的会因"放过无效编号"变红。
        /// </summary>
        private static void ProbeMonitor()
        {
            if (s_system == null || s_monitorProbed)
            {
                return;
            }
            s_monitorProbed = true;
            int count = s_system.GetMonitorCount();
            LogLine($"[托管侧 GetMonitor] count={count}");
            if (count > 0)
            {
                MonitorInfo info = s_system.GetMonitor(0);
                float loggedWidth = info.m_MonitorRect.width;
                if (SelfTestMode == "monitor-mismatch")
                {
                    loggedWidth += 1.0f;
                }
                LogLine($"[托管侧 GetMonitor] probe=1 id=0 rect=({info.m_MonitorRect.x},{info.m_MonitorRect.y},{loggedWidth},{info.m_MonitorRect.height}) work=({info.m_WorkAreaRect.x},{info.m_WorkAreaRect.y},{info.m_WorkAreaRect.width},{info.m_WorkAreaRect.height}) dpi={info.m_DPIScale}");
            }
            if (SelfTestMode == "monitor-skip-invalid")
            {
                LogLine("[托管侧 无效显示器] 自检开关 monitor-skip-invalid：跳过两次无效编号调用");
                return;
            }
            int[] invalidIndexes = new int[] { -1, count };
            for (int index = 0; index < invalidIndexes.Length; ++index)
            {
                int invalid = invalidIndexes[index];
                try
                {
                    s_system.GetMonitor(invalid);
                    s_lastError = $"无效显示器编号 {invalid} 没有抛异常（原生 clamp 把它改成了另一个显示器）";
                    LogLine("[托管侧 无效显示器] " + s_lastError);
                }
                catch (IWindowSystemException ex)
                {
                    LogLine($"[托管侧 无效显示器] id={invalid} code={ex.Code}");
                    if (ex.Code != 1006)
                    {
                        s_lastError = $"无效显示器编号 {invalid} 的错误码是 {ex.Code}，期望 1006";
                    }
                }
            }
        }

        private static void ProbeWindowSize()
        {
            if (s_windowProbed || s_window == null)
            {
                return;
            }
            s_windowProbed = true;

            // 读数全走表面（任务 5.5）：出参 → 元组（矩阵第 2 行）、`int` 仍是 `int`
            var (width, height) = s_window.GetWindowSize();
            LogLine($"[托管侧] 窗口尺寸 = {width} x {height}");

            int windowCount = s_system != null ? s_system.GetWindowCount() : -1;
            LogLine($"[托管侧] IWindowSystem::GetWindowCount = {windowCount}");
            if (windowCount <= 0)
            {
                s_lastError = $"IWindowSystem::GetWindowCount 回值 {windowCount}，期望至少 1（引擎侧已建窗）";
            }
        }

        /// <summary>
        /// 表面建的窗口走一整圈（任务 5.5）：`NewWindow`（弱引用 → 表面对象）→ 读尺寸 → 关窗 → `Dispose`。
        /// 引擎侧在第三次 Tick 之前把自己的窗口收掉，所以这一圈不会打乱前面那三读数。
        /// </summary>
        private static void ProbeSurfaceWindow()
        {
            if (!s_windowProbed || s_surfaceWindowProbed || s_system == null)
            {
                // `s_system == null`：引擎只登记了编号 1（半绑定态）。这一帧没有表面可用，
                // 直接跳过，不许在这里吃空引用异常（任务 2.2 ④）。
                return;
            }
            s_surfaceWindowProbed = true;
            IWindow created = s_system.NewWindow(320, 240, "托管侧建的窗口", true, true, true, false);
            var (width, height) = created.GetWindowSize();
            LogLine($"[托管侧] 表面建窗读数 = {width} x {height}（期望 320 x 240）");
            if (width != 320 || height != 240)
            {
                s_lastError = $"表面建的窗口尺寸读到 {width} x {height}，期望 320 x 240";
            }
            created.CloseWindow();
            created.Dispose();
        }
    }
}
