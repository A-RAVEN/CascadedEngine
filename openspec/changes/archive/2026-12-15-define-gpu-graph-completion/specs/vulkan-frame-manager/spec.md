## MODIFIED Requirements

### Requirement: VulkanGPUFrameManager 管理多帧上下文
系统 SHALL 提供 `VulkanGPUFrameManager` 类，管理 N 个 `VulkanFrameContext` 的轮转调度，N 由 `maxFrameCount` 参数指定（默认 2，最小 1）。

#### Scenario: 双缓冲轮转
- **WHEN** 连续调用 `AquireFrameContext()` 两次
- **THEN** 第一次返回 FrameContext[0] 的 PFrameContext，第二次返回 FrameContext[1] 的 PFrameContext

#### Scenario: 三帧轮转后回到第一个
- **WHEN** `maxFrameCount=2` 且连续调用 `AquireFrameContext()` 三次
- **THEN** 第三次调用确认 FrameContext[0] 实际提交的 GPU 工作都已完成后返回该上下文，已确认完成则无需重复等待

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
系统 SHALL 提供 `VulkanFrameContext` 类，封装一帧内所有资源的生命周期，包括 CPU 互斥量、GPU 完成记录、acquire semaphore 和 `VulkanFrameBoundResourceManager`。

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


### Requirement: ExecuteGraph 异步提交

普通 Vulkan ExecuteGraph MUST 保持同步完成语义。只有显式选择且支持延迟回收的内部路径才允许异步返回，调用者必须得到可验证的实际提交记录。

#### Scenario: 默认合并提交
- **WHEN** 普通调用执行纯图形队列合并图
- **THEN** 成功返回前确认该图完成，遵循单次提交与单次等待要求

#### Scenario: 提交后 CPU 继续
- **WHEN** 后端具备延迟回收能力且内部调用显式选择异步模式
- **THEN** 提交后可在 GPU 完成前返回，相关资源保留至实际最后使用完成，无此能力时回到同步路径

#### Scenario: 帧完成由下一轮 Aquire 保证
- **WHEN** 再次取得的上下文仍有未完成的已提交工作
- **THEN** 必须先确认这些工作完成再重置，不等待未参与队列或已确认完成并复位的围栏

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
