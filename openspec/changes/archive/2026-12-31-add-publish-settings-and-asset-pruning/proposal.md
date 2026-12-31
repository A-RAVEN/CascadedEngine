# Change: add-publish-settings-and-asset-pruning (PKG-02)

## Why

`PKG-01` 已实现命令行自包含导出与 `CascadedPlayer.exe` 零参运行，`ASSET-06` 也完成了导出包零清单与 GUID 运行时路径固化，但开发者在编辑器内仍只能用硬编码默认参数触发一次性导出，且导出阶段默认全量拷贝整个 `CAAssets/`，导致未被引用的测试场景、临时材质、备用音频和未用贴图一并打入发布包，无法在编辑器内直观配置启动场景、窗口参数、目标后端或检查包体瘦身效果。

## What Changes

- **工程级发布设置契约（`EditorProject.json` 可选 `"publish"` 节）**：统一定义并持久化发布配置（`title`、`defaultScene`、`includedScenes`、`alwaysInclude`、`backends`、`defaultBackend`、`windowWidth`、`windowHeight`、`fullscreen`、`outputDir`、`pruneAssets`），与 CLI 参数保持清晰优先级（显式 CLI 参数覆盖工程配置，缺省回退既有 `PKG-01` 默认值）。
- **引用闭包资产裁剪与报告（`Tools/export_standalone.py`）**：新增 `--prune-assets`、`--include-scene`、`--always-include`、`--title`、`--fullscreen` 与 `--report-json` 选项；基于入口场景、附加场景、`alwaysInclude` 与所选后端着色器库构建种子集合，结合 `ASSET-06` GUID 索引沿 `.scene`（子场景/网格/着色器/组件/脚本）、`.mat` / `[GameAsset]`、`.cue`/`.mix`（`.aud`）及 `.rml`/`.rcss`（样式/图像/字体）递归计算可达资产闭包，仅拷贝可达运行时资产，输出结构化阶段进度与裁剪统计（保留文件数/裁剪文件数/节省字节数），且零修改源工程。
- **编辑器内置「发布设置与打包」弹窗（`Scripting/Managed/Editor/`）**：在 `文件` 菜单新增「发布设置与打包...」（保留「导出独立游戏」快捷入口复用已保存设置），提供可视化配置、校验、保存、`alwaysInclude` 列表维护、后台流式进度显示、裁剪结果摘要与「打开发布目录」按钮；不阻塞主线程，试玩/导出期间禁止重入。
- **`CascadedPlayer.exe` 与托管独立建窗轻量扩展（`Player/Main.cpp`、`Host.cs`、`GameSession.cs`）**：向后兼容解析 `PlayerManifest.json` 新增可选字段 `windowTitle`（缺省回退 `projectName`）与 `fullscreen`（布尔，默认 `false`，`--headless` 模式强制忽略全屏避免破坏静默门禁），经既有环境变量桥传至 `GameSession.EnsureStandaloneWindow()` 复用现有 `IWindowSystem.GetMonitor(0)`、`NewWindow(..., decorate: false, ...)` 与 `SetWindowPos` 实现无边框全屏（零 C++ 绑定变更）。

## Capabilities

### New Capabilities
- `editor-publish-settings-and-pruning`: 工程发布设置持久化契约、编辑器内置发布设置与实时进度弹窗、以及基于引用闭包的运行时资产裁剪与报告规范。

### Modified Capabilities
- `standalone-player-and-export`: 扩展 `PlayerManifest.json` 可选 `windowTitle`/`fullscreen` 字段、扩展 `Tools/export_standalone.py` 支持读取 `EditorProject.json` `"publish"` 配置与引用闭包裁剪，并保持零清单/零源污染与既有 CLI 100% 向后兼容。

## Impact

- **受影响模块**：`Tools/export_standalone.py`、`Tools/test_export_freeze.py`（及新增 `Tools/test_export_pruning.py`）、`Tools/check_standalone_player.py`、`Tools/check_project_manager.py`、`Player/Main.cpp`、`Scripting/Managed/Host.cs`、`Scripting/Managed/GameSession.cs`、`Scripting/Managed/Editor/EditorPublishSettings.cs`（新增）、`Scripting/Managed/Editor/ImGuiEditorShell.cs`、`IMGUIContext/IMGUIContext.cpp`（仅补充新增中文 UI 字形至 `kEditorUiExtraGlyphs`，不改 C++ 绑定接口）、`Test/GameInputTests/`。
- **封装与锁文件边界**：**零** C++ 绑定方法变动，`Tools/CodeGen/binding-methods.lock`（603 槽）与 `Tools/CodeGen/interface-ids.lock` 保持零变更；`CascadedPlayer.exe` 继续保持零 ImGui/CEF/WebView2/可选包耦合；只读 Engine SDK 保持零写入。
