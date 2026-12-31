# stable-asset-references Delta Specification (ASSET-06)

## MODIFIED Requirements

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
