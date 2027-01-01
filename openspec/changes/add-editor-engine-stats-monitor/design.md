# Design: Editor Engine-Semantic Real-Time Performance Monitor (`P6`)

## Context

- `P4`/`P5` 已提供独立可装卸的 `Profiler_Builtin.dll`、`CAPF` v1.0/v1.1 与双后端时钟校准，同时引擎已有 `Profiler_Tracy`（P0–P3a）承接深度底层微剖析。
- `CLI-01` 提供统一自注册命令总线 `ICommandRegistry` / `ICommandBus`，任何编辑器面板均可自注册可自省的打开/暂停/查询命令。
- 编辑器核心 UI 运行在 `Scripting.Editor.dll`（单向依赖 `Scripting.Managed.dll`），底层经 `IImGui` 转发到 `IMGUIContext`（ImGui Docking）；渲染后端已实现公开的 `gpu_memory::Provider::CaptureMemory` 契约。

## Goals / Non-Goals

- **Goals**:
  1. 在编辑器内提供**零外部浏览器、零 CEF 依赖**的高颜值实时性能监视器，默认可停靠或带合理尺寸自动置前弹出。
  2. 聚焦**Tracy 无法提供的引擎域语义**：帧阶段拆解、GPU 显存与瞬态池、每类 `EntityBehavior` 耗时与关联实体 GUID、场景/资源/DrawCall 计数，支持点击慢脚本直接选中场景实体。
  3. 保持严格封装与低观测开销：开启监视器时单帧 UI 绘制开销 `< 0.3ms`，关闭时零额外开销；`Profiler_Builtin.dll` 仍保持完全独立可卸载，不耦合到 `IMGUIContext` 或 `CascadedPlayer`。
  4. 纳入 `Tools/check_editor_launcher.py --interactive` 真桌面点击打开、定格帧与截图目视核验，彻底杜绝“没实测过界面就宣称可用”。
- **Non-Goals**:
  - 不重复实现 Tracy 的百万级细粒度 Zone 火焰图、调用栈采样或线程锁争用分析（深度微剖析明确导流至既有 `Profiler_Tracy`）。
  - 不在编辑器面板中调用 `Process.Start` 弹出外部 Chrome/Edge 浏览器。
  - 不向 `Scripting.Managed.dll` 或 `CascadedPlayer` 引入任何编辑器监视器代码。

## Decisions

### D1. 保持严格分层与零耦合边界
- **不把 Profiler 业务逻辑写进 `IMGUIContext`**：
  - `IMGUIContext` 仅在 `IImGui` 增量提供 **3–4 个通用、无领域语义的基础 UI 原语**（同步登记 `bindable-audit.md` 并通过 `--update-methods` 增量追加，既有槽零修改）：
    1. `SetNextWindowInitialSize(float width, float height)`（`ImGuiCond_FirstUseEver`，同时修复浮窗/发布弹窗/监视器初次打开过小的问题）；
    2. `StackedFrameGraph(string id, float height, float refLineA, float refLineB, int selectedIndex, uint8[] packedSeries) -> int`（使用 `ImDrawList::AddRectFilled` + `AddLine` 原生绘制最多 300 帧的多阶段堆叠柱状图、参考线与选中高亮，返回本帧鼠标点击的帧索引或 `-1`——通用图表控件，不认识任何 Profiler 业务类型！）；
    3. `ProgressBar(float fraction, string overlay)` / `BeginTable` + `TableNextColumn` + `EndTable`（用于整洁的现代多列对齐表格与占比条）。
  - **所有引擎语义聚合、环形缓冲、实体跳转和布局逻辑全部留在 `Scripting.Editor.dll`（`EngineStatsMonitor.cs`）**，对 `Scripting.Managed.dll` 零污染、对 `Profiler_Builtin.dll` 零强依赖。

### D2. 实时引擎语义数据源（C++ 宿主只读帧遥测 + 托管侧脚本/场景归因）
- **C++ 侧帧遥测与显存统计启用语义（严格遵循 `gpu-memory-statistics` 既有规范）**：
  - `Editor/Main.cpp` 主循环每帧已有 5 段精准计时（`windowPumpMs`, `mainPumpMs`, `scriptTickMs`, `imguiMs`, `gpuExecuteMs`），并按低频（每 `250ms` 一次，避免高频锁竞争）调用既有公开 `dynamic_cast<gpu_memory::Provider*>(pBackend)->CaptureMemory(...)`；
  - **诚实处理显存统计默认关闭状态**：依据既有 `openspec/specs/gpu-memory-statistics/spec.md`，渲染后端仅在初始化时设置 `CASCADED_GPU_MEMORY_STATS=1` 才会启用账本统计，默认纯净启动下 `CaptureMemory` 返回 `Status::Disabled`。遥测 JSON 显式携带 `"gpuMemoryStatus": "ok" | "disabled" | "unsupported"`——未启用时面板清晰提示“显存统计未启用（启动时设置 `CASCADED_GPU_MEMORY_STATS=1` 可开启）”且绝不伪造 0 值或强开破坏默认零开销红线；启用时展示真实已用/总显存、池化缓冲与瞬态内存读数；
  - 将最新单帧遥测摘要随 `IProfilerControl::TelemetryJson()` 纯只读暴露给 `Scripting.Editor.dll`，不新增任何渲染后端私有访问或 PE 导出。
- **托管侧真实逐行为归因**：
  - `EntityBehavior.OnUpdate` / `OnFixedUpdate` 的实际逐实例调度位于 `Scripting/Managed/Scene/EntityBehaviorHost.cs`；在其内提供一个极轻量、默认关闭的按需统计开关/回调槽（零编辑器引用，关闭时仅一次布尔判断、零计时与零堆分配），开启后按逐行为实例记录真实 `Stopwatch` 耗时及 `(BehaviorTypeName, EntityGuid, EntityName)`；
  - 所有聚合、环形缓冲与 UI 渲染均留在 `Scripting.Editor.dll`（`EngineStatsMonitor.cs`），同步汇总当帧场景实体数、网格实例数、材质/着色器/音频/UI 节点数及 `Editor.SlowTick` 子阶段（`editorService / cef / scene / game`）。
- **显式 GPU Pass 采样（延后至后续独立 change，严格尊重 P5 零开销红线）**：
  - 默认关闭（普通 `ExecuteGraph` 保持 0 GPU 查询、0 额外同步，`check_gpu_timing.py` 双后端持续门控）；
  - 本期聚焦实时 5 段帧拆解、300 帧堆叠图、`EntityBehavior` 归因与节流显存统计；单帧 `ExecuteGraphTimed` Pass 快照按钮留作后续可选扩展（不在本期 `spec.md` MUST 范围）。

### D3. 面板交互、视觉品质与双向编辑器联动
- **菜单与快捷键**：顶部 `窗口 -> 性能监视器`（勾选同步开关状态，打开时自动 `SetNextWindowInitialSize(880, 560)` + `FocusWindow`，允许自由停靠到编辑器任意 Dock 区域）。
- **视觉设计（告别“糙浮窗”）**：
  - 顶部 KPI 条：当前 FPS、帧耗时（当前 / P95 / 最大）、GPU 显存占用（已用 / 预算）、活实体与脚本数；
  - 核心堆叠柱状图（高 150px，由零领域耦合的通用 `IImGui::StackedBarChart` 绘制）：深色画布背景、`Script`（蓝）、`GPUExecute`（绿）、`ImGui`（紫）、`Window/Other`（灰），两条水平参考线按传入数值 `16.67` 与 `33.33` 通用标注，图例由面板自身绘制；点击任意柱条自动暂停采样并高亮锁定该帧，窗口聚焦时键盘 `← / →` 步进前后帧，点「恢复实时」继续滚动；
  - 底部 4 个清晰标签页：
    1. **脚本与实体**：表格按耗时降序展示 `Behavior 类型 | 实体名 | 耗时(ms) | 占比 | 定位`——点击行或「定位」按钮调用 `Document.SetSingleSelection(entityId)`、清除资产选中态并调用 `FocusWindow("Inspector")`；
    2. **阶段拆解**：树形/表格展示本帧 C++ 5 段 + C# 4 段耗时及占比进度条；
    3. **显存与资产**：GPU 显存分类、池化/瞬态统计、场景实体/资源/着色器计数；
    4. **离线录制 / Tracy**：保留 `Profiler_Builtin` 录制 `.capf`（显示保存路径与 CLI 复算命令，**不弹外部浏览器**），并显示 `Profiler_Tracy` 可用状态与连接提示。

### D4. `CLI-01` 命令自注册与双门禁真桌面实测
- 监视器启动时通过 `CLI-01` 自动注册：
  - `monitor.open` / `monitor.close` / `monitor.pause` / `monitor.resume` / `monitor.select_frame` / `monitor.snapshot`（返回当前或指定帧的 JSON 指标）。
- `Tools/check_editor_launcher.py --interactive` 新增双后端独立验收阶段：
  - **纯净默认环境（剥离 `CASCADED_*`）**：在 `PhysicsSandbox3D` 上真前台打开「性能监视器」→ 验证实时帧柱图非空滚动、点击柱条定格帧并保存截图目视核验，并确认显存区诚实展示 `disabled` 提示而非伪造零值；
  - **显存统计启用与真实 `EntityBehavior` 归因联动验收**：通过带 `CASCADED_GPU_MEMORY_STATS=1` 及真实挂载 `EntityBehavior` 的试玩场景（复用 `check_external_project.py` 已有最小行为工程构造方式），验证 `monitor.snapshot` 返回有效 `gpuMemoryStatus == "ok"` 非零显存读数与真实逐行为耗时条目，并验证点击行为行后 `Document` 正确选中该实体并聚焦 `Inspector`。

## Risks / Trade-offs

- **新增 `IImGui` 通用绘图原语的绑定锁变更**：严格遵循既定 `--update-methods` 追加规则（仅向 `IImGui` 追加方法槽，既有 615+ 槽一字不动），并同步更新 `bindable-audit.md`。
- **高频调用 `CaptureMemory` 的锁竞争**：显存统计在宿主侧节流至每 `250ms` 采样一次并缓存，避免每帧触发渲染后端显存锁竞争。
