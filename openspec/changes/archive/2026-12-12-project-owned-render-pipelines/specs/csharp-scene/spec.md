## MODIFIED Requirements

### Requirement: 场景数据模型必须有持久身份与最小成分

C# 场景框架（`Scripting/Managed/Scene/`，命名空间 `Scripting.Managed.Scene`）MUST 提供 `Scene`（名称 + 实体列表）、`Entity`（持久 id + 名称 + Transform + 可选 MeshRenderer 和可选 Camera）、`Transform`（Position/Rotation/Scale 三个 float3）、`MeshRenderer`（着色器路径 + 颜色 + 一种几何来源）。实体 id MUST 是创建时生成的持久 uuid 字符串，序列化往返保持不变；MUST NOT 复用编辑器运行期整数编号（`EditorService.s_nextObjectId`，服务重启即变）。几何来源 MUST 支持内联三角形或导入网格的资源路径。

#### Scenario: 实体带持久 uuid 身份
- **WHEN** 创建一个实体
- **THEN** 其 id MUST 是非空 uuid 字符串；保存场景再加载后同一实体的 id MUST 逐字相同

#### Scenario: 最小成分齐全
- **WHEN** 创建一个带 Transform 与 MeshRenderer 的实体
- **THEN** Transform MUST 含 Position/Rotation/Scale 三个 float3，MeshRenderer MUST 含着色器路径和颜色，显式调用 3D 示例的兼容创建入口可生成内联三角形，普通实体或网格数据构造不得自动填充示例几何，引用创建入口记录网格资源键

#### Scenario: 相机实体与独立实例
- **WHEN** 给实体添加 Camera 并设置垂直视场角、近远裁剪距离，从保存后的 SceneAsset 实例化两次并在其中一份修改镜头参数
- **THEN** 两实例 MUST 保留相同实体 UUID，另一实例及已提交快照的参数保持原值；同一实体可独立拥有 Camera 和 MeshRenderer

### Requirement: 场景引用按名持久化并由选用它的管线解析

持久化格式适用于已有场景；以下网格与 shader 的运行期解析和错误判据由选择旧网格格式的工程管线执行。注册或更新场景本身 MUST 不触发网格和 shader 查询。

场景文件 MUST 只存着色器路径/资源名字字符串，MUST NOT 存原生句柄数值（句柄是进程内代际值、不可持久化）。**3D 示例 MUST 在准备绘制时校验资源存在性**：`ImageHandle.FromName`/`BufferHandle.FromName` 只构造值对象（Kind=0/Handle=0，不查询不抛），着色器路径存在性由糖层建图时后端解析（FindRootStructData）校验；样例管线 MUST 在准备绘制时明确报告不存在的资源，MUST NOT 静默跳过该实体。网格引用 MUST 采用导入产物的资源根相对路径（例如 `Models/B.mesh`），成功解析的几何可由同次场景激活的多个实体复用。

#### Scenario: 文件不含句柄数值
- **WHEN** 保存一个引用资源的场景并检查文件内容
- **THEN** 文件 MUST 只含资源名字/路径字符串，MUST NOT 含句柄 token 数值

#### Scenario: 坏资源名注册渲染报错
- **WHEN** 注册并渲染一个 MeshRenderer 引用不存在着色器路径的场景
- **THEN** 样例管线 MUST 在准备绘制时明确报错点名该资源名（后端解析失败），MUST NOT 静默跳过该实体或假成功

#### Scenario: 网格资源失败可定位
- **WHEN** 加载格式正确的场景并注册渲染，而网格产物缺失、类型错误、CAMH 载荷截断或索引越界
- **THEN** 场景文件 Load MUST 成功；准备该帧 MUST 报出实体持久 ID、资源路径和具体原因，在提交该帧前结束

#### Scenario: 场景内复用与重开
- **WHEN** 两个实体连续多帧引用同一产物，随后关闭场景、移走该产物并重新打开场景
- **THEN** 首次激活期间同路径成功读取 MUST 仅发生一次，两实体可各自变换；重开后 MUST 报告缺失产物

### Requirement: 3D 示例按帧提交网格绘制并提供像素证据

以下绘制和无活动场景的行为 MUST 由显式注册的 3D 示例实现。

显式注册示例管线并激活场景后，示例管线 MUST 每帧将 MeshRenderer 按实体 Position/Rotation/Scale 与本次视图翻译为 GPUGraph 不透明绘制，通过公开 GPU 图接口提交。窗口模式由宿主呈现，像素验收可创建同尺寸的离屏捕获；宿主仅提供离屏目标时 MUST 向该目标绘制，无需创建窗口或提交呈现。两种模式 MUST 共用场景翻译逻辑并保留精确像素读回验收。无活动场景时 MUST 不建图、不渲染、不打场景日志。Rotation MUST 按弧度欧拉角参与模型变换。有显式相机时 MUST 使用该相机的观察与投影；示例对旧场景使用自身的兼容视图。

#### Scenario: 场景渲染中心像素红
- **WHEN** 注册一个含红色三角形 MeshRenderer 的场景并跑过至少一帧，C++ 侧 Readback 离屏捕获中心像素
- **THEN** 中心像素 MUST 为精确红色（按格式色序），证明场景真驱动了渲染

#### Scenario: 无活动场景零行为
- **WHEN** 装入 3D 示例，保持无活动场景并推进游戏帧
- **THEN** MUST NOT 出现场景渲染、场景日志或额外图提交，工程可另行登记不依赖活动场景的绘制实现

#### Scenario: 加载后的场景仍能渲染
- **WHEN** 保存场景→清空内存→Load 回来→注册并跑帧
- **THEN** 离屏捕获中心像素 MUST 仍为精确红色（加载还原的场景驱动渲染与保存前一致）

#### Scenario: 导入网格的各个面按引用与变换绘制
- **WHEN** 将含共享顶点的双三角形 OBJ 经真实导入管线落盘，保存引用该产物的场景，关闭后加载并绘制
- **THEN** Vulkan 和 D3D12 MUST 都按 uint32 索引顺序绘制两个面，沿用实体 Position/Scale，顶点色按分量乘以实体颜色；离屏读回 MUST 命中变换后两个面各自的内部颜色，轮廓外的对照点仍为背景色

#### Scenario: 离屏宿主绘制已保存的引用网格

- **WHEN** 宿主提供离屏目标，加载含两个网格实例的场景并推进一帧
- **THEN** 两个后端均 MUST 在该目标读回两实例及背景的预期像素，场景路径的窗口创建数、呈现数均为零

## RENAMED Requirements

- FROM: `### Requirement: 场景资源引用必须按名持久化、注册渲染期解析校验`
- TO: `### Requirement: 场景引用按名持久化并由选用它的管线解析`

- FROM: `### Requirement: 场景必须每帧翻译为渲染图并提交且有像素证据`
- TO: `### Requirement: 3D 示例按帧提交网格绘制并提供像素证据`
