## 1. 独立包骨架与原生 RmlUi 渲染/系统/文件桥（Packages/RuntimeUI）

- [x] 1.1 [US1] 新增 `Packages/RuntimeUI/CMakeLists.txt`（独立于根 `CMakeLists.txt`，通过 `FetchContent` 拉取 MIT 协议 `RmlUi` 6.0、`FreeType` VER-2-13-3 与 `stb` 并静态合并为单一 `CascadedRuntimeUiNative.dll`，开启 `CA_RUNTIME_UI_TESTS` 独立原生测试开关），并更新 `.gitignore` 忽略 `/Test/RuntimeUI/**/bin/` 与 `/Test/RuntimeUI/**/obj/`。
- [x] 1.2 [US2] 定义稳定 POD C ABI 头文件 `Packages/RuntimeUI/native/RuntimeUiNativeApi.h`（覆盖上下文创建/销毁、视口尺寸与 DPI 设置、中文字体加载、文档加载/卸载/显隐、MVVM 数据模型变量与轮询事件队列、鼠标/滚轮/键盘/文本输入、悬停交互元素查询、增量几何/纹理上传与释放表、绘制命令表与诊断日志提取）。
- [x] 1.3 [US2] 实现 `Packages/RuntimeUI/native/RuntimeUiBridge.cpp`：包含引用计数保护的 `Rml::Initialise`/`Shutdown`、带路径穿越沙箱校验的 `CascadedRmlFileInterface`、捕获警告/错误诊断的 `CascadedRmlSystemInterface`、支持预乘 Alpha 统一（`stb_image` + FreeType 图集）与 `CompileGeometry` 脏缓存及严格视口钳制 `Scissor` 的 `CascadedRmlRenderInterface`、无重入 MVVM 数据模型与事件轮询队列，且所有 `extern "C"` 入口均加 `try/catch` 防护。

## 2. 托管运行时、GPUGraph 叠层渲染器与资产集成（Cascaded.RuntimeUI）

- [x] 2.1 [US3] 新增 `Packages/RuntimeUI/Cascaded.RuntimeUI.csproj`（引用 `Scripting.Managed` 与 `Cascaded.AssetGenerator`）及 P/Invoke 安全封装 `RuntimeUiNative.cs`、`RuntimeUiContext.cs`、`RuntimeUiDataModel.cs`（强类型 MVVM 双向绑定与事件分发、系统/项目字体加载与 `.rml`/`.rcss` 热重载监控）。
- [x] 2.2 [US3] 实现图形后端无关的 `Packages/RuntimeUI/RuntimeUiGpuRenderer.cs`：仅使用公开 `ViewportFrame.Graph` / `Color` / `Device` 契约缓存 VB/IB 与 RGBA8 纹理（含 1×1 白纹理回退），通过 `GPUGraph.Create()` + `upload.Finalize(imageHandle, ETextureAccessType.eSampled)` + `frame.Device.ExecuteGraphWithResult(upload)` 单批上传新增/脏资源并回收已释放 ID，在 `frame.Graph` 上录制 `AttachmentConfig.Create(EAttachmentLoadOp.eLoad, EAttachmentStoreOp.eStore)` 预乘 Alpha 叠层 `RenderPass`，对**每条** UI `DrawCall` 显式调用 `.Scissor(...)`（未裁剪时显式传全视口，规避 Vulkan 粘滞裁剪状态），并提供幂等 `Dispose()`。
- [x] 2.3 [P] [US4] 实现 `[SceneComponent("ui.document")]`（`Packages/RuntimeUI/UiComponents.cs` + 显式 `UiSceneComponents.Register(registry)`）与资产浏览器创建器注册（`Packages/RuntimeUI/UiAssetCreators.cs`：`UI / RML Document` `.rml`、`UI / RCSS Stylesheet` `.rcss` 的显式 `Register()`/`Unregister()`，兼容热重载与单测），并撰写 `Packages/RuntimeUI/README.md`（含 RmlUi 支持 CSS 属性与 MVVM 速查表）。

## 3. Game 视口输入透传与 3D 物理沙盒实装

- [x] 3.1 [US5] 在 `Scripting/Managed/GameSession.cs` 与 `Scripting/Managed/Editor/ImGuiEditorShell.cs` 中以维度无关方式将内嵌 `Game` 视口的 `SceneViewRect`（按与 `IMGUIContext.cpp` 一致的 `fitInside` 信箱公式计算 `(drawW, drawH)` 并等比映射到 `[0, texW] × [0, texH]`，含除零保护与超界清除 `Hovered`）透传至 `ViewportPurpose.Game` 的 `ViewportFrame.Navigation`，保持独立窗、编辑态预览与无 UI/2D 工程零回归。
- [x] 3.2 [US6] 扩展 `Samples/PhysicsSandbox3D/build.py`（自动探测 `out/runtimeui/_deps/` 离线缓存并按需构建/拷贝 `CascadedRuntimeUiNative.dll`）与 `Samples/PhysicsSandbox3D/Scripting/Game/Cascaded.Game.csproj`（按需引用 `Packages/RuntimeUI/Cascaded.RuntimeUI.csproj`）。
- [x] 3.3 [US6] 新增 `Samples/PhysicsSandbox3D/CAResources/Shaders/RuntimeUi.slang` 与 `Samples/PhysicsSandbox3D/CAResources/UI/SandboxHud.rml` / `SandboxHud.rcss`（确定性、480×320 友好的游戏内实时 HUD + `Esc` 暂停/设置菜单，支持继续/重置与 Master/SFX/BGM 音量滑块），并在 `SandboxProject.cs` / `SandboxRenderer.cs` 中显式注册 UI 组件与资产创建器，完成 MVVM 双向绑定、与 `Packages/Audio` 总线音量联动、UI 捕获/模态暂停输入隔离及试玩停止清理。

## 4. 离线原生单测、托管测试与双后端 GPU 像素读回验收

- [x] 4.1 [US2] 新增 `Test/RuntimeUI/RuntimeUiNativeTests.cpp`（脱离窗口/GPU 离线测试）：验证 Flexbox/九宫格布局与静态几何零重复上传、Scissor 越界钳制与零面积过滤、FreeType 中文字体加载与非空字形纹理生成、MVVM 双向变量读写与事件队列轮询、路径穿越拦截与非法 CSS 诊断捕获、多上下文顺序/重复创建销毁零崩溃。
- [x] 4.2 [US3] 新增 `Test/RuntimeUI/RuntimeUiPackageTests/` 独立托管单测套件（MVVM、热重载、损坏样式诊断、资产模板创建与重复 `Dispose`），并新增零引擎构建耦合的按需双后端 GPU 离屏像素读回测试（`Test/RuntimeUI/RuntimeUiGpuFixture/` + `GPUBackendTester` 非默认按需用例 `TestRuntimeUiGpu`，仅运行时加载 `CASCADED_GAME_ASSEMBLY`）：验证 Vulkan 与 D3D12 上左上红块/右下蓝块坐标一致（无 Y 翻转）、预乘 Alpha 混合、Scissor 裁剪内外像素（及后续非裁剪绘制恢复全视口）、交互点击状态切换与 `Dispose()` 零泄漏。
- [x] 4.3 [US6] 补齐端到端验证与双门禁：默认引擎双配置构建（`RelWithDebInfo` 与 `Debug`，确认 `out/build/*/bin/` 零 UI DLL）、`Tools/check_interface_encapsulation.py`（双配置）、`Tools/check_assets.py --project Samples/PhysicsSandbox3D`、`CoreTests`、`GameInputTests`、双后端 `TestPhysicsSandbox3D`、`Tools/run_gpu_regression.py`、纯净环境静默门禁与双后端真桌面 `--interactive` 门禁（含查看截图），并执行全仓编译验证 `build.bat` 直至 BUILD SUCCESSFUL。
