## Context

引擎的核心玩法与内容子系统（`Packages/Jolt`、`Packages/Math3D`、`Packages/Animation` `ANIM-01/02/03`、`Packages/Rendering` `RENDER-01/02`、`Packages/Audio`、`Packages/RuntimeUI`）以及工程化流水线（`ASSET-06`、`PKG-02`、`PKG-03`、`CLI-01`、`ED-11`）均已独立完成并归档，但缺少一个把所有子系统串联在同一真实 3D 动作工程内的完整垂直切片样板与跨包端到端验收。

既有 `Samples/PhysicsSandbox3D` 承担编辑器启动、帧步调（`PERF-01`）与多视口交互门禁基线，不宜直接大改；因此新增独立工程 `Samples/ActionVerticalSlice3D/`，在零扰动旧基线的前提下完整跑通「资源编译导入 → 编辑器 PBR+阴影+内嵌动画拓扑实时监视 → `PKG-02`/`PKG-03` 裁剪发布 → 双后端独立 `CascadedPlayer.exe` 可玩验证」全链路。

## Goals / Non-Goals

**Goals:**
- 建立独立、自包含、可一键构建的第三人称动作样板工程 `Samples/ActionVerticalSlice3D/`；
- 在单一工程内真实集成 `Jolt` 角色控制 + `ANIM-03`（`AnimStateMachine`、`BlendSpace1D`+`SyncMarker`、`AnimMontage`+`MontageSlot`+`AnimNotifyState`、`Inertializer`、`TwoBoneIK` 斜坡贴地、`AnimDebugRegistry`）+ `RENDER-02`（静态与蒙皮前向 PBR + 主方向光实时动态阴影）+ `Audio`（动画事件触发音效）+ `RuntimeUI`（同图合批 HUD 与暂停覆盖层）；
- 提供自动化端到端验收脚本 `Tools/check_action_vertical_slice.py`，覆盖编辑器场景预览与内嵌 `anim-graph.html`、`PKG-02`/`PKG-03` 仓外裁剪导出验证、以及 Vulkan & D3D12 双后端独立播放器实玩输入/画面/零抢焦点回归；
- 保持 0 C++ 接口修改、0 绑定锁变更。

**Non-Goals:**
- 不做复杂关卡、多敌人 AI、商业级美术资产或手柄支持（`INPUT-01` 后续另立）；
- 不修改 `Samples/PhysicsSandbox3D`；
- 不新增引擎原生模块或破坏可选包隔离规则。

## Decisions

### D1. 独立样板工程目录与确定性资产管线（`Samples/ActionVerticalSlice3D/`）
- 工程严格遵循编辑器编译契约与引擎分根结构（与 `Samples/PhysicsSandbox3D` 对齐）：
  - `EditorProject.json`：声明 `defaultScene: "Scenes/Arena.scene"`、`gameAssembly: "../../out/samples/ActionVerticalSlice3D/GameScripts.dll"` 与 `"publish"` 节（`pruneAssets: true`、`profile: "release"`、`backends: "all"`、`title: "Cascaded Action Vertical Slice"`，必要时配 `alwaysInclude`）；
  - `Scripting/Game/Cascaded.Game.csproj`：位于编辑器 `GameScriptCompiler` 固定查找的标准路径，引用可选包 `Math3D`/`Jolt`/`Animation`/`Rendering`/`Audio`/`RuntimeUI`，包含 `CAResources/Game/**/*.cs` 源码，构建产物及 Jolt/Audio/RuntimeUI 所需原生依赖统一输出至 `out/samples/ActionVerticalSlice3D/`；
  - `CAResources/`：源资产（确定性生成的 9 关节骨骼动作角色 `Models/Hero.glb`、含真实法线/UV/切线的静态竞技场/斜坡/立柱 `Models/ArenaFloor.glb`/`Ramp.glb`/`Pillar.glb`——走现有 `GltfFormatParser` 产出 `CAMH` v2 使法线贴图与侧面光照真实生效、基础色/法线/金属粗糙度贴图 `Textures/*.png`、脚步/挥砍/闪避 `Audio/*.wav`、故意不被引用的 `Models/UnusedProp.glb`/`Audio/UnusedSfx.wav`）、着色器源（同步自 `Packages/Rendering/Resources/Shaders` 与 `Packages/RuntimeUI/Resources/Shaders`）及 `Game/` 托管工程源码；
  - `CAAssets/`：经引擎真实编译管线生成的 `.mesh`（`CAMH` v2 含法线/UV/切线及角色 `SkinStream`）、`.skel`（`CASK`）、`.anim`（`CAAN`：`Idle`/`Walk`/`Run`/`Jump`/`AttackLight`/`Dodge`）、`.tex`（`CATX`）及经 `Packages/Audio`（`AudioAutoReimporter`）生成的 `CAAU` `.aud`（含 `UnusedSfx.aud`）；加上手写/结构化运行时资产 `Materials/*.mat`（`PbrMaterial`）、`Animations/AttackLight.montage` / `Dodge.montage`（`AnimMontage`）、`Audio/*.cue`（`AudioCue` 引用真实 `.aud` 产物路径）、`UI/Hud.rml` + `Hud.rcss`、`Scenes/Arena.scene`（场景组件真实引用角色 `.mesh`/`.skel`/基础 `.anim`/`.montage`/`.mat`/`.cue`/HUD 路径，确保 `PKG-02` 真实闭包覆盖，代码独有资源按 `publish.alwaysInclude` 精确保留）及故意未被引用的 `Materials/UnusedProp.mat`；
  - `AssetArtifacts.json`：标准 `ASSET-06` 1:N 源-产绑定清单（严守 `.scene`/`.mat`/`.montage` 不入清单禁令，所有导入子产物引用清单真实 `productPath`）。
- `Samples/ActionVerticalSlice3D/build.py` 负责确定性生成/校验源资产、确保 `Packages/Audio` 导入器可用并执行全部真实资产（含 `.wav → .aud`）导入编译、编译双后端项目 ShaderLibrary 与构建 `out/samples/ActionVerticalSlice3D/GameScripts.dll`（含随包原生 DLL），使仓内开发者与 CI 无需外部手工美术软件即可一步复现。

### D2. 第三人称动作玩法与动画状态机架构
- **纯加法托管输入扩展（零 C++ 绑定锁变更）**：
  - 既有 `PlayerInputSnapshot` 仅含 `MoveForward/Backward/Left/Right/Jump`；在不提前引入 `INPUT-01` 手柄/重绑定框架的前提下，复用已绑定至 `binding-methods.lock` 的 `GetKeyTransitionCount` 在 `Scripting/Managed/GameInput.cs` 与 `GameSession.cs` 中纯加法补齐动作状态字段（`Sprint`/`Shift`、`PrimaryAttack`/`J`、`Dodge`/`K`、`PausePressed`/`Escape`），保持既有构造与默认行为完全向后兼容。
- **角色控制器与物理（`Packages/Jolt`）**：
  - `Arena.scene` 含平坦竞技场地面（`BoxCollider3D`）、20° 斜坡（`BoxCollider3D` 倾斜摆放）与立柱障碍物；
  - `ActionPlayerController`（`EntityBehavior`）消费 `PlayerInputSnapshot`（`WASD`/方向键移动、`Shift` 奔跑、`Space` 跳跃、`J` 轻击、`K` 闪避、`Escape` 暂停），驱动 `CharacterMotor3D` 在固定步长更新位移、斜坡贴地、跳跃与障碍碰撞，并在斜坡上通过 Jolt 向下射线探测左右脚落地高度供 `TwoBoneIK` 使用。
- **Code-First 动画管道（`Packages/Animation`）**：
  - `AnimStateMachine<ActionAnimState>` 声明 `Idle`、`Locomotion`、`Airborne`、`Land` 四个底座状态（`ValidateTopology()` 0 告警）；
  - `Locomotion` 状态使用 `BlendSpace1D` 混合 `Walk`（0.0）与 `Run`（1.0），同时在运行时为 `Walk`/`Run` 剪辑显式装配 `LeftFoot`/`RightFoot` `SyncMarker`（相位对齐）与对应步点 `AnimationEvent`（驱动脚步音效，不假设 `.glb` 导入自动生成事件）；
  - `J` 触发 `AttackLight.montage`（装配 `[0.12s, 0.35s]` `HitboxActive` `AnimNotifyState` 并在 `Begin` 回调中触发挥砍音效），`K` 触发 `Dodge.montage` 并立即打断攻击——验证 `HitboxActive.End` 必被补发、`activeHitboxes == 0` 且 `Inertializer.Request(0.15f)` 平滑吸收打断跳变；
  - 姿态求值经 `SkeletonPoseEvaluator.EvaluateComponentSpace` → 斜坡时调用 `TwoBoneIK.Solve` 贴合左右脚高度 → `ComputeSkinMatricesFromComponentSpace` 产出 `ReadOnlyMemory<Matrix4x4>`；
  - 向 `AnimDebugRegistry` 注册只读调试提供者（并在场景销毁/重载时通过引用校验安全注销），供 `anim.inspect` 与编辑器内嵌 `anim-graph.html` 实时可视化。

### D3. 单图 PBR + 蒙皮阴影 + RuntimeUI 渲染装配（`Packages/Rendering` + `Packages/RuntimeUI`）
- `ActionSliceRenderer` 实现 `IViewportPipeline`（通过 `ForwardPbrPipelines.Register` 分别注册 `ViewportPurpose.Preview` 与 `ViewportPurpose.Game`）：
  - 在 `ForwardPbrRenderer.CollectSkinnedDraws` 回调中零分配提交主角 `ForwardPbrSkinnedDraw`（使用 `Hero.mesh` + 当前帧 `CpuSkinMatrices` + `Hero.mat`），与场景静态 `MeshRenderer`（地面/斜坡/立柱 + PBR 贴图材质）合入同一 `frame.Graph` 的 Pass 1（主方向光阴影）与 Pass 2（前向 PBR）；
  - `Preview` 视口绑定 `SceneViewCamera3D` 轨道相机并兼容 `ViewportFrame.AnimationPreview`；
  - `Game` 视口绑定第三人称平滑跟随相机，并在同一 `frame.Graph` 末尾调用 `RuntimeUiGpuRenderer` 绘制 HUD（当前状态、速度、Montage 权重、体力、连击、IK 状态）与 `Escape` 暂停覆盖层，保证整帧单图提交（`extraSubmits == 0`）。
- 音频事件在 headless / 无音频输出设备环境下自动安全降级，同时在运行时遥测结构中累计 `footstepTriggers` / `attackSfxTriggers` / `dodgeSfxTriggers` 与 `activeHitboxes`，供 HUD 展示与端到端脚本断言。

### D4. 端到端全链路验收脚本（`Tools/check_action_vertical_slice.py`）
按顺序执行四个阶段且任一阶段失败即非零退出：
1. **资产与构建阶段**：运行 `Samples/ActionVerticalSlice3D/build.py` 与 `Tools/check_assets.py --project Samples/ActionVerticalSlice3D --verify-artifact-hashes`；
2. **编辑器集成阶段**：启动 `CascadedEditor.exe --project Samples/ActionVerticalSlice3D`（静默/后台模式），先抓拍编辑态 SceneView 确认静态+蒙皮 PBR 及地面阴影非空白；随后通过 `CLI-01` `Tools/cascaded.py` 执行 `scene.play` 启动试玩使 `EntityBehavior` 注册主角 `AnimDebugRegistry` 提供者，再执行 `anim.inspect`（验证 JSON 状态拓扑与合法 Mermaid `stateDiagram-v2`）与 `editor.panel.mode anim-graph`（验证内置面板切换至 `anim-graph.html` 且无外部浏览器拉起），结束后执行 `scene.stop`；
3. **裁剪发布阶段**：运行 `Tools/export_standalone.py --project Samples/ActionVerticalSlice3D --output <temp_dir> --backend all --config <config> --prune-assets --profile release --report-json <report>`，断言：
   - 未引用冗余资产（`UnusedProp.*`、`UnusedSfx.aud`）全部被裁剪；
   - 已引用闭包（`Arena.scene`、`*.mat`、`*.tex`、`*.montage`、`*.anim`、`*.skel`、`*.mesh`、`*.cue`、`*.aud`、`*.rml`、`*.rcss`）完整保留；
   - 导出目录包含 Vulkan 与 D3D12 双后端动态库与对应 ShaderLibrary，且零 `Scripting.Editor.dll`、零 WebView2、零 `AssetArtifacts.json`（`PKG-03` + `ASSET-06`）；
4. **双后端独立播放器实玩阶段（Vulkan & D3D12）**：
   - 分别在仓外导出目录以 `--headless` 与 `--no-activate --background-input` 启动 `CascadedPlayer.exe`；
   - 发送移动（斜坡方向）→ 攻击 → 闪避打断 → 暂停输入序列；
   - 通过遥测/读回截图断言：状态机依次经历 `Idle → Locomotion → AttackLight(Montage) → Dodge(打断且 activeHitboxes==0)`、角色坐标发生物理位移、HUD 文本更新、不同动作帧像素与阴影存在显著差异、Vulkan 与 D3D12 输出一致、全程零抢占前台焦点（`focus_stolen == 0`）、Debug Validation Layer 0 错误。

## Risks / Trade-offs

- **风险 1：程序化生成 `.glb` 骨骼/权重数据格式偏差导致 `GltfFormatParser` 拒绝或蒙皮畸变** → 缓解：在 `Samples/ActionVerticalSlice3D/build.py` 中严格遵循 glTF 2.0 规范（4 字节对齐 `BIN` chunk、归一化 `WEIGHTS_0`、合法 `inverseBindMatrices`），并直接走引擎真实的 `GltfFormatParser` + `ModelAssetCompiler` 与单元测试验证骨骼层级和 CPU/GPU 姿态一致性。
- **风险 2：headless / 无声卡环境 `Packages/Audio` 设备初始化失败** → 缓解：音频事件派发通过 `AudioRuntime` 既有无设备安全路径执行，无声卡时记录事件触发计数且不中断游戏循环。
- **风险 3：CI/本机长时间跑完所有阶段耗时偏长** → 缓解：`Tools/check_action_vertical_slice.py` 支持 `--backends vulkan,d3d12` 与 `--config RelWithDebInfo|Debug`，单轮双后端总耗时控制在 2–3 分钟内，且所有子进程强制有限超时。

## Verification Plan

1. 纯 CPU 单元测试（`Test/GameInputTests/`）：验证垂直切片状态机拓扑（`ValidateTopology()` 0 告警）、攻击被闪避打断必补发 `HitboxActive.End`、斜坡 `TwoBoneIK` 脚部贴地误差 `< 1e-3`；
2. 完整端到端脚本：`python -B Tools/check_action_vertical_slice.py --config RelWithDebInfo` 与 `--config Debug`（Vulkan & D3D12 双后端），并人工/多模态查看生成的关键态截图（编辑器 PBR+阴影、播放器 Idle/Move/Attack/Pause 画面）；
3. 全量既有回归护栏：`check_interface_encapsulation.py`、`check_forward_pbr.py`、`check_skeletal_animation.py`、`check_editor_launcher.py`、`check_standalone_player.py` 全部零回归。
