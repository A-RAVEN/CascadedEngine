## Why

调换 Set(int) 与 Set(float) 的声明后，同一个槽的参数类型跟着变化。接口编号和表大小都无法区分这种变化。

## What Changes

- 按完整签名锁定槽位与符号，迁移时沿用已有位置。
- **BREAKING** 在版本和大小之外增加表签名校验，不兼容的旧宿主和程序集需成套升级。

## Non-goals

动态协商不同版本、自动复用空槽、修改接口编号。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `csharp-bindings` — 把声明顺序改为首次分配基准，后续按签名锁定并校验表指纹。

## Impact

依赖 refactor-codegen-binding-model。涉及生成器、锁文件、CSharpHost、托管绑定初始化和登记表。
