# scene-instancing Specification

## Purpose

定义引擎的统一 `.scene` 实体集合复用模型（不区隔 Scene 与 Prefab，零 `.prefab` 双轨格式）：支持任意 `.scene` 多次实例化与通用内部实体引用重映射、多层递归嵌套与循环引用强拦截、`SceneInstanceLink` 实例级覆盖同步/提取/回写/还原/解包、依托 `3D-08` 稳定身份追踪移动改名与缺源优雅降级，以及编辑器资产浏览器/Inspector 与试玩隔离契约。

## Requirements

### Requirement: 统一 `.scene` 子场景实例化与通用内部引用重映射

引擎 MUST 采用统一的 `.scene` 实体集合数据结构承载顶层关卡与可复用物件/构件模板（不另设独立 `.prefab` 文件格式）。`SceneInstancing.Instantiate` MUST 支持将任意 `.scene`（单实体或含父子层级的多实体子树）多次实例化进目标场景：每次实例化 MUST 为每个实体分配全新场景 `Entity.Id` 与共享的 `InstanceId`，自动将组件字符串字段中所有等于源场景实体 `Entity.Id` 的内部引用重映射为本次实例化对应的新 `Entity.Id`（不硬编码特定组件名，2D/3D 通用），保留指向源场景外部实体的引用不变，并默认将顶层根实体的 `transform.position` 标记为实例覆盖。

#### Scenario: 同一多实体子 `.scene` 实例化两次且内部引用彼此隔离

- **WHEN** 将包含父实体 `CrateRoot` 与子实体 `CrateLid`（通过 `transform.parent` 引用父实体 UUID）的 `Prefabs/Crate.scene` 实例化两次进入 `Level.scene`，分别放置在 `(0,0,0)` 与 `(5,0,0)`
- **THEN** 两次实例化产出的 4 个实体 MUST 拥有互不相同的场景 `Entity.Id` 与两组独立的 `InstanceId`；实例 A 的 `CrateLid` 父引用 MUST 指向实例 A 的 `CrateRoot`，实例 B 的 `CrateLid` 父引用 MUST 指向实例 B 的 `CrateRoot`，互不串台且各自保留独立摆放位置

### Requirement: 多层递归嵌套与循环引用强拦截

统一 `.scene` 模型 MUST 支持多层子场景嵌套（如 `Level.scene` 实例化 `Room.scene`，`Room.scene` 实例化 `Crate.scene`），并在实例化与同步阶段通过访问栈（GUID + 路径）与最大深度上限严格检测循环引用。直接自嵌套（`A.scene → A.scene`）与间接成环（`A.scene → B.scene → A.scene`）MUST 被明确拒绝并点名环路，绝不发生无限递归或栈溢出。

#### Scenario: 三层嵌套正常展开与循环引用显式拒绝

- **WHEN** `Crate.scene` 被实例化进 `Room.scene`、`Room.scene` 再被实例化进 `Level.scene`，修改 `Crate.scene` 后同步 `Level.scene`；另构造 `CycleA.scene` 引用 `CycleB.scene` 且尝试将 `CycleA.scene` 实例化进 `CycleB.scene`
- **THEN** 三层嵌套同步 MUST 将 `Crate.scene` 的未覆盖变更传播至 `Level.scene` 中的对应实例；循环引用实例化 MUST 抛出显式错误并点名环路，目标场景保持原状不被破坏

### Requirement: 实例级覆盖保留、源场景移动追踪、回写、还原、解包与缺失保护

场景实体 MUST 通过可选 `SceneInstanceLink` 记录双写源身份（`SourceSceneGuid` + `SourceScenePath`）、`InstanceId`、`SourceEntityId` 与 `Overrides` 覆盖键集合。修改源 `.scene` 后调用 `SceneInstancing.SyncScene` MUST 仅更新实例的未覆盖字段并严格保留各实例的 `Overrides`；依托 `3D-08` 稳定身份，源 `.scene` 重命名或跨目录移动后场景实例仍可正确解析并同步。MUST 支持 `ExtractSubScene`（提取实体/子树为独立 `.scene`）、`ApplyToSourceScene`（回写覆盖并同步其他同源实例）、`RevertOverride` / `RevertAllOverrides`（恢复源模板值）与 `UnpackInstance`（转为独立普通实体）。源 `.scene` 缺失时 MUST 完好保留场景内现有实体并输出显式缺失诊断。

#### Scenario: 修改源 `.scene` 同步未覆盖字段并保留实例覆盖（含移动改名后）

- **WHEN** `Level.scene` 中有两个来自 `Prefabs/Crate.scene` 的实例 A 与 B，修改实例 A 的 `Transform.Scale` 作为实例覆盖，随后将 `Prefabs/Crate.scene` 移动并重命名为 `Templates/Box.scene` 并修改其 `MeshRenderer.Color` 后执行同步
- **THEN** 实例 A 与 B 的 `MeshRenderer.Color` MUST 同步更新为新颜色，实例 A 的 `Transform.Scale`（及 A/B 各自位置）MUST 保持不变；对 A 执行 `RevertAllOverrides` 后非位置覆盖字段恢复为模板值；对 B 执行 `UnpackInstance` 后 B 成为普通实体不再随模板变化

#### Scenario: 源子场景缺失时优雅降级不丢实体

- **WHEN** 删除场景中实例所引用的子 `.scene` 文件后重新加载场景并执行同步
- **THEN** 场景中原有实体、变换与组件数据 MUST 保持完好可渲染/可试玩，同步结果 MUST 返回点名缺失 `sourceSceneGuid` 与 `sourceScenePath` 的显式诊断且不崩溃

### Requirement: 编辑器子场景实例化、提取与试玩隔离

编辑器 MUST 通过三处镜像纯加法扩展 `scene-asset-action` 支持 `instantiate-scene` 动作：资产浏览器对任意 `.scene` 同时支持「打开场景」（双击/按钮）与「实例化到当前场景」（右键/详情按钮）；Hierarchy/Inspector 支持将选中实体保存为子场景（`.scene`），编辑实例属性/Transform/组件时自动登记 `Overrides`，并展示源路径、覆盖数、缺失/循环诊断与「同步 / 应用到源场景 / 还原覆盖 / 解包」操作。试玩期间（`Play.Busy`）所有写操作 MUST 被拒绝，试玩副本修改绝不污染编辑文档与磁盘 `.scene`。

#### Scenario: 编辑器中将子场景实例化进当前关卡并验证试玩隔离

- **WHEN** 在编辑器打开 `Scenes/Sandbox.scene`，经 `scene-asset-action: instantiate-scene` 将一个测试子 `.scene` 实例化进当前关卡，随后进入试玩再停止试玩
- **THEN** 实例化后场景实体数增加且根实体自动选中并带 `SceneInstanceLink`；试玩期间 `instantiate-scene` 与源子场景写操作被拒绝；停止试玩后编辑文档与磁盘 `.scene` 文件保持原状未受污染
