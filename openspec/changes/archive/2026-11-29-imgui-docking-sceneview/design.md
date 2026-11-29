# Design: imgui-docking-sceneview

## Context

- 显示侧机制：`IMGUIContext::DrawView`/`CustomTexture` 记录 `IMGUITextureViewContext{m_ViewportRect,m_SceneViewIndex,m_RenderTarget}` 发 `ImGui::Image`；`PrepareSingleViewGUIResources` 按矩形绑采样。读活窗矩形，兼容 docking。**但现有 RT 是图内部 `ImageHandle("ExtraViewport")`：图局部登记、跨帧 uniqueID 递增、且在 Render 后的 PrepareDrawData 才 AllocImage**——不能传 C#、不能先渲（审查影响-001/存在-002）。
- 绑定形状硬约束（审查存在-001/溯源-003/一致-001）：`CA_BIND_VALUE` **只作 const& 入参、不作返回**（CodeGenMain 对值类返回位置 return false）；含句柄字段的记录返回被生成器拒绝；纯标量记录返回支持。`cawindow::FloatRect`（=cacore::Rect<float>，四 float）是现成可绑纯标量记录；`cacore::Rect` 本身未标 CA_BIND_VALUE。
- C# 渲染能力现成：`CreateGPUTexture`（GPUTexture 接口返回，支持）建**外部 GPUTexture**（后端全局登记、跨图共享）；`ScriptRenderTarget` 收外部 GPUTexture；`ScriptRenderGraph.SubmitGraph` 立即 ExecuteGraph。
- 帧驱动：`UpdateIMGUI` 生产自画 demo（唯一调用方 TestIMGUI）；`BeginFrameForTest/EndFrameForTest` 测试留中间给 C#。
- docking 分支官方长期平行（不并 master）；`DockBuilder*` 在 imgui_internal.h；本批保持 1.91.6-docking。

## Goals / Non-Goals

**Goals:** 门控新帧路径 C++ 驱动+单一 OnFrame；C++ DockBuilder 默认布局不暴露 C#；SceneView 收 C# 外部 GPUTexture、返回 FloatRect；C# 渲自有 RT 同帧先于 ImGui 采样；可测三红态互异。
**Non-Goals:** 生产 UpdateIMGUI 切换、C# EditorWindow 框架、多相机 UI、其余面板、ini 持久化、升 ImGui。

## Decisions

**D1 门控新帧路径 + 单一回调**：新增 `IImGuiUI`（CA_BIND_REVERSE，OnFrame）。新路径（门控开）：NewFrame → C++ dockspace/布局 → OnFrame（C# 画窗+渲 SceneView+SubmitGraph 立即执行+调 SceneView 提交）→ Render → Draw。**单一 C# 回调**（OnFrame 在 Render 前，C# 渲染立即执行故先于采样）。门控默认关＝现有 UpdateIMGUI/demo 不变，TestIMGUI 不回归。spec 相位序列 scoped 到门控新路径。

**D2 docking 全 C++**：DockBuilderAddNode/SplitNode/DockBuilderDockWindow 摆默认节点、按窗口名分配；不暴露 C#。首启默认布局，本批不做拖拽持久化；跑前清 imgui.ini 避免旧布局干扰。

**D3 RT 所有权在 C# + SceneView 签名**：C# `CreateGPUTexture` 建外部 GPUTexture、渲场景；`IImGui.SceneView(castl::string const& title, int32 id, castl::shared_ptr<GPUTexture> const& tex)→imgui_display::SceneViewRect`：C++ 记录 rect+id、把 tex 绑采样显示（照字体纹理 `GPUTextureView::CreateDefaultForSampling` 路径），返回活窗矩形。**入参 `shared_ptr<GPUTexture> const&`（对象句柄入参现有支持）+ 返回 `imgui_display::SceneViewRect`（IImGui.h 内声明四 float 纯标量记录，CodeGen 实测退出 0），生成器零改、不返回值类**。裸接口 const& 入参/typedef FloatRect 返回被生成器拒绝（审查后实测），故弃用。C# 用返回 rect 对齐下一帧 RT 尺寸。

**D4 跨图排序自然成立 + spike**：外部 GPUTexture 后端全局登记，C# 图与 C++ ImGui 图共享同一纹理；C# 在 OnFrame 内 SubmitGraph 立即执行（Render/Draw 前）→ 采样时已渲好。spike 1.1 用**现有绑定**（CreateGPUTexture+ScriptRenderTarget+SceneView）验证：绿态见真实像素；红态① C# 未渲→纹理空（零）；红态② C# 后渲（构造延迟到 Draw 后）→采样旧帧。**动态场景**（帧号驱动颜色）使 空≠旧≠正确。

**D5 零尺寸显式态**：SceneView/显示侧对 rect 宽或高≤0（折叠窗/零尺寸节点）MUST 显式跳过+日志标记，MUST NOT 静默绑字体纹理（修现有 PrepareSingleViewGUIResources 静默分支的可观测性，本批在新路径显式处理）。

**D6 绑定落地 + MODIFIED**：IImGui 增 SceneView（5→6）+ IImGuiUI 反向；interface-ids.lock 发号；build.py 两表；check_bindable_audit **INTERFACES 补 IImGuiUI** + 主表 IImGui 6 行 + IImGuiUI 反向行 + 谁实现表 + 汇总 121；同步生效规范 editor-imgui-framework（五方法→六方法）+ IImGui.h 注释；基线换锚四步。

**D7 可测 demo + 结构化读数**：headless 用例读结构化读数｛窗矩形、SceneView 中心像素 RGBA、RT 哈希、场景 pass 数、帧号｝；绿态期望写死（动态场景当帧颜色）。三红态读数互异：未渲＝中心零/RT 空哈希；后渲＝旧帧颜色≠当帧；无 dockspace＝窗矩形不在节点内。相位打点由 C++ 独立标记+共享帧号合成（不经被测函数自报）。

## Risks / Trade-offs

- **外部 GPUTexture 每帧重建/尺寸对齐**：C# 按返回 rect 调整尺寸，首帧尺寸滞后一帧可接受；RT 生命周期 C# 管（IDisposable）。
- **DockBuilder 内部头**：版本耦合关在实现层；TimerSystem_Editor 已 include imgui_internal.h（升级影响面不止 IMGUIContext，记后置）。
- **门控双路径**：生产/测试并存，本批只测新路径；生产切换后置。
- **窗口名契约**：C++ DockBuilderDockWindow 与 C# Begin/SceneView 同名，首批写死少量名。
- **反向回调线程**：OnFrame 主线程；spec 加 MUST 主线程边界（修影响-004）。