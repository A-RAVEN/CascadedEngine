## MODIFIED Requirements

### Requirement: 场景必须能保存为带版本 JSON 并加载还原

场景 MUST 能经 `SceneCodec.Save(Scene, path)` 保存为带 `formatVersion` 的 JSON 文件、经 `SceneCodec.Load(path)` 加载还原。无扩展组件时含 Camera 写 3，无 Camera 时纯内联写 1、含网格引用写 2。至少一项扩展组件存在时写 4，四个版本均可读。外层及既有字段 MUST 沿用 System.Text.Json 手写读写，扩展组件的类型化读写 MUST 使用生成的 C# 组件描述，MUST NOT 依赖跨 ABI 记录编解码或反射序列化。往返 MUST 保留实体 id、名称、Transform 各分量、MeshRenderer 各字段、Camera 各参数和扩展组件身份、版本及数据。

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

## ADDED Requirements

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
