## 1. 单二进制工程管理器入口与 CJK 字形补全

- [ ] 1.1 [US1] 更新 `Editor/Main.cpp`：新增 `--project-manager` 参数并允许无参交互启动（无 `--project` 且无 `--headless`）进入工程管理器模式（`CASCADED_EDITOR_PROJECT_MANAGER=1`，默认 `960x640`、不加载项目 `CAResources`/`CAAssets`/`CefWebView`），同时对 `--headless N` 缺少 `--project` 且缺少 `--project-manager` 保持非零拒绝退出。
- [ ] 1.2 [US1] 更新 `IMGUIContext/IMGUIContext.cpp`：当 `CASCADED_EDITOR_PROJECT_MANAGER=1` 时跳过 5 面板 Unity DockBuilder 改为全视口工程管理器宿主，并在 `CASCADED_IMGUI_CJK_FONT` 字形构建中补全工程管理器与编辑器 UI 中文用字表（零 `?` 缺字，零 `IImGui` 公共头与 CodeGen 指纹变动）。

## 2. 最近工程持久化与工程管理器 ImGui 壳

- [ ] 2.1 [US1] 新增 `Scripting/Managed/Editor/ProjectManagerStore.cs`：实现 `%APPDATA%\CascadedEngine\recent_projects.json`（支持 `CASCADED_RECENT_PROJECTS_FILE` 覆盖）的原子读写、按时间降序去重、失效目录标记、移除与损坏 JSON 安全回退；在 `EditorService` 成功打开项目时自动登记/置顶。
- [ ] 2.2 [US2] 新增 `Scripting/Managed/Editor/ProjectManagerShell.cs` 并接入 `EditorService`：绘制「最近工程」与「新建工程」（工程名、目录、模板 `Empty`/`2D`/`3D`、可选包复选框、Win32 文件夹选择仅交互态启用），后台异步调用 `PROJ-01` `cascaded_project.py new` + `build`（并发排空输出、主线程状态队列），成功打开/创建后干净拉起 `CascadedEditor.exe --project "<dir>"` 并有序退出原管理器进程；向 `ui-query` 暴露关键控件矩形与状态供交互验收。
- [ ] 2.3 [US2] 在 `Scripting/Managed/Editor/ImGuiEditorShell.cs` 的 `文件` 菜单新增 `工程管理器...` 切换入口（脏改动守卫后拉起 `CascadedEditor.exe --project-manager` 并优雅退出当前编辑会话）。

## 3. 单元测试与双门禁端到端验收

- [ ] 3.1 [US1][US2] 在 `Test/GameInputTests/Program.cs` 中补充 `ProjectManagerStore` 单元测试（增删/去重/排序/失效检测/损坏恢复/原子写盘）与工程管理器状态机校验，并同步更新 `Tools/check_editor_launcher.py` 中对无头缺失 `--project` 的负向用例参数（`--headless 2`）。
- [ ] 3.2 [US1][US2] 新增 `Tools/check_project_manager.py`：实现静默门禁（双后端 `--project-manager --headless 10` 零可见窗/零 CEF 残留、无头缺目标拒绝、负向建工程拦截）与真桌面 `--interactive --backends vulkan d3d12` 门禁（无参启动工程管理器 → 截图验无中文 `?` → `SendInput` 在 `%TEMP%` 创建外部 3D 工程并点「创建并打开」→ 验证管理器退码 0 且新编辑器窗口成功渲染该工程 → `WM_CLOSE` 退出并核对 `recent_projects.json`，以及 `--simulate-blocked` 返回退出码 `3`）。
- [ ] 3.3 [US1][US2] 双配置构建（`RelWithDebInfo` & `Debug`）并复跑全量回归：`CoreTests`、`GameInputTests`、`check_interface_encapsulation.py`（双配置）、`check_assets.py`、`check_external_project.py`、`check_editor_launcher.py`（双配置静默 + `--interactive`）、`check_standalone_player.py`（静默 + `--interactive`）与 `check_project_manager.py`（双配置静默 + `--interactive`），逐张目视核对工程管理器与新建外部工程编辑器关键态截图。
