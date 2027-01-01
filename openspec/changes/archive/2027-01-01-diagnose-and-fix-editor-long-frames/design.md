# Design: Diagnose and Fix Editor Long-Frame Stutters (`PERF-01`)

## Context

- `docs/backlog.md`（2026-12-17）记录了编辑器空场景在 Vulkan 下偶发 100–238 ms 长帧，分别落在 `Editor.CefPump`（235 ms）、`Editor.AdvanceScripts`（128 ms）与 `executor.resources`（101 ms）。
- 2027-01-01 使用 `Profiler_Builtin.dll` + `CascadedEditor.exe --background-input` + `CASCADED_EDITOR_SLOW_FRAME_MS=16` 对 `PhysicsSandbox3D`（Vulkan `1280×720`）的 6 秒首抓证实了多个高耗时热点：
  - 冷启动前 3 帧：`frame=2` `scriptTick=549.92 ms` + `imgui=231.16 ms`；`frame=3` `cef=72.81 ms`（全捕获窗口内 `Editor.ServiceTick` 聚合自耗 `self=627.83 ms`）；
  - 稳态初期毛刺：`frame=18/30` `gpuExecute=43.57/45.08 ms`（`contextWait p95=42.97 ms`、`validate p95=11.08 ms`）；`frame=19/21/24` `editorService=15.57–28.06 ms`（`Editor.ServiceEvents p95=15.55 ms`）。
- 本 change 严格遵守两条原则：
  1. **Measure First**：任何代码修改前先产出完整可复算基线报告（冷启动与稳态分离、空场景与 `PhysicsSandbox3D` 对照、CEF 资产页与空白页对照、Vulkan 与 D3D12 双后端对照）；
  2. **Honest Optimization**：严禁通过限帧、关闭 CEF 面板、延迟跳过面板更新或拉大预热丢弃窗口来伪造“零长帧”。

## Goals / Non-Goals

- **Goals**:
  1. 建立纯标准库自动化帧步调实测工具 `Tools/check_editor_frame_pacing.py`，结合 `Profiler_Builtin.dll`（`CAPF`）与 `CASCADED_EDITOR_SLOW_FRAME_MS` 输出标准指标（冷启动 vs 稳态、每分钟 `>16.67ms` / `>50ms` / `>100ms` 次数、P50/P95/P99/Max、最慢帧时间线与子区间 Top 归因）。
  2. 按实测 Top 归因逐项消除主线程同步阻塞与长帧毛刺，使稳态运行下（保持全部面板开启、每帧真实 CEF 泵出与真实输入路由）消除 100 ms 级偶发卡顿并显著压低 `>50 ms` 毛刺与 P99 尾延迟。
  3. 保持既有双后端像素、脚本热重载、资产自动重导入、CEF 资产浏览器交互与零抢焦点 `--interactive` 门禁 100% 零回归，并清账 `docs/backlog.md`。
- **Non-Goals**:
  - 不修改任何 `CA_BIND()` 公开绑定面或锁文件（`interface-ids.lock` / `binding-methods.lock` 零改动）。
  - 不关闭或削弱 CEF 资产浏览器、文件监视、脚本热重载或 ImGui 面板功能。
  - 不改动渲染后端既有的普通 `ExecuteGraph` 同步/完成点语义（遵守 `design.html#graph-sync` 与 `check_gpu_timing.py`）。

## Decisions

### D1. 标准化采集与三组对照实验矩阵（Task 1 先测后改）
`Tools/check_editor_frame_pacing.py` 通过 `--background-input` + `CLI-01` Named Pipe 驱动 `CascadedEditor.exe`，采集时以 `CASCADED_EDITOR_SLOW_FRAME_MS=0.001`（满足 `Editor/Main.cpp:1344` `value > 0.0` 解析条件，避免传 `0` 回退至 `100.0`）复用 `Editor/Main.cpp` 既有逐帧 5 段计时输出获取连续完整的全量帧耗时样本（**严禁使用大阈值截断样本计算 P50/P95/P99**），同时用 `CAPF` 对其覆盖范围内的帧做子区间归因，并显式标明 `profiler.start`（`--exec` 在首个已绑定帧后入队）实际覆盖的 CAPF 首帧号，不把未覆盖的更早冷启动帧误算为已归因；执行三组对照：
1. **场景对照**：空场景工程（新创建最小空工程）vs `Samples/PhysicsSandbox3D`，分别在 Vulkan 与 D3D12 采集冷启动（前 60 帧）与稳态（后续至少 30 秒连续运行，支持 `--duration-s 60` 长采）；
2. **CEF 对照**：直接复用 `Scripting/Managed/Editor/CefPanelHost.cs` 既有的 `CASCADED_CEF_PANEL_URL` 切至空白页（仅诊断对照，生产默认仍为资产页）vs 正常 `assets.html` 资产页，剥离 `CefDoMessageLoopWork` 自身开销与资产页消息处理/列表序列化开销；
3. **脚本与资产热重载对照**：静止稳态 vs 修改 `.cs` 触发热重载 vs 试玩期间保存脚本（验证 `Editor.AdvanceScripts` 锁等待/构建启动/程序集切换是否阻塞主线程）。

### D2. 托管主线程减负策略（面向实测命中的 `Editor.ServiceTick` / `ServiceEvents` / `AdvanceScripts`）
- **文件扫描、资产清单与哈希计算全量后台化**：核查 `EditorService` 初始化与 `EditorAssetReimporter` 轮询路径，确保首帧目录遍历、资产列表组装、缩略图读取与文件哈希全部在后台工作线程执行，主线程每帧仅以 O(1) 非阻塞方式读取已准备好的不可变快照或有限批次（如单帧上限 2 ms 预算）处理事件，杜绝单帧 `549 ms` / `28 ms` 阻塞。
- **`Editor.AdvanceScripts` 锁粒度收敛**：核查脚本编译进程启动、构建输出读取与旧版本卸载路径，确保构建启动与等待绝不在主线程持锁阻塞；仅在原子替换 `GameScriptVersion` 指针时短暂同步。
- **`Editor.RenderDocument` 常态优化**：结合 `CAPF` 自耗读数（首抓 `self=169 ms / 43f` ≈ `3.9 ms/f`），定位是否存在每帧重复 JSON 序列化、反射扫描或冗余字符串分配并定点消除。

### D3. CEF 泵出与 GPU 帧提交毛刺收敛
- **`Editor.CefPump`**：基于空白页 vs 资产页对照结果：
  - 若峰值落在资产页首载/全量 `list-assets` 消息风暴，改在后台构建资产目录并分批/去重推送；
  - 若峰值落在 `CefDoMessageLoopWork()` 在单帧内连续触发或 OSR 纹理导入锁竞争，核查 `CefPanel::Pump` 的帧内工作边界与共享纹理打开路径，保证每帧仍真实泵出且输入/动画响应零退化。
- **`contextWait` / `validate` / `resources`（`executor.resources`）**：结合 `CAPF` 区间（匹配实际标记名 `resources` 与 `executor.resources`）与 `VulkanRenderBackendNew` / `D3D12RenderBackend` 图提交轨迹，核查编辑器每帧提交的多张图（`SceneView` 离屏图 + `ImGui` 呈现图）是否触发冗余主线程等待或重复管线/资源验证，严格在既有 `GPUGraph` 同步与保活契约内优化（并通过 `check_gpu_sync.py` / `check_interface_encapsulation.py` 复核）。

### D4. 严格防作弊验收口径
- 冷启动与稳态数据严格分列报告，**不隐藏冷启动峰值**，同时单独验收稳态尾延迟：
  - 稳态（跳过仅前 60 帧冷启动，与原 2026-12-17 观测口径完全一致）下：
    - 保留全部墙钟长帧统计并诚实区分外部 OS 调度抢占；放行硬判据统一为 **稳态引擎侧 `>= 100 ms` 长帧 MUST 为 `0`**；
    - `> 50 ms` 帧数每分钟显著下降（目标 `0` 或记录清晰外部 OS 调度归因）；
    - P95 / P99 与优化前同机基线同口径对比给出明确量化改善与最慢帧时间线证据。

## Risks / Trade-offs

- **后台异步化带来的状态时序一致性**：把 `EditorService` 资产目录构建或缩略图读取移到后台线程后，必须保证 `ui-query`、资产浏览器首帧就绪及 `check_editor_launcher.py` / `check_external_project.py` 的事件顺序与确定性不受竞态破坏（通过不可变快照 + 代次 `generation` 原子发布保障）。
- **外部系统调度噪声**：Windows 宿主偶发调度抢占无法从进程内 100% 消除，因此在 `check_editor_frame_pacing.py` 中需同时输出进程内各细分 `CAPF` 区间与线程墙钟/CPU 时间差，诚实区分引擎自身耗时与外部 OS 抢占。
