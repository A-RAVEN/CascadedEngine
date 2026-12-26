## Why

**GM-10C · P1 · D3D12 图内常量目标与上传共页**

64 个输入各带一个 4 B 常量时，常量目标另占 4 MiB，整组上传分配约 4.06 MiB。两处独占都需要处理。

## What Changes

- 把初始化阶段和读取阶段相容的常量目标打包，按实际 CBV 约束生成视图。
- 将常量上传改为有界页内区间复制，检查两端偏移、末态、读回、临时分配和页归还。

## Non-goals

不改变 Shader 布局、常量快照、调用方 API、纹理独占上传或既有常驻预算。直接让 Shader 读取上传堆仅作后续比较。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `reuse-d3d12-frame-resources` 更新混合上传约束，允许常量源按实际范围打包，保留独占保护。
- `d3d12-buffer-storage` 为图内常量目标建立可独立寻址的物理页。

## Impact

直接前置为 GM-10B、MAT-07D。涉及GPUConstantBufferManager、D3D12 图内分配器、LinearMemoryManager、CBV 绑定、执行器及上传验收工具。使用既有 RenderInterface 契约，后端各自管理物理资源、状态和完成证据。
