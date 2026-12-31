# builtin-profiler-capture Specification

## Purpose
定义独立可装卸内置性能采集模块 `Profiler_Builtin.dll`、无帧依赖的多线程有界采集与安全排空卸载契约、版本化离线采集格式 `CAPF` v1.0、纯标准库可复算 CLI、离线自包含 HTML 时间线，以及编辑器内可选非侵入薄控制入口。

## Requirements

### Requirement: 独立可装卸原生采集模块与安全排空卸载

引擎 MUST 将内置性能采集器构建为独立 `SHARED` 动态模块 `Profiler_Builtin.dll`（零依赖 Tracy、ImGui、CEF、编辑器与 `CAModuleManager::LinkModules()`），通过版本化 C ABI 工厂支持宿主按需动态加载、采集、停止排空与完全卸载：
- 停止并卸载 MUST 严格按 `IRuntime::Stop()` → `IRuntime::Drain(timeoutMs)` → 封存落盘 → 销毁实例 → `FreeLibrary` 顺序执行；排空返回 `0` 后卸载 `GetModuleHandleW(L"Profiler_Builtin.dll")` MUST 为空；若排空超时，宿主 MUST 保留运行时所有权并报告未完成状态，严禁提前释放或悬空访问。
- `Editor/Main.cpp` 与 `Player/Main.cpp` MUST 注册 `ProfilerRuntime`（停采态 `admission == 0` 保持零跨界与零统计开销回归）；`PKG-03` `release` 独立发布包默认 MUST NOT 包含 `Profiler_Builtin.dll`，`development` 导出包显式启用 `includeModules: ["Profiler_Builtin"]` 时 MUST 支持 `CascadedPlayer.exe --profile-out <file.capf>` 离线采集。

#### Scenario: 反复装载、混合采集、排空封存并彻底卸载 DLL
- **WHEN** 宿主动态加载 `Profiler_Builtin.dll` 执行一轮 C++ + C# 混合采集，停止并等待 `Drain` 归零后写出 `.capf` 并 `FreeLibrary`，随后再次重新加载开启第二轮采集
- **THEN** 首次卸载后进程内已加载模块中 MUST 不再存在 `Profiler_Builtin.dll`，两轮 `.capf` 会话 ID 互异且数据完全隔离，旧会话记录零串入新会话

#### Scenario: 排空超时安全保活与未携带模块时的独立发布纯净性
- **WHEN** ① 某工作线程持有未结束区间导致 `Drain(timeoutMs)` 返回非零；② 对工程执行默认 `release` 导出并在脱离仓库目录启动 `CascadedPlayer.exe`
- **THEN** ① 宿主 MUST 保留实例与 DLL 所有权不崩溃并标明未完整排空，且已落盘的子区间自动标注不完整父链接确保离线解析有效；② `release` 导出包内含 0 个 `Profiler_Builtin.dll` 且正常启动运行，若对无该 DLL 的包传入 `--profile-out` MUST 报清晰错误非零退出

### Requirement: 无帧依赖的多线程有界采集

`Profiler_Builtin` MUST 按采集会话强制执行总字节数、线程槽数、调用栈深度、元数据条数与异步活动数的硬预算上限，使用单调时钟，稳定态每线程写入 MUST 不争用全局互斥锁且热路径零堆分配；线程退出后数据仍归会话持有。预算耗尽时 MUST 按完整事件丢弃并按原因精确计数，缺父项标为不完整，严禁静默丢弃、伪造区间配对或让业务线程等待文件写出。

#### Scenario: 多线程无 FrameMark 持续压力写入与预算上限验证
- **WHEN** 两个及以上工作线程在不发任何 `FrameMark` 条件下持续提交深层嵌套区间、高基数动态名称、计数器与跨线程异步活动直至远超预设预算
- **THEN** 实际内存占用 MUST 严格保持在声明预算上界内，各类 `DropReason` 丢失计数可精确核对，无伪造区间配对，且业务线程耗时不受落盘 I/O 阻塞

#### Scenario: 线程退出后停止会话仍可完整封存
- **WHEN** 短生命周期工作线程写入完整区间后退出，主线程随后停止采集并封存写出
- **THEN** 无需该线程再次执行任务即可完整保留并写出其已提交区间

### Requirement: 版本化离线文件（CAPF）与可复算 CLI 分析

导出文件 `CAPF` v1.0 MUST 无损保存格式版本、会话 ID、时钟原点/频率、线程表、来源元数据表、同步区间（含父 ID 与序号）、瞬时标记、计数器、跨线程异步活动与分类损失统计（全部 64 位标识与原始纳秒时间戳无损）。`Tools/profiler_cli.py`（纯 Python 标准库）MUST 提供 `validate`、`summary`、`html` 三项能力，输出可机读 JSON 与明确退出码：按采样点与线程复算次数、包含耗时、扣除直接子区间并集的自身耗时与 P50/P95/P99，并行工作总量与墙钟跨度严格分离，跨线程异步活动单列且不错误扣减同步父项；缺失数据禁止补零，`--strict` 模式 MUST 拒绝任何有损或未完全排空的采集。

#### Scenario: 手算嵌套、并行与异步样本精确复算
- **WHEN** 对包含已知父子嵌套、双线程并行重叠区间与跨线程异步活动的 `.capf` 样本运行 `profiler_cli.py summary --json`
- **THEN** 次数、包含耗时、自身耗时（扣直接子区间并集）、P50/P95、并行工作总量、墙钟跨度与异步活动耗时 MUST 与手算解析解精确一致

#### Scenario: 损坏、未知主版本、越界引用与有损采集严格诊断
- **WHEN** 对截断文件、篡改段长度、未知 `major` 版本、悬空 `markerId`/`threadIndex` 引用以及含非零丢失计数的文件分别运行 `profiler_cli.py validate` 与 `--strict`
- **THEN** 损坏/非法输入 MUST 输出可定位错误诊断并以非零退出码终止；有损文件在普通模式显式告警、在 `--strict` 模式以非零退出码拒绝且缺失值不补零

### Requirement: 离线自包含 HTML 时间线与编辑器可选薄控制入口

`Tools/profiler_cli.py html` MUST 生成零网络依赖、无外链且不链接源码或 Markdown 的单文件离线 HTML 时间线，与 CLI 共用同一聚合逻辑，支持线程/名称筛选、缩放、父子关系定位、计数曲线与损失告警；所有不可信文本 MUST 安全转义防 XSS，超过 `2^53` 的相邻纳秒时间戳差值 MUST 用无损整数计算准确呈现。同时，`Scripting.Editor.dll` MUST 通过窄契约 `cs_script::IProfilerControl`（仅编入编辑器程序集、零侵入 `Scripting.Managed.dll` 与 `IProfilerApi`）在 `CascadedEditor` 中提供可选薄控制入口，支持在模块存在时开始/停止录制并导出离线 HTML，在模块缺失时优雅提示且零崩溃。

#### Scenario: 混合 C++/C# 轨迹、XSS 特殊字符与超 53 位时间戳离线页面验证
- **WHEN** 生成包含同名不同来源 C++/C# 标记、`<script>alert(1)</script>` 名称与大于 `2^53` 相邻时间戳的离线 HTML 并在断网/无外链条件下检查内容与前端脚本计算
- **THEN** 页面 MUST 零外部资源请求、数值与 CLI `summary --json` 一致、特殊字符纯文本转义不执行脚本、相邻大整数时间戳差值精确无截断

#### Scenario: 编辑器可选薄控制入口在模块存在与缺失两种状态下均正常工作
- **WHEN** ① 在含 `Profiler_Builtin.dll` 的 `CascadedEditor` 中通过 `IProfilerControl` 启动录制、运行若干帧并停止导出 `.capf`/`.html`；② 移除 `Profiler_Builtin.dll` 后启动 `CascadedEditor`
- **THEN** ① 成功生成有效 `.capf` 与自包含 HTML 且含 C++ 与 C# 混合标记，全部新增编辑器中文通过静态字形覆盖检查；② 移除模块后编辑器启动与所有常规功能零报错，采集控制面返回 `IsAvailable() == false` 并安全置灰
