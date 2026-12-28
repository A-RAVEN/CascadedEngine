## Context

完成 `3D-08` 后，引擎拥有 Godot 4 混合资源身份（`.scene` / `[GameAsset]` 顶层 JSON 写 `"assetGuid"`、外部原生文件按需旁路 `.meta`、引用双写 `{ guid, path }`）。在 `3D-09` 设计评审中，用户进一步确认采用 **Godot 统一场景集合架构**：不区隔 `.scene` 与 `.prefab`，整个引擎只有一种实体集合数据结构（`Scene`）与一种文本格式（`.scene` / `SceneCodec`）。任意 `.scene` 既可以作为主关卡直接打开运行，也可以作为可复用物件或构件被任意其他 `.scene` 多次实例化和递归嵌套。

## Goals / Non-Goals

**Goals:**
- 零双轨格式：完全复用 `Scene`、`Entity`、`SceneCodec`（v1–v4 零改动兼容，v5 承载可选 `assetGuid` / 渲染 GUID / `sceneInstance`）与既有 `builtin.scene` 创建器。
- 支持任意 `.scene`（单实体或含父子层级的多实体子树）被多次实例化到目标场景，自动分配全新实体 UUID 并通用重映射内部实体引用（如 `transform.parent`）。
- 支持多层嵌套组合（`Level.scene` → `Room.scene` → `Crate.scene`），并在实例化与同步阶段强制拦截直接/间接循环引用（`A → A`、`A → B → A`）与超深嵌套。
- 场景中每个实例实体仍以完整有效 `Entity` 存储，外加轻量 `SceneInstanceLink`（双写 `sourceSceneGuid` + `sourceScenePath`、`instanceId`、`sourceEntityId`、`overrides`），既让现有渲染/物理/试玩管线零改动消费，又能精准同步模板更新、保留实例独立覆盖、支持回写/还原/解包与缺源优雅降级。
- 接入资产浏览器（对 `.scene` 增加「实例化到当前场景」）与 Inspector（提取子场景、同步/应用/还原/解包），通过双配置静默门禁与双后端真桌面 `--interactive` 门禁。

**Non-Goals:**
- 不引入 `.prefab` 扩展名、独立 `PrefabCodec` 或独立“Prefab 隔离舞台”（编辑模板直接双击打开对应的 `.scene` 即可）。
- 不向引擎核心硬编码任何 3D 组件名（如 `transform.parent`、`physics.body`）——内部实体引用重映射严格基于通用的组件 JSON 字符串值匹配。
- 不修改任何 C++ 原生接口与绑定产物。

## Decisions

### D1. 统一数据结构：有效 `Entity` + 可选 `SceneInstanceLink`
- `Entity` 新增可选属性 `public SceneInstanceLink SceneInstance;`（`Snapshot()` 深拷贝 `Overrides` 列表）。
- `SceneInstanceLink` 字段：
  - `SourceSceneGuid`（`string`，来自源 `.scene` 文件头的 `"assetGuid"`，移动/改名不断链）
  - `SourceScenePath`（`string`，可读内容根相对路径，Git Diff 一目了然且作回退路径）
  - `InstanceId`（`string`，小写 UUID-D，同一次实例化产生的一组实体共享同一 `InstanceId`）
  - `SourceEntityId`（`string`，直接等于源 `.scene` 中对应实体的 `Entity.Id`，零额外 `localId` 概念！）
  - `Overrides`（`List<string>`，按序数排序去重持久化）：
    - `"name"`
    - `"transform.position"` / `"transform.rotation"` / `"transform.scale"`
    - `"meshRenderer"`
    - `"camera"`
    - `"component:<typeId>"`（该扩展组件在实例中被修改或新增）
    - `"component-removed:<typeId>"`（实例显式移除了源模板中原本存在的组件）
- **为何直接保存完整有效 `Entity` 而不是稀疏 diff？**
  - 现有渲染管线（`Mesh3D`、`PhysicsSandbox3D`、`TwoPass2D`）、`JoltSceneWorld` 与试玩快照零改动即可直接消费场景中的全部实例实体；
  - 源 `.scene` 被误删时，关卡中的实体不会凭空消失，仍保持最后同步的有效状态并给出明确缺失诊断；
  - 同步（`SceneInstancing.SyncScene`）时逐字段比对 `Overrides` 集合，仅覆盖未标记的字段，语义简单透明且确定性 100%。

### D2. 通用内部实体引用重映射与多根偏移
- 实例化源 `.scene`（实体集 `E_src`）进入目标场景 `targetScene`：
  1. 构建 `Dictionary<string, string> srcToRuntime`：为每个源实体 `e` 分配新 UUID `newId = Guid.NewGuid().ToString("D")`；
  2. 对每个源实体的 `Components` 做纯 JSON 遍历：凡字符串字段值恰好命中 `srcToRuntime` 的键，替换为对应 `newId`；未命中的字符串（如资产路径、指向外部实体的 ID）原样保留；
  3. 识别源场景中的**顶层根实体**（即其组件中没有任何指向 `E_src` 内部其他实体的引用，或若全为互相独立实体则全部视为顶层根实体）：对顶层根实体施加可选 `rootOffset` 平移，并**默认将 `"transform.position"` 加入其 `Overrides`**，确保同一模板摆放在多处的实例不会在同步时被拉回源坐标；
  4. 所有新实体共享本次生成的 `instanceId`，且各自记录 `SourceEntityId = e.Id`。
- 反向在 `ExtractSubScene` / `ApplyToSourceScene` 时，构建 `runtimeToSrc` 映射将实例内部引用还原为源场景的 `SourceEntityId`。

### D3. 递归嵌套同步与循环引用防护
- 支持嵌套组合（如 `Level.scene` 引用 `Room.scene`，`Room.scene` 引用 `Crate.scene`）：
  - `SceneInstancing.LoadAndSync(scenePath, contentRoot, index, visitedGuids, depth)` 使用 `HashSet<string> visitedGuids`（同时追踪规范化相对路径，兼容尚未分配 GUID 的旧场景）与 `MaxNestingDepth = 16`：
    - 若目标场景的 GUID 或路径已在当前递归栈中 → **立即拦截循环引用**，在实例化时抛 `InvalidOperationException` 点名环路（如 `A.scene -> B.scene -> A.scene`），在加载同步时记入 `CycleDiagnostics` 并保留当前实体不死循环；
    - 正常嵌套时，先递归同步子源场景得到最新有效模板，再向父场景实例的未覆盖字段传播更新；
  - 同一源 `.scene` 被多次修改后同步具有幂等性：连续执行两次 `SyncScene` 结果逐字段一致。

### D4. `SceneCodec` v5 最小版本写出契约
- `SceneCodec.FormatVersion = 5`：
  - 若场景无 `AssetGuid`、无 `MeshGuid`/`ShaderGuid`、无任何实体携带 `SceneInstance`，严格保持既有 v1 / v2 / v3 / v4 版本写出规则（既有 `ComponentPersistenceTests` 与所有历史单测 100% 零变动）；
  - 任一 v5 扩展存在时写 `formatVersion = 5`；
  - 读取器兼容 v1–v5，且严格拒绝 v1–v4 出现 v5 字段或 v5 中非法 `sceneInstance`（如缺 `sourceScenePath`、`instanceId`、`sourceEntityId` 或空字符串）。

### D5. 编辑器、资产浏览器与协议纯加法
- 三处协议镜像（`PROTOCOL.md` → `protocol.ts` → `EditorProtocol.cs`）：
  - `scene-asset-action` 纯加法新增 `action: "instantiate-scene"`（参数 `path`，仍为 12 条命令、12 条错误码、协议版本 1）；
  - `EditorSceneDocument.Apply` 响应 `instantiate-scene`：校验当前已打开场景、禁止自嵌套、调用 `SceneInstancing.Instantiate`、选中新实例化根实体并标 `dirty = true`。
- 资产浏览器（`EditorWeb/src/assets.ts`）：
  - `.scene` 右键菜单与详情区同时提供「打开场景」与「实例化到当前场景」（双击仍保留打开场景，零破坏既有测试）。
- ImGui 编辑器（`EditorSceneDocument` / `ComponentInspector` / `ImGuiEditorShell`）：
  - 选中普通实体时提供「保存为子场景…」按钮（写出至 `Prefabs/<Name>.scene` 或自定义路径，自动生成 `assetGuid`）；
  - 选中子场景实例时，Inspector 显示来源路径、覆盖字段计数、缺源/环路告警，以及「同步源场景 / 应用到源场景 / 还原覆盖 / 解包」按钮；
  - 在 Inspector 改名/改 Transform/改组件或在 SceneView Gizmo 提交变换时，自动调用 `SceneInstancing.MarkOverride` 记录对应覆盖键；
  - `Play.Busy` 期间所有写操作严格拦截，试玩运行完全隔离在 `Instance.Snapshot()` 副本中。

## Risks / Trade-offs

- **[Risk] 统一用 `.scene` 后，用户可能误把当前正在编辑的 `Sandbox.scene` 实例化进它自己** → **Mitigation**：在 `EditorSceneDocument.Apply` 与 `SceneInstancing.Instantiate` 两层同时比对当前文档路径/GUID 与递归引用链，自嵌套与间接成环一律显式报错拒绝。
- **[Risk] 多实体子场景被拖拽/编辑其中一个子实体后，点击「应用到源场景」需正确映射所有内部引用** → **Mitigation**：`ApplyToSourceScene` 按 `InstanceId` 聚合同一组全部实例实体，按 `SourceEntityId` 对齐源模板实体并反向重映射内部引用后写回源 `.scene`，同时对当前场景中其他同源 `InstanceId` 触发增量同步（不破坏它们的各自覆盖）。
- **[Risk] 既有场景打开后若用户刚在别处改了某个被引用子 `.scene`，切回主场景时需要能方便刷新** → **Mitigation**：打开场景时自动执行一次非破坏性 `SyncScene`（仅当存在 `SceneInstance` 实体且源模板变更时更新未覆盖字段并记日志），同时在 Inspector 提供显式「同步源场景」按钮。
