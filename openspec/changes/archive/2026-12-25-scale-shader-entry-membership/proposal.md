## Why

**RA-06 · P0 · 消除 Shader 入口集合的位宽截断**（B04）

Slang 资源使用信息用单个整型记录入口集合，入口编号达到位宽后不能可靠表达成员关系。防止高编号入口错误关联。

## What Changes

- 从 Slang 逐入口结果构造可扩展集合，贯通使用者、持久表示和诊断。
- **BREAKING** 对受影响的布局或持久格式明确版本边界，拒绝静默误读，按依赖重建。

## Non-goals

本项不涉及改变各 API 的资源布局、依靠统一布局或新增固定入口上限。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `shader-compile-artifacts`：资源绑定完整保留入口成员关系。
- `shader-library-builds`：新版入口段保留旧表、布局前缀与历史读取能力。

## Impact

涉及 ShaderCompilerSlang、ShaderResourceBinding 的消费与反射、库缓存和相关生成物。原始证据与反例见本 change 的设计审查。
