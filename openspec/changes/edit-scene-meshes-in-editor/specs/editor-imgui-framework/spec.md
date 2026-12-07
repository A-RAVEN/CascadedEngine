## MODIFIED Requirements

### Requirement: IImGui 五方法必须经 CodeGen 落地且注册路径正确

MUST 有 `imgui_display::IImGui`（`CA_BIND()`），首批 5 方法 `Begin(string,int)→bool`/`End()`/`Button(string)→bool`/
`Text(string)`/`Checkbox(string,bool)→bool` 为基线，**表面经 `editor-imgui-docking-sceneview` 扩为六方法**
（增 `SceneView(string,int,shared_ptr<GPUTexture> const&)→imgui_display::SceneViewRect`），本批再新增 `InputFloat(string label, float value) → float` 供 Inspector 编辑单个坐标，表面共七方法；IImGui.h
「只收五方法/不要往这个头里加」注释 MUST 同步 superseded。由 CodeGen 投影成
`imgui_display__IImGui.Bindings.cpp/.cs`。MUST 登记 build.py CODEGEN_BINDINGS/CODEGEN_REGISTRIES 两表 +
`python build.py --config Debug --update-ids` 发号。注册 MUST 落地：IMGUIContext 链 CMake 目标 `ScriptHost`
（非 ScriptHost_Interface）+ 补 include 目录；CSharpHost `kBindingPolicies` 补 IImGui 行；ImGuiBinding 经
`SetInterfaceInstance` 登记；C# 经 `get_interface_api` 取到非空。审计 MUST 补 INTERFACES（含
`imgui_display::IImGuiUI`）+ 主表 IImGui 7 行 + IImGuiUI 反向行 + 「谁实现」表 + 按当前登记表更新汇总。
聚合产物变化 MUST 按 csharp-bindings 换锚四步更新基线锚（留对照）。

#### Scenario: 绑定产物与注册落地

- **WHEN** 登记两表 + kBindingPolicies + 发号后 `python build.py --config Debug`
- **THEN** MUST 产出 imgui_display__IImGui.Bindings.cpp/.cs（含 SceneView）；审计对账过（主表 IImGui 7 行 +
  IImGuiUI 反向行 + 与当前登记表一致的汇总 + 谁实现表）；C# 经 get_interface_api MUST 取到非空 IImGui；
  **红态：缺 kBindingPolicies 行则 get_interface_api 返 0、C# 取空**

#### Scenario: 换锚四步留对照

- **WHEN** 聚合 BindingRegistry/EngineApi 产物因新接口变化
- **THEN** MUST 走换锚四步（全绿构建→封存旧锚→新锚重取→逐文件差异入档）；evidence MUST 含旧锚与新锚差异；
  MUST NOT 悄悄换锚无对照

### Requirement: ImGuiBinding 转发必须经输入注入可红绿

`ImGuiBinding : IImGui` MUST 逐方法转发 `ImGui::`。交互方法（Button/Checkbox）MUST 经测试 harness 输入注入产生可红绿读数：Button 用 io.AddMouseButtonEvent 于 Button 矩形中心、按下+释放两帧；C# 探针写返回值到读数文件、C++ 读。`SceneView` MUST 转发到 IMGUIContext 的显示侧（开窗 / 绑外部纹理 / 记录矩形），**不**自己重实现显示链路。

#### Scenario: 按钮点击真转发

- **WHEN** harness 取 Button 矩形中心注入按下+释放两帧，读 C# 探针写的返回值
- **THEN** 有点击 MUST 返回 true、无点击 MUST 返回 false；**红态：去 ImGuiBinding.Button 转发（空实现 return false）则有点击仍 false**

#### Scenario: 复选框翻转

- **WHEN** 注入点击 Checkbox
- **THEN** 返回值 MUST 翻转（真转发 ImGui::Checkbox）；**红态：去转发则返回值不变**

#### Scenario: Inspector 数值输入经绑定传回编辑值

- **WHEN** Inspector 用不同标签显示三个 InputFloat 控件，用户向一轴提交新数值
- **THEN** 生成绑定 MUST 传回该轴的编辑值，其余控件仍返回原值，空实现或总是返回入参会使验收失败
