## Purpose

约束别名内存这一层：池的内存类型要与 `vmaAllocateMemory` 兼容、支持持久映射、分配句柄要传播到已分析条目、两阶段对齐后按偏移绑定、纹理格式要能从描述符解析、尺寸估算要含块大小与 mip 链，纹理与缓冲的用法标志要能从描述推导。
## Requirements
### Requirement: Aliased Pool 使用与 vmaAllocateMemory 兼容的 VMA 内存类型

`VulkanResourceAliasing::AllocateAliasedPool()` SHALL 使用 `VMA_MEMORY_USAGE_UNKNOWN` + 显式 `requiredFlags=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT` + `preferredFlags=VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT`（而非 `VMA_MEMORY_USAGE_AUTO` 或 deprecated `VMA_MEMORY_USAGE_CPU_TO_GPU`）作为 `VmaAllocationCreateInfo` 配置，确保与 `vmaAllocateMemory()` API 兼容且不依赖 deprecated 枚举。

#### Scenario: 独立 GPU 上分配 aliased pool 成功

- **GIVEN** 系统有独立 GPU（如 NVIDIA/AMD 独显）
- **WHEN** `AllocateAliasedPool(totalSize)` 被调用
- **THEN** VMA 选择 `HOST_VISIBLE` 内存类型（优先 `DEVICE_LOCAL | HOST_VISIBLE` BAR 内存，回退到纯 `HOST_VISIBLE` 系统内存）
- **AND** 分配成功返回 `VK_SUCCESS`
- **AND** `m_AliasedPoolMappedPtr` 为非空指针

#### Scenario: 集成 GPU 上分配 aliased pool 成功

- **GIVEN** 系统有集成 GPU（如 Intel UHD/Arc 集成显卡）
- **WHEN** `AllocateAliasedPool(totalSize)` 被调用
- **THEN** VMA 选择统一内存（`DEVICE_LOCAL | HOST_VISIBLE`）
- **AND** 分配成功返回 `VK_SUCCESS`

#### Scenario: 内存不足时正确传播错误

- **GIVEN** HOST_VISIBLE 内存不足以满足 `totalSize`
- **WHEN** `AllocateAliasedPool(totalSize)` 被调用
- **THEN** 返回 `VK_ERROR_OUT_OF_DEVICE_MEMORY`（而非 `VK_ERROR_FEATURE_NOT_PRESENT`）
- **AND** 调用方通过 `AllocateAliasedResources() → return false` 正确处理错误

### Requirement: Aliased Pool 支持 Persistent Mapping（无显式 MapMemory 调用）

`AllocateAliasedPool()` SHALL 使用 `VMA_ALLOCATION_CREATE_MAPPED_BIT` flag 创建 persistently mapped 分配，并通过 `VmaAllocationInfo::pMappedData` 直接获取映射指针，不调用显式的 `vmaMapMemory()`。

#### Scenario: 分配后可通过 VmaAllocationInfo 直接获取 mapped 指针

- **GIVEN** `AllocateAliasedPool()` 成功返回
- **WHEN** 调用方访问 `m_AliasedPoolMappedPtr`
- **THEN** 指针为非空，可安全读写（无需手动 map/unmap）
- **AND** 代码中不存在对 `MapMemory()` 的调用

### Requirement: Aliased Pool 分配后 allocation 句柄正确传播到已分析条目

`AllocateAliasedPool()` 成功后，`m_AliasedAllocations` 中所有条目 SHALL 持有有效的 `VmaAllocation` 句柄（非 `VK_NULL_HANDLE`）和有效的 `mappedPtr`（非 `nullptr`）。

#### Scenario: AnalyzeAndPlanAliasing 先于 AllocateAliasedPool 执行时 allocation 被正确更新

- **GIVEN** `AnalyzeAndPlanAliasing()` 已在 `AllocateAliasedPool()` 之前执行，并在 `m_AliasedAllocations` 中写入了条目的 `allocation = VK_NULL_HANDLE`
- **WHEN** `AllocateAliasedPool()` 成功后调用 `UpdateAliasedAllocationsMap()`
- **THEN** `m_AliasedAllocations` 中所有条目的 `allocation` 字段为非 `VK_NULL_HANDLE`
- **AND** 所有条目的 `mappedPtr` 字段为非 `nullptr`
- **AND** 调用 `GetAliasedAllocation(resourceId)` 时返回的 `AliasedAllocation` 含有有效的 `allocation` 和 `mappedPtr`

---

以下 requirements 来自 `fix-vulkan-aliasing-resource-binding` (2026-07-14)：

### Requirement: Aliased resources SHALL be bound to shared memory pool at computed offsets using two-phase realignment

`VulkanGraphLocalResourceManager::AllocateAliasedResources()` SHALL 采用两阶段方法实现资源绑定：(Phase A) 先创建临时未绑定资源获取真实 `VkMemoryRequirements`（对齐+大小），用真实值重新规划 aliasing 偏移；(Phase B) 分配 pool 后将资源绑定到真实对齐的偏移位置。

#### Scenario: Buffer 绑定到 aliased pool 偏移（两阶段方法）

- **WHEN** `AllocateAliasedResources()` 执行 Phase A
- **THEN** 系统为每个注册 buffer 创建临时 buffer（不绑定内存），通过 `vkGetBufferMemoryRequirements` 获取真实 `alignment` 和 `size`
- **AND** 真实对齐值被传入 `VulkanResourceAliasing::ReplanWithRealAlignment()` 重新规划偏移
- **AND** Phase A 临时 buffer handle 被立即 destroy
- **WHEN** Phase B 执行，pool 已用修正后的 `m_TotalAliasedSize` 分配
- **THEN** 系统再次创建正式 buffer，通过 `vkBindBufferMemory` 绑定到 aliased pool 的真实对齐偏移

#### Scenario: 对齐不匹配时自动修正

- **WHEN** 注册时使用估算 `alignment=256`，运行时返回 `alignment=65536`
- **THEN** `ReplanWithRealAlignment()` 使用真实对齐重新计算偏移

### Requirement: VmaAllocation SHALL be converted to VkDeviceMemory for binding

`VulkanResourceAliasing::AliasedAllocation` SHALL 包含 `VkDeviceMemory deviceMemory` 字段。`vkBindBufferMemory` 和 `vkBindImageMemory` 调用 SHALL 使用该 `deviceMemory`。

#### Scenario: 绑定内存时用的是转换出来的 VkDeviceMemory

- **WHEN** 池分配完成后对某个已分析条目执行 `vkBindBufferMemory`
- **THEN** 传进去的 memory 句柄来自该条目的 `AliasedAllocation::deviceMemory`（由 `VmaAllocation` 转换而来），不是临时量或别的条目的句柄

### Requirement: ManagedGPUResource SHALL track the aliased offset

`ManagedGPUResource` 结构 SHALL 包含 `aliasedOffset` 字段。

#### Scenario: 资源记着自己被绑到了池里的哪个偏移

- **WHEN** 某个 buffer 或 texture 完成别名绑定
- **THEN** 它的 `ManagedGPUResource::aliasedOffset` 等于实际绑定的字节偏移

### Requirement: Texture format SHALL be dynamically resolved from descriptor

`AllocateAliasedResources()` SHALL 使用 `VulkanTexture::ConvertFormat()` 转换为实际的 `vk::Format`，SHALL NOT 硬编码。

#### Scenario: 别名纹理的格式来自描述符

- **WHEN** 为某个纹理描述符构建别名分配
- **THEN** 写进 `imageInfo.format` 的值等于 `VulkanTexture::ConvertFormat(descriptor.format)`，代码里没有硬编码的 `vk::Format`

### Requirement: Texture size estimation SHALL account for format block size and mip chain

SHALL 基于格式 block size 和 mip chain 递进尺寸计算，使用 `GetFormatBlockSize` 和 `CalculateTextureSize`。

#### Scenario: 压缩格式与 mip 链都计入尺寸估算

- **WHEN** 估算一个带完整 mip 链的压缩格式纹理的别名尺寸
- **THEN** 结果等于按 block size 逐 mip 递进累加出来的值，与 `CalculateTextureSize` 的返回值一致

### Requirement: ImageView aspectMask SHALL be derived from format type

SHALL 根据格式类型动态设置：color→eColor, depth→eDepth, depth-stencil→eDepth|eStencil。

#### Scenario: 三类格式各取各的 aspectMask

- **WHEN** 为颜色、深度、深度模板三类格式分别创建 image view
- **THEN** `aspectMask` 分别是 `eColor`、`eDepth`、`eDepth | eStencil`

### Requirement: Image usage flags SHALL be derived from textureAccess

SHALL 根据 `localResource.textureAccess` 动态设置 `imageInfo.usage`。

#### Scenario: 用法标志跟着 textureAccess 走

- **WHEN** 两个别名纹理的 `textureAccess` 不同
- **THEN** 它们 `imageInfo.usage` 也不同，且分别对应各自的访问方式（不是同一个写死的值）

### Requirement: Buffer usage flags SHALL be derived from bufferUsage

SHALL 根据 `localResource.bufferUsage` 动态设置 `bufferInfo.usage`。

#### Scenario: 用法标志跟着 bufferUsage 走

- **WHEN** 两个别名缓冲区的 `bufferUsage` 不同
- **THEN** 它们 `bufferInfo.usage` 也不同，且分别对应各自的用途（不是同一个写死的值）

### Requirement: AddBuffer SHALL integrate with aliasing system

`AddBuffer()` SHALL 在 pool 已分配时绑定到 pool；未分配时仅注册。

#### Scenario: 池已分配就直接绑、没分配就只登记

- **WHEN** 在池已分配之后再 `AddBuffer()`
- **THEN** 新 buffer 立刻绑定到池的对应偏移；而在池分配之前 `AddBuffer()` 只把它登记进待分析列表，不做绑定

### Requirement: GetFormatBlockSize and IsCompressedFormat SHALL be implemented

代码库 SHALL 提供 `GetFormatBlockSize(ETextureFormat)` 和 `IsCompressedFormat(ETextureFormat)` 辅助函数。

#### Scenario: 压缩与非压缩格式的判定

- **WHEN** 对同一组格式逐个调用 `IsCompressedFormat` 与 `GetFormatBlockSize`
- **THEN** 压缩格式（例如 BC 系列）返回 `true` 且 block size 为其块字节数，非压缩格式（例如 `eR8G8B8A8Unorm`）返回 `false` 且 block size 为 1

### Requirement: 按图内资源身份唯一登记别名候选

Vulkan 后端 MUST 在规划前按一次图执行内的资源类型和完整句柄归并描述与用途，保留每个 Pass 的实际访问。外部对象与交换链不得生成图内占位。独立的常量及临时对象不得因名称或描述相同而合并。

#### Scenario: 同一顶点供七次绘制

- **WHEN** 四张图内中间纹理、一个内部顶点 Buffer 和四个外部输出执行既有 GM-01 场景
- **THEN** 图内只有五个有效候选、五个正式原生对象和五次有效绑定，无未引用对象。保留纹理别名交接和四张输出的完整内容，需求查询用对象单独计数

#### Scenario: 跨阶段补充用途

- **WHEN** 一个内部资源经上传、绘制、深度附件、Shader 或最终读取等不同入口使用
- **THEN** 原生用途覆盖全部合法访问，登记顺序不得丢失后续用途。若同一身份出现当前层可见的冲突描述，由收到冲突的所有者在提交前给出原因

#### Scenario: 外部输入输出

- **WHEN** 外部顶点、附件、上传目标或交换链由图访问
- **THEN** 保留原物理身份、保活、依赖及内容，图内分配和绑定事件不得出现其占位

### Requirement: 图内临时资源按排程后的有效区间复用

Vulkan 后端 MUST 按实际首末使用批次确定闭区间，包含必要初始化、传输、附件操作、布局转换及最终访问。生存期结束后仍须保留该对象的绑定信息和交接依据。

#### Scenario: Shader 资源首次出现在后续批次

- **WHEN** 某临时 Buffer 仅在后段 Dispatch 使用，另一个对象确实从批次 0 初始化
- **THEN** 前者从真实首次操作开始，后者保留批次 0。任何早于消费的写入和晚于消费的读取都受保护

#### Scenario: 先后复用与同时读写

- **WHEN** 正常分配同池、同规格、前后两代临时 Shader Buffer，并另有同批读 A 写 B 的对照
- **THEN** 在无竞争的可复用样本中，至少一对不同对象具有真实相交的底层内存区间，旧访问至新首次使用的交接成立，前后代内容正确。同批读写对象不得占用重叠字节

### Requirement: 唯一登记与自然复用可独立复算

验收工具 MUST 以实际创建、绑定、批次访问、底层区间和输出独立核对统计，区分自然、受控与历史结果。

#### Scenario: 统计被修改或布局被强制

- **WHEN** 记录隐藏重复绑定、遗漏真实首末访问、将强制放置伪装成自然结果，或丢失交接
- **THEN** 核验失败并定位图和资源，不能用汇总计数或受控命中代替自然证据

### Requirement: Vulkan 临时分配可按实际路径核对合法性

Vulkan 后端 MUST 对主路径、回退和独立分配核对真实需求与实际绑定条件，审计须区分本机原生结果、受控路径与纯值检查。

#### Scenario: 相对偏移满足对齐但基址不满足

- **WHEN** 真实对齐超过池的默认值，或 VMA 分配有非零块内基址
- **THEN** 区分分配内相对偏移、设备内存绝对偏移和映射基址，核对最终偏移、相对范围、分配上界、溢出和映射寻址。无法满足的组合不得提交非法绑定

#### Scenario: 内存类型或资源要求不兼容

- **WHEN** 池类型不在资源允许集合内、映射属性缺失、需要专用分配或有图像及混放限制
- **THEN** 记录实际选择及原因，验证合法替代，或在无安全路径时显式失败。合成冲突不得记为驱动实际拒绝

### Requirement: 回退路径遵守真实别名交接与失败归属

Vulkan 后端 MUST 以最终生效的内存身份、范围及实际访问校验交接。回退不得沿用已撤销计划或丢失相交区间的依赖。

#### Scenario: 主路径中止并重新放置

- **WHEN** 虚拟块创建或物理提交失败后改用单池或独立分配
- **THEN** 逐项核对生效结果。实际重叠必须覆盖全部旧访问至新首次操作的可见性和队列顺序。独立存储必须能证明不相交，不计作复用

#### Scenario: 部分创建或绑定失败

- **WHEN** 本次规划已创建部分资源后发生可控失败
- **THEN** 未提交部分恰好清理一次，不发布错误终态。已提交部分受原退休规则保护，后续正常请求能按契约恢复或隔离，不能因重试提前重用在途对象

### Requirement: Vulkan 别名安全审计有可复核的路径证据

审计 MUST 输出路径清单、覆盖条件、实际绑定及访问记录、核验结果和 GM-02D 的处置建议。发现可复现的不安全组合时 MUST 在本项内修复或安全隔离并复测。

#### Scenario: 回退证据不完整或矛盾

- **WHEN** 实际路径与请求不符，缺少交接依据、绑定信息或清理凭据，或某硬件条件仅有纯值对照
- **THEN** 明确标记实际覆盖，拒绝将证据不足或矛盾的路径判为已验证安全，保留失败原件、受影响结论和复测结果
