## ADDED Requirements

### Requirement: 部分材质失败的可见行为

场景测试 MUST 同时验证诊断对象与参数、有效几何和恢复帧。

#### Scenario: 缺少 sceneParams

- **WHEN** 四个实体的一个材质缺少参数
- **THEN** 本帧诊断点名对象、着色器及参数，另外三项照常提交并有正确像素

#### Scenario: 无有效网格数据

- **WHEN** 网格索引无效
- **THEN** 原整帧失败检查继续生效，恢复后能继续绘制
