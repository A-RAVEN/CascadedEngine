# Tasks: Build Project-Side Third-Person 3D Physics Sandbox (`3D-14`)

## 1. 复核与项目侧独立构建
- [x] 1.1 创建项目侧独立构建脚本 `Samples/PhysicsSandbox3D/build.py`（离线构建 `Packages/Jolt` 与项目 `Cascaded.Game.csproj` 到隔离输出目录并随带 `CascadedJoltNative.dll`，不修改引擎默认构建链对 Jolt 的零依赖边界）以及 `Samples/PhysicsSandbox3D/EditorProject.json`。

## 2. 项目侧沙盒工程、法线光照着色器与预置关卡
- [x] 2.1 创建 `Samples/PhysicsSandbox3D/Scripting/Game/Cascaded.Game.csproj`（`SandboxRenderer.cs` 直接经 `CreateShaderStruct` 绑定 `sceneParams`，不需额外 `ShaderProject.json`）、`CAResources/Shaders/SandboxLit.slang` 与预置关卡 `CAResources/Scenes/Sandbox.scene`（地面、30° 斜坡、65° 陡坡、多个动态箱子、玩家出生点及层级参照物）。
- [x] 2.2 实现 `Samples/PhysicsSandbox3D/CAResources/Game/`：程序化法线网格与项目渲染管线（接入 `SceneViewCamera3D`、`RayPicking3D`、`TransformGizmo3D` 与双后端深度/光照渲染）。
- [x] 2.3 实现项目侧试玩控制与 `ThirdPersonCamera3D`：`JoltSceneWorld` + `FixedStepClock` + `CharacterController3D` 生命周期绑定（`PlayLifetime.TryRegister` 清理）及带静态层防穿插的第三人称跟随相机。

## 3. 双后端端到端验收与文档同步
- [x] 3.1 在 `Test/GPUBackendTester` 新增可选验收用例 `TestPhysicsSandbox3D`，先跑红态基线确认缺陷可检出，再在 Vulkan 与 D3D12 上完成端到端像素、角色移动/爬坡/跳跃/推箱、试玩隔离与重复试玩一致性验证。
- [x] 3.2 运行引擎默认 RelWithDebInfo `--render-fixtures` 与 Debug 构建（确认零 Jolt 耦合）、`Samples/PhysicsSandbox3D/build.py`、`CoreTests`、`GameInputTests`、`Math3DTests`、`JoltWorkerTests`、`NativeModuleTests`、`check_interface_encapsulation.py`、`Samples/Empty` & `Samples/TwoPass2D` 零 Jolt/Math3D 核查及 `run_gpu_regression.py`；写入 `evidence/verification.md` 并同步 `docs/testing.md` 与 `docs/ROADMAP.md`。
