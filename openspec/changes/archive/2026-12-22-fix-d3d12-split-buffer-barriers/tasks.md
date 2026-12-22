## 1. 复核和取证

- [x] 1.1 [US1] [US2] 实验前由两名未参与出题的审查者分别审查实际场景和验收证据，记录歧义、反例及修订，复核通过后固定版本。
- [x] 1.2 [P] [US1] 追踪 PrepareBatchResourceBarriers 到 RenderStateBarriers 的值复制和录制过程，核对设备、资源、队列、访问掩码及最终同步范围。
- [x] 1.3 [P] [US2] 在 GPUBackendTester 准备无别名的隔批与相邻批场景，固定实际批次、内容及提交预期，明确无法拆分的对照。

## 2. 修复配对

- [x] 2.1 [US1] 在测试构建中检查实际下发的屏障字段及命令顺序，用录制计划副本验证缺失终点、错误资源、访问掩码不一致和中间访问均被识别。
- [x] 2.2 [US1] 修正普通 Buffer 分支终点赋值。用生产规划函数核对中间信号、外部等待、跨队列和共享队列不拆分，保留完整屏障和队列交接，不更改分配或正常提交边界。

## 3. 验证

- [x] 3.1 [US1] [US2] 运行专项离屏用例，按最终列表而非录制回调顺序核对真实批号、访问、屏障字段、中心和背景读回。隔批与相邻各一次 Direct 提交，检查间隔内无其他目标访问或屏障，未增加全局等待。
- [x] 3.2 [US2] 在 D3D12 运行 TestGraphTransfers、TestDeferredGraphTransfers、TestDeferredGraphQueues，检查内容、等待顺序、内外退出及日志。
- [x] 3.3 [US2] 保存命令、录制证据及负例结果，更新审计页与 RoadMap，区分配对修复和 GM-07B 的别名范围。
- [x] 3.4 [US1] [US2] 架构验收。对照隔批用例的批次、队列、资源和录制记录，逐端核对 `PrepareBatchResourceBarriers` 到 `RenderStateBarriers::ExecuteBarriers` 的路径，确认无旁路补录或额外提交。 复审差异及生产调用链，记录证据。若修改 GPUGraph 公开接口、分配器越权同步或另建状态机，阻断验收。
- [x] 3.5 [US1] [US2] 编译验证与修复，运行 `build.bat`，若失败则分析并修复直到 `BUILD SUCCESSFUL`。
