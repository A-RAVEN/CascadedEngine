## Context

在 `ED-07`（大场景增量 Undo/Redo 与 Hierarchy 实体增删）、`SCRIPT-01`（实体行为脚本）与 `ED-08`（资产浏览器缩略图）落地后，编辑器底层数据模型与撤销框架已稳固，但在纯可视化关卡搭建与调试时存在五处明确缺口：
1. **Hierarchy 为平铺列表且 `transform.parent` 键名与写入入口分裂**：`Samples/PhysicsSandbox3D`（`Sandbox.scene` 已有 `PillarBase → PillarCap`）、`Samples/Mesh3D` 与 `Packages/Jolt` 注册并读取 `"ParentId"`，而 `EditorSceneDocument` 的删除清理与 `SnapshotSubtreeForUndo` 仅识别 `"parentEntityId"`，`SceneInstancingTests` 存在 `"parentId"`；同时通用 `ComponentInspector` 仍允许直接文本修改 `transform.parent` 绕过环检测。
2. **子场景提取与跨实例改父存在事务盲区**：`SceneInstancing.ExtractSubScene()` 递归扫描全部组件与脚本字段的引用闭包，而编辑器快照仅扫 `transform.parent` 且先改实体再写盘；`ApplyToSourceScene()` 对跨实例父引用的运行时 UUID 未作可移植性拦截。
3. **Inspector 缺少 `Camera` / `MeshRenderer` 可视化编辑**：实体内置字段需手改 `.scene` JSON，且 `MeshRenderer` 的 `Vertices`/`MeshPath` 互斥、`MeshGuid`/`ShaderGuid` 同步及项目默认着色器策略未在 Inspector 层打通。
4. **Console 仅展示静态状态串**：缺少统一结构化有界缓冲，多处错误（脚本编译、着色器状态、场景错误）未进入可过滤日志流。
5. **缺少维度无关的视口增量吸附契约**：编辑器工具栏与 `ViewportFrame` 未向 Preview 管线透传吸附配置。

## Goals / Non-Goals

**Goals:**
1. **严格接口封装与受控方法锁发号**：`IImGui` 仅追加 4 个纯 Dear ImGui 原语，通过 `--update-methods` 仅增 4 槽（`interface-ids.lock` 与其余 52 接口物理表零变动），零编辑器业务耦合。
2. **统一父子关系单一写入路由与严格 TRS 数学等价**：规范字段 `"ParentId"`，加载边界安全兼容单别名历史数据并拦截冲突；复用同一套 TRS 数学核（`SceneTransformMath`）并检验重构世界矩阵残差，拒绝不可精确表示的剪切；通用 `ComponentInspector` 对 `transform.parent` 走专用托管路由，杜绝绕过造环。
3. **子场景提取与跨实例回写安全闭环**：`SceneInstancing` 提供统一提取闭包计划与写盘前/失败回滚语义；`ApplyToSourceScene` 拦截实例外部父引用污染源模板并同步快照兄弟实例。
4. **零手改 JSON 的 `Camera` / `MeshRenderer` 编辑与纯数据增量撤销**：草稿校验先于提交、路径切换同步清理/重绑 GUID、连续编辑 `mergeKey` 合并单步、完整兼容 `SceneInstanceOverrides.Camera`/`MeshRenderer`。
5. **结构化有界 `Console` 与热路径预算安全**：512 条 × 2048 字符有界缓冲、版本号缓存过滤快照、零误分类 `"0 errors"`、满载绘制稳态标准输出 `< 256 B/帧`。
6. **维度无关增量吸附（Snap）闭环**：统一增量量化语义、`ViewportFrame.Snap` 仅透传 `Preview`（`Game` 恒禁用），并在 `PhysicsSandbox3D` 与 `Mesh3D` 完成真实消费闭环。
7. **全面向后兼容既有像素测试与字形门禁**：保留 `PhysicsSandbox3D`（含 `PillarBase → PillarCap`）前四行及既有 `TestEditorAgentControl`/`TestPhysicsSandbox3D`/`TestEditorImGuiShell`/`check_game_modules.py --component-inspector` 全部通过；新增中文与 UI 符号 100% 静态覆盖。

**Non-Goals:**
- 不新增 3D/2D 渲染或玩法运行时组件（PBR 材质、阴影、Sprite 等延后）。
- 不做多选批量编辑、场景树额外持久化顺序字段或提升 `.scene` 最高格式版本（`SceneCodec` 继续按实际字段选用 v1–v5）。

## Decisions

### D1：`IImGui` 4 个通用 Dear ImGui 原语、安全边界与 `--update-methods` 流程
- **方法签名**（追加于 `IMGUIContext/header/IMGUIContext/IImGui.h` 末尾）：
  - `virtual bool BeginDragDropTextSource(castl::string const& payloadType, castl::string const& payload, castl::string const& previewText) = 0;`
    - **参数守卫**：若 `payloadType.empty()`、`payloadType[0] == '_'`（避开 Dear ImGui 内部保留类型）或 `payloadType.size() > 31`（安全适配 Dear ImGui 32 字节类型缓冲含 NUL 终止），直接返回 `false`。
    - **安全转发**：调用 `ImGui::BeginDragDropSource(0)`（既有 `Selectable` 已带稳定 `##<entityId>` 控件 ID，无需 `SourceAllowNullID`）；若返回 `true`，空载荷传 `(nullptr, 0)` 而非 `(data(), 0)` 避免 Dear ImGui Debug 断言，再调 `ImGui::TextUnformatted(previewText.c_str())` 与 `ImGui::EndDragDropSource()`，**返回 `true` 表示拖放源处于活跃拖拽态**（而非 `SetDragDropPayload` 返回值）。
  - `virtual bool AcceptDragDropTextTarget(castl::string const& payloadType) = 0;`
    - **参数守卫**：同上拒绝空、`'_'` 开头或超 31 字节的 `payloadType`。
    - **投递生命周期**：`if (ImGui::BeginDragDropTarget())` 内部在调用 `ImGui::EndDragDropTarget()` **之前**，若 `ImGuiPayload const* p = ImGui::AcceptDragDropPayload(payloadType.c_str())` 非空，立即将 `p->Data`（`p->DataSize` 字节，空则清为空串）拷贝进 `m_AcceptedText`，随后结束目标并返回 `true`。托管侧收到 `true` 后**立即**把 `ui.AcceptedText()` 拷贝到局部变量，防止被后续 `InputText` 覆盖。
  - `virtual void Indent(float width) = 0;` / `virtual void Unindent(float width) = 0;`
    - **零宽守卫**：当 `width <= 0.0f` 或 `!std::isfinite(width)` 时直接 `return`（防止 Dear ImGui 把 `Indent(0)` 解释为默认缩进宽度导致 `Indent(0)`/`Unindent` 错配）；托管侧始终以 `try { ui.Indent(w); ... } finally { ui.Unindent(w); }` 成对调用。
- **方法锁发号**：修改 `IImGui.h` 后显式运行 `python build.py --config Debug --update-methods` 更新 `Tools/CodeGen/binding-methods.lock`（仅追加 4 个物理槽，核对 `interface-ids.lock` 与其余 52 接口物理槽零变化），再走双配置全量构建与 `check_bindings.py`。

### D2：统一 `transform.parent` 规范契约、历史兼容与单一写入路由
- **规范契约**（`Scripting/Managed/Scene/SceneParentLinks.cs`）：
  - 常量 `ComponentId = "transform.parent"`、`CanonicalField = "ParentId"`，历史兼容读别名仅限 `"parentId"`、`"parentEntityId"`（**绝不**按注册表字段顺序猜测首个字符串字段）。
  - `TryReadParentId(Entity entity, out string parentId, out string conflictDiagnostic)`：检查 `transform.parent` JSON 对象中三个键：
    - 若存在 ≥ 2 个别名且其非空 Trim 值互不相同，返回 `false` 并给出明确冲突诊断（禁止静默择一覆盖）；
    - 否则返回唯一非空规范化父 ID（无父返回 `""`）。
  - **加载期与严格编解码器兼容**：在 `SceneCodec.Decode` / `SceneAsset` 加载场景进入 `ValidateComponents()` 之前，若某实体持有 `transform.parent`（`version == 1`）且**仅含单一历史别名**（`"parentId"` 或 `"parentEntityId"`，无冲突值且无 `"ParentId"`），并且当前活动注册表已注册含 `"ParentId"` 字段的 `transform.parent` 编解码器时，按规范将其键名迁移为 `"ParentId"`（保留其他已有字段不变；若存在冲突别名或版本不匹配，保留原记录交由校验/只读诊断显式报错）。
  - **写入规则**：`CreateOrUpdateParentComponent(Entity entity, string newParentId, SceneComponentRegistry registry)`：
    - 若 `registry?.Find("transform.parent")` 存在，必须显式核实其含字符串字段 `"ParentId"`，优先基于实体已有合法记录用 `WithField(..., "ParentId", ...)` 原地更新（保留版本与额外字段），无既有记录时用 `DefaultData()` + `WithField("ParentId", ...)` 构造；
    - 若未注册，原地更新已有 JSON 对象中的 `"ParentId"`（移除旧单别名键避免双键冲突）或构造 `{"ParentId":"<id>"}`（version 1）。
  - **全仓统一读取**：`Samples/PhysicsSandbox3D/CAResources/Game/TransformParent.cs`、`Samples/Mesh3D/CAResources/Game/TransformParent.cs`、`Packages/Jolt/JoltSceneWorld.cs` 统一复用 `SceneParentLinks.ReadParentId(entity)`，保持单向依赖（包/示例 → `Scripting.Managed.Scene`）。
  - **专用托管编辑路由（防绕过 B3）**：`ComponentInspector` 接收 `Func<string, bool> isManagedElsewhere`（或专用组件 ID 集合，仅托管编辑器层判断，零侵入 C++ 与通用编解码器）。当 `transform.parent` 版本有效且可解析时，通用 `ComponentInspector` 的「添加组件」列表与常规字段编辑将其路由交给专用 **Parent 面板**，杜绝手填 `ParentId` 绕过环检测；若 `transform.parent` 版本不匹配、数据损坏或别名冲突，仍按 `editor-scene-editing` 规范展示只读诊断。

### D3：共享唯一 TRS 数学核与剪切残差拒绝（解决 B6）
- **单一数学源**（`Scripting/Managed/Scene/SceneTransformMath.cs`）：
  - 与 `Packages/Math3D/Space3D.cs`、`TransformHierarchy3D.cs` 完全同源：`Local = S * Rx * Ry * Rz * T`（右手法则 Y-up，欧拉角 XYZ 弧度，行向量 `World = Local * ParentWorld`），四元数 `qz * qy * qx`，双精度 `QuaternionToEulerXyz` 万向锁分支，`MinDeterminant = 1e-8f`，`MinScaleAxis = 1e-6f`。
  - `Packages/Math3D/Space3D.cs` 与 `TransformHierarchy3D.cs` 复用或通过单测逐项对拍验证与 `SceneTransformMath` 数值完全等价（零双份漂移）。
- **保持世界位姿与不可表示剪切拒绝**：
  - 求解全场景世界矩阵（单帧 `O(N)` 迭代求解，与 `TransformHierarchy3D.Solve` 同构），计算 `nextLocal = childWorld * Inverse(newParentWorld)`，调用 `TryDecomposeTransform` 得到 `(localPos, localRot, localScale)` 后，**反向重构** `recomposedWorld = CreateModelMatrix(localPos, localRot, localScale) * newParentWorld`，校验最大逐元素残差：
    `max |recomposedWorld[i,j] - childWorld[i,j]| <= 1e-3f * max(1.0f, maxAbs(childWorld))`
  - 若父矩阵奇异、缩放轴退化、结果非有限、或因非均匀缩放+旋转产生不可用 TRS 精确表示的剪切（残差超限），`ReparentEntity(..., keepWorldTransform: true)` **明确拒绝**并返回清晰诊断（提示可取消勾选「保持世界位姿」按本地坐标改父），实体数据、`UndoHistory`、`Overrides` 与 `Dirty` 全部保持零变化。
  - 当 `keepWorldTransform == false` 时，不修改实体本地 `Transform`，仅变更 `transform.parent` 并记录对应覆盖。

### D4：子场景提取闭包、写盘原子回滚与跨实例改父守卫（解决 B4、B5）
- **统一提取闭包**：在 `SceneInstancing` 新增公开 `CollectExtractSubtreeIds(Scene scene, IEnumerable<string> rootEntityIds)`，使用与 `ExtractSubScene` 100% 相同的全组件 + 全脚本 JSON 递归引用闭包算法（不缩减为仅 `transform.parent`）。
- **原子提取与失败回滚**：`EditorSceneDocument.TrySaveSubScene` 先调用 `CollectExtractSubtreeIds` 采集全部受影响实体快照，调用 `ExtractSubScene(..., linkSourceEntities: false)` 生成独立子场景并**先完成编码与原子写盘**；写盘成功后才向原实体写入 `SceneInstanceLink` 并提交撤销事务，写盘失败时原场景零污染。
- **跨实例改父语义与 `ApplyToSourceScene` 可移植性守卫**：
  - 明确 4 类父子关系：① 普通→普通（普通编辑）；② 普通→实例实体（仅改普通实体，不改模板）；③ 实例实体→同实例组实体（记录 `component:transform.parent`，`ApplyToSourceScene` 经 `runtimeToSrc` 重映射为源模板实体 ID）；④ 实例实体→实例外实体（允许作为实例级本地覆盖保留，但执行 `ApplyToSourceScene` 时检测 `transform.parent` 引用目标不在 `runtimeToSrc` 内 ⇒ **拒绝将该运行时 UUID 写入源 `.scene` 模板**，发出明确 `SceneSyncDiagnostic` 并保持源模板与其他实例不受污染）。
  - `ApplyToSourceScene` 提交撤销事务前，快照**当前场景中同源的全部实例组实体**（不仅当前选中实例），确保内存撤销还原全部兄弟实例（磁盘源 `.scene` 文件回写仍属既有外部文件持久化边界）。
- **统一复合撤销操作 `ReparentDeltaOp`**：在 `SceneUndoOperations.cs` 新增纯数据 `ReparentDeltaOp`（单步保存 `entityId`、前后 `transform.parent` 记录、前后 TRS 三组 `float3`、以及**统一的前后 `SceneInstance.Overrides` 快照**），避免拆成 `ComponentDeltaOp + TransformDeltaOp` 时两个操作互相覆盖 `Overrides`；`ApplyUndo`/`ApplyRedo` 一次性精确恢复父引用、本地变换与覆盖集合。

### D5：迭代式 `O(N)` 树形 Hierarchy 与既有像素测试兼容（解决 M2、M3）
- **数据结构与防退化**：单帧 `O(N)` 构建 `entityById`、有效父关系映射（三色迭代式环检测标记环节点与断链节点，永不回退 `O(N²)`）、`childrenByParent` 与保持原 `Entities` 顺序的根列表；绘制采用**显式迭代栈**（防万级深链栈溢出）。断链节点与环节点均在根级可见并附带后缀 `[断链]`/`[环]`，永不隐藏实体。
- **兼容 `PhysicsSandbox3D`（已含 `PillarBase → PillarCap`）与全部既有像素测试**：
  - `Sandbox.scene` 中前 7 个实体（下标 `0..6`：`Ground`..`PillarBase`）均为根节点，`PillarCap`（下标 `7`）是 `PillarBase` 的子实体。按原序遍历根节点并紧接绘制其子节点时，第 `0..5` 行（含 `TestPhysicsSandbox3D` 点击的第 4 行 `CrateForward`）以及第 6 行 `PillarBase` 的垂直顺序与行高与原列表完全一致！
  - 仅在有子节点的实体行渲染紧凑折叠切换控件（默认展开，折叠/展开状态记录于 `collapsedEntityIds`），且整行高度与普通 `Selectable` 完全一致；拖放投放区（`拖到此处设为根级`）、快捷操作按钮（`+ 空实体`/`复制`/`删除`）与关键词过滤框（`过滤##HierarchyFilter`）统一放在实体列表**下方**，保证 `对象 · N` 下方实体起始 Y 坐标零偏移。
  - 搜索过滤：非空关键词时保留匹配实体及其全部祖先路径（临时展开），清空过滤框后自动恢复原有 `collapsedEntityIds`。

### D6：Inspector `Parent` / `Camera` / `MeshRenderer` 与纯数据增量撤销（解决 B7、M4、N1）
- 布局严格位于 `实体名称` 之后（保持既有 `位置` / `ComponentInspector` / `旋转/缩放` / `实体名称` 像素坐标零变化，同时保留 `ScriptInspector` 与 `子场景实例` 完整可达）。
- **`Parent` 面板**：显示当前父实体名称（根级显示 `无 (根级)`，断链显示 `缺失`），勾选「保持世界位姿」（默认开启），点击「更改父级」展开非环候选实体列表（按 `WouldCreateCycle` 过滤掉自身与后代），提供「脱离父级」按钮；全部通过 `ReparentEntity` 走 `ReparentDeltaOp`。
- **`Camera` 面板**：无相机时提供 `+ 添加 Camera`（默认 `60° / 0.05 / 1000`）；有时编辑 `FOV`/`Near`/`Far`，先在候选 `Camera` 副本上调用 `Camera.InvalidField` 校验（严格一致 `(0, 180)`、`Near > 0`、`Far > Near`、有限值），合法且值有变化时写入并通过 `CameraDeltaOp`（带 `mergeKey: $"camera:{entity.Id}"` 支持连续编辑合并，同值不入栈）记录事务，联动 `SceneInstanceOverrides.Camera`；提供 `移除 Camera`。
- **`MeshRenderer` 面板**：
  - 保证 `Vertices` 与 `MeshPath` 严格互斥合法：`+ 添加 MeshRenderer` 采用草稿流程（不硬编码示例专属 `"Shaders/SceneColor"`；若项目已登记 `IMeshAuthoring` 或当前场景存在已用着色器，可预填草稿，否则由用户输入经 `ShaderReference.Parse` 校验的着色器路径，并以有效 9-float 单位内联三角形 `Vertices != null, MeshPath == null, MeshGuid == null` 初始化，确保 `GeometryError() == null`）。
  - 路径编辑采用草稿输入 + 提交校验（原子切换）：
    - 修改 `ShaderPath`：先经 `ShaderReference.Parse` 校验，成功提交时同步清除旧 `ShaderGuid`；
    - 修改 `MeshPath`：输入空串切回内联三角形（恢复缓存原 `Vertices` 或默认单位三角形，同时清 `MeshPath = null`、`MeshGuid = null`）；输入非空路径时先校验 `MeshRenderer.ValidMeshPath`、`.mesh` 后缀及 `AssetDatabase.Current.ReadMeshTriangles(path)` 真实可读，成功后切换为外部网格模式（`Vertices = null`、更新 `MeshPath`、同步清旧/重绑 `MeshGuid`），校验失败不改动实体且不触发预览 `SceneRenderException`。
  - 颜色编辑复用 `ui.ColorEdit(..., alpha: false)`，通过 `MeshRendererDeltaOp`（带 `mergeKey: $"mesh:{entity.Id}:color"` 合并连续取色拖动，同值不入栈）记录事务，联动 `SceneInstanceOverrides.MeshRenderer`；提供 `移除 MeshRenderer`。

### D7：结构化有界 `EditorConsoleLog` 与热路径安全（解决 M5、M6）
- 新增 `Scripting/Managed/Editor/EditorConsoleLog.cs`（`EditorLogLevel`: `Info`/`Warning`/`Error`）：
  - 有界环形容量 `512` 条，单条正文上限 `2048` 字符（超长截断并标注 `[已截断]`），短锁 `lock` 内绝不调用 UI/Host/外部回调。
  - **显式结构化记录**：提供 `Record(EditorLogLevel level, string source, string message)`；分别接入 `GameScriptCompiler`（状态变更时记录，非每帧）、`CASCADED_PROJECT_SHADER_STATUS` 变更去重、`EditorAssetReimporter` 与异步导出主线程日志桥、`EditorSceneDocument` 错误变更去重，以及 `Host.LogFromEditor` 兜底（兜底分类器显式排除 `"0 errors"` / `"errors=0"` / `"0 个错误"` / `"failed=0"` 等零错误文案误判）。
  - **零热路径污染**：记录入缓冲绝不反向写 stdout/stderr（保证 `check_editor_launcher.py` 稳态 `< 256 B/帧` 与总日志 `< 64 KiB`）；维护单调 `Version` 计数，Console 面板仅在 `(Version, levelMask, collapseEnabled, filterText)` 变化时刷新过滤快照；折叠开关关闭时可即时恢复未合并原始条目（原始缓冲保留逐条记录，渲染快照层按相邻同 `Level + Source + Message` 折叠计数）。

### D8：维度无关增量 `ViewportSnapSettings` 与真实 Preview 消费（解决 M7）
- `Scripting/Managed/ProjectRendering.cs`：
  - `public readonly record struct ViewportSnapSettings(bool Enabled, float TranslateStep, float RotateDegreesStep, float ScaleStep)`，提供静态 `Disabled = new(false, 0.5f, 15f, 0.1f)` 与 `Normalize()`（对 `<= 0` 或非有限步进安全归一，避免 `default(ViewportSnapSettings)` 全零歧义）。
  - `ViewportFrame.Snap` 仅对 `ViewportPurpose.Preview` 透传当前编辑器工具栏吸附设置，`ViewportPurpose.Game` 恒返回 `ViewportSnapSettings.Disabled`。
- **统一增量吸附语义**（`Packages/Math3D/TransformGizmo3D.cs`）：
  - 新增 `TranslateSnap`、`RotateSnapDegrees`、`ScaleSnap`（默认 `0f` 禁用；`<= 0` 或非有限视为禁用）。
  - **平移**：量化世界拖动轴标量增量 `delta = MathF.Round(delta / TranslateSnap) * TranslateSnap`，再施加父矩阵逆变换；
  - **旋转**：量化世界轴旋转角增量 `angle = MathF.Round(angle / stepRad) * stepRad`（`stepRad = RotateSnapDegrees * PI / 180`），再构造四元数；
  - **缩放**：围绕 `factor = 1` 量化相对缩放增量 `factor = 1.0f + MathF.Round((factor - 1.0f) / ScaleSnap) * ScaleSnap`，保留既有 `factor >= 0.05f`、轴绝对值 `>= 0.01f` 与负缩放符号保护。
- **强制真实消费闭环**：`Samples/PhysicsSandbox3D/CAResources/Game/SandboxRenderer.cs` 与 `Samples/Mesh3D/CAResources/Game/SceneRenderer.cs` 的 Preview 管线均接入 `frame.Snap`（开启时赋值步进，关闭时显式清零 `0f`）。

## Risks / Trade-offs

- **[Risk] `IImGui` 新增 4 个方法槽需更新 `binding-methods.lock`** → **Mitigation**：严格按 `python build.py --config Debug --update-methods` 发号并人工审查 lock diff（仅新增 4 槽、其余 52 接口零变化），随后跑双配置构建、`check_bindings.py`、`CoreTests`、`TestImGuiBinding`、`check_interface_encapsulation.py`。
- **[Risk] `Sandbox.scene` 已有父子关系且 `TestPhysicsSandbox3D` 按行号点击第 4 行** → **Mitigation**：根节点严格保序、同高行布局、底部放过滤与投放区，完整复跑 `TestPhysicsSandbox3D`、`TestEditorAgentControl`、`TestEditorImGuiShell`、`check_game_modules.py --component-inspector` 与双门禁。
- **[Risk] 新增中文与 UI 符号（如 `▸`/`▾`/`⚠`）在 ImGui 渲染为 `?`** → **Mitigation**：将全部新增中文与符号字符纳入 `IMGUIContext/IMGUIContext.cpp` 的 `kEditorUiExtraGlyphs`（必要时对折叠/告警采用已覆盖字形或显式纳入符号码点），并扩展 `Tools/check_project_manager.py` 静态校验 + 真桌面高清截图人工目检。
- **[Risk] 满载 512 条 Console 影响帧耗时或稳态日志预算** → **Mitigation**：版本号缓存过滤快照、零反向 stdout 输出，在单元与性能测试中覆盖满载 512 条 Console 场景并核对 `< 256 B/帧` 门禁。
