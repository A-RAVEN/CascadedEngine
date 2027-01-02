# Tasks: 编辑器 3D 调试线框（DebugDraw3D）与开箱即用 PBR 3D 模板升级（ED-12）

## 1. 纯数据 `DebugDraw3D` 契约（`Scripting.Managed`）
- [ ] 1.1 新增 `Scripting/Managed/DebugDraw3D.cs`：实现 `DebugLineVertex`（28 B）、双通道有界 `DebugDraw3D` 收集器（`DrawLine`/`DrawRay`/`DrawCross`/`DrawBox`/`DrawWireSphere`/`DrawCapsule`/`DrawCone`/`DrawFrustum`/`DrawGrid`，稳态 `Clear()` 0 B 分配）与 `DebugDrawOptions` 配置结构。
- [ ] 1.2 在 `Scripting/Managed/ProjectRendering.cs` 的 `RenderViewport` 与 `ViewportFrame` 挂载每视口复用的 `DebugDraw3D` 与 `DebugDrawOptions`（Preview/Game 独立开关，Play/独立播放器默认关闭零干扰），保持零 C++ 绑定锁变更与 `PKG-03` 隔离。

## 2. GPU 线框渲染器与 SceneView 集成（`Packages/Rendering` + `Scripting.Editor`）
- [ ] 2.1 新增 `Packages/Rendering/Resources/Shaders/DebugLines.slang` 与 `Packages/Rendering/DebugLineRenderer.cs`（`ETopology::eLineList`，`ECompareOp.eLEqual` + `depthWriteEnable = false` 深度测试与穿透叠层双管线缓存，2× 扩容顶点缓冲经 `frame.Graph.ScheduleData` 上传，空通道零 Pass，稳态 `extraSubmits=0 / structAllocs=0`）。
- [ ] 2.2 在 `ForwardPbrRenderer.cs` 集成 `DebugLineRenderer`（ToneMap 写回 `frame.Color` 后的可选同图 Pass 5；有调试线时不得空场景早退）并基于 `SceneTransformMath.SolveWorldMatrices(scene)` 内置参考网格、方向光/点光/聚光、`Scripting.Managed.Scene.Camera`（`entity.Camera`）视锥体可视化。
- [ ] 2.3 在 `Scripting/Managed/Editor/EditorPreferences.cs` 与 `ImGuiEditorShell.cs` 新增 3D 调试线框总开关/分类勾选（SceneView 工具栏 +「视图」菜单）、偏好持久化及 `CommandBus` `editor.debug_draw` 命令（严守 `Scripting.Editor` 零静态引用 `Cascaded.Rendering`）。
- [ ] 2.4 在 `Samples/ActionVerticalSlice3D/CAResources/Game/` 中经 `ActionPlayerController.cs` → `ActionSliceGameState` 同步真实斜坡 IK 脚部目标点与有效状态，并在 `ActionSliceRenderer.cs` 中接入骨骼连线、真实斜坡 `TwoBoneIK` 脚部目标十字与 Jolt 胶囊碰撞体推送（受 `ShowSkeletons`/`ShowColliders` 控制），同步 `DebugLines.slang` 至样本着色器目录。

## 3. `Templates/3D`、脚手架与项目管理器升级
- [ ] 3.1 升级 `Templates/3D/`（`EditorProject.json`、`Cascaded.Game.csproj`、`CAResources/Game/GameProject.cs`、`CAAssets/Meshes/UnitCube.mesh`、`CAAssets/Materials/{Ground,Hero,Accent}.mat`、`CAAssets/Scenes/Main.scene`）开箱接入 `Math3D;Rendering`、`ForwardPbrRenderer`、真实静态 `MeshRenderer` + `PbrMaterialBinding`、`DirectionalLight`、`EnvironmentLighting` 与 `DebugDraw3D`，移除旧 `BasicLit.slang`。
- [ ] 3.2 更新 `Tools/cascaded_project.py`（`TEMPLATE_DEFAULT_PACKAGES["3d"] = ["Math3D", "Rendering"]`，并在 `new`/`build` 启用 `Rendering` 包时以**非覆盖**方式从 SDK 补齐缺失渲染着色器至 `CAResources/Shaders/`）、`Tools/stage_engine_sdk.py`（审计清单加入 `DebugLines.slang`）与 `Scripting/Managed/Editor/ProjectManagerShell.cs`（新增 `Rendering` 与 `Animation` 可选包勾选且 `3d` 模板默认必选 `Math3D + Rendering`）。

## 4. 单元测试、外部工程门禁与编辑器双门禁验收
- [ ] 4.1 新增 `Test/GameInputTests/DebugDrawAndTemplateTests.cs` 覆盖 `DebugDraw3D` 全部图元顶点数/容量截断/稳态零分配、`EditorPreferences` 往返、`PKG-03` 零耦合（`Scripting.Editor` 不引用 `Cascaded.Rendering`）。
- [ ] 4.2 更新 `Tools/check_external_project.py` 全部受 `3d` 默认增配 `Rendering` 影响的断言（`ThreeDApp`、`ThreeDJoltApp`、`ThreeDAudioApp`、`ForwardPbr.slang` 热重载及 `TwoDApp` 零可选包纯度），并在 `Tools/check_action_vertical_slice.py` Stage 2（真实 `ForwardPbrRenderer` SceneView）验证 `editor.debug_draw` 开关像素差异，在 `Tools/check_editor_launcher.py` 验证 `editor.debug_draw` RPC 与工具栏/偏好往返（保留 `PhysicsSandbox3D` 既有门禁无损）。
- [ ] 4.3 运行双配置 `build.py`、`check_interface_encapsulation.py`、`GameInputTests`（Release/Debug）、`check_external_project.py`、`check_forward_pbr.py`、`check_action_vertical_slice.py` 及 `check_editor_launcher.py` 双门禁（静默 + 真前台桌面 `--interactive --input-mode foreground`）并目视核验截图，将完整结果写入 `evidence/verification.md`。
