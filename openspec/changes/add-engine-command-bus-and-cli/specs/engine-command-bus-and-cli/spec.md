# engine-command-bus-and-cli Specification

## Purpose
定义引擎级自注册命令与 CVar 总线（C++ 与 C# 统一契约、RAII 生命周期清理、线程亲和性与权限标签）、Windows Named Pipe JSON-RPC 2.0 控制通道与实例发现机制、零业务硬编码的自省薄客户端 CLI `cascaded`，以及编辑器内共享同一注册表的命令面板。

## ADDED Requirements

### Requirement: 引擎级自注册命令与 CVar 总线（C++ 与 C# 统一）

引擎 MUST 提供独立公开契约 `cacmd::ICommandRegistry`（原生 C++）与窄绑定接口 `cs_script::ICommandBus`（托管 C#，位于 `Scripting.Managed.dll`），允许任意 C++ 模块、编辑器托管代码与用户游戏脚本在不修改 CLI 或宿主中心分发逻辑的前提下动态注册命令与 CVar：
- 每条命令 MUST 声明唯一层次化名称、说明、强类型参数 Schema、线程亲和性（`MainThread` / `AnyThread`）与权限标签（`ReadOnly` / `Mutating` / `EditorOnly` / `DevOnly`）。
- 注册返回 RAII 句柄并支持按 `ownerTag` 批量注销；动态模块卸载或 C# 游戏程序集热重载时 MUST 自动注销旧命令，不得遗留悬空回调。
- 标注 `MainThread` 的命令 MUST 仅在宿主主循环安全帧边界泵出执行，不得在 IPC 后台线程直接访问 ImGui、渲染后端或场景对象。

#### Scenario: C++ 与 C# 动态注册命令/CVar、执行自省并在卸载/热重载后自动清理
- **WHEN** C++ 模块注册一条 `ReadOnly` 命令与一个数值型 CVar，C# 侧通过 `ICommandBus` 按版本实例属主标签注册一条托管命令与一个托管 CVar，随后通过 `meta.list` / `meta.describe` / `cvar.get` / `cvar.set` 查询与调用它们，最后模拟热重载（新版本注册、旧版本退休）或销毁 C++ RAII 句柄
- **THEN** 每次命令执行仅触发一次实际副作用（不因绑定字符串双调用重复执行）；注销旧版本后新版本命令保持有效，已注销旧命令与 CVar 从 `meta.list` / `cvar.list` 移除，再次调用 MUST 返回明确 `E_CMD_NOT_FOUND` 错误而非崩溃

### Requirement: 本机 Named Pipe JSON-RPC 通道、实例发现与发布隔离

启用命令总线的运行实例（`CascadedEditor` 默认开启；`CascadedPlayer` 仅在 `development` 或显式开关下开启）MUST 在受当前用户 ACL 保护的 Windows Named Pipe 上提供 JSON-RPC 2.0 控制服务，并在实例发现目录写入含 `pid`、`role`、`projectRoot`、`backend` 与 `pipeName` 的描述文件，退出时自动清理。服务 MUST 始终内置 `meta.info`、`meta.list`、`meta.describe`、`meta.batch` 及 `cvar.list`/`cvar.get`/`cvar.set`。`release` 独立发布包默认 MUST NOT 启动外部控制管道，亦 MUST NOT 暴露 `EditorOnly` 或 `DevOnly` 命令。

#### Scenario: 多实例发现、超时保护与 Release 导出安全关闭
- **WHEN** ① 在隔离 `CASCADED_INSTANCE_DIR` 下启动 `CascadedEditor` 与显式启用总线的 `CascadedPlayer`，运行 `cascaded ps` 并在卡住/超时的测试命令上设置 `--timeout-ms 200`；② 对工程执行 `release` 独立导出并启动 `CascadedPlayer.exe`
- **THEN** ① `cascaded ps` 准确列出两实例并按 `--pid` / `--role` 精准路由，超时调用在限定时间内返回 `E_CMD_TIMEOUT`（退出码 `5`）而不挂死；② `release` 播放器不创建实例文件与控制管道

### Requirement: 零业务硬编码的自省薄 CLI 与编辑器内命令面板

`Tools/cascaded.py`（及 `Tools/cascaded.cmd`、Engine SDK `tools/` 随附）MUST 作为统一薄客户端：
- 在线调用（`list` / `describe` / `call`）不得硬编码引擎业务命令列表，必须通过 `meta.describe` 动态校验必填参数与类型并支持 `--json` 机读输出与标准退出码；
- 离线子命令通过声明式清单（`Tools/cli_manifest.json`）统一收口既有离线工具（`project` / `export` / `profiler` / `assets` / `shaders`，以及仅源码仓可用的 `sdk`），同时保持既有独立脚本 100% 向后兼容；
- `CascadedEditor` MUST 支持启动参数 `--exec "<cmd>"` 及编辑器内命令面板（`Ctrl+Shift+P` / `窗口 -> 命令面板...`），直接复用 `ICommandRegistry` 模糊搜索与执行命令，并由职责所属模块首批自注册窗口/面板开关、场景状态与性能采集控制命令。

#### Scenario: 通过薄 CLI 直接控制运行中编辑器打开面板与查询状态
- **WHEN** 运行中的 `CascadedEditor` 启动后，外部执行 `cascaded list --json`、`cascaded describe ui.panel.open --json` 与 `cascaded call ui.panel.open --arg name=console --json`
- **THEN** 薄 CLI 零硬编码即能发现并校验 `ui.panel.open` 参数，命令在编辑器主线程安全执行并返回成功 JSON，且编辑器内命令面板与外部 CLI 看到的命令清单完全一致
