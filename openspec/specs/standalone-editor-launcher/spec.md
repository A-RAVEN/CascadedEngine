# standalone-editor-launcher Specification

## Purpose
定义项目无关、维度无关的独立编辑器可执行入口 `CascadedEditor.exe` 的命令行契约、可选 `EditorProject.json` 项目自声明默认场景/程序集自动解析、双后端（Vulkan/D3D12）无头冒烟与有序关停清理，以及仅使用公开引擎模块接口的封装边界。

## Requirements

### Requirement: 维度无关的独立编辑器可执行入口与命令行参数契约

仓库 MUST 通过默认构建产出独立、项目无关且维度无关的可执行程序 `CascadedEditor.exe`（位于构建输出 `bin/` 目录），脱离 `GPUBackendTester.exe` 直接启动完整的 ImGui + CEF 编辑器界面，并支持 `--project`、`--project-manager`、`--scene`、`--assembly`、`--backend`（`vulkan`/`d3d12`）、`--width`/`--height`、`--headless` 与 `--help` 参数；未传 `--project` 且未传 `--headless`（或显式传入 `--project-manager`）时进入内置 ImGui 工程管理器模式；引擎启动器 MUST NOT 硬编码任何 3D 示例工程或物理包依赖；在未显式配置诊断环境变量时 MUST 在纯净默认态流畅运行，按真实帧间隔驱动 `ImGui::GetIO().DeltaTime`，优先加载更新的 `EditorProject.json` `gameAssembly` 并原子放弃过旧 `ReloadRelease`（含 `.shLib`），交互可见窗模式默认启用 VSync 限帧与最小化节流，并在退出日志输出 `boundFrames`、`steadyMaxFrameMs` 与 `steadyP95FrameMs` 指标；对无头模式省略 `--project` 且未传 `--project-manager`、非法参数、不支持的后端或缺失的工程目录 MUST 输出明确诊断并非零退出。

#### Scenario: 纯净环境 2D/3D 双后端 35 帧稳态启动、原子新鲜度与低日志输出
- **WHEN** 在剥离全部 `CASCADED_*` 环境变量的纯净环境中，分别以 `--headless 35` 在 Vulkan 与 D3D12 上启动 `Samples/TwoPass2D` 与 `Samples/PhysicsSandbox3D`
- **THEN** 两者均以退出码 0 正常结束，启动期间 0 可见窗、0 焦点抢占，`boundFrames=35`，`steadyMaxFrameMs` 与每帧日志增量达标，`Samples/PhysicsSandbox3D` 自动打开 `Scenes/Sandbox.scene` 且 0 次无故后台重编，退出后 0 残留进程且 0 临时目录泄漏

#### Scenario: 无头缺失目标参数、非法后端与缺失工程路径的明确拒绝
- **WHEN** 启动 `CascadedEditor.exe` 时传入 `--headless 4` 但既未传 `--project` 也未传 `--project-manager`，或传入不存在的 `--project` 路径或未知的 `--backend` 名称
- **THEN** 进程以非零退出码终止，并在标准错误输出点名具体错误原因与参数用法

### Requirement: 项目自声明初始场景自动打开与封装边界

编辑器宿主与托管壳 MUST 支持通过 CLI `--scene` 或项目根 `EditorProject.json` 自动打开指定工程内的 `.scene` 文件并在 SceneView / Hierarchy / Inspector 中呈现；当指定的初始场景不存在时 MUST 输出可读诊断而不崩溃；`Editor/` 目标 MUST 仅使用公开引擎模块接口，不得包含 `Test/` 目录私有代码、测试探针宏或 3D/物理包依赖。

#### Scenario: 缺失初始场景的安全降级与封装检查
- **WHEN** 启动 `CascadedEditor.exe --project Samples/TwoPass2D --scene Missing.scene --headless 5`，以及运行全仓 `Tools/check_interface_encapsulation.py`
- **THEN** 编辑器正常启动、记录可读错误诊断并有序退出 0 而不崩溃，且接口封装检查报告 0 违规
