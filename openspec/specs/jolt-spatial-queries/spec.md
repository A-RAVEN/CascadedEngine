# jolt-spatial-queries Specification

## Purpose

在可选 `Packages/Jolt` 包中提供按对象层位掩码（`layerMask`）与单刚体忽略（`ignoreBodyId`）过滤的射线（`Raycast`/`RaycastAll`）、形状扫掠（`SweepSphere`/`SweepCapsule`/`SweepBox`）与重叠查询（`OverlapSphere`），并在 `JoltSceneWorld` 中自动将命中的刚体解析为场景实体 UUID。

## Requirements

### Requirement: 按层过滤的 Jolt 射线、形状扫掠与重叠查询

可选 `Packages/Jolt` 包 MUST 提供按对象层位掩码（`layerMask`）与可选忽略刚体（`ignoreBodyId`）过滤的射线检测（`Raycast` / `RaycastAll`）、形状扫掠（`SweepSphere` / `SweepCapsule` / `SweepBox`）与球体重叠查询（`OverlapSphere`），准确返回命中距离、世界命中点、单位化表面外法线与命中的刚体标识，并显式拒绝非法参数或已销毁世界。

#### Scenario: 射线最近命中、多命中排序与层掩码/忽略刚体过滤
- **WHEN** 在不同深度与不同对象层（如 Layer 0 静态地面、Layer 1 动态箱子、Layer 2 角色）摆放多个刚体，分别以全层掩码、单层掩码与指定 `ignoreBodyId` 发射射线
- **THEN** 全层 `Raycast` 返回最近刚体且 `RaycastAll` 按距离升序返回全部穿透刚体；单层掩码仅命中目标层刚体并跳过遮挡的其它层刚体；指定 `ignoreBodyId` 跳过该刚体命中其后目标；未命中返回无命中且法线与坐标全有限

#### Scenario: 胶囊体/球体/盒体扫掠命中斜坡与重叠查询
- **WHEN** 向水平地面、30° 倾斜斜坡与侧方墙体发射胶囊体/球体/盒体扫掠，或执行球体重叠查询
- **THEN** 扫掠返回精确的接触分数 `fraction ∈ [0, 1]`、世界命中点与与斜坡几何一致的单位外法线（法线与 `+Y` 夹角符合 30° 容差）；重叠查询仅返回处于球体内且匹配层掩码的刚体集合

### Requirement: 查询命中与场景实体 UUID 关联

`JoltSceneWorld` MUST 将全部空间查询命中的底层刚体自动解析为对应的场景实体 UUID（`EntityId`）；已移除或已销毁的刚体 MUST 不再被查询命中，已释放世界 MUST 拒绝查询。

#### Scenario: 场景查询返回实体 UUID 且移除后立即不可见
- **WHEN** 通过 `JoltSceneWorld` 实例化多个带不同 UUID 的场景实体并执行 `Raycast` / `SweepCapsule` / `OverlapSphere`，随后移除其中一个实体对应的刚体并再次查询
- **THEN** 命中结果的 `EntityId` 精确等于对应场景实体 UUID；移除刚体后同一查询不再命中该实体（穿透至后方实体或返回未命中）；`Dispose()` 后再次查询抛出 `ObjectDisposedException`
