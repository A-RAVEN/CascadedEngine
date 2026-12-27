# Change: Dimension-Agnostic Standalone Editor Launcher (`3D-15`)

## Why

目前完整的 ImGui + CEF 编辑器壳已经具备五窗布局、SceneView、资产浏览器、Inspector、脚本热重载与试玩窗口，但编辑器启动入口仍寄生在 `Test/GPUBackendTester` 的测试用例（`TestEditorImGuiShell` / `TestEditorAgentControl`）里。为了像真正的通用引擎一样直接打开任意 2D 或 3D 工程，需要提供一个**完全项目无关、维度无关**的独立可执行程序 `CascadedEditor.exe`——它不硬编码任何示例工程、不耦合 3D 渲染或物理包，只按 `--project <dir>` 读取目标工程自声明的配置（`EditorProject.json`）并托管该工程自己的渲染管线与脚本。

## What Changes

1. **新增独立通用产品目标 `Editor/` → `CascadedEditor.exe`**（接入顶层 `CMakeLists.txt` 默认构建，零 3D/物理依赖）：
   - 新增 `Editor/CMakeLists.txt`、`Editor/Main.cpp`，仅通过公开模块接口启动通用引擎与编辑器宿主（`ThreadManager`、`VulkanRenderBackend` / `D3D12RenderBackend`、`ShaderCompilerSlang`、`WindowSystem`、`IOManager_FS`、`CAGeneralReourceSystem`、`IMGUIContext`、`CSharpHost`、`CefWebView`），不反向依赖 `Test/GPUBackendTester`，不链接或感知 `Packages/Jolt` / `Packages/Math3D`。
   - 支持清晰、完全通用的命令行参数：
     - `--project <path>`：**必填**（除非传 `--help`），目标工程根目录（任意 2D/3D/空工程）；缺失参数、目录不存在或缺少 `CAResources` 时明确报错并非零退出，**不硬编码默认示例工程**。
     - `--scene <relative-key>`：可选，启动后自动打开的场景相对路径；未传时若工程根目录存在 `EditorProject.json` 且声明了 `defaultScene`，则采用项目自声明的默认场景，否则以空文档启动。
     - `--assembly <path>`：可选，显式指定工程 `GameScripts.dll`（未传时按顺序查找热重载发布记录 → `EditorProject.json` 声明的 `gameAssembly` → `render-fixtures/<ProjectName>/GameScripts.dll`）。
     - `--backend vulkan|d3d12`：图形后端（默认 `vulkan`；非法值明确报错并非零退出）。
     - `--width <w>` / `--height <h>`：主窗口初始尺寸（默认 `1440x900`）。
     - `--headless <N>`：无弹窗自动化冒烟帧数（仅用于 CI / 回归验证，运行 N 帧后有序关停并退出 0，不弹窗不抢焦点）。
     - `--help`：打印参数用法并退出 0。
2. **托管侧通用初始场景自动打开钩子**：
   - 在 `Scripting/Managed/Editor/ImGuiEditorShell.cs` 支持读取一次性启动配置 `CASCADED_EDITOR_INITIAL_SCENE`：当壳进入就绪态且指定 `.scene` 文件存在时，通过既有 `EditorSceneDocument.Apply(..., "open", ...)` 自动打开该场景；文件不存在时记录可读诊断但不崩溃，保持编辑器可用。
3. **2D 与 3D 项目双向自动化验收**：
   - 新增进程级验收脚本 `Tools/check_editor_launcher.py`：
     - **纯 2D 项目验证**：在 Vulkan 与 D3D12 上以 `--headless 5` 启动 `CascadedEditor.exe --project Samples/TwoPass2D`，确认无需 Jolt 或任何 3D 设施即可干净启动、渲染并有序退出（退出码 0、零弹窗、零残留子进程）。
     - **3D 物理沙盒项目验证**（项目产物就绪时）：在 Vulkan 与 D3D12 上以 `--headless 5` 启动 `CascadedEditor.exe --project Samples/PhysicsSandbox3D`，验证自动读取其 `EditorProject.json` 打开 `Scenes/Sandbox.scene` 并完成 SceneView 渲染与干净关停。
     - **负向验收**：省略 `--project`、传入不存在的 `--project`、传入非法 `--backend` 以及传入不存在的 `--scene Missing.scene`，逐项验证退出码与可读诊断。

## Impact

- Affected specs: 新增 `standalone-editor-launcher` 主规范。
- Affected code: 新增 `Editor/CMakeLists.txt`、`Editor/Main.cpp`、`Tools/check_editor_launcher.py`；修改顶层 `CMakeLists.txt`、`Scripting/Managed/Editor/ImGuiEditorShell.cs`、`docs/testing.md` 与 `docs/ROADMAP.md`。
- Interface encapsulation: `CascadedEditor.exe` 保持 100% 维度无关与项目无关，仅使用公开引擎模块接口，不引入 `Test/` 代码、测试探针宏或 3D/物理依赖；`check_interface_encapsulation.py` 保持 0 违规。
