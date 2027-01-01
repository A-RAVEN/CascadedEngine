## Why

`RENDER-01` 落地了静态网格的前向 PBR 光照与主方向光阴影（`Packages/Rendering`），`ANIM-02`/`ANIM-03` 落地了 GPU 蒙皮与 Code-First 动画状态机（`Packages/Animation`），但当前存在三处关键断层：
1. **骨骼角色与前向 PBR 割裂**：`ForwardPbrRenderer` 仅绘制静态 `MeshRenderer`，骨骼角色只能走简化着色器 `SkinnedLit.slang`，既无法使用 `PbrMaterial`（贴图采样、法线贴图、金属粗糙度、AlphaTest 裁剪），也无法向地面投射或接收主方向光动态阴影；
2. **编辑器仍通过外部浏览器打开 `anim-graph.html`**：`Scripting/Managed/Editor/ImGuiEditorShell.cs` 的 `OpenAnimTopologyUrl` 使用 `Process.Start(UseShellExecute = true)` 弹出系统外部浏览器，违背编辑器内置一体化体验规范，且 `EditorService` 缺少 `/anim-graph.html` 缺失时的友好 `503` 守卫；
3. **PBR 工程接入编辑器 `Preview` 视口缺乏开箱即用的轨道相机与皮肤桥接范式**：需要保持 `Packages/Rendering` 与 `Packages/Animation` 零静态耦合（`PKG-03` 纯度），同时为编辑器预览视口与第三方工程提供零多余开销的组合接入方式。

## What Changes

- **纯数据蒙皮 PBR 提交契约（`Packages/Rendering` 零反向依赖 `Packages/Animation`）**：
  - 在 `Packages/Rendering` 新增纯数据结构体 `ForwardPbrSkinnedDraw` 与可复用收集回调 `CollectSkinnedDraws`（复用 `Scripting.Managed.Assets.Mesh` 既有 24B `SkinStream`，不引用 `Cascaded.Animation.dll`，不改动 `Tools/CodeGen/interface-ids.lock` / `binding-methods.lock`）；
  - `ForwardPbrRenderer` 在同一张 `frame.Graph` 内合入蒙皮阴影 Pass（`ShadowDepthSkinned.slang`，Opaque + AlphaTest）与蒙皮前向 PBR Pass（`ForwardPbrSkinned.slang`，复用 `PbrCommon.hslang` 公共 Cook-Torrance GGX 与 3×3 PCF 阴影函数）；
  - 维护单一按需 2× 扩容的 `StructuredBuffer<float4x4>` 蒙皮矩阵缓冲（同图 `ScheduleData` 上传、4 帧延迟回收、未传矩阵时自动回退安全单位矩阵切片），维持稳态 `extraSubmits == 0`、`structAllocs == 0`；
  - 补齐编辑器 `Preview` 视口复用工具（如 `ForwardPbrPipelines.Register` 与可选轨道预览相机装配及 `ClearColorTarget` 选项，方便同图叠加 `RuntimeUI` 或调试覆盖层）。
- **彻底消除外部浏览器弹窗，内嵌只读 `anim-graph.html`（3A）**：
  - 删除 `ImGuiEditorShell.cs` 中 `OpenAnimTopologyUrl` 的 `Process.Start(UseShellExecute = true)` 外部浏览器调用（仅移除拓扑 URL 浏览器拉起，保留资产/发布目录在资源管理器中打开的既有功能）；
  - 在 `CefPanelHost` 新增受控模式切换（`AssetBrowser` ↔ `AnimGraph`），复用既有单实例 `ICefPanel::Navigate(url)` 在编辑器内停靠面板中直接渲染 `http://localhost:<port>/anim-graph.html`（同时保留 `CASCADED_CEF_PANEL_URL` 测试覆写优先级与既有资产浏览器 DOM 契约零回归）；
  - 在 `动画监视器` 面板、编辑器顶部「视图」菜单、`EditorWeb/src/anim-graph.ts` 顶栏（经既有 `/ws` `type: "command"` 协议 `command: "set-cef-mode"`）及 `CommandBus` `editor.panel.mode` 提供一致的模式切换入口；
  - 在 `EditorService.cs` 补齐 `/anim-graph.html` 单独缺失时的显式 `503` 中文诊断页（与 `/assets.html`、`/spike.html` 对齐）。
- **零 C++ 绑定锁改动与双后端回归**：
  - 新增纯 CPU 单元测试与双后端（Vulkan / D3D12）GPU 像素回归（蒙皮角色驱动骨骼旋转后，PBR 着色像素与地面主方向光动态阴影随动作真实位移、AlphaTest 蒙皮镂空阴影一致、双后端像素一致且 Debug Validation Layer 0 报错）；
  - 通过双门禁（静默门禁 + 真实桌面 `Tools/check_editor_launcher.py --interactive --input-mode foreground` 前台门禁）验证编辑器内置面板零外部浏览器弹窗切换 `assets.html ↔ anim-graph.html`。

## Non-goals

- 不引入延迟渲染、多光源、级联阴影（CSM）、IBL/环境贴图、后处理栈或自定义材质节点编辑器；
- 不让 `Packages/Rendering` 静态引用 `Packages/Animation` 或让 `Scripting.Editor.dll` 静态引用 `Packages/Rendering`（严守 `PKG-03` 单向包隔离）；
- 不重构 `ICefPanel` 为多实例原生浏览器（v1 单实例约束不变，通过零锁变更的 `Navigate` 模式切换满足内嵌展示）；
- 不引入任何外部浏览器弹窗或系统 Shell 启动；
- 不修改 `Samples/PhysicsSandbox3D` 的现有渲染管线与帧步调基线（保持其回归零扰动）。

## Capabilities

### New Capabilities
- `skinned-forward-pbr-and-editor-preview`: `Packages/Rendering` 零耦合蒙皮前向 PBR 与主方向光动态阴影双 Pass 渲染、同图蒙皮矩阵上传与编辑器预览/内嵌 `anim-graph.html` 切换能力。

### Modified Capabilities
- `code-first-anim-pipeline-and-readonly-graph`: 修订编辑器只读拓扑监视器交付口径，禁止通过系统外部浏览器打开 `anim-graph.html`，改为通过编辑器内置 `ICefPanel` 面板模式切换直接内嵌渲染，并补齐 `/anim-graph.html` 缺失时的 `503` 显式诊断。

## Impact

- **Rendering 可选包**：`Packages/Rendering/ForwardPbrRenderer.cs`、新增 `Packages/Rendering/ForwardPbrSkinnedDraw.cs`（或同目录纯数据契约）、`Packages/Rendering/Resources/Shaders/PbrCommon.hslang`、新增 `Packages/Rendering/Resources/Shaders/ForwardPbrSkinned.slang` 与 `Packages/Rendering/Resources/Shaders/ShadowDepthSkinned.slang`、`Tools/stage_engine_sdk.py`（自动随 `Packages/Rendering/Resources/Shaders/` 分发新着色器）。
- **编辑器托管壳与前端**：`Scripting/Managed/Editor/ImGuiEditorShell.cs`、`Scripting/Managed/Editor/CefPanelHost.cs`、`Scripting/Managed/Editor/EditorProtocol.cs`、`Scripting/Managed/Editor/EditorService.cs`、`EditorWeb/src/anim-graph.ts`（返回资产浏览器按钮）。
- **测试与验证脚本**：`Test/GameInputTests/ForwardPbrTests.cs`、`Tools/check_forward_pbr.py`、`Tools/check_editor_launcher.py`（验证内嵌切换与零 `Process.Start`）。
- **零 C++ 接口/绑定锁影响**：`Tools/CodeGen/interface-ids.lock`、`Tools/CodeGen/binding-methods.lock` 零改动。
