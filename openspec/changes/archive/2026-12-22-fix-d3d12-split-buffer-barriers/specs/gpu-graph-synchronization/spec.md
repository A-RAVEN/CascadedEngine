## ADDED Requirements

### Requirement: 拆分屏障修复沿用 D3D12 批次录制路径

D3D12 执行器 MUST 由原有屏障规划分支生成拆分两端，使用 `GPUExecutionBatch` 的 Release 和 Acquire 集合及 `RenderStateBarriers` 录制，沿用 `BatchCommandExecutionRanges` 与现有队列 Fence。 保持 GPUGraph 公开接口不变。禁止分配器录制屏障、提交命令或操作队列同步，禁止另建资源状态机。

#### Scenario: 拆分端点经过原有收集器

- **WHEN** 检查隔批用例中目标 Buffer 的最终录制与提交记录
- **THEN** 起点和终点分别可追溯至旧批释放与新批获取的 `ExecuteBarriers`，各录制一次。即使字段正确，绕开收集器补录或另行提交也不通过验收

### Requirement: D3D12 Buffer 拆分屏障完整配对

D3D12 执行器 MUST 在实际录制的拆分转换中为同一原生 Buffer 生成唯一且有序的起点与终点。起点 SyncAfter 和终点 SyncBefore 必须为 D3D12_BARRIER_SYNC_SPLIT，两端的资源、整资源范围和前后访问掩码必须匹配。起点 SyncBefore 与终点 SyncAfter 保留所需生产及消费范围。

#### Scenario: 无别名的隔批转换

- **WHEN** 同一队列同一次提交的逻辑工作批次 0 写 T，批次 1 不访问 T，批次 2 读 T，执行器走可合法拆分的路径
- **THEN** 旧访问之后与新访问之前实际录制的屏障构成完整一对，中间没有其他访问或转换触碰 T，消费者读取正确内容

#### Scenario: 不适用拆分的访问

- **WHEN** 两批相邻、无需转换、跨越 ExecuteCommandLists、转换不能合法拆分或访问涉及跨队列或共享队列交接
- **THEN** 使用适用的完整屏障、兼容访问或队列交接，保留必要的信号和等待，不留下孤立的拆分端点，不新增 CPU 全局等待

#### Scenario: 最终字段错配可被识别

- **WHEN** 对实际录制计划的检查样本移除终点标志、换成另一资源、修改访问掩码或在两端插入同资源访问
- **THEN** 配对检查逐项报告错误，不把错误样本提交给 GPU，正常配对保持通过
