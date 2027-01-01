## 1. 基线复核与红态确认

- [ ] 1.1 复核 `Packages/Rendering/ForwardPbrRenderer.cs`、`PbrCommon.hslang`、`ForwardPbr.slang`、`ShadowDepth.slang`、`Scripting/Managed/Editor/ImGuiEditorShell.cs`（`OpenAnimTopologyUrl`）、`CefPanelHost.cs` 与 `EditorService.cs`，确认零 C++ 绑定锁变更边界与 `PKG-03` 包隔离红线。
- [ ] 1.2 建立红态基线：确认 `ImGuiEditorShell.cs` 存在外部浏览器 `Process.Start(UseShellExecute = true)`、`/anim-graph.html` 缺失返回 404 而非 503，以及 `ForwardPbrRenderer` 尚无蒙皮绘制与动态阴影支持。

## 2. `Packages/Rendering` 零耦合蒙皮前向 PBR 与动态阴影（`RENDER-02`）

- [ ] 2.1 在 `Packages/Rendering/ForwardPbrSkinnedDraw.cs` 新增纯数据提交结构体 `ForwardPbrSkinnedDraw`（支持磁盘 `MeshKey` 或内存 `Mesh`、`Model`、`AssetRef<PbrMaterial>`、`ReadOnlyMemory<Matrix4x4>`），不引入任何对 `Cascaded.Animation` 的引用。
- [ ] 2.2 重构 `Packages/Rendering/Resources/Shaders/PbrCommon.hslang`，抽出静态与蒙皮共享的 `PbrEvaluateSkinMatrix`、`PbrCofactor3x3`、`PbrSkinnedObjectData` 与 `PbrShadeSurface`；新增 `Packages/Rendering/Resources/Shaders/ForwardPbrSkinned.slang`（`PbrSkinnedParameters`）与 `Packages/Rendering/Resources/Shaders/ShadowDepthSkinned.slang`（`ShadowSkinnedParameters`，支持 Opaque 3 流与 AlphaTest 4 流、DoubleSided 背面法线翻转、法线贴图与金属粗糙度采样）。
- [ ] 2.3 扩展 `Packages/Rendering/ForwardPbrRenderer.cs`：
  - 新增 `CollectSkinnedDraws`、`ClearColorTarget`、`LastSkinnedDrawCount`、`LastUploadedSkinMatrixCount`、`SkinMatrixBufferCapacity`；
  - `CachedMesh` 按需解析并同图上传 `SkinStream`（24B，兼容磁盘 `.mesh` 与内存 `Mesh`）；
  - 维护 2× 几何扩容的 `m_skinMatrixBuffer`（CPU 暂存区对每个矩阵执行单次 `Matrix4x4.Transpose` 上传）、`m_skinnedObjectBuffer`、`m_skinnedDrawIndexBuffer` 及 4 帧延迟回收队列，空矩阵自动回退安全单位矩阵切片；
  - 在同一 `frame.Graph` Pass 1（阴影）与 Pass 2（前向 PBR）合流录制静态与蒙皮绘制，追踪缓冲代际号在扩容时原地重绑已缓存材质 `ShaderStruct`，保证稳态 `LastExtraUploadSubmissions == 0`、`LastShaderStructAllocations == 0`；
  - 扩展 `ForwardPbrPipelines.Register` 支持 `Func<IViewportPipeline> previewFactory, Func<IViewportPipeline> gameFactory` 重载。
- [ ] 2.4 核对 `Tools/stage_engine_sdk.py` 与 `Tools/cascaded_project.py` 自动携带新着色器（`ForwardPbrSkinned.slang`、`ShadowDepthSkinned.slang`）并在 2D/静态工程下零泄漏 `Cascaded.Animation.dll`。

## 3. 编辑器零外部浏览器弹窗与内嵌 `anim-graph.html`（3A）

- [ ] 3.1 删除 `Scripting/Managed/Editor/ImGuiEditorShell.cs` 中 `OpenAnimTopologyUrl` 的外部浏览器 `Process.Start(UseShellExecute = true)` 调用（保留既有资源管理器打开文件/发布目录功能）。
- [ ] 3.2 在 `Scripting/Managed/Editor/CefPanelHost.cs` 实现 `PanelMode`（`AssetBrowser` / `AnimGraph`）单一真相源切换、保留 `CASCADED_CEF_PANEL_URL` 覆写优先、`AnimGraph` 模式停用 `#asset-tree` DOM 轮询、读数输出 `cef_mode`。
- [ ] 3.3 在 `ImGuiEditorShell.cs` 的「动画监视器」面板（切换前先 `TrySetPanelVisible("assets", true, ...)` 再聚焦）、顶部「视图」菜单与 `CommandBus` `editor.panel.mode` 命令提供一致模式切换入口；在 `EditorProtocol.cs` 白名单与参数解析补充 `set-cef-mode`，在 `EditorService.cs` 非对象作用域分发区接入 `CefPanelHost.SetMode` 并补齐 `/anim-graph.html` 缺失时的 `503` 中文诊断页；在 `EditorWeb/src/anim-graph.ts` 顶栏新增「返回资产浏览器」按钮发送标准 `/ws` `command: "set-cef-mode"` 并重新构建 `EditorWeb`。

## 4. 单元测试、双后端 GPU 像素验收与双门禁

- [ ] 4.1 扩展 `Test/GameInputTests/ForwardPbrTests.cs`：验证 `ForwardPbrSkinnedDraw`、单次转置矩阵上传、空矩阵安全兜底、`Cascaded.Rendering.dll` 零引用 `Cascaded.Animation`、`Scripting/Managed/Editor/` 零 `anim-graph` 外部浏览器 `Process.Start`。
- [ ] 4.2 扩展 `Tools/check_forward_pbr.py` 新增蒙皮 PBR + 动态阴影验收步骤（绑定姿态 vs 旋转姿态的角色 PBR 像素变化 + 地面阴影位移、AlphaTest 蒙皮镂空阴影、2× 缓冲扩容、Vulkan/D3D12 像素对齐、稳态 `extraSubmits == 0` / `structAllocs == 0`、Debug Validation Layer 0 报错）。
- [ ] 4.3 扩展 `Tools/check_editor_launcher.py` 验证编辑器内嵌切换 `assets.html ↔ anim-graph.html`（含 `EditorWeb` `set-cef-mode` 回切、零外部浏览器进程、`/anim-graph.html` 缺失返回 503、资产浏览器零回归）。
- [ ] 4.4 执行双配置构建（`RelWithDebInfo` & `Debug`）、`check_interface_encapsulation.py`（0 违例、0 绑定锁变更）、`GameInputTests`、`check_forward_pbr.py`、`check_skeletal_animation.py` 与双门禁（静默 `check_editor_launcher.py` + 真实桌面 `check_editor_launcher.py --interactive --input-mode foreground`，含截图目视核验），并在证据文件落盘记录。
