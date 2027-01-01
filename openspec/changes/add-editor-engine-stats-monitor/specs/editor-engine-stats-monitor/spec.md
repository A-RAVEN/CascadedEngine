# editor-engine-stats-monitor Specification

## Purpose
定义编辑器内零外部浏览器的引擎语义实时性能监视器，提供实时帧阶段堆叠图、点击定格与逐帧步进、GPU 显存与渲染/脚本/实体域实时归因、点击定位场景实体、`CLI-01` 通用命令接入及真桌面交互验收。

## ADDED Requirements

### Requirement: 零外部浏览器的原生实时引擎语义性能监视器

`CascadedEditor`（通过 `Scripting.Editor.dll` 与 `IMGUIContext` 通用绘图原语）MUST 提供可停靠、零外部浏览器、零 CEF 依赖的「性能监视器」面板：
- 初次打开 MUST 自动设置可读初始尺寸并置前聚焦，不得被遮挡或缩成极小标题栏；
- 顶部 MUST 以原生 `ImDrawList` 实时渲染最近 300 帧的多阶段堆叠柱状图（含 `16.67ms` / `33.33ms` 参考线），支持点击任意帧柱条立即暂停定格与键盘 `← / →` 逐帧步进对比；
- MUST 展示 Tracy 无法直接提供的引擎域语义指标：C++/C# 各阶段耗时、节流采样的 GPU 显存与瞬态池占用（经公开 `gpu_memory::Provider`；默认关闭 `Status::Disabled` 时诚实提示 `CASCADED_GPU_MEMORY_STATS=1` 开启方式而不伪造数据，开启后展示真实非零读数）、场景实体/资源计数、以及基于 `EntityBehaviorHost` 真实逐实例计时的按 `EntityBehavior` 与实体归因排行；
- 面板内 MUST NOT 通过弹出外部系统浏览器作为性能查看入口（离线 `.capf` 录制保留供 `Tools/profiler_cli.py` CI 复算，深度微剖析导流至 `Profiler_Tracy`）。

#### Scenario: 打开监视器实时查看帧图、点击定格、验证显存状态并一键定位慢脚本实体
- **WHEN** ① 在纯净默认环境运行编辑器并点击 `窗口 -> 性能监视器`（或通过 `cascaded call monitor.open`），运行若干帧后点击柱状图中的某一帧；② 在开启 `CASCADED_GPU_MEMORY_STATS=1` 且包含真实挂载 `EntityBehavior` 的试玩场景中打开监视器并点击行为归因行
- **THEN** ① 面板正常展开置前、实时柱状图显示真实非零帧耗，点击柱条进入暂停定格态，显存区诚实呈现未启用提示且全程零外部浏览器弹出；② 显存区与 `monitor.snapshot` 返回 `gpuMemoryStatus == "ok"` 有效非零显存读数，逐行为归因列出真实 `EntityBehavior` 耗时，点击行为行通过 `SetSingleSelection` 选中对应实体并在 `Inspector` 中展示

#### Scenario: 严格封装、低开销与普通渲染路径零计时污染
- **WHEN** 监视器处于关闭或打开实时监控状态，运行 `Tools/check_gpu_timing.py`、`Tools/check_interface_encapsulation.py` 与 `Tools/check_standalone_player.py`
- **THEN** 普通 `ExecuteGraph` 保持零 GPU 时间戳查询与零额外同步；`IMGUIContext` 不依赖任何 Profiler 业务或 `Profiler_Builtin` 私有实现；`Scripting.Managed.dll` 与 `release` 导出包零监视器代码残留

### Requirement: 接入通用命令总线与真桌面交互截图门禁

性能监视器 MUST 向 `CLI-01` 命令总线自注册 `monitor.open`、`monitor.close`、`monitor.pause`、`monitor.resume`、`monitor.select_frame` 与 `monitor.snapshot`，并且 `Tools/check_editor_launcher.py --interactive` MUST 在 Vulkan 与 D3D12 双后端上真实打开监视器、验证实时帧统计与定格交互并产出可供目视核验的关键态截图。

#### Scenario: CLI 自省调用与双后端真桌面交互门禁通过
- **WHEN** 通过 `cascaded call monitor.open` 与 `cascaded call monitor.snapshot --json` 控制运行中的编辑器，并执行 `python Tools/check_editor_launcher.py --interactive`
- **THEN** `monitor.snapshot` 返回包含有效帧数、阶段耗时与引擎域计数的结构化 JSON；双后端真桌面交互门禁全部通过且关键态截图清晰呈现堆叠帧图与明细表
