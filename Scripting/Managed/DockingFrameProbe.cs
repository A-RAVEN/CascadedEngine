using System;
using System.Globalization;
using System.IO;
using System.Text;
using Scripting.Generated.Bindings;
using Scripting.Generated.Bindings.GraphicsBackend;
using Scripting.Generated.Bindings.ImguiDisplay;

namespace Scripting.Managed
{
    /// <summary>
    /// imgui-docking-sceneview 的 C# 帧回调探针（2.1 相位 / 3.1 docking 布局 / 5.1 SceneView demo）。
    ///
    /// 门控：`CASCADED_IMGUI_DOCKING_PROBE` = 读数文件路径（不设 = Tick 零行为，生产不受影响）。
    /// 行为由 `CASCADED_IMGUI_DOCKING_PROBE_MODE` 选：
    ///   * `marker`   —— OnFrame 只写相位标记（2.1 相位序列用例）；
    ///   * `windows`  —— OnFrame 画四个具名窗口（3.1 docking 布局用例；C++ 侧读窗矩形）；
    ///   * `scene`    —— OnFrame 渲当帧动态场景 + 调 SceneView（5.1 绿态）；
    ///   * `late`     —— OnFrame 只调 SceneView、不渲（红态②：ImGui 采样到旧帧），
    ///                   之后 C++ 用 `..._RENDER_NOW=1` 再 Tick 一次补渲当帧颜色；
    ///   * `norender` —— 只把一张全零纹理交给 SceneView（红态①：中心零 / RT 空哈希）；
    ///   * `two-scenes` —— 5.2 绿态：同帧调 `SceneView("SceneView",0,texA)` 与
    ///                    `SceneView("SceneView2",1,texB)`，两张独立外部纹理各渲一种当帧色（A 偏红、B 偏蓝）；
    ///   * `two-scenes-shared` —— 5.2 红态构造：第二个 SceneView 故意传第一张纹理（两窗共用一张 RT）；
    ///   * `two-scenes-windows` —— 5.2 交互截图用：双 SceneView 之外再画其余三个面板。
    ///   * `floating-scene` —— 多原生窗口测试：已 dock 的 `SceneView`（id=0）之外再画
    ///                    `SceneView Float`（id=7，标题不在 DockBuilder 分配名单里、自己的外部纹理、绿系当帧色）。
    ///                    浮窗位置由 C++ 侧测试门控 `CASCADED_IMGUI_DOCKING_FLOAT_VIEWPORT` 在 Begin 前设定：
    ///                    在主视口外 → ImGui 为它建独立平台视口（次级 OS 窗口）；放回主视口内 → 合并回去；
    ///   * `floating-scene-windows` —— 同上的交互截图版（再画其余三个面板，让主窗布局整屏可见）。
    ///
    /// 反向注册（design D1）：第一次 Tick 里取 IImGuiUI 反向函数表、`IImGuiUIBindings.Create` 造强句柄，
    /// 把句柄写进读数文件（`ui_handle=`）；C++ 用反向表的 `ResolveImpl(句柄)` 取代理指针，再注入
    /// `IMGUIContext::SetFrameCallback`。**OnFrame 只在 C++ 驱动门控帧时被调**（主线程）。
    ///
    /// 两侧共享的帧号 = OnFrame 调用序号（`tick`）；C++ 侧同样按调用序号写相位行，合成可核。
    /// </summary>
    internal static unsafe class DockingFrameProbe
    {
        internal const string ReadingsVariable = "CASCADED_IMGUI_DOCKING_PROBE";
        internal const string ModeVariable = "CASCADED_IMGUI_DOCKING_PROBE_MODE";
        internal const string TraceVariable = "CASCADED_IMGUI_DOCKING_TRACE";
        internal const string RenderNowVariable = "CASCADED_IMGUI_DOCKING_PROBE_RENDER_NOW";

        /// <summary>SceneView 的窗口名（与 C++ DockBuilder 的分配键、用例读数逐字相同）。</summary>
        internal const string SceneViewWindow = "SceneView";

        /// <summary>5.2 第二个 SceneView 的窗口名（C++ 侧同名常量 kSceneView2Window）。</summary>
        internal const string SceneView2Window = "SceneView2";

        /// <summary>
        /// 多原生窗口测试的浮动 SceneView 窗口名：**故意不在** C++ DockBuilderDockWindow 的分配名单里，
        /// 所以它保持浮动；C++ 测试门控把它的位置设到主视口矩形之外，ImGui 会给它建独立平台视口
        /// （次级 OS 窗口）。C++ 侧逐字同名常量见 IMGUIContext.cpp 的 kSceneViewFloatWindow。
        /// </summary>
        internal const string SceneViewFloatWindow = "SceneView Float";

        /// <summary>浮动 SceneView 的 scene id（C++ 侧按 id=7 读内容区矩形 oracle）。</summary>
        internal const int SceneViewFloatId = 7;

        private static IImGui s_imgui;
        private static IImGuiUISurface s_ui;
        private static DockingSceneTarget s_scene;
        private static DockingSceneTarget s_scene2;
        private static DockingSceneTarget s_sceneFloat;
        private static GPUTexture s_zeroTexture;
        private static int s_onFrameTicks;
        private static bool s_initialized;
        private static string s_bindError = string.Empty;
        /// <summary>场景纹理里当前装的是第几帧颜色（0 = 从没渲过）。</summary>
        private static int s_lastRenderedFrame;

        /// <summary>实现类：C# 侧唯一被 C++ 每帧调用的反向回调。</summary>
        private sealed class DockingUI : ImGuiUIBase
        {
            public override void OnFrame()
            {
                if (Environment.GetEnvironmentVariable(ModeVariable) == "throw-void")
                    throw new InvalidOperationException("reverse-void sentinel");
                if (Environment.GetEnvironmentVariable(ModeVariable) == "throw-unreadable")
                    throw new UnreadableProbeException();
                ++s_onFrameTicks;
                Write("tick", s_onFrameTicks);
                AppendTrace(s_onFrameTicks);
                string mode = Environment.GetEnvironmentVariable(ModeVariable) ?? "marker";
                try
                {
                    RunMode(mode);
                    // 「本次 OnFrame 完整跑完」的标记：只有 RunMode 不抛才写。C++ 5.2 判据用它确认读数
                    // 文件里的矩形/句柄是本帧的新值，而不是 OnFrame 中途异常/提前返回后留下的旧值。
                    Write("onframe_done", s_onFrameTicks);
                }
                catch (Exception ex)
                {
                    // 场景探针把绘制失败写入本帧读数。
                    Write("probe_error", "OnFrame 异常：" + ex.GetType().Name + ":" + ex.Message);
                }
            }

            /// <summary>按模式画本帧内容；异常由 `OnFrame` 统一兜住并写进读数文件。</summary>
            private static void RunMode(string mode)
            {
                switch (mode)
                {
                    case "marker":
                        break;
                    case "windows":
                        DrawWindows();
                        break;
                    case "scene":
                        RenderSceneForTicks(s_onFrameTicks, false);
                        SubmitSceneView(s_onFrameTicks, s_scene);
                        break;
                    case "scene_windows":
                        // 截图用（6.2）：场景用彩色三角形（showcase），并画出其余三个面板让布局整屏可见。
                        RenderSceneForTicks(s_onFrameTicks, false, true);
                        SubmitSceneView(s_onFrameTicks, s_scene);
                        DrawWindow("Hierarchy");
                        DrawWindow("Inspector");
                        DrawWindow("Console");
                        break;
                    case "two-scenes":
                        // 5.2 绿态：两张独立外部纹理、两种当帧色、同帧两个 SceneView。
                        RenderTwoScenes(s_onFrameTicks, false);
                        break;
                    case "two-scenes-shared":
                        // 5.2 红态：第二个 SceneView 故意传第一张纹理（两窗共用一张 RT）。
                        RenderTwoScenes(s_onFrameTicks, true);
                        break;
                    case "two-scenes-windows":
                        // 5.2 交互截图：双 SceneView（纯色区分你我）+ 其余三个面板，让整屏布局可见。
                        RenderTwoScenes(s_onFrameTicks, false);
                        DrawWindow("Hierarchy");
                        DrawWindow("Inspector");
                        DrawWindow("Console");
                        break;
                    case "floating-scene":
                        // 多原生窗口测试：docked SceneView + 主视口外的浮动 SceneView（自己的外部纹理）。
                        RenderFloatingScene(s_onFrameTicks);
                        break;
                    case "floating-scene-windows":
                        // 多原生窗口的交互截图：再画其余三个面板，让主窗里的 docking 布局整屏可见。
                        RenderFloatingScene(s_onFrameTicks);
                        DrawWindow("Hierarchy");
                        DrawWindow("Inspector");
                        DrawWindow("Console");
                        break;
                    case "late":
                        // 红态②：本帧**不渲**，交给 C++ 采样的是纹理里上一帧的内容。
                        EnsureScene();
                        Write("rendered_frame", 0);
                        Write("rendered_rgba", "0,0,0,0");
                        Write("scene_passes", 0);
                        Write("texture_frame", s_lastRenderedFrame);
                        SubmitSceneView(s_onFrameTicks, s_scene);
                        break;
                    case "norender":
                        // 红态①：一张从没渲过的全零纹理（场景 pass 0）。
                        Write("rendered_frame", 0);
                        Write("rendered_rgba", "0,0,0,0");
                        Write("scene_passes", 0);
                        Write("texture_frame", 0);
                        SubmitSceneView(s_onFrameTicks, null);
                        break;
                    default:
                        Write("probe_error", "未知模式：" + mode);
                        break;
                }
            }
        }

        /// <summary>`IImGui` 表面 + 反向 `IImGuiUI` 表面的小包装（避免名字与生成类型混淆）。</summary>
        private sealed class IImGuiUISurface
        {
            internal IImGui ImGui;
            internal DockingUI Implementation;
            internal ulong Handle;
        }

        /// <summary>宿主每帧调用一次；读数文件没设时立即返回（生产零行为）。</summary>
        internal static void Tick(EngineApiMirror* api)
        {
            string path = Environment.GetEnvironmentVariable(ReadingsVariable);
            if (string.IsNullOrEmpty(path) || api == null)
            {
                return;
            }
            if (!s_initialized)
            {
                try
                {
                    Initialize(api);
                }
                catch (Exception ex)
                {
                    Write("probe_error", ex.GetType().Name + ":" + ex.Message);
                    return;
                }
            }
            if (s_ui == null || s_ui.ImGui == null)
            {
                return;
            }
            string mode = Environment.GetEnvironmentVariable(ModeVariable) ?? "marker";
            if (mode == "late" &&
                Environment.GetEnvironmentVariable(RenderNowVariable) == "1")
            {
                // 红态②的补渲：C++ 在 ImGui 图执行完之后调这次 Tick，把当帧颜色写进纹理。
                RenderSceneForTicks(s_onFrameTicks, true);
            }
        }

        private static void Initialize(EngineApiMirror* api)
        {
            BindInterface(api, EngineApiBindings.ImguiDisplay__ImGuiInterfaceId, "IImGui",
                table => IImGuiBindings.Bind(table), out void* imguiInstance);
            s_imgui = new IImGui(new IImGuiLease { Self = imguiInstance });
            BindInterface(api, EngineApiBindings.ImguiDisplay__ImGuiUIInterfaceId, "IImGuiUI",
                table => IImGuiUIBindings.Bind(table), out _);

            s_ui = new IImGuiUISurface { ImGui = s_imgui, Implementation = new DockingUI() };
            s_ui.Handle = IImGuiUIBindings.Create(s_ui.Implementation);
            Write("ui_handle", s_ui.Handle);
            if (Environment.GetEnvironmentVariable(ModeVariable) == "reverse-void")
            {
                Write("second_ui_handle", IImGuiUIBindings.Create(new DockingUI()));
            }
            Write("ui_created", 1);
            Write("bind_error", s_bindError.Length == 0 ? "-" : s_bindError);
            s_initialized = true;
            Host.LogFromEditor("[docking 探针] IImGui 表面 + IImGuiUI 反向实现已建（句柄 " + s_ui.Handle + "）");
        }

        /// <summary>按需建场景纹理（只有 mode=scene / 红态② 需要后端与渲染目标）。</summary>
        private static bool EnsureScene()
        {
            return EnsureTarget(ref s_scene);
        }

        /// <summary>5.2：按需建第二张场景纹理（mode=two-scenes / two-scenes-windows 用）。</summary>
        private static bool EnsureScene2()
        {
            return EnsureTarget(ref s_scene2);
        }

        /// <summary>多原生窗口测试：按需建浮窗自己的第三张场景纹理（mode=floating-scene* 用）。</summary>
        private static bool EnsureSceneFloat()
        {
            return EnsureTarget(ref s_sceneFloat);
        }

        /// <summary>按需建某个场景目标的纹理；失败原因写读数文件。</summary>
        private static bool EnsureTarget(ref DockingSceneTarget target)
        {
            if (target != null && target.Ready)
            {
                return true;
            }
            ScriptRenderBackend backend = Host.DockingRenderBackend();
            if (backend == null)
            {
                Write("probe_error", "渲染后端糖层取不到（CRenderBackend 表未绑定）");
                return false;
            }
            if (target == null)
            {
                target = new DockingSceneTarget(backend);
            }
            string error;
            if (!target.EnsureSize(DockingSceneTarget.InitialSize, DockingSceneTarget.InitialSize, out error))
            {
                Write("probe_error", error);
                return false;
            }
            return true;
        }

        // 指针不能做泛型类型参数（CS0306），所以这里用自定义委托而不是 `Action<byte*>`。
        private delegate void BindTableDelegate(byte* table);

        private static void BindInterface(EngineApiMirror* api, uint interfaceId, string name, BindTableDelegate bind,
            out void* instance)
        {
            instance = null;
            uint size = api->GetInterfaceApi(interfaceId, null, EngineApiBindings.TableVersion, 0, null, null);
            if (size == 0)
            {
                throw new InvalidOperationException("取 " + name + " 函数表失败：编号 " + interfaceId +
                                                    " 没有登记（kBindingPolicies / 登记表缺行？）");
            }
            byte* table = stackalloc byte[(int)size];
            // CS0212：`out` 参数是"未固定表达式"，不能直接 `&instance`；先取局部变量的地址，再把值写回。
            // （Host.BindRenderInterfaces 用的也是局部 `void* backendInstance` 这条口径。）
            void* instanceLocal = null;
            uint written = api->GetInterfaceApi(interfaceId, null, EngineApiBindings.TableVersion, size, table,
                &instanceLocal);
            instance = instanceLocal;
            if (written != size || (name == "IImGui" && instance == null))
            {
                throw new InvalidOperationException("取 " + name + " 函数表失败：写入 " + written + " / " + size +
                                                    " 字节，实例 " + ((long)instance));
            }
            bind(table);
        }

        private static void RenderSceneForTicks(int tick, bool lateRender, bool showcase = false)
        {
            if (!EnsureScene())
            {
                return;
            }
            DockingSceneColor.ForFrame(tick, out byte red, out byte green, out byte blue);
            string error;
            if (!s_scene.Render(red, green, blue, showcase, out error))
            {
                Write("probe_error", error);
                return;
            }
            Write("rendered_frame", tick);
            Write("rendered_rgba", red + "," + green + "," + blue + ",255");
            Write("scene_passes", 1);
            Write("scene_frames", s_scene.RenderFrames);
            Write("rt_width", s_scene.Width);
            Write("rt_height", s_scene.Height);
            Write("rt_handle", TextureHandle(s_scene.Texture));
            s_lastRenderedFrame = tick;
            if (lateRender)
            {
                Write("late_render", tick);
            }
        }

        private static void SubmitSceneView(int tick, DockingSceneTarget target)
        {
            GPUTexture texture = target != null && target.Ready ? target.Texture : ZeroTexture();
            if (texture == null)
            {
                Write("probe_error", "没有可显示的纹理（零纹理创建失败）");
                return;
            }
            SceneViewRect rect = s_imgui.SceneView(SceneViewWindow, 0, texture);
            // 先把**本帧实际显示**的纹理描述符取下来：下面的 EnsureSize 会 Dispose 掉这张旧纹理
            // （m_Texture 被替换），之后再调 `texture.GetDescriptor()` 会抛 ObjectDisposedException。
            GPUTextureDescriptor descriptor = texture.GetDescriptor();
            // 设计 D3：C# 用返回的活窗内容区矩形在**下一帧**对齐 RT 尺寸（首帧尺寸滞后一帧可接受）。
            if (target != null && target.Ready)
            {
                int width = (int)Math.Round(rect.width);
                int height = (int)Math.Round(rect.height);
                if (width > 0 && height > 0 && (width != target.Width || height != target.Height))
                {
                    string error;
                    if (!target.EnsureSize(width, height, out error))
                    {
                        Write("probe_error", error);
                    }
                    else
                    {
                        Write("rt_resize", width + "x" + height);
                    }
                }
            }
            Write("rect", rect.x.ToString("F2", CultureInfo.InvariantCulture) + "," +
                          rect.y.ToString("F2", CultureInfo.InvariantCulture) + "," +
                          rect.width.ToString("F2", CultureInfo.InvariantCulture) + "," +
                          rect.height.ToString("F2", CultureInfo.InvariantCulture));
            Write("scene_index", 0);
            Write("tick_rect", tick);
            // 本帧**实际显示**的是哪张纹理（红态① 是零纹理，不能沿用上一帧场景纹理的句柄）。
            Write("displayed_texture", target != null && target.Ready ? 1 : 0);
            Write("rt_width_displayed", descriptor.width);
            Write("rt_height_displayed", descriptor.height);
            Write("rt_handle", TextureHandle(texture));
        }

        /// <summary>
        /// 5.2 双 SceneView：两张互相独立的外部 GPUTexture 各渲一种帧号驱动的颜色（A 偏红、B 偏蓝，
        /// 任何帧都互异），同一帧各调一次 SceneView。
        /// <paramref name="sharedTexture"/> = true 是红态构造：第二个 SceneView 故意传第一张纹理
        /// （两窗共用一张 RT；此时不建也不渲第二张纹理）。
        /// </summary>
        private static void RenderTwoScenes(int tick, bool sharedTexture)
        {
            if (!EnsureScene())
            {
                return;
            }
            if (!sharedTexture && !EnsureScene2())
            {
                return;
            }
            DockingSceneColor.ForFrameViewA(tick, out byte redA, out byte greenA, out byte blueA);
            DockingSceneColor.ForFrameViewB(tick, out byte redB, out byte greenB, out byte blueB);
            string error;
            if (!s_scene.Render(redA, greenA, blueA, false, out error))
            {
                Write("probe_error", error);
                return;
            }
            int passesB = 0;
            if (!sharedTexture)
            {
                if (!s_scene2.Render(redB, greenB, blueB, false, out error))
                {
                    Write("probe_error", error);
                    return;
                }
                passesB = 1;
            }
            Write("two_scenes_shared", sharedTexture ? 1 : 0);
            Write("rendered_frame0", tick);
            Write("rendered_rgba0", redA + "," + greenA + "," + blueA + ",255");
            Write("scene_passes0", 1);
            Write("rendered_frame1", sharedTexture ? 0 : tick);
            Write("rendered_rgba1", sharedTexture ? "0,0,0,0" : redB + "," + greenB + "," + blueB + ",255");
            Write("scene_passes1", passesB);
            GPUTexture textureA = s_scene.Texture;
            SubmitTwoSceneView(tick, 0, SceneViewWindow, textureA, s_scene);
            // 共用一张 RT 的语义：第一个 SceneView 提交完再取第一张纹理（若这一帧按新矩形重建过，
            // 取到的是重建后的对象；旧 wrapper 已 Dispose，不能再作 SceneView 入参）。
            GPUTexture textureB = sharedTexture ? s_scene.Texture : s_scene2.Texture;
            SubmitTwoSceneView(tick, 1, SceneView2Window, textureB, sharedTexture ? null : s_scene2);
        }

        /// <summary>
        /// 5.2：调一次 SceneView（窗口名/场景 id 各自独立），写带 index 后缀的结构化读数：
        /// 返回矩形、本帧实际显示的纹理尺寸、读回用的 RT 句柄/尺寸。
        /// </summary>
        private static void SubmitTwoSceneView(int tick, int index, string title, GPUTexture texture,
            DockingSceneTarget resizeTarget)
        {
            SceneViewRect rect = s_imgui.SceneView(title, index, texture);
            // 先把本帧实际显示的纹理描述符取下来：下面的 EnsureSize 会 Dispose 旧纹理（m_Texture 被替换），
            // 之后再对同一个 wrapper 调 `texture.GetDescriptor()` 会抛 ObjectDisposedException，把 OnFrame
            // 中途打断（5.2 实测：打断后读数文件留着上一帧的旧句柄，C++ ResolveHandle 解析成空）。
            GPUTextureDescriptor descriptor = texture.GetDescriptor();
            // 与单 SceneView 同一口径：用返回矩形在下一帧对齐 RT 尺寸。
            if (resizeTarget != null && resizeTarget.Ready)
            {
                int width = (int)Math.Round(rect.width);
                int height = (int)Math.Round(rect.height);
                if (width > 0 && height > 0 && (width != resizeTarget.Width || height != resizeTarget.Height))
                {
                    string error;
                    if (!resizeTarget.EnsureSize(width, height, out error))
                    {
                        Write("probe_error", error);
                    }
                    else
                    {
                        Write("rt_resize" + index, width + "x" + height);
                    }
                }
            }
            Write("rect" + index, rect.x.ToString("F2", CultureInfo.InvariantCulture) + "," +
                                  rect.y.ToString("F2", CultureInfo.InvariantCulture) + "," +
                                  rect.width.ToString("F2", CultureInfo.InvariantCulture) + "," +
                                  rect.height.ToString("F2", CultureInfo.InvariantCulture));
            Write("scene_index" + index, index);
            Write("tick_rect" + index, tick);
            // 本帧实际显示的是传进 SceneView 的那张纹理（共用 RT 红态下 index=1 与 index=0 相同）。
            Write("displayed_texture" + index, 1);
            Write("rt_width_displayed" + index, descriptor.width);
            Write("rt_height_displayed" + index, descriptor.height);
            // 读回用句柄取"目标当前纹理"：判据帧不会重建（预热已对齐），它就是本帧渲染进的那张；
            // 万一这一帧按新矩形重建失败，目标已 Dispose 旧纹理，绝不把已释放的旧句柄写给 C++（写 0，
            // 让 C++ 侧以"句柄为 0"明确报错，而不是拿悬空句柄解析出别的对象）。
            GPUTexture current = resizeTarget != null ? (resizeTarget.Ready ? resizeTarget.Texture : null) : texture;
            if (current == null)
            {
                Write("rt_width" + index, 0);
                Write("rt_height" + index, 0);
                Write("rt_handle" + index, 0UL);
            }
            else
            {
                GPUTextureDescriptor currentDescriptor = current.GetDescriptor();
                Write("rt_width" + index, currentDescriptor.width);
                Write("rt_height" + index, currentDescriptor.height);
                Write("rt_handle" + index, TextureHandle(current));
            }
        }

        private static ulong TextureHandle(GPUTexture texture)
        {
            return texture == null ? 0UL : (ulong)(long)texture.Token;
        }

        /// <summary>
        /// 多原生窗口测试（C++ 的 `TestImGuiMultiViewport`）：同帧画两个 SceneView —— 已 dock 的
        /// `SceneView`（id=0，帧号色）与不在 DockBuilder 分配名单里的 `SceneView Float`（id=7，自己的
        /// 外部纹理、绿系帧号色）。浮窗的位置由 C++ 侧门控
        /// `CASCADED_IMGUI_DOCKING_FLOAT_VIEWPORT` 在 Begin 之前设定：在主视口之外时 ImGui 会为它建
        /// 独立平台视口（次级 OS 窗口），放回主视口内则合并回主视口 —— 本方法只负责渲染与提交。
        /// </summary>
        private static void RenderFloatingScene(int tick)
        {
            if (!EnsureScene())
            {
                return;
            }
            if (!EnsureSceneFloat())
            {
                return;
            }
            DockingSceneColor.ForFrame(tick, out byte red, out byte green, out byte blue);
            DockingSceneColor.ForFrameViewFloat(tick, out byte floatRed, out byte floatGreen, out byte floatBlue);
            string error;
            if (!s_scene.Render(red, green, blue, false, out error))
            {
                Write("probe_error", error);
                return;
            }
            if (!s_sceneFloat.Render(floatRed, floatGreen, floatBlue, false, out error))
            {
                Write("probe_error", error);
                return;
            }
            Write("rendered_frame", tick);
            Write("rendered_rgba", red + "," + green + "," + blue + ",255");
            Write("scene_passes", 1);
            Write("float_rendered_frame", tick);
            Write("float_rendered_rgba", floatRed + "," + floatGreen + "," + floatBlue + ",255");
            Write("float_scene_passes", 1);
            // 主 docked SceneView（沿用既有键 rect / rt_width / rt_handle 等）。
            SubmitSceneView(tick, s_scene);
            // 浮动 SceneView（id=7、自己的外部纹理；读数键统一 float_ 前缀）。
            SubmitFloatingSceneView(tick, SceneViewFloatId, SceneViewFloatWindow, s_sceneFloat);
        }

        /// <summary>
        /// 浮窗 SceneView 的读数：与主 docked 窗口的键分开（C++ 侧各自核对矩形与像素），并写
        /// `float_rt_handle` / `float_rt_width` / `float_rt_height` 证明它用的是另一张外部纹理。
        /// 尺寸对齐口径与 `SubmitTwoSceneView` 相同：用返回矩形在下一帧对齐 RT 尺寸。
        /// </summary>
        private static void SubmitFloatingSceneView(int tick, int sceneId, string title, DockingSceneTarget target)
        {
            SceneViewRect rect = s_imgui.SceneView(title, sceneId, target.Texture);
            // 先取本帧实际显示的纹理描述符：下面的 EnsureSize 会 Dispose 旧纹理。
            GPUTextureDescriptor descriptor = target.Texture.GetDescriptor();
            int width = (int)Math.Round(rect.width);
            int height = (int)Math.Round(rect.height);
            if (width > 0 && height > 0 && (width != target.Width || height != target.Height))
            {
                string error;
                if (!target.EnsureSize(width, height, out error))
                {
                    Write("probe_error", error);
                }
                else
                {
                    Write("float_rt_resize", width + "x" + height);
                }
            }
            Write("float_rect", rect.x.ToString("F2", CultureInfo.InvariantCulture) + "," +
                              rect.y.ToString("F2", CultureInfo.InvariantCulture) + "," +
                              rect.width.ToString("F2", CultureInfo.InvariantCulture) + "," +
                              rect.height.ToString("F2", CultureInfo.InvariantCulture));
            Write("float_scene_index", sceneId);
            Write("float_rect_frame", tick);
            Write("float_rt_width_displayed", descriptor.width);
            Write("float_rt_height_displayed", descriptor.height);
            // 句柄取"目标当前纹理"（不写已 Dispose 的旧句柄；重建失败时写 0 让 C++ 明确报错）。
            GPUTexture current = target.Ready ? target.Texture : null;
            if (current == null)
            {
                Write("float_rt_width", 0);
                Write("float_rt_height", 0);
                Write("float_rt_handle", 0UL);
            }
            else
            {
                GPUTextureDescriptor currentDescriptor = current.GetDescriptor();
                Write("float_rt_width", currentDescriptor.width);
                Write("float_rt_height", currentDescriptor.height);
                Write("float_rt_handle", TextureHandle(current));
            }
        }

        /// <summary>红态①的零纹理：可读回的全零纹理，场景从未渲染（RT 哈希 = 零哈希）。</summary>
        private static GPUTexture ZeroTexture()
        {
            if (s_zeroTexture != null)
            {
                return s_zeroTexture;
            }
            ScriptRenderBackend backend = Host.DockingRenderBackend();
            if (backend == null)
            {
                return null;
            }
            s_zeroTexture = DockingProbeSupport.CreateReadableZeroTexture(backend, "DockingZeroScene", 8u, 8u);
            if (s_zeroTexture == null)
            {
                Write("probe_error", "零纹理创建失败：" + backend.GetLastError());
                return null;
            }
            Write("zero_texture", 1);
            return s_zeroTexture;
        }

        private static void DrawWindows()
        {
            DrawWindow("Hierarchy");
            DrawWindow("Inspector");
            DrawWindow("Console");
            DrawWindow(SceneViewWindow);
        }

        private static void DrawWindow(string title)
        {
            bool open = s_imgui.Begin(title, 0);
            if (open)
            {
                s_imgui.Text("docking frame probe");
            }
            s_imgui.End();
        }

        private static void Write(string key, object value)
        {
            string path = Environment.GetEnvironmentVariable(ReadingsVariable);
            if (string.IsNullOrEmpty(path))
            {
                return;
            }
            string text = key + "=" + Convert.ToString(value, CultureInfo.InvariantCulture) + "\n";
            try
            {
                File.AppendAllText(path, text, new UTF8Encoding(false));
            }
            catch (Exception)
            {
                // 读数文件写不进去不影响引擎行为；C++ 侧读不到会自己报"没有读数"。
            }
        }

        /// <summary>
        /// 相位行与 C++ 的 `TraceFramePhase` 同一格式。**共享帧号取自 C++**：C++ 在调 OnFrame 之前把
        /// 本帧调用序号写进 `CASCADED_IMGUI_DOCKING_FRAME_INDEX`（C++ 的独立标记），C# 只把它抄进相位行；
        /// `tick` 是 C# 自己被调的次数（用来核对两侧计数一致）。
        /// </summary>
        private static void AppendTrace(int tick)
        {
            string path = Environment.GetEnvironmentVariable(TraceVariable);
            if (string.IsNullOrEmpty(path))
            {
                return;
            }
            string frameIndexText = Environment.GetEnvironmentVariable("CASCADED_IMGUI_DOCKING_FRAME_INDEX");
            int frameIndex = tick;
            if (!string.IsNullOrEmpty(frameIndexText) && int.TryParse(frameIndexText, out int parsed))
            {
                frameIndex = parsed;
            }
            try
            {
                File.AppendAllText(path,
                    "frame=0 call=" + frameIndex + " phase=onframe-csharp tick=" + tick + "\n",
                    new UTF8Encoding(false));
            }
            catch (Exception)
            {
                // 同上：读数失败不影响引擎行为。
            }
        }
    }
}
