# Change: add-editor-multi-select-asset-drop-and-prefs (ED-10)

## Why

`ED-09` 已打通树形 Hierarchy、内置 Inspector 组件编辑、结构化 Console 与视口增量吸附，但日常关卡搭建仍存在三项明显效率瓶颈：从资产浏览器放置 `.scene`/`.mesh`/`.obj` 仍需右键或详情按钮而无法直接拖放到 Hierarchy/SceneView；Hierarchy 仅支持单选，清理或调整一批物体只能逐个点删/逐个拖父级；编辑器吸附步进、相机速度、Console 过滤和面板偏好每次重开都会重置。

## What Changes

- **纯 ImGui 修饰键查询原语（`IImGui::KeyModifiers()`）**：在 `IMGUIContext/header/IMGUIContext/IImGui.h`、`ImGuiBinding.h` 与 `IMGUIContext.cpp` 仅新增 1 个纯 Dear ImGui 原语 `uint32_t KeyModifiers()`（返回 `Ctrl`/`Shift`/`Alt` 位掩码，零编辑器业务耦合；经 `python build.py --config Debug --update-methods` 向 `binding-methods.lock` 追加 1 槽至 604，`interface-ids.lock` 零变更）。
- **资产浏览器跨面板拖放直接实例化（`EditorWeb` → `Hierarchy` / `SceneView`）**：复用既有 `asset-authoring`（`action: "drag"`）+ `IImGui.EmbeddedPress()` + 票据确认机制，在托管侧扩展统一跨面板投放路由（兼容分根工程 `CAResources/*.obj` 与 `CAAssets/*.scene`/`.mesh`），支持将 `.scene`（挂载至父实体时同步写入 `SceneInstanceOverrides` 确保保存重开不丢失）、`.mesh`（含无源只读产物，自动双写 `MeshGuid`）与 `.obj` 直接拖拽释放至 Hierarchy 实体行、Hierarchy 根投放区或 SceneView 视口，同时 100% 保持既有 Inspector `ReferenceFields` 字段拖放零回归。
- **Hierarchy 多选批量操作与单步 `O(k)` 原子撤销**：在 `EditorSceneDocument` 中引入多选状态（`PrimarySelection` + `SelectionAnchor` + `SelectedIds`），支持点击单选、`Ctrl+Click` 增减选与 `Shift+Click` 按当前可见行范围连选；支持单步 `O(k)` 原子 Undo/Redo 的批量删除（含悬空子父引用清理）、批量复制（去重嵌套后代防重复克隆）、批量拖拽改父级（全批先验环与 TRS 剪切、任一失败整批零修改）及 Inspector 多选摘要与批量位移增量微调。
- **编辑器偏好持久化（`<project>/.cascaded/editor_prefs.json`）**：新增 `EditorPreferencesStore`，仅在偏好发生变更（dirty-only）时将吸附开关/步进预设、SceneView 相机速度、Console 级别/折叠/过滤、改父保持世界位姿及面板显隐偏好原子落盘至 `<project>/.cascaded/editor_prefs.json`，启动时加载校验并对损坏/链接/版本不符文件安全降级为默认值；纯静默/无修改打开工程零文件写入。

## Capabilities

### New Capabilities
- `editor-multi-select-asset-drop-and-prefs`: 资产浏览器跨面板拖放实例化、Hierarchy 多选批量编辑与单步 `O(k)` 原子撤销，以及工程级 `.cascaded/editor_prefs.json` 偏好持久化契约。

### Modified Capabilities
- `editor-level-authoring-workflow`: 扩展 `IImGui` 新增 `KeyModifiers()` 纯原语（方法锁 603 → 604），并将 Hierarchy 与 Inspector 契约演进为向后兼容多选与跨面板资产投放。

## Impact

- **受影响模块**：`IMGUIContext/header/IMGUIContext/IImGui.h`、`IMGUIContext/header/IMGUIContext/ImGuiBinding.h`、`IMGUIContext/IMGUIContext.cpp`（`KeyModifiers()` 实现 + 新增中文 UI 字形与符号）、`Tools/CodeGen/binding-methods.lock`（仅追加 1 槽至 604）、`Scripting/Managed/ProjectRendering.cs`、`Packages/Math3D/SceneViewCamera3D.cs`、`Scripting/Managed/Editor/ReferenceFields.cs`、`Scripting/Managed/Editor/AssetAuthoring.cs`、`Scripting/Managed/Editor/EditorService.cs`、`Scripting/Managed/Editor/EditorSceneDocument.cs`、`Scripting/Managed/Editor/ImGuiEditorShell.cs`、`Scripting/Managed/Editor/EditorPreferences.cs`（新增）、`EditorWeb/src/assets.ts`、`Test/GameInputTests/`、`Tools/check_project_manager.py`、`Tools/check_editor_launcher.py`。
- **封装与向后兼容**：严格遵守 `AGENTS.md` 接口封装规范，零编辑器语义进入 `IImGui`；`EditorSceneDocument.Selection` 保持与 `PrimarySelection` 一致确保既有单选调用方零回归；`editor_prefs.json` 绝不写入 `CAResources/`、`CAAssets/` 或只读 Engine SDK。
