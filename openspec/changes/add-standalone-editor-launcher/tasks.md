# Tasks: Dimension-Agnostic Standalone Editor Launcher (`3D-15`)

## 1. 复核与目标骨架
- [ ] 1.1 在顶层 `CMakeLists.txt` 接入 `Editor/` 子目录并创建 `Editor/CMakeLists.txt` 与 `Editor/Main.cpp` 最小 CLI 解析骨架，先以负向用例（省略 `--project` / 非法 `--backend` / 缺失工程目录）建立红态基线。

## 2. 通用编辑器宿主与项目自声明初始场景自动打开
- [ ] 2.1 在 `Editor/Main.cpp` 实现项目无关、维度无关的编辑器模块引导、`EditorProject.json` 读取（`defaultScene`/`gameAssembly`）、工程 ShaderLibrary 与 `GameScripts.dll` 准备、Vulkan/D3D12 双后端主循环（交互模式 + `--headless <N>` 无弹窗模式）及有序关停清理。
- [ ] 2.2 在 `Scripting/Managed/Editor/ImGuiEditorShell.cs` 支持 `CASCADED_EDITOR_INITIAL_SCENE` 一次性自动打开指定场景（不存在时记录可读诊断不崩溃）。

## 3. 2D/3D 双向验收与文档同步
- [ ] 3.1 新增 `Tools/check_editor_launcher.py` 验收脚本，在 Vulkan 与 D3D12 上同时验证纯 2D 项目 `Samples/TwoPass2D` 与 3D 物理项目 `Samples/PhysicsSandbox3D`（含自动打开 `Scenes/Sandbox.scene`）的 `--headless` 启动、零弹窗、零残留进程，以及省略 `--project`、缺失工程、非法后端、缺失初始场景四类负向行为。
- [ ] 3.2 运行 RelWithDebInfo `--render-fixtures` 与 Debug 构建、`CoreTests`、`check_interface_encapsulation.py`（双配置）、`run_gpu_regression.py` 与 `Tools/check_editor_launcher.py`；写入 `evidence/verification.md` 并同步 `docs/testing.md` 与 `docs/ROADMAP.md`。
