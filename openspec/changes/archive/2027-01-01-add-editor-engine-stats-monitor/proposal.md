# Proposal: Editor Engine-Semantic Real-Time Performance Monitor (`P6`)

## Why

1. P4 在编辑器里落地的「性能采集」浮窗只是一个仅有开始/停止按钮与 1 行数字的极简录制器，唯一的可视化方式是弹出外部浏览器查看静态离线 HTML——既无法在编辑/试玩时**实时看到帧耗时变化与尖峰来源**，也严重割裂开发体验（且初次打开缺乏合理默认尺寸、自动置前与真桌面交互验收）。
2. 我们无意重复造一个弱化版 Tracy（深度百万级 Zone / 锁争用 / 采样剖析引擎已通过 `Profiler_Tracy` 覆盖）；编辑器真正需要、且 Tracy 无法提供的是**懂 CascadedEngine 自身业务语义的实时性能监视器**：实时展示渲染/脚本/ImGui/GPU 阶段拆解、GPU 显存与瞬态缓冲、按 `EntityBehavior` / `GPUGraph Pass` / 场景对象的实时归因，并支持**点击直接跳转到对应实体或资源**，全程零外部浏览器。

## What Changes

1. **引擎语义实时帧统计数据源（低开销、解耦、非入侵）**：
   - 新增只读轻量环形帧统计结构（最近 300 帧），由编辑器宿主与托管层每帧零堆分配/低开销汇总：
     - **阶段耗时拆解**：`WindowPump` / `MainPump` / `ScriptTick`（细分 `Scene`、`EntityBehavior`、`Play`、`CEF`）/ `ImGui` / `GPUExecute` / 可选显式 `GPU Direct` & `GPU Compute` Pass 耗时；
     - **引擎域实时读数**：通过既有公开契约 `gpu_memory::Provider::CaptureMemory` 读取 GPU 显存与瞬态池占用，汇总托管侧活实体数、各 `EntityBehavior` 类型累计与单帧耗时（关联具体实体 GUID）、DrawCall / 场景网格数、材质/着色器/音频/UI 节点数；
   - 不强耦合 `Profiler_Builtin.dll` 私有实现，也不把 Profiler 逻辑硬编进 `CascadedPlayer` 发布包。
2. **编辑器内原生实时性能监视器面板（零外部浏览器、可停靠、自动置前）**：
   - 用专业原生 ImGui 控件（经窄扩展 `IImGui` 绘图原语或轻量原生监视器视图控件渲染堆叠柱状图与进度条，不弹任何外部浏览器）替换原简陋 3 按钮浮窗：
     - **顶部实时帧耗时堆叠柱状图**（最近 300 帧，按阶段固定高对比度配色，带 `16.67ms (60fps)` 与 `33.33ms (30fps)` 基准线；点击任意柱条立刻暂停并定格该帧，支持 `← / →` 逐帧步进对比尖峰帧）；
     - **实时引擎域摘要卡片**：FPS / Frame ms / P95、GPU 显存与池化命中、实体与脚本数、渲染与音频/UI 计数；
     - **多标签归因表**：`脚本行为 (EntityBehavior)`（按耗时排序，**点击直接选中对应实体并聚焦 Inspector**）、`帧阶段与 GPU Pass`（列出最近显式计时或阶段拆解）、`显存与资源`、`轨迹录制`（保留 `Profiler_Builtin` 落盘 `.capf` 供 CI/CLI 复算及一键提示衔接 `Profiler_Tracy`，彻底移除“弹外部浏览器”按钮作为主交互）。
   - 修复原面板初次打开无默认尺寸与不置前问题：支持可停靠到编辑器工作区（或带合理初始尺寸 `860x560` 居中置前弹出）。
3. **接入 `CLI-01` 命令总线与真桌面交互闭环**：
   - 自动向 `CLI-01` `ICommandRegistry` 注册 `monitor.open` / `monitor.close` / `monitor.pause` / `monitor.resume` / `monitor.snapshot`（返回当前选中帧的 JSON 统计快照），使外部 CLI 或 Agent 可一键打开监视器、拉取实时读数或定格慢帧；
   - 在 `Tools/check_editor_launcher.py --interactive` 中新增真实桌面交互步骤：通过菜单与 `CLI-01` 打开性能监视器 → 验证实时柱状图非空滚动 → 点击柱条定格帧并点击脚本行联动选中实体 → 截图目视核验。

## Capabilities

### New Capabilities
- `editor-engine-stats-monitor`: 编辑器内零外部浏览器的引擎语义实时性能监视器（300 帧堆叠柱状图、点击定格与步进、GPU 显存与渲染/脚本/实体域实时归因、点击定位场景实体、`CLI-01` 命令控制及真桌面交互截图验收）。

### Modified Capabilities
- `builtin-profiler-capture`: 编辑器控制面从“3 按钮录制+弹外部浏览器”升级为原生实时引擎语义性能监视器（保留 `Profiler_Builtin` 离线 `.capf` 录制与 `Tools/profiler_cli.py` CI 能力，编辑器内不再默认弹外部浏览器）。

## Impact

- **原生与绑定层**：`IMGUIContext/header/IMGUIContext/IImGui.h` 与 `ImGuiBinding.h`（增量追加极少量通用无业务语义的绘图/表格原语，如堆叠柱状图/折线图或面板初始尺寸置前方法，同步更新 `bindable-audit.md` 与绑定锁）、`Editor/Main.cpp`（采集帧阶段 + `gpu_memory::Provider::CaptureMemory` 只读快照注入 `IProfilerControl` 或同族窄接口）。
- **托管侧与验收**：`Scripting/Managed/Scene/EntityBehaviorHost.cs`（极轻量按需启用的逐实例行为计时钩子，零编辑器依赖、关闭零开销）、`Scripting/Managed/Editor/EngineStatsMonitor.cs`（环形帧缓冲 + `EntityBehavior` 归因聚合 + 面板绘制 + `CLI-01` 命令自注册）、`Scripting/Managed/Editor/ImGuiEditorShell.cs`、`IMGUIContext/IMGUIContext.cpp`（补齐新增中文至 `kEditorUiExtraGlyphs`）、`Tools/check_project_manager.py`（将 `EngineStatsMonitor.cs` 纳入 CJK 字形静态检查列表）、`Tools/check_editor_launcher.py`（双后端 `--interactive` 真桌面打开/定格/截图与带真实 `EntityBehavior` 场景的点击实体联动验收）、`Test/GameInputTests/`（环形缓冲、P95、尖峰帧选择、归因与绘制耗时基准单测）。
