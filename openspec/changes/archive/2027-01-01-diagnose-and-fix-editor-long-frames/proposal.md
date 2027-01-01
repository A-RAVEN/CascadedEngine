# Proposal: Diagnose and Fix Editor Long-Frame Stutters (`PERF-01`)

## Why

- `docs/backlog.md` 长期挂账「[2026-12-17] 编辑器空场景偶发百毫秒长帧」（Vulkan 720×480 下观测到 `Editor.CefPump` 235 ms、`Editor.AdvanceScripts` 128 ms、`executor.resources` 101 ms），一直缺少系统性对照归因与根治。
- 在刚刚交付 `P4/P5`（独立可装卸 `Profiler_Builtin.dll`）、`P6`（内置实时性能监视器）、`CLI-01`（`CommandBus`）与零抢焦点后台通道后，我们已对当前 `main` 执行首轮实测（`PhysicsSandbox3D`，Vulkan `1280×720`，`CASCADED_EDITOR_SLOW_FRAME_MS=16`）：
  - `frame=2` 出现 `scriptTick=549.92 ms`（`Editor.ServiceTick` 自耗主导）+ `imgui=231.16 ms`；
  - `frame=3` 出现 `cef=72.81 ms`（`Editor.CefPump`）；
  - `frame=18` / `frame=30` 出现 `gpuExecute=43.57 ms / 45.08 ms`（`contextWait p95=42.97 ms`、`validate p95=11.08 ms`）；
  - `frame=19/21/24` 出现 `editorService=15.57–28.06 ms`（`Editor.ServiceEvents p95=15.55 ms`）。
- 必须严格遵循「先测后改（Measure First）」红线：先用 `P4/P5/P6` 工具链在空场景与 `PhysicsSandbox3D`、Vulkan 与 D3D12 上完成冷启动与稳态长帧基线采样与对照归因，再针对实测确证的根因逐项消除主线程同步阻塞与长帧毛刺，同时固化为可重复运行的帧步调回归工具。

## What Changes

1. **可复现编辑器帧步调实测与对照采集脚本（`Tools/check_editor_frame_pacing.py`）**：
   - 基于 `CascadedEditor.exe --background-input` + `CLI-01` `CommandBus` + `Profiler_Builtin.dll`（`profiler.start/stop`）与 `CASCADED_EDITOR_SLOW_FRAME_MS`，在零抢焦点条件下对同构建、同场景执行冷启动与稳态（不少于 30s / 60s 采样窗口）采集；
   - 按 `docs/backlog.md` 验收口径输出每分钟超过 `16.67 ms`、`50 ms`、`100 ms` 帧数、P50 / P95 / P99 / Max 帧耗，并保留最慢帧 `CAPF` 时间线与 Top 归因区间（`Editor.ServiceTick`、`Editor.ServiceEvents`、`Editor.CefPump`、`Editor.AdvanceScripts`、`Editor.RenderDocument`、`contextWait`/`validate`/`executor.resources`）；
   - 支持对照实验模式（空场景 vs `PhysicsSandbox3D`、CEF 资产页 vs 空白页、静止 vs 脚本热重载/试玩中保存），验证归因而非拍脑袋猜测。
2. **基于实测归因消除主线程长帧阻塞（严禁限帧、关面板或扩大预热遮羞）**：
   - **`Editor.ServiceTick` / `Editor.ServiceEvents` / `Editor.AdvanceScripts`**：拆分冷启动目录扫描、资产哈希/缩略图生成、文件监控事件处理与脚本构建触发，将磁盘 I/O 与重型扫描/编译彻底移出主线程同步阻塞路径（主线程仅消费有界时间片或无锁队列就绪结果）；
   - **`Editor.CefPump`**：基于空白页 vs 资产页对照实测定位长帧成因（如同步资产列表全量序列化/IPC 突发或单帧无界 `CefDoMessageLoopWork`），将重型资产列表构建异步化/分片化并保留每帧真实泵出与交互响应；
   - **渲染提交与 `contextWait` / `validate` / `executor.resources`**：关联同次图执行的完成点与资源准备，消除编辑器主循环中不必要的同步等待、重复缓冲/描述符校验或冗余资源重建，保持双后端像素与既有同步/诊断零回归。
3. **关闭 `docs/backlog.md` 长帧挂账并沉淀前后对比证据**：
   - 记录优化前后同机、同场景、同构建配置的可复算对比数据（冷启动与稳态分开报告），并将 `[2026-12-17] 编辑器空场景偶发百毫秒长帧` 从待办移入已解决记录。

## Capabilities

### New Capabilities
- `editor-frame-pacing-audit`: 定义编辑器冷启动与稳态帧步调可复算审计契约、多维度对照归因基线、长帧治理边界（严禁限帧/关面板/隐藏预热）及优化后双后端稳态回归门槛。

### Modified Capabilities
- （无：不改 `IWindow` / `IImGui` / `CRenderBackend` / `ICommandBus` 公开绑定契约，保持 `interface-ids.lock` 与 `binding-methods.lock` 零变更。）

## Impact

- **Affected Components**: `Scripting/Managed/Editor/`（`EditorService`、`EditorAssetReimporter`、`ImGuiEditorShell`、`GameScriptReloader` 等）、`CefWebView/`（`CefPanel` 泵出与消息队列，如实测命中）、`Editor/Main.cpp`、`VulkanRenderBackendNew/` / `D3D12RenderBackend/`（仅在实测归因确认命中 `executor.resources`/`contextWait` 时定点修复）、`Tools/check_editor_frame_pacing.py`、`docs/backlog.md`。
- **Binding & ABI Impact**: **0 changes** to `Tools/CodeGen/interface-ids.lock` & `Tools/CodeGen/binding-methods.lock`。
- **Risk**: 低至中——每次改动均以 `Profiler_Builtin` 实测前后对比与全套静默 + 后台交互门禁兜底。
