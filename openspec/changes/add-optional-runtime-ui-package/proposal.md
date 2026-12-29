## Why

CascadedEngine 已具备 3D 物理与角色控制（`Packages/Jolt`）、自由/第三人称相机（`Packages/Math3D`）、内嵌 `Game` 视口（`ED-04`）与独立可选音效引擎包（`Packages/Audio`），但仍缺少与编辑器 ImGui/CEF 解耦、面向 2D/3D 游戏的**运行时 GUI（HUD、暂停菜单、设置面板）**能力。参照 `Packages/Jolt` 与 `Packages/Audio` 的独立可选包模式，基于 MIT 协议的 `RmlUi`（轻量纯 C++ 保留模式 HTML/CSS 子集引擎，无浏览器内核/无 JS 引擎、原生支持 Flexbox、九宫格、FreeType 中文排版、CSS 动画、MVVM 数据绑定与热重载，且对人机/Agent 声明式协作高度友好）构建 `Packages/RuntimeUI`，在不侵入默认引擎构建的前提下，为项目提供跨 Vulkan/D3D12 双后端、零跨进程延迟的游戏内界面方案。

## What Changes

- **独立可选包 `Packages/RuntimeUI`（默认构建零耦合）**：
  - 新增 `Packages/RuntimeUI/CMakeLists.txt`，通过 CMake `FetchContent` 拉取 `RmlUi`（MIT）与 `FreeType`（FTL）构建 `CascadedRuntimeUiNative.dll`（第三方源码缓存在 `out/runtimeui/_deps/`，不入库，零修改根 `CMakeLists.txt`）；
  - 实现与图形后端解耦的 `Rml::RenderInterface` / `Rml::SystemInterface` / `Rml::FileInterface`（含路径穿越防护、RmlUi 诊断日志透传、保留式 `CompileGeometry` 脏更新缓存、裁剪矩形 `Scissor`、2D/4x4 CSS `transform` 与 `stb_image` / FreeType 纹理上传），以稳定 POD C ABI 导出每帧绘制命令列表、增量资源上传表、事件回调与 MVVM 数据模型接口；
  - 新增 `Packages/RuntimeUI/Cascaded.RuntimeUI.csproj`（产出 `Cascaded.RuntimeUI.dll`），提供托管运行时 `RuntimeUiContext`、`RuntimeUiDataModel`（MVVM 双向数据绑定 + 事件命令）、`RuntimeUiGpuRenderer`（仅通过公开 `ViewportFrame.Graph`/`Color`/`Device` 录制透明混合叠层 `RenderPass`，自动兼容 Vulkan/D3D12 双后端与 2D/3D 工程）、`.rml`/`.rcss` 热重载监控、资产浏览器创建模板（`UI / RML Document`、`UI / RCSS Stylesheet`）以及 `[SceneComponent("ui.document")]` 场景组件。
- **引擎侧极窄维度无关补线（仅 1 处托管传递，零 C++ ABI/后端变更）**：
  - 在 `Scripting.Managed` 的 `ImGuiEditorShell.DrawGameView()` → `GameSession.Render()` → `RenderViewport.Draw()` 链路透传 `Game` 视口的 `SceneViewRect`（按当前渲染目标分辨率等比映射指针坐标），使 `ViewportPurpose.Game` 的 `ViewportFrame.Navigation` 能收到与 `Preview` 相同契约的指针、点击、滚轮与 `Esc`（`CancelPressed`）输入；无 UI 工程完全不受影响。
- **示例项目按需接入（`Samples/PhysicsSandbox3D`）**：
  - 通过 `Samples/PhysicsSandbox3D/build.py` 按需编入 `Packages/RuntimeUI`（`TwoPass2D`、`Empty` 与引擎默认构建零依赖）；
  - 新增项目侧 UI 着色器 `CAResources/Shaders/RuntimeUi.slang`、游戏内 HUD 与 `Esc` 暂停/音量设置菜单（`CAResources/UI/SandboxHud.rml` / `SandboxHud.rcss`），实时显示角色速度/接地状态/键位提示，并通过 MVVM 滑块实时联动 `Packages/Audio` 总线音量（Master/SFX/BGM）及继续/重置按钮，正确执行 UI 捕获与玩法输入隔离。
- **离线原生与双后端 GPU 像素/交互验收套件**：
  - 新增 `Test/RuntimeUI/RuntimeUiNativeTests.cpp`（脱离窗口/GPU 的 RmlUi 布局、九宫格、Scissor、MVVM 数据绑定、事件派发、路径穿越与异常诊断单测）及托管/GPU 离屏双后端像素读回测试（验证 HUD 绘制、悬停/点击状态切换、暂停菜单切换、输入隔离与 `Dispose` 零资源泄漏）。

## Non-goals

- **不将 `RmlUi` 或 `FreeType` 纳入默认引擎构建或根 `CMakeLists.txt`**，也不提交任何第三方库源码或超大中文字体文件到 Git。
- **不替换编辑器自身的 ImGui / CEF 面板体系**；`Packages/RuntimeUI` 仅服务于游戏运行时视口（`Game` 视口与未来独立游戏窗口）。
- **不修改 `RenderInterface` / Vulkan / D3D12 原生渲染后端代码或 CodeGen 绑定表**；所有 UI 绘制均走既有公开 `GPUGraph` / `RenderPass` / `CPipelineStateObject` / `DrawCall.Scissor` 契约。
- **不实现浏览器级完整 Web 标准**（不做 JavaScript 引擎、CSS Grid、`backdrop-filter`、Canvas/SVG/视频标签或独立可视化 UI 拖拽编辑器）。
- **不耦合 `Packages/RuntimeUI` 与 `Packages/Audio` / `Packages/Jolt`**；三者同为平级可选包，仅在 `Samples/PhysicsSandbox3D` 项目脚本中按需组合联动。

## Capabilities

### New Capabilities
- `optional-runtime-ui`: 独立可选的 `Packages/RuntimeUI` 运行时 GUI 包契约——覆盖独立构建隔离、RmlUi 保留模式几何/纹理/裁剪渲染命令导出、无后端侵入的 `GPUGraph` 叠层绘制、FreeType 字体加载与中文回退、MVVM 双向数据绑定与事件路由、视口输入捕获与玩法输入隔离、`.rml`/`.rcss` 资产模板与热重载，以及离线原生 + 双后端 GPU 确定性验收。

### Modified Capabilities
<!-- 无既有规范需求变更；`ImGuiEditorShell` -> `GameSession` 透传 `ViewportNavigation` 沿用既有 `ViewportFrame.Navigation` 公开契约，不改变已有场景/编辑器验收要求。 -->

## Impact

- **新增目录与文件**：`Packages/RuntimeUI/`（`CMakeLists.txt`、`native/*`、`*.cs`、`Cascaded.RuntimeUI.csproj`、`README.md` 含支持 CSS 速查表）、`Test/RuntimeUI/`、`Samples/PhysicsSandbox3D/CAResources/UI/` 与 `CAResources/Shaders/RuntimeUi.slang`。
- **极小范围修改**：
  - `Scripting/Managed/GameSession.cs` 与 `Scripting/Managed/Editor/ImGuiEditorShell.cs`（透传 `Game` 视口 `SceneViewRect` 到 `ViewportFrame.Navigation`，零破坏既有签名）；
  - `Samples/PhysicsSandbox3D/build.py`、`Cascaded.Game.csproj`、`SandboxProject.cs`、`SandboxRenderer.cs`；
  - `.gitignore`（忽略 `/Test/RuntimeUI/**/bin/`、`/Test/RuntimeUI/**/obj/` 等本地生成物）与 `docs/ROADMAP.md`。
- **隔离保证**：根 `CMakeLists.txt`、`Interface/`、`VulkanRenderBackendNew/`、`D3D12RenderBackend/`、`Samples/TwoPass2D/`、`Samples/Empty/` 及默认引擎构建输出目录 `out/build/*/bin/` 保持零 `RuntimeUI`/`RmlUi`/`FreeType` 依赖与零新增 DLL。
