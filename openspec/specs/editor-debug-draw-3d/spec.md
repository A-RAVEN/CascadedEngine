# editor-debug-draw-3d Specification

## Purpose
定义零耦合纯数据 `DebugDraw3D` 收集契约（`Scripting.Managed`）、基于双后端 `ETopology::eLineList` 的单图 GPU 线框渲染器 `DebugLineRenderer`（`Packages/Rendering`）以及编辑器 SceneView 调试线框开关、偏好持久化与 `editor.debug_draw` CommandBus RPC（ED-12）。

## Requirements

### Requirement: 零耦合纯数据 `DebugDraw3D` 收集与同图 GPU 线框渲染
引擎 MUST 在严守 `PKG-03` 依赖边界与零 C++ 绑定锁变更的前提下提供跨视口 3D 调试线框渲染能力：
- `Scripting.Managed` MUST 提供无任何可选包/编辑器依赖的纯数据 `DebugDraw3D` 收集器（支持 `DrawLine`、`DrawRay`、`DrawCross`、`DrawBox`、`DrawWireSphere`、`DrawCapsule`、`DrawCone`、`DrawFrustum`、`DrawGrid`，区分深度测试与穿透叠层双通道，有界容量上限防爆内存，每帧 `Clear()` 零 GC 分配）与 `DebugDrawOptions`（`Enabled`/`ShowGrid`/`ShowLights`/`ShowColliders`/`ShowCameras`/`ShowSkeletons`），并通过 `ViewportFrame` 暴露给渲染管线与玩法脚本；
- `Packages/Rendering` MUST 提供 `DebugLineRenderer` 与 `DebugLines.slang`（`ETopology::eLineList` 紧凑 28 B 位置+RGBA 顶点流，2× 几何扩容缓冲经 `frame.Graph.ScheduleData` 同图上传，双通道无顶点时零 Pass、稳态 `extraSubmits == 0` 且 `structAllocs == 0`），集成于 `ForwardPbrRenderer` 并在开关开启时自动绘制参考网格、方向光/点光/聚光辅助线与相机视锥体；
- Vulkan 与 D3D12 双后端线框渲染结果一致且 Debug 验证层零错误。

#### Scenario: 开启与关闭 DebugDraw3D 在双后端产生可测线框像素与零分配稳态
- **WHEN** 在含方向光、点光、聚光与骨骼角色的 PBR 场景中，先以 `DebugDrawOptions.Enabled = false` 渲染，再开启 `Enabled = true`（启用网格、灯光、胶囊碰撞体与骨骼/IK 辅助线）在 Vulkan 与 D3D12 双后端渲染
- **THEN** 关闭时线框 Pass 零开销且与纯 PBR 输出一致；开启时渲染输出 MUST 出现清晰的 3D 网格/灯光/骨骼/胶囊线框像素变化（双后端一致），稳态 `extraSubmits == 0` 且 `structAllocs == 0`，Debug 验证层零错误

### Requirement: 编辑器 SceneView 调试线框开关、偏好持久化与 `editor.debug_draw` RPC
编辑器 MUST 在 `Scripting.Editor` 零静态引用 `Cascaded.Rendering` 的前提下提供 3D 调试线框控制入口：
- `ImGuiEditorShell` MUST 在 SceneView 工具栏与「视图」菜单中提供总开关及网格/灯光/碰撞体/相机/骨骼分类勾选，并将状态持久化至 `EditorPreferences`；
- `CommandBus` MUST 注册 `editor.debug_draw` 命令支持查询与切换开关状态，变更后下一帧即时反映在 SceneView 渲染结果中。

#### Scenario: 通过编辑器工具栏与 `editor.debug_draw` RPC 切换线框可见性
- **WHEN** 编辑器打开 3D PBR 工程并通过 `editor.debug_draw` 切换开关（关 → 开 → 关）
- **THEN** `editor.debug_draw` MUST 返回最新开关与绘制顶点数快照；开启与关闭态的 SceneView 截图 MUST 存在清晰可测的线框像素差异，关闭后恢复无污染，且偏好设置可持久化往返
