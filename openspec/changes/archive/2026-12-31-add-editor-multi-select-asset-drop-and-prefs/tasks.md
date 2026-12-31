# Tasks: add-editor-multi-select-asset-drop-and-prefs (ED-10)

## 1. Pure ImGui `KeyModifiers()` Primitive & Binding Lock Update

- [x] 1.1 [US2] 在 `IMGUIContext/header/IMGUIContext/IImGui.h`、`IMGUIContext/header/IMGUIContext/ImGuiBinding.h`（具体实现类）与 `IMGUIContext/IMGUIContext.cpp` 新增纯 Dear ImGui 原语 `uint32_t KeyModifiers()`（返回 `kKeyModCtrl | kKeyModShift | kKeyModAlt` 位掩码，零编辑器耦合），并通过 `python build.py --config Debug --update-methods` 仅追加 1 物理槽至 `Tools/CodeGen/binding-methods.lock`（603 → 604，`interface-ids.lock` 零变更）。
- [x] 1.2 [US1-3] 将本 change 新增的全部编辑器中文 UI 字符及符号（如使用 `Δ`）补充至 `IMGUIContext/IMGUIContext.cpp` `kEditorUiExtraGlyphs`，并将 `EditorPreferences.cs` 及符号校验纳入 `Tools/check_project_manager.py` 静态字形覆盖扫描。

## 2. Cross-Panel Asset Browser Drag-Drop Instantiation

- [x] 2.1 [US1] 重构 `Scripting/Managed/Editor/ReferenceFields.cs`、`AssetAuthoring.cs` 与 `Scripting/Managed/Editor/ImGuiEditorShell.cs` 的 `EmbeddedPress()` 帧推进为统一单帧投放路由：以工程身份+文档代次维持手势有效并保留拖出资产实际根目录（兼容分根工程 `CAResources/*.obj` 与 `CAAssets/*.scene`/`.mesh`），Inspector 隐藏时不取消跨面板手势；保留 `ReferenceFields` 字段悬停高优先级消费（100% 零回归），未被字段消费的释放路径分发至悬停中的 Hierarchy 实体行、Hierarchy 根投放区或 SceneView 视口。
- [x] 2.2 [US1] 在 `Scripting/Managed/Editor/EditorSceneDocument.cs` 新增 `DropAssetFromBrowser(string assetRoot, string assetPath, string targetParentId)`，支持 `.scene` 子场景实例化（挂接至 `targetParentId` 时复用 `ReparentEntity` 覆盖语义在快照前记录 `transform.parent` 实例覆盖确保保存重开经 `SyncScene` 不丢失、保留循环守卫）、`.mesh`（含无源产物，自动双写 `MeshGuid`）与 `.obj` 添加网格（可选挂接至 `targetParentId`），统一单步 `UndoHistory` 入栈并安全拒止 Play 期、无场景态及不支持后缀。
- [x] 2.3 [US1] 更新 `EditorWeb/src/assets.ts` 确保 `.scene`、`.mesh`（`mesh-artifact`）与 `.obj` 条目支持既有 `asset-authoring`（`action: "drag"`）手势拖出，并运行 `npm run build` 验证前端编译通过。

## 3. Hierarchy Multi-Select & Single-Step `O(k)` Atomic Batch Editing

- [x] 3.1 [US2] 扩展 `Scripting/Managed/Editor/EditorSceneDocument.cs` 实现多选状态（`SelectedIds`、`SelectionAnchor`、`IsSelected`，保持既有 `Selection` 兼容主选），在 Hierarchy 绘制中接入 `ui.KeyModifiers()` 实现点击单选、`Ctrl+Click` 增减选与 `Shift+Click` 可见行连续范围选择（保持锚点），并在 Undo/Redo/切场景后自动清理悬空 ID。
- [x] 3.2 [US2] 在 `EditorSceneDocument.cs` 实现四项单步 `O(k)` 原子批量事务：
  - `DeleteSelectedEntities()`（批量删除 + 清理未删子实体悬空 `transform.parent`，单步撤销还原顺序与父链）；
  - `DuplicateSelectedEntities()`（顶层去重克隆 + 重映射组内父链，单步撤销并选中新克隆集）；
  - `ReparentEntities(...)`（Hierarchy 拖任一选中项自动触发整批改父；两阶段全批先验环与 TRS 剪切，任一失败整批零修改）；
  - `ApplyBatchPositionOffset(dx, dy, dz)` 与多选 Inspector 面板（「已选中 N 个实体」、`ΔX/ΔY/ΔZ` 偏移微调、批量复制/删除/移至根级，Play 期禁用）。
- [x] 3.3 [US2] 将顶部 `编辑` 菜单与快捷键（`Delete`、`Ctrl+D`）无缝对接至批量删除与批量复制，并保持单选场景行为 100% 一致。

## 4. Editor Preferences Persistence (`.cascaded/editor_prefs.json`)

- [x] 4.1 [US3] 新增 `Scripting/Managed/Editor/EditorPreferences.cs`（`EditorPreferencesData` + `EditorPreferencesStore`）：实现 schema v1 序列化/加载/数值裁剪/损坏安全降级、防重解析点校验、`CASCADED_EDITOR_NO_PREFS=1` 隔离、dirty-only 500ms 防抖原子写盘与关闭刷盘。
- [x] 4.2 [US3] 在 `ImGuiEditorShell.cs`、`Scripting/Managed/ProjectRendering.cs` 与 `Packages/Math3D/SceneViewCamera3D.cs` 接入偏好读写：自动加载并同步 `snapEnabled`、`snapPresetIndex`、`sceneCameraSpeed`（范围 `[0.25, 20.0]`，新增工具栏速度调节并乘入 `SceneViewCamera3D.Navigate` 最终平移速度、仅作用于 `ViewportPurpose.Preview` 绝不影响 `Game` 视口）、`consoleShowInfo/Warn/Error/Collapse/Filter`、`keepWorldOnReparent` 及各面板显隐开关；未修改偏好时确保零磁盘写入；在 `Tools/check_editor_launcher.py --interactive` 中透传 `CASCADED_EDITOR_NO_PREFS=1`（保持静默纯净环境门禁原样）。

## 5. Automated Unit Tests, GPU/Launcher Regression & Dual Gates

- [x] 5.1 [US1-3] 在 `Test/GameInputTests/` 新增 `EditorMultiSelectDropPrefsTests.cs` 并接入 `Program.cs`：覆盖真实票据握手的跨面板拖放 `.scene`（挂父后保存重开经 `SyncScene` 验证父关系保留）、分根 `CAResources/*.obj`、无源 `.mesh`、非法后缀、Play 期拒止、Inspector 隐藏不取消手势与 `ReferenceFields` 优先级共存；`Ctrl`/`Shift` 多选状态机、嵌套父子批量复制去重、批量删除悬空父引用恢复、批量改父环/剪切整批原子回滚、批量位移单步 `O(k)` 撤销；以及 `EditorPreferencesStore` 正常往返、dirty-only 零写入、损坏 JSON/越界值降级、Windows Junction 拒写与 `CASCADED_EDITOR_NO_PREFS=1` 隔离。
- [x] 5.2 [US1-3] 扩展 C++ FFI/ImGui 回归用例（如 `TestEditorImGuiShell` 或 `CoreTests`）覆盖 `IImGui::KeyModifiers()` 位掩码边界，并检查既有 `ReferenceTests`、`EditorLevelAuthoringTests`、`SceneUndoRedoTests` 零回归。
- [x] 5.3 [US1-3] 前台执行 `python build.py --config RelWithDebInfo` 与 `python build.py --config Debug`（验证 `BUILD SUCCESSFUL`、`check_bindings.py` 53 接口 / 604 槽 / 0 问题），运行全量静默门禁（`CoreTests`、`GameInputTests`、`AudioPackageTests`、`check_interface_encapsulation.py` 双配置、`GPUBackendTester` 回归、`check_project_manager.py` 静态字形覆盖、`check_external_project.py`、`check_editor_launcher.py` 双配置静默）与真桌面 `--interactive` 双门禁，整理证据后归档。
