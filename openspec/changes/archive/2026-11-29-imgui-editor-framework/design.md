# Design: imgui-editor-framework（首批最小绑定切片）

## Context

- ImGui 就位：`IMGUIContext::UpdateIMGUI`（:639）NewFrame（:654）/Render（:666）；`PrepareSingleViewGUIResources`（:789）译 ImDrawData→renderGraph（AllocBuffer:829/ScheduleData:845/CreateShaderStruct:816），零裸 API。
- **注册路径（两轮审查核实）**：C# 经 `get_interface_api` 取接口（非 GetInterfaceInstance 直调）；CSharpHost `kBindingPolicies` 决定接口是否注册（缺行→ApplyPolicies→Unregistered→get_interface_api 返 0）；实例经 `SetInterfaceInstance` 登记（IResourceRegistry 在 CSharpHost.cpp:547-548）；实例表 :466-509。CMake 目标真名 **`ScriptHost`**（Interface/ScriptHost/CMakeLists.txt:1/6，消费者写 `PRIVATE ScriptHost`），**ScriptHost_Interface 不存在**。
- **绑定落地**：build.py CODEGEN_BINDINGS(:1145)/CODEGEN_REGISTRIES(:1233) 两硬编码表；发号 `python build.py --config Debug --update-ids`；审计 check_bindable_audit.py INTERFACES(:27) + 主审计表（14 接口/114 方法）+ **「谁实现」表**（csharp-reverse-interface spec:43）；聚合产物 BindingRegistry.Bindings.h/.cpp + EngineApi.Bindings.cs 在基线锚（当前 221 条）；换锚四步程序 csharp-bindings spec:421-430。
- **可测既有方向**：C# 探针写读数文件→C++ 读（项目既有探针模式）；io.AddMouseButtonEvent/AddKeyEvent/AddInputCharacter 真（imgui.h:2419/2422/2427，IMGUIContext.cpp:157/172 已用）；ImGui::GetItemRectMin/Max 可取控件矩形（独立 oracle）。

## Goals / Non-Goals

**Goals:**
- IImGui 5 方法（Begin/End/Button/Text/Checkbox）正向绑定经 CodeGen 落地 + 正确注册。
- C++ tester 可测 demo：输入注入（坐标+按下/释放帧序）+ 读数文件 + 独立 oracle，红绿可失败。
- 渲染走 renderBackend；审计/基线锚合规落地。

**Non-Goals（后置另立 change）:**
- C# EditorWindow/GUI 框架、Image 桥接、InputText、IImGuiUI 反向帧回调、编辑器宿主接入/WebView2 并存。

## Decisions

**D1 注册落地**：IImGui 头放 IMGUIContext；IMGUIContext CMake 链 `ScriptHost` + 补 include 目录（避 C1083）；CSharpHost `kBindingPolicies` 补 IImGui 行；ImGuiBinding 经 `SetInterfaceInstance` 登记；C# 经 `get_interface_api` 取（验收测此路径）。

**D2 IImGui 5 方法**：`Begin(string,int)→bool`/`End()`/`Button(string)→bool`/`Text(string)`/`Checkbox(string,bool)→bool`。出参→返回（Checkbox bool*→返回），flags→int32。生成器现有形状（string 返回带参已备）。

**D3 绑定落地 + 换锚**：build.py 两表登记 IImGui；发号；审计 INTERFACES + 主表补 5 行（114→119）+ 「谁实现」表补 IImGui 正向行；聚合产物变化按 csharp-bindings spec:421-430 **换锚四步**（全绿构建→封存旧锚→新锚重取→逐文件差异入档），点名当前 221 条锚 + check_binding_baseline.py 命令。编号追加不重排既有行。

**D4 可测 demo（具体可红绿）**：新测试 `TestImGuiBinding`（独立进程）：
- 建 IMGUIContext + host，登记 ImGuiBinding；C# 探针（照既有探针模式，host.Tick 驱动）经绑定调 IImGui.Begin("绑定测试窗")/Button("点击我")/Checkbox/End，**写返回值到读数文件**。
- C++ tester 包帧：IMGUIContext NewFrame → host.Tick（C# 探针画 UI）→ ImGui::Render → renderBackend Draw。
- **输入注入**：先画一帧取 Button 矩形（ImGui::GetItemRectMin/Max，独立 oracle），算中心坐标；帧 N `io.AddMouseButtonEvent(0,true)` 于中心、帧 N+1 `io.AddMouseButtonEvent(0,false)`（ImGui Button 需 click+release 两帧）；帧 N+2 读 C# 探针写的 Button 返回值。
- **独立 oracle**：Button 矩形来自 ImGui::GetItemRectMin/Max（不经被测绑定）；Button 返回值来自 C# 读数文件；断言「有点击→true / 无点击→false」。
- **红态**：去掉 ImGuiBinding.Button 转发（空实现 return false）→ 有点击读数仍 false → 红。Checkbox 同理（注入翻转→返回值变）。
- 截图核对写死值：窗口标题「绑定测试窗」、Button 标签「点击我」、Button 矩形坐标（容差±2px）。

**D5 生成器诚实 + 判据口径**：5 方法形状生成器已支持，本批预期不改生成器；验收用**允许清单**（生成器源码改动文件白名单，本批预期空）+ **compile_commands.json 文件路径口径**查 ImGui_ImplVulkan/DX12 不参与编译（非符号串 grep，避免 GLOB 假绿）。git 判据对未跟踪新文件用**文件内容哈希比对**（非 git diff，避免恒空）。

**D6 渲染零裸后端**：C# 探针画的 UI 经 IMGUIContext 现有 renderGraph 路径；编译清单无 imgui_impl_vulkan/dx12。

## Risks / Trade-offs

- **C# 探针帧驱动**：host.Tick 须在 IMGUIContext NewFrame/Render 之间，tester 包帧保证；探针经既有 host 机制运行，不引反向绑定。
- **输入注入坐标**：Button 矩形首帧取（独立 oracle），注入用该坐标；窗口布局变动需重取。
- **换锚**：聚合产物必变，走四步程序留对照，不悄悄放宽守卫。
- **scope 小**：本批只证明绑定链路，不代表编辑器可用；框架/Image/InputText/反向/编辑器各自后置。