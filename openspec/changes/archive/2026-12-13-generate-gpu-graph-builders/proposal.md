## Why

现有绑定能提交整条记录，工程却只能拼装字段或使用每次新建 Pass 的辅助方法。

## What Changes

- 以 C++ 声明生成工厂与链式操作，覆盖附件、批次、Draw、计算和参数。
- 以原生调用为基准验证复制和默认值，比较直绑、批量回放与现有记录路径后选型。

## Non-goals

改变视口提交约定、移除旧接口或预先认定某实现更快。

## Capabilities

### New Capabilities

- `generated-graph-builders` — 可组合的生成式 C# 录制接口及其原生等价性。

### Modified Capabilities

无。

## Impact

依赖 stabilize-binding-method-slots 和 fix-gpu-graph-recording。涉及 CodeGen、RenderInterface 与独立 C# 对照工程。
## Review

以一次清屏、单批左右两次绘制为最小可运行样例。记录直接绑定、批量回放、现有序列化和原生对照的测量边界，保留既有字段接口。视口所有权由后续 change 单独迁移。
