# Design: Built-in Unloadable Profiler Module, Offline CLI/HTML & Optional Editor Entry (`P4`)

## Context

- `ProfilerRuntime/Runtime.cpp` 已实现跨 DLL 共享的 `caprof::IRuntime`（含原子 `admission` 准入字、`Start(name, choices)`、`Stop()`、`Drain(timeoutMs)` 与 `Observe` 单观察者回调，`CSharpHost` 已占用该观察者槽向托管 `Profiler.cs` 推送代次）。
- `ThreadManager`、`VulkanRenderBackendNew`、`D3D12RenderBackend`、`CSharpHost` 在 `Init` 时均从 `IModuleManager` 获取 `caprof::IRuntime` 并调用 `caprof::Bind(runtime)`；而 `Editor/Main.cpp` 与 `Player/Main.cpp` 虽已在 CMake 中链接 `ProfilerRuntime`，但尚未通过 `CA_ADD_MODULE` 注册它。
- `CAModuleManager` 是严格单次链接契约（`LinkModules()` 后关闭注册且仅在析构时 `FreeLibrary`），因此运行时可动态装卸的 `Profiler_Builtin.dll` 必须作为独立 `SHARED` 库通过版本化 C ABI 工厂按需 `LoadLibraryW` / `FreeLibrary` 管理。
- 经 `PKG-03` 拆分后，`Scripting.Managed.dll` 为纯运行时程序集，`Scripting.Editor.dll` 单向引用它并独占编辑器 UI 与编辑器绑定。

## Goals / Non-Goals

- **Goals**:
  1. `Profiler_Builtin.dll` 完全独立于编辑器、ImGui、CEF 与 Tracy，可在运行时反复装载、采集、排空、落盘、卸载（`GetModuleHandleW == nullptr`），且 `release` 发布包默认零携带。
  2. 多线程有界预分配内存 + 稳态无全局锁热路径 + 完整分类丢弃计数 + 线程退出保活。
  3. 确定性 `CAPF` v1.0 离线文件、纯 Python 标准库 CLI 聚合、无外链自包含 HTML 时间线，以及 `Scripting.Editor.dll` 内可选薄控制入口。
- **Non-Goals**:
  - 不在 `P4` 中采集 GPU 时间戳查询（留给 `P5` `correlate-gpu-graph-timings` 以向后兼容扩展段叠加）。
  - 不改动 `cs_script::IProfilerApi` 既有 8 个插桩方法与热路径零分配契约。

## Decisions

### D1. 独立可装卸动态模块 `Profiler_Builtin.dll` 与安全卸载生命周期
1. **构建与产物**：`Profiler_Builtin/CMakeLists.txt` 构建 `SHARED` 目标 `Profiler_Builtin`（产出 `Profiler_Builtin.dll`，受 `option(CA_BUILD_PROFILER_BUILTIN ... ON)` 控制），仅链接 header-only `Profiler`（`Interface/Profiler`）与系统基础库；零依赖 `IMGUI`、`CefWebView`、`Tracy`、`CSharpHost`、`RenderBackend`。
2. **版本化 C ABI 工厂（`Profiler_Builtin/header/Profiler/BuiltinApi.h`）**：
   - 导出单一 C 符号 `extern "C" CA_PROFILER_BUILTIN_API uint32_t CAProfilerBuiltin_GetApi(uint32_t abiVersion, CAProfilerBuiltinApi* outApi)`；
   - `CAProfilerBuiltinApi` 提供：`CreateSession(const CAProfilerBuiltinBudget*)`、`DestroySession(handle)`、`GetBackend(handle)`（返回 `caprof::IBackend*`）、`SealAndWriteFile(handle, utf8Path, outStats)`、`GetStatus(handle, outStats)`、`ReserveGpuExtensionHook(...)`（供 `P5` 扩展）。
3. **宿主 RAII 装卸器（`ProfilerRuntime` 或 `Interface/Profiler/header/Profiler/BuiltinHost.h`）**：
   - **装载与开始**：`LoadLibraryW("Profiler_Builtin.dll")` → 校验 `abiVersion` → `CreateSession(budget)` → `IRuntime::Start("builtin", { backend })`；
   - **停止与安全卸载**：`IRuntime::Stop()`（关闭 `admission` 高 32 位并推送至 `CSharpHost`/托管侧）→ `IRuntime::Drain(timeoutMs)`；
     - 若返回 `0`（零在途操作与未关令牌）：调用 `SealAndWriteFile`（在独立写盘线程或控制线程完成，业务线程永不阻塞写盘）→ `DestroySession` → `FreeLibrary(hModule)`（卸载后 `GetModuleHandleW(L"Profiler_Builtin.dll") == nullptr`）；
     - 若排空超时（返回值 > 0）：**禁止销毁实例或 `FreeLibrary`**，保留运行时所有权、导出已安全封存部分或报告未完成状态，防止任何工作线程悬空访问。
   - **进程集成**：
     - `Editor/Main.cpp` 与 `Player/Main.cpp` 启动时注册 `ProfilerRuntime` 并 `caprof::Bind(runtime)`（未录制时 `admission == 0`，经 P0 基准验证与 `off` 零统计回归）；
     - `Player/Main.cpp` 支持可选命令行 `--profile-out <path.capf>`（及可选 `--profile-budget-mb <N>`）：仅当同目录存在 `Profiler_Builtin.dll`（例如 `PKG-03` `development` 包通过 `includeModules: ["Profiler_Builtin"]` 带出）时自动装载录制并在干净退出前排空写出；若传入 `--profile-out` 但 `Profiler_Builtin.dll` 不存在则显式报错非零退出。

### D2. 有界预分配内存模型与无锁热路径
- 每次采集会话持有独立 `sessionId`、单调时钟原点（`QueryPerformanceCounter` / `steady_clock` 纳秒基准）和显式 `Budget`：
  - `maxBytes`（默认 16 MiB，可配）、`maxThreads`（默认 64）、`maxStackDepth`（默认 128）、`maxMarkers`（默认 8192）、`maxAsyncActivities`（默认 4096）。
- 预分配固定槽位的每线程有界记录块数组：
  - 线程首次写入时以短临界区领取槽位并绑定 `thread_local` 槽索引（附线程销毁钩子将槽标为已退出但数据保留归会话持有，不依赖该线程下一次任务即可封存）；
  - 稳态同步热路径（`Begin` / `End` / `Mark` / `Counter`）仅写入本线程私有固定块与每线程原子计数，**经 `IRuntime` 完整业务调用链零全局互斥锁争用、零堆分配**；
  - **同步消除 `ProfilerRuntime` 异步活动表全局锁与堆分配瓶颈**：将 `ProfilerRuntime/Runtime.cpp` 中原有的 `std::mutex activities` + `std::set<Token>` 替换为预分配有界定长开放寻址/原子槽位表（与会话 `maxAsyncActivities` 上限对齐），使跨线程 `BeginAsync`/`EndAsync` 经真实 `IRuntime` 完整调用链也满足热路径零堆分配与无全局阻塞锁，并通过真实 `IRuntime` 入口压测验证；
  - 优先记录完整父子区间（含 `parentEventId` 与线程内递增 `seq`）；发生槽耗尽、块满、栈超深、元数据满或异步表满时**按完整事件丢弃**，按 `DropReason`（`ThreadBudget` / `BufferFull` / `StackOverflow` / `MarkerBudget` / `AsyncBudget` / `IncompleteParent`）分别原子递增丢失计数，缺父区间显式标记 `INCOMPLETE`，严禁伪造配对。

### D3. 版本化离线采集格式（`CAPF` v1.0）
- 紧凑小端二进制容器，便于零依赖 C++ 快速写出与 Python `struct` 严格解析：
  - Header：`magic = "CAPF"`（4B）、`major = 1`（u16）、`minor = 0`（u16）、`flags`（u32）、`sessionId`（u64）、`clockOriginNs`（u64）、`clockFreqHz`（u64）、`sectionCount`（u32）；
  - 分段表（Chunked `sectionType`, `offset`, `byteLength`, `recordCount`，便于 `P5` 以新 `sectionType` 向后兼容扩展）：
    1. `THREADS`（`threadId` u64, `name` UTF-8）
    2. `MARKERS`（`markerId` u64, `name`, `category`, `function`, `file`, `line` u32）
    3. `ZONES`（`eventId` u64, `parentEventId` u64, `threadIndex` u32, `markerId` u64, `beginNs` u64, `endNs` u64, `seq` u64, `flags` u32）
    4. `MARKS`（`threadIndex` u32, `markerId` u64, `timestampNs` u64）
    5. `COUNTERS`（`threadIndex` u32, `markerId` u64, `timestampNs` u64, `value` f64）
    6. `ASYNC`（`activityId` u64, `markerId` u64, `beginThread` u32, `endThread` u32, `beginNs` u64, `endNs` u64, `flags` u32）
    7. `LOSS_AND_META`（各类 `DropReason` 精确计数、预算参数、`drainedCleanly` 标志、捕获起止时间）。
- 解析端严格校验文件长度、段边界无重叠/不越界、记录数与字节长匹配、字符串 UTF-8 合法性、未知 `major` 拒绝、`threadIndex`/`markerId`/`parentEventId` 引用合法性，任意损坏均返回可定位诊断码。

### D4. 可复算 CLI（`Tools/profiler_cli.py`）与自包含离线 HTML 时间线
- **CLI（纯 Python 标准库，零外部依赖）**：
  - `validate <file.capf> [--strict] [--json]`：结构、引用与完整性校验；`--strict` 对任意非零丢失计数或 `drainedCleanly == false` 返回非零退出码（`3`）；
  - `summary <file.capf> [--strict] [--json]`：输出版本化机读 JSON（对齐 `Tools/profile.py` 的 `schemaVersion: 1`、`units: "ms"` 与退出码约定），按 `(marker, thread)` 与全局统计：调用次数、包含总耗时、**扣除直接子区间并集后的自身耗时（self time）**、P50/P95/P99；严格分开统计**并行工作总量**与**墙钟跨度**；跨线程异步活动单列且不扣减同步父区间；缺失/不完整区间禁止补零。
  - `html <file.capf> --output <report.html> [--strict]`：与 `summary` 共用同一份聚合器生成单文件自包含 HTML。
- **自包含 HTML 页面**：
  - 零 `<script src>` / `<link href>` 外链，零源码或 Markdown 路径跳转；所有文本节点经 HTML/JSON 安全转义（防 XSS 注入测试）；
  - 所有 64 位时间戳以字符串/BigInt 无损嵌入并转换为相对 `clockOriginNs` 的整数纳秒差值计算，确保超过 `Number.MAX_SAFE_INTEGER`（`2^53 - 1`）的相邻时间戳差值不失真；
  - 支持按线程与名称实时过滤、时间轴缩放平移、点击区间定位父子调用栈、计数器折线图，以及顶部醒目的丢失/未排空告警横幅。

### D5. 编辑器可选薄控制面（位于 `Scripting.Editor.dll`）与帧外安全停采
- 新增窄 `CA_BIND()` 接口 `Interface/ScriptHost/header/ScriptHost/IProfilerControl.h`（4 个业务方法：`IsAvailable()`、`StartCapture(outputPath, maxBytes)`、`StopCapture(timeoutMs)`、`StatusJson()`）：
  - 在 `Tools/CodeGen/binding_inputs.py`（绑定与宿主登记输入）、`Tools/CodeGen/check_bindable_audit.py` 映射与 `openspec/changes/archive/2026-10-18-csharp-bindable-surface/evidence/bindable-audit.md` 登记该接口；
  - 在 `CSharpHost/private/CSharpHost.cpp` 的 `kBindingPolicies` 中新增 `{ kBindingInterfaceIdcs_script__IProfilerControl, true }`（Player 进程不创建实例，`GetInterfaceApi` 对未登记实例安全返回空）；
  - 依次执行 `python build.py --config Debug --update-ids`（向 `interface-ids.lock` 追加 1 个接口 ID）与 `python build.py --config Debug --update-methods`（向 `binding-methods.lock` 追加这 4 个业务方法及生成器标准基础/字符串双段槽，预计 +11 物理槽；既有 604 槽身份与偏移全部不变）；
  - `CodeGen` 将 `cs_script__IProfilerControl.Bindings.cs` 归入 `Scripting.Editor.dll`（与 `IImGui`/`ICefPanel` 同归编辑器程序集，**零进入纯运行时 `Scripting.Managed.dll`**！）。
- **`Editor/Main.cpp` 帧外异步排空停采（避免 `Editor.OnFrame` 自锁）**：
  - `ImGuiEditorShell.OnFrame()` 自身持有 `Profiler.Scope("Editor.OnFrame")`，因此在 ImGui 按钮回调内同步调用 `IRuntime::Drain()` 必然因本线程作用域未退出而超时；
  - `IProfilerControl::StopCapture(timeoutMs)` 仅原子关闭准入（`IRuntime::Stop()`）并记录待完成的停止请求（立即返回，不阻塞 ImGui 帧回调）；
  - 待当前帧 `OnFrame()` / `ScriptHost->Tick()` 完整退出后，由 `Editor/Main.cpp` 主循环帧边界执行 `IRuntime::Drain(timeoutMs)` → 封存落盘 `.capf` → 后台生成自包含 `.html` → `DestroySession` → `FreeLibrary` 卸载 `Profiler_Builtin.dll`，并将最新状态与输出路径反映到 `StatusJson()`。
- `ImGuiEditorShell` 在顶部 `窗口` 或 `工具` 菜单新增「性能采集...」轻量浮动窗（开始录制 / 停止并生成报告 / 打开 HTML 报告 / 当前状态与丢失计数）；若 `IProfilerControl` 未注册或 `IsAvailable() == false`，界面清晰提示「未安装 Profiler_Builtin 模块」且按钮置灰。新增中文字符全部补入 `kEditorUiExtraGlyphs` 并通过 `check_project_manager.py` 静态覆盖校验。

## Risks / Trade-offs

- **安全卸载与迟到线程竞态**：通过 `IRuntime::Stop()` 关闭原子准入字 + `IRuntime::Drain(timeoutMs) == 0` 作为唯一卸载前置条件；排空未归零时宁可泄漏会话内存保活至进程退出也绝不提前 `FreeLibrary`。
- **JS 53 位精度截断**：原始纳秒时间戳可能接近 `2^53` 或更大，HTML 端统一用 `BigInt` 计算相对纳秒后再转双精度毫秒显示，单测显式构造 `> 2^53` 相邻时间戳样本验证。
- **P0 停采成本回退**：在 `Editor/Main.cpp` 与 `Player/Main.cpp` 接入 `ProfilerRuntime` 后，复跑 `Tools/check_profiler_cost.py` 与双配置 `check_editor_launcher.py` 确认未录制态零性能回退。
