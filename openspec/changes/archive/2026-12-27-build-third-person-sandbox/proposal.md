# Change: Build Project-Side Third-Person 3D Physics Sandbox (`3D-14`)

## Why

目前 `3D-01`–`3D-07`（可选 `Packages/Math3D` 的 3D 数学、自由相机、层级变换、网格拾取与三轴 Gizmo）以及 `3D-10`–`3D-13`（固定步长时钟、可选 `Packages/Jolt` 场景刚体、空间查询与 3D 角色控制器）均已具备，但物理与角色控制仍停留在无网格渲染的 `Test/Jolt/Fixture` 测试夹具里，还没有一个位于**项目侧**、能直观在编辑器里打开、摆放编辑并一键试玩的 3D 物理沙盒示例工程。本 change 完全在项目侧新增独立示例工程 `Samples/PhysicsSandbox3D`，由项目自身按需组合 `Packages/Math3D` 与 `Packages/Jolt` 及自有 3D 着色管线，不向引擎核心或默认构建引入任何 3D 绘制或物理负担，使未来的 2D 项目与空工程保持零耦合。

## What Changes

1. **新增完全项目侧的独立示例工程 `Samples/PhysicsSandbox3D/`**（零修改引擎核心，零污染 `Scripting.Managed`、`Samples/Empty`、`Samples/TwoPass2D` 与 `Samples/Mesh3D`）：
   - `Samples/PhysicsSandbox3D/EditorProject.json`：声明本项目元数据（如默认初始场景 `Scenes/Sandbox.scene` 与项目编译输出相对路径），供通用编辑器启动器按项目自描述打开，引擎侧无需硬编码任何 3D 场景路径。
   - `Samples/PhysicsSandbox3D/Scripting/Game/Cascaded.Game.csproj`：由项目自身按需引用 `Cascaded.Math3D`、`Cascaded.Jolt` 与 `Cascaded.AssetGenerator`（并在项目输出目录随带 `CascadedJoltNative.dll`）。
   - `Samples/PhysicsSandbox3D/CAResources/Shaders/SandboxLit.slang` + 配套参数生成：全部留在项目侧的轻量法线+方向光/半球环境光 3D 着色器（兼容 Vulkan 与 D3D12 双后端，不进引擎核心着色器库）。
   - `Samples/PhysicsSandbox3D/CAResources/Scenes/Sandbox.scene`：预置可玩关卡场景，包含：
     - 宽阔静态地面（`physics.box_collider`）
     - 30° 可通行斜坡与 65° 超限陡坡（`physics.box_collider` + 旋转变换）
     - 多个可推动动态箱子（`physics.box_collider` + `physics.rigidbody`）与球体/胶囊体道具
     - 玩家出生实体（`physics.character` + 角色胶囊可视化网格）
     - 带父子层级的场景参照物（`transform.parent`）
2. **项目侧编辑预览与第三人称试玩闭环（`Samples/PhysicsSandbox3D/CAResources/Game/`）**：
   - 项目注册 `JoltSceneComponents` 与 `TransformParent`，Inspector 自动支持编辑碰撞体、刚体和角色参数并保存重开。
   - 预览视口（`ViewportPurpose.Preview`）：项目管线组合 `SceneViewCamera3D`、`RayPicking3D` 与 `TransformGizmo3D`（`3D-07`）绘制立体光照场景与选中 Gizmo。
   - 游戏试玩视口（`ViewportPurpose.Game`）：每次进入试玩（`update.Play`）在试玩副本上创建 `JoltSceneWorld` 并绑定 `CharacterController3D`，将 `JoltSceneWorld.Dispose()` 注册到 `update.Play.OnFinish(...)`；按 `update.Simulation`（`FixedStepClock`）固定步长消费 `update.Input`（`W/S/A/D/Space`）驱动角色跑跳、爬 30° 斜坡、挡 65° 陡坡并推动态箱，同时由项目侧 `ThirdPersonCamera3D`（带静态层 `SweepSphere` 防穿插）跟随角色；停止试玩后编辑文档零污染，再次试玩从完全一致的初始状态开始。
3. **项目侧独立构建与双后端端到端验收**：
   - 提供**项目侧可选构建脚本** `Samples/PhysicsSandbox3D/build.py`（自动离线构建 `Packages/Jolt` 产物并编译 `Samples/PhysicsSandbox3D` 到其自身产物目录，随带 `CascadedJoltNative.dll`）；引擎默认构建（`build.bat` / `build.py --render-fixtures`）**不强制编译 Jolt 或 `PhysicsSandbox3D`**，保持纯引擎与 2D 项目的轻量化。
   - 在 `Test/GPUBackendTester` 新增可选双后端端到端验收入口 `TestPhysicsSandbox3D`（通过 `CASCADED_EDITOR_PROJECT_ROOT` / 项目产物路径驱动），在 Vulkan 与 D3D12 上验证立体渲染像素、角色移动/爬坡/跳跃/推箱、第三人称相机跟随、停玩复原与重复试玩一致性。

## Impact

- Affected specs: 新增 `third-person-physics-sandbox` 主规范。
- Affected code: 新增 `Samples/PhysicsSandbox3D/` 全套项目侧代码、构建脚本与配置；新增 `Test/GPUBackendTester/` 中可选的 `TestPhysicsSandbox3D` 验收用例；`docs/testing.md` 与 `docs/ROADMAP.md`。
- Interface encapsulation: **100% 下放至项目侧与可选包**；引擎默认构建、`Scripting.Managed`、`Samples/Empty` 及 `Samples/TwoPass2D` 保持零 Jolt、零 3D 光照着色器、零物理沙盒耦合。
