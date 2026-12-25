using System;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Scripting.Generated.Bindings;
using Scripting.Generated.Bindings.Cawindow;
using Scripting.Generated.Bindings.CsScript;
using Scripting.Generated.Bindings.ResourceManagement;
using Scripting.Generated.Bindings.GraphicsBackend;
using Scripting.Generated.Bindings.CaBindFixture;
using Scripting.Generated.Bindings.Shadercompilerslang;
// csharp-scene-foundation 2.3：场景框架在子命名空间 Scripting.Managed.Scene 里；本文件命名空间是
// Scripting.Managed，裸写 `Scene` 会解析成那个子命名空间，所以按别名引命名空间。
using SceneNS = Scripting.Managed.Scene;

namespace Scripting.Managed
{
    /// <summary>
    /// 托管侧手写壳：被引擎调用的入口、ABI 自检、异常→错误码的唯一关口。
    /// 所有入口都是 [UnmanagedCallersOnly] 静态方法，且都被 try/catch 包住 ——
    /// 托管异常穿过 C ABI 边界是未定义行为。
    /// </summary>
    public static unsafe class Host
    {
        [UnmanagedCallersOnly]
        public static int InstallScriptTasksV2(IntPtr context, IntPtr post, nint manager, nint api, nint create, nint destroy)
            => InstallTasks(context, post, manager, api, create, destroy, 0);

        [UnmanagedCallersOnly]
        public static int InstallScriptTasksV3(IntPtr context, IntPtr post, nint manager, nint api, nint create, nint destroy, nint main)
            => main == 0 ? -1 : InstallTasks(context, post, manager, api, create, destroy, main);

        private static int InstallTasks(nint context, nint post, nint manager, nint api, nint create, nint destroy, nint main)
        {
            try
            {
                int result = ScriptTaskBridge.Install(context, post, main);
                if (result != 0) return result;
                NativeWorkers.Install(manager, api, create, destroy);
                SceneNS.SceneRuntime.StartTasks();
                return 0;
            }
            catch (Exception ex)
            {
                s_lastError = ex.Message;
                return -1;
            }
        }
        // ABI 版本 / 函数表大小 / 表版本 / 七个接口编号全部来自生成物（render-interface-merge：
        // 两侧同一次生成；手写 EngineApi.cs 与三个手写常量已退役）。

        private static EngineApiMirror* s_api;
        private static GameSession s_gameSession = new();
        private static int s_tickCount;
        private static int s_lastEcho;
        private static string s_lastError = string.Empty;

        // 错误码（引擎侧按同一张表解释）
        private const int Ok = 0;
        private const int ErrAbiVersion = 1;
        private const int ErrAbiSize = 2;
        private const int ErrAbiNull = 3;
        private const int ErrException = 4;
        private const int ErrLayout = 5;
        private const int ErrBindingFingerprint = 7;

        [StructLayout(LayoutKind.Sequential)]
        private struct FingerprintEntry
        {
            public IntPtr Name;
            public ulong Value;
        }

        // The v13 diagnostic block contains data only, never callable entries.
        private static string FirstBindingDifference(EngineApiMirror* api)
        {
            if (api->BindingFingerprint == 0 || api->FingerprintEntries == 0 ||
                api->FingerprintCount == 0 || api->FingerprintCount > 4096)
                return string.Empty;
            var entries = (FingerprintEntry*)api->FingerprintEntries;
            var expected = BindingFingerprints.Entries;
            int count = (int)api->FingerprintCount;
            for (int i = 0; i < Math.Max(count, expected.Length); ++i)
            {
                string name = i < count ? Marshal.PtrToStringUTF8(entries[i].Name) : null;
                ulong actual = i < count ? entries[i].Value : 0;
                if (i >= expected.Length || expected[i].Name != name)
                {
                    if (i >= expected.Length || (name != null && string.CompareOrdinal(name, expected[i].Name) < 0))
                        return $"，接口 {name} 引擎 0x{actual:X16}，托管侧不存在";
                    return $"，接口 {expected[i].Name} 引擎不存在，托管侧期望 0x{expected[i].Value:X16}";
                }
                if (actual != expected[i].Value)
                    return $"，接口 {name} 引擎 0x{actual:X16}，托管侧期望 0x{expected[i].Value:X16}";
            }
            return string.Empty;
        }

        // unified-content-resource-model 1.2（design D7）：缺游戏程序集 / 游戏程序集里没有 IGameScript 实现。
        // 与缺 Scripting.Managed 同口径 —— 引擎侧据非零码以退出码 3 失败，并在日志里点名缺失的文件。
        private const int ErrGameAssembly = GameAssembly.ErrorCode;

        [UnmanagedCallersOnly]
        public static int Boot(IntPtr apiPointer)
        {
            try
            {
                if (apiPointer == IntPtr.Zero)
                {
                    s_lastError = "引擎传进来的函数表指针是空的";
                    return ErrAbiNull;
                }

                var api = (EngineApiMirror*)apiPointer;

                // Only read the common prefix until version and size match.
                // CSharpHost obtains failures via LastError, without using this table.
                if (api->AbiVersion != EngineApiBindings.AbiVersion)
                {
                    s_lastError = $"ABI 版本不符：引擎 {api->AbiVersion}，托管侧期望 {EngineApiBindings.AbiVersion}";
                    return ErrAbiVersion;
                }

                uint expectedSize = (uint)sizeof(EngineApiMirror);
                if (expectedSize != EngineApiBindings.Size)
                {
                    s_lastError = $"生成物自相矛盾：EngineApiMirror 是 {expectedSize} 字节，" +
                                  $"EngineApiBindings.Size = {EngineApiBindings.Size}";
                    return ErrAbiSize;
                }
                if (api->Size != expectedSize)
                {
                    s_lastError = $"函数表大小不符：引擎 {api->Size} 字节，托管侧 {expectedSize} 字节";
                    return ErrAbiSize;
                }

                if (api->BindingFingerprint == 0 || api->BindingFingerprint != BindingFingerprints.Expected)
                {
                    s_lastError = $"EngineApi 绑定指纹不符：引擎 0x{api->BindingFingerprint:X16}，" +
                                  $"托管侧期望 0x{BindingFingerprints.Expected:X16}" + FirstBindingDifference(api);
                    return ErrBindingFingerprint;
                }

                if (api->Log == null || api->Echo == null || api->GetInterfaceApi == null)
                {
                    s_lastError = "函数表里有空指针（Log / Echo 至少有一个是空的）";
                    return ErrAbiNull;
                }

                if (!VerifyBindingLayouts(api))
                {
                    LogVia(api, s_lastError);
                    return ErrLayout;
                }

                // 公开值内容与真实 CLR 布局（csharp-render-binding-foundations 任务 1.3）：
                // 枚举实际值 / 底层类型 / [Flags]、记录字段顺序与 Marshal.SizeOf / Marshal.OffsetOf
                // 都在这里读，不靠生成器写出的两组常量自我印证。
                string valueError = SurfaceSignatureCheck.VerifyValueTypes();
                if (valueError != null)
                {
                    s_lastError = valueError;
                    LogVia(api, s_lastError);
                    return ErrLayout;
                }

                if (!BindProfiler(api))
                {
                    LogVia(api, s_lastError);
                    return ErrLayout;
                }

                s_api = api;
                s_lastError = string.Empty;

                LogLine($"托管侧已启动：ABI 版本 {api->AbiVersion}、函数表 {api->Size} 字节");
                LogLine($"托管侧看到的 get_interface_api 地址 = {((long)api->GetInterfaceApi):X}");
                // unified-content-resource-model 1.2（design D1 / D7）：ABI / 布局自检通过之后按**绝对 exe
                // 目录路径**加载游戏程序集（GameScripts.dll）。缺它必须显式失败：错误码 6 + 日志点名文件，
                // MUST NOT 静默按「引擎照跑、没有游戏层」继续（同缺 Scripting.Managed 的口径）。
                if (!GameAssembly.Load(out string gameAssemblyError))
                {
                    s_lastError = gameAssemblyError;
                    LogLine("[游戏] " + gameAssemblyError);
                    Profiler.Unbind();
                    return ErrGameAssembly;
                }
                s_lastEcho = api->Echo(42);
                LogLine($"回调引擎 Echo(42) 得到 {s_lastEcho}");
                return Ok;
            }
            catch (Exception ex)
            {
                Profiler.Unbind();
                s_lastError = "Boot 抛异常：" + ex.GetType().Name + ": " + ex.Message;
                return ErrException;
            }
        }

        private static bool BindProfiler(EngineApiMirror* api)
        {
            const uint id = EngineApiBindings.CsScript__ProfilerApiInterfaceId;
            const uint expectedSize = IProfilerApiBindings.IProfilerApiApi_v2_Size;
            uint size = api->GetInterfaceApi(id, null, EngineApiBindings.TableVersion, 0, null, null);
            if (size == 0)
                return true;
            if (size != expectedSize)
            {
                s_lastError = $"Profiler 函数表大小不符：引擎 {size} 字节，托管侧期望 {expectedSize} 字节";
                return false;
            }
            if (!VerifyBindingLayout(api, id, IProfilerApiBindings.LayoutManifest))
                return false;

            byte* table = stackalloc byte[(int)expectedSize];
            new Span<byte>(table, (int)expectedSize).Clear();
            void* instance = null;
            uint written = api->GetInterfaceApi(id, null, EngineApiBindings.TableVersion, size, table, &instance);
            if (written != expectedSize || *(uint*)table != EngineApiBindings.TableVersion ||
                *(uint*)(table + sizeof(uint)) != expectedSize)
            {
                s_lastError = "Profiler 函数表的版本、大小或写入长度不符";
                return false;
            }
            for (int offset = IProfilerApiBindings.IProfilerApiApi_v2_LastErrorCode;
                 offset < (int)expectedSize; offset += sizeof(nint))
            {
                if (*(nint*)(table + offset) == 0)
                {
                    s_lastError = $"Profiler 函数表偏移 {offset} 处的入口为空";
                    return false;
                }
            }
            IProfilerApiBindings.Bind(table);
            Profiler.Bind(instance);
            return true;
        }

        [UnmanagedCallersOnly]
        public static int ProfilerStateChanged(uint generation, uint capabilities)
        {
            return Profiler.PublishState(generation, capabilities) ? Ok : ErrAbiNull;
        }

        /// <summary>
        /// 布局清单自检（本 change 任务 3.1）：把生成物里的托管清单与引擎侧运行期读数（真实
        /// `sizeof` / `offsetof`）逐类型、逐字段比对。不一致就拒绝启动并点名字段路径 ——
        /// 这条判据**不**依赖 C++ 的 `static_assert`，所以"生成器算错布局"或"程序集与引擎产物不同源"
        /// 都能在托管启动阶段被拦下。
        /// </summary>
        private static bool VerifyBindingLayouts(EngineApiMirror* api)
        {
            if (api->GetBindingLayoutType == null || api->GetBindingLayoutField == null)
            {
                s_lastError = "函数表里缺布局清单入口（v5 的两个字段是空指针）";
                return false;
            }
            if (!VerifyBindingLayout(api, api->WindowInterfaceId, IWindowBindings.LayoutManifest))
            {
                return false;
            }
            if (!VerifyBindingLayout(api, api->WindowSystemInterfaceId, IWindowSystemBindings.LayoutManifest))
            {
                return false;
            }
            // csharp-native-direct-binding 4.1：渲染侧换到**原生五类直绑表**（编号以生成常量为准），
            // 每张表的过界记录都按引擎侧运行期清单逐项核对。
            if (!VerifyBindingLayout(api, EngineApiBindings.GraphicsBackend__CRenderBackendInterfaceId,
                    CRenderBackendBindings.LayoutManifest))
            {
                return false;
            }
            if (!VerifyBindingLayout(api, EngineApiBindings.GraphicsBackend__GPUGraphInterfaceId,
                    GPUGraphBindings.LayoutManifest))
            {
                return false;
            }
            if (!VerifyBindingLayout(api, EngineApiBindings.GraphicsBackend__ShaderStructInterfaceId,
                    ShaderStructBindings.LayoutManifest))
            {
                return false;
            }
            if (!VerifyBindingLayout(api, EngineApiBindings.GraphicsBackend__GPUTextureInterfaceId,
                    GPUTextureBindings.LayoutManifest))
            {
                return false;
            }
            return VerifyBindingLayout(api, EngineApiBindings.GraphicsBackend__WindowHandleInterfaceId,
                WindowHandleBindings.LayoutManifest);
        }

        private static bool VerifyBindingLayout(EngineApiMirror* api, uint interfaceId, BindingLayoutType[] expected)
        {
            for (int typeIndex = 0; typeIndex < expected.Length; ++typeIndex)
            {
                BindingLayoutType type = expected[typeIndex];
                byte* typeName = stackalloc byte[128];
                ulong sizeBytes = 0;
                uint fieldCount = 0;
                uint found = api->GetBindingLayoutType(interfaceId, (uint)typeIndex, typeName, 128, &sizeBytes,
                                                       &fieldCount);
                if (found == 0)
                {
                    s_lastError = $"布局清单：引擎侧没有接口 {interfaceId} 的类型 #{typeIndex}（托管侧期望 {type.Name}）";
                    return false;
                }
                string engineType = Marshal.PtrToStringUTF8((IntPtr)typeName) ?? string.Empty;
                if (engineType != type.Name)
                {
                    s_lastError = $"布局清单不一致：类型 #{typeIndex} 托管叫 {type.Name}、引擎侧叫 {engineType}";
                    return false;
                }
                if ((long)sizeBytes != type.Size)
                {
                    s_lastError = $"布局清单不一致：{type.Name} 大小 托管 {type.Size} / 引擎 {sizeBytes}";
                    return false;
                }
                if (fieldCount != (uint)type.Fields.Length)
                {
                    s_lastError = $"布局清单不一致：{type.Name} 字段数 托管 {type.Fields.Length} / 引擎 {fieldCount}";
                    return false;
                }
                for (int fieldIndex = 0; fieldIndex < type.Fields.Length; ++fieldIndex)
                {
                    BindingLayoutField field = type.Fields[fieldIndex];
                    byte* fieldName = stackalloc byte[128];
                    byte* fieldType = stackalloc byte[128];
                    ulong offsetBytes = 0;
                    found = api->GetBindingLayoutField(interfaceId, (uint)typeIndex, (uint)fieldIndex, fieldName,
                                                       128, fieldType, 128, &offsetBytes);
                    if (found == 0)
                    {
                        s_lastError = $"布局清单：引擎侧读不到 {type.Name}.{field.Name}";
                        return false;
                    }
                    string engineField = Marshal.PtrToStringUTF8((IntPtr)fieldName) ?? string.Empty;
                    if (engineField != field.Name)
                    {
                        s_lastError = $"布局清单不一致：{type.Name} 的字段 #{fieldIndex} 托管叫 {field.Name}、引擎侧叫 {engineField}";
                        return false;
                    }
                    if ((long)offsetBytes != field.Offset)
                    {
                        s_lastError =
                            $"布局清单不一致：{type.Name}.{field.Name} 偏移 托管 {field.Offset} / 引擎 {offsetBytes}";
                        return false;
                    }
                }
            }
            return true;
        }

        /// <summary>
        /// 关闭入口（本 change 任务 4.1）：`CSharpHost::Shutdown` 在 `hostfxr_close` **之前**调用它。
        /// 释放窗口系统表面对象 —— 生成物的 `Dispose` 会逐项注销仍存活的回调并释放 `GCHandle`，
        /// 关闭路径不许只把旧引用置空。
        /// </summary>
        [UnmanagedCallersOnly]
        public static int Shutdown()
        {
            Profiler.PublishState(0, 0);
            Exception snapshotFailure = null;
            try
            {
                ScriptTaskBridge.StopAdmission();
                SceneNS.SceneRuntime.StopTasks();
                ScriptTaskBridge.Drain();
                GameAssembly.CollectRetired();
                if (Environment.GetEnvironmentVariable("CASCADED_SCOPED_TASK_TEST") == "1")
                    Console.Error.WriteLine("ScopedTasks drained " + ScriptTaskBridge.Counts());
                // editor-window-panel 1.2（D1）：编辑器服务必须在释放任何表面对象之前关闭 ——
                // 停监听、断客户端、join 监听线程、关 WebView2 控制器与窗口，全部先于 hostfxr_close。
                // 门控未开时是空操作（零日志、零副作用）。
                Editor.EditorService.Shutdown("Host.Shutdown");
                // imgui-webview-spike：探针的 WebView2 控制器同样必须关在引擎窗口与后端表面之前
                // （门控未开时是空操作：控制器/纹理都没建）。
                WebViewPanelProbe.Shutdown();
                // imgui-asset-browser 2.1：资产浏览器探针用同一个通用宿主，关闭顺序同上（漏挂会留下
                // 控制器与 UDF 锁，spike 收尾实测过 partial:5）。
                AssetBrowserProbe.Shutdown();
                // editor-imgui-shell 3.1：生产 ImGui 壳的资产面板（嵌入模式）与场景纹理同样关在
                // 引擎窗口/后端表面之前。EditorService.Shutdown 已经调过它一次（幂等），这里兜住
                // 「壳被单独启动、服务已先关」的路径。
                Editor.ImGuiEditorShell.Shutdown();
                // 关闭顺序（csharp-render-texture-sampling 任务 3.1）：参数结构 → 纹理 → 图 → 离屏目标
                // → 后端表面。纹理排在参数结构之后：结构持纹理引用，先放持有者。
                // A failed native return is quarantined by its session. Still
                // unregister callbacks and close every independent host surface.
                try { CloseSnapshotOwners(); }
                catch (Exception ex) { snapshotFailure = ex; }
                LogShutdownStep("1/4 参数结构表面对象");
                UserScript.ReleaseShaderStructSurfaces();
                LogShutdownStep("2/4 纹理表面对象");
                UserScript.ReleaseTextureSurfaces();
                LogShutdownStep("3/4 图 → 离屏目标");
                // csharp-scene-foundation 2.3：场景运行时的图 / 离屏目标 / 窗口目标也必须在后端表面之前释放。
                s_gameSession.Lifetime.Finish();
                s_gameSession.ReleaseSurfaces();
                s_gameSession.CloseWindow();
                s_gameSession = new();
                ReleaseTestSceneTarget();
                // csharp-resource-asset-foundation 4.3：资源资产探针的图 / 目标 / 纹理也在后端表面之前释放。
                Assets.ResourceAssetProbe.ReleaseSurfaces();
                GraphBuilderProbe.Release();
                GameAssembly.Shutdown();
                NativeWorkers.Install(0, 0, 0, 0);
                UserScript.ReleaseRenderSurfaces();
                LogShutdownStep("4/4 后端表面对象");
                if (s_renderBackend != null)
                {
                    s_renderBackend.Dispose();
                    s_renderBackend = null;
                }
                LogShutdownStep("释放完成");
                s_renderTablesBound = false;
                s_renderBindError = string.Empty;
                s_renderProbeCalled = true;
                if (s_system != null)
                {
                    s_system.Dispose();
                    s_system = null;
                }
                if (s_window != null)
                {
                    s_window.Dispose();
                    s_window = null;
                }
                s_boundWindowInstance = null;
                s_callbackProbesRegistered = false;
                s_userScriptCalled = true;
                LogLine($"托管侧 Shutdown：已释放窗口系统表面对象（剩余保活项 {IWindowSystemCallbackSlot.LiveKeepAliveCount}）");
                s_gameAssets = null;
                if (!GameAssembly.Loaded) s_gameHooksCalled = false;
                s_editorResourceFacade = null;
                s_editorResourceFacadeFailed = false;
                s_editorResourceFacadeError = string.Empty;
                s_api = null;
                return snapshotFailure == null ? Ok : ReportShutdownFailure(snapshotFailure);
            }
            catch (Exception ex)
            {
                // Cleanup may have failed before the normal barrier. No late native
                // releases are allowed after this callback returns to CSharpHost.
                try { CloseSnapshotOwners(); }
                catch (Exception drain) { ex = new AggregateException(ex, drain); }
                if (snapshotFailure != null) ex = new AggregateException(snapshotFailure, ex);
                return ReportShutdownFailure(ex);
            }
            finally
            {
                Profiler.Unbind();
            }
        }

        private static int ReportShutdownFailure(Exception error)
        {
            Console.Error.WriteLine("Managed shutdown failed: " + error);
            s_lastError = "Shutdown 抛异常：" + error.GetType().Name + ": " + error.Message;
            return ErrException;
        }

        [UnmanagedCallersOnly]
        public static int Tick(double deltaSeconds)
        {
            try
            {
                if (s_api == null)
                {
                    s_lastError = "Tick 在 Boot 之前被调用";
                    return ErrAbiNull;
                }

                RefreshRenderBackend();
                RefreshSnapshotOwners();
                GameAssembly.CollectRetired();
                ManagedProfilerProbe.Run();

#if DEBUG
                // 自检开关（只在 Debug 生效）：让层 ③ 的失败路径测试不必临时改源码就能构造"托管抛异常"。
                if (s_tickCount == 0 &&
                    Environment.GetEnvironmentVariable("CASCADED_CSHARP_SELFTEST") == "throw")
                {
                    throw new InvalidOperationException("自检开关 CASCADED_CSHARP_SELFTEST=throw 触发的故意异常");
                }
#endif

                s_tickCount++;
                bool profileEditor = Editor.EditorService.Enabled;
                using (profileEditor ? Profiler.Scope("Host.TickLog") : default)
                    LogLine($"Tick #{s_tickCount}：dt = {deltaSeconds:F3} 秒");
                bool offscreen = Environment.GetEnvironmentVariable("CASCADED_TEST_OFFSCREEN") == "1";
                if (offscreen)
                {
                    if (!s_gameHooksCalled) BindRenderInterfaces();
                    NotifyGameReady();
                }
                else
                {
                    using var binding = profileEditor ? Profiler.Scope("Host.EnsureBound") : default;
                    EnsureBound();
                }
                // imgui-editor-framework 2.1：IImGui 绑定探针。门控是读数文件环境变量
                // `CASCADED_IMGUI_BINDING_READINGS`（不设时 Tick 立即返回、零行为）；设了时本帧经
                // 生成的 IImGui 表面画窗并把返回值写进读数文件，C++ 的 TestImGuiBinding 在帧循环里读。
                ImGuiBindingProbe.Tick(s_api);
                // imgui-docking-sceneview 2.1 / 3.1 / 5.1：门控 docking 帧回调探针（没设读数文件时零行为）。
                // 它在第一次 Tick 里造 IImGuiUI 反向实现并把句柄写进读数文件，C++ 侧再注入门控帧路径。
                DockingFrameProbe.Tick(s_api);
                // imgui-docking-sceneview 1.1：跨图排序 spike（同样按读数文件门控；不依赖新绑定）。
                SceneViewSpikeProbe.Tick(s_api);
                // imgui-webview-spike 1.1 / 2.1 / 3.1：ImGui 窗内嵌 WebView2 的探针（门控
                // `CASCADED_IMGUI_WEBVIEW_PROBE` = 读数文件路径；不设时零行为）。它自己在 OnFrame 里画
                // `WebView` 窗并把网页像素经外部纹理交给 ImGui 采样。
                WebViewPanelProbe.Tick(s_api);
                // imgui-asset-browser 2.1 / 3.1：资产浏览器 ImGui 窗探针（同一个通用宿主
                // `WebViewPanelHost`；门控 `CASCADED_IMGUI_ASSET_BROWSER` = 读数文件路径，不设时零行为）。
                // 它自己在 OnFrame 里 `SceneView("资产浏览器", 1, tex)` 单调用把 assets.html 画进 dock 窗。
                AssetBrowserProbe.Tick(s_api);
                // unified-content-resource-model 1.2：游戏层的每帧钩子。`EnsureBound` 里已经调过
                // OnEngineReady / OnStart；这里只在引擎就绪之后才把 dt 转给游戏（不会让游戏看到半绑定态）。
                if (offscreen) s_gameSession.CloseWindow();
                bool waitingForScripts;
                using (profileEditor ? Profiler.Scope("Editor.AdvanceScripts") : default)
                    waitingForScripts = Editor.EditorService.AdvanceScripts();
                GameSession play;
                using (profileEditor ? Profiler.Scope("Editor.AdvancePlay") : default)
                    play = waitingForScripts ? null : Editor.ImGuiEditorShell.AdvancePlay(s_system, s_window, offscreen);
                var session = play ?? s_gameSession;
                if (!waitingForScripts && play == null && !Editor.EditorService.Enabled)
                    session.StartModules(GameAssembly.Modules);
                GameUpdateContext update;
                using (profileEditor ? Profiler.Scope("Host.BeginUpdate") : default)
                    update = session.BeginUpdate(deltaSeconds) with { Play = play?.Lifetime };
                if (!waitingForScripts)
                {
                    using var gameUpdate = profileEditor ? Profiler.Scope("Host.GameUpdate") : default;
                    GameAssembly.Update(update);
                }
                if (Environment.GetEnvironmentVariable("CASCADED_DUAL_PHASE") is { Length: > 0 } phase)
                    GraphBuilderProbe.RecordDual(update.Modules, phase);
                if (s_tickCount == 1)
                {
                    bool recordGraph = Environment.GetEnvironmentVariable("CASCADED_GRAPH_PROBE") == "1";
                    bool benchmark = !string.IsNullOrEmpty(Environment.GetEnvironmentVariable("CASCADED_GRAPH_BENCHMARK"));
                    if (recordGraph || benchmark)
                    {
                        BindRenderInterfaces();
                        if (!s_renderTablesBound) throw new InvalidOperationException(s_renderBindError);
                        if (recordGraph) GraphBuilderProbe.Record(update.Modules, s_renderBackend);
                        if (benchmark) GraphBuilderBenchmark.Run();
                    }
                }
                // editor-window-panel 1.2：编辑器服务（CASCADED_EDITOR=1 门控；默认关时 Tick 直接返回、
                // 不建线程/窗口/端口）。必须在 EnsureBound 之后：建窗与命令执行都要走已绑定的生成表面；
                // 引擎调用只在这里（主线程）发生，监听线程只碰网络（D1）。
                if (s_system != null)
                {
                    using var editorTick = profileEditor ? Profiler.Scope("Editor.ServiceTick") : default;
                    Editor.EditorService.Tick(s_system, s_renderBackend, s_renderTablesBound);
                }
                // 渲染探针有独立的调用标记与开关（csharp-render-backend-triangle 任务 3.2）：
                // 它不依赖 `OnEngineReady` 那一次，也不会被更早的脚本调用消耗。
                ProbeRender();
                // 常量色探针同样独立（csharp-render-shader-constants 任务 3.2）。
                ProbeConstantColor();
                // 结构化缓冲探针独立（csharp-render-structured-buffer 任务 3.1）：三个渲染探针互不消耗。
                ProbeStructuredBuffer();
                // 纹理采样探针同样独立（csharp-render-texture-sampling 任务 3.2）：四个探针互不消耗。
                ProbeTexture();
                ProbeWindowSize();
                ProbeExceptionMapping();
                ProbeMonitor();
                ProbeTargetDispose();
                RunCallbackProbePhase();
                // csharp-reverse-interface-binding 3.1：反向接口探针（C# 实现 C++）。
                // 默认关（没有 CASCADED_CSHARP_RESOURCE_PROBE=1 时 Tick 立即返回、零行为）。
                ResourceProbe.Tick(s_api);
                // resource-importer-refactor 4.1/4.2：导入器双反向探针（拉取式，C# 实现导入器）。
                // 默认关（没有 CASCADED_CSHARP_IMPORTER_PROBE=1 时 Tick 立即返回、零行为）。
                ResourceImporterProbe.Tick(s_api);
                // source-importers-png-obj 2.3：源导入器（PNG 贴图 / OBJ 网格）的测试驱动接线。
                // 门控 CASCADED_SOURCE_IMPORTERS=1 时绑三张反向表、造两个导入器的强句柄并写读数；
                // 默认关（不设时不绑表、不建导入器、不写读数、不落盘：零行为）。
                if (Environment.GetEnvironmentVariable("CASCADED_SOURCE_IMPORTERS") == "1")
                {
                    Assets.Importers.SourceImporterDriver.Tick(s_api);
                }
                // unified-content-resource-model 2.2：脚本导入器（把游戏程序集 GameScripts.dll 作为一种资源
                // 交给管线）。默认关（不设 CASCADED_GAME_SCRIPT_IMPORTER=1 时不绑表、不建导入器、不写读数：
                // 零行为）；门控开时 C# 只造导入器强句柄，AddImporter / ScanSourceDirectory 仍由 C++ 侧调。
                if (Environment.GetEnvironmentVariable("CASCADED_GAME_SCRIPT_IMPORTER") == "1")
                {
                    Assets.Importers.ScriptImporterDriver.Tick(s_api);
                }
                // csharp-resource-asset-foundation 4.1：资源资产探针（门面注册 / 新建 / 落盘 /
                // 自读加载 / 替换 / 失败面 / 渲染消费）。默认关（没有 CASCADED_CSHARP_ASSET_PROBE=1 时
                // Enabled 为假：不绑表、不读阶段、不绑渲染表、零日志、零状态改变）。
                if (Assets.ResourceAssetProbe.Enabled)
                {
                    Assets.ResourceAssetProbe.Tick(s_api, EnsureRenderProbeBackend());
                }
                // 关窗读数每帧都要读：第 1 帧窗口还开着（0），引擎侧关窗后再 tick 一次才是 1。
                // 放进 `s_tickCount == 1` 里就只剩一个 0 —— 实测过，那一版日志里没有第二次读数。
                // 一旦读到"该关了"，就说明引擎侧马上要把它回收掉：此后不再碰旧窗口的 self，
                // 下一次 Tick 改走"表面建窗"探针（`csharp-window-creation` 任务 5.5）。
                if (s_engineWindowClosed)
                {
                    ProbeSurfaceWindow();
                }
                else
                {
                    ProbeWindowClose();
                }
                // csharp-scene-foundation 2.3 / 3.1：场景运行时的两个挂点。
                //   ① 场景探针（只在 CASCADED_CSHARP_SCENE_PROBE=1 时做事）：注册 / 切场景，供用例逐帧驱动；
                //   ② 场景运行时：把本帧的 deltaSeconds 传下去（此前这个值只打日志、被丢弃）。
                //   无活动场景时 Tick 立即返回：不调钩子、不建图、不提交、不打日志（默认关零行为）。
                //   位置在 `EditorService.Tick` 之后 —— 探针先注册、同一帧就能翻译成图。
                RunSceneProbe();
                using (profileEditor ? Profiler.Scope("Host.SceneTick") : default)
                    SceneNS.SceneRuntime.Tick(update);
                bool gameView = !waitingForScripts && (
                    (Environment.GetEnvironmentVariable("CASCADED_PIPELINE_PROBE") == "1" &&
                     !string.IsNullOrEmpty(Environment.GetEnvironmentVariable("CASCADED_TEST_VIEWPORT_PURPOSE"))) ||
                    play != null || SceneNS.SceneRuntime.Active != null ||
                    !Editor.EditorService.Enabled && (session.HasWindow || GameAssembly.Rendering?.Has(ViewportPurpose.Game) == true));
                if (gameView)
                {
                    if (!s_renderTablesBound) BindRenderInterfaces();
                    if (offscreen) EnsureTestSceneTarget();
                    var window = offscreen ? null : session.GetPresentationWindow(s_system, s_window);
                    using var submission = SceneNS.SceneProbe.ObserveSubmissions(s_tickCount, session.Viewport);
                    session.Render(s_renderBackend, window, offscreen ? s_testSceneTarget : null);
                    submission?.Complete();
                }
                else if (s_testSceneTarget != null)
                {
                    session.ReleaseSurfaces();
                    ReleaseTestSceneTarget();
                }
                if (Environment.GetEnvironmentVariable("CASCADED_SCOPED_TASK_TEST") == "1")
                    SceneNS.SceneProbe.EmitState("script-task-scene");
                if (!string.IsNullOrEmpty(Environment.GetEnvironmentVariable("CASCADED_SCENE_MESH_PHASE")))
                    SceneNS.SceneProbe.EmitState("referenced-mesh");
                if (Environment.GetEnvironmentVariable("CASCADED_PIPELINE_PROBE") == "1")
                    SceneNS.SceneProbe.EmitState("project-output");
                if (SceneProbeEnabled)
                {
                    // 本帧完成后的状态读数（用例按最后一行核对计数 / 图 / 捕获目标 / 顶点）。
                    SceneNS.SceneProbe.EmitState("scene-state");
                }
                return s_tickCount; // 回值就是本次是第几次 Tick，引擎侧据此逐字比对
            }
            catch (Exception ex)
            {
                s_lastError = "Tick 抛异常：" + ex.GetType().Name + ": " + ex.Message;
                LogLine(s_lastError); // 文本必须回到引擎侧，否则只剩一个光秃秃的错误码
                return ErrException;
            }
        }

        // 托管侧只用**生成出来的表面**（`csharp-window-creation` 任务 5.5）：不再手抄偏移常量、不再把
        // `delegate*` 取出来自己转。表版本取自生成常量（生成接口表版本 2，本 change 不变）。
        // 编号由引擎侧单向下发（任务 4.2），实例名传 null = 该接口默认那一份（任务 5.4）
        private static uint InterfaceIdWindow => s_api->WindowInterfaceId;
        private static uint InterfaceIdSystem => s_api->WindowSystemInterfaceId;
        private static bool s_windowProbed;
        private static IWindow s_window;
        private static IWindowSystem s_system;
        private static void* s_boundWindowInstance;
        private static bool s_surfaceWindowProbed;
        private static bool s_engineWindowClosed;
        private static bool s_exceptionProbed;
        // csharp-render-binding-foundations 任务 1.3 / 3.3：目标释放与释放后调用只探一次
        private static bool s_targetDisposeProbed;
        // 任务 2.2：脚本只调一次
        private static bool s_userScriptCalled;
        // unified-content-resource-model 1.2：游戏钩子（OnEngineReady / OnStart）也只调一次。
        private static bool s_gameHooksCalled;
        private static ScriptRenderTarget s_testSceneTarget;

        internal static RenderViewport GameViewport => Editor.ImGuiEditorShell.PlayViewport ?? s_gameSession.Viewport;

        private static void EnsureTestSceneTarget()
        {
            uint width = 320, height = 240;
            if (Environment.GetEnvironmentVariable("CASCADED_TEST_SCENE_SIZE") is string size)
            {
                var parts = size.Split('x');
                if (parts.Length != 2 || !uint.TryParse(parts[0], out width) || !uint.TryParse(parts[1], out height))
                    throw new ArgumentException("CASCADED_TEST_SCENE_SIZE expects widthxheight");
            }
            if (s_testSceneTarget?.Width == width && s_testSceneTarget.Height == height) return;
            var next = width == 0 || height == 0
                ? new ScriptRenderTarget(ImageHandle.Invalid, width, height, false, null, null)
                : s_renderBackend.CreateCaptureTarget(width, height) ?? throw new InvalidOperationException(s_renderBackend.GetLastError());
            s_renderBackend.WaitIdle();
            s_testSceneTarget?.Dispose();
            s_testSceneTarget = next;
        }

        private static void ReleaseTestSceneTarget()
        {
            s_testSceneTarget?.Dispose();
            s_testSceneTarget = null;
        }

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
            if (phase == "verify-all")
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
            if (Editor.EditorService.Enabled || GalleryWindow) return;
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
        /// 每帧读一次 `WindowShouldClose`（任务 2.8）。引擎侧在关窗前后各 tick 一次，
        /// 两个读数都必须为真 —— 少了这段，托管侧那条读数根本不存在。
        /// </summary>
        private static void ProbeWindowClose()
        {
            if (s_window == null)
            {
                return;
            }
            // 表面把 `int32_t` 还原成 `bool`（矩阵第 1 行）—— 这里拿到的就是 bool
            bool shouldClose = s_window.WindowShouldClose();
            LogLine($"[托管侧] WindowShouldClose = {(shouldClose ? 1 : 0)}");
            if (shouldClose)
            {
                // 引擎侧接下来会把它自己的窗口回收掉，那时 `s_window` 的 self 就悬空了 ——
                // 从此不再碰它（下一次 Tick 改走"表面建窗"探针）。
                s_engineWindowClosed = true;
            }
        }

        private static bool GalleryWindow => Environment.GetEnvironmentVariable("CASCADED_GALLERY_WINDOW") == "1"
            && Environment.GetEnvironmentVariable("CASCADED_TEST_VIEWPORT_PROJECT") == "RenderGallery";

        /// <summary>
        /// 每帧对一次"当前默认实例是谁"：引擎换窗口（或第一次登记）时在这里**重新绑定**。
        /// 为什么必须对：登记表是进程级 static，全量跑时前一个测试先登记了它自己的窗口，
        /// 托管侧一旦在那一帧绑死，后面就一直在读一个已经被回收的对象（实测：读数来自悬空 self）。
        /// </summary>
        private static void EnsureBound()
        {
            uint windowSize = s_api->GetInterfaceApi(InterfaceIdWindow, null, EngineApiBindings.TableVersion, 0, null, null);
            if (windowSize == 0)
            {
                if (!s_windowProbed && s_tickCount <= 1)
                {
                    LogLine("取 IWindow 函数表失败：探针调用返回 0（实例尚未登记，下一帧重试）");
                }
                return;
            }
            byte* windowTable = stackalloc byte[(int)windowSize];
            void* windowInstance = null;
            uint windowWritten = s_api->GetInterfaceApi(InterfaceIdWindow, null, EngineApiBindings.TableVersion, windowSize,
                                                       windowTable, &windowInstance);
            if (windowWritten != windowSize || windowInstance == null)
            {
                LogLine($"[托管侧] 取 IWindow 函数表失败：写入 {windowWritten} 字节、实例 {(long)windowInstance}");
                return;
            }
            if (windowInstance == s_boundWindowInstance && s_windowProbed)
            {
                return;
            }
            IWindowBindings.Bind(windowTable);
            s_window = new IWindow(new IWindowLease { Self = windowInstance });
            s_boundWindowInstance = windowInstance;
            // 绑到新实例 = 引擎又建了一个窗口：三个一次性标志一起复位
            s_windowProbed = false;
            s_engineWindowClosed = false;
            s_surfaceWindowProbed = false;
            s_monitorProbed = false;
            // 目标释放探针按"每一份绑定"重跑一次：每个窗口测试各写自己的日志，脚本只建一次窗，
            // 所以第二份绑定起改用临时窗口（关掉并回收，计数回到原值）。
            s_targetDisposeProbed = false;
            // 任务 2.2：重绑开始就把旧的对象作废 —— 否则下面若取 IWindowSystem 表失败，`s_system`
            // 会保留上一次的旧对象，"两张表都绑好"这个条件被旧值骗过（脚本会拿到一个已失效的 self）。
            // 本 change 任务 4.1：作废前先 `Dispose` 旧表面对象，由它注销仍存活的回调、释放 GCHandle。
            // 渲染侧同理：旧窗口上的离屏目标 / 图 / 窗口目标不能跨重绑继续用。
            UserScript.ReleaseRenderSurfaces();
            // csharp-scene-foundation 2.3：场景运行时的图 / 目标绑在旧后端 / 旧窗口上，一起作废
            // （重绑之后 `Attach` 会把新的后端与窗口交过来，下一帧按需重建）。
            s_gameSession.ReleaseSurfaces();
            Editor.ImGuiEditorShell.FinishPlay();
            s_gameSession.CloseWindow();
            defaultOwner = 0;
            s_renderTablesBound = false;
            if (s_renderBackend != null)
            {
                s_renderBackend.Dispose();
                s_renderBackend = null;
            }
            if (s_system != null)
            {
                s_system.Dispose();
            }
            s_system = null;
            s_lastCallbackPhase = string.Empty;

            uint systemSize = s_api->GetInterfaceApi(InterfaceIdSystem, null, EngineApiBindings.TableVersion, 0, null, null);
            if (systemSize == 0)
            {
                s_lastError = "取 IWindowSystem 函数表失败：探针调用返回 0（实例未登记）";
                return;
            }
            byte* systemTable = stackalloc byte[(int)systemSize];
            void* systemInstance = null;
            uint systemWritten = s_api->GetInterfaceApi(InterfaceIdSystem, null, EngineApiBindings.TableVersion, systemSize,
                                                        systemTable, &systemInstance);
            if (systemWritten != systemSize || systemInstance == null)
            {
                s_lastError = $"取 IWindowSystem 函数表失败：写入 {systemWritten} 字节、实例 {(long)systemInstance}";
                return;
            }
            IWindowSystemBindings.Bind(systemTable);
            s_system = new IWindowSystem(new IWindowSystemLease { Self = systemInstance });
            // 重绑 = 新的表面对象：回调探针按新对象重新注册（任务 4.1）
            s_callbackProbesRegistered = false;
            ProbeCallbacks();
            // 三张渲染表在同一份绑定里取一次（任务 3.1）；失败只记日志，探针启用时再明确报错。
            BindRenderInterfaces();

            // 任务 2.2：两张表都绑定成功之后调一次用户脚本，整个进程只调一次。
            // 先置标志再调用：脚本抛异常时由 `Tick` 的 catch 转成非零返回码 + `s_lastError`，
            // 且不会因为下一帧重试而反复抛。
            if (!s_userScriptCalled && s_system != null && !Editor.EditorService.Enabled && !GalleryWindow)
            {
                s_userScriptCalled = true;
                UserScript.OnEngineReady(s_system);
                // 调用次数与建窗尺寸都打到日志里：引擎侧只能看日志，用它判「只调一次」与「窗口建出来了」
                LogLine($"[脚本] OnEngineReady 调用 #{UserScript.CalledCount}");
                if (UserScript.LastCreatedSummary.Length != 0)
                {
                    LogLine($"[脚本] 建窗：脚本建的窗口 {UserScript.LastCreatedSummary}");
                }
            }
            // unified-content-resource-model 1.2（design D1）：游戏钩子在引擎就绪（编号 1、2 两张窗口表
            // 都绑定成功）之后各调一次。与 `UserScript` 的探针钩子**互不消耗**（两个标志各自独立）：
            // 探针留在引擎里不变，游戏层是新增内容。`OnStart` 紧随 `OnEngineReady`：本批没有场景加载
            // 阶段，引擎就绪即进入运行态。
            NotifyGameReady();
        }

        private static void NotifyGameReady()
        {
            if (!s_gameHooksCalled)
            {
                s_gameHooksCalled = true;
                GameAssembly.NotifyEngineReady();
                GameAssembly.NotifyStart();
            }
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

        // ---- 脚本渲染直绑面（csharp-native-direct-binding 4.1）----
        // 后端表有真实实例（编号以生成常量为准）；图 / 参数结构 / 纹理 / 窗口句柄是目标类型表。
        private static ScriptRenderBackend s_renderBackend;
        private static bool s_renderTablesBound;
        internal static ScriptRenderBackend BoundRenderBackend
        {
            get
            {
                RefreshRenderBackend();
                return s_renderTablesBound ? s_renderBackend : null;
            }
        }
        internal static ScriptRenderBackend CurrentRenderBackend => BoundRenderBackend ??
            throw new InvalidOperationException(string.IsNullOrEmpty(s_renderBindError)
                ? "宿主渲染设备尚未就绪或已关闭" : s_renderBindError);
        /// <summary>
        /// 最近一次渲染表绑定失败的原因（`CRenderBackend` / 某张目标类型表没登记、写入字节数不符）。
        /// `BindRenderInterfaces` 会清空 `s_lastError`（未启用探针的窗口路径要保持原行为），所以这里
        /// 另记一份，供探针的失败文本点名"是哪张表"。
        /// </summary>
        private static string s_renderBindError = string.Empty;
        private static bool s_renderProbeCalled;
        // csharp-render-shader-constants 任务 3.2：常量色探针有自己的开关与调用标记，与渲染探针互不消耗。
        private static bool s_constantColorProbeCalled;
        // csharp-render-structured-buffer 任务 3.1：结构化缓冲探针同样独立（第三个渲染探针）。
        private static bool s_structuredBufferProbeCalled;
        // csharp-render-texture-sampling 任务 3.2：纹理探针有独立开关与调用标记（第四个渲染探针）。
        private static bool s_textureProbeCalled;

        private static bool RenderProbeEnabled =>
            Environment.GetEnvironmentVariable("CASCADED_CSHARP_RENDER_PROBE") == "1";

        private static bool ConstantColorProbeEnabled =>
            Environment.GetEnvironmentVariable("CASCADED_CSHARP_CONSTCOLOR_PROBE") == "1";

        private static bool StructuredBufferProbeEnabled =>
            Environment.GetEnvironmentVariable("CASCADED_CSHARP_SB_PROBE") == "1";

        private static bool TextureProbeEnabled =>
            Environment.GetEnvironmentVariable("CASCADED_CSHARP_TEX_PROBE") == "1";

        /// <summary>
        /// 资源资产探针的渲染阶段要用已绑定的渲染后端（csharp-resource-asset-foundation 4.3）：
        /// 门控开时按需绑一次渲染表；门控关时这条路径根本不进（既有用件读数零差异）。
        /// </summary>
        private static ScriptRenderBackend EnsureRenderProbeBackend()
        {
            if (!s_renderTablesBound)
            {
                BindRenderInterfaces();
            }
            return s_renderBackend;
        }

        /// <summary>
        /// editor-imgui-shell 2.1：生产 ImGui 壳启动时要按需绑定 IImGui / IImGuiUI 反向函数表，
        /// 和既有探针一样只走生成表面的编号查询；引擎函数表还没到手时返回空（壳写命名错误码，不静默）。
        /// </summary>
        internal static EngineApiMirror* EngineApi()
        {
            return s_api;
        }

        /// <summary>
        /// imgui-docking-sceneview 1.1 / 5.1：docking/SceneView 探针要用的渲染后端糖层。与既有渲染探针
        /// 共用同一份按需绑定（门控关时不进这条路径，零行为）；绑定失败时返回空，由探针把原因写进读数。
        /// </summary>
        internal static ScriptRenderBackend DockingRenderBackend()
        {
            return EnsureRenderProbeBackend();
        }

        /// <summary>
        /// imgui-webview-spike 1.1：WebView2 宿主探针要挂到**主窗** HWND 上（与既有编辑器用例同一宿主模式：
        /// `CreateCoreWebView2ControllerAsync(主窗 Hwnd)`），所以这里把最近一次 `EnsureBound` 绑定的窗口
        /// 表面对象交出去；两张窗口表还没绑好时返回空（探针据此写 `E_WEBVIEW_PARENT_HWND`，不静默）。
        /// </summary>
        internal static IWindow ScriptMainWindow()
        {
            return s_system != null ? s_window : null;
        }

        /// <summary>
        /// editor-imgui-shell 3.1：资产浏览器探针要注册**真实滚轮**回调（`IWindowSystem.SetScrollCallback`，
        /// 10 类窗口回调之一）——这里交出最近一次 `EnsureBound` 绑定的窗口系统表面对象；还没绑好时返回空
        /// （探针写 `E_ASSETBROWSER_SCROLL_CALLBACK`，不静默降级）。
        /// </summary>
        internal static IWindowSystem ScriptMainWindowSystem()
        {
            return s_system;
        }

        // The bindings share one dispatch table. Each lookup returns a distinct borrowed self.
        private static void* LookupRenderBackend(string name, bool bind)
        {
            if (s_api == null) return null;
            const int size = CRenderBackendBindings.CRenderBackendApi_v2_Size;
            byte* table = stackalloc byte[size];
            void* self = null;
            fixed (byte* key = name == null ? null : System.Text.Encoding.UTF8.GetBytes(name + "\0"))
            {
                uint written = s_api->GetInterfaceApi(EngineApiBindings.GraphicsBackend__CRenderBackendInterfaceId,
                    key, EngineApiBindings.TableVersion, size, table, &self);
                if (written != size || self == null) return null;
            }
            if (bind) CRenderBackendBindings.Bind(table);
            return self;
        }

        // The host serializes registration changes between ticks. Names can alias
        // the current backend. Replacing a script does not end a binding session.
        private static readonly System.Collections.Generic.Dictionary<nint, SnapshotSession> snapshotOwners = new();
        private static readonly System.Collections.Generic.Dictionary<string, nint> namedOwners = new();
        private static nint defaultOwner;

        internal static void ReleaseSnapshot(ShaderStructLease lease)
        {
            // The mutable source can be long gone. Use an independent, call-local
            // error key rather than clearing its error slot or sharing a null key.
            int key = 0;
            lease.ReleaseSelf = &key;
            try { lease.Dispose(); }
            finally { lease.ReleaseSelf = null; }
        }

        private static CRenderBackend BindOwner(void* self, string name)
        {
            var id = (nint)self;
            if (!snapshotOwners.TryGetValue(id, out var session))
                snapshotOwners.Add(id, session = new SnapshotSession(ReleaseSnapshot));
            if (name == null) defaultOwner = id;
            else namedOwners[name] = id;
            return new CRenderBackend(new CRenderBackendLease { Self = self, Snapshots = session });
        }

        private static void RefreshSnapshotOwners()
        {
            foreach (var (name, id) in namedOwners)
                if ((nint)LookupRenderBackend(name, bind: false) != id) namedOwners.Remove(name);
            foreach (var (id, session) in snapshotOwners)
            {
                if (id == defaultOwner || namedOwners.ContainsValue(id)) session.Drain();
                else
                {
                    session.Close();
                    snapshotOwners.Remove(id);
                }
            }
        }

        private static void CloseSnapshotOwners()
        {
            Exception first = null;
            foreach (var session in snapshotOwners.Values)
            {
                try { session.Close(); }
                catch (Exception error) { first ??= error; }
            }
            defaultOwner = 0;
            namedOwners.Clear();
            snapshotOwners.Clear();
            if (first != null) throw new InvalidOperationException("Snapshot close failed", first);
        }

        internal static CRenderBackend OpenNamedRenderBackend(string name)
        {
            ArgumentException.ThrowIfNullOrEmpty(name);
            void* self = LookupRenderBackend(name, bind: true);
            if (self == null) return null;
            if (!s_renderTablesBound && !BindRenderTargetTables())
                throw new InvalidOperationException(s_renderBindError);
            return BindOwner(self, name);
        }

        // Registry changes are published between ticks, before the native owner is destroyed.
        // Disposing this borrowed lease also makes previously returned Current wrappers unusable.
        private static void RefreshRenderBackend()
        {
            if (!s_renderTablesBound) return;
            void* current = LookupRenderBackend(null, bind: false);
            if (current == s_renderBackend.Native.NativeSelf.ToPointer()) return;
            var previous = s_renderBackend;
            defaultOwner = 0;
            s_renderTablesBound = false;
            s_renderBackend = null;
            try
            {
                UserScript.ReleaseShaderStructSurfaces();
                UserScript.ReleaseTextureSurfaces();
                UserScript.ReleaseRenderSurfaces();
                s_gameSession.ReleaseSurfaces();
                ReleaseTestSceneTarget();
            }
            finally
            {
                previous.Dispose();
            }
            if (current != null) BindRenderInterfaces();
        }

        /// <summary>
        /// 绑定渲染表（csharp-native-direct-binding 4.1）：后端表单独取（编号 = 生成的
        /// `CRenderBackendInterfaceId`，要求真实后端实例）；图 / 参数结构 / 纹理 / 窗口句柄是
        /// **目标类型表**，按生成的登记清单循环绑定（实际对象由工厂或句柄解析产出）。
        /// 失败只记日志、不写 `s_lastError` —— 未启用渲染探针的既有窗口路径必须保持原行为；
        /// 真正启用探针时由探针报明确失败，失败文本必须点名是**哪个接口**。
        /// </summary>
        private static void BindRenderInterfaces()
        {
            if (s_renderTablesBound)
            {
                return;
            }
            void* backendInstance = LookupRenderBackend(null, bind: true);
            if (backendInstance == null)
            {
                s_renderBindError = $"取 CRenderBackend 函数表失败：渲染后端未登记（编号 {EngineApiBindings.GraphicsBackend__CRenderBackendInterfaceId}）";
                LogLine("[托管侧 渲染] " + s_renderBindError + "（渲染探针不会执行）");
                return;
            }
            if (!BindRenderTargetTables()) return;
            s_renderBackend = new ScriptRenderBackend(BindOwner(backendInstance, null));
            s_renderTablesBound = true;
            s_renderBindError = string.Empty;
            LogLine($"[托管侧 渲染] 后端 + 五张目标类型表已绑定（后端实例 {(long)backendInstance}）");
        }

        private static bool BindRenderTargetTables()
        {
            // Only rendering targets belong here. Window, editor and resource owners bind
            // their own tables, and an offscreen host may have no ImGui or CEF instance.
            foreach (var table in EngineApiBindings.Tables)
            {
                if (table.Id is not (EngineApiBindings.GraphicsBackend__GPUGraphInterfaceId or
                    EngineApiBindings.GraphicsBackend__ShaderStructInterfaceId or
                    EngineApiBindings.GraphicsBackend__GPUTextureInterfaceId or
                    EngineApiBindings.GraphicsBackend__GPUBufferInterfaceId or
                    EngineApiBindings.GraphicsBackend__WindowHandleInterfaceId))
                {
                    continue;
                }
                uint size = s_api->GetInterfaceApi(table.Id, null, EngineApiBindings.TableVersion, 0, null, null);
                if (size == 0)
                {
                    s_lastError = $"取 {table.Name} 函数表失败：目标类型表没有登记（编号 {table.Id}）";
                    s_renderBindError = s_lastError;
                    LogLine("[托管侧 渲染] " + s_lastError);
                    s_lastError = string.Empty;
                    return false;
                }
                byte* tableBytes = stackalloc byte[(int)size];
                uint written = s_api->GetInterfaceApi(table.Id, null, EngineApiBindings.TableVersion, size, tableBytes,
                                                      null);
                if (written != size)
                {
                    s_lastError = $"取 {table.Name} 函数表失败：写入 {written} 字节、期望 {size} 字节";
                    s_renderBindError = s_lastError;
                    LogLine("[托管侧 渲染] " + s_lastError);
                    s_lastError = string.Empty;
                    return false;
                }
                table.Bind(tableBytes);
            }
            return true;
        }

        // ---- 编辑器资产浏览的资源注册表门面（editor-asset-browser 2.1）----
        // 参照 EnsureRenderProbeBackend 的**按需绑定**模式：门控（CASCADED_EDITOR=1）关时这条路径根本不
        // 进 —— 不绑表、不打日志、零行为（既有用件读数零差异）；门控开时第一次用到才绑一次。
        // 失败只记原因，**不写 s_lastError**：宿主的错误通道不能因为编辑器资产区而变脏（既有用例断言
        // LastError 保持在基线）。这次绑定把 `IResourceRegistry` 表面暴露给 EditorService。
        private static IResourceRegistry s_editorResourceFacade;
        private static bool s_editorResourceFacadeFailed;
        private static string s_editorResourceFacadeError = string.Empty;

        /// <summary>门面未绑定 / 绑定失败的原因（资产根错误文本点名用；已绑定为空串）。</summary>
        internal static string EditorResourceFacadeError =>
            s_editorResourceFacadeError.Length == 0 ? "资源注册表门面未绑定" : s_editorResourceFacadeError;

        /// <summary>
        /// 取资产浏览用的资源注册表门面（编号 13，`cs_script::IResourceRegistry`）。
        ///
        /// 自检开关 `CASCADED_EDITOR_SELFTEST=no-facade` 时**每次调用都跳过绑定**并返回 null，供
        /// `TestEditorAssetBrowser` 构造"门面未绑 → list-assets 回 E_ASSET_ROOT"的红态（运行期 CSharpHost
        /// 无条件登记门面，没有这个开关那条失败面不可构造）。该开关**不放在 `#if DEBUG` 里**：
        /// 回归在两个配置下都要能跑这条失败面，值必须逐字等于 `no-facade` 才生效。
        /// </summary>
        internal static IResourceRegistry EnsureEditorResourceFacade()
        {
            if (!Editor.EditorService.Enabled)
            {
                return null;
            }
            if (Environment.GetEnvironmentVariable("CASCADED_EDITOR_SELFTEST") == "no-facade")
            {
                s_editorResourceFacadeError = "自检开关 CASCADED_EDITOR_SELFTEST=no-facade：跳过资源注册表门面绑定";
                return null;
            }
            return EnsureResourceFacade();
        }

        private static Assets.AssetDatabase s_gameAssets;
        internal static Assets.AssetDatabase GameAssets()
        {
            if (s_gameAssets != null) return s_gameAssets;
            if (s_api == null) throw new InvalidOperationException("Game assets require an active host.");
            var registry = EnsureResourceFacade() ?? throw new InvalidOperationException(EditorResourceFacadeError);
            BindResourceTable(EngineApiBindings.ResourceManagement__ResourceFactoryInterfaceId, IResourceFactoryBindings.Bind);
            BindResourceTable(EngineApiBindings.ResourceManagement__ResourceInterfaceId, IResourceBindings.Bind);
            return s_gameAssets = new Assets.AssetDatabase(registry, installLegacyFactories: true);
        }

        private delegate void ResourceBinder(byte* table);
        private static void BindResourceTable(uint id, ResourceBinder bind)
        {
            uint size = s_api->GetInterfaceApi(id, null, EngineApiBindings.TableVersion, 0, null, null);
            if (size == 0) throw new InvalidOperationException($"Missing resource binding {id}.");
            byte* table = stackalloc byte[checked((int)size)];
            if (s_api->GetInterfaceApi(id, null, EngineApiBindings.TableVersion, size, table, null) != size)
                throw new InvalidOperationException($"Incomplete resource binding {id}.");
            bind(table);
        }

        private static IResourceRegistry EnsureResourceFacade()
        {
            if (s_editorResourceFacade != null)
            {
                return s_editorResourceFacade;
            }
            if (s_editorResourceFacadeFailed)
            {
                return null;
            }
            if (s_api == null)
            {
                s_editorResourceFacadeError = "资源注册表门面取不到：引擎函数表还没绑定（Boot 未完成）";
                s_editorResourceFacadeFailed = true;
                return null;
            }
            uint facadeId = EngineApiBindings.CsScript__ResourceRegistryInterfaceId;
            uint facadeSize = s_api->GetInterfaceApi(facadeId, null, EngineApiBindings.TableVersion, 0, null, null);
            if (facadeSize == 0)
            {
                s_editorResourceFacadeError =
                    $"资源注册表门面取不到：编号 {facadeId} 没有登记函数表（kBindingPolicies 缺行？）";
                s_editorResourceFacadeFailed = true;
                LogLine("[托管侧 编辑器] " + s_editorResourceFacadeError);
                return null;
            }
            byte* facadeTable = stackalloc byte[(int)facadeSize];
            void* facadeInstance = null;
            uint facadeWritten = s_api->GetInterfaceApi(facadeId, null, EngineApiBindings.TableVersion, facadeSize,
                                                        facadeTable, &facadeInstance);
            if (facadeWritten != facadeSize || facadeInstance == null)
            {
                s_editorResourceFacadeError =
                    $"资源注册表门面取表失败：写入 {facadeWritten} / {facadeSize} 字节，实例 {(long)facadeInstance}";
                s_editorResourceFacadeFailed = true;
                LogLine("[托管侧 编辑器] " + s_editorResourceFacadeError);
                return null;
            }
            IResourceRegistryBindings.Bind(facadeTable);
            s_editorResourceFacade = new IResourceRegistry(new IResourceRegistryLease { Self = facadeInstance });
            s_editorResourceFacadeError = string.Empty;
            LogLine($"[托管侧 编辑器] 资源注册表门面已绑定（编号 {facadeId}，实例 {(long)facadeInstance}）");
            return s_editorResourceFacade;
        }

        /// <summary>
        /// 渲染探针（任务 3.2）：独立于 `OnEngineReady` 的调用标记，只在
        /// `CASCADED_CSHARP_RENDER_PROBE=1` 且表都绑好时执行一次。
        /// </summary>
        private static void ProbeRender()
        {
            if (s_renderProbeCalled || !RenderProbeEnabled)
            {
                return;
            }
            s_renderProbeCalled = true;
            if (!s_renderTablesBound)
            {
                BindRenderInterfaces();
            }
            if (!s_renderTablesBound || s_system == null || s_renderBackend == null)
            {
                s_lastError = "渲染探针：后端 + 五张目标类型表没有全部绑定（或 IWindowSystem 未绑定），拒绝执行";
                LogLine("[托管侧 渲染] " + s_lastError);
                return;
            }
            UserScript.OnRenderProbe(s_system, s_renderBackend);
            LogLine($"[脚本 渲染] OnRenderProbe 调用 #{UserScript.RenderProbeCount}：" +
                    UserScript.LastRenderSummary);
            LogLine(UserScript.LastRenderReadings);
        }

        /// <summary>
        /// 常量色探针（csharp-render-shader-constants 任务 3.2）：与 `ProbeRender` 同形但**独立**的
        /// 开关（`CASCADED_CSHARP_CONSTCOLOR_PROBE`）与调用标记 —— 两个探针在同一进程的全量顺序里
        /// 各自执行一次、互不消耗。未启用时不创建任何 GPU 工作。
        /// </summary>
        private static void ProbeConstantColor()
        {
            if (s_constantColorProbeCalled || !ConstantColorProbeEnabled)
            {
                return;
            }
            s_constantColorProbeCalled = true;
            if (!s_renderTablesBound)
            {
                BindRenderInterfaces();
            }
            if (!s_renderTablesBound || s_system == null || s_renderBackend == null)
            {
                s_lastError = "常量色探针：后端 + 五张目标类型表没有全部绑定（或 IWindowSystem 未绑定），拒绝执行";
                LogLine("[托管侧 常量色] " + s_lastError);
                return;
            }
            UserScript.OnConstantColorProbe(s_system, s_renderBackend);
            LogLine($"[脚本 常量色] OnConstantColorProbe 调用 #{UserScript.ConstantColorProbeCount}：" +
                    UserScript.LastConstantColorSummary);
            LogLine(UserScript.LastConstantColorReadings);
        }

        /// <summary>
        /// 结构化缓冲探针（csharp-render-structured-buffer 任务 3.1）：与 `ProbeConstantColor` 同形但
        /// **独立**的开关（`CASCADED_CSHARP_SB_PROBE`）与调用标记 —— 三个渲染探针在同一进程的全量顺序里
        /// 各自执行一次、互不消耗。未启用时不创建任何 GPU 工作。
        /// </summary>
        private static void ProbeStructuredBuffer()
        {
            if (s_structuredBufferProbeCalled || !StructuredBufferProbeEnabled)
            {
                return;
            }
            s_structuredBufferProbeCalled = true;
            if (!s_renderTablesBound)
            {
                BindRenderInterfaces();
            }
            if (!s_renderTablesBound || s_system == null || s_renderBackend == null)
            {
                s_lastError = "结构化缓冲探针：后端 + 五张目标类型表没有全部绑定（或 IWindowSystem 未绑定），拒绝执行";
                LogLine("[托管侧 结构化缓冲] " + s_lastError);
                return;
            }
            UserScript.OnStructuredBufferProbe(s_system, s_renderBackend);
            LogLine($"[脚本 结构化缓冲] OnStructuredBufferProbe 调用 #{UserScript.StructuredBufferProbeCount}：" +
                    UserScript.LastStructuredBufferSummary);
            LogLine(UserScript.LastStructuredBufferReadings);
        }

        /// <summary>
        /// 纹理采样探针（csharp-render-texture-sampling 任务 3.2）：与 `ProbeStructuredBuffer` 同形但
        /// **独立**的开关（`CASCADED_CSHARP_TEX_PROBE`）与调用标记 —— 四个渲染探针在同一进程的全量顺序里
        /// 各自执行一次、互不消耗。未启用时不创建任何 GPU 工作。
        /// </summary>
        private static void ProbeTexture()
        {
            if (s_textureProbeCalled || !TextureProbeEnabled)
            {
                return;
            }
            s_textureProbeCalled = true;
            if (!s_renderTablesBound)
            {
                BindRenderInterfaces();
            }
            if (!s_renderTablesBound || s_system == null || s_renderBackend == null)
            {
                s_lastError = "纹理采样探针：后端 + 五张目标类型表没有全部绑定（或 IWindowSystem 未绑定），拒绝执行" +
                              (s_renderBindError.Length == 0 ? string.Empty : "；绑定失败原因：" + s_renderBindError);
                LogLine("[托管侧 纹理] " + s_lastError);
                return;
            }
            UserScript.OnTextureProbe(s_system, s_renderBackend);
            LogLine($"[脚本 纹理] OnTextureProbe 调用 #{UserScript.TextureProbeCount}：" +
                    UserScript.LastTextureSummary);
            LogLine(UserScript.LastTextureReadings);
        }

        /// <summary>
        /// 场景用例开关（csharp-scene-foundation 3.2）：只在 `CASCADED_CSHARP_SCENE_PROBE=1` 时启用。
        /// 这是**用例驱动**，不是产品路径：生产脚本自己调 `SceneRuntime.Register` 注册场景。
        /// </summary>
        private static bool SceneProbeEnabled =>
            Environment.GetEnvironmentVariable("CASCADED_CSHARP_SCENE_PROBE") == "1";

        /// <summary>
        /// 场景探针（csharp-scene-foundation 3.2）：与四个渲染探针同形的**独立**开关，但每帧都进
        /// （生命周期钩子的计数要跨帧递增，不能只跑一次）。未启用时零行为。
        /// </summary>
        private static void RunSceneProbe()
        {
            if (!SceneProbeEnabled)
            {
                return;
            }
            if (!s_renderTablesBound)
            {
                BindRenderInterfaces();
            }
            if (!s_renderTablesBound || s_renderBackend == null || s_window == null)
            {
                s_lastError = "场景探针：后端 + 五张目标类型表没有全部绑定（或 IWindow 未绑定），拒绝执行" +
                              (s_renderBindError.Length == 0 ? string.Empty : "；绑定失败原因：" + s_renderBindError);
                LogLine("[托管侧 场景] " + s_lastError);
                return;
            }
            SceneNS.SceneProbe.Step();
        }

        /// <summary>最近一次失败原因（供引擎侧在诊断里带上）；成功时为空串。</summary>
        public static string LastError => s_lastError;
        /// <summary>
        /// 把最近一次失败原因拷给引擎（`csharp-window-creation` 任务 2.7）。返回写入的字节数，
        /// 0 表示没有错误。没有这个导出，引擎侧的 LastError() 永远读到空串 ——
        /// 所有「托管侧报错 ⇒ 测试变红」的判据都会恒绿（实测过）。
        /// </summary>
        [System.Runtime.InteropServices.UnmanagedCallersOnly]
        public static int GetLastError(byte* dst, int cap)
        {
            if (dst == null || cap <= 0 || s_lastError.Length == 0)
            {
                return 0;
            }
            byte[] bytes = System.Text.Encoding.UTF8.GetBytes(s_lastError);
            int count = bytes.Length < cap - 1 ? bytes.Length : cap - 1;
            for (int index = 0; index < count; ++index)
            {
                dst[index] = bytes[index];
            }
            dst[count] = 0;
            return count;
        }

        private static void LogVia(EngineApiMirror* api, string text)
        {
            if (api == null || api->Log == null)
            {
                return;
            }

            byte[] utf8 = System.Text.Encoding.UTF8.GetBytes(text);
            fixed (byte* pointer = utf8)
            {
                api->Log(2, pointer, (ulong)utf8.Length);
            }
        }

        private static void LogLine(string text)
        {
            if (s_api == null || s_api->Log == null)
            {
                return;
            }

            byte[] utf8 = System.Text.Encoding.UTF8.GetBytes(text);
            fixed (byte* pointer = utf8)
            {
                s_api->Log(0, pointer, (ulong)utf8.Length);
            }
        }

        /// <summary>
        /// 编辑器服务 / 探针的日志出口（editor-window-panel）：统一走宿主的托管日志桥，
        /// 这样 `[编辑器 读数]` / `[编辑器 探针]` 行与既有探针读数落在同一份测试日志里。
        /// </summary>
        internal static void LogFromEditor(string text)
        {
            LogLine(text);
        }

        /// <summary>
        /// 场景断言 / 场景运行时的日志出口（csharp-scene-foundation）：与编辑器那条同形 ——
        /// 统一走宿主日志桥，`[场景 断言]` / `[托管 读数] probe=` 行才和既有探针读数落在同一份测试日志里。
        /// </summary>
        internal static void LogFromScene(string text)
        {
            LogLine(text);
        }

        /// <summary>
        /// 游戏侧（`GameScripts.dll`，经 <see cref="EngineLog"/>）的日志出口（unified-content-resource-model
        /// 1.2）：与编辑器 / 场景两条同形 —— 统一走宿主日志桥；同时在测试设了读数文件时把这一行也记进
        /// 读数文件（C++ 用例读它，不依赖 headless 的 stdout 重定向）。
        /// </summary>
        internal static void LogFromGame(string text)
        {
            LogLine(text);
            GameAssembly.NoteGameLog(text);
        }

        /// <summary>
        /// 关闭顺序的逐步读数（任务 3.1）：同时走宿主日志与 stderr —— 关闭发生在各测试自己的日志文件
        /// 已关闭之后，只写宿主日志的话这一串顺序在进程输出里看不到。
        /// </summary>
        private static void LogShutdownStep(string step)
        {
            string text = "[托管侧 关闭顺序] " + step;
            LogLine(text);
            Console.Error.WriteLine(text);
            Console.Error.Flush();
        }
    }
}
