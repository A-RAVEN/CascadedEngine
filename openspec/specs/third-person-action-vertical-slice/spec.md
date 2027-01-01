# third-person-action-vertical-slice Specification

## Purpose
定义独立 3D 第三人称动作垂直切片样板工程 `Samples/ActionVerticalSlice3D/`（串联 `Jolt`、`ANIM-03`、`RENDER-02`、`Audio`、`RuntimeUI`）及其端到端四阶段自动化验收 `Tools/check_action_vertical_slice.py`（`GAME-01`，2027-01-01 归档）。

## Requirements

### Requirement: 独立可玩 3D 第三人称动作垂直切片样板工程
仓库 MUST 提供独立于 `Samples/PhysicsSandbox3D` 的第三人称动作垂直切片样板 `Samples/ActionVerticalSlice3D/`，在单一工程内真实串联全部核心可选包并保持零 C++ 接口/绑定锁变更：
- **资产与导入**：提供标准编辑器目录结构（`Scripting/Game/Cascaded.Game.csproj` + `CAResources/Game/`）与一键构建脚本 `Samples/ActionVerticalSlice3D/build.py`，确定性生成并通过引擎真实导入管线（`ANIM-01` 与 `Packages/Audio`）产出骨骼角色 `.mesh`（含 24B `SkinStream`）、`.skel`、多剪辑 `.anim`（`Idle`/`Walk`/`Run`/`Jump`/`AttackLight`/`Dodge`）、带法线/UV/切线的静态竞技场/斜坡/立柱 `.mesh`（由 `.glb` 导入为 `CAMH` v2）、`PbrMaterial` `.mat`、纹理 `.tex`、`AnimMontage` `.montage`、音频 `.aud`/`.cue`、`RuntimeUI` `.rml`/`.rcss` 与 `Scenes/Arena.scene`（场景组件真实引用闭合资产及故意未被引用的冗余测试资产 `UnusedProp.*` / `UnusedSfx.aud`），并通过 `Tools/check_assets.py --verify-artifact-hashes`；
- **输入与物理（`Scripting.Managed` + `Packages/Jolt`）**：在 `GameInput`/`GameSession`/`PlayerInputSnapshot` 上以纯加法扩展动作按键路由（`Sprint`/`PrimaryAttack`/`Dodge`/`Pause`，零 C++ 绑定锁变更、保留旧构造兼容），第三人称角色控制器支持移动、奔跑、跳跃、斜坡贴地、障碍物碰撞与闪避位移，伴随第三人称跟随相机；
- **虚幻级动画管道（`Packages/Animation` `ANIM-03`）**：采用 Code-First `AnimStateMachine`（`ValidateTopology()` 零告警）、带 `SyncMarker` 与显式步点事件配置的 `BlendSpace1D`（Walk ↔ Run）、轻击与闪避 `AnimMontage` + `MontageSlot` + `AnimNotifyState`（攻击被闪避打断时 MUST 补发 `End` 且 `activeHitboxes == 0`）、`Inertializer` 平滑打断衰减、斜坡 `TwoBoneIK` 脚部贴地，并向 `AnimDebugRegistry` 注册只读调试提供者；
- **渲染、音频与 UI（`Packages/Rendering` `RENDER-02` + `Packages/Audio` + `Packages/RuntimeUI`）**：静态 PBR 场景与蒙皮 PBR 角色在同一 `frame.Graph` 内统一参与主方向光实时阴影与前向 PBR 着色，并在同图末尾合批叠加实时 HUD（显示状态名、速度、Montage 权重与暂停菜单）；动画事件与 `AnimNotifyState` 驱动脚步与挥砍/闪避 `.cue`/`.aud` 音效事件（无音频设备/headless 环境下安全降级）。

#### Scenario: 动作状态机、攻击闪避打断与斜坡 IK 在同一角色上协同工作
- **WHEN** 玩家角色在 `Arena.scene` 中从静止加速跑上 20° 斜坡，触发 `AttackLight` `AnimMontage`（进入 `HitboxActive` 区间）后立即触发 `Dodge` 打断
- **THEN** 状态机 MUST 依次正确迁移并触发脚步/挥砍/闪避事件；攻击被打断时 `HitboxActive.End` MUST 立即补发（`activeHitboxes == 0`）并由 `Inertializer` 平滑衔接无 NaN；斜坡行走时脚部 `TwoBoneIK` MUST 贴合斜坡高度；蒙皮角色与地面动态阴影 MUST 在 Vulkan 与 D3D12 双后端随动作同步更新

### Requirement: 编辑器联调、PKG-02/PKG-03 裁剪导出与双后端播放器端到端验收
仓库 MUST 提供端到端自动化验收脚本 `Tools/check_action_vertical_slice.py`，完整验证从编辑器到仓外独立发布包的全链路：
- 在 `CascadedEditor.exe` 打开 `Samples/ActionVerticalSlice3D` 时，SceneView MUST 渲染出可见 PBR 与阴影画面；经 `scene.play` 启动试玩使角色提供者注册后，`CLI-01` `anim.inspect` MUST 返回完整状态拓扑 JSON 与合法 Mermaid `stateDiagram-v2`，内置 CEF 面板 MUST 可切换至 `anim-graph.html` 且零外部浏览器进程拉起，完成后可正常 `scene.stop`；
- 使用 `Tools/export_standalone.py --backend all --config <config> --prune-assets --profile release` 导出至仓外目录时，未引用冗余资产（含 `UnusedProp.*`、`UnusedSfx.aud`）MUST 被剔除，全部已引用闭合资产链（`.scene → .mat/.tex/.montage → .anim/.skel/.mesh/.cue/.aud/.rml/.rcss` 及必要的 `publish.alwaysInclude` 资源）MUST 完整保留，导出包 MUST 同时携带 Vulkan 与 D3D12 双后端并通过 `PKG-03` 三通道纯度守卫（零编辑器程序集、零 WebView2、零 `AssetArtifacts.json`）；
- 在 Vulkan 与 D3D12 双后端以 `--headless` 及 `--no-activate --background-input` 运行仓外导出的 `CascadedPlayer.exe` 并注入移动/攻击/闪避/暂停输入时，MUST 产生可观测的角色物理位移、动画状态切换、蒙皮+阴影像素变化与 HUD 响应，全程零抢占前台焦点（`focus_stolen == 0`）且 Debug 验证层零错误。

#### Scenario: 仓外裁剪导出与双后端后台实玩闭环
- **WHEN** 执行 `python -B Tools/check_action_vertical_slice.py` 完成构建、编辑器联调、仓外裁剪导出及 Vulkan/D3D12 独立播放器后台输入验证
- **THEN** 脚本 MUST 全部通过并返回退出码 `0`；裁剪报告 MUST 显示冗余测试资产被移除且活跃资产完整保留；双后端播放器实玩截图与遥测 MUST 验证位移、攻击/闪避状态转换与画面变化，且零焦点抢占、零验证层报错
