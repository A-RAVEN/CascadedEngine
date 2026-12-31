# profiler-gpu-correlation Specification

## Purpose
定义显式 `ExecuteGraphTimed` GPU 计时与内置 `Profiler_Builtin` CPU 插桩的执行级关联契约、可选 CPU↔GPU 时钟校准与诚实多时间域呈现，以及普通 `ExecuteGraph` 零查询/零额外等待的成本红线。

## ADDED Requirements

### Requirement: 显式图计时按执行级复合主键关联且独立留存

分析器 MUST 使用复合主键 `(sessionId, backendInstanceId, backendGeneration, submissionId)` 建立 CPU 提交请求、显式等待与 `IGPUGraphTiming` 之间的关联，每个 Pass 追加 `(passType, originalPassIndex)` 并独立保存实际 `EGPUQueueType`（严禁以可复用的显示名、图指针地址、Tick 或 FrameContext 作为主键）。调用方继续拥有 `IGPUGraphTiming` 并在既有 `Wait()` 完成后提交结果，收集器 MUST 将数据复制至 `Profiler_Builtin` 有界缓冲区而不得借用原对象存储或重播图。

#### Scenario: 同图连续执行、重名重排与逆序读取不串台
- **WHEN** 重复通过 `ExecuteGraphTimed` 提交同一个 `GPUGraph` 对象并调整批次/重名 Pass，复用上下文后按逆序读取并释放两次 `IGPUGraphTiming` 对象
- **THEN** 两次执行按各自 `(backendInstanceId, backendGeneration, submissionId)` 与 `(passType, originalPassIndex)` 准确关联到对应 CPU 调用与实际队列，释放计时对象后离线报告仍完整无损

#### Scenario: 能力缺失、计时失败、重复、跨会话、超预算与迟到结果分类记账
- **WHEN** 遇到无时间戳能力、计时返回失败、重复提交同一 `submissionId`、超出 GPU 关联预算或会话停止后才送达的结果
- **THEN** 收集器 MUST 按具体原因分类计数并明确标识状态，绝不伪造全零耗时、绝不串入新会话、亦绝不触发图重播

### Requirement: 多时间域诚实呈现与基于证据的时钟校准

`CRenderBackend` MUST 通过非纯虚可选契约（不改动普通 `ExecuteGraph`、不新增渲染后端 DLL PE 导出）暴露可选的逐队列 CPU↔GPU 时钟校准采样；硬件或驱动不支持时 MUST 如实返回不可用原因。`CAPF` v1.1 扩展段 MUST 向后兼容 `CAPF` v1.0 纯 CPU 文件。CLI 与自包含 HTML MUST 明确区分 CPU 调用、等待区间与各 GPU 队列时间域，仅在具备同会话覆盖且误差有界的有效校准样本时才映射到公共时间轴，并行队列时长绝不直接相加作为整图墙钟。

#### Scenario: 无校准或校准过期/不覆盖时分轨展示
- **WHEN** 采集缺少对应队列的有效校准样本、样本已过期或超出适用范围
- **THEN** CLI 与网页 MUST 按队列分轨展示局部相对时间与执行关联并标注不可对齐原因，不得以 CPU 返回时刻推算 GPU 结束或推断跨域绝对延迟

#### Scenario: 有效校准覆盖时可复算公共时间轴映射
- **WHEN** 采集包含覆盖目标执行的有效校准样本与 `maxDeviationNs` 误差界
- **THEN** 公共时间轴映射结果 MUST 可由原始样本精确复算，保留原始 GPU 时间戳、误差界与适用范围，且重叠并行队列区间不直接求和

### Requirement: 普通 ExecuteGraph 保持零计时开销边界与双后端一致性

接入 GPU 关联功能 MUST 保持普通 `CRenderBackend::ExecuteGraph` 路径零 GPU 时间戳查询、零计时专用读回与零额外同步，且严格通过 `Tools/check_gpu_timing.py` 与 `Tools/check_interface_encapsulation.py`。

#### Scenario: Vulkan 与 D3D12 三组对照与旧版纯 CPU 文件兼容
- **WHEN** 在 Vulkan 与 D3D12 上分别运行同一场景的“关闭采集 / 仅 CPU 采集 / 显式 GPU 计时关联”三组样本，并用新 CLI 解析旧版 `CAPF` v1.0 纯 CPU 文件
- **THEN** 关闭与仅 CPU 两组普通提交的像素、提交数、查询创建（0）与同步等待计数 MUST 完全一致，显式路径完整产出逐 Pass 关联记录与校准状态，且旧版 `CAPF` v1.0 文件 100% 正常解析
