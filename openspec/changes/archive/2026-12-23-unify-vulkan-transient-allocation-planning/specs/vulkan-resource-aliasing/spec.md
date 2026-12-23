## MODIFIED Requirements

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

## ADDED Requirements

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
