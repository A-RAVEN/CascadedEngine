# Design: `add-editor-project-manager` (`PROJ-02`)

## 1. 启动模式与 CLI 语义（D1）

`Editor/Main.cpp` 支持三种明确入口，杜绝歧义：

| 启动命令 | 行为 |
| --- | --- |
| `CascadedEditor.exe --project <dir> [...]` | 既有编辑器模式（加载工程 `CAResources`/`CAAssets`/`GameScripts`，成功打开后自动登记到 `recent_projects.json`）。 |
| `CascadedEditor.exe`（无 `--project` 且无 `--headless`）或 `CascadedEditor.exe --project-manager [--backend ...] [--headless N]` | **工程管理器模式**（`CASCADED_EDITOR_PROJECT_MANAGER=1`）：不要求项目目录、不加载 `CefWebView`、不调用 `SetResourceRootPath`/`ScanSourceDirectory`、不挂载项目着色器库、`Host.Boot()`/`Tick()` 跳过 `GameAssembly` 与 Play 驱动；保留 `CASCADED_EDITOR=1`、`CASCADED_EDITOR_UI=imgui`、`CASCADED_IMGUI_DOCKING_FRAME=1`、`CASCADED_IMGUI_CJK_FONT=1`、`EditorShaders`，窗口标题 `"CascadedEditor - Project Manager [<backend>]"`（默认 `960x640`，支持 `--width`/`--height`/`--backend`/`--headless`）。 |
| `CascadedEditor.exe --headless N`（既无 `--project` 也无 `--project-manager`） | 负向拦截：输出错误诊断并以退出码 `2` 退出，保证 CI 静默脚本不会误入 GUI 选择器。 |
| `CascadedEditor.exe --project <不存在目录>` 或 `--backend opengl` | 负向拦截：在创建图形设备前报错并以非零退出码退出（保持既有契约）。 |

**进程移交（Process Handoff）**：
- 用户在工程管理器点击「打开工程」或「创建并打开」后，托管侧调用 `LaunchEditorForProject(projectDir, backend)`：
  - 构造 `ProcessStartInfo` 时**显式清除全部会话期 `CASCADED_*`**（防止继承 `CASCADED_EDITOR_PROJECT_MANAGER`、`CASCADED_EDITOR_PORT`、`CASCADED_EDITOR_UI_HANDLE`、`CASCADED_EDITOR_STOP`、`CASCADED_AGENT_*`、`CASCADED_EDITOR_READINGS_FILE`、`CASCADED_EDITOR_PROJECT_ROOT`、`CASCADED_MOUNTED_PROJECT_ROOT`、`CASCADED_GAME_ASSEMBLY`、`CASCADED_EDITOR_INITIAL_SCENE` 导致端口冲突或模式错乱），仅白名单透传 `CASCADED_ENGINE_SDK`、`CASCADED_RECENT_PROJECTS_FILE`、`CASCADED_TMP_DIR`；
  - 以当前 `Environment.ProcessPath`（即同一份 `CascadedEditor.exe`）启动分离进程：`--project "<projectDir>" --backend <backend>`；
  - 若 `Process.Start` 成功，触发当前管理器进程的优雅关闭请求（调用 `Host.ScriptMainWindow()?.CloseWindow()` 并配合 `Editor/Main.cpp` 主循环退出检查），复用 `Editor/Main.cpp` 标准有序关停段（`WaitIdle` + `CSharpHost::Shutdown`，退出码 `0`）；
  - 若拉起失败，保持工程管理器存活并在界面显示清晰错误信息。
- 同理，在已打开工程的编辑器里点击 `文件 → 工程管理器...` 时，若当前场景无未保存脏改动（或经确认弹窗），以同样白名单环境变量隔离方式拉起 `CascadedEditor.exe --project-manager --backend <backend>` 并优雅退出当前编辑器进程。

## 2. 零接口膨胀的 ImGui 渲染与中文字形补全（D2）

- **零 `IImGui` / CodeGen 变动**：`ProjectManagerShell.cs` 仅使用既有 `IImGui` 方法（`Begin`/`End`/`Button`/`Text`/`TextWrapped`/`Checkbox`/`Selectable`/`SameLine`/`Separator`/`SeparatorText`/`InputText`/`AcceptedText`/`BeginDisabled`/`EndDisabled`/`LastItemRect`/`ContentRegionWidth`/`SetCursorPosX`）。
- **无 5 面板 Dock 干扰**：`IMGUIContext/IMGUIContext.cpp` 检测到 `CASCADED_EDITOR_PROJECT_MANAGER=1` 时，仅提交单节点全视口 DockSpace（将 `"Cascaded Project Manager"` 停靠为唯一铺满节点，隐藏单页签栏或无多余分栏），避免编辑器 5 面板（Hierarchy/Inspector/SceneView/Game/资产浏览器）占位。
- **CJK 界面字表补全**：在 `IMGUIContext/IMGUIContext.cpp` 的 `CASCADED_IMGUI_CJK_FONT` 字体构建处新增常量 `kEditorUiExtraGlyphs`，集中收录工程管理器与编辑器界面全部用字（含「浏」「览」「管」「理」「最」「近」「创」「建」「模」「板」「切」「换」「导」「出」「删」「除」「刷」「新」「路」「径」「选」「择」「覆」「盖」「效」「音」「物」「理」「夹」「误」「称」「父」「目」「勾」「功」「返」「回」「退」「页」「签」「搜」「索」「过」「滤」等），通过静态码点覆盖检查 + 真桌面截图目检验证（严禁在 `IMGUIContext/header/` 暴露测试专用接口）。

## 3. 最近工程持久化存储（D3）

`Scripting/Managed/Editor/ProjectManagerStore.cs`：
- 存储位置：优先读环境变量 `CASCADED_RECENT_PROJECTS_FILE`；未设置时使用 `Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "CascadedEngine", "recent_projects.json")`。
- JSON 格式（schemaVersion = 1）：
  ```json
  {
    "schemaVersion": 1,
    "projects": [
      {
        "name": "MyGame",
        "path": "D:\\MyGames\\MyGame",
        "defaultScene": "Scenes/Main.scene",
        "lastOpenedUtc": "2026-12-29T15:30:00Z"
      }
    ]
  }
  ```
- **健壮性约束**：
  - 原子写盘（写 `.tmp` 后 `File.Move(..., overwrite: true)`），最多保留 32 条，按 `lastOpenedUtc` 降序去重（Windows 下路径大小写不敏感去重）；
  - 读盘遇到损坏 JSON 时安全回退空列表并记录可读警告，不崩溃；
  - 每次加载列表时探测每条路径的 `Directory.Exists(path) && Directory.Exists(Path.Combine(path, "CAResources"))`，失效条目在 UI 中显式标灰标注「路径不存在」并提供「移除」按钮，禁止打开失效路径。

## 4. 工程管理器 UI 布局与异步脚手架调用（D4）

`Scripting/Managed/Editor/ProjectManagerShell.cs` 与 `EditorService.cs` 分流：
- `EditorService.cs` 检测到 `ProjectManagerShell.Enabled` 时跳过 `ImGuiEditorShell`、`GameScriptCompiler`、`ProjectShaderSession`、`EditorSourceDisplay`，改为启停 `ProjectManagerShell`；复用 WebSocket `ui-query` 通道合并 `ProjectManagerShell.AgentShellSnapshot()`（输出 `createTabRect`、`nameInputRect`、`dirInputRect`、`template3dRect`、`createOpenBtnRect`、`openFirstRecentRect`、`statusText`、`recentCount`），让真桌面交互门禁可以用精确屏幕坐标发真实 `SendInput` 点击和键入，杜绝硬编码像素瞎点！
- **主界面分区**（简洁双栏或页签切换）：
  1. **最近工程（默认页）**：搜索过滤框、工程列表（名称、路径、上次打开时间、状态）、底部操作条（「打开选中工程」「浏览打开已有工程」「在资源管理器显示」「移除」）；
  2. **新建工程**：工程名输入、父目录输入（默认用户文档/或可编辑，附带「浏览...」按钮：在独立 STA 线程 `Thread.SetApartmentState(ApartmentState.STA)` 异步触发 Win32 原生文件夹选择器并经队列回传主线程，无头/offscreen/agent 态严格禁用系统模态框）、模板单选（`Empty` / `2D` / `3D`）、可选包复选框（`Math3D` / `Jolt` / `Audio` / `RuntimeUI`，切换模板时自动设合理默认勾选）、「创建并打开」按钮；
  3. **后台异步创建与构建**：点击「创建并打开」后在后台 `Task.Run` 依次执行 `cascaded_project.py new` 与 `cascaded_project.py build`（并发排空 `stdout`/`stderr` 防死锁，状态经 `ConcurrentQueue<string>` 回到主线程刷新 UI，创建中禁用重复点击），成功后写入 `ProjectManagerStore` 并立即拉起 `CascadedEditor.exe --project <newDir>` 后退出管理器。

## 5. 双门禁验收设计（D5）

- **静默门禁（`Tools/check_project_manager.py` 默认模式）**：
  1. 隔离 `CASCADED_RECENT_PROJECTS_FILE` 至 `%TEMP%`，剥离其余 `CASCADED_*`；
  2. 校验 `CascadedEditor.exe --headless 4`（缺 `--project` 且缺 `--project-manager`）非零退出；
  3. 校验 `CascadedEditor.exe --project-manager --headless 10 --backend vulkan` 与 `d3d12` 均 0 可见窗、0 崩溃、退出码 0，且 0 CEF 子进程残留；
  4. 运行托管单测覆盖 `ProjectManagerStore`（增/去重/排序/损坏恢复/失效标记/原子写盘）与创建/打开状态机。
- **真桌面交互门禁（`Tools/check_project_manager.py --interactive --backends vulkan d3d12`）**：
  1. 锁屏检测 + `--simulate-blocked` 返回退出码 `3`（`ENVIRONMENT_BLOCKED`）；
  2. 启动工程管理器（配临时 `CASCADED_RECENT_PROJECTS_FILE`）：`vulkan` 使用真正零参 `[str(exe)]` 验证双击入口，`d3d12` 使用 `[str(exe), "--backend", "d3d12"]`（依然无 `--project`/`--project-manager` 验证自动进入工程管理器）→ 校验单个可见工程管理器窗口、截首屏图确认中文清晰无 `?`；
  3. 通过真前台 `SendInput` 切换到「新建工程」、输入工程名与 `%TEMP%` 目标路径、选择 `3D` 模板并点击「创建并打开」；
  4. 按 PID 区分父管理器与子编辑器，等待管理器自动创建外部工程、拉起新 `CascadedEditor.exe --project <created>` 进程并确认旧管理器进程已退码 0 退出；
  5. 验证新打开的编辑器窗口正常加载该新建外部 3D 工程（SceneView 非空白 + Hierarchy 有效）、关闭新编辑器窗口（`WM_CLOSE` 退码 0），最后核对 `recent_projects.json` 已持久化该新工程且零残留进程。
