# Proposal: 编辑器 3D 调试线框（DebugDraw3D）与开箱即用 PBR 3D 模板升级（ED-12）

## Why

引擎已完成 `RENDER-01/02/03`、`ANIM-03` 与 `GAME-01` 闭环，但编辑器日常 3D 关卡与玩法调试仍有两块明显缺口：
1. **缺少 3D 调试可视化层**：SceneView 中无法直观看到方向光照射方向、点/聚光衰减范围与锥体、相机视锥体、物理碰撞体/胶囊体轮廓、骨骼骨架与 IK 目标点，调试灯光与动作只能靠读数值；
2. **`Templates/3D` 模板落后于当前渲染能力**：通过 `ProjectManagerShell` 或 `cascaded_project.py new --template 3d` 新建的 3D 工程仍使用早期手写 `BasicLit.slang` + 仅依赖 `Math3D`，未开箱接入 `Packages/Rendering` 的 `ForwardPbrRenderer` + `DirectionalLight` + `PbrMaterial`，且项目管理器勾选面板尚不支持勾选 `Rendering` / `Animation` 可选包。

原生双后端（Vulkan & D3D12）均已支持 `ETopology::eLineList`，因此可在 **零 C++ 接口/绑定锁变更** 且严守 `PKG-03` 边界的前提下，一次性补齐跨视口 `DebugDraw3D` 线框通道并升级 3D 工程模板。

## What Changes

1. **零耦合纯数据 3D 调试绘制契约（`Scripting.Managed`）**：
   - 新增 `Scripting/Managed/DebugDraw3D.cs`，提供无任何渲染/物理/动画包依赖的纯数据 `DebugDraw3D` 收集器（支持 `DrawLine`、`DrawRay`、`DrawCross`、`DrawBox`、`DrawWireSphere`、`DrawCapsule`、`DrawCone`、`DrawFrustum`、`DrawGrid`，区分深度测试线与穿透叠层线两通道，固定上限防爆内存，稳态零 GC 分配）与 `DebugDrawOptions` 开关结构（`Enabled`、`ShowGrid`、`ShowLights`、`ShowColliders`、`ShowCameras`、`ShowSkeletons`）；
   - 在 `Scripting/Managed/ProjectRendering.cs` 的 `ViewportFrame` 上暴露 `DebugDraw` 与 `DebugDrawOptions`，供任意渲染管线与玩法脚本在编辑态/试玩态读写。
2. **GPU 线框渲染器与 SceneView 集成（`Packages/Rendering` + `Scripting.Editor`）**：
   - 在 `Packages/Rendering` 新增 `DebugLineRenderer.cs` 与 `Resources/Shaders/DebugLines.slang`（`ETopology::eLineList`，位置 + RGBA8/Float4 顶点流，2× 几何扩容顶点缓冲，经当帧 `frame.Graph.ScheduleData` 同图上传，稳态 `extraSubmits=0 / structAllocs=0`）；
   - 将 `DebugLineRenderer` 集成进 `ForwardPbrRenderer`（同图尾部叠绘，深度测试通道复用场景深度缓冲，叠层通道无深度测试直接叠加），并提供场景内置辅助绘制（地平面网格、主方向光射线、`PointLight` 球体、`SpotLight` 锥体、`Camera3D` 视锥体）；
   - 在 `Scripting/Managed/Editor/ImGuiEditorShell.cs` 的 SceneView 工具栏与「视图」菜单中新增 3D 调试线框开关（持久化至 `EditorPreferences.cs`）并注册只读/可写 `CommandBus` 命令 `editor.debug_draw`；严格遵守 `PKG-03`（`Scripting.Editor` 零引用 `Cascaded.Rendering` / `Cascaded.Animation`）；
   - 在 `Samples/ActionVerticalSlice3D/CAResources/Game/ActionSliceRenderer.cs` 中把英雄骨骼连线、斜坡 `TwoBoneIK` 脚部目标十字与 Jolt 胶囊碰撞体推送至 `frame.DebugDraw`（受开关控制，默认不干扰像素真值，开启即见）。
3. **升级 `Templates/3D` 与工程管理器/脚手架（开箱即用 PBR 3D）**：
   - 升级 `Templates/3D/`：`EditorProject.json` 与 `Cascaded.Game.csproj` 默认启用 `["Math3D", "Rendering"]`，`CAResources/Game/GameProject.cs` 开箱接入 `ForwardPbrRenderer` + `DebugDraw3D`（内置程序化材质/网格兜底，无需外部资产即可立刻在编辑态与试玩态呈现 PBR 光照、主方向光阴影、天空与 3D 调试网格），`CAAssets/Scenes/Main.scene` 预置 `DirectionalLight`、`EnvironmentLighting`、`Ground`、`HeroCube`、`AccentBox`；
   - 更新 `Tools/cascaded_project.py`：`TEMPLATE_DEFAULT_PACKAGES["3d"] = ["Math3D", "Rendering"]`，且在 `new` / `build` 检测到 `Rendering` 包时自动从 SDK `sdk/packages/Rendering/resources/Shaders/` 同步最新 PBR/Sky/PostProcess/DebugLines 着色器到工程 `CAResources/Shaders/`（2D/Empty 模板仍保持零可选包零着色器拷贝）；
   - 更新 `Scripting/Managed/Editor/ProjectManagerShell.cs`：补齐 `Rendering` 与 `Animation` 可选包复选框（选择 `3d` 模板时自动必选 `Math3D` + `Rendering`）；
   - 同步更新 `Tools/stage_engine_sdk.py` 审计清单与 `Tools/check_external_project.py` 的 `3d` 模板验收（确认 `ThreeDApp` 真实运行 PBR+阴影+调试线，同时 `TwoDApp` 继续 100% 零可选包纯度）。

## Non-goals

- 不做 3D 文字标签（Billboard Text）、带光照实心调试网格或鼠标拾取调试线框；
- 不新增或修改任何 C++ `IImGui` 或渲染后端接口（`interface-ids.lock` 与 `binding-methods.lock` 零变更）；
- 不改变 `Templates/Empty` 与 `Templates/2D` 的零可选包契约；
- 不破坏 `Samples/PhysicsSandbox3D`、`Samples/TwoPass2D` 的既有构建与门禁。

## Capabilities

### New Capabilities
- `editor-debug-draw-3d`: 定义 `Scripting.Managed` 纯数据 `DebugDraw3D` 收集契约、`Packages/Rendering` 同图 `DebugLineRenderer`（Vulkan/D3D12 `eLineList`）与编辑器 SceneView 开关/偏好/`editor.debug_draw` RPC 闭环。

### Modified Capabilities
- `external-project-and-engine-sdk`: `3d` 模板默认可选包升级为 `["Math3D", "Rendering"]`，新建 3D 工程开箱自带 `ForwardPbrRenderer` + `DirectionalLight` + `EnvironmentLighting` + `DebugDraw3D`，`cascaded_project.py` 自动从 SDK 同步 `Rendering` 包着色器，`ProjectManagerShell` 支持勾选 `Rendering`/`Animation`。

## Impact

- **受影响模块**：`Scripting/Managed/{DebugDraw3D.cs,ProjectRendering.cs}`、`Scripting/Managed/Editor/{ImGuiEditorShell.cs,EditorPreferences.cs,ProjectManagerShell.cs}`、`Packages/Rendering/{DebugLineRenderer.cs,Resources/Shaders/DebugLines.slang,ForwardPbrRenderer.cs}`、`Templates/3D/`、`Tools/{cascaded_project.py,stage_engine_sdk.py,check_external_project.py,check_editor_launcher.py}`、`Samples/ActionVerticalSlice3D/CAResources/Game/ActionSliceRenderer.cs`、`Test/GameInputTests/DebugDrawAndTemplateTests.cs`。
- **依赖关系**：建议排在 `RENDER-03` 之后（Wave 2），直接承接 `RENDER-03` 最终着色器与 `ForwardPbrRenderer` 管线布局，避免合并冲突。
