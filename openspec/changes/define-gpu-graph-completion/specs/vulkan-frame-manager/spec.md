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
系统 SHALL 提供 `VulkanFrameContext` 类，封装一帧内所有资源的生命周期，包括 CPU 互斥量、GPU 完成记录、present semaphore 和 `VulkanFrameBoundResourceManager`。

#### Scenario: Aquire 等待上一帧 GPU 完成
- **WHEN** FrameContext 被 `Aquire()` 且上一轮已有成功完成证明
- **THEN** 跳过重复等待，在释放旧描述符引用后调用 `FrameBoundResourceManager::Reset()` 复用资源，禁止重等已复位的围栏

#### Scenario: 首帧 Aquire 无需等待
- **WHEN** FrameContext 首次被 `Aquire()`（无在途工作）
- **THEN** 跳过 fence 等待，直接初始化资源

#### Scenario: CPU 互斥保护
- **WHEN** FrameContext 已被 `Aquire()` 但尚未 `Reset()`（即 PFrameContext 未析构）
- **THEN** 再次 `Aquire()` 同一 context 将阻塞在 `binary_semaphore::acquire()`

#### Scenario: 持有 Present Semaphore 用于 Swapchain 同步
- **WHEN** FrameContext 提交渲染命令并需要 present 到 swapchain
- **THEN** FrameContext 提供 per-window semaphore pair（acquire + present），`EnsureWindowSync(idx)` 按需创建，在 submit 时 wait acquire、signal present，`vkQueuePresentKHR` 时 wait present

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
