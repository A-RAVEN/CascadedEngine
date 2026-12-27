## Context

当前 `D3D12RenderBackend::Readback(ImageHandle/BufferHandle, dst)` 与 `IReadbackToken` 契约存在两处根本不对称：

1. **全设备 CPU 阻塞排空 + 同步等围栏**：`RenderBackend_D3D12.cpp` 在进入外部纹理或外部缓冲回读时，先执行 `if (!access.Dependencies(true).Empty()) m_GPUFrameManager.WaitIdle();`，再录制一次性命令列表并立刻在 `Readback()` 内调用 `WaitD3D12Fence` / `WaitForGraphFence` 阻塞等待 GPU 完成、拷贝字节到 `dst` 后才返回 `D3D12ReadbackToken`（调用 `SetCompleted(...)`）。这使 `D3D12ReadbackToken` 的 `Wait()`/`IsReady()`/`Reset()` 几乎沦为 no-op，与 `resource-readback` 规范要求的「异步声明 + 显式同步」背离。
2. **历史异步骨架存在 COM 生命周期缺陷**：2026-08-28 曾尝试在 `D3D12ReadbackToken` 内持有 `ComPtr<ID3D12GraphicsCommandList7>`、`ComPtr<ID3D12CommandAllocator>`、`ComPtr<ID3D12Fence>`，但 `D3D12ReadbackToken::Release()`（`RenderBackend_D3D12.cpp:1524-1528`）对 `ComPtr` 成员错误调用了裸 `->Release()` 后再赋 `nullptr`，导致析构/复位时发生 COM 双重释放（`ACCESS_VIOLATION` / `Rip=0x0`）；同时旧死代码 `Wait()` 还存在 `SUCCEEDED(Map(...) && pData)` 优先级错误，且缺少后端提前 `Release()` 时的在途状态回收保护与源资源跨图写后读发布。

与此同时，自 H2/H5/H6、GM-06A/B、RA-02 落地后，D3D12 后端已具备成熟的队列单调围栏（`GPUFrameManager` 的 Direct/Compute 计数器围栏与 `QueueWait`）、`GPUResourceAccess` 读写完成点追踪以及 `m_FailedBufferReadback` + `m_BufferPool->Seal()` 故障隔离机制。本设计直接复用这些既有基础设施，在不改动公开接口与 C# 绑定的前提下，将 D3D12 外部纹理与非直读外部缓冲回读改为真正的异步实现。

## Goals / Non-Goals

**Goals:**
- 将 `RenderBackend_D3D12::Readback(ImageHandle)`（外部纹理）与 `Readback(BufferHandle)`（非 `UPLOAD`/`READBACK` 堆的外部缓冲）改造为真异步提交：`Readback()` 不阻塞等待 GPU 完成、不调用全设备 `WaitIdle()`，提交后立即返回 pending 状态的 `D3D12ReadbackToken`。
- 完整接通跨图 GPU 同步：提交前对源资源既有写者依赖使用 GPU 侧 `QueueWait`（跨队列时队列等待，同队列由 FIFO + 屏障保证），提交后以只读访问将本次回读的队列完成点发布回源资源 `GPUResourceAccess::Publish(false, ...)`，防止后续图在回读完成前覆写源资源。
- 根治 COM、D3D12MA 与后端关闭期生命周期：彻底移除 `ComPtr` 上的裸 `->Release()`，以共享状态持有源资源、命令列表、分配器与 READBACK 暂存缓冲，严格按「等围栏（或移交故障隔离）→ 释放命令列表 → 释放分配器 → 释放 READBACK 分配 → 释放源引用」顺序回收，并在 `RenderBackend_D3D12::Release()` 时先排空并回收全部未完成回读状态。
- 保持既有快速路径与安全边界不变：CPU 可直读缓冲继续走直接 `Map` 并立即完成；窗口 `Backbuffer` 继续走 `BeginBackbufferReadback` 呈现前登记捕获；`readback-signal` / `readback-wait` 故障隔离与 `m_BufferPool->Seal()` 完整保留并适配异步等待时机。

**Non-Goals:**
- 不修改 `CRenderBackend` / `IReadbackToken` 的公开函数签名、纯虚表或 C# 绑定产物。
- 不改变既有图像回读支持集（单 mip / 单 layer / 非 MSAA / 2D、非压缩、非深度-模板 multi-aspect）与 `GetImageByteSize` 单一字节基准。
- 不在本 change 中重构 Vulkan 端 `Readback` 或 `D3D12BackbufferReadbackToken`。
- 不引入公开的零拷贝 ReadbackBuffer 抽象或跨帧持久化大块读回池调优。

## Decisions

### 1. 复用 `GPUFrameManager` 单调队列围栏与 `QueueWait`，消除 `Readback()` 内的 `WaitIdle()`
- **方案**：在 `GPUFrameManager` 中新增轻量私有辅助接口（如 `SignalQueue(EGPUQueueType queue, ID3D12Fence*& outFence, uint64_t& outValue, GPUCompletionSet& outPoints)`），直接沿用 D3D12 既有的 Direct (`m_FrameCounterFence`) 与 Compute (`m_ComputeCounterFence`) 单调围栏。
  - **提交前依赖**：读取源资源的 `GraphAccess().Dependencies(false)`（仅需等待先前的写者完成点，不阻塞于无关只读；且若目标队列与写者队列相同，D3D12 同队列提交天然有序，仅需跨队列时调用 `m_GPUFrameManager.QueueWait(consumerQueue, producerQueue, value)`）。
    - 外部纹理沿用源状态队列（`isComputeQueueLocal() ? eCompute : eDirect`）；外部缓冲在 Direct 队列录制拷贝（若此前写者在 Compute 队列，通过 `QueueWait(eDirect, eCompute, val)` 完成 GPU 侧交接）。
  - **提交后发布**：`ExecuteCommandLists` 后通过 `SignalQueue` 发出单调围栏值 `V`，并将 `{owner, generation, queue -> V}` 通过 `access.Publish(false, points)` 发布为只读使用。
- **收益**：
  - 零 CPU `WaitIdle()` 阻塞，真正实现异步提交；
  - 后续图若继续只读同一资源，不引入多余等待；若写入/上传覆写同一资源，`GPUGraphExecutor` 自动识别该只读完成点并插入 GPU 侧等待，确保回读稳定拿到覆写前的旧版数据；
  - `RenderBackend_D3D12::WaitIdle()` 与 `Release()` 天然覆盖全部在途回读。
- **备选方案与取舍**：为每次 `Readback()` 单独 `CreateFence` 无法纳入 `GPUCompletionSet` 体系，后续图写入无法感知在途回读，且每调用多一次内核围栏对象开销；因此优先复用 `GPUFrameManager` 单调围栏（同时为 `readback_hold` 探针事件保留围栏指针上报）。

### 2. 显式 `AsyncReadbackState` 共享所有权 + 严格 `ComPtr::Reset()` 释放序 + 后端关闭兜底
- **方案**：
  - 定义后端私有结构体 `D3D12AsyncReadbackState`（由 `std::shared_ptr` 管理），由 `D3D12ReadbackToken` 持有强引用，并在 `RenderBackend_D3D12` 维护受 `m_GraphSubmissionMutex` 保护的弱引用追踪表 `std::vector<std::weak_ptr<D3D12AsyncReadbackState>> m_InFlightReadbacks`（每次新增或清理时顺手擦除过期项）。
  - `D3D12AsyncReadbackState` 持有：
    - `std::mutex mutex`（保护单令牌内的 `Wait()`/`Reset()`/后端 `DrainOnShutdown()` 互斥）
    - `ComPtr<ID3D12Device> device`、`ComPtr<ID3D12Fence> fence`、`uint64_t fenceValue`
    - `ComPtr<ID3D12CommandAllocator> allocator`、`ComPtr<ID3D12GraphicsCommandList7> cmdList`（支持可选的小容量有界复用池，回收前必已确认围栏完成并先释放/重置命令列表再重置分配器）
    - `GPUResource staging`（D3D12MA `READBACK` 分配）
    - `castl::shared_ptr<GPUTexture> sourceImage` / `castl::shared_ptr<GPUBuffer> sourceBuffer`（在途期间保活源资源，调用方释放自身 `shared_ptr` 也不产生 UAF）
    - 拷贝元数据（`std::span<uint8_t> dst`、`byteSize`、`isImage`、`width`、`height`、`bpp`、`srcRowPitch`）及状态位（`filled`、`failed`、`released`、`quarantined`）。
  - **严格释放顺序**（`ReleaseGpuObjectsLocked`）：
    1. `cmdList.Reset()`（绝不调裸 `->Release()`！）
    2. `allocator.Reset()`
    3. `staging.Release()`（在设备与 `m_MemoryManager` 存活时归还 D3D12MA 分配）
    4. `sourceImage.reset()` / `sourceBuffer.reset()`
    5. `fence.Reset()`、`device.Reset()`
  - **后端提前关闭保护**：`RenderBackend_D3D12::Release()` 在 `WaitIdle()` 之后、`m_GPUFrameManager.Release()` 与 `m_MemoryManager.Release()` 之前，遍历 `m_InFlightReadbacks` 对每个仍存活的 `AsyncReadbackState` 标记 `backendReleased = true` 并调用 `ReleaseGpuObjectsLocked()`（此时队列已排空，释放绝对安全，不写入调用方 `dst`）。此后即便调用方晚于后端析构 `D3D12ReadbackToken`，`Wait()`/`Reset()`/`~D3D12ReadbackToken()` 也只安全返回、零 UAF、零 D3D12MA 泄漏。

### 3. `IsReady()` / `Wait()` / `Reset()` 的精确语义与幂等边界
- **Host-visible 缓冲直读快速路径**（`UPLOAD`/`READBACK` 堆）：若源缓冲无未完成写者依赖，直接 `Map` + 校验 `dst.size() >= byteSize` + `memcpy` + `Unmap`，置 `filled = true`；若源缓冲存在在途 GPU 写者，先走异步 GPU 拷贝路径或仅等待该写者完成点，绝不读到写入前的旧数据。
- **异步 GPU 拷贝路径**：
  - `IsReady() const`：
    - 若 `failed` 或 `released`（未填充即被 `Reset()` 或后端关闭取消）→ `false`；
    - 若 `filled` → `true`；
    - 否则非阻塞查询 `fence->GetCompletedValue()`：若值 `== UINT64_MAX`（DeviceRemoved）或 `< fenceValue` → `false`；若 `>= fenceValue` → `true`（表明 GPU 拷贝已完成，`Wait()` 不会发生 GPU 阻塞）。
  - `Wait()`：
    - 幂等：若已 `filled`、`failed` 或 `released` 立即返回；
    - 调用 `WaitForGraphFence(device.Get(), fence.Get(), fenceValue)`（不持有 `m_GraphSubmissionMutex`，允许其他线程/图并发推进）；
    - 围栏完成后，在写入 `dst` 前防御性校验 `dst.size() >= byteSize`（图像逐行校验 `height * width * bpp <= dst.size()`），不足则 `CA_LOG_ERR` 并置 `failed = true` 跳过写入；
    - `Map` → 拷贝（图像逐行去 `srcRowPitch` 填充；缓冲连续 `memcpy`）→ `Unmap` → 置 `filled = true` → 立即调用 `ReleaseGpuObjectsLocked()` 归还暂存与命令对象，及时释放 READBACK 显存与源资源引用。
  - `Reset()` 与析构：
    - 幂等：若 GPU 工作尚在途（`!filled && !failed && !released`），先等围栏完成再调用 `ReleaseGpuObjectsLocked()`，不写入 `dst`，置 `released = true`；若已 `Wait()` 或已隔离则为空操作。

### 4. 故障隔离兼容（`readback-signal` / `readback-wait`）
- **`readback-signal`**（`queue->Signal` 失败，发生在 `Readback()` 提交阶段）：
  - 与既有逻辑一致：在 `m_GraphSubmissionMutex` 内把 `flight`（含源缓冲强引用、staging、allocator、cmdList、fence）移入 `m_FailedBufferReadback`，置 `m_GraphExecutionFailure`，调用 `m_BufferPool->Seal()`，发射 `readback_hold(..., wait=0)`，返回 `nullptr`，`dst` 保持原哨兵不变。
- **`readback-wait`**（`WaitForGraphFence` 失败，发生在 `token->Wait()` 阶段）：
  - `Readback()` 阶段 `Signal` 成功，返回 pending 状态的 `token`（`!token->IsReady()`）；
  - 当调用方调用 `token->Wait()` 遭遇围栏等待异常或探针注入 `readback-wait` 时，加锁 `m_GraphSubmissionMutex`（若后端尚未关闭），将未确认的 GPU 持有物移交 `m_FailedBufferReadback`、置 `m_GraphExecutionFailure`、调用 `m_BufferPool->Seal()`、发射 `readback_hold(..., wait=1)`，标记 `state->failed = true`、`state->quarantined = true`，不改写 `dst`，`token->IsReady()` 保持 `false`；所有资源保活至后端关闭排空时通过 `readback_release` 统一释放。
  - 同步更新 `Test/GPUBackendTester/PooledBuffersTest.inc`（`RunReadbackFailure`）与 `Tools/check_d3d12_buffer_pool.py`（`check_readback`）以反映 `readback-wait` 在 `Wait()` 阶段触发的真实异步契约（不削弱任何隔离、哨兵或关闭期保活断言）。

## Risks / Trade-offs

- **调用方在 `Readback()` 返回后立即修改/释放 `dst` 载体** → `resource-readback` 主规范已明确要求调用方保持 `dst` 存活且大小不变直至 `Wait()` 返回；全仓现有 25+ 处测试与编辑器读回调用方均遵循 `Readback → Wait → 读取 dst` 模式，同时在 `Wait()` 写入前保留 `dst.size() >= byteSize` 防御性校验。
- **`Readback(image)` 改用 `QueueWait` 后的资源布局并发一致性** → `Readback(image)` 在命令列表首尾做 `srcLayout → COPY_SOURCE → srcLayout` 恢复，且通过 `Publish(false, completionSet)` 发布只读完成点；同源资源的后续图若要转换到写布局（RT/UAV/COPY_DST）会自动受完成点排序保护；若后续图在回读在途时也只读（SRV），需确保 `Readback(image)` 仅在源布局非 `COPY_SOURCE` 转换不会与并发 Compute SRV 产生非法布局冲突——**缓解**：在 D3D12 中 `COPY_SOURCE` 布局与 `SHADER_RESOURCE` 布局若发生跨队列并发（例如 Direct 回读把图像从 `SHADER_RESOURCE` 切到 `COPY_SOURCE` 同时 Compute 正在按 `SHADER_RESOURCE` 采样）会触发布局冲突，因此外部纹理回读在 `Publish` 时若进行了布局转换（`srcLayout != COPY_SOURCE`），应按**修改布局（`conflicts = true`）**发布完成点（或等待全部既有在途读者 `Dependencies(true)` 后再提交），确保任何跨队列读者不会与 `COPY_SOURCE` 布局转换重叠；而外部缓冲无布局转换，可安全按只读（`Publish(false, ...)` + `Dependencies(false)`）并行！这是一条关键正确性边界，必须在实现与回归中严格验证。
- **D3D12 Debug Layer 对命令列表/分配器释放顺序与在途资源的严格检查** → 必须在 Debug 构建（D3D12 Debug Layer 开启）下覆盖门控异步、并发多回读、未 `Wait` 直接 `Reset`/析构、提交后释放源资源、后端先 `Release` 后析构 token 等全路径，确保零 `D3D12 ERROR` / `D3D12 CORRUPTION` / D3D12MA 泄漏断言。
- **高并发连续 `Readback()` 导致的临时 READBACK 堆峰值** → 在 `Wait()` 拷贝完成后立刻释放 `staging`（不等到 token 析构），并在需要时对 `(allocator, cmdList)` 做轻量有界复用，避免无界内存积累。
