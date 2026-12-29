# Change Proposal: `add-editor-project-manager` (`PROJ-02`)

## Why
完成 `PROJ-01`（独立工程目录、Engine SDK 与模板新建脚手架）后，用户已经能在硬盘任意目录建工程，但启动编辑器仍必须手敲命令行 `CascadedEditor.exe --project <dir>`；若直接双击 `CascadedEditor.exe` 会因缺少 `--project` 直接退出，也没有最近工程列表、图形化新建工程向导或编辑器内切换工程入口。

参照 Godot / Unreal 的单二进制双模式设计（无需额外维护 Unity Hub 式独立常驻进程与第二套 UI 技术栈），需要让 `CascadedEditor.exe` 无参双击启动时直接进入内置 ImGui **工程管理器（Project Manager）**，复用 `PROJ-01` 的工程清单与模板脚手架，并在打开工程时干净拉起 `--project <dir>` 进程。

## What Changes
1. **单二进制双模式启动（`Editor/Main.cpp` + `IMGUIContext/IMGUIContext.cpp`）**：
   - 无参交互启动 `CascadedEditor.exe`（未传 `--project` 且未传 `--headless`），或显式传入 `--project-manager`（支持搭配 `--headless N` 供 CI 静默验证）时，进入 **工程管理器模式**（设置 `CASCADED_EDITOR_PROJECT_MANAGER=1`）：
     - 跳过项目 `CAResources`/`CAAssets`/`GameScripts`/`CefWebView` 初始化（零项目耦合、启动极快、零多余子进程）；
     - 打开 `960x640` 独立工程管理器窗口；
     - 在 `IMGUIContext.cpp` 跳过 5 面板编辑布局（Unity DockBuilder），并将工程管理器与编辑器 UI 新增中文字符补全至中文字形构建表（顺带消除常用字外 `?` 缺字问题）。
   - **CI 防误挂守卫**：若带 `--headless N` 但既未传 `--project` 也未传 `--project-manager`，仍 MUST 非零退出并报错（防止自动化脚本误入 GUI 选择器挂死）。
2. **最近工程持久化仓库（`Scripting/Managed/Editor/ProjectManagerStore.cs`）**：
   - 持久化至 `%APPDATA%\CascadedEngine\recent_projects.json`（支持环境变量 `CASCADED_RECENT_PROJECTS_FILE` 覆盖，保证自动化测试零污染用户真实配置）；
   - 记录工程名、规范化绝对路径、模板/默认场景摘要、最后打开时间；自动标记磁盘上已缺失/损坏的条目，支持打开、资源管理器定位、单条移除与清空失效项；
   - 每次通过 `CascadedEditor.exe --project <dir>` 成功打开工程时自动登记/置顶至最近工程列表。
3. **内置 ImGui 工程管理器界面与编辑器菜单切换（`Scripting/Managed/Editor/ProjectManagerShell.cs` + `ImGuiEditorShell.cs`）**：
   - 零修改 `IImGui` 公共头与 CodeGen 绑定指纹，完全复用既有 `IImGui` 表面绘制：
     - **最近工程面板**：列表展示、选中高亮、点击「打开工程」、定位文件夹、移除记录、点击「打开已有工程...」（支持输入路径或 Win32 原生文件夹选择对话框 `IFileDialog`，无头/测试态禁用系统弹窗）；
     - **新建工程向导面板**：工程名称、目标父目录、模板选择（`Empty` / `2D` / `3D`）、可选包复选框（`Math3D` / `Jolt` / `Audio` / `RuntimeUI`），点击「创建并打开」后台异步调用 `PROJ-01` 的 `cascaded_project.py new` + `build`，失败在界面输出可读诊断而不崩溃，成功后自动记入最近列表并打开；
     - **进程干净移交（Process Handoff）**：打开目标工程时清理会话期 `CASCADED_*`（仅白名单透传 `CASCADED_ENGINE_SDK`、`CASCADED_RECENT_PROJECTS_FILE`、`CASCADED_TMP_DIR`），拉起新进程 `CascadedEditor.exe --project "<dir>" --backend <backend>`，确认拉起成功后触发主窗口关闭请求（`Host.ScriptMainWindow()?.CloseWindow()` + 主循环有序关停退码 0，确保新工程 GPU 后端、端口、ShaderLibrary、C# `AssemblyLoadContext` 100% 干净零残留）。
   - 在编辑器 `文件` 菜单新增 **`工程管理器...` / `切换工程`** 入口：安全检查未保存脏改动后拉起 `CascadedEditor.exe --project-manager`（或直接打开目标工程）并有序退出当前编辑会话。
4. **双门禁端到端验收（`Tools/check_project_manager.py`）**：
   - **静默门禁**（零弹窗、零抢焦点、剥离 `CASCADED_*` 并重定向 `CASCADED_RECENT_PROJECTS_FILE` 至 `%TEMP%`）：验证 `--project-manager --headless` 双后端 0 报错退出、`--headless` 缺 `--project` 仍被拒绝、`ProjectManagerStore` 增删改查/损坏恢复/失效检测单元测试，以及 CJK 界面字形零缺失校验；
   - **真桌面交互门禁**（`--interactive --backends vulkan d3d12`）：脱离仓库独立目录中无参启动 `CascadedEditor.exe` → 确认工程管理器单窗可见且中文界面清晰无 `?` → 真前台 `SendInput` 填写工程名与 `%TEMP%` 目录、选 `3D` 模板点击「创建并打开」→ 确认工程管理器干净退出且新 `CascadedEditor.exe --project <created>` 窗口自动打开并渲染 SceneView + Hierarchy → `WM_CLOSE` 干净退出并复查关键态截图；锁屏返回 `ENVIRONMENT_BLOCKED`（退出码 `3`）。

## Impact
- **受影响模块/文件**：
  - 新增：`Scripting/Managed/Editor/ProjectManagerStore.cs`、`Scripting/Managed/Editor/ProjectManagerShell.cs`、`Tools/check_project_manager.py`、`Test/ProjectManagerTests/`（或并入 `Test/GameInputTests` 统一执行）。
  - 修改：`Editor/Main.cpp`、`IMGUIContext/IMGUIContext.cpp`、`Scripting/Managed/Editor/EditorService.cs`、`Scripting/Managed/Editor/ImGuiEditorShell.cs`、`Tools/check_editor_launcher.py`、`docs/ROADMAP.md`。
- **兼容与约束**：
  - 严格保留 `IImGui` 接口封装与既有 CodeGen 绑定指纹（0 变动）；
  - 更新主规范 `standalone-editor-launcher`（区分无参交互进入工程管理器 vs 无头缺失 `--project` 报错），并同步更新 `Tools/check_editor_launcher.py`。
