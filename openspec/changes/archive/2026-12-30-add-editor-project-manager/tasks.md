## 0. 红态基线记录

- [x] 0.1 [US1][US2] 记录改动前红态基线：验证 `CascadedEditor.exe --project-manager --headless 2` 当前报未知参数非零退出（`rc=2`），且无参启动直接报错缺失 `--project`（`rc=2`）。

## 1. 单二进制工程管理器入口与 CJK 字形补全

- [x] 1.1 [US1] 更新 `Editor/Main.cpp` 与 `Scripting/Managed/Host.cs`：新增 `--project-manager` 参数并允许无参交互启动（无 `--project` 且无 `--headless`）进入工程管理器模式（`CASCADED_EDITOR_PROJECT_MANAGER=1`，窗口标题 `"CascadedEditor - Project Manager [<backend>]"`，默认 `960x640`、跳过 `CefWebView` 与项目 `CAResources`/`CAAssets`/项目着色器挂载，保留 `EditorShaders` 与 ImGui 开关；`Host.Boot()`/`Tick()` 跳过 `GameAssembly` 与 Play 驱动；主循环响应 `CASCADED_EDITOR_EXIT_REQUEST=1` 优雅移交退出），同时对 `--headless N` 缺少 `--project` 且缺少 `--project-manager` 保持非零拒绝退出。
- [x] 1.2 [US1] 更新 `IMGUIContext/IMGUIContext.cpp`：当 `CASCADED_EDITOR_PROJECT_MANAGER=1` 时跳过 5 面板 Unity DockBuilder 改为全视口工程管理器宿主，并在 `CASCADED_IMGUI_CJK_FONT` 字形构建中补全工程管理器与编辑器 UI 中文用字表 `kEditorUiExtraGlyphs`（静态码点覆盖 178/178 校验 + 双后端真桌面截图目检零 `?` 缺字，零 `IImGui` 公共头与 CodeGen 指纹变动）。

## 2. 最近工程持久化与工程管理器 ImGui 壳

- [x] 2.1 [US1] 新增 `Scripting/Managed/Editor/ProjectManagerStore.cs`：实现 `%APPDATA%\CascadedEngine\recent_projects.json`（支持 `CASCADED_RECENT_PROJECTS_FILE` 覆盖）的原子读写、按时间降序去重、失效目录标记、移除与损坏 JSON 安全回退；在 `EditorService` 交互打开项目时自动登记/置顶。
- [x] 2.2 [US2] 新增 `Scripting/Managed/Editor/ProjectManagerShell.cs` 并改造 `EditorService.cs` 分流：在 `ProjectManagerShell.Enabled` 模式下跳过 `ImGuiEditorShell`/`GameScriptCompiler`/`ProjectShaderSession`/`EditorSourceDisplay`，绘制「最近工程」与「新建工程」（工程名、目录、模板 `Empty`/`2D`/`3D`、可选包复选框、独立 STA 线程异步文件夹选择且无头/agent 态严格禁用），后台异步调用 `PROJ-01` `cascaded_project.py new` + `build`（并发排空输出、主线程状态队列）；进程移交时显式清除全部会话期 `CASCADED_*`（仅白名单透传 `CASCADED_ENGINE_SDK`/`CASCADED_RECENT_PROJECTS_FILE`/`CASCADED_TMP_DIR` 与调用方显式设置的 `CASCADED_EDITOR_AGENT`），拉起 `CascadedEditor.exe --project "<dir>"` 并触发主循环优雅退出（退码 0）；向 `ui-query` 合并 `ProjectManagerShell.AgentShellSnapshot()` 供交互验收。
- [x] 2.3 [US2] 在 `Scripting/Managed/Editor/ImGuiEditorShell.cs` 的 `文件` 菜单新增 `工程管理器...` 切换入口（脏改动守卫弹窗后以同样白名单环境变量隔离拉起 `CascadedEditor.exe --project-manager` 并优雅退出当前编辑会话）。

## 3. 单元测试、双门禁验收与文档同步

- [x] 3.1 [US1][US2] 在 `Test/GameInputTests/Program.cs` 中补充 `ProjectManagerStore` 单元测试（增删/去重/排序/失效检测/损坏恢复/原子写盘）与工程管理器校验/环境变量白名单测试，并同步更新 `Tools/check_editor_launcher.py` 中对无头缺失 `--project` 的负向用例参数（`--headless 2`）。
- [x] 3.2 [US1][US2] 新增 `Tools/check_project_manager.py`（使用显式 `require()` 禁裸 `assert`、支持 `python -O`）：实现静默门禁（双后端 `--project-manager --headless 10` 零可见窗/零 CEF 残留、无头缺目标拒绝、CJK 界面字形 178 字覆盖校验）与真桌面 `--interactive --backends vulkan d3d12` 门禁（`vulkan` 纯零参启动、`d3d12` 仅传 `--backend d3d12` 启动工程管理器 → 截图验无中文 `?` → `SendInput` 在 `%TEMP%` 创建外部 3D 工程并点「创建并打开」→ 按 PID 区分父子进程验证管理器退码 0 且新编辑器窗口成功渲染该工程 → `WM_CLOSE` 退出并核对 `recent_projects.json`，以及 `--simulate-blocked` 返回退出码 `3`）。
- [x] 3.3 [US1][US2] 双配置构建（`RelWithDebInfo` & `Debug`）并复跑全量回归：`CoreTests`、`GameInputTests`、`check_interface_encapsulation.py`（双配置）、`check_assets.py`、`check_external_project.py`（双配置 `python -O`）、`check_editor_launcher.py`（双配置静默 + `--interactive`）、`check_standalone_player.py`（静默 + `--interactive`）与 `check_project_manager.py`（双配置静默 + `--interactive`），并逐张目视核对双后端工程管理器与新建外部 3D 工程编辑器关键态截图。
- [x] 3.4 [US1][US2] 同步文档（`docs/ROADMAP.md`、`docs/testing.md`），校验 `openspec validate --all` 与 `python -B Tools/check_roadmap.py` 通过后合并规范并归档提交。
