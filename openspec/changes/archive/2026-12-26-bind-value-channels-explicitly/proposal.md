## Why

**RA-09 · P1 · 值类工厂与图重放共用显式通道**（A03）

值类构造靠声明顺序配号，图重放按另一套固定含义解码。消除声明调序引起的静默错解码。

## What Changes

- 显式建立构造、通道、枚举值和载荷的唯一关系。
- 让 C# 工厂、图记录和原生重放消费同一份映射，保持既有编码。

## Non-goals

本项不涉及公开原生私有布局、按参数名字猜通道或允许手填偏移。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `csharp-bindings`：值类构造通道与声明顺序无关。
- `generated-graph-builders`：图重放校验通道和载荷。

## Impact

涉及 CACore 标注、Tools/CodeGen、ShaderResourceHandle 与图记录生成器。绑定验收依赖 RA-08 的身份检查。原始证据与反例见本 change 的设计审查。
