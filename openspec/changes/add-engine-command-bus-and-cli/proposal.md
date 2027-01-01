# Proposal: Engine Self-Registering Command Bus & Introspectable Thin CLI (`CLI-01`)

## Why

当前引擎的命令行与运行期控制能力处于严重碎片化状态：
1. 离线工具分散在 `Tools/cascaded_project.py`、`Tools/export_standalone.py`、`Tools/profiler_cli.py`、`Tools/check_assets.py`、`Tools/build_project_shaders.py`、`Tools/stage_engine_sdk.py` 及可执行文件各自参数中，缺乏统一入口与一致的 JSON 输出/退出码契约；
2. 运行中的 `CascadedEditor` 与 `CascadedPlayer` 没有引擎级通用命令/变量注册表（类似 Unreal `IConsoleManager` / `CVar` 或 Source `ConCommand`），C++ 模块、编辑器托管层与用户 C# 脚本无法以统一方式暴露可自省的动作与状态；
3. 自动化测试与外部 Agent 只能靠零散的 `CASCADED_*` 环境变量和早期文件轮询通道（`IMGUIContext/AgentControl.cpp`）硬编码驱动，每新增一个功能（如打开 Profiler 面板、切换场景、查询统计）就要在多处打补丁，缺乏通用性与可扩展性。

## What Changes

引入**引擎级自注册命令与变量总线 + 零业务硬编码的自省薄客户端 CLI**，以单一事实源同时驱动四个入口：

1. **核心公开契约与自注册总线（`Interface/CommandBus` + `CommandBus` 模块）**：
   - 新增公开 C++ 接口 `cacmd::ICommandRegistry`（注册/注销命令、注册/读写 `CVar`、列举、Schema 自省、线程亲和调度 `MainThread` / `AnyThread`、权限标签 `ReadOnly` / `Mutating` / `EditorOnly` / `DevOnly`）与 RAII 注册句柄 `CommandRegistration`（模块卸载/热重载自动反注册，绝无悬空回调）；
   - 新增窄 `CA_BIND()` 跨界接口 `cs_script::ICommandBus`（登记为 `interface-ids.lock` 下一个宿主接口 ID 20，采用正向 + 回调/轮询分发），允许 `Scripting.Editor.dll` 与游戏脚本 `GameScripts.dll` 统一自注册托管命令、读写 CVar，并在热重载时自动注销旧程序集命令。
2. **本机安全控制通道与实例发现（Windows Named Pipe + JSON-RPC 2.0）**：
   - 在 `CascadedEditor`（默认开启）与 `development` `CascadedPlayer`（仅显式/开发模式开启，`release` 独立包默认彻底关闭）中集成 Named Pipe JSON-RPC 2.0 服务（仅当前用户 ACL、零端口冲突），启动时在 `%LOCALAPPDATA%\CascadedEngine\instances\inst-<pid>.json` 登记实例元数据，退出自动清理；
   - 仅内置 4 个通用元方法（`meta.info` / `meta.list` / `meta.describe` / `meta.batch`），其余所有命令与 CVar 全部来自运行中各模块动态自注册；标注 `MainThread` 的命令自动投递到宿主主循环帧安全泵执行，支持调用超时与结构化错误码。
3. **单一自省薄 CLI（`Tools/cascaded.py` + `cascaded.cmd`，随 Engine SDK 一起分发）**：
   - **在线模式（零业务硬编码）**：`cascaded ps`、`cascaded list`、`cascaded describe <cmd>`、`cascaded call <cmd> [--arg k=v ... | --json-args <json> | --json-file <path>] [--timeout-ms N] [--json]`，客户端通过 `meta.describe` 动态校验参数、强制带超时并支持 `--json` 机读输出；
   - **离线插件清单**：按统一声明式清单自动挂载既有离线子命令（`project` / `export` / `profiler` / `assets` / `shaders`，以及仅源码仓可用的 `sdk`），新增离线工具无需改动 CLI 主干；
   - **启动执行**：支持 `CascadedEditor.exe --exec "<cmd>"`（可重复），并在编辑器内提供复用同一 `ICommandRegistry` 的轻量**开发者控制台 / 命令面板**（`~` / `Ctrl+Shift+P`），支持模糊搜索、Schema 提示与命令执行。
4. **首批原生自注册命令（示范与立即可用）**：
   - 由职责所属模块自行注册（零硬编码在 CLI）：窗口/面板开关与列表（`ui.panel.list` / `ui.panel.open` / `ui.panel.close`）、场景与试玩状态（`scene.info` / `scene.play` / `scene.stop`）、性能采集控制（`profiler.status` / `profiler.start` / `profiler.stop`）与通用 CVar 查询（`cvar.list` / `cvar.get` / `cvar.set`）。

## Capabilities

### New Capabilities
- `engine-command-bus-and-cli`: 引擎级自注册命令/CVar 注册表（C++ 与 C# 统一、RAII 自动反注册、权限与线程亲和性控制）、本机 Named Pipe JSON-RPC 2.0 传输与实例发现、自省薄客户端 CLI `cascaded`（在线动态调用 + 离线清单挂载）及编辑器内开发者命令面板。

### Modified Capabilities
- （无破坏性修改既有规范；`PKG-03` 独立 `release` 导出继续保持零外部控制面与零编辑器命令暴露。）

## Impact

- **新增模块与契约**：`Interface/CommandBus/header/CommandBus/ICommandRegistry.h`、`CommandBus/`（静态/动态库与 Named Pipe JSON-RPC 宿主传输）、`Interface/ScriptHost/header/ScriptHost/ICommandBus.h`、`Tools/cascaded.py`、`Tools/cascaded.cmd`、`Tools/test_command_bus_cli.py`。
- **宿主与托管接入**：`Editor/Main.cpp`、`Player/Main.cpp`（按 `PlayerManifest.json` 的 `profile` 字段或显式开关门控）、`Tools/export_standalone.py`（向 `PlayerManifest.json` 写入 `profile`）、`CSharpHost/private/CSharpHost.cpp`、`Scripting/Managed/CommandBus.cs`、`Scripting/Managed/GameScriptVersion.cs`（按版本实例隔离并清理命令/CVar）、`Scripting/Managed/Editor/ImGuiEditorShell.cs`（命令面板与既有窗口/面板自注册）、`IMGUIContext/IMGUIContext.cpp`（补齐中文新字形）、`Tools/stage_engine_sdk.py`（SDK 随附 `tools/cascaded.py` 与 `cascaded.cmd`）。
- **绑定锁与审计**：新增 1 个 `CA_BIND()` 接口 `cs_script::ICommandBus`（宿主 ID 20），同步更新 `Tools/CodeGen/binding_inputs.py`、`Tools/CodeGen/check_bindable_audit.py`、`bindable-audit.md` 与 `interface-ids.lock` / `binding-methods.lock`（既有 615 槽零修改）。
