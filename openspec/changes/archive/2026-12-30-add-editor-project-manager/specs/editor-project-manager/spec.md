# editor-project-manager Specification

## Purpose
定义 `CascadedEditor.exe` 无参双击启动的内置 ImGui 工程管理器（Godot/Unreal 单二进制双模式）、最近工程列表持久化、图形化新建工程向导（复用 `PROJ-01` 模板脚手架）、打开与切换工程的干净进程移交契约，以及双门禁验收要求。

## ADDED Requirements

### Requirement: 内置工程管理器双模式启动与最近工程持久化

`CascadedEditor.exe` 在未传 `--project` 且未传 `--headless`（或显式传入 `--project-manager`）时 MUST 进入内置 ImGui 工程管理器模式（不加载项目资产、不启动 CEF 子进程、零 `IImGui` 绑定指纹变化），并基于本机持久化文件（默认 `%APPDATA%\CascadedEngine\recent_projects.json`，可经 `CASCADED_RECENT_PROJECTS_FILE` 覆盖）维护最近工程列表。

#### Scenario: 无头静默验证双后端工程管理器启动与退出
- **WHEN** 在剥离 `CASCADED_*`（仅指定临时 `CASCADED_RECENT_PROJECTS_FILE`）的环境中分别以 `--project-manager --headless 10 --backend vulkan` 与 `d3d12` 启动 `CascadedEditor.exe`
- **THEN** 进程以退出码 0 正常结束，期间 0 可见窗、0 焦点抢占、0 CEF 子进程残留，且中文字形覆盖工程管理器全部界面文本（无 `?` 缺字）

#### Scenario: 最近工程列表的原子持久化、去重排序、失效检测与损坏恢复
- **WHEN** 打开多个工程、重复打开同一工程、外部删除某个历史工程目录或将 `recent_projects.json` 写入损坏内容
- **THEN** `ProjectManagerStore` 原子落盘并按最后打开时间降序去重，已删除目录标记为失效且禁止直接打开（提供移除操作），遇到损坏 JSON 时安全回退空列表并记录诊断而不崩溃

### Requirement: 图形化新建工程、打开外部工程与干净进程移交

工程管理器 MUST 提供图形化「新建工程」（工程名、目标目录、`Empty`/`2D`/`3D` 模板与可选包勾选）与「打开已有工程」能力，后台异步调用 `PROJ-01` 脚手架（不阻塞主线程、不因管道缓冲死锁）；打开目标工程时 MUST 拉起干净的 `CascadedEditor.exe --project "<dir>"` 进程并优雅退出原管理器进程；编辑器 `文件` 菜单 MUST 提供 `工程管理器...` 切换入口。

#### Scenario: 真桌面交互通过工程管理器新建外部 3D 工程并无缝进入编辑器
- **WHEN** 在已解锁桌面运行 `Tools/check_project_manager.py --interactive --backends vulkan d3d12`，无参启动工程管理器后通过真前台 `SendInput` 创建位于 `%TEMP%` 的外部 3D 工程并点击「创建并打开」
- **THEN** 外部工程被成功创建与编译、管理器自动拉起 `CascadedEditor.exe --project <created>` 后自身以退出码 0 退出，新编辑器主窗正常渲染新建 3D 场景与面板，工程路径被写入 `recent_projects.json`，关闭后 0 残留进程；锁屏环境返回 `ENVIRONMENT_BLOCKED`（退出码 `3`）

#### Scenario: 新建工程参数非法或目标目录非空时的可读报错
- **WHEN** 用户在工程管理器中输入空工程名、含非法字符名称或指向非空目录并点击「创建并打开」
- **THEN** 管理器在界面显示清晰可读的错误诊断，不崩溃、不退出管理器，也不破坏目标目录已有文件
