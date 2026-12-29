# PROJ-01 (`decouple-external-project-and-engine-sdk`) 验收记录

- **日期**：2026-12-30
- **起点基线**：`3e1cd577`（`main`）
- **测试配置**：Windows x64，`RelWithDebInfo` & `Debug` 双配置普通构建（`CA_WITH_TRACY=OFF`、`CA_SHADER_LIFETIME_PROBES=OFF`），Vulkan & D3D12 双后端。

## 1. 红态基线与实施期修复留痕

1. **红态基线**：实施前确认 `sdk/msbuild/Cascaded.Game.{props,targets}`、`Tools/stage_engine_sdk.py`、`Tools/cascaded_project.py`、`Templates/{Empty,2D,3D}` 均不存在；外部 SDK 无 `CASCADED_TMP_DIR` 时 `CascadedTemp::Root()` 抛找不到仓库根异常。
2. **首测暴露并就地修复的 4 项实码问题**：
   - `sdk/msbuild/Cascaded.Game.props` XML 注释含 `--` 导致 `MSB4024` → 移除注释内 `--`；
   - `GameScriptCompiler` 临时目录与独立 SDK `CASCADED_TMP_DIR` 叠加触发 Windows 260 字符 `MAX_PATH` → 独立 SDK 默认临时根改用 `%LOCALAPPDATA%\CascadedEngine\tmp` 并将 `GameScriptCompiler` 工作目录缩短为 `gb-<8hex>/cand`；
   - `Microsoft.NET.Sdk` `Sdk.props` 预先设置 `AssemblyName=$(MSBuildProjectName)` 导致带空条件判断的 `<AssemblyName>GameScripts</AssemblyName>` 未生效 → 去除多余空条件并在默认 `OutputPath` 检查 `OutputPath`/`OutDir`/`ArtifactsPath`/`UseArtifactsOutput`；
   - 模板 `Main.scene` 含顶层 `assetGuid` 需要 `"formatVersion": 5`（原写 `4` 被 `SceneCodec` 拒绝）→ 全部升级为 `"formatVersion": 5`。

## 2. 双配置端到端外部工程与只读 SDK 验证

- **`python -O -B Tools/check_external_project.py --build-dir out/build/x64-relWithDebugInfo`** → **PASS（10/10）**：
  - 仓库外 `%TEMP%` 组装独立 Engine SDK（740 条目，零 `GameScripts.dll`、零符号链接）；
  - 剥离 `CASCADED_*` 后创建 `EmptyApp`、`TwoDApp`、`ThreeDApp` 并全部通过 `check_assets.py`（0 错）与 `cascaded_project.py info`；
  - 未预编外部工程 `TwoDApp` 冷启动自动编译并激活（`shader_active=1`）；
  - `cascaded_project.py build --backend all` 验证包隔离（`EmptyApp`/`TwoDApp` 零可选包，`ThreeDApp` 仅 `Cascaded.Math3D.dll`）；
  - 外部 SDK `CascadedEditor.exe` 在 Vulkan & D3D12 双后端无头加载全部 3 工程（6/6 `boundFrames=10`）；
  - 外部 `ThreeDApp` 实时修改 `.cs` + `.slang` 触发热编译激活（`shader_active 0->1`，`shader_assembly` 变化）；
  - 外部 SDK `export_standalone.py` 导出 `TwoDApp`/`ThreeDApp` 并在 Vulkan & D3D12 零参运行 `CascadedPlayer.exe --headless 5 --screenshot` 读回非空白 PNG（4/4）；
  - 8 项负向用例全部非零拦截（非空目录保护、非法工程名、非法包名、禁止建入 SDK 目录、缺失 SDK `CASCADED001`、未知 MSBuild 包 `CASCADED003`、非法 `EditorProject.json`、v2 `gameAssembly` 路径穿越）；
  - 只读 Engine SDK 运行前后文件集合与 mtime 快照逐项一致（0 新增/0 删除/0 修改）。
- **`python -O -B Tools/check_external_project.py --build-dir out/build/x64-debug`** → **PASS（10/10，712 条目）**。

## 3. 全量回归结果

| 套件 | 配置 / 后端 | 结果 |
| --- | --- | --- |
| `python build.py --config RelWithDebInfo` & `Debug` | 双配置普通构建 | PASS（0 错误，绑定指纹零变动） |
| `CoreTests.exe` | RelWithDebInfo & Debug | PASS |
| `GameInputTests` / `AudioPackageTests` / `RuntimeUiPackageTests` | net8.0 | PASS |
| `Tools/check_interface_encapsulation.py` | RelWithDebInfo & Debug | PASS（0 违规） |
| `Tools/check_assets.py` | `PhysicsSandbox3D`, `TwoPass2D`, `Mesh3D` | PASS（0 错） |
| `python -O -B Tools/check_editor_launcher.py`（静默） | RelWithDebInfo & Debug | PASS |
| `python -O -B Tools/check_editor_launcher.py --interactive` | Vulkan & D3D12 | PASS |
| `python -O -B Tools/check_standalone_player.py`（静默 + `--interactive`） | Vulkan & D3D12 | PASS |
