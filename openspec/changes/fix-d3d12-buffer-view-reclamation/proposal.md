## Why

GM-08A · 修复 D3D12 持久 Buffer 视图回收。D3DBufferObject 在首次绑定时从公共 CPU 描述符分配器取得视图，当前未找到缓存随对象销毁归还槽位的路径。反复装卸可能持续扩页，必须把这个风险与 GPU 资源分配量分开验证。

## What Changes

- US1 给持久 Buffer 缓存的 SRV、UAV 和 CBV 明确唯一归还责任，惰性创建、重复绑定复用，最终释放时各归还一次。
- US2 保护描述符复制、在途图引用和分配器代际。沿用 GPUGraph 的现有持有与退休规则，保留图内临时视图的执行槽整批重置。
- US3 在 GPUBackendTester 和离线检查工具中对照修复前后槽位、扩页、实际绑定和输出，覆盖重复装卸、失败清理和后端重建。

## Non-goals

不实现 GM-06 的物理存储分离或共页，不调整 GPU 可见堆策略、纹理和采样器的所有权，不引入全局等待，不更改 RenderInterface、Vulkan 或 C# 接口。

## Capabilities

### New Capabilities

- `d3d12-buffer-view-lifetime` 约束持久 Buffer 公共 CPU 描述符的所有权、复用、归还及代际隔离。

### Modified Capabilities

无。

## Impact

采用 GM-02A 已建立的持久目标与验证入口，复用 GS-02 生命周期回归。涉及 D3D12RenderBackend 的资源、描述符和绑定实现，以及测试宿主与离线工具。安排在 GM-06A 之前，避免将既有回收缺口带入逻辑范围改造。
