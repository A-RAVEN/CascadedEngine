# stable-asset-references Specification

## Purpose

定义引擎的 Godot 4 混合资源身份存储规则（自有结构化文本资产文件头内嵌 `assetGuid`、外部原生源文件按需旁路 `.meta`、目录零 `.meta`）、内存级双向索引与冲突/孤儿诊断、双写 `{ guid, path }` 引用解析与旧路径兼容迁移，以及受控跨目录移动、副本重签与只读静态校验工具契约。
## Requirements
### Requirement: Godot 4 混合资源身份存储与内存索引

`Scripting.Managed.Assets` MUST 提供维度无关的混合资源身份契约（`AssetIdentityIndex` 与 `.meta` 读写辅助）并新增工程级联合索引 `AssetIdentityIndex.BuildForProject(projectRoot)`（同时保持既有 `Build(contentRoot, rootHint)` 兼容）。身份归属 MUST 遵守统一规则：`CAResources/<source>.meta` 与 `AssetArtifacts.json` 为同一逻辑源-产声明相同 GUID 时合并为唯一有效绑定（不报 `E_DUPLICATE_GUID`）；两者声明不同 GUID 时默认显式报错 `E_ARTIFACT_GUID_MISMATCH`（不静默覆写）；当首次无 `.meta` 导入仅在清单签发 GUID 后再执行 `EnsureIdentity()` 创建 `.meta` 时，MUST 复用清单已有 `assetGuid` 防止身份漂移；稀疏检出缺少 `CAResources/` 时，`AssetArtifacts.json` 为已存在的 `CAAssets/` 导入产物提供权威 `(assetGuid ↔ productPath)` 映射；仅残留 `.meta` 而无源文件仍报告 `OrphanMetas`。

#### Scenario: 源-产 1:1 合法合并、后补 `.meta` 复用清单 GUID 与冲突拒绝
- **WHEN** ① 无 `.meta` 源文件首次导入在 `AssetArtifacts.json` 签发 `G1`，随后对其调用 `EnsureIdentity()` 创建 `.meta`；② 手工篡改 `.meta` 为 `G2` 与清单 `G1` 冲突；③ 删除源文件与 `.meta` 仅留 `CAAssets/` 产物与清单
- **THEN** ① 后补 `.meta` MUST 复用 `G1` 且不报 `E_DUPLICATE_GUID`；② 冲突时 `AssetIdentityIndex` 与 `Tools/check_assets.py` MUST 显式报告 `E_ARTIFACT_GUID_MISMATCH`；③ 无源状态下 `BuildForProject` MUST 仍通过 `G1` 精确解析至 `CAAssets/` 产物

### Requirement: 双写引用解析、跨目录移动不断链与旧路径平滑迁移

资源引用持久化 MUST 继续支持双写格式 `{ "guid": "<uuid>", "path": "<relativePath>" }` 与纯路径兼容，且真实生产消费路径（`SceneAssetStorage`/`SceneCodec.ResolveAssetReferences`、`AssetRef`、`Packages/Audio` 与 `Tools/export_standalone.py`）MUST 接入工程级身份解析 `ResolveRuntimeAsset(guid, path)`，确保即使在完全缺少 `CAResources/` 的稀疏工程中，历史路径失效但 `guid` 有效的导入产物引用仍按 `ResolvedByGuid` 实际加载到最新 `CAAssets/` 产物。

#### Scenario: 无源稀疏工程中旧路径失效的移动产物按 GUID 实际加载
- **WHEN** 场景引用 `meshGuid = G`、`meshPath = "Models/Old.mesh"`，磁盘 `CAResources/` 缺失、`CAAssets/` 仅有移动后的 `Models/New.mesh` 且 `AssetArtifacts.json` 记录 `G → Models/New.mesh`
- **THEN** 场景打开加载与 `AssetRef` 解析 MUST 返回 `ResolvedByGuid` 并实际读取 `CAAssets/Models/New.mesh`（而非因旧路径报错或退化为空）

### Requirement: 受控跨目录移动、副本重签与静态资产校验工具

`AssetDatabase` MUST 提供受控 `MoveEntry`（复用 `AuthoringPath`/`CheckSegment`/双根子树 `ReparsePoint` 预检，禁止把目录移入自身或子目录，受 `Play.Busy` 与打开场景守卫约束）与 `DuplicateEntry`（强制为副本签发新 GUID 防止碰撞）。仓库 MUST 提供只读静态校验工具 `Tools/check_assets.py`（及隔离单测 `Tools/test_check_assets.py`），可离线扫描任意工程的 `CAResources` 并对重复 GUID、孤儿 `.meta`、损坏 `.meta` 与断链引用返回非零退出码与精确定位。

#### Scenario: 移动守卫与副本重签

- **WHEN** 尝试将目录 `Props` 移动到 `Props/Sub`、将文件移出内容根 `../escape` 或在试玩期间调用 `asset-authoring: move`，以及对含稳定 GUID 的资产调用 `DuplicateEntry`
- **THEN** 所有非法移动 MUST 被拒绝且源/目标完好无损；合法 `DuplicateEntry` 产出的副本 MUST 拥有与原资产不同的全新 GUID 且不触发重复冲突

#### Scenario: 静态校验脚本检出冲突与孤儿 `.meta`

- **WHEN** 在隔离临时工程上运行 `python -B Tools/check_assets.py --project <temp>`（分别构造干净工程、重复 GUID、孤儿 `.meta` 与损坏 `.meta`）
- **THEN** 干净工程 MUST 返回退出码 `0`；每类异常构造 MUST 返回非零退出码并输出对应文件路径与原因

