# 3D-01 `verify-3d-math-conventions` 验收记录

- 日期：2026-12-27
- 环境：Windows x64 / .NET 8 / NVIDIA GeForce RTX 4070 Laptop GPU（Vulkan & D3D12）

## 1. 空间约定与上传边界核对

- **坐标系与单位**：右手系，`+X` 右、`+Y` 上、相机局部朝向 `-Z`，1 单位 = 1 米。
- **行向量与 TRS 顺序**：`System.Numerics.Matrix4x4` 行向量约定，`Model = CreateScale(s) * Rx(rx) * Ry(ry) * Rz(rz) * T(p)`（弧度）；`EulerXyzToQuaternion` 采用 `Normalize(qz * qy * qx)` 与行向量乘积严格一致；`QuaternionToEulerXyz` 以 `double` + `Math.Sqrt(m11^2 + m12^2)` 提取角度避免奇异角邻域灾难性抵消（实测在初版单精度 `1 - 1e-6` 阈值下 `ry = π/2 - 1e-4` 捕获到 `1.0000896e-4 > 1e-4` 红态，改 `double` 阈值 `cosY <= 1e-6` 后误差收敛至 `< 1e-5`）。
- **相机与上传转置**：`CameraProjection3D.CreateViewMatrix` 仅对刚体位姿求逆（严格排除缩放）；投影 `CreatePerspectiveFieldOfView` 将 `-near → 0`、`-far → 1`；Slang 着色器使用列向量 `mul(M, float4(v, 1))`，CPU 行向量矩阵在生成上传边界 `SceneColor.g.cs` / `SceneColorV2.g.cs` 各 `Transpose` 一次；Vulkan 与 D3D12 统一 NDC `+Y` 向上。

## 2. 交付清单

- 新增零外部依赖可选包 `Packages/Math3D/Cascaded.Math3D.csproj` + `Space3D.cs`（`RigidPose3D`、`Space3D`、`CameraProjection3D`）。
- 新增独立纯 CPU 测试 `Test/Math3DTests/`（零 Jolt/GPU 依赖，含 `--negative` 错序反例）。
- `Samples/Mesh3D/CAResources/Game/SceneView.cs` 与 `Test/Fixtures/MeshRenderGame/MatrixChecks.cs` 接入 `Packages/Math3D` 并验证非方形视口 NDC X 与相机缩放隔离。
- `Test/Jolt/Fixture/CAResources/Game.cs` 接入真实 Jolt 翻滚刚体 `JoltPose` 双向转换与 `q/-q` 写回保留缩放验证。

## 3. 验收结果

- `dotnet run --project Test/Math3DTests/Math3DTests.csproj`：`composite_trs=PASS`、`euler_quat_pose_roundtrip=PASS`、`camera_projection_and_isolation=PASS`、`cpu_independent_no_jolt=PASS`。
- `dotnet run --project Test/Math3DTests/Math3DTests.csproj -- --negative`：`negative_wrong_order_detected=PASS`。
- `dotnet build Samples/Mesh3D/Scripting/Game/Cascaded.Game.csproj -p:MeshEcs=true`：`EXIT=0`。
- `Test/Jolt/Fixture` + `Test/Jolt/Managed/NativeModuleTests.csproj`：真实翻滚刚体 `tumbler` 往返误差 `<= 1e-4`、`PASS startup, repeat play, compiled candidate rollback/retry, collected=3`。
- `.\build.bat --no-configure --offline-fetch --with-tracy --render-fixtures`：`BUILD SUCCESSFUL`。
- `python -B Tools/run_gpu_regression.py`：`quiet/vulkan: pass (16 tests)`、`quiet/d3d12: pass (16 tests)`。
- `out/build/x64-relWithDebugInfo/bin/GPUBackendTester.exe` 双后端：`TestCSharpScene`、`TestReferencedSceneMeshes`、`TestProjectRenderPipelines` 均 `EXIT=0`。
- `python -B -O Tools/check_interface_encapsulation.py --build-dir out/build/x64-relWithDebugInfo`：`PASS: 0 interface encapsulation violations`。
