## ADDED Requirements

### Requirement: 值类构造通道与声明顺序无关

生成器 MUST 从显式声明将构造签名关联到唯一通道、载荷和稳定枚举值。

#### Scenario: 声明调序

- **WHEN** 交换 ImageHandle 构造声明或更换参数名
- **THEN** 托管工厂仍生成相同语义的通道和载荷，已发布编码保持不变

#### Scenario: 声明不完整

- **WHEN** 映射冲突、枚举值缺失或载荷与构造不匹配
- **THEN** 生成失败并指出具体类型和签名，不得按顺序猜测
