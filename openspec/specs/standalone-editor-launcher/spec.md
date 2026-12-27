# standalone-editor-launcher Specification

## Purpose
定义项目无关、维度无关的独立编辑器可执行入口 `CascadedEditor.exe` 的命令行契约、可选 `EditorProject.json` 项目自声明默认场景/程序集自动解析、双后端（Vulkan/D3D12）无头冒烟与有序关停清理，以及仅使用公开引擎模块接口的封装边界。

## Requirements

### Requirement: 维度无关的独立编辑器可执行入口与命令行参数契约

仓库 MUST 通过默认构建产出独立、项目无关且维度无关的可执行程序 `CascadedEditor.exe`（位于构建输出 `bin/` 目录），脱离 `GPUBackendTester.exe` 直接启动完整的 ImGui + CEF 编辑器界面，并支持 `--project`（必填）、`--scene`、`--assembly`、`--backend`（`vulkan`/`d3d12`）、`--width`/`--height`、`--headless` 与 `--help` 参数；引擎启动器 MUST NOT 硬编码任何 3D 示例工程或物理包依赖；对省略 `--project`、非法参数、不支持的后端或缺失的工程目录 MUST 输出明确诊断并非零退出。

#### Scenario: 纯 2D 项目与 3D 物理项目在双后端上的无头冒烟启动
- **WHEN** 在 Vulkan 与 D3D12 后端上分别运行 `CascadedEditor.exe --project Samples/TwoPass2D --backend <backend> --headless 5`，以及（在 `Samples/PhysicsSandbox3D` 已构建后）运行 `CascadedEditor.exe --project Samples/PhysicsSandbox3D --backend <backend> --headless 5`
- **THEN** 两者均以退出码 0 正常结束，启动期间不弹出可见窗口、不抢占焦点，日志确认 ImGui 编辑器壳就绪且 SceneView 完成渲染帧；其中 `Samples/PhysicsSandbox3D` 自动按其 `EditorProject.json` 打开 `Scenes/Sandbox.scene`，`Samples/TwoPass2D` 在零 Jolt/3D 依赖下独立运行，退出后无残留子进程

#### Scenario: 缺失必填参数、非法后端与缺失工程路径的明确拒绝
- **WHEN** 启动 `CascadedEditor.exe` 时省略 `--project`、传入不存在的 `--project` 路径或未知的 `--backend` 名称
- **THEN** 进程以非零退出码终止，并在标准错误输出点名具体错误原因与参数用法

### Requirement: 项目自声明初始场景自动打开与封装边界

编辑器宿主与托管壳 MUST 支持通过 CLI `--scene` 或项目根 `EditorProject.json` 自动打开指定工程内的 `.scene` 文件并在 SceneView / Hierarchy / Inspector 中呈现；当指定的初始场景不存在时 MUST 输出可读诊断而不崩溃；`Editor/` 目标 MUST 仅使用公开引擎模块接口，不得包含 `Test/` 目录私有代码、测试探针宏或 3D/物理包依赖。

#### Scenario: 缺失初始场景的安全降级与封装检查
- **WHEN** 启动 `CascadedEditor.exe --project Samples/TwoPass2D --scene Missing.scene --headless 5`，以及运行全仓 `Tools/check_interface_encapsulation.py`
- **THEN** 编辑器正常启动、记录可读错误诊断并有序退出 0 而不崩溃，且接口封装检查报告 0 违规
