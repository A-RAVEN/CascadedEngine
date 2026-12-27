# `add-jolt-spatial-queries`（3D-12）验收记录

## 交付内容

1. **Jolt 原生空间查询 C ABI（`Packages/Jolt/{World.h,Native.cpp}`）**
   - 实现零堆分配 `LayerMaskFilter`（16 位对象层掩码）与 `IgnoreSingleBodyFilter`（跳过指定刚体），以及 `Raycast`、`RaycastAll`（按距离升序）、`SweepSphere`、`SweepCapsule`、`SweepBox`（依据 Jolt `CollideShapeResult` 使用 `-mPenetrationAxis.Normalized()` 输出世界外法线）与 `OverlapSphere`（按刚体 ID 去重并确定性排序）。
2. **托管强类型查询与实体 UUID 关联（`Packages/Jolt/{JoltRuntime.cs,JoltSceneWorld.cs}`）**
   - 在 `JoltWorld` 暴露 `JoltQueryHit`/`JoltOverlapHit` 与 6 项查询接口（全程受 `runtime.Gate` 保护并校验有限性/非零方向/正尺寸）；在 `JoltSceneWorld` 暴露 `SceneQueryHit`/`SceneOverlapHit` 自动将 `BodyId` 解析为对应场景实体 UUID，并在 `Dispose()` 后抛 `ObjectDisposedException`。

## 验证结果

- **原生构建与 worker 确定性回归**：`out/jolt/build.bat` 编译成功；`JoltWorkerTests.exe` → `max position error 0.0000000`、`PASS`。
- **托管空间查询与卸载回归（`Test/Jolt/Managed/NativeModuleTests`）**：
  - `Verify3D12SpatialQueries` 全项通过：3 层叠放刚体的 `Raycast`/`RaycastAll` 升序排列、单层掩码穿透近处他层、指定 `ignoreBodyId` 跳过自身、空向未命中、30° 倾斜斜坡上 `SweepCapsule`/`SweepSphere`/`SweepBox` 命中实体 UUID 与外法线夹角验证、`OverlapSphere` 层过滤、`RemoveEntityBody` 后立即穿透、非法零方向拒绝及释放后拒绝；`PASS startup, repeat play, compiled candidate rollback/retry, collected=3`。
- **工程构建、封装门禁与双后端 GPU 回归**：
  - `.\build.bat --no-configure --offline-fetch --with-tracy --render-fixtures`：**BUILD SUCCESSFUL**；`check_interface_encapsulation.py`：**0 violations**；`run_gpu_regression.py`：Vulkan 16/16 + D3D12 16/16 **PASS**。
