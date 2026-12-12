## Why

绑定主流程同时处理类型采集、投影判定和两端发射，别名、枚举与所有权容易在不同路径得到不同解释。

## What Changes

- 从 libclang 采集规范类型，分离声明、投影策略、调用约定和输出。
- 发布可比较的逐签名清单，保留独立核对、现有槽位与构建入口。

## Non-goals

改动 ABI、重写反射与资产编解码、引入渲染专用规则。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `codegen-framework` — 规定绑定描述、确定性与失败隔离。

## Impact

依赖 harden-binding-lifetimes。涉及 Tools/CodeGen、build.py、绑定与反向接口测试。
