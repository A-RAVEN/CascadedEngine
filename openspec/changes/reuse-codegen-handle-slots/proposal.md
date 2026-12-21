## Why

MAT-07C。生成的句柄登记路径每次从首槽寻找空位。连续保留一万份录图参数时，仅这些已占用槽位就至少被重复检查约五千万次，具体耗时仍需单独测量。

## What Changes

- 将生成绑定的空闲槽位登记、申请、回收和永久退休规则收拢到共享句柄表。
- 消除逐次从表头查找空槽的工作，保持跨接口验证、代际失效和借用寿命。
- 用确定性操作计数和同负载前后测量分别验证复杂度与实际开销。

## Non-goals

不改公开 ABI、所有权模型和回调注册号，不删除合法的借用见证检查，不重写绘制批次。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `csharp-bindings` 所有生成入口共用有界的空闲槽查找路径，并保持现有安全语义。

## Impact

涉及 Tools/CodeGen、BindingHandleTable 生成逻辑、CoreTests 和实际生成绑定。沿用 A 的租约归还规则，按计划在 B 后测量，避免混入移除等待的影响。
