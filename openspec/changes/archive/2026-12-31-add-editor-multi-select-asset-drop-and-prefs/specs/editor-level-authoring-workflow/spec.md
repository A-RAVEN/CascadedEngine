# Delta for editor-level-authoring-workflow

## MODIFIED Requirements

### Requirement: 通用 IImGui 拖放与缩进原语（零耦合 + 方法锁受控演进）

`imgui_display::IImGui` MUST 仅以纯 Dear ImGui 转发方式暴露通用拖放、缩进与修饰键查询原语：`BeginDragDropTextSource(payloadType, payload, previewText)`（返回拖放源是否处于活跃态；空载荷以 `nullptr, 0` 传递；拒绝空、`'_'` 开头或超 31 字节 `payloadType`）、`AcceptDragDropTextTarget(payloadType)`（在 `EndDragDropTarget()` 前拷贝完整 UTF-8 载荷至 `m_AcceptedText`）、`Indent(width)`、`Unindent(width)`（`width <= 0` 或非有限值安全忽略）与 `KeyModifiers()`（返回 `ImGui::GetIO().KeyCtrl / KeyShift / KeyAlt` 对应的无符号位掩码，零编辑器语义）；绑定方法槽 MUST 经 `python build.py --config Debug --update-methods` 仅向 `Tools/CodeGen/binding-methods.lock` 追加 `KeyModifiers` 1 槽（603 → 604），保持 `interface-ids.lock` 与其余 52 个接口的物理方法表不变；新增全部中文 UI 字形与所需符号（含 `Δ` 如使用）MUST 纳入 `kEditorUiExtraGlyphs` 并通过静态覆盖检查。

#### Scenario: 跨 FFI 拖放、缩进与修饰键原语边界输入安全且无栈泄漏
- **WHEN** 托管侧调用 `BeginDragDropTextSource` / `AcceptDragDropTextTarget` / `Indent` / `Unindent` / `KeyModifiers`（含 UTF-8 中文载荷、空载荷 `""`、非法 `""` / `"_INTERNAL"` / 32+ 字节类型名、`width = 0` / `NaN`、修饰键位掩码读取与正常拖放投递）
- **THEN** 非法类型名与零/非有限缩进 MUST 安全无副作用且不触发 Dear ImGui Debug 断言，有效投递 MUST 经 `AcceptedText()` 完整读回 UTF-8 载荷，`KeyModifiers()` 返回仅含合法位掩码（`0..7`），且跨 FFI 调用后下一帧 UI 状态保持正常

#### Scenario: 新增编辑器中文与 UI 符号 100% 静态覆盖
- **WHEN** 运行 `Tools/check_project_manager.py` 的静态字形覆盖校验（覆盖 `ProjectManagerShell.cs`、`ProjectManagerStore.cs`、`ImGuiEditorShell.cs`、`EditorSceneDocument.cs`、`EditorPreferences.cs` 与符号表）
- **THEN** 所有新增中文与界面符号 MUST 均存在于 `kEditorUiExtraGlyphs`，缺失计数为 `0`
