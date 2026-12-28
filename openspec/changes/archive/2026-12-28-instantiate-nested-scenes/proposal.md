## Why

在 `3D-08` 按 Godot 4 混合模型建立稳定资源身份（自有 `.scene`/`[GameAsset]` 文件头内嵌 `assetGuid` + 双写 `{ guid, path }` 引用）之后，关卡搭建中仍然缺少对象集合复用能力。按用户确认的 **Godot 统一场景集合模型**（与 `docs/ROADMAP.md` 中“场景本质上是可编辑可存盘的实体集合”定位一脉相承），我们不再另造一套平行的 `.prefab` 格式、编解码器或独立编辑舞台，而是让 **任意 `.scene` 资产天然既是可独立编辑的实体集合，又是可被其他 `.scene` 多次实例化与递归嵌套的复用模板**：
- 单个箱子（如 `Prefabs/WoodenCrate.scene`）、组合构件（如 `Prefabs/Room.scene`）与完整关卡（如 `Scenes/Sandbox.scene`）全部使用同一套 `Scene` + `SceneCodec` 数据结构；
- 双击任意 `.scene` 直接在既有 SceneView / Hierarchy / Inspector 中编辑；右键或点击「实例化到当前场景」即可多次实例化进目标场景，并天然支持多层嵌套组合与实例级字段覆盖。

## What Changes

- **统一 `.scene` 实例关联模型与 `SceneCodec` v5 持久化（`Scripting.Managed.Scene`）**：
  - `Entity` 新增可选 `SceneInstanceLink`（持久化于 `SceneCodec` v5 的 `"sceneInstance"` 字段），记录源 `.scene` 双写身份（`sourceSceneGuid` + `sourceScenePath`）、本次实例化分组 `instanceId`、源场景中对应实体的持久 `sourceEntityId`（直接复用源 `.scene` 的 `Entity.Id`，不造额外 `localId` 概念）与已覆盖字段键列表 `overrides`；
  - 不含任何 v5 扩展字段的旧场景保持按 v1–v4 原样读写，零破坏现有场景与测试；
  - **不新增 `.prefab` 扩展名、不新增第二套编解码器、不增加内置创建器冗余项**（沿用既有 `builtin.scene`）。
- **子场景实例化、通用内部引用重映射、递归嵌套与循环检测（`SceneInstancing`）**：
  - `SceneInstancing.ExtractSubScene(scene, rootEntityIds, name)`：从当前场景的一个或多个实体（自动收集通过内部引用挂载的子树实体）提取保存为独立可复用的 `.scene` 文件（保留内部引用关系），并可将原选中实体关联为该子场景实例；
  - `SceneInstancing.Instantiate(targetScene, sourceScene, sourceScenePath, rootOffset?, contentRoot?, index?)`：将源 `.scene` 多次实例化进目标场景：
    - 强制执行循环引用检测（`visitedGuids` / 路径栈拦截直接自嵌套 `A → A` 与间接成环 `A → B → A`）；
    - 为每个实例实体分配全新场景 UUID 与共享的 `instanceId`；
    - 通用遍历组件 JSON 字符串字段，凡值等于源场景中某实体 `Entity.Id` 的内部引用（如 `transform.parent` 的 `parentId`）自动重映射为本次实例化对应的新实体 UUID，外部引用保持不动（零组件名硬编码，2D/3D 通用）；
    - 若源 `.scene` 自身包含嵌套子场景实例，递归同步展开源模板后再实例化（带最大深度与环保护）；
    - 默认标记所有顶层根实体的 `transform.position` 为实例覆盖，防止模板同步把摆在不同位置的多个实例拉回原点。
  - `SceneInstancing.SyncScene(scene, contentRoot, index)`：按 `3D-08` 稳定身份（`sourceSceneGuid` 优先 + `sourceScenePath` 回退，源 `.scene` 改名或跨目录移动后不断链）递归同步所有子场景实例的**未覆盖字段**，严格保留每个实例已记录的 `overrides`；源 `.scene` 缺失或出现循环引用时保持现有实体完好并输出显式诊断；
  - 提供 `MarkOverride` / `RevertOverride` / `RevertAllOverrides` / `ApplyToSourceScene`（将实例覆盖回写到源 `.scene` 并同步同源实例）/ `UnpackInstance`（解除子场景关联转为独立实体）。
- **编辑器、协议镜像与资产浏览器集成**：
  - 按三处镜像顺序（`PROTOCOL.md` / `protocol.ts` / `EditorProtocol.cs`）为 `scene-asset-action` 纯加法新增动作 `instantiate-scene`（参数 `path`）；
  - 资产浏览器对任意 `.scene` 条目在右键菜单与详情面板同时提供「打开场景」（`open`）与「实例化到当前场景」（`instantiate-scene`）；
  - `EditorSceneDocument` / `ImGuiEditorShell` / Inspector 支持将选中实体「保存为子场景 (.scene)」、编辑子场景实例属性/Transform/组件时自动登记 `overrides`、展示源子场景路径/覆盖数/缺失或循环诊断，以及「同步源场景 / 应用到源场景 / 还原覆盖 / 解包」按钮；`Play.Busy` 期间严格只读保护，试玩副本绝不污染编辑文档与磁盘 `.scene`。

## Capabilities

### New Capabilities
- `scene-instancing`: 定义统一 `.scene` 实体集合模型的子场景实例化、通用内部实体引用重映射、多层递归嵌套与循环引用拦截、实例级 `overrides` 同步/回写/还原/解包、基于 `3D-08` 稳定身份的移动改名追踪与缺失优雅降级，以及编辑器资产浏览器/Inspector 与试玩隔离契约。

### Modified Capabilities
- `csharp-scene`: `SceneCodec` 扩展支持 v5 可选实体 `"sceneInstance"` 与场景/渲染稳定 GUID 字段，同时完整保留 v1–v4 旧场景读写语义与格式选择兼容。

## Impact

- **受影响代码**：`Scripting/Managed/Scene/`（新增 `SceneInstanceLink.cs`、`SceneInstancing.cs`，扩展 `Scene.cs`、`SceneCodec.cs`）、`Scripting/Managed/Editor/`（`PROTOCOL.md`、`EditorProtocol.cs`、`EditorSceneDocument.cs`、`ComponentInspector.cs`、`ImGuiEditorShell.cs`）、`EditorWeb/src/protocol.ts`、`EditorWeb/src/assets.ts`、`Test/GameInputTests/SceneInstancingTests.cs`、`Tools/check_editor_launcher.py`。
- **架构与封装**：**零 C++ 原生接口与绑定改动**，**零新增文件格式或第二套编解码器**，完全维度无关（2D/3D 通用），不耦合 `Packages/Math3D` 或 `Packages/Jolt`，试玩隔离与既有 12/12 编辑器 GPU 套件零回归。
