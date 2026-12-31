# Proposal: Built-in Unloadable Profiler Module, Offline CLI/HTML & Optional Editor Entry (`P4` / `PROF-01a`)

## Why

1. **脱离外部依赖的离线性能证据**：当前引擎已具备统一的 `Interface/Profiler`（`caprof::IRuntime` / `IBackend`）与托管零开销桥接 `cs_script::IProfilerApi`，但仅有 `Profiler_Tracy` 一个可选后端——未安装 Tracy 或无网络/无图形界面的自动化回归、CI 与外部 Agent 无法直接抓取并复算 C++/C# 混合轨迹。
2. **可独立装卸、发布零负担的模块化需求**：性能采集器不应常驻占用发布游戏体积或内存，需要作为独立 `SHARED` 动态模块 `Profiler_Builtin.dll` 按需装载与安全排空卸载（配合 `PKG-03` 导出规则：`release` 正式包默认零携带，`development` 剖析包可按需带上抓真机现场）。
3. **不冲突的编辑器薄控制面**：依托 `PKG-03` 拆分后的单向依赖 `Scripting.Editor.dll`，编辑器可在检测到 `Profiler_Builtin.dll` 时提供一键“开始/停止录制并导出离线 HTML 时间线”入口，模块缺席或卸载时优雅降级零报错，底层 `Profiler_Builtin.dll` 本身保持零 ImGui、零编辑器耦合。

## What Changes

- **US1 · 独立可装卸原生模块 `Profiler_Builtin.dll` 与有界无锁采集核**：
  - 新增 `Profiler_Builtin/`（`SHARED` 库产出 `Profiler_Builtin.dll`，受 CMake `option(CA_BUILD_PROFILER_BUILTIN ... ON)` 控制），零依赖 Tracy、ImGui、CEF、编辑器与 `CAModuleManager::LinkModules()`。
  - 暴露极窄版本化 C ABI 工厂（`CAProfilerBuiltin_GetApi(uint32_t abiVersion)`）供宿主以独立 RAII 句柄动态 `LoadLibraryW` / `FreeLibrary` 装卸；卸载严格执行 `IRuntime::Stop()` → `IRuntime::Drain(timeoutMs) == 0` → 封存落盘 → 销毁会话 → `FreeLibrary`（排空超时保留所有权不悬空崩溃）。
  - 实现每会话独立编号、单调时钟原点、预分配每线程有界记录块、稳态无全局锁写入、总字节/线程/栈深/元数据/异步活动硬上限、按原因分类的丢失计数，以及线程退出后安全保活与非热路径落盘。
  - 在 `Editor/Main.cpp` 与 `Player/Main.cpp` 注册 `ProfilerRuntime`（停采时 `admission == 0` 零开销），并支持 `CascadedPlayer.exe --profile-out <path>` 在开发包携带 `Profiler_Builtin.dll` 时离线抓取独立运行轨迹。
- **US2 · 版本化离线文件（`CAPF` v1.0）与可复算 CLI（`Tools/profiler_cli.py`）**：
  - 定义有版本号的紧凑离线采集格式 `CAPF` v1.0（无损保存 64 位 ID 与纳秒时间戳、线程表、来源表、区间、瞬时标记、计数器、跨线程异步活动与分类损失统计），解析端对未知主版本、截断、篡改长度与非法引用给出可定位诊断。
  - 新增 `Tools/profiler_cli.py`（纯 Python 标准库，对齐 `Tools/profile.py` 机读 JSON 风格），提供 `validate`、`summary`、`html` 三命令：按采样点与线程统计调用次数、包含耗时、扣除直接子区间并集的自身耗时、P50/P95/P99、并行工作总量与墙钟跨度分离、异步活动单列；缺失记录禁止补零，`--strict` 拒绝有损采集。
- **US3 · 离线自包含 HTML 时间线与编辑器可选薄控制入口**：
  - `Tools/profiler_cli.py html` 与内置导出器产出单文件自包含 HTML（内嵌样式/脚本/数据、零网络/外链、无源码或 Markdown 跳转、XSS 安全转义、无损整数/BigInt 相对纳秒差值），支持线程与名称筛选、缩放、父子调用树、计数器曲线与丢事件告警。
  - 新增极窄 4 方法 `CA_BIND()` 编辑器控制契约 `cs_script::IProfilerControl`（仅编入 `Scripting.Editor.dll`，不修改既有 `IProfilerApi`，按 `--update-ids` → `--update-methods` 顺序追加 1 个接口 ID、4 个业务方法及生成器标准物理槽，既有 604 槽全量不变，并在 `CSharpHost` `kBindingPolicies` 登记需要实例）；`Editor/Main.cpp` 实现该契约并在帧回调外执行 `Drain`/封存/卸载，动态装卸 `Profiler_Builtin.dll`，`ImGuiEditorShell` 提供「性能采集」菜单与状态摘要（录制/停止/丢事件数/导出并打开 HTML），模块缺失时优雅灰显零崩溃。

## Non-Goals

- 不依赖 Tracy 服务、网络或外链 CDN；不引入常驻采集；不在本阶段记录 GPU 查询（由 `P5` `correlate-gpu-graph-timings` 承接）。
- 不向 `Scripting.Managed.dll`（纯 Runtime）或 `IProfilerApi` 注入任何控制面或编辑器耦合。
- 不修改 `CAModuleManager` 的单次链接生命周期契约（`Profiler_Builtin.dll` 通过独立版本化 C ABI 工厂装卸）。

## Capabilities

### New Capabilities

- `builtin-profiler-capture` — 独立可装卸 `Profiler_Builtin.dll` 有界采集、版本化离线文件、可复算 CLI、自包含 HTML 时间线与编辑器可选薄控制面。

### Modified Capabilities

- 无。

## Impact

- 依赖 `P1`（`ProfilerRuntime`）、`P3`（`IProfilerApi`）与 `PKG-03`（`Scripting.Editor.dll` 拆分与 `development` 导出携带规则）。
- 涉及新增 `Profiler_Builtin/`、`Interface/ScriptHost/header/ScriptHost/IProfilerControl.h`（仅绑入 `Scripting.Editor.dll`）、`Editor/Main.cpp`、`Player/Main.cpp`、`Scripting/Editor/ImGuiEditorShell.cs`、`IMGUIContext/IMGUIContext.cpp`（新增中文字形）、`Tools/CodeGen/{interface-ids.lock,binding-methods.lock}`、`Tools/profiler_cli.py`、`Tools/stage_engine_sdk.py` 及 `Test/ProfilerTests/`。
