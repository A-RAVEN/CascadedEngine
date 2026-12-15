## MODIFIED Requirements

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
