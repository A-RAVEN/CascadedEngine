# editor-level-authoring-workflow Specification

## Purpose

定义编辑器零手改 JSON 关卡搭建与调试闭环：通用 `IImGui` 拖放与缩进原语、统一 `transform.parent` 规范契约与树形可拖拽 Hierarchy、子场景提取与跨实例改父回写守卫、Inspector 内置 `Parent`/`Camera`/`MeshRenderer` 可视化增删改与纯数据增量撤销、有界结构化 `Console` 日志面板，以及维度无关的 `ViewportSnapSettings` 增量吸附契约与真实 Preview 消费闭环。

## Requirements

### Requirement: 通用 IImGui 拖放与缩进原语（零耦合 + 方法锁受控演进）

`imgui_display::IImGui` MUST 仅以纯 Dear ImGui 转发方式暴露通用拖放、缩进与修饰键查询原语：`BeginDragDropTextSource(payloadType, payload, previewText)`（返回拖放源是否处于活跃态；空载荷以 `nullptr, 0` 传递；拒绝空、`'_'` 开头或超 31 字节 `payloadType`）、`AcceptDragDropTextTarget(payloadType)`（在 `EndDragDropTarget()` 前拷贝完整 UTF-8 载荷至 `m_AcceptedText`）、`Indent(width)`、`Unindent(width)`（`width <= 0` 或非有限值安全忽略）与 `KeyModifiers()`（返回 `ImGui::GetIO().KeyCtrl / KeyShift / KeyAlt` 对应的无符号位掩码，零编辑器语义）；绑定方法槽 MUST 经 `python build.py --config Debug --update-methods` 仅向 `Tools/CodeGen/binding-methods.lock` 追加 `KeyModifiers` 1 槽（603 → 604），保持 `interface-ids.lock` 与其余 52 个接口的物理方法表不变；新增全部中文 UI 字形与所需符号（含 `Δ` 如使用）MUST 纳入 `kEditorUiExtraGlyphs` 并通过静态覆盖检查。

#### Scenario: 跨 FFI 拖放、缩进与修饰键原语边界输入安全且无栈泄漏
- **WHEN** 托管侧调用 `BeginDragDropTextSource` / `AcceptDragDropTextTarget` / `Indent` / `Unindent` / `KeyModifiers`（含 UTF-8 中文载荷、空载荷 `""`、非法 `""` / `"_INTERNAL"` / 32+ 字节类型名、`width = 0` / `NaN`、修饰键位掩码读取与正常拖放投递）
- **THEN** 非法类型名与零/非有限缩进 MUST 安全无副作用且不触发 Dear ImGui Debug 断言，有效投递 MUST 经 `AcceptedText()` 完整读回 UTF-8 载荷，`KeyModifiers()` 返回仅含合法位掩码（`0..7`），且跨 FFI 调用后下一帧 UI 状态保持正常

#### Scenario: 新增编辑器中文与 UI 符号 100% 静态覆盖
- **WHEN** 运行 `Tools/check_project_manager.py` 的静态字形覆盖校验（覆盖 `ProjectManagerShell.cs`、`ProjectManagerStore.cs`、`ImGuiEditorShell.cs`、`EditorSceneDocument.cs`、`EditorPreferences.cs` 与符号表）
- **THEN** 所有新增中文与界面符号 MUST 均存在于 `kEditorUiExtraGlyphs`，缺失计数为 `0`

### Requirement: 统一 transform.parent 契约、专用编辑路由与严格 TRS 世界位姿保持

`Scripting.Managed.Scene.SceneParentLinks` 与 `SceneTransformMath` MUST 定义唯一规范父子组件契约（`ComponentId = "transform.parent"`，规范字段 `"ParentId"`，禁止按字段顺序猜测）：读取兼容历史单别名 `"parentId"` / `"parentEntityId"` 并在加载进入严格 `ValidateComponents()` 前规范化（多别名冲突值 MUST 显式报错而非静默择一）；`PhysicsSandbox3D`、`Mesh3D`、`Jolt` 与编辑器 MUST 统一复用该读取契约；`ComponentInspector` MUST 将有效 `transform.parent` 的编辑路由至专用 Parent 面板以防止绕过环检测（版本不匹配或损坏记录保留只读诊断）。`keepWorldTransform = true` MUST 使用与 `Math3D` 同源的 TRS 约定并在分解后校验重构世界矩阵残差，对奇异矩阵、退化缩放轴或非均匀缩放+旋转导致的不可表示剪切 MUST 明确拒绝且保持实体、历史、覆盖与 `Dirty` 零变化。

#### Scenario: 复合变换改父、剪切拒绝、环拦截与单步 ReparentDeltaOp 原子撤销
- **WHEN** 依次执行：① 在含旋转与缩放的父链下将 `Child` 挂到 `Parent`（`keepWorldTransform = true`）并脱离；② 尝试将 `Child` 挂到带非均匀缩放+旋转导致不可表示剪切的父实体下（`keepWorldTransform = true` 与 `false` 对照）；③ 尝试通过文档入口或通用组件入口制造自引用与后代成环；④ 连续执行 `Undo` 与 `Redo`
- **THEN** ① 合法改父重构世界矩阵误差 MUST 小于容差；② 不可表示剪切在 `keepWorldTransform = true` 时 MUST 被拒绝且实体/历史/覆盖/Dirty 零变化，关闭保持世界位姿后按本地坐标成功挂接；③ 环与自引用 MUST 全部被拦截且无通用组件面板绕过路径；④ 单次 `Undo` MUST 同时原子还原父引用、本地变换与统一的 `SceneInstance.Overrides`（含回基线清 `Dirty`）

#### Scenario: 已注册 transform.parent 编解码器下的三键历史场景加载与删除父实体原子清理
- **WHEN** 在已注册 `TransformParent`（`ParentId`）的上下文中加载含 `"ParentId"` / `"parentId"` / `"parentEntityId"` 的场景及含冲突双别名的坏场景，并对合法场景删除父实体后执行 `Undo`
- **THEN** 单别名历史场景 MUST 正常通过 `ValidateComponents()` 加载且冲突双别名 MUST 显式拒绝；删除父实体 MUST 在同一事务中清除子实体悬空 `transform.parent`，`Undo` MUST 同时恢复父实体与子实体父引用

### Requirement: 子场景提取闭环、跨实例改父守卫与迭代式树形可拖拽 Hierarchy

`SceneInstancing` MUST 提供统一提取闭包计划接口供 `ExtractSubScene`、撤销快照与失败回滚共用（完整保留全组件与全脚本 JSON 递归引用闭包，写盘失败不污染原场景）；跨实例改父允许作为实例级本地覆盖，但 `ApplyToSourceScene` MUST 拦截指向实例组外部的不可移植父引用 UUID 并报诊断，不得写入源 `.scene` 模板，且同源兄弟实例的同步变更 MUST 纳入内存撤销快照。Hierarchy 面板 MUST 采用单帧 `O(N)` 建树与显式迭代栈绘制可折叠缩进树（断链/环路降级展示于根级且不死循环），支持行间真实 ImGui 拖拽改父子与底部拖回根级投放区及关键词过滤（清空后恢复原折叠态），同时保持 `PhysicsSandbox3D`（含 `PillarBase → PillarCap`）既有前四行位置与全部既有像素测试兼容。

#### Scenario: 全引用闭包子场景提取撤销、写盘失败回滚与跨实例回写拦截
- **WHEN** ① 对含 `transform.parent` + 自定义组件引用 + 脚本字段引用链 `A ← B ← C ← D` 的子树执行「保存为子场景」并撤销（及模拟写盘失败）；② 将实例 A 的子实体挂到实例 B 的父实体并执行「应用到源场景」
- **THEN** ① 成功提取后单次 `Undo` MUST 完整撤销 A/B/C/D 全部链接，写盘失败时原场景零改动；② `ApplyToSourceScene` MUST 拒绝将实例 B 的运行时 UUID 写入源模板并产出诊断，源模板与同源兄弟实例零污染

#### Scenario: 树形 Hierarchy 拖拽改父子、深链/断链安全与搜索折叠恢复
- **WHEN** 在含深链、断链、环路及 `PillarBase → PillarCap` 的场景中打开 Hierarchy，执行关键词过滤、清空过滤、折叠展开与拖拽改父子/投回根级
- **THEN** 全部实体 MUST 可见且零栈溢出/死循环；过滤时匹配子节点的祖先路径可见且清空后恢复原折叠态；拖拽改父子与投回根级 MUST 生成单步 `ReparentDeltaOp` 事务

### Requirement: Inspector 内置 Parent、Camera 与 MeshRenderer 零手改 JSON 编辑

Inspector 面板 MUST 在保留既有上半区（`位置`、`ComponentInspector`、`旋转/缩放`、`实体名称`）像素布局的前提下，在下半区提供 `Parent`、`Camera` 与 `MeshRenderer` 可视化增删改面板：`Camera` 复用 `Camera.InvalidField`（`(0, 180)` FOV、`Near > 0`、`Far > Near`）先验后写；`MeshRenderer` 强制 `Vertices`/`MeshPath` 互斥合法、不硬编码示例专属着色器、路径变更经草稿验证（`ShaderReference.Parse`、`ValidMeshPath`、`.mesh` 可读性）并同步清理/重绑 `ShaderGuid`/`MeshGuid`；所有增删改通过纯数据 `CameraDeltaOp` / `MeshRendererDeltaOp`（含连续编辑 `mergeKey` 合并与同值不入栈）接入 `UndoHistory`、`SceneInstanceOverrides` 与试玩只读守卫。

#### Scenario: Camera 与 MeshRenderer 合法性校验、GUID 同步、连续合并与撤销还原
- **WHEN** 在空实体上添加 `Camera`（测试 `0.5°` 合法与 `Far <= Near` 非法拒绝）与 `MeshRenderer`（编辑颜色多帧拖动、切换合法外部 `.mesh` 与非法路径拒绝、切回内联三角形、修改 `ShaderPath` 核对旧 `ShaderGuid` 清除），再执行移除、`Undo`、`Redo` 与保存重开
- **THEN** 非法输入 MUST 零污染且不触发预览崩溃；连续取色拖动 MUST 合并为单步历史；路径切换 MUST 同步更新/清除对应 GUID；连续 `Undo`/`Redo` 与保存重开 MUST 精确逐字段还原并正确维护 `Dirty` 与覆盖标记

### Requirement: 结构化有界编辑器 Console 面板与热路径预算安全

编辑器 MUST 提供线程安全有界日志缓冲 `EditorConsoleLog`（上限 512 条、单条上限 2048 字符截断、短锁零回调、单调版本号缓存过滤快照），显式结构化接入脚本编译、着色器状态、资产重导、异步导出、场景编辑错误与 `Host.LogFromEditor`（零错误提示如 `"0 errors"` 不得误判为 `Error`）；`Console` 面板 MUST 保留顶部既有状态摘要并提供级别过滤与计数、相邻相同折叠（关闭后可恢复原始条数）、关键词过滤与「清空」，且满载 512 条绘制不得破坏稳态标准输出 `< 256 B/帧` 预算。

#### Scenario: 并发写入、有界淘汰、防误分类、折叠过滤与满载热路径预算
- **WHEN** 多线程并发写入超过 512 条含超长文本、连续重复项与 `"0 errors"` / 真实错误的日志，切换折叠/级别/关键词过滤、清空，并在编辑器静默门禁下核对日志增量
- **THEN** 缓冲条数 MUST 不超过 512 且超长条目被截断标注；`"0 errors"` MUST 不归为 `Error`；关闭折叠 MUST 恢复原始条数；清空后归零；编辑器稳态日志增量 MUST 保持 `< 256 B/帧`

### Requirement: 维度无关增量视口吸附（Snap）契约与真实 Preview 消费闭环

`ViewportFrame.Snap` MUST 暴露归一化后的 `ViewportSnapSettings`（仅 `ViewportPurpose.Preview` 反映编辑器工具栏开关与步进预设，`ViewportPurpose.Game` 恒为禁用）；`Packages/Math3D.TransformGizmo3D` MUST 支持统一**增量吸附**（平移世界轴增量、旋转角增量、缩放相对因子 `1` 基准增量，保留缩放下限与负缩放符号保护，非正/非有限步进视为禁用）；`Samples/PhysicsSandbox3D` 与 `Samples/Mesh3D` 的 Preview 管线 MUST 真实消费 `frame.Snap`（关闭时显式重置 Gizmo 步进为 `0`）。

#### Scenario: 增量吸附数学语义、Preview/Game 隔离与真实管线消费
- **WHEN** 工具栏开启吸附（如步进 `0.5`）并从非对齐初始位姿（如 `X = 0.3`）拖拽平移/旋转/缩放，随后关闭吸附再拖拽，并对照 `Game` 视口的 `frame.Snap`
- **THEN** 开启吸附时结果 MUST 按增量步进对齐（如 `0.3 + Round(0.6 / 0.5) * 0.5 = 0.8`，旋转按度数步进增量、缩放保持下限与符号）；关闭吸附后 Gizmo 步进归零恢复连续拖拽；`Game` 视口 `frame.Snap.Enabled` 恒为 `false`
