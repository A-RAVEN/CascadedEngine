## Context

`RENDER-01`（`Packages/Rendering`）已建立单 `frame.Graph` 双 Pass 前向 PBR 渲染器（`ForwardPbrRenderer` + `ForwardPbr.slang` + `ShadowDepth.slang` + `PbrCommon.hslang`），`ANIM-02`/`ANIM-03`（`Packages/Animation`）已建立 24B `SkinStream` 顶点流、`SkinnedMeshGpuRenderer` 2× 扩容 `StructuredBuffer<float4x4>` 蒙皮矩阵缓冲、声明式 `AnimStateMachine<TState>` 及只读 `EditorWeb/anim-graph.html` 页面。

当前剩余两处架构缺口：
1. `ForwardPbrRenderer` 只消费静态 `MeshRenderer`，骨骼角色无法参与 PBR 材质着色与主方向光动态阴影，且必须严守 `PKG-03` 包隔离（`Packages/Rendering` **严禁**静态依赖 `Packages/Animation`）；
2. `Scripting/Managed/Editor/ImGuiEditorShell.cs` 的 `OpenAnimTopologyUrl` 使用 `Process.Start(UseShellExecute = true)` 启动外部浏览器，不符合用户“零外部浏览器弹窗、全部内嵌在编辑器内”的铁律；而既有 `ICefPanel`（`CefWebView/header/CefWebView/ICefPanel.h`）在 v1 为单实例且已提供 `Navigate(url)` 能力。

## Goals / Non-Goals

**Goals:**
- 在 `Packages/Rendering` 零静态依赖 `Packages/Animation` 的前提下，让蒙皮网格与静态网格在同一 `frame.Graph` 内统一参与 Pass 1 主方向光阴影（Opaque + AlphaTest）与 Pass 2 Cook-Torrance GGX 前向 PBR（含 BaseColor/Normal/MetallicRoughness 贴图、DoubleSided、3×3 PCF 软阴影与安全单位矩阵兜底）；
- 保持稳态 `LastExtraUploadSubmissions == 0`、`LastShaderStructAllocations == 0`、`Tools/CodeGen/interface-ids.lock` 与 `binding-methods.lock` 零变更；
- 彻底移除编辑器内 `Process.Start(UseShellExecute = true)` 外部浏览器调用，复用单实例 `ICefPanel::Navigate(url)` 实现 `assets.html ↔ anim-graph.html` 编辑器内嵌模式切换，并补齐 `/anim-graph.html` 缺失时的 `503` 诊断页；
- 提供清晰、零泄漏的编辑器 `Preview` 视口 PBR 接入范式，确保 `Samples/PhysicsSandbox3D` 及既有 CEF 资产浏览器测试零回归。

**Non-Goals:**
- 不做延迟渲染、多光源、CSM 级联阴影、IBL 或后处理栈；
- 不将 `ICefPanel` 改造成多实例原生浏览器；
- 不让 `Packages/Rendering` 引用 `Cascaded.Animation.dll` 或让 `Scripting.Editor.dll` 引用 `Cascaded.Rendering.dll`。

## Decisions

### D1. 零耦合纯数据蒙皮提交契约（`Packages/Rendering` 独立于 `Packages/Animation`）
- `Scripting.Managed.Assets.Mesh` 已在核心运行时持有 24B `SkinStream`（4×`ushort` 关节索引 + `float4` 权重），因此 `Packages/Rendering` 无需知晓 `Animator` 或 `SkinnedMeshRenderer` 的存在。
- 在 `Packages/Rendering/ForwardPbrSkinnedDraw.cs` 定义纯数据结构体：
  ```csharp
  public readonly record struct ForwardPbrSkinnedDraw(
      string MeshKey,
      Mesh Mesh,
      Matrix4x4 Model,
      AssetRef<PbrMaterial> Material,
      ReadOnlyMemory<Matrix4x4> CpuSkinMatrices);
  ```
  - `Mesh` 可空：非空时直接按 `MeshKey` 缓存上传该内存 `Mesh`（兼容过程化骨骼网格）；为空时按 `MeshKey` 从 `m_contentRoot` 解析磁盘 `.mesh`（兼容 `ANIM-01` 导入的 `.glb`/`.gltf` 子产物）并按需构建/上传 `CachedMesh.SkinBuffer`。
  - 若 `CpuSkinMatrices` 为空，自动分配 1 槽单位矩阵切片（`jointCount = 1`），渲染安全回退至绑定姿态，不越界不崩溃。
  - **矩阵主序约定（与 `SkinnedMeshGpuRenderer` / `ForwardPbrRenderer` 对齐）**：`CpuSkinMatrices` 输入为 CPU 行向量矩阵（`System.Numerics.Matrix4x4`），由 `ForwardPbrRenderer` 在自身上传暂存区对每个蒙皮矩阵执行**单次 `Matrix4x4.Transpose`** 后再上传至 `StructuredBuffer<float4x4>`（与 `Model`、`ViewProj`、`LightVP` 上传约定一致；`normalMatrix` 继续上传 `Inverse(model)` 不转置）。
- `ForwardPbrRenderer` 暴露可复用收集回调：
  ```csharp
  public Action<ViewportFrame, Scene, List<ForwardPbrSkinnedDraw>> CollectSkinnedDraws { get; set; }
  ```
  每帧清空内部 `m_skinnedDraws` 后调用回调填充，稳态零托管堆分配。

### D2. 共享 `PbrCommon.hslang` 的静态/蒙皮统一着色与单图双 Pass 编排
- 在 `Packages/Rendering/Resources/Shaders/PbrCommon.hslang` 抽出公共结构体与纯函数：
  - `PbrSkinnedObjectData`（复用 `model`/`normalMatrix`/`baseColorFactor`/`materialParams`，追加 `uint4 skinInfo`：`x = skinMatrixOffset, y = jointCount`）；
  - `PbrEvaluateSkinMatrix(StructuredBuffer<float4x4> skinMatrices, uint offset, uint jointCount, uint jointsPacked0, uint jointsPacked1, float4 weights)`（复刻 `SkinnedLit.slang` 已验证的 4×`ushort` 双 `eR32_UInt` 解包、权重归一化与 `maxIdx` 索引钳位，零 C++ RHI 格式变更）；
  - `PbrShadeSurface(...)`（由 `ForwardPbr.slang` 与 `ForwardPbrSkinned.slang` 共同调用，确保静态与蒙皮物体在光照、法线贴图、`DoubleSided` 背面法线翻转、金属粗糙度、3×3 PCF 阴影与 ACES 色调映射上逐项同源一致）。
- 新增 `Packages/Rendering/Resources/Shaders/ForwardPbrSkinned.slang` 与 `Packages/Rendering/Resources/Shaders/ShadowDepthSkinned.slang`（均使用与静态着色器不同的独立公开参数结构体类型名 `PbrSkinnedParameters` / `ShadowSkinnedParameters`，避免 `ShaderLibraryArtifact` 公开类型布局冲突）：
  - 顶点法线先经 `PbrCofactor3x3((float3x3)skinM)`（3×3 伴随矩阵，零额外缓冲开销且同时正确处理非均匀骨骼缩放）变换至模型空间，再经 `mul((float3x3)obj.normalMatrix, skinnedNormal)` 变换至世界空间并归一化；切线经 `mul((float3x3)skinM, v.tangent.xyz)` 再经 `mul((float3x3)obj.model, skinnedTangent)` 变换；
  - `ShadowDepthSkinned.slang` 同时支持 Opaque（3 流：`Position+aliased UV`、`SkinStream`、`DrawIndex`）与 AlphaTest（4 流：`Position`、`ShadowUvStream`、`SkinStream`、`DrawIndex`），使骨骼角色的手臂、武器与镂空衣物投射随动作实时位移的动态阴影。
- **单 `frame.Graph` 合流**：
  - Pass 1（Shadow Depth）：同一 `RenderPass` 内依次录制静态 `ShadowDepth` 批次与蒙皮 `ShadowDepthSkinned` 批次写入同一张 `2048×2048` `E_D32_SFLOAT` 阴影深度图；
  - Pass 2（Forward PBR）：同一 `RenderPass` 内依次录制静态 `ForwardPbr` 批次与蒙皮 `ForwardPbrSkinned` 批次写入同一 `frame.Color` 与 `forward_pbr_depth`；
  - 新增 `m_skinMatrixBuffer`（初始容量 256，按需 2× 几何扩容、4 帧延迟回收）、`m_skinnedObjectBuffer`（初始容量 64）与 `m_skinnedDrawIndexBuffer`，全部通过 `frame.Graph.ScheduleData` 同图上传，稳态 `LastExtraUploadSubmissions == 0`、`LastShaderStructAllocations == 0`。
  - 当 `m_skinMatrixBuffer` 或 `m_skinnedObjectBuffer` 扩容重建时，对已缓存的 `CachedMaterial.SkinnedForwardParams` / `SkinnedShadowParams` 重新绑定新缓冲句柄（无需销毁重造 `ShaderStruct`）；纯静态场景下 `SkinnedForwardParams`/`SkinnedShadowParams` 延迟不创建，保证 `RENDER-01` 零回归开销。
  - 新增 `ClearColorTarget`（默认 `true`）开关与静态/蒙皮混合计数属性（`LastSkinnedDrawCount`、`LastUploadedSkinMatrixCount`、`SkinMatrixBufferCapacity`），且当且仅当静态与蒙皮绘制总数均为 0 时走空场景清屏路径。

### D3. 编辑器内嵌 `anim-graph.html` 模式切换（零外部浏览器、零锁变更）
- **彻底删除外部浏览器调用**：删除 `Scripting/Managed/Editor/ImGuiEditorShell.cs` 中的 `OpenAnimTopologyUrl` 及用于打开 `anim-graph.html` 的 `Process.Start(UseShellExecute = true)`（保留既有 `ImGuiEditorShell.cs:170,1061` 资源管理器定位文件/发布目录功能）。
- **单实例 `ICefPanel` 受控模式切换（单一真相源在 `CefPanelHost`）**：
  - 在 `CefPanelHost` 增加 `internal enum PanelMode { AssetBrowser, AnimGraph }`、`CurrentMode` 与 `SetMode(PanelMode mode)`；
  - `ResolveUrl()` 优先遵守测试环境变量 `CASCADED_CEF_PANEL_URL`（保证既有 `TestCefWebPanel` / `check_editor_launcher.py` 零回归）；未设环境变量时按 `s_mode` 返回 `http://localhost:<port>/assets.html` 或 `http://localhost:<port>/anim-graph.html`；
  - `CefPanelHost.Tick()` 既有 URL 变化检测会自动调用 `s_panel.Navigate(s_url)` 并在读数中记录 `cef_mode=assets|anim-graph` 与 `cef_url=...`；
  - `CefPanelHost.PollOracle()` 仅在 `s_mode == PanelMode.AssetBrowser` 时执行 `AssetTreeScript`，避免在 `AnimGraph` 模式下误报 `#asset-tree` 缺失；`PageSizeScript` 在两种模式下保持正常采集。
- **多入口联动与单一真相源回切**：
  - `动画监视器` 面板提供「在内置面板查看拓扑图」与「切回资产浏览器」按钮，点击「查看拓扑图」时先调用 `TrySetPanelVisible("assets", true, ...)` 确保面板可见（即使此前被用户关闭），再调用 `CefPanelHost.SetMode(AnimGraph)` 并 `FocusWindow(AssetBrowserWindow)`；
  - 顶部「视图」菜单提供「内置只读动画拓扑图」切换项（切换至 `AnimGraph` 时同样先恢复面板可见并聚焦）；
  - `EditorWeb/src/anim-graph.ts` 顶栏新增「返回资产浏览器」按钮，沿用 `anim-inspect` 的既有 `/ws` 命令信封发送 `{"type":"command","requestId":<n>,"command":"set-cef-mode","args":{"mode":"assets"}}`；在 `EditorProtocol.cs` 白名单与参数解析中新增 `set-cef-mode`（校验 `mode` 为 `assets` 或 `anim-graph`），并在 `EditorService.cs` 的非对象作用域分发区调用 `CefPanelHost.SetMode(...)`，确保 C# 状态与 CEF 当前 URL 绝不脱节；
  - 在编辑器启动时通过 `CommandBus` 注册 `editor.panel.mode` 命令（支持查询当前模式及切换 `assets` / `anim-graph`），供自动化验收与脚本控制；
  - `EditorService.cs` 补齐 `/anim-graph.html` 单独缺失时的显式 `503` 中文诊断页（与 `/assets.html`、`/spike.html` 语义完全对齐）。

### D4. 编辑器 PBR 预览视口易用性
- `ForwardPbrPipelines` 保留 `Register(pipelines, factory)` 兼容签名，并新增可选 `Register(pipelines, Func<IViewportPipeline> previewFactory, Func<IViewportPipeline> gameFactory)` 重载，便于工程在 `ViewportPurpose.Preview` 注入轨道预览相机与 `ViewportFrame.AnimationPreview` 实时蒙皮姿势，在 `ViewportPurpose.Game` 注入游戏第三人称相机与同图 `RuntimeUI` 叠加，同时保持 `Scripting.Editor.dll` 对 `Packages/Rendering` 零静态依赖。

## Risks / Trade-offs

- **风险 1：单实例 `ICefPanel` 切换页面时短时闪白或资产浏览器 DOM 轮询报错** → 缓解：切换为 `AnimGraph` 时停用 `AssetTreeScript` 轮询并清理旧 `s_tree*` 状态，回切 `AssetBrowser` 时自动恢复；`anim-graph.html` 采用暗色背景与既有编辑器一致。
- **风险 2：`m_skinMatrixBuffer` 扩容后旧材质 `ShaderStruct` 仍指向已退休的旧 GPUBuffer** → 缓解：追踪缓冲代际号 `m_skinBufferGeneration` / `m_skinnedObjectBufferGeneration`，每帧绘制前检查每个 `CachedMaterial` 记录的绑定代际，不一致时原子重绑新缓冲后再录制绘制，确保 Vulkan/D3D12 零悬空引用与 Validation Layer 0 报错。
- **风险 3：`ShadowDepthSkinned.slang` 在 D3D12/Vulkan 下顶点输入槽位或 `SV_IsFrontFace` 语义差异** → 缓解：复用 `ANIM-02`（`SkinnedLit.slang`）与 `RENDER-01`（`ForwardPbr.slang` / `ShadowDepth.slang`）已双后端验证的精确语义槽位与布局，并通过双后端、双配置（含 Debug Validation Layer）像素对拍验收。

## Verification Plan

1. **纯 CPU 单元测试（`Test/GameInputTests/ForwardPbrTests.cs`）**：
   - 验证 `ForwardPbrSkinnedDraw` 契约、`PKG-03` 依赖纯度（`Cascaded.Rendering.dll` 零引用 `Cascaded.Animation`）、空矩阵安全单位矩阵兜底、2× 扩容计算与静态断言 `Scripting/Managed/Editor/` 零 `Process.Start` 外部浏览器调用。
2. **双后端 GPU 像素验收（`Tools/check_forward_pbr.py` 扩展）**：
   - 复用/扩展测试场景，同时渲染静态 PBR 地面 + 蒙皮 PBR 角色（带法线/金属粗糙度贴图与可选 AlphaTest）：
     - 帧 A（绑定姿态）vs 帧 B（骨骼大幅旋转姿态）：断言角色 PBR 着色像素明显变化、地面主方向光动态阴影质心随骨骼动作真实位移、AlphaTest 蒙皮镂空阴影随骨骼运动；
     - 断言 Vulkan 与 D3D12 双后端像素差异在容差内、稳态 `extraSubmits == 0`、`structAllocs == 0`、Debug Validation Layer 0 错误、缓冲 2× 扩容无悬空访问。
3. **双配置构建、封装守卫与双门禁**：
   - `python build.py --config RelWithDebInfo` 与 `--config Debug`（0 `CA2255`、0 绑定锁变更）；
   - `python Tools/check_interface_encapsulation.py`（双配置 0 违例）；
   - `Tools/check_editor_launcher.py` 双门禁验收：① 静默门禁（无 `--interactive`）；② 真实桌面交互门禁 `python Tools/check_editor_launcher.py --interactive --input-mode foreground`（解锁桌面双后端真前台 `SendInput` + GPU 读回，覆盖内嵌切换 `assets.html → anim-graph.html → assets.html` 无外部浏览器拉起、`/anim-graph.html` 缺失返回 `503`、既有 6 窗与资产浏览器 DOM 零回归；锁屏环境按 `AGENTS.md` 标 `PENDING_INTERACTIVE_DESKTOP_VERIFY`）。
