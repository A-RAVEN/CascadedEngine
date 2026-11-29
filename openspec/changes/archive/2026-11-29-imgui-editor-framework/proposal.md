# Proposal: imgui-editor-framework（首批：最小绑定切片）

## Why

引擎里 ImGui 已就位（`IMGUIContext` 走 renderBackend 渲染、1.91.6 docking），但无 C# 可调面。按项目 CodeGen 方案接 ImGui。**经两轮对抗审查，完整框架（C# EditorWindow/GUI + Image 桥 + InputText + 反向帧回调 + 编辑器接入）集成点太多、技术与可测性设计未落地，一次做收敛不了**。用户裁定切最小可测首批：先把「C# 经 CodeGen 绑定调 ImGui → ImGuiBinding → renderBackend 渲染」这条链路钉死、可红绿，其余后置另立 change。

## What Changes（首批最小切片）

- **`IImGui` 正向 `CA_BIND` 门面，仅 5 个简单方法**：`Begin(string,int)→bool` / `End()` / `Button(string)→bool` / `Text(string)` / `Checkbox(string,bool)→bool`。形状全在生成器现有投影矩阵（string/bool/int），**不含 Image/InputText**（桥接/截断语义复杂，后置）。
- **`ImGuiBinding : IImGui` 实现**（IMGUIContext 模块）转发 `ImGui::`。
- **正确注册落地**（两轮审查硬点）：IMGUIContext 链 CMake 目标 **`ScriptHost`**（非 ScriptHost_Interface）+ 补 include 目录；CSharpHost **`kBindingPolicies` 补 IImGui 行**（否则 ApplyPolicies→Unregistered→get_interface_api 返 0）；经 `SetInterfaceInstance` 登记（照 IResourceRegistry CSharpHost.cpp:547-548）；**C# 实际经 `get_interface_api` 取**（验收测这条路径，非 GetInterfaceInstance）。
- **绑定落地**：build.py CODEGEN_BINDINGS/CODEGEN_REGISTRIES 登记 IImGui；`python build.py --config Debug --update-ids` 发号；check_bindable_audit INTERFACES + 主审计表补 5 行 + **「谁实现」表补 IImGui 正向行**（csharp-reverse-interface spec:43）；聚合登记表产物变化→**按 csharp-bindings spec:421-430 换锚四步程序更新基线锚**（当前 221 条）。
- **C++ tester 可测 demo**（具体可红绿）：新测试驱动 IMGUIContext 帧，在 NewFrame/Render 间调 ImGuiBinding（C++ 直调证明 impl+渲染）+ C# 探针经绑定 forward 调 IImGui.Button；**输入注入** io.AddMouseButtonEvent 带 Button 坐标 + 按下/释放两帧；**读数文件**（C# 探针写返回值→C++ 读，照项目既有探针方向）；**独立 oracle**（ImGui::GetItemRectMin/Max 取 Button 矩形，非被测框架自报）。
- **生成器诚实**：5 方法形状生成器已支持（string 返回带参由 bc9b5ad9dd 补齐），本批预期不改生成器；若缺能力显式扩展留对照。验收判据用**允许清单 + compile_commands.json 文件路径口径**（非符号串 grep）。

## Capabilities

### New Capabilities
- `editor-imgui-framework`: 首批最小绑定切片——IImGui 5 方法正向绑定 + ImGuiBinding 实现 + 正确注册（ScriptHost/kBindingPolicies/get_interface_api）+ C++ tester 可测 demo（输入注入/读数/独立 oracle）；渲染走 renderBackend。

### Modified Capabilities
（无 spec 级要求改动：审计补行/「谁实现」表是合规落地；基线锚更新走既有换锚程序；要求文本不变。）

## Impact

- `IMGUIContext/`：IImGui 头 + ImGuiBinding 实现 + 链 ScriptHost + include 目录。
- `CSharpHost/`：kBindingPolicies 补 IImGui 行 + SetInterfaceInstance 登记。
- `build.py` 两表 + `Tools/CodeGen/check_bindable_audit.py` INTERFACES + 主审计表 + 「谁实现」表 + interface-ids.lock 发号。
- `Test/GPUBackendTester/`：新可测 demo 测试（输入注入/读数/独立 oracle）。
- 绑定基线锚：聚合产物变化，换锚四步程序。
- **后置另立 change**：C# EditorWindow/GUI 框架、Image 桥接、InputText、IImGuiUI 反向帧回调、编辑器宿主接入/WebView2 并存。

## 后置清单（明确不在本批）

C# 框架（EditorWindow 命名须避现有 Scripting.Managed.Editor.EditorWindow 冲突）/ GUI 12 控件 / Image 句柄→context 桥（需改 PrepareSingleViewGUIResources 不 AllocImage）/ InputText（ImGui 无截断标志，需另设容量语义）/ 反向 OnFrame 帧回调（Bind+Create+取代理+Tick 驱动）/ 编辑器接入。这些各自独立成 change，待本批绑定链路证明后推进。