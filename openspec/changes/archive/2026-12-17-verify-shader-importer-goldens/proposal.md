## Why

S4 使着色器库升级至 shLib-v2，但 TestCSharpImporter 仍要求旧版 SHA-256，导致后续托管导入与替换验收被阻塞。更新基准前需证明变化来自既定格式升级，防止真实字节偏差被忽略。

## What Changes

- US1 从完整工程独立重建新库，验证旧摘要与新输出的差异范围，建立版本明确的双后端对照。
- US2 保留拒绝错误字节、错误版本及目标的测试，执行托管导入、旧资源释放、失败和重扫验收。

## Non-goals

不改正式编译器、字节布局或资源保存策略，不从本次运行输出动态生成期望摘要，不绕过导入器级对照。

## Capabilities

### New Capabilities

- `shader-importer-goldens` — 恢复双端完整测试工程的着色器导入器字节校验。

### Modified Capabilities

无。

## Impact

S4b 计划在香港时间 07:30 前完成。涉及导入器回归、着色器字节对照与独立网页。
