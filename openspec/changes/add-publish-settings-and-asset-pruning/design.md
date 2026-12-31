# Design: add-publish-settings-and-asset-pruning (PKG-02)

## Context

`PKG-01` 已建立 `Tools/export_standalone.py` + `Player/Main.cpp` + `ImGuiEditorShell.RunStandaloneExportAsync`，`ASSET-06` 已在导出副本中固化 GUID 路径并确保零 `AssetArtifacts.json`。当前缺口集中在三点：
1. 导出参数写死在 `ImGuiEditorShell.StartStandaloneExportAsync()` 中，用户无法在编辑器内选择启动场景、窗口标题/尺寸/全屏、目标后端或输出路径；
2. `export_standalone.py` 无条件全量拷贝 `CAAssets/`，工程内调试场景或废弃资产全部进入最终分发包；
3. `ImGuiEditorShell` 的后台导出仅在开始和结束输出两行状态，缺少阶段进度反馈与裁剪前后包体对比。

## Goals / Non-Goals

### Goals
- 在 `EditorProject.json` 中以纯加法 `"publish"` 节持久化工程发布设置，与既有字段（`schemaVersion`、`name`、`defaultScene`、`packages`、`artifactCache`、`assetIdentityPolicies`）完全正交。
- 在 `Tools/export_standalone.py` 中实现确定性、只读分析的引用闭包裁剪器，覆盖引擎全部运行时资产引用路径并与 `ASSET-06` GUID 索引联动。
- 在 `ImGuiEditorShell` 中提供零 C++ 绑定改动、响应流畅、字形全覆盖的「发布设置与打包」弹窗与流式进度反馈。
- 在 `Player/Main.cpp` 中以向后兼容方式支持 `windowTitle` 与 `fullscreen`（`--headless` 安全忽略）。

### Non-Goals
- 不引入 C# 二进制 IL 扫描猜测动态字符串加载路径（动态加载资产通过显式 `alwaysInclude` 白名单声明，避免不可靠启发式误判）。
- 不新增独立打包压缩格式（如 `.pak`/加密归档）或跨平台交叉编译工具链，继续沿用自包含目录结构。
- 不修改 `IImGui` 绑定方法表或任何 `CodeGen` 锁文件。

## Decisions

### D1. `EditorProject.json` `"publish"` 配置契约与安全校验
`EditorProject.json` 新增可选对象 `"publish"`（缺省全部回退至既有 `PKG-01` 行为）：
```json
{
  "publish": {
    "title": "PhysicsSandbox3D",
    "defaultScene": "Scenes/Sandbox.scene",
    "includedScenes": [],
    "alwaysInclude": ["UI/", "Audio/"],
    "backends": "all",
    "defaultBackend": "vulkan",
    "windowWidth": 1280,
    "windowHeight": 720,
    "fullscreen": false,
    "outputDir": "Export/PhysicsSandbox3D",
    "pruneAssets": true
  }
}
```
- **优先级**：显式 CLI 参数 > `EditorProject.json` `"publish"` > 根级 `EditorProject.json`（`name`/`defaultScene`） > 内置默认值（`backends="vulkan"` CLI / `"all"` 编辑器、`1280x720`、`fullscreen=false`、`pruneAssets=false`）。
- **C#/Python 共享校验红线**：
  - `defaultScene` 在未启用裁剪时允许为空（兼容无场景纯脚本/2D 工程如 `TwoPass2D`）；当非空或启用裁剪时，`defaultScene` 与 `includedScenes[]` 必须是 `CAAssets/` 内存在的相对 `.scene` 路径，禁止绝对路径、`..` 穿越与重解析点；
  - `alwaysInclude[]` 必须是 `CAAssets/` 内存在的相对文件或目录前缀（末尾 `/` 表示目录子树），禁止穿越与重解析点；
  - `outputDir` 不得指向或落入工程根本身/祖先、`CAResources/`、`CAAssets/`、`CAAssets.shader-manifests/`、`Scripting/`、`obj/`、`bin/`、`.cascaded/`、只读 Engine SDK 或任何符号链接/Junction；
  - **防误删既有非空目录（Codex B1 修订）**：在 `export_standalone.py` 执行 `shutil.rmtree(export_dir)` 前，若目标目录已存在且非空，仅当目录内包含既有导出标记（`PlayerManifest.json` 或 `CascadedPlayer.exe`）时才允许自动清空重导，否则立即显式报错拒绝清理，防止误填源码/用户工作目录导致数据丢失；
  - `windowWidth ∈ [320, 7680]`、`windowHeight ∈ [240, 4320]`、`backends ∈ {"vulkan", "d3d12", "all"}`、`defaultBackend ∈ backends`、`fullscreen` 必须为布尔、`pruneAssets` 必须为布尔；
  - 写回 `EditorProject.json` 时采用 `JsonNode` 保留全部既有键与未知键、仅更新 `"publish"` 节并原子落盘（临时文件 + `File.Move(..., overwrite: true)`）。

### D2. 确定性引用闭包裁剪器（`Tools/export_standalone.py`）
启用 `--prune-assets`（或 `publish.pruneAssets == true` 且未传 `--no-prune-assets`）时执行纯只读 BFS 闭包收集：
1. **种子集合（Fail-Closed）**：
   - `defaultScene`（裁剪模式下必须非空且存在，否则报错终止，不导出空包）；
   - `includedScenes` 中每一项（缺失直接报错）；
   - `alwaysInclude`（含 CLI `--always-include` 追加项）：若对应文件存在加入该文件，若对应目录存在递归加入该目录下全部合规非链接文件，若不存在直接报错（防拼写错误静默丢资源）；
   - 所选后端的预编译着色器库（`VulkanShaderLibrary.shLib` / `D3D12ShaderLibrary.shLib`）及其同级 `CAAssets.shader-manifests/*.manifest` 始终保留。
2. **依赖边提取规则（联动 `build_guid_runtime_index` + 自定义资产身份策略，Codex M2/M3 修订）**：
   - 沿用 `Tools/asset_artifact_manifest.py` 的 `load_identity_policy_details` 与 `looks_like_json_object` 识别全部合法自定义结构化 `[GameAsset]`（如用户声明为 `embeddedHeader + assets` 的 `.dlg` 等自定义扩展名），使 `build_guid_runtime_index`、闭包遍历与 `freeze_exported_asset_references` 均覆盖自定义运行时资产，不再硬编码窄白名单；
   - 凡遇到 `{ "guid": ..., "path": ... }`、成对 `*Guid`/`*Path` 或内联 JSON 字符串对象，优先通过 `build_guid_runtime_index` 将 GUID 解析到当前 `CAAssets/` 实际运行时路径（因此已移动但场景中仍存旧路径的资产仍被准确纳入闭包，随后再由 `freeze_exported_asset_references` 固化新路径！）；
   - **`.scene`**：`sceneInstance.sourceScenePath`/`sourceSceneGuid`、`meshRenderer.meshPath`/`meshGuid`、递归遍历 `entities[].components` 与 `entities[].scripts` 中的双写对象和合法相对资产路径（命中 `CAAssets/` 实际存在的运行时文件，包含内置与自定义身份策略扩展名）；
   - **`.mat` / 结构化 JSON（`[GameAsset]`）**：递归扫描对象与数组中的双写引用与实际存在的运行时资产路径；
   - **`.cue` / `.mix`**：扫描 `data.Clips`（纯字符串、双写对象、内联 JSON 字符串）经 GUID 优先解析指向的 `.aud` 产物与关联混音资产；
   - **`.rml` / `.rcss`**：解析 `<link ... href="...">`、`<img ... src="...">`、`url(...)`（覆盖 `@font-face` 与 `decorator: image(...)`），先按当前文件所在目录相对解析，再按 `CAAssets/` 根相对解析；忽略 `http://`/`https://`/`data:`/`#`；禁止越出 `CAAssets/`；
   - **循环引用安全**：标准 `visited` 集合保证有环子场景或互相引用的 `.rcss` 严格线性终止。
3. **只拷贝闭包资产 + 导出前校验联动**：
   - `copy_runtime_assets` 接收可选 `allowed_rel_paths: set[str] | None`；非 `None` 时仅拷贝集合内文件与所选 `.shLib`。
   - `.cue` 缺 `.aud` 预检统一采用与闭包一致的 GUID 优先解析（支持纯字符串、双写对象与内联 JSON 字符串），且在裁剪模式下仅校验**闭包内可达的 `.cue`**（不被打包的废弃 `.cue` 不会误阻正常发布；已移动的 `.aud` 经 GUID 解析合法通过）。
   - 输出结构化报告：`print("EXPORT_PROGRESS <step>/<total> <message>", flush=True)` 供编辑器流式解析（编辑器侧亦以 `python -u -B` 启动避免管道缓冲延迟）；`--report-json <path>` 写出 `{ "pruned": bool, "totalSourceAssets": N, "keptCount": K, "prunedCount": P, "keptBytes": B1, "savedBytes": B2, "seeds": [...], "keptAssets": [...], "prunedAssets": [...] }`（绝不自动落入导出包 `CAAssets/` 内部，不破坏污染审计）。

### D3. 编辑器「发布设置与打包」弹窗与流式进度（`EditorPublishSettings.cs` + `ImGuiEditorShell.cs`）
- **纯托管模型 `EditorPublishSettings`**：负责 `EditorProject.json` `"publish"` 节加载/校验/保留式原子保存，以及向 `export_standalone.py` 组装完整参数列表（零耦合 C++）。
- **流式进度读取**：`ImGuiEditorShell.RunStandaloneExportAsync` 以 `python -u -B` 启动并逐行异步读取 `Process.StandardOutput`（同步并行消费 `StandardError` 防管道满死锁），识别 `EXPORT_PROGRESS <step>/<total> <msg>` 与最终 `EXPORT OK:` / `EXPORT_REPORT:` 摘要更新线程安全进度状态（`ProgressFraction`、`ProgressStage`、`LastReportSummary`、`LastOutputDir`），在主线程安全帧边界刷入 `EditorConsoleLog`。
- **弹窗 UX**：
  - `文件 → 发布设置与打包...` 打开浮动弹窗（`NoCollapse | NoDocking`），`文件 → 导出独立游戏` 直接沿用当前已保存的 `EditorPublishSettings` 一键后台导出；
  - 支持在工程 `.scene` 列表中点选启动场景、编辑窗口标题/宽高（含 `1280x720` / `1920x1080` 预设按钮）、勾选全屏、切换后端（`vulkan` / `d3d12` / `all`）与默认后端、开关引用闭包裁剪、增删 `alwaysInclude` 项、编辑输出目录、实时提示校验错误；
  - 导出期间展示进度文本与禁用态按钮，完成后展示保留/裁剪资产数与节省体积，并提供「打开发布目录」（`explorer.exe` 仅在用户点击时触发，静默模式绝不自动弹窗）。
  - 所有新增中文字符完整登记到 `IMGUIContext/IMGUIContext.cpp` `kEditorUiExtraGlyphs` 并纳入 `Tools/check_project_manager.py` 静态字形覆盖检查。

### D4. `CascadedPlayer.exe` 与托管建窗路径的可选 `windowTitle` / `fullscreen` 支持（Codex M1 修订）
- `Player/Main.cpp`：`PlayerManifest` 新增 `std::string windowTitle;`（空时回退 `projectName`）与 `bool fullscreen = false;`；`LoadManifestFile` 新增严格类型解析（`windowTitle` 字符串/null、`fullscreen` 仅接受 JSON `true`/`false`，非法类型返回明确错误）；`PrintUsage` 与 `ParseArgs` 兼容新增 `--title <text>` / `--fullscreen` / `--windowed`；通过现有环境变量桥传递 `CASCADED_PLAYER_TITLE`（优先 `windowTitle`）与 `CASCADED_PLAYER_FULLSCREEN`（仅 `opt.headlessFrames <= 0 && fullscreen` 时设为 `"1"`，无头模式强制 `"0"`）。
- `Scripting/Managed/Host.cs` & `Scripting/Managed/GameSession.cs`：`EnsureStandaloneWindow()` 读取 `CASCADED_PLAYER_FULLSCREEN == "1"` 且 `visible == true` 时，复用既有公开 `IWindowSystem` 契约读取 `GetMonitor(0).m_MonitorRect`，调用 `windows.NewWindow(monW, monH, windowTitle, true, true, decorate: false, false)` 并调用 `window.SetWindowPos(monX, monY)` 实现无边框全屏；无头或窗口模式保持既有 `decorate: true` 逻辑。**零 C++ 绑定变更**。

## Risks / Trade-offs

- **动态加载资产被裁剪风险**：若游戏 C# 代码直接用字面量加载某 `.rml`/`.ttf`/`.cue` 而场景中未声明引用（例如 `Samples/PhysicsSandbox3D` 动态加载 `UI/` 与 `Audio/Jump.cue`、`BoxImpact.cue`、`Footstep.cue`），开启 `--prune-assets` 时会将其裁掉。
  - **缓解**：① CLI 默认不开启裁剪（需显式 `--prune-assets` 或工程显式开启 `publish.pruneAssets`）；② 清晰文档化 `alwaysInclude` 白名单并在裁剪报告中列出被裁文件清单；③ `PhysicsSandbox3D` 裁剪端到端验证通过工程侧 `alwaysInclude: ["UI/", "Audio/"]`（绝不在通用导出器硬编码样例名）覆盖动态 UI 与动态音频，并同时核对音频 `.cue`/`.aud` 保留与 `CascadedPlayer.exe` 双后端渲染画面非空白。
- **中文 UI 缺字变方块风险**：弹窗引入的新汉字若遗漏进 `kEditorUiExtraGlyphs` 会显示为 `?`。
  - **缓解**：将 `EditorPublishSettings.cs` 加入 `Tools/check_project_manager.py` 的 `checked_files`，使静态字形覆盖检查自动阻断任何缺字。

## 面向测试用例编程专项审查（AGENTS.md）
- **零硬编码**：通用导出器严禁识别任何样例工程名或写死样例路径，动态资源均由工程配置 `alwaysInclude` 声明。
- **防测试过拟合**：通过 `asset_artifact_manifest.py` 身份策略与结构化 JSON 识别支持任意自定义 `[GameAsset]` 扩展名，而非仅覆盖内置测试后缀。
- **防应试式验收**：端到端裁剪验证同时检查孤立资产被剔除、动态音频 `.cue`/`.aud` 与自定义资产被保留、已移动 GUID 路径固化且双后端 `CascadedPlayer.exe` 真实渲染退出。
