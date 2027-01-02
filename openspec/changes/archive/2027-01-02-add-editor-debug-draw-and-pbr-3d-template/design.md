# Design: 编辑器 3D 调试线框（DebugDraw3D）与开箱即用 PBR 3D 模板升级（ED-12）

## 1. 架构边界与封装红线（D1）

严守 `AGENTS.md` 与 `PKG-03` 依赖方向：
- **`Scripting.Managed`**：只承载纯数据收集器 `DebugDraw3D`、开关配置 `DebugDrawOptions` 与 `ViewportFrame` 通道字段，**零依赖** `Cascaded.Rendering`、`Cascaded.Animation`、`Cascaded.Jolt` 或 `Scripting.Editor`。
- **`Packages/Rendering`**：承载 GPU 线框渲染器 `DebugLineRenderer`、`Resources/Shaders/DebugLines.slang` 及场景灯光/相机调试线生成辅助，仅依赖 `Scripting.Managed`。
- **`Scripting.Editor`**：仅操作 `Scripting.Managed` 的 `DebugDrawOptions`（UI 开关、偏好持久化、CommandBus `editor.debug_draw`），**零静态引用** `Cascaded.Rendering`。
- **零 C++ 绑定锁变更**：原生双后端已提供 `ETopology::eLineList`（`Vulkan` `vk::PrimitiveTopology::eLineList` 与 `D3D12` `D3D_PRIMITIVE_TOPOLOGY_LINELIST`），全程零修改 `Interface/` 与 `Tools/CodeGen/*.lock`。

## 2. 纯数据 `DebugDraw3D` 契约（D2）

新增 `Scripting/Managed/DebugDraw3D.cs`：
- **顶点数据**：`[StructLayout(LayoutKind.Sequential, Pack = 4)] public readonly record struct DebugLineVertex(Vector3 Position, Vector4 Color)`（28 B/顶点；线段由相邻 2 顶点构成，与 `DebugLines.slang` `POSITION` + `COLOR` 完全对齐）。
- **双通道与容量上限**：
  - `DepthTestedVertices`（受场景深度遮挡的 3D 空间线框，如地面网格、碰撞体、灯光范围）；
  - `OverlayVertices`（无深度测试的穿透叠层线，如选中物体骨骼、IK 目标十字、辅助轴）；
  - 预分配内部 `DebugLineVertex[]` 池并按需 2× 扩容（软上限 `MaxVerticesPerChannel = 65536`，超出安全截断不抛异常），每帧起始 `Clear()` 仅重置计数（稳态 **0 B GC 分配**）。
- **内置图元辅助**：
  - `DrawLine(a, b, color, overlay)`、`DrawRay(origin, dir, len, color, overlay)`、`DrawCross(center, size, color, overlay)`；
  - `DrawBox(center, halfExtents, rotation, color, overlay)`（12 条边）；
  - `DrawWireSphere(center, radius, color, segments = 16, overlay)`（XY/XZ/YZ 三正交圆环）；
  - `DrawCapsule(center, radius, halfHeight, rotation, color, segments = 12, overlay)`（上下半球弧 + 4 竖棱）；
  - `DrawCone(apex, dir, length, outerAngleRadians, color, segments = 16, overlay)`（聚光锥体 + 底圆）；
  - `DrawFrustum(invViewProj, color, overlay)`（透视/正交视锥 8 顶点 12 棱）；
  - `DrawGrid(center, halfCount, cellSize, majorEvery, minorColor, majorColor)`（XZ 地平面参考网格）。
- **`DebugDrawOptions`（值类型）**：
  - `bool Enabled`（默认编辑态 Preview 开启 `ShowGrid + ShowLights + ShowCameras`，Play/Game 态默认 `Enabled = false` 保证独立游戏与像素门禁零干扰）；
  - `bool ShowGrid`、`bool ShowLights`、`bool ShowColliders`、`bool ShowCameras`、`bool ShowSkeletons`。
- **`ViewportFrame` 接入（`Scripting/Managed/ProjectRendering.cs`）**：
  - 在 `RenderViewport` 中为每个视口持有可复用的 `DebugDraw3D` 实例，每帧绘制前 `Clear()` 并随当前 `DebugDrawOptions` 通过 `ViewportFrame.DebugDraw` 与 `ViewportFrame.DebugDrawOptions` 传入管线。

## 3. GPU 线框渲染器 `DebugLineRenderer`（D3）

在 `Packages/Rendering/` 新增 `DebugLineRenderer.cs` 与 `Resources/Shaders/DebugLines.slang`：
- **着色器 `DebugLines.slang`**：
  - 单 `ParameterBlock<DebugLineParameters>`（仅 1 个 `StructuredBuffer<float4x4> camera` 含 `viewProj`）；
  - 顶点输入 `float3 position : POSITION0; float4 color : COLOR0;`（28 B 紧凑单流，无索引缓冲）；
  - 管线拓扑 `ETopology::eLineList`，支持 `depthTest = true`（`ECompareOp.eLEqual`、`depthWriteEnable = false`，贴合 `ForwardPbrRenderer` 深度缓冲，依赖 `RENDER-03` 中修复的 D3D12 `DepthWriteMask` 映射保证双后端一致无自遮挡）与 `depthTest = false`（穿透叠层）两套缓存管线状态，开启标准 Alpha 混合（`SrcAlpha / InvSrcAlpha`）。
- **单图上传与扩容**：
  - 复用 `frame.Graph.ScheduleData` 上传当帧顶点切片，GPU 顶点缓冲初始容量 4096 顶点并按 2× 扩容、旧缓冲延后 4 帧安全退役；当两通道顶点数均为 0 时零 Pass、零上传。
- **内置场景可视化（`ForwardPbrRenderer`）**：
  - 在 Pass 4（ToneMap 输出到 `frame.Color` 之后，作为同图可选的 Pass 5）复用深度缓冲渲染深度测试线与叠层线（当仅需绘制调试线且无网格时亦不得早退跳过），确保调试线清晰锐利且不被 ToneMap/Bloom 模糊；
  - 当 `frame.DebugDrawOptions.Enabled` 为真时，`ForwardPbrRenderer` 复用 `SceneTransformMath.SolveWorldMatrices(scene)` 世界矩阵自动绘制：
    - `ShowGrid`：XZ 参考网格与原点 X/Y/Z 轴；
    - `ShowLights`：`DirectionalLight` 太阳方向束、`PointLight` 世界衰减范围三环、`SpotLight` 世界聚光内外锥体；
    - `ShowCameras`：场景中 `Scripting.Managed.Scene.Camera`（通过 `entity.Camera` 读取）的视锥体线框；
  - 业务脚本（如 `ActionSlicePlayerController` 经 `ActionSliceGameState` 同步真实斜坡 IK 脚部目标点与有效状态，由 `ActionSliceRenderer` 推送）可在同一帧向 `frame.DebugDraw` 追加自定义图元：当 `ShowSkeletons` 开启时绘制骨骼连线 + 真实斜坡 `TwoBoneIK` 脚部目标十字；当 `ShowColliders` 开启时绘制英雄 Jolt 胶囊碰撞体。

## 4. 编辑器 SceneView 开关与偏好持久化（D4）

- **`EditorPreferences.cs`**：新增 `DebugDrawEnabled`、`DebugDrawShowGrid`、`DebugDrawShowLights`、`DebugDrawShowColliders`、`DebugDrawShowCameras`、`DebugDrawShowSkeletons` 字段的 JSON 读写（旧配置文件缺省值向后兼容）；
- **`ImGuiEditorShell.cs`**：
  - 在 SceneView 顶部工具栏与顶部「视图」菜单提供「3D 调试线框」总开关及各分类勾选（网格/灯光/碰撞体/相机/骨骼），变更同步写入 `RenderViewport` 共享选项与 `EditorPreferences`；
  - 注册 `CommandBus` 命令 `editor.debug_draw`：支持无参查询当前开关与最近渲染顶点数，或传入 `{ enabled, showGrid, showLights, showColliders, showCameras, showSkeletons }` 切换，供自动化验收精确验证像素变化。

## 5. `Templates/3D` 与脚手架/项目管理器升级（D5）

- **`Templates/3D/` 升级**：
  - `EditorProject.json`：`"packages": {{PACKAGES_JSON}}`（`3d` 模板默认 `["Math3D", "Rendering"]`）；
  - 随模板提供确定性预置运行时资产：`CAAssets/Meshes/UnitCube.mesh`（合法 `CAMH` v2 带法线/UV/切线单位立方体网格）及 `CAAssets/Materials/{Ground,Hero,Accent}.mat`（标准 `PbrMaterial` JSON 资产）；
  - `CAAssets/Scenes/Main.scene`：预置 `DirectionalLight`、`EnvironmentLighting` 及挂有真实 `MeshRenderer`（指向 `Meshes/UnitCube.mesh`）与 `PbrMaterialBinding`（指向对应 `.mat`）的 `Ground`、`HeroCube`、`AccentBox`，全程通过通用静态 PBR 路径渲染，零实体名硬编码特判；
  - `CAResources/Game/GameProject.cs`：实现 `IProjectSceneComponents`（注册 `RenderingSceneComponents`）与 `IProjectRendering`（接入 `ForwardPbrRenderer`，Preview 视口接管既有 `SceneViewCamera3D` 自由导航与 `ViewportFrame.DebugDraw`，Game 视口带默认第三人称视角展示）；
  - 移除旧 `BasicLit.slang`，沿用 `Tools/cascaded_project.py` 现有**非覆盖**复制语义：在 `new` 及 `build` 检测到 `Rendering` 包时仅补齐缺失的 SDK `sdk/packages/Rendering/resources/Shaders/` 着色器至工程 `CAResources/Shaders/`（绝不静默覆盖用户已修改的工程着色器源码；且 `stage_engine_sdk.py` 审计清单同步包含 `DebugLines.slang`）。
- **`ProjectManagerShell.cs`**：
  - 可选包勾选区补齐 `Rendering（前向 PBR 渲染与阴影）` 与 `Animation（骨骼动画与状态机）`；选择 `3d` 模板时 `Math3D` 与 `Rendering` 均标必选并自动勾选；选择 `2d` / `empty` 时均默认取消勾选保持零载荷纯度。
- **`Tools/check_external_project.py` 与真实 PBR 编辑器交互验收同步更新**：
  - 适配所有受 `3d` 模板默认增配 `Rendering` 影响的断言（`ThreeDApp`、`ThreeDJoltApp`、`ThreeDAudioApp` 的严格包 DLL 集合均包含 `cascaded.rendering.dll`；热重载测试改用实际存在的 `CAResources/Shaders/ForwardPbr.slang`；`TwoDApp` 继续保持零 `Math3D`/零 `Rendering` 纯度）；
  - `editor.debug_draw` 的真实 SceneView 像素变化验收在真实使用 `ForwardPbrRenderer` 的工程中执行（`Tools/check_action_vertical_slice.py` Stage 2 校验开关前后的 SceneView 线框像素差异，同时 `Tools/check_editor_launcher.py` 验证 `editor.debug_draw` RPC 与工具栏/偏好往返，保留原 `PhysicsSandbox3D` 门禁无损）。
