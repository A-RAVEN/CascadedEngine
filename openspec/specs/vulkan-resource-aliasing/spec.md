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

按真实需求构建的单池在成功返回时，所有入池条目 SHALL 持有有效的 VmaAllocation、VkDeviceMemory 和 mappedPtr。独立分配和已撤销的尝试不得混入该表。

#### Scenario: 单池分配后更新规划条目

- **GIVEN** 回退时仅为允许共享同一映射类型的资源计算单池偏移
- **WHEN** 单池分配成功
- **THEN** 每个入池对象通过 GetAliasedAllocation 取到本次有效分配、内存句柄和非空映射基址，正式对象的 mappedPtr 从该基址只加一次相对偏移
- **AND** 若没有可入池对象则不申请物理池，不产生虚假条目

### Requirement: Aliased resources SHALL be bound to shared memory pool at computed offsets using two-phase realignment

`VulkanGraphLocalResourceManager::AllocateAliasedResources()` SHALL 保留两阶段真实需求查询和绑定。Phase A 生成真实需求，Phase B 使用唯一生效的放置结果。正常 VirtualBlock 成功路径不得预先运行旧单池估算与重排，单池在确有需要时按真实需求规划。

#### Scenario: Buffer 绑定到 aliased pool 偏移（两阶段方法）

- **WHEN** `AllocateAliasedResources()` 执行 Phase A
- **THEN** 每个已登记 Buffer 通过临时未绑定对象与 `vkGetBufferMemoryRequirements` 或其等价扩展查询取得真实 alignment、size 及类型要求，查询结束立即销毁临时对象
- **AND** 规划使用真实要求计算各池的有效范围和峰值，实际使用单池时保留真实对齐重排及总量校正
- **WHEN** Phase B 执行，池覆盖最终计划所需范围
- **THEN** 再次创建正式 Buffer，通过 `vkBindBufferMemory` 绑定到所选内存中符合实际对齐的最终偏移

#### Scenario: 对齐不匹配时自动修正

- **WHEN** 注册时估算 alignment 为 256，实际返回 65,536
- **THEN** 使用 65,536 计算放置并检查加上分配基址后的真实对齐，不能用旧估值绑定

### Requirement: VmaAllocation SHALL be converted to VkDeviceMemory for binding

Vulkan 后端 SHALL 在生效放置结果中保存从 VMA 分配取得的真实 VkDeviceMemory、分配基址与有效范围。保留单池适配时，其 AliasedAllocation 的 deviceMemory 须与该结果一致。

#### Scenario: 绑定内存时用的是转换出来的 VkDeviceMemory

- **WHEN** 对已规划的缓冲或纹理执行 `vkBindBufferMemory` 或 `vkBindImageMemory`
- **THEN** 内存句柄和偏移必须来自该对象当前生效的放置结果，包含块内基址且只计一次，旧计划的句柄不可参与绑定

### Requirement: ManagedGPUResource SHALL track the aliased offset

`ManagedGPUResource` SHALL 保留 aliasedOffset 及其分配基址的明确对应关系，能够还原实际绑定偏移，供绑定、映射和诊断一致使用。

#### Scenario: 资源记着自己被绑到了池里的哪个偏移

- **WHEN** 池内某个 Buffer 或纹理完成别名绑定
- **THEN** aliasedOffset 记录池内相对偏移，分配基址加该偏移等于原生绑定偏移。从已含基址的映射指针寻址只加相对偏移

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

### Requirement: 兼容分池与回退共用唯一生效结果

Vulkan 后端 MUST 按真实类型交集、属性、对齐、映射及专用约束选择池。绑定、别名依赖、统计与回收使用同一代生效结果，保留全部历史区间直到完成相关交接分析。

#### Scenario: 类型冲突或复用旧池

- **WHEN** 同类资源允许的内存类型无公共交集，或旧池容量足够但基址或属性不再适配
- **THEN** 合法拆池、重建或独立分配。只有实际区间兼容且前代安全退休时才允许重用，具备合法路径的既有样本继续成功

#### Scenario: 回退撤销旧结果

- **WHEN** 主路径尝试失败后选择备用布局
- **THEN** 失败尝试不残留任何有效依赖、重复计费或悬空绑定。只按最终布局核对别名交接和内容，保留已提交工作的退休保护。单池容量按真实入池项计算，全独立时不得申请空池。

### Requirement: 精简同步须保留原有依赖覆盖

屏障调整 MUST 通过原有屏障收集、队列计划及提交所有者完成，依赖覆盖由真实区间和命令验证。

#### Scenario: 合并或缩小批次边界

- **WHEN** 拟收窄全局屏障、合并重复屏障或省略等待
- **THEN** 同时证明旧访问、其他非别名访问、早期初始化、布局转换及跨队列等待均受保护。缺少证明时保留保守路径，不能因计数下降判定成功

### Requirement: Vulkan 兼容组内可扩展放置

Vulkan MUST 将资源兼容组与虚拟块身份分离，按生效块的真实属性验证最终绑定，专用约束不得破坏其余兼容资源的复用。

#### Scenario: 单组增长和专用混排

- **WHEN** 一个组用满且仍有合法请求，同时存在映射要求不同或必须专用的资源
- **THEN** 对新块复核类型交集、基址、对齐、映射及粒度，专用项走合法独立路径，保留无关组的放置与交接

#### Scenario: 旧计划撤销

- **WHEN** 主路径需要重新规划
- **THEN** 绑定、收集器、统计和销毁只使用同一最终代际，旧尝试不得贡献真实绑定或等待，取消后不使用悬空对象

### Requirement: 图内纹理类型与维度按描述符推导

`VulkanGraphLocalResourceManager` 在创建图内临时/别名图像及其默认或派生视图时，SHALL 根据 `GPUTextureDescriptor::textureType` 动态设置 `vk::ImageType`、`extent.depth`、`arrayLayers` 与 `vk::ImageViewType`，SHALL NOT 将所有图内纹理硬编码为 2D 或 2DArray。

#### Scenario: 图内 3D 纹理进入别名与需求查询

- **WHEN** 一张 `ETextureType::e3D`、`layers > 1` 的图内临时纹理参与两阶段真实需求查询、放置绑定与默认视图创建
- **THEN** 临时查询对象与正式图像均使用 `vk::ImageType::e3D`、`extent.depth == descriptor.layers`、`arrayLayers == 1`，默认视图使用 `vk::ImageViewType::e3D` 且 `layerCount == 1`，尺寸估算与真实内存需求保持一致

#### Scenario: 图内派生视图随图执行生命周期释放

- **WHEN** 图内纹理在同一次图执行中请求了非默认 swizzle 或非全范围子资源视图
- **THEN** `VulkanGraphLocalResourceManager` 创建并复用对应 `VkImageView`，并在该次图执行存储退休或规划回退销毁图像前完整销毁所有派生视图，不产生对象泄露或悬空引用
