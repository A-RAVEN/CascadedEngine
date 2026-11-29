# Proposal: imgui-docking-sceneview

## Why

绑定首切片（`imgui-editor-framework`，已归档）证明 C# 经 CodeGen 调 ImGui 控件→renderBackend 渲染。编辑器要可用还差 **docking 布局**与 **SceneView 窗口**（Unity 式多 SceneView/相机窗，原生场景渲染嵌进 ImGui 窗）。

探索收敛（用户裁定）取 **B 方案**：docking 完全 C++、不暴露 C#；SceneView 的「场景→RT」渲染走 **C# 渲染管线**。对抗审查（五面）推翻初版「C++ 分配内部 RT 返回 C#」的形态（内部 ImageHandle 图局部/跨帧不稳/值类不能作返回/RT 在 Render 后才分配），修正为 **RT 所有权在 C#**：C# 用现有 `CreateGPUTexture` 建**外部 GPUTexture**、OnFrame 内渲场景、作为入参交给 C++ 显示。外部 GPUTexture 后端全局登记、跨图可共享；C# 渲在 OnFrame（Render 前）立即执行，天然先于 ImGui 采样——跨图排序自然成立。

## What Changes

- **反向帧回调 `IImGuiUI`（`CA_BIND_REVERSE`，`void OnFrame()`）**：新帧路径（测试门控）C++ 驱动：NewFrame → C++ 建 dockspace → 调 `OnFrame`（C# 画窗+渲 SceneView+提交）→ Render → Draw。**单一 C# 回调**；生产 `UpdateIMGUI` 本批不动（门控默认关，TestIMGUI 不回归）。
- **C++ docking 默认布局**：IMGUIContext 用 `DockBuilder`（imgui_internal.h）摆默认节点、按窗口名分配；不暴露 C#。
- **`IImGui.SceneView(title, id, shared_ptr<GPUTexture> const&)→imgui_display::SceneViewRect`**：C# 传入自己创建并渲染的外部 GPUTexture，C++ 记录窗矩形+scene index、采样该纹理显示，返回活窗矩形 `imgui_display::SceneViewRect`（IImGui.h 内声明的四 float 纯标量记录）。**GPUTexture 作 `castl::shared_ptr<GPUTexture> const&` 入参、SceneViewRect 作纯标量记录返回（CodeGen 实测退出 0），不返回值类、不新增绑定机制、生成器零改**。裸接口 const& 入参与 typedef `cawindow::FloatRect` 返回经实测被生成器拒绝，故用 shared_ptr 入参 + 本命名空间四 float 记录。
- **C# 渲染进自有 GPUTexture**：C# `ScriptRenderTarget` 包外部 GPUTexture 渲场景（OnFrame 内立即 ExecuteGraph），再调 SceneView 提交显示。
- **可测 demo**：headless 捕获见 docked SceneView 真实场景像素（动态场景、写死期望、结构化读数）；红态＝C# 未渲（空）/C# 后渲（旧帧）/无 dockspace（不布局），三者互异。

## Capabilities

### New Capabilities
- `editor-imgui-docking-sceneview`: C++ docking 布局 + 反向帧回调（门控新帧路径）+ SceneView 显示侧（C# 传外部 GPUTexture、返回 FloatRect）+ C# 渲染自有 RT 的同帧排序；docking 不暴露 C#。

### Modified Capabilities
- `editor-imgui-framework`: IImGui 表面由首批五方法扩为六方法（增 SceneView）；同步生效规范与 IImGui.h「只收五方法」注释；审计主表 IImGui 5→6 行、新增 IImGuiUI 反向行、INTERFACES 补 IImGuiUI、合计 119→121。

## Impact

- `IMGUIContext/`：门控新帧路径 + DockBuilder 布局 + SceneView 显示侧（采样 C# 传入 GPUTexture）+ 反向回调注入点；零尺寸窗显式态（不静默绑字体纹理）。
- `IImGui.h` 增 SceneView + 改注释；新增 IImGuiUI 反向头；interface-ids.lock 发号；build.py 两表 + check_bindable_audit INTERFACES + 审计主表/谁实现表/汇总 121。
- `Scripting/Managed/`：C# 创建 GPUTexture + 渲染 + SceneView 提交。
- `Test/GPUBackendTester/`：docking+SceneView 可测用例（动态场景+结构化读数+三红态）；跑前清 imgui.ini。
- `CAResources/Shaders/Imgui.slang`：`SampleFont` 采样 `.aaaa`→`.rgba`（SceneView 需显示场景 RGB；字体图集 RGB 恒 255，改后文字＝顶点色×(1,1,1,coverage) 不回归，fix-imgui-font-whitebox 的 identity swizzle 不受影响）。
- 绑定基线锚换锚四步。
- **不改/后置**：生产 UpdateIMGUI、C# EditorWindow 框架、多相机 UI、其余面板、布局 ini 持久化、升 ImGui。

## 后置清单

C# EditorWindow/GUI 框架、多 SceneView 相机选择 UI、其余面板内容、布局持久化、ImGui 升级、生产帧路径切换。