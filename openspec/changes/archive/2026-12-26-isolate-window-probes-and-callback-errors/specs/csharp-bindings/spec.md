## ADDED Requirements

### Requirement: 窗口索引约束和回调错误按声明生效

绑定器 MUST 按所属接口和声明施加索引限制，捕获的回调异常在该接口的下一次主线程调用按原契约交付。

#### Scenario: 同名查询

- **WHEN** 另一个接口有 GetMonitor 方法但未声明窗口计数约束
- **THEN** 不注入 GetMonitorCount，窗口系统仍执行合法边界检查

#### Scenario: 先调用普通查询

- **WHEN** 窗口回调抛出异常后主线程先调用 GetWindowCount 再执行其他方法
- **THEN** 首次调用收到原错误标识、接口异常及文本，同一错误不重复上报且不穿越原生回调栈
