## Why

GM-02B · Vulkan 为同一顶点 Buffer 重复登记七次，还给四张外部输出登记了临时纹理。仅由 Shader 引用的临时资源又可能从批次 0 开始占位，实际首次使用之前的空间无法复用。

## What Changes

- US1 按图内资源身份唯一登记并合并用途。保留所有访问，外部对象和交换链沿用原有依赖与保活。
- US2 以排程后的真实使用确定生存期，恢复非重叠 Shader 临时 Buffer 的自然别名复用。
- US3 用 GM-02A、GM-01 和 GS-03 的原生绑定、最终区间、同步及内容证据验收。更新旧检查器对首批次的假定，保留历史报告的原始含义。

## Non-goals

不调整持久 VkBuffer、上传页、公开 GPUGraph、D3D12 或分池策略。不改写既有屏障归属，不将受控放置当成自然复用。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `vulkan-resource-aliasing` 约束唯一登记、真实生存期以及无强制布局的复用验证。

## Impact

依赖 GM-02A、GS-03。涉及 VulkanGraphExecutor、VulkanGraphLocalResourceManager、GPUBackendTester、GM-01 与 GS-03 核验工具和审计网页。为 GM-02C 提供可复现的自然布局。
