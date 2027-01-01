## MODIFIED Requirements

### Requirement: D3D12 depth-clip 由上层字段驱动（非硬编码）
D3D12 后端的光栅化状态（`DepthClipEnable`）SHALL 由上层 `enableDepthClamp` 字段驱动（`DepthClipEnable = !enableDepthClamp`），SHALL 不包含任何针对此字段的硬编码常量。原零调用点死代码 `PipelineStatesObject` 移除后，`GPUPipelineInstance` 为 D3D12 唯一消费引擎 `enableDepthClamp` 的通用图形管线构建路径并 SHALL 保持该逆映射一致生效。

#### Scenario: 去除 D3D12 硬编码
- **WHEN** 在 D3D12 唯一消费引擎 `enableDepthClamp` 的通用图形管线路径 `GPUPipelineInstance` 构建光栅化状态
- **THEN** `DepthClipEnable` 由 `enableDepthClamp` 逆映射而来（`true` → `false`，`false` → `true`），无硬编码常量
