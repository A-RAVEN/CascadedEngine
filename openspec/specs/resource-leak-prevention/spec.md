## Purpose

约束每条失败路径上的资源回收：纹理创建失败要清掉已分配的 VkImage、别名资源失败要按 Route A/B 分支清理、上传失败要清 staging、池释放要清分配记录、命令池部分失败要清理、RenderBackend 初始化要逐步清理。
## Requirements
### Requirement: 纹理创建失败时清理已分配的 VkImage
`VulkanTexture::Init` SHALL 在 `createImageView` 抛出异常时，清理已分配的 VkImage 和 VmaAllocation。

#### Scenario: ImageView 创建失败时清理
- **WHEN** `VulkanTexture::Init` 已成功分配 VkImage，但后续 `createImageView` 抛出异常
- **THEN** 系统销毁 VkImage 并释放 VmaAllocation，无资源泄漏

### Requirement: Aliased 资源失败时按 Route A/B 分支清理
`AllocateAliasedResources` Phase B SHALL 在 buffer 创建或 imageView 创建失败时，按分配路径（Route A: bindImageMemory / Route B: VMA）选择正确的清理 API。

#### Scenario: Route A imageView 失败时 cleanup
- **WHEN** Phase B Route A 中 VkImage 已绑定到 aliased pool（managed.allocation 为空），但 createImageView 失败
- **THEN** 系统调用 `device.destroyImage(managed.image)` 清理

#### Scenario: Route B imageView 失败时 cleanup
- **WHEN** Phase B Route B 中 VkImage 通过 VMA 分配（managed.allocation 非空），但 createImageView 失败
- **THEN** 系统调用 `FreeImage(managed.image, managed.allocation)` 清理

#### Scenario: Buffer 创建失败时 cleanup
- **WHEN** Phase B 中 buffer 已创建但分配或绑定失败
- **THEN** 系统按 managed.allocation 分支：Route A 用 device.destroyBuffer，Route B 用 VMA FreeBuffer

### Requirement: UploadData fence 失败时清理 staging 资源
`VulkanBuffer::UploadData` 和 `VulkanTexture::UploadData` SHALL 在 fence 创建失败时，清理已分配的 staging buffer 和 command buffer。

#### Scenario: fence 创建失败时清理
- **WHEN** staging buffer 和 command buffer 已成功分配并录制，但 `createFence` 抛出异常
- **THEN** 系统释放 staging buffer（VMA free）和 command buffer 后重新抛出异常

### Requirement: Aliased pool 释放时清除分配记录
`FreeAliasedPool` SHALL 在释放 pool 后清空 `m_AliasedAllocations`。

#### Scenario: Pool 释放后查询返回空
- **WHEN** `FreeAliasedPool` 已调用
- **THEN** 后续 `GetAliasedAllocation` 返回空或无效句柄

### Requirement: 命令池部分失败时清理
`VulkanCommandListManager::Init` SHALL 在任一命令池创建失败时，销毁已成功创建的池。

#### Scenario: 第 2 个池创建失败时清理第 1 个池
- **WHEN** Graphics 命令池创建成功，但 Compute 命令池创建失败
- **THEN** 系统销毁 Graphics 命令池后传播异常

### Requirement: RenderBackend Init 步进清理
`RenderBackend_Vulkan::Init` SHALL 在任一子对象初始化失败时，就地销毁已成功初始化的组件（逆序），而非调用全量 `Release()`。

#### Scenario: MemoryManager Init 失败时步进清理
- **WHEN** Instance/Device/DebugMessenger 已成功创建，但 MemoryManager::Init 失败
- **THEN** 系统逆序销毁已创建对象（DebugMessenger → Device → Instance），不使用 Release()

### Requirement: LinearMemoryManager 分配安全

VulkanLinearMemoryManager SHALL 检查请求、对齐、vmaCreateBuffer 结果、分配与映射，超页合法请求走受生命周期保护的独立暂存，失败不发布无效页，Reset 继续有界裁剪。

#### Scenario: vmaCreateBuffer 失败时返回错误

- **WHEN** 普通页或临时缓冲创建失败或映射为空
- **THEN** 撤销部分成功对象，返回明确错误，不使用空映射、不污染原有页及统计

#### Scenario: 超大分配与非法请求分开处理

- **WHEN** 合法上传跨越普通页容量，另有无效来源、计算溢出或受控申请失败
- **THEN** 合法请求获得完整空间且可全量读回。无效或分配失败在提交前终止对应混合图，零提交、无虚假完成、各目标保持原值，正常设备上可重试

#### Scenario: Reset 裁剪旧页面

- **WHEN** 槽内闲置页超过既定预算或达到空闲裁剪条件
- **THEN** 按使用历史释放可回收旧页，保留活跃分配并记录实际归还，反复突发不造成无界增长
