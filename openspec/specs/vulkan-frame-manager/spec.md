## Purpose

约束帧管理这一层：多帧上下文的轮转、单帧资源的生命周期、每帧可复用资源的管理、staging 的线性分配、图执行的异步提交，以及 CBuffer staging 走线性分配。
## Requirements
### Requirement: VulkanGPUFrameManager 管理多帧上下文
系统 SHALL 提供 `VulkanGPUFrameManager` 类，按图执行管理 N 个 `VulkanFrameContext`，优先轮转选择可用上下文，N 由 `maxFrameCount` 参数指定（默认 2，最小 1）。

#### Scenario: 双缓冲轮转
- **WHEN** N 至少为 2 且所有上下文初始空闲，连续调用 `AquireFrameContext()` 两次
- **THEN** 第一次返回 FrameContext[0] 的 PFrameContext，第二次返回 FrameContext[1] 的 PFrameContext

#### Scenario: 三帧轮转后回到第一个
- **WHEN** `maxFrameCount=2` 且连续调用 `AquireFrameContext()` 三次，第三次取得时第一个上下文已可用
- **THEN** 第三次调用确认 FrameContext[0] 实际提交的 GPU 工作都已完成后返回该上下文，已确认完成则无需重复等待

#### Scenario: 首选上下文仍忙
- **WHEN** 按轮转顺序选中的上下文仍有 GPU 工作，池中另有已确认完成且没有 CPU 租约的上下文
- **THEN** 优先取得后者，实际租约、执行器保活与回收记录指向同一索引，不等待仍忙的首选项

#### Scenario: maxFrameCount 边界检查
- **WHEN** 构造 `VulkanGPUFrameManager` 时 `maxFrameCount=0`
- **THEN** 系统触发 assertion 失败

#### Scenario: WaitIdle 等待所有 GPU 工作完成
- **WHEN** 调用 `VulkanGPUFrameManager::WaitIdle()`
- **THEN** 覆盖全部上下文的在途工作，只等待已提交且有可靠信号的依赖，未知状态走排空或设备错误流程

#### Scenario: Release 释放所有帧上下文
- **WHEN** 调用 `VulkanGPUFrameManager::Release()`
- **THEN** 对每个 FrameContext 调用 `Release()`（内含 取得 CPU 租约、确认 GPU 与呈现安全、销毁资源），然后清空 context 容器

### Requirement: VulkanFrameContext 管理单帧资源生命周期
系统 SHALL 提供 `VulkanFrameContext` 类，封装一次 GPUGraph 执行中所需资源的生命周期，包括 CPU 互斥量、GPU 完成记录、acquire semaphore 和 `VulkanFrameBoundResourceManager`。

#### Scenario: Aquire 等待上一帧 GPU 完成
- **WHEN** FrameContext 被 `Aquire()` 且上一轮已有成功完成证明
- **THEN** 跳过重复等待，在释放旧描述符引用后调用 `FrameBoundResourceManager::Reset()` 复用资源，禁止重等已复位的围栏

#### Scenario: 首帧 Aquire 无需等待
- **WHEN** FrameContext 首次被 `Aquire()`（无在途工作）
- **THEN** 跳过 fence 等待，直接初始化资源

#### Scenario: CPU 互斥保护
- **WHEN** FrameContext 已被 `Aquire()` 但尚未 `Reset()`（即 PFrameContext 未析构）
- **THEN** 再次 `Aquire()` 同一 context 将阻塞在 `binary_semaphore::acquire()`

#### Scenario: 分别持有 Acquire 和 Present Semaphore
- **WHEN** FrameContext 提交渲染命令并需要 present 到 swapchain
- **THEN** FrameContext 按窗口位置提供 acquire semaphore，swapchain 按图像提供 present semaphore。提交等待 acquire semaphore 并发出 present semaphore，`vkQueuePresentKHR` 等待对应图像的 present semaphore。同一图像再次成功取得后才能复用对应 present semaphore，交换链销毁前须处理其在途呈现。

### Requirement: VulkanFrameBoundResourceManager 管理每帧可复用资源
系统 SHALL 提供 `VulkanFrameBoundResourceManager` 类，封装每帧可复用的 GPU 资源：CommandPool、DescriptorPool、LinearMemoryManager 和提交 Fence。

#### Scenario: Reset 重置所有子资源
- **WHEN** 调用 `FrameBoundResourceManager::Reset()`
- **THEN** CommandPool 通过 `vkResetCommandPool` 重置、DescriptorPool 通过 `vkResetDescriptorPool` 重置、LinearMemoryManager offset 归零

#### Scenario: Release 销毁所有子资源
- **WHEN** 调用 `FrameBoundResourceManager::Release()`
- **THEN** 销毁 DescriptorPool、CommandPool、LinearMemoryManager 中的所有 buffer、以及 Fence 对象

#### Scenario: Reset 后 DescriptorSet handle 失效
- **WHEN** `FrameBoundResourceManager::Reset()` 调用了 `vkResetDescriptorPool`
- **THEN** 所有之前从此 pool 分配的 `vk::DescriptorSet` handle 变为无效，executor 中持有的 `VulkanResourceBindingInstance` 必须在 Reset 前释放 descriptor set 引用，由下帧重新分配

#### Scenario: EnsurePoolCapacity 预检容量
- **WHEN** `CompileAndExecute` 的 Prepare 阶段统计完当前帧 descriptor 需求后调用 `EnsurePoolCapacity(maxSets, poolSizes)`
- **THEN** 若当前 pool 满足需求则保留（下轮 Aquire 时 Reset 复用），若不足则销毁重建更大 pool（此时 GPU fence 已保证旧 pool 安全可销毁）

#### Scenario: 分配失败不在 BuildDescriptors 中发生
- **WHEN** `BuildDescriptors` 调用 `vkAllocateDescriptorSets`
- **THEN** 分配必定成功，因为 `EnsurePoolCapacity` 已预先保证 pool 容量足够

### Requirement: VulkanLinearMemoryManager 线性分配 staging buffer
系统 SHALL 提供 `VulkanLinearMemoryManager` 类，从 VMA 大块 staging buffer 中线性分配子范围，帧末统一回收。

#### Scenario: 帧内线性分配
- **WHEN** 调用 `AllocUploadStagingBuffer(size, alignment)`
- **THEN** 返回当前 buffer 中的子范围（offset, mapped_ptr），offset 递增

#### Scenario: 空间不足时分配新块
- **WHEN** 当前 staging buffer 剩余空间不足以满足分配请求
- **THEN** 从 VMA 分配新的 64MB staging buffer，从新 buffer 中分配

#### Scenario: 对齐分配
- **WHEN** 调用 `AllocUploadStagingBuffer(size, alignment)` 且 alignment > 1
- **THEN** 返回的子范围的 offset 对齐到 alignment 边界（当前 offset 向上取整到 alignment 倍数后再分配）

#### Scenario: 持久映射
- **WHEN** VMA staging buffer 被分配
- **THEN** 整个 buffer 保持持久映射（`VMA_ALLOCATION_CREATE_MAPPED_BIT`），`AllocUploadStagingBuffer` 返回的 `mapped_ptr` 指向 base + offset，无需每次 map/unmap

#### Scenario: Reset 回收所有块
- **WHEN** 调用 `Reset()`
- **THEN** 所有 staging buffer 的 offset 归零，不释放 VMA 内存，持久映射保持有效

#### Scenario: Release 销毁所有 buffer
- **WHEN** 调用 `Release()`
- **THEN** 销毁所有 staging buffer 并释放 VMA 内存（含 unmap）

### Requirement: ExecuteGraph 异步提交

普通 Vulkan ExecuteGraph 在具备可靠时间线、资源保活和所需呈现安全条件时 MUST 使用可延迟回收的路径。内部记录实际提交结果，调用返回不证明整图完成。条件不足时必须在提交前选用安全的同步兼容路径。

#### Scenario: 默认合并提交
- **WHEN** 普通调用执行纯图形队列合并图
- **THEN** 无额外交接时只提交一次，异步路径内部保留有效完成证明和执行资源，同步兼容路径只等待一次整图完成

#### Scenario: 提交后 CPU 继续
- **WHEN** 后端具备延迟回收能力且使用普通入口或内部显式异步入口
- **THEN** 提交后可在 GPU 完成前返回，相关资源保留至实际最后使用完成，无此能力时回到同步路径

#### Scenario: 帧完成由下一轮 Aquire 保证
- **WHEN** 所有可用上下文均有未完成的已提交工作，需要复用其中之一
- **THEN** 根据可验证的完成点等待并重新检查，确认所选上下文全部使用完成后再重置，不等未参与队列、未发布值或已复位的围栏

### Requirement: VulkanGraphExecutor 接受 FrameContext 参数
`VulkanGraphExecutor::CompileAndExecute` SHALL 为每次执行创建并在安全时销毁，接受 `VulkanGPUFrameManager::PFrameContext&&` 参数，从中获取 CommandBuffer、DescriptorPool 和 StagingMemoryManager。跨帧缓存（ShaderModule、PipelineLayout、DescriptorSetLayout、RenderPass、Framebuffer）由 `RenderBackend_Vulkan` 作为持久成员持有，executor 通过 `GetApp()` 访问。

#### Scenario: 从 FrameContext 获取命令缓冲区
- **WHEN** `CompileAndExecute` 需要录制命令
- **THEN** 通过 `frameContext->GetResourceManager().GetCommandListManager()` 获取 CommandBuffer

#### Scenario: 从 FrameContext 获取描述符池
- **WHEN** `CompileAndExecute` 需要分配 DescriptorSet
- **THEN** 通过 `frameContext->GetResourceManager().GetDescriptorPool()` 获取 DescriptorPool

#### Scenario: Acquire swapchain image 在 CompileAndExecute 中
- **WHEN** `CompileAndExecute` 需要渲染到多窗口 swapchain
- **THEN** Prepare 阶段对每个 backbuffer 取得帧上下文的 acquire semaphore，成功取得 swapchain image 后使用该图像的 present semaphore。批次提交等待 acquire semaphore 并发出 present semaphore。无法取得所需图像时，停止该图的提交并保护已取得图像的同步资源。
#### Scenario: 跨帧缓存由 RenderBackend_Vulkan 管理
- **WHEN** `CompileAndExecute` 多次执行（跨多帧）
- **THEN** ShaderModuleCache、PipelineLayoutCache、DescriptorSetLayoutCache、RenderPassCache、FramebufferCache 由 `RenderBackend_Vulkan` 持久持有，executor 通过 `GetApp()` 访问，不随 executor 销毁而丢失

#### Scenario: 提交或等待失败时保护帧租约
- **WHEN** 提交失败、已提交工作未能验证完成或检测到设备丢失
- **THEN** 记录实际成功前缀和完成证明。保留仍可能被使用的资源及帧租约，直至确认排空或进入设备错误清理流程。

### Requirement: CBuffer staging 使用 LinearMemoryManager
`VulkanConstantBufferManager` 或其调用方 SHALL 通过 `VulkanLinearMemoryManager::AllocUploadStagingBuffer()` 获取 staging 内存，替代独立的 `vmaAllocateMemory` / `vkDestroyBuffer` / `vmaFreeMemory` 模式。

#### Scenario: CBuffer 上传使用线性分配
- **WHEN** 录制 CBuffer 上传命令
- **THEN** staging buffer 从 `LinearMemoryManager` 线性分配，而非独立 VMA 分配
