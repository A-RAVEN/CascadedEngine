## Context

CascadedEngine 的架构原则是将领域设施下沉为独立可选包（`Packages/Math3D`、`Packages/Jolt`、`Packages/Audio`），保持引擎核心与默认构建对 2D/3D/物理/音频/运行时 UI 的零强制耦合。当前编辑器使用原生 ImGui + CEF（资产浏览器），而面向游戏玩家的**运行时 GUI** 仍属空缺。

经与用户对齐选型：
- 采用 **MIT 协议的 `RmlUi`（6.x）+ `FreeType`** 作为 `Packages/RuntimeUI` 底层，完全不含浏览器内核或 JS 引擎，编译后为轻量单 DLL；
- 声明式 `.rml` + `.rcss`（游戏向 HTML/CSS 子集）+ 原生 MVVM 数据绑定既满足游戏 HUD/菜单的美术表现与响应式布局需求，也对人工与 Agent 迭代极其友好；
- 渲染完全走引擎既有公开 `GPUGraph` / `RenderPass` / `CPipelineStateObject` / `DrawCall.Scissor` 契约，不改任何原生图形后端代码即可在 Vulkan 与 D3D12 双后端一致运行。

## Goals / Non-Goals

**Goals:**
1. **彻底的包隔离**：`Packages/RuntimeUI`（`CMakeLists.txt` + `Cascaded.RuntimeUI.csproj`）独立构建，默认引擎构建、`Samples/TwoPass2D`、`Samples/Empty`、根 `CMakeLists.txt`、`Packages/Audio`、`Packages/Jolt` 均对其零依赖。
2. **后端无关的保留模式渲染桥**：原生层 `CascadedRmlRenderInterface` 缓存已编译几何与纹理，按帧导出轻量 POD 绘制命令列表与增量上传/释放表；托管层 `RuntimeUiGpuRenderer` 在 `ViewportFrame.Graph` 上录制单次透明叠层 `RenderPass`，自动适配 Vulkan/D3D12。
3. **安全、零重入的 MVVM 与事件契约**：原生存储数据模型变量并通过轮询事件队列（`ca_ui_poll_events`）把动作与双向变量变更安全递交给 C#，杜绝跨 P/Invoke 重入与托管异常穿界。
4. **完备的中文排版、路径沙箱与诊断透传**：静态链接 FreeType，支持项目字体与 Windows 系统 CJK 字体回退；自定义 `Rml::FileInterface` 拦截目录穿越；`Rml::SystemInterface::LogMessage` 透传 CSS/RML 语法错误避免静默失效。
5. **无缝的 `Game` 视口输入路由与玩法输入隔离**：在 `Scripting.Managed` 内以 1 处极窄维度无关补线将 `Game` 视口的 `SceneViewRect`（按目标分辨率等比缩放指针坐标）透传至 `ViewportFrame.Navigation`，UI 捕获指针或模态菜单打开时屏蔽角色/相机操作。
6. **端到端可验证闭环**：覆盖纯 CPU 离线原生单测（无窗口/无 GPU）+ 双后端离屏 GPU 像素读回测试 + `Samples/PhysicsSandbox3D` 实装（HUD + Esc 暂停/音量设置菜单联动 `Packages/Audio`）+ 编辑器双门禁回归。

**Non-Goals:**
- 不替换编辑器自身 ImGui/CEF 壳层，不把 `RmlUi`/`FreeType` 源码或超大字体文件提交进 Git。
- 不修改 `Interface/RenderInterface`、`VulkanRenderBackendNew`、`D3D12RenderBackend` 或 CodeGen 绑定表。
- 不引入浏览器 JS 引擎或完整 Web CSS（如 Grid、`backdrop-filter`），不在本次实现可视化 UI 拖拽设计器。

## Decisions

### Decision 1：第三方依赖管理与静态合并（`RmlUi 6.0` + `FreeType 2.13.3` + `stb_image`）
- **决策**：在 `Packages/RuntimeUI/CMakeLists.txt` 中通过 `FetchContent` 拉取 `RmlUi`（tag `6.0`，`RMLUI_BACKEND=none`、`RMLUI_FONT_ENGINE=freetype`、`RMLUI_SAMPLES=OFF`、`RMLUI_TESTS=OFF`、`BUILD_SHARED_LIBS=OFF`）与 `FreeType`（tag `VER-2-13-3`，关闭 zlib/bzip2/png/harfbuzz/brotli，`BUILD_SHARED_LIBS=OFF`），并复用或按需拉取 `stb_image.h`，全部静态链接进单个 `CascadedRuntimeUiNative.dll`。`Samples/PhysicsSandbox3D/build.py` 自动探测 `out/runtimeui/_deps/` 缓存实现离线重复构建。
- **替代方案**：使用系统 vcpkg 或动态链接 `freetype.dll` + `rmlui.dll`。放弃原因：多 DLL 部署脆弱且强迫开发者配置全局 vcpkg，与 `Packages/Jolt`/`Packages/Audio` 一致的自包含 `FetchContent` 模式最稳妥。

### Decision 2：RmlUi 进程全局初始化的引用计数保护
- **决策**：RmlUi 的 `Rml::Initialise()` / `Rml::Shutdown()` 为进程全局单例。原生桥内部以 `std::mutex` + 引用计数管理全局初始化与反初始化，并将 `SystemInterface` / `FileInterface` / `RenderInterface` 实现为线程安全的路由器（在 `ca_ui_update` / `ca_ui_render` / `ca_ui_load_document` 期间绑定当前活跃 `ca_ui_context_t`），允许同一进程中顺序或并发创建/销毁多个独立 `RuntimeUiContext`（例如多视口、热重载重建与测试套件）而不触发全局状态冲突。
- **替代方案**：每个 Context 直接调用 `Rml::Initialise`/`Shutdown`。放弃原因：多 Context 或测试重入时必然触发二次初始化失败或野指针崩溃。

### Decision 3：预乘 Alpha 统一与 32 字节标准顶点格式
- **决策**：
  - RmlUi 6.x 的顶点颜色与 FreeType 字形图集默认使用**预乘 Alpha**；`LoadTexture`（经 `stb_image` 加载的 PNG/JPG）在上传前于原生侧统一执行 `RGB = RGB * A / 255` 预乘转换，使文字、九宫格与图片在 `RuntimeUiGpuRenderer` 中共享唯一混合态（`SrcColor=One, DstColor=OneMinusSrcAlpha, SrcAlpha=One, DstAlpha=OneMinusSrcAlpha`），消除抗锯齿边缘黑边。
  - 原生导出顶点采用 32 字节结构 `ca_ui_vertex_t { float x, y; float r, g, b, a; float u, v; }`（对应引擎在双后端均已充分验证的 `eR32G32_SFloat` / `eR32G32B32A32_SFloat` / `eR32G32_SFloat`），避免 `R8G8B8A8_UNORM` 顶点解包在 Slang/Vulkan/D3D12 间的格式歧义。
  - 每条 `ca_ui_draw_cmd_t` 导出 `geometry_id`、`texture_id`（`0` 表示绑定内置 1×1 白纹理）、`translation_xy`、`has_transform` + `transform_4x4[16]` 及经 `[0, width] × [0, height]` 严密裁切后的 `scissor_xywh`（零面积绘制在原生侧直接跳过，防止图形验证层报非法 Scissor）。

### Decision 4：通过 `GPUGraph` 公开契约实现后端无关叠层渲染
- **决策**：`RuntimeUiGpuRenderer` 在 C# 侧缓存 `Gfx.GPUBuffer`（按 `geometry_id`）和 `Gfx.GPUTexture`（按 `texture_id` + 1×1 共享白纹理），每帧先通过 `using var upload = Gfx.GPUGraph.Create()` 合并上传新增/脏几何与纹理（纹理上传后调用 `upload.Finalize(imageHandle, ETextureAccessType.eSampled)`，经 `frame.Device.ExecuteGraphWithResult(upload)` 提交；不调用被禁用的 `frame.Device.CreateRecordingGraph()`），再在 `frame.Graph` 上追加 `RenderPass.New(frame.Color, AttachmentConfig.Create(EAttachmentLoadOp.eLoad, EAttachmentStoreOp.eStore))`（基于 `ScriptRenderGraph.CreatePipelineStates()` 显式关闭深度读写与背面剔除、启用预乘 Alpha 混合），绑定 `Shaders/RuntimeUi` 录制绘制。
- **Vulkan Scissor 粘滞规避**：实测 `VulkanGraphExecutor` 仅在 `DrawCall` 显式带 `Scissor` 时下发 `vkCmdSetScissor` 且后续未设 `Scissor` 的绘制不会自动恢复全屏；因此 `RuntimeUiGpuRenderer` **对每一条 UI `DrawCall` 始终显式调用 `.Scissor(x, y, width, height)`**（未启用裁剪时显式传入 `(0, 0, (int)frame.Width, (int)frame.Height)`），确保 Vulkan 与 D3D12 行为完全一致。
- **坐标对齐校验**：`VulkanGraphExecutor` 已采用负高度视口，Vulkan 与 D3D12 共用统一 NDC（`(-1, +1)` 左上角、`(+1, -1)` 右下角）、纹理 UV（`(0, 0)` 左上角）与左上原点 `Scissor`；仍在双后端离屏像素读回测试中做显式断言防回归。

### Decision 5：无重入轮询式 MVVM 与事件队列（替代反向回调）
- **决策**：C# 通过 `RuntimeUiDataModelBuilder` 声明强类型变量（`float` / `int` / `bool` / `string`）与事件名，在加载 `.rml` 前绑定到 RmlUi `DataModelConstructor`；原生侧用 `BindFunc` 读写内部槽位，每当用户交互修改双向绑定变量或触发 `data-event-*` 时，向该 Context 的有界队列推入 `ca_ui_event_t`。C# 在 `RuntimeUiContext.Update()` 尾部统一调用 `ca_ui_poll_events` 分发回调。
- **替代方案**：向 C++ 传入 `UnmanagedCallersOnly` / Delegate 回调在 `ProcessMouseButtonUp` 期间同步回调 C#。放弃原因：易发生 C# → C++ → C# 重入死锁与托管异常穿越原生栈 UB。

### Decision 6：`Game` 视口输入透传与玩法隔离
- **决策**：
  - 复用既有 `ViewportFrame.Navigation`（`ViewportNavigation` 结构已包含 `PointerX/Y`、`Wheel`、`Hovered`、`Focused`、`LeftPressed/Down/Released/Clicked`、`RightHeld`、`CancelPressed(Esc)`），仅在 `ImGuiEditorShell.DrawGameView()` 将 `s_lastGameRect` 传入 `GameSession.Render(..., navigation)` → `RenderViewport.Draw(...)`（独立窗与编辑态预览传 `default` 零变更）。
  - **信箱（Letterbox）精确坐标换算**：`IMGUIContext::DrawExternalTextureInCurrentWindow(..., fitInside=true)` 返回给 C# 的 `rect.width/height` 是未信箱化的窗口可用区 `avail`，而 `rect.pointerX/Y` 相对于居中缩放后的实际图像左上角 `drawPos`；因此 `ImGuiEditorShell.DrawGameView()` 复用与 `IMGUIContext.cpp` 一致的 `fitInside` 公式算出实际绘制尺寸 `(drawW, drawH)`，再将 `pointerX/Y` 映射到 `[0, texW] × [0, texH]`（含除零保护与超界清除 `Hovered`），确保 `Free / 16:9 / 16:10 / 4:3 / 1280x720` 所有预设下点击命中精准无偏差。
  - `RuntimeUiContext` 同时提供显式输入注入方法（`SendMouseMove`/`SendMouseButton`/`SendMouseWheel`/`SendKey`/`SendTextInput`）与 `FeedViewportNavigation(ViewportNavigation)` 适配器，并暴露 `IsPointerOverInteractive`（通过 RmlUi `GetHoverElement()` 判断指针是否在非透明/可交互 UI 元素上，而非穿透到根 `<body>` 背景）与 `BlocksGameplayInput`，使工程侧能精确区分“点击 HUD/菜单”与“正常操控角色”。
  - **沙盒确定性与尺寸约束**：`TestPhysicsSandbox3D` 在 `480×320` 分辨率校验两次试玩首帧像素逐字节一致（`playStart1 == playStart2`）且保留足够天空/场景像素；因此 `SandboxHud` 保持首帧完全确定性（无系统时钟/无未重置动画）且布局紧凑。

### Decision 7：包内文档、资产模板、热重载与 C ABI 安全红线
- **资产与场景集成**：`GameScriptVersion.Discover` 仅扫描 `GameScripts.dll` 而不自动扫描外部可选包，因此 `Packages/RuntimeUI` 参照 `Packages/Audio` 提供显式注册入口 `UiSceneComponents.Register(registry)`（注册 `[SceneComponent("ui.document")]`）与 `UiAssetCreators.Register()`/`Unregister()`（向 `AssetTypeCapabilities` 注册 `UI / RML Document` 与 `UI / RCSS Stylesheet`，由工程在 `RegisterSceneComponents` 中调用，天然兼容热重载 `Stage/ActivateStage` 与独立单元测试）；提供非阻塞文件修改监控（轮询 `.rml`/`.rcss` `LastWriteTimeUtc` + 字节哈希）实现编辑态/试玩期样式热重载。
- **安全边界（复用 `AUD-01` 复审经验）**：
  - 所有分配/IO/RmlUi 调用的 `extern "C"` 入口统一 `try/catch`，绝不让 C++ 异常跨界；
  - `CascadedRmlFileInterface` 对所有相对路径做规范化前缀校验，拦截 `..` 穿越与绝对路径越狱；
  - `Packages/RuntimeUI/README.md` 附带精简的「RmlUi 支持 CSS 属性与 MVVM 速查表」，降低人工与 Agent 编写 `.rml`/`.rcss` 踩坑率。

## Risks / Trade-offs

- **[Risk] 首次 CMake 构建需从 GitHub 拉取 `RmlUi` 与 `FreeType` 源码，受网络环境波动影响** → Mitigation：构建脚本支持检测 `out/runtimeui/_deps/{rmlui-src,freetype-src,stb-src}` 自动走本地离线源，并固定确定性 Git Tag + `GIT_SHALLOW TRUE`。
- **[Risk] Vulkan 与 D3D12 在正交投影 Y 轴或 Scissor 原点上可能存在翻转差异** → Mitigation：使用与现有 `TwoPass2D`/`ViewportCopy` 统一的 NDC 约定，并在测试套件中对同一 UI 文档（左上角红块 + 右下角蓝块 + 裁剪区）在 Vulkan 与 D3D12 双后端做离屏像素读回断言，直接锁定两后端像素一致。
- **[Risk] 极简项目无随仓中文字体时，中文 HUD 可能显示方块** → Mitigation：`RuntimeUiContext` 支持显式加载项目内 `.ttf`/`.otf`/`.ttc`，同时提供可选的 Windows 系统字体回退（按序探测 `msyh.ttc` / `simhei.ttf` / `segoeui.ttf` / `arial.ttf`），零仓库体积膨胀。
- **[Risk] `ImGuiEditorShell.DrawGameView()` 的 `s_lastGameRect` 是在提交 Image 后回填的，存在 1 帧滞后** → Mitigation：与 `SceneView` 既有机理一致，且仅在 `Game` 视口可见且聚焦时透传；在缩放/切换宽高比预设时按上一帧 `rect.width/height` 做好除零保护并夹紧坐标到 `[0, width] × [0, height]`。
- **[Risk] 透明背景的根 `<body>` 如果占满全屏，朴素命中检测会误把所有鼠标点击当成“被 UI 拦截”** → Mitigation：通过 RmlUi `GetHoverElement()` 检查命中元素链（忽略 `pointer-events: none` 与根 `body` 容器，或依据元素是否有交互属性/可见背景），同时允许模态菜单显式设置 `ModalOpen = true` 拦截全部玩法输入。

## Migration Plan

1. 按 `tasks.md` 顺序落地 `Packages/RuntimeUI`（原生 C++20 桥 + 托管运行时/渲染器/组件/资产创建器）与 `Test/RuntimeUI` 离线原生单测。
2. 补齐 `ImGuiEditorShell` → `GameSession` 的 `Game` 视口 `ViewportNavigation` 透传，并保持既有 `TwoPass2D` / `Empty` / `Mesh3D` 零行为变更。
3. 在 `Samples/PhysicsSandbox3D` 中接入 `Shaders/RuntimeUi.slang`、`UI/SandboxHud.rml` / `.rcss` 与 `SandboxProject` / `SandboxRenderer` 联动（含与 `AUD-01` 音量的 MVVM 双向绑定）。
4. 跑通默认引擎双配置构建（确认零 UI DLL）、`RuntimeUiNativeTests`、双后端离屏 UI 像素读回测试、`TestPhysicsSandbox3D`、接口封装校验以及静默 + 真桌面 `--interactive` 双门禁，随后独立双复审收口。
5. 回滚策略：`Packages/RuntimeUI` 完全自包含，移除 `Samples/PhysicsSandbox3D` 引用与 `GameSession` 1 处透传即可 100% 无损回退。
