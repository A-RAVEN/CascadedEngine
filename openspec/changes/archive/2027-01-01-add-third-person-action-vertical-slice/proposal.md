## Why

引擎已完成 `Packages/Jolt` 角色控制、`ANIM-01`–`ANIM-03` 骨骼动画与状态机/Montage/Inertializer/IK、`RENDER-01`–`RENDER-02` 静态与蒙皮前向 PBR + 阴影、`Packages/Audio` 音频事件与 `Packages/RuntimeUI` 高效 GPU HUD，以及 `PKG-02`/`PKG-03` 独立导出与裁剪。但这些可选包至今仍分散在各自隔离夹具与单模块测试中，尚未在同一个真实可玩 3D 动作工程里端到端串联验证——既缺少面向引擎使用者的完整 3D 动作样板，也缺少跨包集成（物理移动 → 动画状态机/蒙太奇/IK → 蒙皮 PBR + 动态阴影 → 音频事件 → HUD 反馈 → 编辑器内嵌拓扑监视 → 裁剪独立发布）的端到端回归防线。

## What Changes

- **新增独立可玩 3D 第三人称动作垂直切片工程 `Samples/ActionVerticalSlice3D/`**（不破坏 `Samples/PhysicsSandbox3D` 既有帧步调与交互基线）：
  - **资产与场景**：内置带骨骼的 3D 动作角色（生成/导入 `.glb` → `ANIM-01` 编译为 `.mesh`/`.skel`/`.anim` 1:N 产物）、带真实法线/UV/切线的静态竞技场/斜坡/立柱 `.glb` → `CAMH` v2 `.mesh` + `PbrMaterial` `.mat` + 贴图 `.tex` + 轻击/闪避 `AnimMontage` `.montage` + 脚步/挥砍/闪避 `.wav` 经 `Packages/Audio` 导入生成的 `.aud` 与 `.cue` + `RuntimeUI` HUD/暂停菜单 `.rml`/`.rcss`，附带故意未被引用的冗余测试资产（`UnusedProp.*`、`UnusedSfx.wav`/`.aud`）用于验证 `PKG-02` 裁剪；
  - **玩法输入与物理闭环（`Scripting.Managed` + `Packages/Jolt` + `Packages/Math3D`）**：在既有 `GameInput`/`GameSession`/`PlayerInputSnapshot` 上以纯加法扩展动作键位状态（`Sprint`/`Shift`、`PrimaryAttack`/`J`、`Dodge`/`K`、`Pause`/`Escape`，零 C++ 绑定锁变更、保留旧构造兼容），驱动第三人称角色控制器（移动、奔跑、跳跃、斜坡贴地、碰撞阻挡、闪避冲刺位移）+ 轨道跟随相机 + `EntityBehavior` 动作玩法控制；
  - **虚幻级动画驱动（`Packages/Animation` `ANIM-03`）**：Code-First `AnimStateMachine<ActionAnimState>`（`Idle` / `Locomotion` / `Airborne` / `Land`），`Locomotion` 使用带 `SyncMarker` 与脚步事件配置的 `BlendSpace1D`（Walk ↔ Run），轻击/闪避通过 `AnimMontage` + `MontageSlot` + `AnimNotifyState` 触发，状态打断经过 `Inertializer` 平滑过渡，斜坡行走应用 Component-Space `TwoBoneIK` 脚部贴地，并向 `AnimDebugRegistry` 注册只读调试提供者；
  - **静态 + 蒙皮前向 PBR 渲染（`Packages/Rendering` `RENDER-02`）**：主方向光阴影 + 场景静态 PBR 地形/障碍物 + 骨骼角色蒙皮 PBR 与实时动态投影，同一 `frame.Graph` 末尾合批叠加 `RuntimeUiGpuRenderer` HUD/暂停菜单；
  - **音频与 RuntimeUI 闭环（`Packages/Audio` + `Packages/RuntimeUI`）**：动画事件与 `AnimNotifyState` 驱动脚步声与挥砍/闪避 `.cue`/`.aud` 音效触发（带冷却与静默/headless 安全路径）；实时 HUD 展示当前动画状态、速度、Montage 槽权重、体力/连击状态及可交互暂停/调试开关；
  - **工程构建与元数据**：遵循编辑器编译契约的 `Scripting/Game/Cascaded.Game.csproj`（源码位于 `CAResources/Game/`）、`Samples/ActionVerticalSlice3D/build.py`（资源与 Audio `.aud` 编译、Shader 编译、`GameScripts.dll` 与原生包 DLL 输出）、`EditorProject.json`（含 `"publish"` `backends: "all"`、`title` 与裁剪规则）。
- **端到端编辑器 + 裁剪导出 + 双后端播放器自动验收 `Tools/check_action_vertical_slice.py`**：
  - 在 `CascadedEditor.exe` 打开 `Samples/ActionVerticalSlice3D`：先验证 SceneView 实时 PBR + 阴影画面，再通过 `scene.play` 进入试玩驱动 `EntityBehavior` 注册 `AnimDebugRegistry` 提供者后验证 `anim.inspect`（JSON + Mermaid）实时状态查询、内置 `anim-graph.html` 面板只读拓扑可视化（零外部浏览器弹窗），完成后 `scene.stop`；
  - 通过 `Tools/export_standalone.py --backend all --config <config> --prune-assets --profile release` 执行 `PKG-02`/`PKG-03` 裁剪导出至仓外临时目录：断言未引用冗余资产（含 `UnusedSfx.aud`）被裁剪、已引用 `.scene → .mat/.tex/.montage → .anim/.skel/.mesh/.cue/.aud/.rml/.rcss` 全部保留且零编辑器程序集泄漏；
  - 在 Vulkan 与 D3D12 双后端运行导出的独立 `CascadedPlayer.exe`（`--headless` 与 `--no-activate --background-input` 后台真输入）：发送移动/攻击/闪避/暂停输入，验证状态机迁移、Montage 触发、角色位移与蒙皮阴影画面变化、HUD 更新、零抢焦点、零验证层报错。

## Non-goals

- 不追求商业美术精度或复杂战斗系统（不做复杂敌人 AI 群、连招树编辑器、剧情过场或多人联机）；
- 不包含物理手柄接入与运行时键位重绑定（`INPUT-01` 延后，本垂直切片仅在现有 `GameInput`/`PlayerInputSnapshot` 上做纯加法键盘动作扩展）；
- 不修改 `Samples/PhysicsSandbox3D`；
- 不新增 C++ 引擎接口或修改 `Tools/CodeGen/interface-ids.lock` / `binding-methods.lock`。

## Capabilities

### New Capabilities
- `third-person-action-vertical-slice`: 串联 Jolt、ANIM-03、RENDER-02、Audio、RuntimeUI 与 PKG-02/PKG-03 裁剪发布的完整第三人称动作垂直切片样板与双后端端到端验收闭环。

### Modified Capabilities
- （无 —— 纯加法新增样板工程与跨包集成验收，不修改既有引擎核心规范）

## Impact

- **新样板工程**：`Samples/ActionVerticalSlice3D/`（`EditorProject.json`、`Scripting/Game/Cascaded.Game.csproj`、`build.py`、`CAResources/`、`CAAssets/`、`AssetArtifacts.json`）。
- **纯加法托管输入扩展**：`Scripting/Managed/GameInput.cs`、`Scripting/Managed/GameSession.cs`（在既有 `PlayerInputSnapshot` 与键盘路由上纯加法补齐 `Sprint`/`PrimaryAttack`/`Dodge`/`Pause`，保持旧构造完全兼容、零原生绑定锁变动）。
- **端到端验收脚本与单元测试**：`Tools/check_action_vertical_slice.py`、可选在 `Test/GameInputTests/` 补充纯 CPU 垂直切片状态机/拓扑体检回归。
- **前置依赖**：依赖 `add-skinned-forward-pbr-and-editor-preview`（`RENDER-02`）落地后的蒙皮前向 PBR 渲染契约与编辑器内嵌 `anim-graph.html` 面板。
- **零 C++ 改动**：纯 C# 托管样板 + 资产 + Python 构建/验收脚本，零原生接口/锁变更。
