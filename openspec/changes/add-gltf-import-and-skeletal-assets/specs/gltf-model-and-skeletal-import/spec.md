# gltf-model-and-skeletal-import Specification

## Purpose
定义前后端分离的 `IModelFormatParser → ImportedSceneIR → ModelAssetCompiler` 模型/动画导入架构、轻量零依赖 glTF 2.0 / `.glb` 前端、`1:N` 子资产 `.meta`/`AssetArtifacts.json` 契约、折叠展开式资产浏览器与 `.mesh(skin/RT-ready)`/`.skel`/`.anim` 确定性运行时产物规范。

## ADDED Requirements

### Requirement: 前后端分离的模型与动画导入管线

引擎模型与动画导入系统 MUST 采用 `IModelFormatParser（源格式前端） → ImportedSceneIR（统一中间表示） → ModelAssetCompiler（全格式统一编译后端）` 三层解耦架构：
- 每个源格式扩展名 MUST 由唯一的 `IModelFormatParser` 认领（如 `.obj` → `ObjFormatParser`、`.gltf`/`.glb` → `GltfFormatParser`），前端 MUST NOT 直接写出引擎运行时资产文件、读写 `.meta` 或操作 `AssetArtifacts.json`；
- `ModelAssetCompiler` MUST 作为唯一输出编译后端，消费 `ImportedSceneIR` 与源 `.meta` 中的通用 `ModelImportSettings`，统一完成坐标系/缩放转换、4 骨骼权重截断归一化、骨骼拓扑排序与环检测、外部 `targetSkeletonGuid` 关节名重映射、子资产稳定 GUID 分配与确定性落盘；
- 同一 `.gltf`/`.glb` 格式 MUST 同时支持纯静态模型（产出零蒙皮字节的静态 `.mesh`，与 `.obj` 产出同构且不依赖 `Packages/Animation`）、骨骼蒙皮模型（受管二进制 `.mesh(skin)` + `.skel` + 可选 `.anim`/`.tex`，严守 `ASSET-06` 禁令不将 `.scene`/`.mat` 写入 `AssetArtifacts.json`）及纯动画包（仅产出绑定目标骨架的 `.anim`）；`CascadedPlayer` 运行时 MUST 保持零 glTF 解析依赖。

#### Scenario: 同套后端无重复输出地处理静态 OBJ、静态 glTF、骨骼 glTF 与纯动作 glTF
- **WHEN** 同一工程分别导入 `Crate.obj`、`Crate.glb`（纯静态）、`Hero.glb`（带骨骼、蒙皮与 `Idle`/`Run` 两条动画）及 `Hero_Walk.glb`（配置 `importMeshes=false, importSkeleton=false, targetSkeletonGuid=<Hero.skel>`）
- **THEN** 四个源均经 `IModelFormatParser → ImportedSceneIR → ModelAssetCompiler` 统一产出标准运行时资产：`Crate.obj` 与 `Crate.glb` 均产出零蒙皮字节静态 `.mesh`；`Hero.glb` 产出蒙皮 `.mesh`（含分离位置流与 Submesh 标志）、拓扑序 `.skel`、`Idle`/`Run` `.anim`（且 `AssetArtifacts.json` 不含任何 `.scene`/`.mat` 违规条目）；`Hero_Walk.glb` 仅产出绑定到 `Hero.skel` 拓扑索引的 `Walk.anim` 且不生成重复骨架或网格

### Requirement: 1:N 子资产清单、稳定 GUID 与 I2 精准差集清理

`ASSET-06` `AssetArtifacts.json` 与源 `.meta` MUST 向后兼容地支持 `1:N` 多产物源：
- 单产物源（`.png`/`.obj`）的 `subAssetKey` 为空（`""`），保持既有路径、哈希与清单语义 100% 兼容；
- 多产物容器源 MUST 以 `(sourcePath, subAssetKey)` 作为逻辑唯一键，在源 `.meta` 中持久化稳定的 `subAssets` GUID 映射与 `importSettings`，并将外部文件依赖（如 `.gltf` 引用的 `.bin`/贴图）与 `targetSkeletonGuid` 依赖哈希共同纳入增量缓存失效判断；在 `AssetArtifacts.json` 中为每条受管二进制子产物（`.mesh`/`.skel`/`.anim`/`.tex`）登记唯一 `productPath` 与 `assetGuid`，C# 与 Python 校验/同步链一致通过且兼容稀疏检出；
- 源重导新增或修改内容时，既有子资产 GUID MUST 保持不变；源中删除某条剪辑时，重导后子键差集清理 MUST 在保留产物哈希守卫、非 Play 边界与引用释放检查的前提下精确删除被移除的孤儿子产物并保留其余子产物；修改 `.gltf` 的外部 `.bin`/贴图 MUST 触发所属模型自动重导；移动/重命名源文件 MUST 携带完整 `subAssets` 映射同步迁移全部受管子产物并保持 GUID 不变；整源实时删除 MUST 同步清理其全部受管子产物。

#### Scenario: 重导新增/删减剪辑与重命名容器源时子资产 GUID 稳定且零孤儿残留
- **WHEN** ① 修改 `Hero.glb` 新增 `Jump` 并删去 `Idle` 后触发重导；② 重命名 `Hero.glb` 为 `Knight.glb`；③ 删除 `Knight.glb`
- **THEN** ① `Hero.mesh`、`Hero.skel`、`Hero@Run.anim` 的 GUID MUST 保持不变，`Hero@Idle.anim` 被自动清理，`Hero@Jump.anim` 新增入清单；② 全部子产物随重命名迁移且 GUID 不变；③ 删除后全部受管子产物文件与清单条目归零

### Requirement: 资产浏览器多产物折叠分组、子资产拖放与提取副本

编辑器资产浏览器（`EditorService` + `EditorWeb/src/assets.ts`）MUST 在保持 `list-assets` `{ path, kind }` 向后兼容的前提下支持多产物容器源的分组展示与交互：
- 默认目录视图下，多产物容器源（含无源稀疏工程下按 `AssetArtifacts.json` 聚合的仅产物源）MUST 折叠显示为单张主卡片并标注子资产数量，避免零散产物刷屏；
- 用户点击展开后 MUST 原地展示派生子资产列表，支持直接拖放父卡片实例化预制体或拖放单个子资产（`.mesh`/`.skel`/`.anim`）到 Inspector `ReferenceFields`；搜索与类型筛选 MUST 能直达折叠内的子资产；
- 派生子资产（无论源文件是否存在）在后端 `AssetAuthoring` 与浏览器中均受机器只读守卫保护（禁止直接删除/改名/覆盖），`AssetRef`/`ReferenceFields` MUST 支持 `.mesh`/`.skel`/`.anim` 二进制资产的校验与拖放绑定，并提供右键「提取独立副本（Extract）」输出到受管 `.imported/` 目录之外、永不参与差集清理的可独立编辑用户资产。

#### Scenario: 折叠卡片展开拖放绑定动画与提取独立副本
- **WHEN** 在编辑器资产浏览器中查看导入后的 `Hero.glb`，展开其子资产、搜索 `Run`、将 `Run (.anim)` 拖入 Inspector 引用槽，并对子资产执行「提取独立副本」
- **THEN** 目录默认仅显示 1 张 `Hero.glb` 折叠卡片，展开与搜索均可精确命中 `Run (.anim)`，拖放成功绑定其稳定 GUID，直接删除受管子资产被拒绝，而提取后的独立副本位于 `CAAssets/` 且在重导 `Hero.glb` 后不被覆盖
