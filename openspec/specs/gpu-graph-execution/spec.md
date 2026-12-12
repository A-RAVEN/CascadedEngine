# gpu-graph-execution Specification

## Purpose
规定 Vulkan 和 D3D12 执行普通原生 GPU 图时，空图、纯传输图和仅含 finalize 操作的图各自应完成的工作。
## Requirements
### Requirement: 普通原生提交必须接受有效的空图

Vulkan 和 D3D12 的普通原生 `CRenderBackend::ExecuteGraph` 在收到有效的 GPUGraph 对象、且其 stage 列表与 finalize 均为空时，MUST 将此次提交视为空操作并正常返回。后续提交 MUST 能继续使用同一后端实例。

#### Scenario: 空图返回后继续绘制

- **WHEN** 在任一后端提交一张新建的空图，随后通过同一实例提交一张向离屏目标绘制已知颜色的图
- **THEN** 空图调用正常返回，后续图完成，目标像素与预期颜色一致

### Requirement: 仅含传输或 finalize 的普通提交必须执行其工作

任一后端在图中存在传输 stage 或非空 finalize 时 MUST 执行相应操作。finalize 中的图像用途声明和后台缓冲呈现请求均属于工作。

#### Scenario: 只有传输 stage

- **WHEN** 图中只有向纹理上传已知像素的传输 stage
- **THEN** 在同步完成后消费该纹理可观察到上传的像素

#### Scenario: 只有 finalize

- **WHEN** 已准备好目标资源，提交一张零 stage 且含有效 finalize 图像用途声明或呈现请求的图
- **THEN** 后端完成请求的资源状态处理或后台缓冲呈现

### Requirement: 计算分派记录完整保留调用参数

原生录制 MUST 保留合法分派的着色器、内核、三维工作组数量及各级参数绑定。

#### Scenario: 两条创建路径
- **WHEN** 用成员方法设置 2、3、5，并用批次便捷重载添加带不同内核和参数的两次调度
- **THEN** 三维成员均已更新，两个记录按序保存各自的名称与参数，执行结果与输入一致

### Requirement: 非连续传输阶段拥有独立记录

图 MUST 为每个非连续上传阶段分配有效记录。连续图像和缓冲上传 MUST 保留同段次序与数据归属。

#### Scenario: 交错传输
- **WHEN** 录制图像与缓冲上传、绘制、再次上传并再次读取
- **THEN** 两段上传使用不同且有效的索引，两次读取分别得到对应数据，Vulkan 和 D3D12 均符合预期
