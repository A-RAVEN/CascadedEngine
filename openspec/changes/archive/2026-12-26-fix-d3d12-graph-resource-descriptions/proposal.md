## Why

**GM-10A · P0 · 修正 D3D12 图内资源描述与分配诊断**

仅作颜色附件的图内 RGBA32F 在一张 2K 时即返回 Acquire，追加采样后可以执行。用途转换把没有采样的颜色附件标成禁止 Shader 读取，该标志只适用于深度模板，描述错误也会被当作申请失败。

## What Changes

- 让颜色、深度模板、存储图像、复制和 Buffer 按各自契约生成标志。
- 在需求查询、规划、物理申请、放置及设备异常处保留诊断，验证原始纯附件和采样对照。

## Non-goals

不改公有描述符、持久资源语义或 Vulkan，不用添加虚假采样绕过错误，不在此扩块。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `gpu-graph-execution` 按维度、格式和真实用途构造合法描述，并在提交边界区分失败原因。

## Impact

直接前置为 GM-07B。涉及D3D12RenderBackend 的 InterfaceTranslation、图内资源管理、MemoryManager 与 GPUGraphExecutor。使用既有 RenderInterface 契约，后端各自管理物理资源、状态和完成证据。
