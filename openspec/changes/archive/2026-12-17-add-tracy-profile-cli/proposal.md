## Why

编辑器空场景的 CPU 侧 Present 间隔均值约 1 ms，仍出现过 238 ms 长帧。采集、筛选和前后对比依靠临时脚本，无法可靠复用到下一次无人值守测试，也容易混用构建或遗漏启动阶段。

## What Changes

- US1 提供 `python Tools/profile.py capture --editor --duration 30`，使用已有 Tracy 后端自动录制 Vulkan 或 D3D12 交互编辑器，保留轨迹、运行条件与退出证据。
- US2 用 `report` 离线统计 CPU 区间、调用次数、独占耗时及帧间隔分布，提供终端摘要和有版本的 JSON。
- US3 用 `spikes` 按毫秒阈值定位长帧，展示涉及的帧、线程、区间和未覆盖时间，区分启动与持续运行。
- US4 用 `compare` 对照两份轨迹，给出变化量、可比性和可选回归判定。以固定样本与真实双端采集验证，补充网页使用说明。

## Non-goals

不实现 P4 内置采集后端、P5 GPU 计时关联、Tracy GUI 自动化、常驻服务或专用渲染线程。本次不修改 CEF、热重载和 GPUGraph 的调度策略，也不承诺消除当前尖峰。

## Capabilities

### New Capabilities

- `tracy-profile-cli` — 可无人值守的编辑器采集、离线 CPU 统计、长帧定位与可复核的前后对比。

### Modified Capabilities

无。沿用 `tracy-profiler-backend`、`managed-profiler` 和现有编辑器区间的事件语义。

## Impact

主要涉及 Tools、自动化测试与网页手册。复用 `Tools/check_tracy.py` 的端口隔离和轨迹校验方式，以 `GPUBackendTester` 的 `TestEditorImGuiShell` 为首个负载。录制需要 Windows 交互桌面、启用 Tracy 的构建和匹配的命令行工具。离线分析只需 Python 和兼容的导出器。默认构建、C++ / C# 插桩接口及静默回归不新增依赖。
