# Proposal — ED-07 (`add-scene-undo-redo-and-hierarchy-editing`)

## Why

当前 CascadedEngine 的编辑器虽已具备资产文档级撤销/重做（`AssetHistory`）、场景打开/保存、SceneView 点选与三轴 Gizmo，但**场景编辑本体仍缺少两项关卡搭建最高频的基础能力**：
1. **无场景级 Undo / Redo（`Ctrl+Z` / `Ctrl+Y`）**：Gizmo 拖拽错位、误改 Transform 或组件字段、误实例化/误删实体后只能靠“放弃修改并重开场景”回退，且无法在撤回至保存基线时自动清除 `*` 脏标记。若直接做整场景全量快照，在万级实体大场景下每次微调都会退化为 `O(N)` 序列化与 MB 级内存开销，且难以扩展到未来的非实体编辑器工具（地形、样条、导航等）。
2. **Hierarchy 缺少基本实体编辑能力**：目前 Hierarchy 仅支持单击选择实体，无法直接在面板中创建空实体、复制选中实体、重命名实体或删除实体（删除时也需同步处理子实体指向被删实体的悬空 `transform.parent` 引用）。

同时，要让 `Ctrl+Z` / `Ctrl+Y` / `Ctrl+S` / `Ctrl+D` / `Delete` 等快捷键在 ImGui 面板、文本框、资产检查器（`AssetInspector`）、CEF 资产浏览器和试玩模式间稳定工作且绝不误触，需要在 `IImGui` 公开契约补充最小通用输入原语（`WantTextInput()` 与 `KeyChordPressed(...)`），严格避免把编辑器专用语义塞进 C++ 通用接口。

## What Changes

1. **通用 `IImGui` 输入原语（`IMGUIContext`）**：
   - 在 `IMGUIContext/header/IMGUIContext/IImGui.h` 新增 2 个维度无关、业务无关的通用原语：
     - `virtual bool WantTextInput() = 0;`（直接转发 `ImGui::GetIO().WantTextInput`）
     - `virtual bool KeyChordPressed(int32_t glfwKey, bool ctrl, bool shift, bool alt) = 0;`（GLFW 键码映射至 `ImGuiKey` + 精确修饰键检查 + `ImGui::IsKeyPressed(..., false)`）
   - 补齐 `IMGUIContext/IMGUIContext.cpp` 的 `kEditorUiExtraGlyphs`（确保新增中文菜单与按钮零 `?` 缺字）。
2. **两层可扩展、大场景 `O(k)` 增量事务撤销栈（`UndoHistory` + 细粒度纯数据 Delta）**：
   - **第一层（通用事务与操作契约，面向未来任意类型扩展）**：
     - 在 `Scripting/Managed/Editor/UndoHistory.cs` 提供公开 `IUndoOperation`（`ApplyUndo()`、`ApplyRedo()`、`EstimatedBytes`、`TryMergeWith(IUndoOperation)`）与 `UndoHistory` / `UndoTransaction`：支持多条异构操作打包为 1 步原子事务（Undo 逆序、Redo 正序）、步数上限（100 步）+ 内存预算（`EstimatedBytes` 上限）双维裁剪、`savedCursor` 保存基线追踪（退回保存点自动归零 `Dirty`）、以及面向可回收 `AssemblyLoadContext` 的 `OwnerInstance` 归属标记与 `ClearForOwner` 自动清理（防热重载 ALC 泄漏）。
   - **第二层（细粒度内置纯数据 Delta，大场景 `O(k)` 且零 ALC 引用）**：
     - 在 `Scripting/Managed/Editor/SceneUndoOperations.cs` 提供 4 类纯数据内置操作（`Scripting.Managed` 内置，不持有游戏程序集对象引用，C# 热重载后历史 100% 保留）：
       - `TransformDeltaOp`（~96 B，零 JSON，仅存 `EntityId` + 改前/改后 `Position/Rotation/Scale` + `SceneInstanceOverrides` 增量位，支持连续拖拽合并）；
       - `EntityNameDeltaOp`（仅存 `EntityId` + 改前/改后 `Name` + 覆盖位）；
       - `ComponentDeltaOp`（仅存 `EntityId` + `ComponentId` + **单个组件**改前/改后 JSON 字节 + 覆盖位——任何新增 `[SceneComponent]` 零代码自动接入）；
       - `EntityLifecycleOp`（仅存单个受影响实体的 `EntityId` + 原列表索引 + `SceneCodec.EncodeEntity` 单实体字节，用于新建/复制/删除/拖入网格/子场景实例化）；
     - 同步提供 `Scene.FindEntityIndex(string id)` / `SceneCodec.EncodeEntity` / `SceneCodec.DecodeEntity`（维护轻量 `id -> index` 查找表），使 `10,000+` 实体大场景下修改/撤销/重做单实体均保持 `O(1)` 耗时与百字节级内存，绝不整场景重编。
3. **「编辑」主菜单、Hierarchy 快捷操作栏与焦点路由快捷键（`ImGuiEditorShell` / `EditorSceneDocument`）**：
   - 顶部主菜单栏在「文件」与「窗口」之间新增「编辑」菜单：`撤销 (Ctrl+Z)`、`重做 (Ctrl+Y)`、`新建空实体`、`复制选中实体 (Ctrl+D)`、`删除选中实体 (Del)`（菜单项动态显示当前撤销/重做步标签与启用态）。
   - Hierarchy 面板在实体列表下方（`ui.Separator()` 之后，确保不偏移既有 C++ 像素点击测试坐标）新增紧凑操作栏（`+ 空实体`、`复制`、`删除`），Inspector 在「旋转 / 缩放」下方新增当前实体名称编辑框（回车提交并记录 `EntityNameDeltaOp`）。
   - 快捷键 `Ctrl+Z` / `Ctrl+Y` / `Ctrl+Shift+Z` / `Ctrl+S` / `Ctrl+D` / `Delete` 严格门控：试玩期（`Play.Busy`）、确认/保存弹窗期、ImGui 文本输入期（`WantTextInput()`）或 CEF 资产面板聚焦期绝不误触场景；当 `AssetInspector` 存在激活文档时，`Ctrl+Z` / `Ctrl+Y` 自动路由至 `AssetInspector` 资产文档撤销栈（`Ctrl+D` / `Delete` 不误删场景实体）。
   - 在 `ImGuiEditorShell.WriteBlock()`、`CurrentStateKey()` 与 `AgentShellSnapshot()`（`ui-query`，保持既有 `scene_entity_count` 不变）暴露 `scene_undo`、`scene_redo` 与 `scene_entities` 读数。

## Impact

- **接口封装**：`IImGui` 仅新增 2 个纯 ImGui 通用原语（零编辑器专用概念）；`IUndoOperation` 为通用编辑器撤销契约，可选包与未来自定义工具（地形、样条、脚本）均仅经公开契约接入，无反向依赖。
- **向后兼容**：`.scene` 文件格式零改动；既有 `TestEditorAgentControl`、`check_editor_launcher.py` 与 `check_project_manager.py` 保持完全兼容。
- **大场景保障**：新增 10,000 实体大场景基准/压测单测，硬断言单实体编辑/撤销/重做仅记录 1 条增量操作且单步估算字节 `< 2 KiB`、不触发整场景编码。
