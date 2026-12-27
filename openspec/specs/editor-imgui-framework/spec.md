# editor-imgui-framework Specification

## Purpose

ImGui 的 C# 可调面：`imgui_display::IImGui` **6 方法**（`Begin` / `End` / `Button` / `Text` / `Checkbox` 为
`imgui-editor-framework` 首批基线，`SceneView` 由 `editor-imgui-docking-sceneview` 扩展）经 CodeGen 生成绑定、
由 `ImGuiBinding` 逐方法转发 `ImGui::`，注册路径走 CMake 目标 `ScriptHost` + `kBindingPolicies` +
`get_interface_api`；C++ tester 用输入注入、读数文件与独立 oracle 让绑定链路可红绿；UI 经 IMGUIContext 既有
renderGraph 走 renderBackend 渲染。`SceneView` 收 C# 经 `CreateGPUTexture` 建的外部 GPUTexture（对象句柄入参）、
返回 `imgui_display::SceneViewRect`（四 float 纯标量记录），由 IMGUIContext 显示侧采样并记录活窗矩形。
反向帧回调 `imgui_display::IImGuiUI`、C++ docking 布局与编辑器宿主接入**不在本能力内**（分别由
`editor-imgui-docking-sceneview` 与后续 change 承载）。
## Requirements
### Requirement: IImGui 五方法必须经 CodeGen 落地且注册路径正确

MUST 有 `imgui_display::IImGui`（`CA_BIND()`），首批 5 方法 `Begin(string,int)→bool`/`End()`/`Button(string)→bool`/
`Text(string)`/`Checkbox(string,bool)→bool` 为基线，**表面经 `editor-imgui-docking-sceneview` 扩为六方法**
（增 `SceneView(string,int,shared_ptr<GPUTexture> const&)→imgui_display::SceneViewRect`），本批再新增 `InputFloat(string label, float value) → float` 供 Inspector 编辑单个坐标，另有 `Selectable(string,bool)→bool`、`SameLine()` 和 `SeparatorText(string)` 供面板列表和布局使用，共十个方法；IImGui.h
「只收五方法/不要往这个头里加」注释 MUST 同步 superseded。由 CodeGen 投影成
`imgui_display__IImGui.Bindings.cpp/.cs`。MUST 登记 build.py CODEGEN_BINDINGS/CODEGEN_REGISTRIES 两表 +
`python build.py --config Debug --update-ids` 发号。注册 MUST 落地：IMGUIContext 链 CMake 目标 `ScriptHost`
（非 ScriptHost_Interface）+ 补 include 目录；CSharpHost `kBindingPolicies` 补 IImGui 行；ImGuiBinding 经
`SetInterfaceInstance` 登记；C# 经 `get_interface_api` 取到非空。审计 MUST 补 INTERFACES（含
`imgui_display::IImGuiUI`）+ 主表 IImGui 10 行 + IImGuiUI 反向行 + 「谁实现」表 + 按当前登记表更新汇总。
聚合产物变化 MUST 按 csharp-bindings 换锚四步更新基线锚（留对照）。

#### Scenario: 绑定产物与注册落地

- **WHEN** 登记两表 + kBindingPolicies + 发号后 `python build.py --config Debug`
- **THEN** MUST 产出 imgui_display__IImGui.Bindings.cpp/.cs（含 SceneView）；审计对账过（主表 IImGui 10 行 +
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

### Requirement: 可测 demo 必须用独立 oracle 与写死期望

测试 `TestImGuiBinding` MUST 用**独立 oracle**（ImGui::GetItemRectMin/Max 取 Button 矩形，不经被测绑定）确定注入坐标与位置断言；MUST NOT 由被测框架自报计数/归属。截图与位置 MUST 写死期望（窗口标题「绑定测试窗」、Button 标签「点击我」、矩形坐标容差±2px）。`SceneView` 的返回矩形判据 MUST 用 C++ 侧自己算出的活窗内容区矩形做独立 oracle（不取 C# 自报），中心像素期望 MUST 写死当帧 RGBA。

#### Scenario: 独立 oracle 定位

- **WHEN** 画一帧后取 Button 矩形
- **THEN** 矩形 MUST 来自 ImGui::GetItemRectMin/Max（独立于绑定）；注入坐标 MUST 用该矩形中心；位置断言 MUST 等于写死期望±2px

#### Scenario: 截图核对写死值

- **WHEN** 抓 demo 窗口截图 read_image 核对
- **THEN** MUST 见窗口标题「绑定测试窗」+ Button 标签「点击我」（写死值，非「可见」恒真）；现有 C++ demo 截图 MUST NOT 满足（标题/标签不同）

### Requirement: 渲染必须走 renderBackend 且判据用编译清单文件路径口径

C# 探针画的 UI MUST 经 IMGUIContext 现有 renderGraph 路径（AllocBuffer/ScheduleData/CreateShaderStruct）。`SceneView` 采样的外部 GPUTexture MUST 是后端全局登记的对象（跨图共享），显示侧 MUST NOT 用图内 `AllocImage` 的图局部图像句柄过界。零裸后端判据 MUST 用 **compile_commands.json 文件路径口径**（imgui_impl_vulkan.cpp/imgui_impl_dx12.cpp 不在编译清单），MUST NOT 用符号串 git grep（GLOB 加入会假绿）。

#### Scenario: 编译清单无裸后端

- **WHEN** 查 compile_commands.json 编译文件路径
- **THEN** MUST 无 imgui_impl_vulkan.cpp/imgui_impl_dx12.cpp；**红态：把 imgui_impl_vulkan.cpp 加入 ExternalLib GLOB 顶层则清单出现该文件路径判红**（符号串 grep 此时仍 0=假绿，本判据不取）

### Requirement: 生成器改动判据必须用允许清单与文件哈希

本批 6 方法形状生成器已支持（`SceneView` 的 `shared_ptr<GPUTexture> const&` 入参与四 float 纯标量记录返回是既有投影），预期不改生成器。验收 MUST 用**生成器源码改动允许清单**（本批预期空）+ 对未跟踪新文件用**文件内容哈希比对**，MUST NOT 用「目录 git diff 为空」（误伤锁/审计合规改动）或「git diff 零改动」（未跟踪文件恒空）。

#### Scenario: 生成器改动受控

- **WHEN** 构建后核生成器源码改动
- **THEN** 改动文件 MUST 在允许清单内（本批预期空）；锁/审计脚本合规改动 MUST 单独列明；新文件存在性 MUST 用哈希/内容核（非 git diff）

### Requirement: IMGUIContext 在未初始化、部分初始化、重复清理与多视口场景下安全归还视口池

`IMGUIContext::Initialize` 与 `IMGUIContext::Release` MUST 保证未初始化调用、部分初始化失败后清理、连续重复调用 `Release()`，以及存在主/次多平台视口时直接关停，均安全解绑回调、关闭视口窗口并将 `IMGUIViewportContext` 池完全清空（零泄漏、零空指针崩溃）。

#### Scenario: 未初始化、部分初始化失败与重复 Release 安全幂等
- **WHEN** 在 `Initialize` 之前调用 `Release()`、以无效主窗口触发初始化失败后再调用 `Release()`，或在正常关闭后再次重复调用 `Release()`
- **THEN** 全部调用安全返回不崩溃，`IMGUIContext::IsViewportPoolEmpty()` 为真，窗口回调不残留悬空指针

#### Scenario: 含独立次级平台视口时直接 Release 清空全部视口与窗口
- **WHEN** 在 Vulkan 或 D3D12 下启动 ImGui 多视口并产生至少一个独立次级平台视口（`Viewports.Size >= 2`）后调用 `IMGUIContext::Release()`
- **THEN** 主视口与次级视口均被销毁且对应 `IMGUIViewportContext` 全部归还（`IsViewportPoolEmpty() == true`），OS 窗口计数恢复至初始基线，无断言或崩溃
