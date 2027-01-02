## MODIFIED Requirements

### Requirement: UI/CLI 共用的工程新建与构建脚手架

仓库 MUST 提供 `Tools/cascaded_project.py`（并随 Engine SDK 分发至 `tools/`）与编辑器项目管理器 `ProjectManagerShell`，提供 `new`、`build`、`info` 子命令，支持 `empty`、`2d`、`3d` 三套开箱即用模板及可选包勾选（含 `Math3D`、`Jolt`、`Audio`、`RuntimeUI`、`Animation`、`Rendering`），并执行严格的目标路径与输入校验：
- `3d` 模板默认启用 `["Math3D", "Rendering"]`，开箱预置 `ForwardPbrRenderer`、`DirectionalLight`、`EnvironmentLighting` 与 `DebugDraw3D`，无需手动编写基础着色器即可直接运行带主方向光阴影与天空的前向 PBR 3D 工程；
- 当工程启用 `Rendering` 包时，`cascaded_project.py` MUST 采用非覆盖语义从 Engine SDK 补齐缺失的 `Rendering` 包着色器至工程 `CAResources/Shaders/`（不得静默覆盖用户已修改的着色器源码）；`empty` 与 `2d` 模板 MUST 继续保持默认零可选包与零 `Rendering` 载荷纯度。

#### Scenario: 三套模板一键新建外部工程并构建通过（含开箱即用 PBR 3D 模板）
- **WHEN** 分别以 `--template empty`、`--template 2d`、`--template 3d` 在独立空目录执行 `cascaded_project.py new` 与 `build`，并在独立播放器双后端运行
- **THEN** 每个工程均符合 `ASSET-05a`（`CAResources/` 仅源文件、`CAAssets/` 仅运行时资产，通过 `check_assets.py` 0 错误）、具备 `.gitignore` 与工程本地 `.cascaded/build/GameScripts.dll`，且不包含手写 CMake `build.py`；`3d` 工程开箱自带 `Cascaded.Rendering.dll`、有效预置 `.mesh`/`.mat` 与完整 PBR 着色器并在双后端渲染出带光照与阴影的 3D 画面；`2d` 工程零 `Cascaded.Math3D.dll` 与零 `Cascaded.Rendering.dll` 泄漏

#### Scenario: 负向输入保护（非空目录、非法工程名与路径越界）
- **WHEN** `cascaded_project.py new` 收到已存在的非空目录（未传 `--force`）、含路径分隔符/非法字符的工程名、未知模板名或未知可选包名
- **THEN** 命令 MUST 输出可读错误诊断并以非零退出码终止，且不破坏目标目录原有文件
