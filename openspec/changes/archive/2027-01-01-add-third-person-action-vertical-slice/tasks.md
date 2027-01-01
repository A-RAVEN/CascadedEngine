## 1. 基线复核与工程脚手架

- [x] 1.1 复核前置依赖 `RENDER-02`（`ForwardPbrSkinnedDraw` / `CollectSkinnedDraws`、内嵌 `anim-graph.html`）已落地，确认 `Samples/PhysicsSandbox3D` 保持零修改。
- [x] 1.2 创建 `Samples/ActionVerticalSlice3D/` 目录脚手架：`EditorProject.json`（含 `"publish"` `backends: "all"`、`title`、`pruneAssets: true`、`profile: "release"` 配置）、符合编辑器编译契约的 `Scripting/Game/Cascaded.Game.csproj`（引用 `Math3D`/`Jolt`/`Animation`/`Rendering`/`Audio`/`RuntimeUI` 可选包，包含 `CAResources/Game/**/*.cs`）与 `Samples/ActionVerticalSlice3D/build.py`。
- [x] 1.3 在 `Scripting/Managed/GameInput.cs` 与 `Scripting/Managed/GameSession.cs` 的既有 `PlayerInputSnapshot` 和按键路由上以纯加法补齐动作按键状态（`Sprint`/`Shift`、`PrimaryAttack`/`J`、`Dodge`/`K`、`PausePressed`/`Escape`），保持既有构造兼容且零 `CA_BIND()` 绑定锁变更。

## 2. 确定性 3D 动作资产与导入编译链

- [x] 2.1 在 `Samples/ActionVerticalSlice3D/build.py` 实现确定性源资产生成：
  - 9 关节骨骼角色 `CAResources/Models/Hero.glb`（含 `Idle`/`Walk`/`Run`/`Jump`/`AttackLight`/`Dodge` 六段真实骨骼动作及有效 `inverseBindMatrices` 与归一化权重）；
  - 含真实法线/UV/切线的竞技场平面、20° 斜坡与立柱静态几何 `CAResources/Models/ArenaFloor.glb` / `Ramp.glb` / `Pillar.glb`（经 `GltfFormatParser` 编译为 `CAMH` v2 使法线贴图生效）、法线/金属粗糙度/基础色 `.png` 贴图、脚步/挥砍/闪避 `.wav` 音效，以及故意未被引用的冗余测试资产 `UnusedProp.glb` / `UnusedSfx.wav` / `UnusedProp.mat`。
- [x] 2.2 确保 `Packages/Audio` 导入器可用，通过引擎真实资产导入管线编译输出 `CAAssets/` 产物（`.mesh` v2、`.skel`、`.anim`、`.tex`、`.aud` 与 `AssetArtifacts.json`），编写 `Materials/*.mat`、`Animations/AttackLight.montage`、`Animations/Dodge.montage`、`Audio/*.cue`（引用真实 `.aud` 产物）、`UI/Hud.rml` + `Hud.rcss` 与 `Scenes/Arena.scene`（场景组件真实引用闭合资产，代码独有资源按 `publish.alwaysInclude` 精确保留）；同步编译双后端项目 ShaderLibrary 与 `out/samples/ActionVerticalSlice3D/GameScripts.dll`（含随包原生 DLL），并通过 `Tools/check_assets.py --project Samples/ActionVerticalSlice3D --verify-artifact-hashes`。

## 3. 玩法、动画状态机、渲染、音频与 HUD 实现

- [x] 3.1 实现 `ActionPlayerController`（`EntityBehavior` + `Jolt` `CharacterMotor3D` + 第三人称相机）：支持移动、奔跑、跳跃、20° 斜坡贴地行走与双脚射线高度探测、障碍物碰撞与闪避位移。
- [x] 3.2 实现 `ActionAnimDriver`（`Packages/Animation` `ANIM-03`）：
  - 声明式 `AnimStateMachine<ActionAnimState>`（`Idle`/`Locomotion`/`Airborne`/`Land`，`ValidateTopology()` 0 告警）；
  - `BlendSpace1D`（`Walk` ↔ `Run` + 显式装配 `LeftFoot`/`RightFoot` `SyncMarker` 相位同步与对应步点 `AnimationEvent` 触发脚步音效）；
  - `AttackLight.montage`（含 `HitboxActive` `AnimNotifyState` 并在 `Begin` 回调中触发挥砍音效）与 `Dodge.montage` 打断逻辑（验证 `HitboxActive.End` 必补发且 `activeHitboxes == 0`）+ `Inertializer` 平滑衰减；
  - Component-Space `TwoBoneIK.Solve` 斜坡脚部贴地（单趟 `EvaluateComponentSpace` → `TwoBoneIK` → `ComputeSkinMatricesFromComponentSpace`）；
  - 向 `AnimDebugRegistry` 注册/安全注销只读调试提供者。
- [x] 3.3 实现 `ActionSliceRenderer`（`Packages/Rendering` `RENDER-02` + `Packages/RuntimeUI`）：
  - `Preview` 与 `Game` 视口复用 `ForwardPbrRenderer`，经 `CollectSkinnedDraws` 零分配提交主角蒙皮网格与静态 PBR 场景同图阴影+着色；
  - `Game` 视口在同图末尾叠加 `RuntimeUiGpuRenderer` HUD（显示状态、速度、Montage 权重、体力/连击、IK 状态与 `Escape` 暂停覆盖层），保持 `extraSubmits == 0`；
  - 接入 `Packages/Audio` 动画事件音效触发（headless/无音频设备安全降级并记录事件遥测计数）。

## 4. 端到端自动验收与双后端回归

- [x] 4.1 补充纯 CPU 单元测试（`Test/GameInputTests/ActionVerticalSliceTests.cs`）：验证垂直切片状态机拓扑（0 告警）、攻击被闪避打断必补发 `HitboxActive.End`、斜坡 `TwoBoneIK` 脚部贴地精度。
- [x] 4.2 新增 `Tools/check_action_vertical_slice.py` 实现全链路四阶段验收：
  - 阶段 1：`Samples/ActionVerticalSlice3D/build.py` + `check_assets.py --verify-artifact-hashes`；
  - 阶段 2：`CascadedEditor.exe` 打开样板，抓拍编辑态 SceneView PBR+阴影画面，随后经 `scene.play` 进入试玩驱动 `EntityBehavior` 注册 `AnimDebugRegistry` 提供者，验证 `anim.inspect`（JSON + Mermaid）与内置 CEF 面板切换 `anim-graph.html`（零外部浏览器），完成后 `scene.stop`；
  - 阶段 3：`Tools/export_standalone.py --backend all --config <config> --prune-assets --profile release` 仓外裁剪导出，验证未引用 `Unused*`（含 `UnusedSfx.aud`）被剔除、全部引用闭包（含 `.aud`）与双后端库保留、零编辑器/WebView2/清单泄漏；
  - 阶段 4：Vulkan & D3D12 双后端在仓外导出目录运行 `CascadedPlayer.exe`（`--headless` + `--no-activate --background-input`），注入移动/攻击/闪避/暂停输入，断言状态迁移、角色位移、蒙皮+阴影像素差异、HUD 更新、零抢焦点与 Debug Validation Layer 0 报错。
- [x] 4.3 在 `RelWithDebInfo` 与 `Debug` 双配置实跑 `Tools/check_action_vertical_slice.py`，目视核验关键态截图（编辑器 PBR+阴影、内嵌 `anim-graph.html`、播放器 Idle/Move/Attack/Pause），全量回归既有门禁并留存轻量证据。
