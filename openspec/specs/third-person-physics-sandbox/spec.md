# third-person-physics-sandbox Specification

## Purpose

完全在项目侧提供独立示例工程 `Samples/PhysicsSandbox3D` 及其独立构建脚本 `Samples/PhysicsSandbox3D/build.py`，按需组合 `Packages/Math3D`、`Packages/Jolt` 与项目自有法线光照着色器，预置可编辑可试玩的 3D 物理关卡 `Scenes/Sandbox.scene` 与项目侧第三人称跟随相机，同时保持引擎默认构建、`Scripting.Managed`、`Samples/Empty` 及 2D 示例 `Samples/TwoPass2D` 零物理/3D 耦合。

## Requirements

### Requirement: 完全项目侧的第三人称 3D 物理沙盒工程与独立构建

仓库 MUST 在项目侧提供独立的 `Samples/PhysicsSandbox3D` 示例工程及其可选独立构建脚本，由项目自身按需组合 `Packages/Math3D`、`Packages/Jolt` 与项目自有双后端 3D 法线光照着色器，并通过 `EditorProject.json` 声明默认场景 `Scenes/Sandbox.scene`（含地面、30° 可通行斜坡、65° 陡坡、可推动态箱子与玩家出生点）；引擎默认构建、`Scripting.Managed`、`Samples/Empty` 与 2D 示例 `Samples/TwoPass2D` MUST 保持零 Jolt、零 3D 沙盒依赖。

#### Scenario: 独立构建、编辑器预览与保存重开（且零污染 2D/空工程）
- **WHEN** 运行项目侧构建脚本构建 `Samples/PhysicsSandbox3D`，并在编辑器中打开 `Scenes/Sandbox.scene` 浏览、点选、经 Gizmo 或 Inspector 修改动态箱子位置与物理参数后保存并重开，同时检查 `Samples/Empty`、`Samples/TwoPass2D` 与引擎默认构建产物
- **THEN** SceneView 在 Vulkan 与 D3D12 下均渲染出清晰的立体光照场景几何与选中 Gizmo；修改后的位置与物理参数重开后一致；引擎默认构建、`Samples/Empty` 与 `Samples/TwoPass2D` 均不依赖且不包含 Jolt 或 `PhysicsSandbox3D` 产物

### Requirement: 试玩物理模拟、第三人称跟随相机与状态隔离

进入试玩后，`Samples/PhysicsSandbox3D` MUST 在试玩场景副本上通过 `FixedStepClock`、`JoltSceneWorld` 与 `CharacterController3D` 运行确定性物理模拟与五动作角色控制（`W/S/A/D/Space`），并由项目侧带静态遮挡避让的第三人称相机跟随角色；停止试玩后编辑文档 MUST 保持未修改状态，再次试玩从完全一致的初始状态启动并无资源泄漏。

#### Scenario: 双后端端到端试玩、推箱、相机跟随与重复试玩一致性
- **WHEN** 在 Vulkan 与 D3D12 上启动 `Sandbox.scene` 试玩并输入移动、爬坡、跳跃与推箱指令，随后停止试玩并再次以相同指令开启第二轮试玩
- **THEN** 角色正常落地、沿 30° 斜坡移动、跳跃并推动动态箱子产生明显位移；游戏视口第三人称画面随角色移动更新；停止试玩后源编辑文档实体位姿零变更；两轮试玩的最终角色与箱子位姿一致，且退出时 Jolt 世界全部释放无崩溃或泄漏
