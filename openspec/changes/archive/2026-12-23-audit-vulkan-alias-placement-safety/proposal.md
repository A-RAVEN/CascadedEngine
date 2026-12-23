## Why

GM-02C · Vulkan 主路径按 Buffer 和 Image 预选内存池，部分兼容性检查发生在绑定阶段。虚拟块创建或物理提交失败还可能走单池回退，需要查清此时实际生效的区间、交接与回收依据。

## What Changes

- US1 核对真实资源要求、池选择、最终原生绑定及越界和专用分配约束，形成逐路径审计表。
- US2 用可控入口覆盖主路径、单池、独立分配、部分失败与重试，追踪每条成功路径的交接和失败路径的归属。确认不安全时在本项内修复或隔离并复测。
- US3 保存原始证据、离线反例和处置记录，明确 GM-02D 的迁移范围与现有功能基线。

## Non-goals

不提前合并两套规划器，不做屏障性能裁剪或跨后端抽象。不依赖额外设备、真实耗尽显存或人为触发设备丢失。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `vulkan-resource-aliasing` 增加主路径与回退的放置合法性、真实交接、异常处置和可追溯性要求。

## Impact

接续 GM-02B。核对 VulkanResourceAliasing、VulkanGraphLocalResourceManager、VulkanGraphExecutor、现有队列计划与退休所有者。新增诊断限后端私有探针与测试工具，不改变公开接口。
