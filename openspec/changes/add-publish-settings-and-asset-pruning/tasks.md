# Tasks: add-publish-settings-and-asset-pruning (PKG-02)

## 1. Publish Settings Schema & PlayerManifest Extension

- [x] 1.1 [US1] 在 `Player/Main.cpp`、`Scripting/Managed/Host.cs` 与 `Scripting/Managed/GameSession.cs` 中增量支持 `PlayerManifest.json` 可选 `windowTitle`（缺省回退 `projectName`）与 `fullscreen`（严格 JSON 布尔校验，缺省 `false`），支持 `--title` / `--fullscreen` / `--windowed` 覆盖；非无头全屏时经既有 `IWindowSystem.GetMonitor(0)` + `NewWindow(..., decorate: false, ...)` + `SetWindowPos` 创建无边框全屏窗口，无头模式强制忽略全屏（零 C++ 绑定变更）。
- [x] 1.2 [US1] 新增纯托管 `Scripting/Managed/Editor/EditorPublishSettings.cs`：定义工程发布配置模型（`Title`、`DefaultScene`、`IncludedScenes`、`AlwaysInclude`、`Backends`、`DefaultBackend`、`WindowWidth`、`WindowHeight`、`Fullscreen`、`OutputDir`、`PruneAssets`），实现 `EditorProject.json` `"publish"` 节加载、严格安全校验（防路径穿越/重解析点/受保护目录含 `Scripting/`/越界分辨率/非法后端组合；未裁剪时允许空 `DefaultScene` 兼容无场景工程）、保留其他字段的原子写回与 CLI 参数生成。

## 2. Reference-Closure Asset Pruning & Progress Protocol in `Tools/export_standalone.py`

- [x] 2.1 [US2] 在 `Tools/export_standalone.py` 中接入 `EditorProject.json` `"publish"` 节读取与安全校验（CLI 显式参数优先覆盖，复用 `Tools/asset_artifact_manifest.py` 的词法重解析点与安全路径守卫；清空既有非空 `outputDir` 前必须校验其为既有独立导出目录含 `PlayerManifest.json` 或 `CascadedPlayer.exe`，防误删源码/用户目录），新增 `--prune-assets`、`--no-prune-assets`、`--include-scene`、`--always-include`、`--title`、`--fullscreen`、`--report-json` 选项，并输出 `EXPORT_PROGRESS <step>/<total> <message>`（`flush=True`）阶段进度行。
- [x] 2.2 [US2] 在 `Tools/export_standalone.py` 实现纯只读确定性引用闭包裁剪器 `compute_reachable_assets`：从 `defaultScene` + `includedScenes` + `alwaysInclude`（文件或目录前缀）+ 所选后端 `.shLib`/`.shader-manifests` 出发，结合 `build_guid_runtime_index` 与 `load_identity_policy_details`/`looks_like_json_object` 递归解析 `.scene`、`.mat`、自定义结构化 `[GameAsset]`（如 `.dlg`）、`.cue`/`.mix`（GUID 优先解析 `.aud`，同时覆盖普通路径/双写对象/内联 JSON 字符串）与 `.rml`/`.rcss`（`href`/`src`/`url(...)`），防环终止、缺失种子 fail-closed，统一可达 `.cue` 预检并按闭包过滤 `copy_runtime_assets`，写出精确裁剪统计报告（含 `keptCount`、`prunedCount`、`savedBytes`、`keptAssets`、`prunedAssets`）。

## 3. Editor Built-In Publish Settings Dialog & Streaming Export Runner

- [x] 3.1 [US3] 升级 `Scripting/Managed/Editor/ImGuiEditorShell.cs`：
  - `文件` 菜单新增「发布设置与打包...」，既有「导出独立游戏」复用当前已保存的 `EditorPublishSettings`；
  - 实现浮动「发布设置与打包」弹窗（启动场景选择、窗口标题、分辨率与预设、全屏开关、目标后端/默认后端、引用闭包裁剪开关、`alwaysInclude` 列表增删、输出目录输入、实时校验提示、保存设置/开始打包/打开发布目录按钮、流式进度条与裁剪摘要）；
  - 升级 `RunStandaloneExportAsync` 以 `python -u -B` 逐行流式读取 `EXPORT_PROGRESS`（并发读 `stderr` 防死锁）并在主线程安全帧边界刷入 `EditorConsoleLog`。
- [x] 3.2 [US3] 将弹窗新增的全部中文字符同步补充至 `IMGUIContext/IMGUIContext.cpp` `kEditorUiExtraGlyphs`，并将 `Scripting/Managed/Editor/EditorPublishSettings.cs` 加入 `Tools/check_project_manager.py` 的 `verify_cjk_glyph_coverage()` 检查清单。

## 4. Automated Unit Tests, E2E Pruning Verification & Dual Gates

- [x] 4.1 [US1-2] 新增 `Tools/test_export_pruning.py`（零裸 `assert`，`-O -B` 安全）：覆盖引用闭包裁剪（主场景 + 子场景 + 已移动 GUID `.mesh` 与 `.aud` + 自定义 `embeddedHeader + assets` `.dlg` → `.tex` + `.cue`/`.aud` + `.rml`/`.rcss`/字体 + `alwaysInclude` 目录与文件 + 剔除孤立资产）、循环引用终止、缺失种子 fail-closed、`EditorProject.json` `"publish"` 节优先级、非导出非空目录与 `Scripting/` 拒删、Junction 拒写、源工程零修改、导出包污染审计（零 `AssetArtifacts.json`/源文件）与 `--report-json` 精确统计。
- [x] 4.2 [US1,US3] 在 `Test/GameInputTests/` 新增 `EditorPublishSettingsTests.cs` 并接入 `Program.cs`：覆盖 `EditorPublishSettings` 加载/默认值/无损保留原子保存/非法路径与 `Scripting/` 拦截/维度/后端/Junction 拦截、CLI 参数拼装、`EXPORT_PROGRESS` 解析与并发重入拒绝。
- [x] 4.3 [US2] 扩展 `Tools/check_standalone_player.py` 新增真实带裁剪独立导出端到端用例：对含未引用干扰资产的工程拷贝（配置 `alwaysInclude: ["UI/", "Audio/"]`）以 `--prune-assets` 导出，核对干扰资产被剔除、动态音频 `.cue`/`.aud` 与 `UI/` 全部保留、`windowTitle`/`fullscreen` 清单字段合法、且脱离仓库后 `CascadedPlayer.exe` 双后端 `--headless` 正常渲染退出。
- [ ] 4.4 [US1-3] 执行双配置前景构建 `python build.py --config RelWithDebInfo` 与 `python build.py --config Debug`（验证 `check_bindings.py` 0 变更、锁文件零 diff），运行全量静默门禁（`CoreTests`、`GameInputTests`、`AudioPackageTests`、`test_export_freeze.py`、`test_export_pruning.py`、`check_interface_encapsulation.py`、`check_project_manager.py` 含静态字形覆盖、`check_standalone_player.py`、`check_editor_launcher.py`）与真桌面 `--interactive` 双门禁，整理证据后归档。
