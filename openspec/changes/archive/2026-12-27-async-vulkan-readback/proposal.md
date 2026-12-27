## Why

`B3`（`async-d3d12-readback`）将 D3D12 外部纹理与非直读外部缓冲回读改为真异步之后，实读 `VulkanRenderBackendNew/private/RenderBackend_Vulkan.cpp`（`:2572`、`:2750`、`:2758`、`:2863`）可见：Vulkan 侧的 `Readback(ImageHandle)` 与 `Readback(BufferHandle)` 当前仍调用 `PrepareImmediateAccess(lock)` 做全图队列排空，并在提交后立刻在 `Readback()` 内部调用 `token->Wait()` 阻塞等待 GPU 完成，与 `resource-readback` 规范要求的「异步声明 + 显式同步」不符。为让 Vulkan 与 D3D12 双后端在读回异步性、跨图同步和资源生命周期上彻底对称，需同步将 Vulkan 外部纹理与设备局部缓冲回读改造为真异步实现。

## What Changes

- **Vulkan 外部图像与设备局部缓冲回读改为真异步提交**：
  - 移除 `Readback(ImageHandle)` / `Readback(BufferHandle)` 入口处的全设备 CPU 排空 `PrepareImmediateAccess(lock)` 及返回前的同步 `token->Wait()`。
  - 在支持时间线信号量（`m_TimelineSupported`）的设备上，复用 `RenderBackend_Vulkan::SubmitToTimeline` 提交拷贝命令，通过 GPU 侧时间线信号量等待衔接源资源先序依赖，并将本次回读的队列完成点发布回源资源 `GPUResourceAccess`（外部缓冲按只读发布；外部纹理有布局转换时按冲突发布避免与并发 SRV 冲突）；不支持时间线信号量的兼容路径退回独立 `vk::Fence` 并保持安全排空。
  - 重构 `VulkanReadbackToken` 为共享状态 `VulkanAsyncReadbackState`（与后端弱引用追踪表配合），持有源 `GPUTexture`/`GPUBuffer` 强引用、命令缓冲、VMA 暂存缓冲与同步原语；`IsReady()` 通过非阻塞时间线计数/围栏查询反映真实 GPU 完成状态，`Wait()` 阻塞等待、防御性校验 `dst.size()`、拷入 `dst` 并立即归还命令缓冲与 VMA 暂存；`Reset()`/析构及 `RenderBackend_Vulkan::Release()` 在队列排空后安全回收全部在途回读资源，杜绝 VMA 泄漏与验证层 `VUID-vkFreeCommandBuffers-pCommandBuffers-00047`。
- **双后端共用异步回读回归**：复用 B3 建立的异步回读回归矩阵在 Vulkan（含验证层 Debug 与 RelWithDebInfo）上验证门控阻塞立即返回 pending、源资源提前释放、跨图覆写保旧、未 `Wait` 直接 `Reset`/析构与后端提前 `Release()`，并与 D3D12 读回结果逐字节一致。

## Non-goals

- 不改动 `CRenderBackend::Readback` 或 `IReadbackToken` 公开签名与 C# 绑定。
- 不改变窗口 `Backbuffer` 呈现前登记捕获路径（`BeginBackbufferReadback` / `VulkanBackbufferReadbackToken`）。
- 不改变 host-visible 缓冲直 `Map` 快速路径（无在途 GPU 写者时立即可用）。
- 不扩展图像回读支持集（仍限单 mip / 单 layer / 非 MSAA / 2D、非压缩、非深度-模板 multi-aspect）。

## Capabilities

### New Capabilities
（无）

### Modified Capabilities
- `resource-readback`: 明确 Vulkan 外部图像与设备局部缓冲回读同样遵循真异步提交、非阻塞 `IsReady()`、跨图完成点发布、源资源保活与后端关闭期排空回收，与 D3D12 双后端语义完全对称。

## Impact

- `VulkanRenderBackendNew/private/RenderBackend_Vulkan.h`、`VulkanRenderBackendNew/private/RenderBackend_Vulkan.cpp`
- `Test/GPUBackendTester/`（在双后端运行异步回读用例）
- `openspec/specs/resource-readback/spec.md`、`docs/ROADMAP.md`、`docs/testing.md`
