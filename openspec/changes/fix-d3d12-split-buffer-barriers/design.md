## Context

GM-07A。PrepareBatchResourceBarriers 在普通 Buffer 路径发现两次使用的批次号相差大于一时，先把带 SyncAfter = SPLIT 的 releaseBarrier 按值加入旧批次。随后把 SyncBefore = SPLIT 写回该局部变量，新批次收到的 aquireBarrier 仍缺少终点标志。该错误独立于堆内别名。

## Goals / Non-Goals

- US1 保证真实录制到命令列表的拆分屏障完整且配对。
- US2 用未发生别名的受控图及相邻批对照证明修复，保持必要的队列依赖与数据结果。
- 不重构分配器或扩大到纹理调度，不用 CPU 等待、额外提交或全局关闭拆分屏障绕开缺陷。

## Decisions

1. 在现有普通 Buffer 分支从同一份转换描述构造起点与终点，再分别按值入列。起点 SyncAfter 和终点 SyncBefore 使用 SPLIT，另一端各自保留真实生产和消费同步范围。原生身份、整 Buffer 范围、前后访问掩码保持一致。两端之间禁止插入对该资源的访问或其他屏障。
2. 只在可证明配对合法的同队列路径使用拆分。跨队列仍须通过既有队列信号、等待和合法的释放及获取完成交接。不能安全拆分时走合法的完整同步路径。保留相邻访问、兼容读及图首状态原有处理。
3. 在 D3D12 测试构建内检查 RenderStateBarriers 最终交给 Barrier 的值和命令顺序。以翻转终点标志、错资源、错掩码与中间插入访问为负例，使用生产规划或录制数据的副本执行检查。不得将故意损坏的命令送往设备。
4. 用独占外部 Buffer T 作目标，建立可核实的真实间隔。批次 0 在 Direct 上传 T 和独立输入 X，批次 1 用 X 作顶点绘制到 Y，批次 2 在绘制中依赖 Y 并使用 T。使用独立持久输入输出，确保 T 无图内复用。核实排序后的批次和实际队列。另建相邻使用的对照，核对内容及提交记录。可复用 TestGraphTransfers 的上传和离屏读回入口。

### 屏障与提交的职责边界

`PrepareBatchResourceBarriers` 在原分支生成两个端点，分别加入旧、新 `GPUExecutionBatch` 对应队列的 Release 和 Acquire 集合。两端均由 `RenderStateBarriers::AddBufferBarrier` 收集，沿用 `ReleaseResourceCommandSet`、`AquireResourceCommandSet` 调用 `ExecuteBarriers`。跨队列所需的信号与等待仍交给 `BatchCommandExecutionRanges` 和现有 Fence 机制。修复不得在收集后补录终点，也不得增设补偿提交。

验收时对照本次差异、生产调用链和对应场景的录制或提交记录。保持 GPUGraph 公开接口不变，禁止分配器录制屏障、提交命令、操作队列同步或另建资源状态机。发现绕过既有封装的路径即阻断验收，内容和性能结果不能豁免。

## Risks / Trade-offs

仅观察像素或构造屏障前的局部变量会漏掉本错误。必须检查最终下发值及原生身份。若用例被编译为相邻访问，需修正依赖链，不能以相邻场景代替隔批场景。保留既有 TestDeferredGraphQueues 的独立等待检查。

## Migration Plan

先建立后端内部配对检查，再修正生成逻辑并复跑。出现回归时仅对受影响且无法拆分的转换改用完整合法屏障，保留可安全拆分路径的真实配对验证。无需迁移调用方。
