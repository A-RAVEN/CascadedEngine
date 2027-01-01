# editor-frame-pacing-audit Specification

## Purpose
定义编辑器冷启动与稳态帧步调的可复算实测审计契约、多维度对照归因基线、长帧治理防作弊边界，以及优化后双后端稳态零百毫秒卡顿回归要求。

## ADDED Requirements

### Requirement: 可复算编辑器帧步调实测与对照归因

引擎工具链 MUST 提供可重复执行的无抢焦点帧步调实测入口 `Tools/check_editor_frame_pacing.py`，基于真实 `CascadedEditor.exe --background-input`、`CLI-01` `CommandBus` 与 `Profiler_Builtin.dll`（`CAPF`）采集同构建、同场景下的冷启动与稳态帧耗时数据：
- MUST 分别报告冷启动窗口与稳态窗口（与 2026-12-17 观测一致，跳过前 60 帧冷启动后连续采样）的每分钟超过 `16.67 ms`、`50 ms`、`100 ms` 帧数，以及 P50 / P95 / P99 / Max；
- MUST 保留最慢帧时间线及对应 `CAPF` 子区间归因（覆盖 `Editor.ServiceTick`、`Editor.ServiceEvents`、`Editor.CefPump`、`Editor.AdvanceScripts`、`Editor.RenderDocument`、`contextWait`/`validate`/`executor.resources`）；
- MUST 支持对照实验（空场景 vs `PhysicsSandbox3D`、CEF 资产页 vs 空白页、静止 vs 脚本热重载），严禁仅凭猜测归因。

#### Scenario: 同构建下完成空场景与 3D 沙盒双后端基线与优化后对照采集
- **WHEN** 在同一构建的 `RelWithDebInfo` 产物上对空场景与 `PhysicsSandbox3D` 分别运行 `Tools/check_editor_frame_pacing.py`（覆盖 Vulkan 与 D3D12）
- **THEN** 工具 MUST 产出结构化 JSON/文本报告与最慢帧 `CAPF` 摘要，完整给出冷启动与稳态分列统计及 Top 热点区间归因，且全程不抢占 OS 前景焦点

### Requirement: 消除主线程百毫秒级偶发长帧且严禁削弱功能遮羞

编辑器主循环在保持全部既有面板（SceneView、Hierarchy、Inspector、Console、CEF 资产浏览器）开启、保留每帧真实 CEF 消息泵与真实输入路由、且不通过限帧或拉大预热窗口隐藏尖峰的前提下，MUST 消除实测确证的引擎侧主线程同步阻塞长帧：
- 稳态运行窗口内（跳过前 60 帧后连续运行），由引擎自身 `Editor.ServiceTick` / `Editor.ServiceEvents` / `Editor.AdvanceScripts` / `Editor.CefPump` / `executor.resources` 导致的 `>= 100 ms` 帧数 MUST 为 `0`；
- 优化后不得破坏脚本热重载、试玩中保存隔离、资产自动重导入、CEF 资产浏览器交互或双后端渲染像素一致性。

#### Scenario: 稳态连续采样与脚本热重载交互均无引擎侧百毫秒长帧且全门禁零回归
- **WHEN** 在优化后的 `CascadedEditor.exe` 上执行空场景与 `PhysicsSandbox3D` 双后端稳态帧步调采集及脚本热重载对照，并运行全套静默与后台 `--interactive` 门禁
- **THEN** 稳态窗口内引擎侧 `>= 100 ms` 长帧计数 MUST 为 `0`，冷启动与稳态 P95/P99 相对优化前同机基线明显改善，且双后端像素、热重载、资产浏览器与 `check_editor_launcher.py --interactive` 100% 通过
