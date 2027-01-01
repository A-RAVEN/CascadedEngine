# Tasks: add-engine-command-bus-and-cli (`CLI-01`)

## 1. Core `ICommandRegistry`, `CVar` & Named Pipe JSON-RPC Transport

- [x] 1.1 [P] [US1] 新增公开契约 `Interface/CommandBus/header/CommandBus/ICommandRegistry.h`（命令/参数 Schema、CVar、权限标签、`MainThread`/`AnyThread` 亲和性、RAII 注册句柄 `CommandRegistration`/`CVarRegistration`、`PumpMainThread`）与 `CommandBus/` 模块实现（内置 `meta.info`/`meta.list`/`meta.describe`/`meta.batch` 与 `cvar.list`/`cvar.get`/`cvar.set`，零 ImGui/CEF/RenderBackend 依赖）。
- [x] 1.2 [US2] 实现 Windows Named Pipe JSON-RPC 2.0 服务端与实例发现管理（当前用户 ACL、overlapped I/O 干净退出、`%LOCALAPPDATA%\CascadedEngine\instances\` 及 `CASCADED_INSTANCE_DIR` 隔离、请求大小上限、服务端/客户端双向超时 `E_CMD_TIMEOUT`），并在 `CoreTests` 或独立原生测试中覆盖多线程并发注册/注销、RAII 防悬空、权限隔离与超时。

## 2. Managed Bridge (`ICommandBus`) & Host Integration

- [x] 2.1 [US1] 新增窄 `CA_BIND()` 接口 `Interface/ScriptHost/header/ScriptHost/ICommandBus.h`（规避字符串返回双调用副作用：`PeekPendingCallJson` 纯只读、`ExecuteCommand` 返回标量 `resultId` + `GetExecuteResultJson` 纯只读、新增 `RegisterCVar` + `UnregisterHandle` + `UnregisterOwner`；登记至 `binding_inputs.py`、`check_bindable_audit.py`、`bindable-audit.md` 与 `CSharpHost` `kBindingPolicies`；执行 `--update-ids` 与 `--update-methods` 追加宿主 ID 20，既有 615 槽零修改），在 `Scripting/Managed/CommandBus.cs` 实现 `[EngineCommand]` / `EngineCommands`（含托管命令与托管 CVar 注册）及 `Host.Tick` 主线程安全泵，并在 `GameScriptVersion` 候选失败清理与 `Retire()` 时按版本唯一 `ownerTag` 自动清理（绝不误删新版本命令）。
- [x] 2.2 [US2-3] 在 `Tools/export_standalone.py` 向 `PlayerManifest.json` 写入 `"profile"` 字段，在 `Editor/Main.cpp` 接入 `CommandBus`（启动 Named Pipe、每帧主循环安全泵出、支持 `--exec "<cmd>"`）并在 `Player/Main.cpp` 读取 `PlayerManifest.json` `profile`（缺省按 `release`）或 `--enable-command-bus` 门控（`release` 默认彻底关闭）；由职责所属模块首批自注册 `ui.panel.list/open/close`、`scene.info/play/stop`、`profiler.status/start/stop` 等基础命令。
- [x] 2.3 [US3] 在 `Scripting/Managed/Editor/ImGuiEditorShell.cs` 新增轻量开发者命令面板（`Ctrl+Shift+P` / `窗口 -> 命令面板...`，模糊搜索、参数提示与执行回显），补齐 `IMGUIContext/IMGUIContext.cpp` `kEditorUiExtraGlyphs` 并通过 `check_project_manager.py` 字形检查。

## 3. Introspectable Thin CLI (`cascaded`), SDK Packaging & Gates

- [x] 3.1 [P] [US3] 新增 `Tools/cli_manifest.json`（含 `sourceRepoOnly` 标记区分仅源码仓可用的 `sdk` 组）、`Tools/cascaded.py` 与 `Tools/cascaded.cmd`（零业务硬编码在线 `ps/list/describe/call` + `--json-args`/`--json` 统一参数 + Schema 校验 + 强制超时 + 离线清单转发），同步更新 `Tools/stage_engine_sdk.py` 将其随 Engine SDK 分发。
- [x] 3.2 [US1-3] 新增 `Tools/test_command_bus_cli.py`（零裸 `assert`，`-O -B` 安全），覆盖在线多实例发现（`inst-<pid>.json`）、C++/C# 命令与托管 CVar 注册/读写/自省/调用、单次副作用校验（防双调用重入）、多版本 `GameScriptVersion` 热重载隔离注销、参数 Schema 拒止、超时 `rc=5`、`release` vs `development` 播放器管道门控、离线清单转发与 SDK 外部目录调用（确认 SDK 中不暴露失效 `sdk` 组）。
- [x] 3.3 [US1-3] 执行双配置 `python build.py --config RelWithDebInfo` 与 `Debug`（验证 `check_bindings.py` 0 问题）、全量静默门禁（`check_interface_encapsulation.py` 双配置、`test_command_bus_cli.py`、`check_project_manager.py`、`check_standalone_player.py`、`check_external_project.py`、`check_editor_launcher.py` 双配置）与真桌面 `--interactive` 双门禁，整理证据后归档。
