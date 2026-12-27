# Design: Dimension-Agnostic Standalone Editor Launcher (`3D-15`)

## Context

- 现有编辑器完整运行链已在 `Test/GPUBackendTester/Main.cpp` 的 `TestEditorImGuiShell` 中得到验证，核心步骤完全维度无关：解析工程根 → 准备项目 ShaderLibrary 与 `GameScripts.dll` → 按顺序登记并 `LinkModules`（`ThreadManager` → 图形后端 → `ShaderCompilerSlang` → `WindowSystem` → `IOManager_FS` → `CAGeneralReourceSystem` → `IMGUIContext` → `CSharpHost` → `CefWebView`）→ 建主窗口并初始化 `IMGUIContext` → 驱动帧循环 → 有序关停。
- 依据 `AGENTS.md` 接口封装规范及引擎精简原则：
  - `Editor/Main.cpp` **不得** include `Test/GPUBackendTester/` 的任何头文件，也不得开启测试探针宏；
  - `Editor/Main.cpp` **不得**硬编码任何示例工程路径（如 `Samples/PhysicsSandbox3D`）或 3D 场景名，也不得依赖 `Packages/Jolt` 或 `Packages/Math3D`，确保同一个可执行文件平等服务于 2D、3D 和空工程。

## Decisions

### D1. `Editor/` 目标结构与通用 CLI 约定
- 在仓库根 `CMakeLists.txt` 增加 `add_subdirectory("Editor")`，定义可执行目标 `CascadedEditor`（输出 `out/build/<preset>/bin/CascadedEditor.exe`）。
- 仅链接核心通用引擎模块（`CACore`、`Rendering`、`ShaderBuild`、`ThreadManager`、`WindowSystem`、`IOManager_FS`、`GeneralResources`、`ShaderCompilerSlang`、`IMGUIContext`、`CSharpHost`、`CefWebView`、`VulkanRenderBackend`、`D3D12RenderBackend`）。
- 命令行选项：
  - `--project <dir>`：**必填**（除 `--help` 外），工程根目录；必须存在且包含 `CAResources/` 目录。
  - `--scene <relPath>`：可选，相对于 `<project>/CAResources/` 的 `.scene` 路径；若未传，则尝试读取 `<project>/EditorProject.json` 中的 `defaultScene` 字段；仍无则不自动打开场景（直接进入空编辑态）。
  - `--assembly <path>`：可选，覆盖工程 `GameScripts.dll` 路径。
  - `--backend <vulkan|d3d12>`：默认 `vulkan`。
  - `--width <int>` / `--height <int>`：默认 `1440` × `900`（范围校验 `[320, 7680]`）。
  - `--headless <frames>`：可选无头运行帧数（`0` 表示交互模式，持续运行至主窗口关闭；`> 0` 表示以隐藏窗口运行指定帧数后自动退出，用于自动化回归）。
  - `--help`：输出帮助文本并退出 0。

### D2. 项目自描述清单（`<project>/EditorProject.json`）与程序集解析
采用极简、可选的项目级 JSON 文件（缺失时完全不影响启动）：
```json
{
  "defaultScene": "Scenes/Sandbox.scene",
  "gameAssembly": "../../out/samples/PhysicsSandbox3D/GameScripts.dll"
}
```
启动时按以下确定性优先级定位工程 `GameScripts.dll`（完全项目无关）：
1. CLI `--assembly <path>` 或环境变量 `CASCADED_GAME_ASSEMBLY`。
2. `<project>/.cascaded/shader-reload/<backend>/current` 记录的已发布脚本与着色器包（支持热重载后重启保留最新编译版本）。
3. `<project>/EditorProject.json` 中声明的 `gameAssembly`（相对工程根目录解析）。
4. `<exe_dir>/../render-fixtures/<project_dir_name>/GameScripts.dll`（用于既有 `Samples/TwoPass2D`、`Samples/Mesh3D`、`Samples/Empty` 等工程直接开箱启动）。
5. 以上均不存在时给出清晰提示并允许以空脚本态进入编辑器（由编辑器内 `GameScriptCompiler` 按需编译）。

项目 ShaderLibrary 启动挂载：使用 `ShaderBuild` 将 `<project>/CAResources` 中的着色器编译/缓存到 `<project>/CAAssets/{Vulkan,D3D12}ShaderLibrary.shLib`，与编辑器自身的 `PresentationShaders`（`Imgui.slang` / `ViewportCopy.slang`）严格隔离。

### D3. 自动打开初始场景（`CASCADED_EDITOR_INITIAL_SCENE`）
- `CascadedEditor.exe` 解析得到非空初始场景相对路径时，设置环境变量 `CASCADED_EDITOR_INITIAL_SCENE`。
- `ImGuiEditorShell` 在首次进入就绪绘制（`s_active == true` 且 `Document.Instance == null`）时检查该变量，仅尝试一次：
  - 若目标 `.scene` 存在于当前挂载工程内容根下，调用 `ApplySceneAction(DocumentGeneration, "open", contentRoot, initialScene)` 打开场景并清空一次性标记。
  - 若不存在或格式错误，捕获异常记录到 `s_sceneError` 与日志，不中断主循环。

### D4. 有序关停与零僵尸进程
- 主循环退出条件：交互模式下 `window->WindowShouldClose()`；无头模式下 `frames >= headlessFrames`。
- 关停顺序严格遵循：
  1. 通知 `IScriptHost` 结束任何运行中的试玩会话。
  2. `GPUBackend->WaitIdle()`。
  3. 关停 `CSharpHost`（触发 `ImGuiEditorShell.Shutdown` 与 `CefPanelHost.Shutdown`）。
  4. 释放 `IMGUIContext` 与 `WindowSystem` 窗口。
  5. 反向释放 `ModuleManager` 模块，确保 CEF 子进程与工作线程在 `main()` 返回前全部退出。

## Risks / Trade-offs
- **无头模式不弹出可见窗口**：`--headless <N>` 路径确保主窗口以隐藏态运行，满足"日常自动化回归零可见窗/零抢焦点"纪律。
- **不把测试代码带进 `Editor/`**：`Editor/Main.cpp` 保持精简、产品化，不包含任何 `TestContext` 或测试断言代码；验收脚本独立放在 `Tools/check_editor_launcher.py`。
