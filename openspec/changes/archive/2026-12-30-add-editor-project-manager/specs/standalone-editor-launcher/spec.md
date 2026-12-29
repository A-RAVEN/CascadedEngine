## MODIFIED Requirements

### Requirement: 维度无关的独立编辑器可执行入口与命令行参数契约

仓库 MUST 通过默认构建产出独立、项目无关且维度无关的可执行程序 `CascadedEditor.exe`（位于构建输出 `bin/` 目录），脱离 `GPUBackendTester.exe` 直接启动完整的 ImGui + CEF 编辑器界面，并支持 `--project`、`--project-manager`、`--scene`、`--assembly`、`--backend`（`vulkan`/`d3d12`）、`--width`/`--height`、`--headless` 与 `--help` 参数；未传 `--project` 且未传 `--headless`（或显式传入 `--project-manager`）时进入内置 ImGui 工程管理器模式；引擎启动器 MUST NOT 硬编码任何 3D 示例工程或物理包依赖；在未显式配置诊断环境变量时 MUST 在纯净默认态流畅运行，按真实帧间隔驱动 `ImGui::GetIO().DeltaTime`，优先加载更新的 `EditorProject.json` `gameAssembly` 并原子放弃过旧 `ReloadRelease`（含 `.shLib`），交互可见窗模式默认启用 VSync 限帧与最小化节流，并在退出日志输出 `boundFrames`、`steadyMaxFrameMs` 与 `steadyP95FrameMs` 指标；对无头模式省略 `--project` 且未传 `--project-manager`、非法参数、不支持的后端或缺失的工程目录 MUST 输出明确诊断并非零退出。

#### Scenario: 纯净环境 2D/3D 双后端 35 帧稳态启动、原子新鲜度与低日志输出
- **WHEN** 在剥离全部 `CASCADED_*` 环境变量的纯净环境中，分别以 `--headless 35` 在 Vulkan 与 D3D12 上启动 `Samples/TwoPass2D` 与 `Samples/PhysicsSandbox3D`
- **THEN** 两者均以退出码 0 正常结束，启动期间 0 可见窗、0 焦点抢占，`boundFrames=35`，`steadyMaxFrameMs` 与每帧日志增量达标，`Samples/PhysicsSandbox3D` 自动打开 `Scenes/Sandbox.scene` 且 0 次无故后台重编，退出后 0 残留进程且 0 临时目录泄漏

#### Scenario: 无头缺失目标参数、非法后端与缺失工程路径的明确拒绝
- **WHEN** 启动 `CascadedEditor.exe` 时传入 `--headless 4` 但既未传 `--project` 也未传 `--project-manager`，或传入不存在的 `--project` 路径或未知的 `--backend` 名称
- **THEN** 进程以非零退出码终止，并在标准错误输出点名具体错误原因与参数用法
