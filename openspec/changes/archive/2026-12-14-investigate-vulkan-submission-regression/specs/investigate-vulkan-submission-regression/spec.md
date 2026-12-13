## ADDED Requirements

### Requirement: 同进程路径校验

工具 MUST 按块验证路径、等待和呈现，分离审计和计时并保留两种路径的原始数据。

#### Scenario: 同进程路径校验验收

- **WHEN** 某块顺序、帧数或提交数错误
- **THEN** 拒绝结果

### Requirement: 回退判定

工具 MUST 按独立进程计算窗口及单批对照区间，记录追踪证据和适用范围。

#### Scenario: 回退判定验收

- **WHEN** 数据不支持稳定回退
- **THEN** 保留同步保证并说明仍未排除的变化
