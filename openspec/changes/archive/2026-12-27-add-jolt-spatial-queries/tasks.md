## 1. Jolt 原生空间查询 C ABI

- [x] 1.1 [P] [US1] 核实 `Packages/Jolt/{World.h,Native.cpp}` 现状，记录改前缺少按层过滤射线、形状扫掠与重叠查询接口的红态基线。
- [x] 1.2 [US1] 在 `Packages/Jolt/{World.h,Native.cpp}` 实现 `LayerMaskFilter`、`IgnoreSingleBodyFilter` 与 `Raycast`、`RaycastAll`、`SweepSphere`、`SweepCapsule`、`SweepBox`、`OverlapSphere` 原生 C ABI（校验非有限输入与非法尺寸）。

## 2. 托管查询 API 与场景实体 UUID 关联

- [x] 2.1 [US1] [US2] 在 `Packages/Jolt/JoltRuntime.cs` 与 `JoltSceneWorld.cs` 暴露 `JoltQueryHit`、`JoltOverlapHit` 与对应查询方法，自动解析 `BodyId → EntityId` 并做好参数校验、线程锁保护与释放后拒绝。

## 3. 验证、文档同步与编译验证

- [x] 3.1 [US1] [US2] 在 `Test/Jolt/` 补充 C++ 与托管验收用例：最近/多命中排序、对象层掩码过滤、忽略自身刚体、30° 斜坡胶囊/球/盒扫掠法线校验、重叠查询、移除刚体后穿透、实体 UUID 关联与已释放/非法参数拒绝；运行 `Tools/check_interface_encapsulation.py` 与 `Tools/run_gpu_regression.py`。
- [x] 3.2 [US1] [US2] 同步更新 `openspec/specs/jolt-spatial-queries/spec.md`、`docs/testing.md` 与 `docs/ROADMAP.md` 并留存轻量化验收证据。
- [x] 3.3 [US1] [US2] 编译验证与修复：重建 `out/jolt`（`CascadedJoltNative` + `JoltWorkerTests`）并运行 `build.bat --offline-fetch --with-tracy --render-fixtures` 直到 `BUILD SUCCESSFUL`。
