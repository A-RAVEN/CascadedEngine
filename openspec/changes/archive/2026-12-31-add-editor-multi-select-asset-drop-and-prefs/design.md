# Design: add-editor-multi-select-asset-drop-and-prefs (ED-10)

## Context

`ED-09` 已实现树形 Hierarchy、单实体 `O(k)` 增量 Undo/Redo、Inspector 内置组件编辑、有界 Console 与 `ViewportSnapSettings`；`EditorWeb` + `ReferenceDrag` 已具备经过安全加固（票据 + 回声 + 帧序列号防伪造）的 WebView-to-ImGui 拖拽手势通道。`ED-10` 在零破坏既有单选、零破坏既有 Inspector 字段拖放、最小 C++ 原语增量（+1 槽）的前提下，把这三块体验补成完整闭环。

## Goals / Non-Goals

### Goals
- 通过唯一新增的纯 Dear ImGui 原语 `IImGui::KeyModifiers()` 打通 `Ctrl+Click` 与 `Shift+Click` 真键鼠多选。
- 复用既有 `EmbeddedPress()` + `ReferenceDrag` 通道实现资产浏览器到 Hierarchy / SceneView 的安全跨面板拖放实例化（同时支持 `.scene`、`.obj` 与无源 `.mesh`）。
- 所有多选批量操作（删除、复制、改父、批量位移）均以单步 `O(k)` 增量事务接入 `UndoHistory`，且对环/剪切/非法状态保持全批原子性（all-or-nothing）。
- 实现 dirty-only、安全防链接、损坏自愈的 `<project>/.cascaded/editor_prefs.json` 偏好持久化，且静默只读打开示例工程零磁盘写入。

### Non-Goals
- 不引入跨场景多选剪贴板或 SceneView 框选（marquee box select，留后续独立迭代）。
- 不持久化 Dear ImGui 内部 `imgui.ini` 裸布局文本（窗口停靠仍由 C++ DockBuilder 默认布局与「重置默认布局」托管，偏好文件仅保存结构化面板显隐开关与用户可控参数）。
- 不新增 C++ 侧 WebView 原生 OLE/Win32 拖拽桥，继续沿用已验证的 `EmbeddedPress` + WebSocket 票据机制。

## Decisions

### D1. 唯一纯 ImGui 新增原语：`IImGui::KeyModifiers()`
在 `IMGUIContext/header/IMGUIContext/IImGui.h` 新增常量与方法：
```cpp
inline constexpr uint32_t kKeyModNone  = 0u;
inline constexpr uint32_t kKeyModCtrl  = 1u << 0;
inline constexpr uint32_t kKeyModShift = 1u << 1;
inline constexpr uint32_t kKeyModAlt   = 1u << 2;
```
`virtual uint32_t KeyModifiers() = 0;` —— 在 `IMGUIContext/header/IMGUIContext/IImGui.h` 声明纯虚接口，并在 `IMGUIContext/header/IMGUIContext/ImGuiBinding.h`（具体实现类）中声明并实现 `uint32_t KeyModifiers() override;`（读取 `ImGui::GetIO().KeyCtrl / KeyShift / KeyAlt` 拼位掩码返回，零状态、零编辑器业务耦合）。经 `python build.py --config Debug --update-methods` 仅向 `binding-methods.lock` 追加 1 槽（603 → 604），随后正常双配置构建由 `check_bindings.py` 校验确认 `interface-ids.lock` 与其他 52 接口零变动。

### D2. 跨面板资产拖放路由（`EditorWeb` → `Inspector` / `Hierarchy` / `SceneView`，Codex M4/M5 修订）
现有生产协议为 `asset-authoring`（`action: "drag"`）；此前 `ReferenceFields.Begin` 在 Inspector 内独占消费 `ui.EmbeddedPress()` 且将手势绑定在单一 `contentRoot` 上（双目录工程拖 `CAResources/*.obj` 时与 `CAAssets` 场景根不相等会拒票），且 Inspector 隐藏时直接重置手势。
- **架构整理**：
  - 将每帧 `EmbeddedPress()` 推进收敛到 `ImGuiEditorShell` 帧顶单一 `AssetDropSession`（复用 `ReferenceDrag` 票据/回声防重放与断连撤销不变量），以当前工程身份 + 文档代次维持手势有效性，并在票据中保留被拖资产的实际所属目录（兼容分根工程 `CAResources/*.obj` 与 `CAAssets/*.scene`/`.mesh`）；Inspector 隐藏时仅停止字段消费，绝不取消整个跨面板手势；
  - 每帧释放时产出一次可选 `ReleasedAssetDrop(string AssetRoot, string Path)`；
  - `ReferenceFields` 优先消费该帧 `ReleasedAssetDrop`（若某字段处于 `ItemHovered()` 则按既有字段根校验并消耗置空，保持既有 Inspector 字段拖放行为 100% 不变）；
  - 若 Inspector 未消费且存在有效未消耗 `ReleasedAssetDrop`：
    1. **Hierarchy 实体行悬停**：调用 `EditorSceneDocument.DropAssetFromBrowser(drop.AssetRoot, drop.Path, targetParentId: hoveredEntity.Id)`；
    2. **Hierarchy 窗口内容区/根投放区悬停**：调用 `DropAssetFromBrowser(drop.AssetRoot, drop.Path, targetParentId: null)`；
    3. **SceneView 视口悬停（`(sceneViewRect.navFlags & kSceneViewNavHovered) != 0`）**：调用 `DropAssetFromBrowser(drop.AssetRoot, drop.Path, targetParentId: null)`；
  - **资产类型分派与安全守卫**：
    - `.scene`：走 `SceneInstancing.Instantiate`（带既有自引用/循环引用守卫）；若指定合法 `targetParentId`，MUST 复用 `ReparentEntity` 既有父组件写入与 `SceneInstanceOverrides` 覆盖标记语义，在生成 `EntityLifecycleOp` 最终实体快照之前完成挂接与覆盖登记（防止保存重开经 `SceneInstancing.SyncScene` 被剥离父关系！），并使全部新增实体与挂接属于同一条 `UndoHistory` 事务；
    - `.mesh`（含无源只读产物）或 `.obj`：按既有 `scene-asset-action` 路径/目录选择规则走与 `EditorSceneDocument.Apply(..., "add-mesh", ...)` 同源逻辑（验证 CAMH、填充 `MeshGuid`、支持挂载到 `targetParentId`），单步 `UndoHistory` 事务入栈；
    - 其他后缀（如 `.png`、`.cs`、`.wav`）投放到 Hierarchy/SceneView 时输出非致命 Console 提示「不支持直接拖放实例化该资产类型」，不修改场景；
    - Play 期、待确认切场景期、无打开场景或路径越界/缺失时安全拒绝，零状态污染。
  - **`EditorWeb/src/assets.ts`**：对可拖拽文件项（含 `.scene`、`.mesh`/`mesh-artifact`、`.obj` 以及既有可拖放引用资产）确保按住拖拽时按既有 `asset-authoring` `action: "drag"` 握手向后端登记与确认。

### D3. Hierarchy 多选状态机与全批原子 `O(k)` 撤销
- **数据结构**（`EditorSceneDocument`）：
  - `private readonly List<string> selectedOrder = new();` + `private readonly HashSet<string> selectedSet = new(StringComparer.Ordinal);`
  - `private string selection;`（主选 `PrimarySelection`，始终为 `selectedOrder` 末项或 `null`；对外既有 `Selection` 属性零变更）
  - `private string selectionAnchor;`（`Shift+Click` 范围连选锚点）
  - 对外暴露 `IReadOnlyList<string> SelectedIds` 与 `bool IsSelected(string entityId)`。
- **点击语义**：
  - **普通点击**：清空 `selectedSet/selectedOrder`，仅选 `clicked`，`selection = selectionAnchor = clicked`；
  - **`Ctrl+Click`**：若已在选集则移除（若移除的是 `selection`，则主选回退为剩余选集末项或 `null`），否则加入并置为 `selection`；更新 `selectionAnchor = clicked`；
  - **`Shift+Click`**：基于当帧 `ComputeHierarchyDisplayRows()` 的可见顺序查找 `selectionAnchor` 与 `clicked` 索引区间 `[min, max]`，替换为该连续区间（若锚点不在当前可见行中则退化为单选 `clicked`），`selection = clicked`（保持 `selectionAnchor` 不变以便连续 Shift 调整范围！）。
  - 任何 Undo/Redo、关闭/新建/打开场景后自动修剪 `selectedSet` 中已不存在的实体 ID，确保无悬空选集。
- **顶层去重辅助 `GetTopLevelSelectedRoots(SceneModel, IReadOnlyCollection<string>)`**：
  - 通过 `SceneParentLinks.BuildHierarchySnapshot` 剔除“祖先也在选集中”的后代实体，确保批量复制与批量改父不会把同一棵子树重复克隆或破坏内部父子关系。
- **四项单步 `O(k)` 批量事务**：
  1. **批量删除（`DeleteSelectedEntities()`）**：收集所有待删实体（先校验存在），先清理所有未被删除子实体的悬空 `transform.parent`，再按源索引降序删除目标实体，全部 `ComponentDeltaOp` + `EntityLifecycleOp` 打包进**一条** `UndoHistory` 事务；单次 `Undo` 精确还原所有实体、原始顺序与全部子父引用！
  2. **批量复制（`DuplicateSelectedEntities()`）**：对 `GetTopLevelSelectedRoots` 及其选中闭包克隆并分配新 UUID、重映射组内父引用（保持克隆后子父结构完整），单条事务入栈并把选集切换为新克隆实体集合。
  3. **批量改父（`ReparentEntities(IReadOnlyList<string> ids, string targetParentId, bool keepWorldTransform)`）**：
     - 拖拽 Hierarchy 中任一已选中实体时，若 `selectedSet.Count > 1` 且被拖实体在 `selectedSet` 中，自动按 `GetTopLevelSelectedRoots` 触发整批改父（拖未选中实体则按单实体改父）；
     - **两阶段全批原子校验**：阶段 1 在不修改任何实体的前提下逐项检查目标合法性、环检测（含目标自身在选集或为任一选中项后代）及 `keepWorldTransform=true` 时的 TRS 剪切残差，预计算每个实体的 `(beforePos/Rot/Scl, afterPos/Rot/Scl, beforeParent, afterParent)`；任一失败则整批中止、实体/历史/覆盖/`Dirty` 零变化并报告明确错误；阶段 2 全部通过后一次性提交为单条含 `k` 个 `ReparentDeltaOp` 的事务。
  4. **多选 Inspector 与批量位移增量**：当 `selectedSet.Count > 1` 时，Inspector 显示 `"已选中 N 个实体"`、批量位移增量输入（`ΔX / ΔY / ΔZ` 点击「应用偏移」一次性生成含 `k` 个 `TransformDeltaOp` 的单步事务）以及「批量复制」「批量删除」「移至根级」按钮（Play 期只读禁用）。

### D4. 编辑器偏好持久化（`<project>/.cascaded/editor_prefs.json`）
- **新增 `Scripting/Managed/Editor/EditorPreferences.cs`**：
  ```json
  {
    "schemaVersion": 1,
    "snapEnabled": false,
    "snapPresetIndex": 1,
    "sceneCameraSpeed": 1.0,
    "consoleShowInfo": true,
    "consoleShowWarn": true,
    "consoleShowError": true,
    "consoleCollapse": true,
    "consoleFilter": "",
    "keepWorldOnReparent": true,
    "showSceneView": true,
    "showGameView": true,
    "showHierarchy": true,
    "showInspector": true,
    "showAssetBrowser": true,
    "showConsole": true
  }
  ```
- **安全与生命周期**：
  - 仅在有效工程根的 `<project>/.cascaded/editor_prefs.json` 读写，复用 `AssetArtifactPaths.HasReparsePointInPath` 拒绝符号链接/Junction，严禁落入 `CAResources/`、`CAAssets/` 或 Engine SDK；
  - `CASCADED_EDITOR_NO_PREFS=1` 时跳过加载与保存（供静默/洁净回归隔离）；
  - **Dirty-Only 写盘**：启动时加载（若文件不存在直接用默认值且 `dirty = false`），仅当用户实际修改任意受管偏好项时置 `dirty = true`，采用 500ms 防抖原子写盘并在编辑器正常关闭时刷盘；只读打开工程或无头运行零写入；
  - 损坏 JSON、未知 `schemaVersion`、越界数值（如 `sceneCameraSpeed = NaN` 或 `999`、`snapPresetIndex = -1`）均安全裁剪或回退默认值并记录单条非致命 Console 警告，绝不阻断启动；
  - `sceneCameraSpeed`（范围 `[0.25, 20.0]`，默认 `1.0`）在工具栏提供步进/滑条调节，经托管侧 `ViewportNavigation`（`Scripting/Managed/ProjectRendering.cs`）传递至 `Packages/Math3D/SceneViewCamera3D.cs`，乘入**最终平移速度**（不在归一化输入轴上放大，避免 `>1.0` 速度被钳制失效），仅对 `ViewportPurpose.Preview` 生效，绝不影响 `Game` 视口玩法速度！

## Risks / Trade-offs

- **绑定方法锁 +1 槽影响**：`IImGui::KeyModifiers()` 会使 `binding-methods.lock` 从 603 槽增至 604 槽。
  - **缓解**：严格走 `python build.py --config Debug --update-methods` 与双配置普通构建，全量验证 `check_bindings.py` 0 错、`interface-ids.lock` 0 改动、其余 52 个接口 0 变化。
- **拖拽焦点与既有 Inspector `ReferenceFields` 冲突风险**：
  - **缓解**：`ReferenceFields` 享有高优先级命中消费（先检测字段 `ItemHovered()`，命中即消费 `ReleasedAssetDrop`），Hierarchy/SceneView 仅消费未被字段吸收的释放事件；保留并全量复跑既有 `ReferenceTests` 与 `TestEditorImGuiShell`。
- **偏好持久化干扰无头与交互回归确定性风险**：
  - **缓解**：采用 dirty-only 写盘 + `CASCADED_EDITOR_NO_PREFS=1` 隔离，确保 `check_editor_launcher.py` 纯净静默门禁在 `Samples/` 上零写入，并在 `--interactive` 回归入口透传 `CASCADED_EDITOR_NO_PREFS=1` 保证每轮初始吸附态干净。

## 面向测试用例编程专项审查（AGENTS.md）
- **零硬编码**：不按实体名称或固定屏幕坐标实现多选或投放逻辑，所有位置/行序均基于通用 `ComputeHierarchyDisplayRows()` 与真实 ImGui 悬停状态。
- **防测试过拟合**：显式覆盖分根工程 `CAResources/*.obj` 跨面板拖放票据校验，不局限于单根 `.scene`/`.mesh`。
- **防应试式与规格投机**：同时通过真实票据握手测试跨面板拖放，并验证子场景拖放挂父后保存重开经 `SceneInstancing.SyncScene` 仍完整保留父关系。
