# Tasks — ED-07 (`add-scene-undo-redo-and-hierarchy-editing`)

## 1. 红态基线验证
- [ ] 1.1 确认当前 `EditorSceneDocument` 无场景级 Undo/Redo 栈（修改 Transform 或增删实体无法撤回），且 Hierarchy 面板不支持新建空实体、复制与删除实体。

## 2. `IImGui` 通用输入原语与中文字形补齐
- [ ] 2.1 在 `IMGUIContext/header/IMGUIContext/IImGui.h`、`IMGUIContext/header/IMGUIContext/ImGuiBinding.h` 与 `IMGUIContext/IMGUIContext.cpp` 新增通用原语 `WantTextInput()` 与 `KeyChordPressed(int32_t glfwKey, bool ctrl, bool shift, bool alt)`（复用 `ImGui_ImplGlfw_KeyToImGuiKey` 并检查左右修饰键及 `!superDown`），同步更新 `openspec/changes/archive/2026-10-18-csharp-bindable-surface/evidence/bindable-audit.md`，并核对补齐 `kEditorUiExtraGlyphs` 覆盖 `ImGuiEditorShell`/`EditorSceneDocument`/`SceneUndoOperations`/`ScriptInspector` 新增的全部中文 UI 字形。

## 3. 两层可扩展 `O(k)` 增量事务撤销栈与单实体编解码/索引
- [ ] 3.1 在 `Scripting/Managed/Scene/Scene.cs` 与 `SceneCodec.cs` 补充 `O(1)` 实体 ID 索引辅助（`FindEntity` / `FindEntityIndex` / `InsertEntityAt` / `RemoveEntityById` / `ReplaceEntityById`）与单实体编解码入口（`EncodeEntity` / `DecodeEntity`），确保 `Scene.Entities` 增删改不触发整场景序列化。
- [ ] 3.2 新增 `Scripting/Managed/Editor/UndoHistory.cs`：实现公开可扩展契约 `IUndoOperation`（`ApplyUndo`/`ApplyRedo`/`EstimatedBytes`/`TryMergeWith`）与 `UndoHistory` / `UndoTransaction`（逆序 Undo / 正序 Redo、100 步 + 16 MiB 双维上限、保存基线 `savedCursor` 追踪、分支截断，以及 `OwnerInstance` 标记与 `ClearForOwner` 接入 `GameAssembly` 换代清理防 ALC 泄漏）。
- [ ] 3.3 新增 `Scripting/Managed/Editor/SceneUndoOperations.cs`：实现 4 类纯数据 `O(k)` 内置操作（`TransformDeltaOp` 零 JSON ~96B + 合并、`EntityNameDeltaOp`、`ComponentDeltaOp` 单组件差分、`EntityLifecycleOp` 单实体增删），均同步还原 `SceneInstance.Overrides` 且零游戏 ALC 引用。
- [ ] 3.4 在 `Scripting/Managed/Editor/EditorSceneDocument.cs` 与 `ComponentInspector.cs` 全面接入增量事务栈，实现 `Undo()`、`Redo()`、`CreateEmptyEntity()`、`DuplicateSelectedEntity()`、`DeleteSelectedEntity()`（原子事务同步清理悬空 `transform.parent`）与 `RenameSelectedEntity()`（Hierarchy 按钮置于实体列表下方、Inspector 重命名置于「旋转 / 缩放」下方以兼容既有像素测试），并将 Gizmo `Commit`（单次拖拽合并 1 条 `TransformDeltaOp`）、Inspector `InputFloat` 合并变换、组件增删改/引用组切换、`add-mesh`、`instantiate-scene` 及子场景提取/同步/还原/解包全部接入。
- [ ] 3.5 在 `Scripting/Managed/Editor/ImGuiEditorShell.cs` 与 `AssetInspector.cs` 新增顶部「编辑」菜单（含当前操作名提示）、`AssetInspector.TryUndo/TryRedo/TrySave` 安全方法、焦点路由快捷键（`Ctrl+Z`/`Ctrl+Y`/`Ctrl+Shift+Z`/`Ctrl+S`/`Ctrl+D`/`Delete`，屏蔽 `Play.Busy`/`PendingConfirm`/`SaveAsOpen`/`SaveSubSceneOpen`/`s_confirmProjectManager`/`WantTextInput()`/`CefPanelHost` 聚焦，并在 `AssetInspector` 激活时自动路由至资产文档 Undo/Redo/Save 且屏蔽场景 `Delete`/`Ctrl+D`），并在 `WriteBlock()`、`CurrentStateKey()` 与 `AgentShellSnapshot()`（保持既有 `scene_entity_count` 不变）暴露 `scene_undo`、`scene_redo`、`scene_entities` 读数。

## 4. 单元、万级实体大场景压测、双配置构建与双门禁验收
- [ ] 4.1 在 `Test/GameInputTests/` 新增 `SceneUndoRedoTests.cs` 并接入 `Program.cs`：覆盖 Gizmo 多次 Preview + Commit 合并单步 `TransformDeltaOp`、Cancel 不入栈、Undo 退回保存基线清零 `Dirty`、Redo 与分支截断、双维上限淘汰、新建/重命名/复制/删除实体及悬空 `transform.parent` 原子恢复、**10,000 实体大场景 `O(1)` 压测（验证单步操作数=1、`EstimatedBytes < 2048` 且其余 9,999 个实体对象引用零重建）**、自定义 `IUndoOperation` 扩展与 `TryMergeWith` 及 `ClearForOwner` 清理、以及 Play/弹窗/`AssetInspector` 焦点隔离。
- [ ] 4.2 前台执行 `python build.py --config RelWithDebInfo --update-methods`（刷新 `Tools/CodeGen/binding-methods.lock`）与 `python build.py --config Debug`，确认 `check_bindings.py` 与 `check_bindable_audit.py` 均为 0 问题，并重编 `Samples/PhysicsSandbox3D` 与 `Samples/Mesh3D`。
- [ ] 4.3 运行全量双门禁验收：`GameInputTests`、`CoreTests`（双配置）、`check_interface_encapsulation.py`（双配置 0 违规）、`check_assets.py`、`check_editor_launcher.py`（双配置静默 + 双后端真桌面 `--interactive` 含截图目检）与 `check_project_manager.py`（含新增中文字形静态覆盖校验 + 双配置静默）。
- [ ] 4.4 记录 `evidence/verification.md`，同步 `docs/ROADMAP.md` 与 `docs/testing.md`，归档合并规范并独立提交。
