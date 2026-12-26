## MODIFIED Requirements

### Requirement: LinearMemoryManager 分配安全

VulkanLinearMemoryManager SHALL 检查请求、对齐、vmaCreateBuffer 结果、分配与映射，超页合法请求走受生命周期保护的独立暂存，失败不发布无效页，Reset 继续有界裁剪。

#### Scenario: vmaCreateBuffer 失败时返回错误

- **WHEN** 普通页或临时缓冲创建失败或映射为空
- **THEN** 撤销部分成功对象，返回明确错误，不使用空映射、不污染原有页及统计

#### Scenario: 超大分配与非法请求分开处理

- **WHEN** 合法上传跨越普通页容量，另有无效来源、计算溢出或受控申请失败
- **THEN** 合法请求获得完整空间且可全量读回。无效或分配失败在提交前终止对应混合图，零提交、无虚假完成、各目标保持原值，正常设备上可重试

#### Scenario: Reset 裁剪旧页面

- **WHEN** 槽内闲置页超过既定预算或达到空闲裁剪条件
- **THEN** 按使用历史释放可回收旧页，保留活跃分配并记录实际归还，反复突发不造成无界增长
