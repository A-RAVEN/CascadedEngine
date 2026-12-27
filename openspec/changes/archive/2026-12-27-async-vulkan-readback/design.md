## Context

`RenderBackend_Vulkan::Readback(ImageHandle/BufferHandle, dst)` 在早先 H2/H5 延迟执行改造后为了简化队列并发，于入口处调用 `PrepareImmediateAccess(lock)`（全量排空在途图）并在提交后立即在 `Readback()` 内部调用 `token->Wait()` 阻塞等待完成。这使 Vulkan 端的 `VulkanReadbackToken` 实际上变成了同步执行器，与 B3 落地后的 D3D12 真异步回读形成反向不对称。

Vulkan 后端本身已具备完善的时间线信号量提交与查询设施（`SubmitToTimeline`、`WaitGraphPoints`、`m_GraphDeviceLifetime` 读写锁、`GPUResourceAccess`）。本设计直接复用这些设施，使 Vulkan 外部纹理与设备局部缓冲回读与 D3D12 达到完全对称的真异步语义。

## Goals / Non-Goals

**Goals:**
- 在 `m_TimelineSupported` 路径下，`Readback(ImageHandle)`（外部纹理）与 `Readback(BufferHandle)`（device-local 外部缓冲）通过 `SubmitToTimeline` 提交拷贝命令后立即返回 pending `VulkanReadbackToken`，不调用全设备 CPU 排空 `PrepareImmediateAccess`。
- 在途回读正确衔接跨图依赖：通过 `SubmitToTimeline` 的 `dependencies` 等待源资源先序写者/冲突使用（GPU 侧时间线信号量等待），提交后通过 `GPUResourceAccess::Publish` 发布本次回读完成点（外部缓冲按只读发布；外部纹理有布局转换时按冲突发布）。
- 完整保护资源生命周期：`VulkanAsyncReadbackState` 保活源 `GPUTexture`/`GPUBuffer`、命令缓冲、VMA 暂存缓冲，并由 `RenderBackend_Vulkan` 维护弱引用追踪表；`Wait()` 完成后立即释放命令缓冲与 VMA 暂存；`Reset()`/析构及 `RenderBackend_Vulkan::Release()` 确保先等完成再释放，零验证层 VUID、零 VMA 泄漏。
- 兼容不支持时间线信号量（`!m_TimelineSupported`）的设备：保留独立 `vk::Fence` 异步路径（在 `Wait()`/`Reset()` 等待围栏并释放）。

**Non-Goals:**
- 不改动 `CRenderBackend` / `IReadbackToken` 公开 ABI 或 C# 绑定。
- 不改动 `BeginBackbufferReadback`（呈现前捕获）与 `m_VulkanBackbufferReadbacks`。
- 不改变既有不支持格式或子资源范围的拒绝逻辑。

## Decisions

### 1. 复用 `SubmitToTimeline` + `WaitGraphPoints` 实现无 `WaitIdle` 的真异步提交
- **同步等待与发布**：
  - 外部图像：图像拷贝涉及 `srcLayout → eTransferSrcOptimal → restLayout` 布局转换，提交前取 `deps = texture->GraphAccess().Dependencies(true)`（等待全部先序读写，避免与并发跨队列采样触发布局冲突）；若 `deps` 指向其他队列且 `!m_TimelineSupported` 才回退排空；通过 `SubmitToTimeline(EGPUQueueType::eDirect, submitInfo, deps)` 提交后，以 `texture->GraphAccess().Publish(true, points)` 发布完成点。
  - 设备局部外部缓冲：无布局转换，提交前取 `deps = vbuf->GraphAccess().Dependencies(false)`（仅等待先序写者）；提交后以 `vbuf->GraphAccess().Publish(false, points)` 按只读发布完成点。
  - Host-visible 外部缓冲：若 `vbuf->GraphAccess().Dependencies(false)` 为空，直接 `Map → memcpy → Unmap` 返回已就绪 token；若存在在途 GPU 写者，先 `WaitGraphPoints(deps, ...)` 或走异步拷贝路径，确保不读到旧数据。
- **队列所有权约束保持**：若源资源当前队列族所有权不在图形队列（`state.queueType != EGPUQueueType::eDirect`），保持既有明确报错返回 `nullptr` 契约（不静默跨族读取）。

### 2. 共享状态 `VulkanAsyncReadbackState` 与 `RenderBackend_Vulkan::Release()` 关闭兜底
- `VulkanAsyncReadbackState` 由 `std::shared_ptr` 持有，并在 `RenderBackend_Vulkan` 中以受 `m_GraphExecutionMutex` 保护的 `std::vector<std::weak_ptr<VulkanAsyncReadbackState>> m_InFlightReadbacks` 追踪。
- 状态字段：
  - `std::mutex mutex`
  - `RenderBackend_Vulkan* backend`、`vk::Device device`
  - `GPUCompletionSet completionPoint`（时间线路径）或 `vk::Fence fence`（无时间线回退路径）
  - `vk::CommandBuffer cmdBuffer`、`vk::Buffer stagingBuffer`、`VmaAllocation stagingAlloc`、`VmaAllocationInfo stageInfo`
  - `castl::shared_ptr<GPUTexture> sourceImage` / `castl::shared_ptr<GPUBuffer> sourceBuffer`
  - `std::span<uint8_t> dst`、`uint64_t byteSize`、状态位（`filled`、`failed`、`released`）。
- **命令缓冲释放互斥**：`VulkanCommandListManager::FreeCommandBuffer` 操作 `m_GraphicsPool` 时需与图形命令缓冲分配互斥（在 `m_GraphExecutionMutex` 或专用 pool 锁下释放，避免 `Wait()` 并发归还命令缓冲违反 `VUID-vkFreeCommandBuffers-commandPool-00044`）。
- **关闭排空**：`RenderBackend_Vulkan::Release()` 在 `WaitIdle()` 之后、`m_CommandListManager.Release()` 与 `m_MemoryManager.Release()` 之前，遍历 `m_InFlightReadbacks` 逐一释放命令缓冲/VMA 暂存/围栏/源引用并置 `released = true`、`backend = nullptr`，确保 token 晚于后端析构时零 UAF、零 VMA 泄漏。

### 3. `IsReady()` / `Wait()` / `Reset()` 语义与 D3D12 完全一致
- `IsReady() const`：若 `failed` 或 `released` 返回 `false`；若 `filled` 返回 `true`；否则在时间线路径调用 `WaitGraphPoints(completionPoint, 0) == GPUWaitStatus::Complete`（非阻塞），在围栏路径调用 `device.getFenceStatus(fence) == vk::Result::eSuccess`。
- `Wait()`：幂等；等待时间线（`WaitGraphPoints(completionPoint, UINT64_MAX)`）或 `waitForFences`；防御性校验 `dst.size() >= byteSize`；执行 `memcpy`（带主机内存可见屏障 `TRANSFER_WRITE → HOST_READ`，含 `vmaInvalidateAllocation` 对非 coherent 内存兜底）；置 `filled = true` 并立即归还命令缓冲、VMA 暂存与源引用。
- `Reset()`/析构：幂等；若未完成则先等待完成再释放 GPU 对象，不写入 `dst`，置 `released = true`。

## Risks / Trade-offs

- **`Wait()` 归还命令缓冲时的 `VkCommandPool` 线程安全** → Vulkan 规范要求对同一 `VkCommandPool` 的 `vkAllocateCommandBuffers` / `vkFreeCommandBuffers` 外部同步；统一通过获取 `m_GraphExecutionMutex`（仅在短暂释放命令缓冲时持锁，等待时间线/围栏期间不持锁）消除任何 `VUID-vkFreeCommandBuffers-commandPool-00044` 风险。
- **时间线等待期间后端并发 `Release()`** → `WaitGraphPoints` 内部已持有 `m_GraphDeviceLifetime` 共享锁；`Wait()` 在等待返回后重新加锁 `state->mutex` 检查 `state->released`，若后端已先释放则安全跳过 `memcpy` 并返回，绝不访问已销毁的 `VkDevice` 或 VMA 内存。
- **非 HOST_COHERENT 暂存内存读回可见性** → 在 `memcpy` 前调用 `vmaInvalidateAllocation(allocator, stagingAlloc, 0, byteSize)`（对 coherent 堆为 no-op，对非 coherent 堆补齐主机缓存失效，消除潜在脏读）。
