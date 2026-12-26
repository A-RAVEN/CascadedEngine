## MODIFIED Requirements

### Requirement: VulkanLinearMemoryManager 线性分配 staging buffer

VulkanLinearMemoryManager SHALL 从持久映射的 VMA 暂存页中线性分配互不重叠的有效范围，按实际需求增长。各执行槽只有在所有相关队列确认完成后方可复用。

#### Scenario: 帧内线性分配

- **WHEN** 调用 AllocUploadStagingBuffer(size, alignment) 分配多笔同页上传
- **THEN** 每个区间以页内递增的偏移和真实可写长度返回，映射指针指向对应区间，未写入时不创建上传页

#### Scenario: 空间不足时分配新块

- **WHEN** 本槽已有页没有对齐后可用的连续区间
- **THEN** 按本次需求和有界增长策略增加普通页，超出单页或常驻预算的合法请求走独立临时暂存。小流量不再固定申请 64 MiB

#### Scenario: 对齐分配

- **WHEN** 不同 Buffer、常量和图像复制交替出现
- **THEN** 按各自实际约束向上对齐，验证算术、映射边界和实际复制偏移，内容与哨兵完整

#### Scenario: 持久映射

- **WHEN** 普通或独立暂存分配成功
- **THEN** 使用 VMA_ALLOCATION_CREATE_MAPPED_BIT 并校验映射指针，返回基址加偏移，无需逐笔映射，按内存属性保证写入可见

#### Scenario: Reset 回收所有块

- **WHEN** 所有使用者完成后重置
- **THEN** 归还独立暂存、裁剪闲置页，保留页的偏移归零且映射继续有效，未完成的槽不可重置

#### Scenario: Release 销毁所有 buffer

- **WHEN** 执行安全销毁
- **THEN** 所有保留页和临时缓冲连同其 VMA 分配与映射均被释放且仅释放一次
