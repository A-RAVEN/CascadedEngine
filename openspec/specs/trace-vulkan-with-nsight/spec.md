# trace-vulkan-with-nsight Specification

## Purpose

约定测试程序如何按需开启 Vulkan 帧、阶段与命令标记，并验证 Nsight Systems 的关联时间线与 Graphics 导出的硬件指标，防止空采集被误用。

## Requirements
### Requirement: 可选时间线

工具 MUST 在显式启用后标记稳定帧、提交阶段和 GPU Pass，并保持关闭时的行为。

#### Scenario: 可选时间线验收

- **WHEN** 采集游戏窗口
- **THEN** 能看到主图、呈现和具名工作负载

### Requirement: 报告校验

工具 MUST 对独立的 Systems 和 Graphics 运行检查实际产物。

#### Scenario: 报告校验验收

- **WHEN** 报告缺失、为空或被权限拒绝
- **THEN** 返回失败，保留日志并且不声称采集成功
