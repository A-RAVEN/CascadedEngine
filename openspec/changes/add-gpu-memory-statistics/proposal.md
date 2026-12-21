## Why

GM-01。Mesh3D 一千个 80 字节的物体记录只有 80,000 字节有效数据。当前缺少统一证据判断额外开销来自资源对齐、分配器预留、图内别名、暂存页还是尚未退休的工作，无法据此选择双后端的小 Buffer 优化策略。

## What Changes

- 在 RenderInterface 增加可选的只读诊断能力，按后端实例显式采集。Vulkan 和 D3D12 使用同一份有版本的快照契约。
- 统计资源数量及用途、请求字节、分配字节、底层块容量和空闲区间。单列小 Buffer 的大小与对齐分布、上传页使用量和退休前保留量，明确哪些值可以相加。
- 从 VMA、D3D12MA 及后端自管路径取数，区分估算、实测、不可用和覆盖缺口，避免把分配器保留空间当成泄漏或物理显存驻留量。
- 通过 GPUBackendTester 和 Tools 提供不依赖图形界面的 JSON 采集、核对及摘要，在引擎设计网页说明读法。

## Non-goals

不改分配、上传、跨图同步、GPUGraph 资源身份或材质模型。不引入额外设备等待、自动采样线程、编辑器面板或 Tracy 依赖。实际项目的内存审计、Tight Alignment、页策略调整与常驻资源合并另行决策。

## Capabilities

### New Capabilities

- `gpu-memory-statistics` 定义双后端内存快照、分层计量、采样边界和可复核的导出结果。

### Modified Capabilities

无。沿用现有图退休契约和 GPU 回归报告结构。

## Impact

涉及 RenderInterface 的公开诊断契约、VulkanRenderBackendNew、D3D12RenderBackend、GPUBackendTester、Tools 和网页手册。首个消费者是原生测试宿主，项目与 C# 脚本无需改调用。可独立于 MAT-07A～D 实施，便于在暂存策略变更前保存基线。
