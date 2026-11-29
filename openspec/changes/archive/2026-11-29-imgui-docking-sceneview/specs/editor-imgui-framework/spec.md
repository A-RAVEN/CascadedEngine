## MODIFIED Requirements

### Requirement: IImGui 五方法必须经 CodeGen 落地且注册路径正确

MUST 有 `imgui_display::IImGui`（`CA_BIND()`），首批 5 方法 `Begin(string,int)→bool`/`End()`/`Button(string)→bool`/`Text(string)`/`Checkbox(string,bool)→bool` 为基线，**表面经 `editor-imgui-docking-sceneview` 扩为六方法（增 `SceneView(string,int,shared_ptr<GPUTexture> const&)→imgui_display::SceneViewRect`）**；IImGui.h「只收五方法/不要往这个头里加」注释 MUST 同步 superseded。由 CodeGen 投影成 `imgui_display__IImGui.Bindings.cpp/.cs`。MUST 登记 build.py CODEGEN_BINDINGS/CODEGEN_REGISTRIES 两表 + `python build.py --config Debug --update-ids` 发号。注册 MUST 落地：IMGUIContext 链 CMake 目标 `ScriptHost` + 补 include；CSharpHost `kBindingPolicies` 补 IImGui 行；ImGuiBinding 经 `SetInterfaceInstance` 登记；C# 经 `get_interface_api` 取到非空。审计 MUST 补 INTERFACES（含 IImGuiUI）+ 主表 IImGui 6 行 + IImGuiUI 反向行 + 「谁实现」表 + 汇总 119→121。聚合产物变化 MUST 按 csharp-bindings 换锚四步更新基线锚（留对照）。

#### Scenario: 绑定产物与注册落地

- **WHEN** 登记两表 + kBindingPolicies + 发号后 `python build.py --config Debug`
- **THEN** MUST 产出 imgui_display__IImGui.Bindings.cpp/.cs（含 SceneView）；审计对账过（主表 IImGui 6 行 + IImGuiUI 反向行 + 汇总 121 + 谁实现表）；C# 经 get_interface_api MUST 取到非空 IImGui；**红态：缺 kBindingPolicies 行则 get_interface_api 返 0、C# 取空**

#### Scenario: 换锚四步留对照

- **WHEN** 聚合 BindingRegistry/EngineApi 产物因新接口变化
- **THEN** MUST 走换锚四步（全绿构建→封存旧锚→新锚重取→逐文件差异入档）；evidence MUST 含旧锚与新锚差异；MUST NOT 悄悄换锚无对照