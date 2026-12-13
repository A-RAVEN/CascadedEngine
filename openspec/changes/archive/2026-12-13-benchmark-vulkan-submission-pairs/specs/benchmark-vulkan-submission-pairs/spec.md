## ADDED Requirements

### Requirement: 提交对照

工具 MUST 隔离两条路径并验证像素、呈现和提交等待次数。

#### Scenario: 提交对照验收

- **WHEN** 审计调用不符或输出改变
- **THEN** 拒绝生成成功结论

### Requirement: 可复核统计

工具 MUST 保留原始帧和环境信息并报告 P50、P95、P99 的配对差异及区间。

#### Scenario: 可复核统计验收

- **WHEN** 生成正式报告
- **THEN** 每场景至少十对，预热与审计均排除在计时外
