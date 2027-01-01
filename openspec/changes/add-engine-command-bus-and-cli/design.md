# Design: Engine Self-Registering Command Bus & Introspectable Thin CLI (`CLI-01`)

## Context

- 引擎采用模块化 `CAModuleManager` + 严格接口封装（`AGENTS.md` 红线：跨模块只走公开契约，禁止私有访问与中心硬编码）。
- `PKG-03` 已将 `Scripting.Managed.dll` 与 `Scripting.Editor.dll` 物理硬拆分；`P4`/`P5` 已验证动态模块卸载（`Profiler_Builtin.dll`）与帧外安全调度模式。
- 现有 `Tools/CodeGen/interface-ids.lock` 宿主最高水位为 `19`（`IProfilerControl`），`binding-methods.lock` 为 `615` 物理槽。

## Goals / Non-Goals

- **Goals**:
  1. 以 `cacmd::ICommandRegistry` 作为引擎单一事实源，支持 C++ 模块、编辑器托管层与游戏脚本自注册强类型命令和 CVar，并支持模块卸载/热重载自动清理。
  2. 提供零端口冲突、仅本机同用户可访问的 Windows Named Pipe JSON-RPC 2.0 传输层与实例发现机制，主线程命令安全泵入宿主帧循环，后台调用自带硬超时。
  3. 提供**零业务命令硬编码**的薄客户端 CLI `cascaded`：在线靠 `meta.list` / `meta.describe` 自省并校验调用，离线靠声明式工具清单挂载既有脚本，同时在编辑器内提供复用同一注册表的命令面板。
  4. `release` 独立导出包默认彻底关闭外部 IPC 与 `EditorOnly` / `DevOnly` 命令。
- **Non-Goals**:
  - 本期不移除既有 `Tools/cascaded_project.py`、`Tools/export_standalone.py`、`Tools/profiler_cli.py` 独立入口（保持 100% 向后兼容），仅通过离线清单统一收口。
  - 本期不开放跨机器网络远程控制（严格限制本机 Named Pipe）。
  - 本期不一次性删除 `IMGUIContext/AgentControl.cpp`（避免影响既有历史测试，待后续迁移完毕再退役）。

## Decisions

### D1. 公开契约 `cacmd::ICommandRegistry`（`Interface/CommandBus`）与 RAII 生命周期
- 纯头文件公开接口 `Interface/CommandBus/header/CommandBus/ICommandRegistry.h`（不依赖 ImGui、CEF、RenderBackend 或 CSharpHost）：
  - **权限标签位掩码 `ECommandFlags`**：`ReadOnly (1<<0)`、`Mutating (1<<1)`、`EditorOnly (1<<2)`、`DevOnly (1<<3)`、`Hidden (1<<4)`。
  - **线程亲和性 `ECommandThread`**：`MainThread`（默认，由宿主主循环安全泵执行）、`AnyThread`（只读/线程安全查询可直接由 IPC 线程即时返回）。
  - **参数 Schema**：每个参数声明 `{ name, type (Bool|Int64|Double|String|Json), required, defaultJson, description }`，支持自动生成标准 JSON Schema 供 `meta.describe` 与 CLI 校验。
  - **RAII 句柄 `CommandRegistration` / `CVarRegistration`**：内部持注册表弱引用或版本化 `uint64_t handleId`，析构自动注销；动态 DLL 卸载或 C# 程序集卸载/热重载时按 `ownerTag` 批量回收，保证零悬空函数指针。
  - **执行结果 `CommandResult`**：`{ bool ok; std::string errorCode; std::string errorMessage; std::string resultJson; }`。
  - **主循环泵 `PumpMainThread(uint32_t maxCommands = 32)`**：宿主（`Editor/Main.cpp` / `Player/Main.cpp`）每帧在安全边界（帧首/帧尾，**绝不在渲染图录制或 `OnFrame` 回调内部**）调用，顺序消费待执行请求并唤醒对应调用方的 `std::promise` / 条件变量，彻底杜绝跨线程数据竞争与自锁。

### D2. C# 跨界窄桥接 `cs_script::ICommandBus`（仅 1 个接口 ID 20）
- 新增 `Interface/ScriptHost/header/ScriptHost/ICommandBus.h`（`CA_BIND()`，进入 `Scripting.Managed.dll` 供编辑器与游戏脚本共用，**不依赖任何编辑器类型**）：
  - **严格规避 CodeGen 字符串返回双调用陷阱**：现有绑定生成器对 `std::string` 返回值采用“先调用一次取长度、再调用一次复制内容”两段模式，因此**任何返回 `std::string` 的方法必须是纯只读且在单次调用周期内返回稳定内容**，严禁在字符串返回函数中执行有副作用的出队或命令执行！
  - 窄方法集（纯标量/稳定只读字符串过界，零复杂托管对象穿透）：
    1. `RegisterCommand(string name, string schemaJson, uint32_t flags, string ownerTag) -> uint64_t`
    2. `RegisterCVar(string name, string schemaJson, uint32_t flags, string ownerTag) -> uint64_t`（向 `ICommandRegistry` 注册托管可读写 CVar，与命令共用 `ownerTag` 清理机制，并由 `cvar.list/get/set` 统一访问）
    3. `UnregisterHandle(uint64_t handle) -> bool`（通用注销单条命令或 CVar 句柄）
    4. `UnregisterOwner(string ownerTag) -> uint32_t`（按属主批量清理命令与 CVar）
    5. `PeekPendingCallJson() -> string`（**纯只读查看**队首待执行托管调用 `{callId, name, argsJson}`，无待处理返回空串；在收到对应 `CompleteCall` 前绝不出队，保证双调用结果一致）
    6. `CompleteCall(uint64_t callId, bool ok, string errorCode, string resultJson) -> void`（完成并弹出该 `callId` 请求，唤醒调用方等待）
    7. `ExecuteCommand(string name, string argsJson) -> uint64_t`（**单次执行**命令并返回标量 `resultId`，绝不会因字符串返回双调用而重复执行副作用；结果写入有界 64 槽环形结果表）
    8. `GetExecuteResultJson(uint64_t resultId) -> string`（**纯只读**读取对应 `resultId` 的稳定 JSON 结果）
    9. `ListCommandsJson(string prefix) -> string`（**纯只读**查询命令清单 JSON）
  - **为什么采用主线程拉取式 `PeekPendingCallJson` + `CompleteCall` 而非新增反向回调接口？**
    - 避免在 IPC 后台线程直接重入 CLR 导致死锁/卸载竞态；
    - 保证托管命令 100% 在主线程 `Host.Tick` 安全边界内执行，与 `GameScriptVersion` 热重载生命周期天然互斥，且只需新增 1 个正向接口（零反向代理复杂度）。
  - **按 `GameScriptVersion` 实例隔离所有权**：C# 侧提供 `[EngineCommand("name", ...)]` 与 `EngineCommands.Register(...)` / `EngineCommands.RegisterCVar(...)`，游戏程序集注册时以当前 `GameScriptVersion.Instance` 唯一标识（如 `$"game:{versionId}"`）作为 `ownerTag`，避免热重载“先初始化候选版本、再提交新版本、最后退休旧版本”期间新旧同名冲突或旧版本退休误删新版本命令；候选初始化失败清理与旧版本 `GameScriptVersion.Retire()` 时均自动调用 `UnregisterOwner(versionOwnerTag)` 并释放托管委托。

### D3. Windows Named Pipe JSON-RPC 2.0 传输与实例发现
- **实例目录**：`%LOCALAPPDATA%\CascadedEngine\instances\inst-<pid>.json`（可通过 `CASCADED_INSTANCE_DIR` 覆盖供并发自动化测试隔离，零污染用户真实目录）：
  - 内容：`{ "schemaVersion": 1, "pid": ..., "role": "editor"|"player", "backend": "vulkan"|"d3d12", "projectRoot": "...", "pipeName": "\\\\.\\pipe\\cascaded-engine-<pid>-<nonce>", "startedAtUtc": "...", "capabilities": ["ReadOnly", ...] }`。
  - Named Pipe 创建时使用当前用户 SID 的显式 DACL（仅允许当前登录用户读写），单帧响应上限与请求体上限（如 `1 MiB`）有界防滥用。
  - **超时保证**：客户端调用始终带 `--timeout-ms`（默认 `5000ms`）；服务端等待 `MainThread` 泵结果也带同等超时，超时返回结构化 `E_CMD_TIMEOUT`（绝不无限挂死）。
- **内置 4 个元方法（永远由 `CommandBus` 自身提供）**：
  - `meta.info` / `meta.list` / `meta.describe` / `meta.batch`
  - 以及 3 个内置 CVar 方法：`cvar.list` / `cvar.get` / `cvar.set`。
- **安全门控（对齐 `PKG-03`）**：
  - `Tools/export_standalone.py` 在既有 `PlayerManifest.json` 中增量写入 `"profile": "release" | "development"`；`Player/Main.cpp` 读取该字段，旧清单缺失时默认按 `"release"` 处理；
  - `CascadedEditor` 默认启动 Named Pipe 服务（无头测试可通过 `--no-command-pipe` 或隔离 `CASCADED_INSTANCE_DIR` 控制）；
  - `CascadedPlayer` 在 `release` 导出包默认**不创建** Named Pipe，也不放行 `DevOnly` / `EditorOnly` 命令；仅在 `PlayerManifest.json` 声明 `"profile": "development"` 或显式传 `--enable-command-bus` 时开启。

### D4. 自省薄客户端 CLI（`Tools/cascaded.py` + `Tools/cascaded.cmd`）与编辑器命令面板
- **在线路由（零硬编码）**：
  - `cascaded ps [--json]`：扫描实例目录，验证进程存活与 Pipe 可达性，过滤/清理已退出的僵死描述文件。
  - `cascaded list [--pid|--project|--role] [--prefix P] [--json]`：调 `meta.list`。
  - `cascaded describe <name> [--json]`：调 `meta.describe`。
  - `cascaded call <name> [--arg k=v ...] [--json-args '{...}'] [--json-file f.json] [--timeout-ms 5000]`：先调 `meta.describe` 获取参数类型并做本地类型转换与必填校验，再发 JSON-RPC 调用并按退出码返回（`0=ok`, `2=usage/schema`, `3=target_not_found`, `4=command_error`, `5=timeout`）。
- **离线插件清单（`Tools/cli_manifest.json`）**：
  - 声明通用离线工具组 `{ "project": "cascaded_project.py", "export": "export_standalone.py", "profiler": "profiler_cli.py", "assets": "check_assets.py", "shaders": "build_project_shaders.py" }`，以及标注 `"sourceRepoOnly": true` 的 `"sdk": "stage_engine_sdk.py"`（仅在源码仓且脚本存在时挂载，避免只读 Engine SDK 暴露失效子命令）；
  - `cascaded <offline-group> [args...]` 直接透传并共享 `--help` 与 SDK 相对路径发现（既可在源码仓也可在只读 Engine SDK `tools/` 下零配置运行）。
- **编辑器内开发者命令面板**：
  - `ImGuiEditorShell` 支持 `Ctrl+Shift+P`（及顶部菜单 `窗口 -> 命令面板...`）打开命令面板，调用 `ICommandBus::ListCommandsJson` 实时列出全部 C++/C# 命令、支持子串过滤、参数输入与执行结果回显，新增全部中文补入 `kEditorUiExtraGlyphs`。

## Risks / Trade-offs

- **Windows Named Pipe 跨线程取消与宿主退出竞态**：IPC 监听线程使用异步 overlapped I/O + 显式关闭事件句柄，宿主析构时先置停止标志并唤醒等待事件再 `join()`，确保零挂死与零退出延迟。
- **锁定目录污染**：自动化测试必须设置独立 `CASCADED_INSTANCE_DIR` 指向临时目录，绝不干扰用户桌面正在运行的编辑器实例。
