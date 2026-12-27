## Context

`3D-11` 已在 `Packages/Jolt` 中建立 16 个对象层（`0..15`）、多形状刚体与 `BodyId ↔ EntityId` 映射。角色控制器（`3D-13`）与玩法逻辑需要可靠的射线、球体/胶囊体/盒体扫掠以及重叠查询，且必须支持对象层位掩码与忽略自身刚体，并把命中结果准确映射回场景对象 UUID。

## Goals / Non-Goals

**Goals:**
- 在 `Packages/Jolt` 原生 C ABI 实现基于 Jolt `NarrowPhaseQuery` 的 `Raycast`、`RaycastAll`、`SweepSphere`、`SweepCapsule`、`SweepBox`、`OverlapSphere`，均支持 16 位对象层掩码（`layerMask`）与单刚体忽略（`ignoreBodyId`）。
- 在托管层 `JoltWorld` 与 `JoltSceneWorld` 提供强类型查询结果，自动关联场景实体 UUID，并拒绝非法参数与已释放世界。
- 全面验证层掩码过滤、忽略自身刚体、前后遮挡最近命中、斜坡法线精度、多命中排序与刚体销毁后不再命中。

**Non-Goals:**
- 不向 `Scripting.Managed` 暴露任何 Jolt 查询类型。
- 不实现任意凸包扫掠或自定义 C# 回调式过滤器（避免托管/原生高频往返开销，统一用纯数据位掩码与忽略 ID）。

## Decisions

1. **纯数据过滤契约（`layerMask` + `ignoreBodyId`）**：
   - 原生侧实现轻量 `LayerMaskFilter : JPH::ObjectLayerFilter`（判断 `layer < 16 && (mask & (1u << layer)) != 0`）与 `IgnoreSingleBodyFilter : JPH::BodyFilter`（跳过 `bodyId == ignoreBodyId`），零堆分配、零跨托管回调开销。
   - 宽相过滤使用 `DefaultBroadPhaseLayerFilter` 兼容全部有效对象层，再由 `LayerMaskFilter` 精确按对象层位掩码裁剪。
2. **统一命中结构与法线约定**：
   - 原生 C ABI 定义纯 POD `QueryHit`：`uint32_t bodyId; uint32_t objectLayer; float fraction; float distance; float point[3]; float normal[3];`；
   - `Raycast` 使用 `JPH::RRayCast` + `ClosestHitCollisionCollector` / `AllHitCollisionCollector`，并经 `BodyLockRead` 读取 `GetWorldSpaceSurfaceNormal`（单位化外法线，与 `3D-01` 右手 Y 向上坐标一致）；
   - `Sweep*` 使用 `JPH::RShapeCast::sFromWorldTransform` + `JPH::ShapeCastSettings`（开启 `mReturnDeepestPoint = false` / `mBackFaceModeTriangles = EBackFaceMode::IgnoreBackFaces`），返回 `fraction ∈ [0, 1]`、世界命中点 `mContactPointOn2` 及单位化表面外法线 `-mPenetrationAxis.Normalized()`（若长度退化回退 `-direction.Normalized()`）；
   - `OverlapSphere` 使用 `CollideShape` 收集重叠刚体 ID 与对象层，支持调用方给定缓冲区容量并返回实际写入数（多命中/重叠按确定性距离或 ID 排序）。
3. **场景实体关联（`JoltSceneWorld`）**：
   - `JoltSceneWorld` 将每个 `QueryHit.BodyId` 通过内部 `bodyToEntity` 查表补全 `EntityId`（`string`），若某刚体已销毁或未绑定实体则返回 `EntityId = null`。
   - 所有查询在 `runtime.Gate` 锁保护下执行（与 `Step`/`Dispose` 互斥），彻底避免与步进或关闭竞态。

## Risks / Trade-offs

- **初始即重叠的扫掠（`fraction == 0`）**：Jolt `ShapeCast` 初始穿透时 `mPenetrationAxis` 指向脱出方向，取反并单位化可稳定得到推离法线；单测明确覆盖初始接触与远距命中两种情形。
- **动态物体移动后宽相滞后**：`AddBody` 与 `SetBodyPose` 经 Jolt `BodyInterface` 立即更新宽相，调用方可在刚创建或刚步进后直接查询并命中最新位姿。
