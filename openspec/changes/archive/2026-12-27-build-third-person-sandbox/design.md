# Design: Build Project-Side Third-Person 3D Physics Sandbox (`3D-14`)

## Context

- `3D-01`–`3D-07` 与 `3D-10`–`3D-13` 已将 3D 变换、自由相机、层级求解、射线拾取、三轴 Gizmo 以及 Jolt 刚体/查询/角色控制器全部封装在可选包 `Packages/Math3D` 与 `Packages/Jolt` 中。
- 引擎设计原则明确要求：**3D 绘制、光照着色器、第三人称相机、物理世界编排与示例关卡属于项目侧资产与代码，而非引擎核心设施**；不涉足 3D 的 2D 项目和默认引擎构建都不应被迫编译 Jolt 或携带 3D 沙盒代码。

## Decisions

### D1. 项目侧完全自持：构建、着色器、网格与元数据
- `Samples/PhysicsSandbox3D/` 独立维护：
  - `EditorProject.json`：声明 `{ "defaultScene": "Scenes/Sandbox.scene", "gameAssembly": "bin/GameScripts.dll" }`，使通用编辑器启动器（`3D-15`）无需硬编码即可打开本项目。
  - `build.py`（项目侧构建脚本）：检查主引擎构建的 `Scripting.Managed.dll`，离线配置/构建 `Packages/Jolt`（复用本地 `_deps/joltphysics-src`）产出 `CascadedJoltNative.dll`，随后构建 `Samples/PhysicsSandbox3D/Scripting/Game/Cascaded.Game.csproj` 到 `Samples/PhysicsSandbox3D/bin/` 并复制 `CascadedJoltNative.dll`。**引擎默认 `build.bat` 与 `build.py --render-fixtures` 不依赖、不强制触发本脚本。**
  - 程序化带法线 3D 几何（单位立方体、球体、胶囊体）与 `SandboxLit.slang`（单方向太阳光 + 半球环境光 Lambert 着色）全部留在 `Samples/PhysicsSandbox3D/CAResources/` 内，按实体的 `BoxCollider3D` / `SphereCollider3D` / `CapsuleCollider3D` / `CharacterMotor3D` 尺寸生成 1:1 匹配碰撞体的视觉网格（亦兼容导入 `.mesh`）。

### D2. 项目侧第三人称跟随相机（`ThirdPersonCamera3D`）
- 位于 `Samples/PhysicsSandbox3D/CAResources/Game/ThirdPersonCamera3D.cs`，纯项目 C# 实现：
  - 目标锚点：`playerPosition + (0, 0.9f, 0)`；默认后上方偏移 `(0, 3.2f, 6.5f)`（沿 `Space3D` 坐标系，玩家朝向 `-Z` 前进时相机位于 `+Z` 后上方俯瞰）。
  - 使用 `JoltSceneWorld.SweepSphere`（仅检测 `PhysicsLayers.Static` 静态场景层）防止相机穿进斜坡或地面下方，若检测到遮挡则平滑前拉到安全距离。
  - 在 `ViewportPurpose.Game` 渲染时由项目渲染管线读取当前试玩会话的第三人称相机矩阵；编辑态 `ViewportPurpose.Preview` 则继续使用 `SceneViewCamera3D` 自由漫游。

### D3. 试玩生命周期与原生 Jolt 集成
- `SandboxProject` 实现 `IGameScript`、`IProjectRendering`、`IProjectSceneComponents`：
  - `RegisterSceneComponents` 登记 `JoltSceneComponents`（4 种碰撞/刚体 + `CharacterMotor3D`）与 `TransformParent`。
  - `OnUpdate(GameUpdateContext update)`：
    - 检测到新的 `update.Play` 时，初始化 `JoltRuntime`（复用原生 `NativeWorkers` 引擎线程池），在当前试玩副本 `Scene` 上创建 `JoltSceneWorld` 并为带 `CharacterMotor3D` 的实体挂载 `CharacterController3D`，向 `update.Play.OnFinish(...)` 注册释放回调（`Dispose` `JoltSceneWorld` 与本次会话状态）。
    - 每帧先锁存 `update.Input` 到 `CharacterController3D`，再通过 `joltScene.Step(update.Simulation, update.DeltaSeconds, beforePhysicsStep: ...)` 推进固定步长角色与刚体模拟，并更新第三人称跟随相机位姿。
    - 仅更新试玩副本的实体 Transform；退出试玩后源编辑文档保持 100% 原始位姿。

### D4. 双后端端到端自动化验收
在 `Test/GPUBackendTester` 新增独立可选用例 `TestPhysicsSandbox3D`（需项目产物已由 `Samples/PhysicsSandbox3D/build.py` 就绪；缺少时给出清晰指向该命令的错误提示，不阻塞默认 `quiet` 回归）：
1. 加载 `Samples/PhysicsSandbox3D/CAResources/Scenes/Sandbox.scene`，渲染预览帧并验证多区域真实光照像素（天空背景、地面、斜坡/箱子与角色不同色值）。
2. 启动试玩会话，注入 `W`/`D`/`Space` 输入并步进固定步长帧：验证角色从出生点稳定落地、移动、攀爬 30° 斜坡、跳跃并推动动态箱子产生显著位移，且第三人称游戏画面像素随角色移动发生真实变化。
3. 停止试玩后校验源编辑场景文档零变更；再次开启试玩并运行相同输入序列，验证两轮结果确定性一致且所有 Jolt 世界与资源正确回收无泄漏。

## Risks / Trade-offs
- **项目侧构建独立性**：`Samples/PhysicsSandbox3D/build.py` 通过参数 `--build-dir`（默认 `out/build/x64-relWithDebugInfo`）读取已编好的 `Scripting.Managed.dll` 与离线 `joltphysics-src`，构建产物落在 `out/samples/PhysicsSandbox3D/`（或经 `.gitignore` 忽略的输出目录），避免编译产物污染仓库 `git status`。
- **C# 热重载与原生 DLL 锁**：`JoltRuntime` 遵循既有的可回收程序集与原生资源清理规则，确保 `OnShutdown` / `Play.OnFinish` 后无句柄或文件锁残留。
