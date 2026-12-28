# csharp-scene Specification

## Purpose
C# 场景数据模型（持久 uuid 身份 + Transform/MeshRenderer 最小成分）、带版本 JSON 序列化保存加载与显式失败通道、资源按名持久化注册渲染期校验、脚本生命周期钩子、每帧场景→图翻译与像素证据。
## Requirements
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

### Requirement: 场景必须能保存为带版本 JSON 并加载还原

场景 MUST 能经 `SceneCodec.Save(Scene, path)` 保存为带 `formatVersion` 的 JSON 文件、经 `SceneCodec.Load(path)` 加载还原。无扩展组件且无稳定身份/子场景实例扩展字段时：含 Camera 写 3，无 Camera 时纯内联写 1、含网格引用写 2；至少一项扩展组件存在且无稳定身份/子场景实例扩展字段时写 4；包含场景顶层 `assetGuid`、渲染稳定引用（`meshGuid`/`shaderGuid`）或实体 `sceneInstance` 时写 5；五个版本（v1–v5）均可读。外层及既有字段 MUST 沿用 System.Text.Json 手写读写，扩展组件的类型化读写 MUST 使用生成的 C# 组件描述，MUST NOT 依赖跨 ABI 记录编解码或反射序列化。往返 MUST 保留实体 id、名称、Transform 各分量、MeshRenderer 各字段、Camera 各参数、扩展组件身份/版本/数据以及可选 `assetGuid` 与 `sceneInstance` 覆盖清单。

#### Scenario: 保存加载往返逐字段相等
- **WHEN** 建一个含两实体（各带 Transform 与 MeshRenderer）的场景，Save 到文件，再 Load 回来
- **THEN** 加载场景的名称、实体数、每个实体的 id/名称/Transform 三分量/MeshRenderer 各字段 MUST 与保存前逐字段相等

#### Scenario: 改字段再保存文件必不同
- **WHEN** 保存场景后修改某实体 Transform.Position 的一个分量再保存到另一文件
- **THEN** 两份文件字节 MUST 不同（证明字段真写进了文件，非空对象）

#### Scenario: 新旧几何来源混合往返
- **WHEN** 保存无 Camera 且同时含内联三角形和网格引用的场景并重新加载
- **THEN** 文件 MUST 为 v2，引用实体的 meshRenderer MUST 只用 `meshPath` 记录其几何来源，内联实体仍用 `vertices`，实体 UUID、变换、颜色、着色器和各自几何来源均逐字段还原

#### Scenario: 拒绝歧义或非法资源键
- **WHEN** v2 的非空 meshRenderer 同时提供两种几何字段、两种都缺，或 meshPath 为空白、非字符串、绝对路径或向上越出资源根
- **THEN** Load MUST 抛 SceneFormatException 并定位有问题的实体或字段；保存等价的非法内存状态 MUST 在覆盖目标文件前失败

#### Scenario: 历史 v1 文件仍可使用
- **WHEN** 读取改动前写出的 v1 内联场景，再保存并渲染
- **THEN** 纯内联场景 MUST 仍写成 v1，内联顶点、实体身份和既有像素结果均保持一致

#### Scenario: v3 镜头校验与场景资源往返
- **WHEN** 场景包含 Camera 以及引用网格，通过文件入口与 SceneAsset 按键保存和重开
- **THEN** v3 MUST 保留实体 UUID、网格键及 camera 对象的 verticalFovDegrees、nearClip、farClip。观察矩阵、视口比例和编辑器导航状态 MUST 留在运行态

#### Scenario: 拒绝非法镜头
- **WHEN** v3 相机缺少必需数值字段、数值非有限、视场角超出开区间 (0,180)，或不满足 0 < nearClip < farClip
- **THEN** 读取 MUST 报出实体及字段；保存等价非法状态 MUST 在覆盖文件或替换注册快照前失败，旧版本仍可打开

#### Scenario: 扩展记录控制格式选择
- **WHEN** 给含相机和引用网格的实体添加组件，按文件和资产路径分别保存并重开，再移除最后一项扩展并保存
- **THEN** 两次重开均从 v4 恢复完整实体与组件数据，移除后写出 v3，原有网格和镜头保持不变

#### Scenario: 拒绝不合法的扩展结构
- **WHEN** v4 的实体缺少 components 数组、同实体重复 type、type 为空白、version 非正整数或 data 非对象，或旧版文件携带扩展数组
- **THEN** 读取 MUST 报 SceneFormatException，定位实体与字段，不能返回半个场景；写入同类非法状态须保留原文件及已登记快照

#### Scenario: v5 子场景实例与稳定身份往返且 v1–v4 完全兼容
- **WHEN** 保存包含 `sceneInstance`（含 `sourceSceneGuid`、`sourceScenePath`、`instanceId`、`sourceEntityId`、`overrides`）的场景再加载，以及保存不含任何 v5 扩展字段的旧场景
- **THEN** 含 `sceneInstance` 的场景 MUST 写出 `formatVersion=5` 并逐字段无损还原；不含 v5 扩展字段的场景 MUST 仍按原规则写出 v1–v4，所有历史 v1–v4 文件读取行为零破坏；v5 非法 `sceneInstance` 结构（缺必填字段或空 ID）MUST 抛 `SceneFormatException`

### Requirement: 场景加载失败必须显式报错不静默
`SceneCodec.Load` 遇 JSON 解析失败/文件截断、`formatVersion` 缺失或不支持、必填字段缺失、字段类型错，MUST 抛带具体问题名的 `SceneFormatException` 且 MUST NOT 返回部分场景；`Save` 遇 IO 失败 MUST 抛带路径名的错误。MUST NOT 静默补默认值、MUST NOT 静默返回半个场景。**Load 只做格式/结构校验，不查资源存在性**（Load 无后端入口；资源存在性在注册/渲染期校验，见下条）。

#### Scenario: 截断文件报错不返回半场景
- **WHEN** 把一个合法场景文件截断成不完整 JSON 后 Load
- **THEN** MUST 抛 SceneFormatException（消息点名解析失败），MUST NOT 返回任何场景对象

#### Scenario: 未知格式版本报错
- **WHEN** Load 一个 formatVersion=999 的文件
- **THEN** MUST 抛 SceneFormatException 点名版本不支持，MUST NOT 当成当前版本解析

#### Scenario: 必填字段缺失报错
- **WHEN** Load 一个实体缺 id 或缺 transform 的文件
- **THEN** MUST 抛 SceneFormatException 点名缺失字段，MUST NOT 静默补默认值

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

### Requirement: 自定义组件按实体访问并随快照隔离

工程 MUST 能通过匹配脚本版本的生成描述，按实体添加、读取、更新和移除组件值。每个 UUID 对同一类型最多持有一个值。读取得到副本，失败的变更 MUST 保留原状态。

#### Scenario: 同类型多实例与试玩

- **WHEN** 两个实体各含同一组件，从同一 SceneAsset 建两个实例，再以一份未保存编辑启动试玩并改写试玩值
- **THEN** 试玩初值含未保存修改，停止后编辑值、另一实体、另一实例及资产快照均不受试玩写入影响

#### Scenario: 无效写入

- **WHEN** 对已有类型重复添加或提交含非法向量的副本
- **THEN** 操作失败，原值与序列化结果保持不变

### Requirement: 缺少组件代码时保护场景内容

场景 MUST 能在没有匹配描述时保存组件 ID、版本与原始 JSON 值并报告不可用。匹配描述存在时 MUST 在绑定文档和接受修改前验证载荷。文档与资产不得持有退休脚本的类型或委托。

#### Scenario: 缺包打开与恢复

- **WHEN** 无对应包或版本不符时打开 v4，修改另一个字段并保存，恢复匹配版本
- **THEN** 未识别记录的嵌套值、数组元素顺序和身份保留，恢复后可读；已知类型的非法载荷不能替换当前文档

#### Scenario: 重载保持未保存内容

- **WHEN** 文档已修改，试玩中编译出不能读取原可用组件的候选，停止后重试兼容候选
- **THEN** 试玩期间旧版继续运行，失败时保留旧版、选择、脏状态和未保存值，兼容版本启用后可读且旧上下文能回收

### Requirement: 按普通错误语义证明失败场景没有提交

场景准备错误 MUST 在普通运行与启用探针时按相同生产机制报告，失败场景在提交前停止。验证须按真实提交身份区分场景与宿主清屏。

#### Scenario: 资源失败

- **WHEN** 已加载场景的网格缺失、类型错误、载荷损坏、索引越界，或着色器路径错误导致没有有效批次
- **THEN** 按原契约定位资源，网格错误含实体、路径和原因。两种运行模式错误行为一致，该失败场景无图提交，保留宿主清屏并单独记录

#### Scenario: 局部着色器失败

- **WHEN** 某实体的着色器条目缺失或参数不兼容，仍有可绘制批次
- **THEN** 必须定位受影响实体和着色器，保留其他有效批次的提交和预期像素

#### Scenario: 排除假通过

- **WHEN** 观测到场景已提交但成功帧计数未增长，缺少采集记录、帧和图身份不符或提交结果不明
- **THEN** 不得判作未提交，随后有效场景须能在相同观测路径识别成功提交并核对像素
