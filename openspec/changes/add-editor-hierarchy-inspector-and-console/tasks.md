# Tasks — ED-09 (`add-editor-hierarchy-inspector-and-console`)

## 1. 红态基线实测
- [ ] 1.1 [US1-2] 记录实施前红态基线：确认当前 `EditorSceneDocument.DeleteSelectedEntity` 对使用 `"ParentId"` 键名（`PhysicsSandbox3D` / `Jolt` 规范）的 `transform.parent` 子实体无法清理悬空引用、`SceneInstancing` 提取快照漏掉非 `transform.parent` 引用闭包、`IImGui` 缺少拖放/缩进原语、Inspector 缺少 `Camera`/`MeshRenderer` 面板且旧组件面板可直接改写 `transform.parent` 造环、`Console` 无结构化缓冲。

## 2. 通用 `IImGui` 拖放与缩进原语、方法锁发号及字形覆盖
- [ ] 2.1 [US1] 在 `IMGUIContext/header/IMGUIContext/IImGui.h` 与 `IMGUIContext/header/IMGUIContext/ImGuiBinding.h` 新增 4 个纯 Dear ImGui 转发原语：`BeginDragDropTextSource`（空载荷传 `nullptr, 0`、拒空/`'_'` 开头/超 31 字节 `payloadType`、返回拖放源活跃态）、`AcceptDragDropTextTarget`（`EndDragDropTarget()` 前拷贝载荷至 `m_AcceptedText`）、`Indent`、`Unindent`（`width <= 0` 或非有限值安全忽略）。
- [ ] 2.2 [US1] 执行 `python build.py --config Debug --update-methods` 为 4 个新增 `IImGui` 原语发号并核对 `Tools/CodeGen/binding-methods.lock` 仅追加 4 个有效槽位（`interface-ids.lock` 与其余 52 个接口的物理方法表零变化）。
- [ ] 2.3 [US1] 更新 `IMGUIContext/IMGUIContext.cpp` 的 `kEditorUiExtraGlyphs` 补齐本次全部新增中文 UI 字形与树形/告警符号；更新 `Tools/check_project_manager.py` 的 `verify_cjk_glyph_coverage()` 将 `EditorSceneDocument.cs` 与新增 UI 符号纳入静态校验（避免对纯数据结构文件施加不合理的 10 汉字下限）。

## 3. 共享 TRS 数学核、统一 `SceneParentLinks`、子场景安全闭包与树形 Hierarchy
- [ ] 3.1 [US2] 新增 `Scripting/Managed/Scene/SceneTransformMath.cs`（单一 TRS 数学源：`S * Rx * Ry * Rz * T`、`MinDeterminant = 1e-8f`、`MinScaleAxis = 1e-6f`、双精度 `QuaternionToEulerXyz`、重构世界矩阵残差校验拒绝不可表示剪切）与 `Scripting/Managed/Scene/SceneParentLinks.cs`（规范字段 `"ParentId"`、单别名 `"parentId"`/`"parentEntityId"` 加载期安全迁移、冲突双别名显式报错、迭代式环检测）；同步让 `Samples/PhysicsSandbox3D`、`Samples/Mesh3D` 与 `Packages/Jolt` 共用该读取契约并保持与 `Packages/Math3D` 数值对拍一致。
- [ ] 3.2 [US2] 在 `Scripting/Managed/Scene/SceneInstancing.cs` 公开 `CollectExtractSubtreeIds`（保留全组件+全脚本递归引用闭包），在 `ApplyToSourceScene` 拦截指向实例组外部的不可移植父引用 UUID 并产出诊断；改造 `EditorSceneDocument.TrySaveSubScene` 先编码原子写盘再提交链接（失败零污染原场景）且基于统一闭包做撤销快照，并让 `ApplyToSourceScene` 快照同源全部兄弟实例。
- [ ] 3.3 [US2] 在 `Scripting/Managed/Editor/SceneUndoOperations.cs` 新增统一纯数据 `ReparentDeltaOp`（单步保存前后父组件、TRS 与统一前后 `Overrides`，避免复合事务互相覆盖）；改造 `EditorSceneDocument.DeleteSelectedEntity` 使用 `SceneParentLinks.ReadParentId` 并新增 `ReparentEntity(entityId, newParentId, keepWorldTransform)`；在 `ComponentInspector.cs` 为有效 `transform.parent` 增加托管路由防止绕过环检测（损坏/版本不符记录保持只读诊断）。
- [ ] 3.4 [US2] 升级 `EditorSceneDocument.DrawHierarchy`：单帧 `O(N)` 建树 + 迭代式环检测 + 显式栈渲染可折叠缩进树（`try/finally` 配对 `Indent`/`Unindent`，断链与环路节点降级展示不隐藏不死循环，保持 `PhysicsSandbox3D` 含 `PillarBase → PillarCap` 前四行与既有像素测试兼容）；接入实体行间真实 ImGui 拖拽改父子（立即拷贝 `AcceptedText()`）与列表下方「拖到此处设为根级」投放区及关键词搜索过滤（清空恢复原折叠态）。

## 4. Inspector 内置 `Parent` / `Camera` / `MeshRenderer` 可视化编辑与增量撤销
- [ ] 4.1 [US3] 在 `Scripting/Managed/Editor/SceneUndoOperations.cs` 新增纯数据 `CameraDeltaOp` 与 `MeshRendererDeltaOp`（支持 `TryMergeWith` 连续编辑合并、同值不入栈、精确还原 `SceneInstanceOverrides.Camera`/`MeshRenderer`）。
- [ ] 4.2 [US3] 在 `EditorSceneDocument.DrawInspector` 下半区（位于 `实体名称` 之后、零偏移上半区布局）新增：① **父级（Parent）** 名称显示/非环候选切换/「保持世界位姿」开关/「脱离父级」；② **相机（Camera）** 添加/编辑/移除（复用 `Camera.InvalidField` 候选先验后写，连续编辑走 `mergeKey`）；③ **网格渲染器（MeshRenderer）** 草稿添加与路径原子切换（不硬编码示例着色器、严格保持 `Vertices`/`MeshPath` 互斥、校验 `ShaderReference.Parse` / `ValidMeshPath` / `.mesh` 可读性、同步清除/重绑 `ShaderGuid`/`MeshGuid`、颜色编辑走 `mergeKey` 合并）。

## 5. 结构化有界编辑器 `Console` 面板
- [ ] 5.1 [P] [US4] 新增 `Scripting/Managed/Editor/EditorConsoleLog.cs`（线程安全短锁、上限 512 条淘汰最旧、单条上限 2048 字符截断、单调版本号缓存快照），显式结构化接入 `GameScriptCompiler`、`CASCADED_PROJECT_SHADER_STATUS` 变更去重、`EditorAssetReimporter` 与异步导出主线程桥、`EditorSceneDocument` 错误去重及 `Host.LogFromEditor` 兜底（排除 `"0 errors"` / `"failed=0"` 误归类为 Error，零额外 stdout 输出）。
- [ ] 5.2 [US4] 升级 `ImGuiEditorShell.cs` 中的 `Console` 窗口：保留顶部既有状态摘要行，下方新增分级过滤开关与实时计数、相邻相同折叠开关（关闭可恢复原始条目）、关键词过滤与「清空」按钮及基于版本缓存的日志列表。

## 6. 维度无关增量视口吸附（Snap）契约与真实 Preview 消费
- [ ] 6.1 [P] [US5] 在 `Scripting/Managed/ProjectRendering.cs` 新增 `ViewportSnapSettings`（含 `Disabled` 与 `Normalize()` 防 `default` 全零歧义）及 `ViewportFrame.Snap`（仅 `Preview` 透传，`Game` 恒禁用）；在 `ImGuiEditorShell.DrawToolbar()` 增加紧凑「吸附」开关与步进预设（`0.25` / `0.5` / `1.0`）并在状态快照与 `AgentShellSnapshot` 暴露。
- [ ] 6.2 [P] [US5] 在 `Packages/Math3D/TransformGizmo3D.cs` 新增增量步进量化（`TranslateSnap` / `RotateSnapDegrees` / `ScaleSnap`，默认 `0` 禁用，保留缩放下限与负缩放符号保护），并在 `Samples/PhysicsSandbox3D/CAResources/Game/SandboxRenderer.cs` 与 `Samples/Mesh3D/CAResources/Game/SceneRenderer.cs` 的 Preview 管线真实消费 `frame.Snap`（关闭时重置步进为 `0`）。

## 7. 单元测试、双配置构建与全量双门禁验收
- [ ] 7.1 [US1-5] 新增 `Test/GameInputTests/EditorLevelAuthoringTests.cs` 并在 `Test/GameInputTests/Program.cs` 显式注册调用，覆盖：已注册 `TransformParent` 编解码器下三键历史场景加载与冲突双别名拒绝、删除 `"ParentId"` 父实体原子清理与撤销、复合变换/非均匀缩放剪切拒绝/负缩放/万向锁/深链/断链/通用组件入口不可造环、`ExtractSubScene` 全引用闭包（含组件+脚本）撤销与写盘失败回滚、跨实例改父 `ApplyToSourceScene` 外链拦截与兄弟实例撤销、`Camera`/`MeshRenderer` 校验/GUID 清理/取色合并/保存重开撤销、`EditorConsoleLog` 并发/512 上限/2048 截断/`"0 errors"` 不误判/折叠恢复/清空、`ViewportSnapSettings` `Preview`/`Game` 隔离；在 `Test/Math3DTests/Program.cs` 显式注册 Gizmo 增量步进量化（含非对齐起点、负缩放、非正/NaN 步进）与 `SceneTransformMath` 对拍测试。
- [ ] 7.2 [US1-5] 在 `Test/GPUBackendTester/` 补充 `IImGui` 新原语跨 FFI 测试（UTF-8、空载荷、非法类型名、零缩进、正常投递）并在 `Tools/check_editor_launcher.py` `--interactive` 补充 `ED-09` 专属桌面验证（工具栏吸附开关、Console 过滤/清空、Hierarchy/Inspector 编辑），保留退出码 3 `PENDING_INTERACTIVE_DESKTOP_VERIFY` 规则。
- [ ] 7.3 [US1-5] 前台执行 `python build.py --config RelWithDebInfo` 与 `python build.py --config Debug`（验证 `BUILD SUCCESSFUL` 与 `check_bindings.py` 0 问题），重编 `Samples/PhysicsSandbox3D/build.py` 与 `Samples/Mesh3D`（如有），运行全量回归与双门禁：`CoreTests.exe`（双配置）、`GPUBackendTester.exe`（双配置双后端 `TestImGuiBinding` / `TestEditorImGuiShell` / `TestEditorAgentControl` / `TestPhysicsSandbox3D`）、`Tools/check_game_modules.py`（含 `--component-inspector`）、`Test/GameInputTests`、`Test/Math3DTests`、`check_interface_encapsulation.py`（双配置 0 违规）、`check_project_manager.py`（双配置含扩展 CJK/符号校验）、`check_external_project.py`（双配置）、`check_standalone_player.py`、`check_editor_launcher.py`（`RelWithDebInfo` 与 `--exe out/build/x64-debug/bin/CascadedEditor.exe` 双配置静默 + 双后端真桌面 `--interactive` 含截图人工目检），记录 `evidence/verification.md`、同步文档并归档提交。
