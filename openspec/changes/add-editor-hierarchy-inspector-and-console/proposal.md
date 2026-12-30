## Why

`ED-07`、`SCRIPT-01`、`ED-08` 已打通场景大场景增量撤销/重做、实体脚本与资产缩略图，但开发者在编辑器中仍无法脱离手改 `.scene` JSON 完成日常关卡搭建与调试：
1. **Hierarchy 仍为平铺列表**：既无法按 `transform.parent` 展示父子层级树、折叠/搜索实体，也无法拖拽调整父子关系；同时仓库内对 `transform.parent` 字段名存在 `"ParentId"`（`PhysicsSandbox3D` / `Mesh3D` / `Jolt`）与历史别名 `"parentId"` / `"parentEntityId"` 分叉，导致删除父实体时对 `PhysicsSandbox3D` 等工程的悬空父引用清理失效，且 `ExtractSubScene` 的撤销快照集合与真实提取闭包不一致。
2. **Inspector 缺少内置核心成分与专用父级编辑路由**：虽然 `[SceneComponent]` 与 `EntityBehavior` 已有增删改面板，但实体内置 `Camera`、`MeshRenderer` 无任何可视化增删改界面，而 `transform.parent` 暴露在通用 `ComponentInspector` 中可直接输入任意字符串绕过环检测与世界位姿保持。
3. **Console 仅展示静态状态串**：`Host.LogFromEditor`、脚本/着色器编译与资产重导日志无法在编辑器内滚动查看、分级过滤或清空。
4. **缺少维度无关的视口网格吸附（Snap）编排契约**：2D/3D 工程视口没有统一的增量吸附开关与步进配置入口，无法从编辑器工具栏按需开启步进对齐。

## What Changes

1. **通用 `IImGui` 拖放与缩进原语（C++ 极简转发 + 显式方法锁发号，零编辑器耦合）**
   - 在 `IMGUIContext/header/IMGUIContext/IImGui.h` 新增 4 个纯 Dear ImGui 转发原语：`BeginDragDropTextSource(payloadType, payload, previewText)`、`AcceptDragDropTextTarget(payloadType)`（在 `EndDragDropTarget()` 前拷贝载荷至 `m_AcceptedText`）、`Indent(width)`、`Unindent(width)`；经 `python build.py --config Debug --update-methods` 仅向 `Tools/CodeGen/binding-methods.lock` 追加这 4 个方法槽（保持 `interface-ids.lock` 与其余 52 个接口的物理方法表不变）。
   - 在 `IMGUIContext/IMGUIContext.cpp` 的 `kEditorUiExtraGlyphs` 补齐本次全部新增中文 UI 字形与树形/告警符号，并扩展 `Tools/check_project_manager.py` 的静态字形覆盖检查。
2. **统一 `transform.parent` 契约、专用父级路由、子场景事务加固与树形可拖拽 Hierarchy**
   - 在 `Scripting/Managed/Scene/SceneParentLinks.cs` 与 `SceneTransformMath.cs` 建立唯一规范契约（组件 ID `"transform.parent"`、规范字段 `"ParentId"`；禁止按字段顺序猜测）：在加载/规范化边界安全兼容历史单别名 `"parentId"` / `"parentEntityId"`（多别名冲突显式报错，绝不静默择一），统一 `PhysicsSandbox3D`/`Mesh3D`/`Jolt`/编辑器的父引用读取；提供迭代式环检测与与 `Space3D`/`TransformHierarchy3D` 逐项一致的 TRS 世界位姿反算（含重构世界矩阵残差校验，不可精确表示的剪切/奇异矩阵明确拒绝且保持实体与历史零改动）。
   - 在 `ComponentInspector` 为具有专用编辑语义的 `"transform.parent"` 建立托管路由（禁止通过通用组件面板绕过环检测或直接修改；版本不匹配或未知载荷仍保留既有只读诊断）。
   - 在 `SceneInstancing` 公开统一提取闭包计划供 `ExtractSubScene`、撤销快照与失败回滚共用（先写盘成功再提交文档链接，或完整回滚）；在 `ApplyToSourceScene` 显式拦截指向实例组外部的不可移植父引用 UUID 并报诊断，防止污染源模板与兄弟实例。
   - 升级 Hierarchy 面板：单帧 `O(N)` 建树与显式迭代栈绘制可折叠缩进树（保持 `PhysicsSandbox3D` 等既有场景前四行及既有像素测试完全兼容，断链/环路降级显示不隐藏不死循环）、真实 ImGui 拖拽改父子与底部「拖到此处脱离父级 (根级)」投放区、底部关键词搜索过滤，全部改父子操作经统一纯数据 `ReparentDeltaOp` 单步原子撤销/重做。
3. **Inspector 内置 `Parent` / `Camera` / `MeshRenderer` 可视化编辑与纯数据增量撤销**
   - 在 `EditorSceneDocument` Inspector 下半区（位于 `实体名称` 之后，保持上半区坐标零偏移）新增：
     - **父级（Parent）面板**：以实体名称展示和选择非环父实体、勾选「保持世界位姿」与一键「脱离父级」；
     - **相机（Camera）面板**：一键添加/移除 `Entity.Camera`，复用 `Camera.InvalidField` 校验 `(0, 180)` FOV / `Near > 0` / `Far > Near`（候选校验先于写入），连续编辑支持 `mergeKey` 合并；
     - **网格渲染器（MeshRenderer）面板**：复用项目默认策略与草稿校验流程（禁止硬编码示例着色器），保证 `Vertices` 与 `MeshPath` 互斥合法，修改路径时同步清除/重绑定 `MeshGuid`/`ShaderGuid` 并经资源入口校验外部 `.mesh` 可读性；
   - 新增纯数据 `ReparentDeltaOp`、`CameraDeltaOp`、`MeshRendererDeltaOp`（单步常数个 Delta，零整场景序列化、零 ALC 引用、支持连续编辑合并与 `SceneInstanceOverrides.Camera`/`MeshRenderer` 覆盖还原）。
4. **结构化有界编辑器 `Console` 面板**
   - 新增线程安全有界日志缓冲 `EditorConsoleLog`（上限 512 条、单条上限 2048 字符截断、短锁不回调 UI/Host、版本号缓存过滤快照），显式结构化接入脚本编译、着色器状态、资产重导、异步导出、场景编辑错误与 `Host.LogFromEditor`（避免 `"0 errors"` 误归类为 Error，零额外稳态标准输出）。
   - 升级 `Console` 面板（保留顶部既有状态摘要兼容既有测试），新增分级过滤与计数、相邻相同折叠、关键词过滤与「清空」。
5. **维度无关视口增量吸附（Snap）契约、工具栏控制与真实 Preview 消费**
   - 在 `Scripting/Managed/ProjectRendering.cs` 定义 `ViewportSnapSettings`（`Disabled` 工厂 + `Normalize()` 防 `default` 全零歧义）并经 `ViewportFrame.Snap` 仅透传给 `ViewportPurpose.Preview`（`Game` 恒禁用）；编辑器顶部工具栏新增紧凑「吸附」开关与步进预设（`0.25`/`0.5`/`1.0`）。
   - `Packages/Math3D/TransformGizmo3D.cs` 新增增量步进量化（平移世界轴增量、旋转角增量、缩放相对因子增量，保留缩放下限与负缩放符号保护），并在 `Samples/PhysicsSandbox3D` 与 `Samples/Mesh3D` 预览管线强制消费 `frame.Snap`（关闭时重置步进为 `0`）。

## Non-goals

- 不引入新的 3D/2D 渲染或玩法运行时组件（如 PBR 材质、阴影贴图、Sprite 批处理、2D 物理等，按用户排期延后）。
- 不做多选批量编辑或跨场景复制粘贴。
- 不提升 `.scene` 最高格式版本（`SceneCodec` 继续按实际字段动态选用 v1–v5，零破坏性格式变动）。
- 不修改现有 `SceneView` / `GameView` / `AssetBrowser` CEF 面板架构与默认停靠布局名单。

## Capabilities

### New Capabilities
- `editor-level-authoring-workflow`: 覆盖通用 `IImGui` 拖放/缩进原语、统一 `SceneParentLinks`/`SceneTransformMath` 契约与树形可拖拽 Hierarchy、子场景提取与跨实例改父回写守卫、Inspector `Parent`/`Camera`/`MeshRenderer` 零 JSON 增删改与纯数据撤销、有界结构化 `Console` 面板，以及维度无关 `ViewportSnapSettings` 增量吸附与真实 Preview 消费闭环。

### Modified Capabilities
- （无既有主规范被破坏或放宽；既有 `editor-scene-editing` 的组件未知/版本不符只读诊断、`scene-instancing` 的通用引用闭包提取与 `editor-scene-undo-redo` 的增量撤销预算契约均被严格继承并扩展。）

## Impact

- **C++ / 绑定**：`IMGUIContext/header/IMGUIContext/IImGui.h`、`IMGUIContext/header/IMGUIContext/ImGuiBinding.h`、`IMGUIContext/IMGUIContext.cpp`、`Tools/CodeGen/binding-methods.lock`（仅追加 `IImGui` 4 个物理槽，其余 52 接口不变）。
- **C# 场景与编辑器**：`Scripting/Managed/Scene/SceneTransformMath.cs`（新）、`Scripting/Managed/Scene/SceneParentLinks.cs`（新）、`Scripting/Managed/Scene/SceneInstancing.cs`、`Scripting/Managed/Scene/SceneCodec.cs`、`Scripting/Managed/ProjectRendering.cs`、`Scripting/Managed/Editor/EditorConsoleLog.cs`（新）、`Scripting/Managed/Editor/SceneUndoOperations.cs`、`Scripting/Managed/Editor/ComponentInspector.cs`、`Scripting/Managed/Editor/EditorSceneDocument.cs`、`Scripting/Managed/Editor/ImGuiEditorShell.cs`、`Scripting/Managed/Host.cs`。
- **可选包与示例**：`Packages/Math3D/Space3D.cs` / `TransformHierarchy3D.cs` / `TransformGizmo3D.cs`、`Packages/Jolt/JoltSceneWorld.cs`、`Samples/PhysicsSandbox3D/CAResources/Game/{TransformParent,SandboxRenderer}.cs`、`Samples/Mesh3D/CAResources/Game/{TransformParent,SceneRenderer}.cs`。
- **测试与门禁**：`Test/GameInputTests/{EditorLevelAuthoringTests,Program}.cs`、`Test/Math3DTests/Program.cs`、`Test/GPUBackendTester/`（`TestImGuiBinding` / `TestEditorImGuiShell` / `TestEditorAgentControl` / `TestPhysicsSandbox3D`）、`Tools/check_game_modules.py`、`Tools/check_project_manager.py`、`Tools/check_editor_launcher.py`。
