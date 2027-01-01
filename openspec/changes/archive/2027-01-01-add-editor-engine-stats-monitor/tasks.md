# Tasks: add-editor-engine-stats-monitor (`P6`)

## 1. Generic ImGui Chart/Table Primitives & Host Frame Telemetry

- [x] 1.1 [P] [US1] 在 `IMGUIContext/header/IMGUIContext/IImGui.h` 与 `ImGuiBinding.h` 增量新增无业务语义的通用基础原语：`SetNextWindowInitialSize`、`StackedFrameGraph`（原生 `ImDrawList` 绘制 300 帧堆叠柱状图、参考线、悬停提示与点击帧选定）、`ProgressBar` 及简洁表格原语；同步更新 `bindable-audit.md` 并执行 `python build.py --config Debug --update-methods`（既有槽位零修改）。
- [x] 1.2 [US1] 在 `Editor/Main.cpp` 采集每帧 5 段耗时与节流（250ms）的 `gpu_memory::Provider::CaptureMemory` 公开显存快照（显式区分 `ok` / `disabled` / `unsupported`，不违背默认关闭规范），通过纯只读 JSON 方法 `TelemetryJson()` 提供给编辑器托管层（零新增渲染后端私有依赖与 PE 导出，普通 `ExecuteGraph` 零改动）。

## 2. Engine-Semantic Real-Time Monitor Panel (`Scripting.Editor.dll`)

- [x] 2.1 [US1] 在 `Scripting/Managed/Scene/EntityBehaviorHost.cs` 新增默认关闭、零编辑器依赖的极轻量逐实例 `EntityBehavior` 耗时采样钩子；新增 `Scripting/Managed/Editor/EngineStatsMonitor.cs` 实现 300 帧定长环形帧缓冲、零每帧堆垃圾的归因聚合（行为类型 + 实体 GUID + 名称）、场景/资产/显存摘要（含默认关闭诚实提示）、点击柱状图暂停定格 + `← / →` 逐帧步进，以及点击脚本行调用 `Document.SetSingleSelection(entityId)` 清除资产选中态并 `FocusWindow("Inspector")`。
- [x] 2.2 [US1-2] 重构 `ImGuiEditorShell.cs`：将原简陋「性能采集...」浮窗升级为可停靠、带合理初始尺寸与自动置前的「性能监视器」（顶部 KPI + 原生堆叠帧柱图 + 4 标签明细表，移除外部弹浏览器主流程，保留 `Profiler_Builtin` 离线 `.capf` 录制与 `Profiler_Tracy` 状态提示）；向 `CLI-01` 命令总线自注册 `monitor.open/close/pause/resume/select_frame/snapshot`；补齐全部新增中文至 `IMGUIContext/IMGUIContext.cpp` `kEditorUiExtraGlyphs` 并将 `EngineStatsMonitor.cs` 纳入 `Tools/check_project_manager.py` 的 CJK 字形静态检查文件清单。

## 3. Unit Tests, Dual-Config Builds & Real-Desktop Interactive Gate

- [x] 3.1 [US1-2] 在 `Test/GameInputTests/` 新增 `EngineStatsMonitorTests` 覆盖 300 帧环形覆盖、P95/最大帧计算、定格步进边界、真实 `EntityBehaviorHost` 逐实例归因排序与 `SetSingleSelection` 实体联动，并实测面板稳态单帧 CPU 聚合+绘制准备开销 `< 0.3ms`；在 `Tools/test_command_bus_cli.py` 补充 `monitor.open` / `monitor.snapshot` 联调验证（含开启 `CASCADED_GPU_MEMORY_STATS=1` 时的真实非零显存读数断言）。
- [x] 3.2 [US1-2] 在 `Tools/check_editor_launcher.py --interactive` 新增双后端（Vulkan & D3D12）真实打开性能监视器、验证实时帧统计非空、点击定格并保存截图的验收阶段，同时补充带真实挂载 `EntityBehavior` 的试玩场景验收行为归因行点击联动选中 `Inspector`。
- [x] 3.3 [US1-2] 执行双配置 `python build.py --config RelWithDebInfo` 与 `Debug`、全量静默门禁（`check_gpu_timing.py`、`check_bindable_audit.py`、`check_interface_encapsulation.py` 双配置、`check_project_manager.py`、`check_standalone_player.py`、`GameInputTests`）与双后端 `--interactive` 真桌面门禁（含目视核验监视器截图），整理证据后归档。
