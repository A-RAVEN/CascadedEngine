## Why

目前引擎的 Godot 4 混合资源身份存储判定（哪些文件在文件头 JSON 内嵌 `assetGuid`、哪些外部源文件使用旁路 `.meta`、哪些文件不分配 GUID）硬编码集中在 `Scripting/Managed/Assets/AssetMeta.cs`（`IsEngineStructuredAsset` / `CanHaveSidecarMeta`）及 `AssetIdentityIndex.cs` 中，且重命名/复制尚未对“改后缀跨身份存储策略”设防。随着可选包（`Packages/Audio`、`.aud`/`.cue`/`.mix`；`Packages/RuntimeUI`、`.rml`/`.rcss`）与外部独立工程（`PROJ-01`）落地，新增资源类型时不得不修改引擎核心判断，导致职责错位并阻碍后续 `ASSET-07`（通用自动重导入与热刷新）及 `ASSET-06`（源-产强绑定缓存服）的统一类型驱动扩展。

## What Changes

- **公开资源身份存储策略契约**：在 `Scripting/Managed/Assets/AssetTypeCapabilities.cs` 新增公开枚举 `AssetIdentityStorageMode`（`None` / `EmbeddedHeader` / `SidecarMeta`）与公开描述符 `AssetIdentityPolicy`（声明扩展名、身份存储模式与所属根目录 `AssetTargetRoot`），并扩展 `AssetCreatorDescriptor` 增加可选 `IdentityStorage` 属性（保持旧构造重载源码兼容）。
- **表驱动统一策略注册与热重载隔离**：在 `AssetTypeCapabilities` 中统一注册引擎内置类型策略（`.scene`、`[GameAsset]` 为 `EmbeddedHeader`；`.png`/`.jpg`/`.obj`/`.slang`/`.wav` 等源素材为 `SidecarMeta`；`.cs`/`.meta`/`.rml`/`.rcss`/`.shLib`/`.aud`/`.tex`/`.mesh` 等为 `None`），并允许可选包与工程通过 `RegisterIdentityPolicy` 或 `IAssetCreator` 声明自定义扩展名策略；复用既有 `Stage` / `ActivateStage` / `ClearForOwner` 机制随脚本热重载自动清理上一代自定义策略，并拒绝非法组合（如在 `RuntimeAssets` 声明 `SidecarMeta`、或在 `SourceFiles` 声明 `EmbeddedHeader`）。
- **收敛硬编码判定与未知扩展名兜底**：提供单一事实源 `AssetTypeCapabilities.ResolveIdentityStorage(relativePath, fullPath, rootHint)`，使 `AssetMeta.IsEngineStructuredAsset`、`AssetMeta.CanHaveSidecarMeta` 与 `AssetIdentityIndex`（`Build` / `EnsureIdentity` / `EnsureAllIdentities`）统一委派到该契约；未显式登记的未知文件保留确定性兜底（含 `{type, version, data}` JSON 信封 → `EmbeddedHeader`；位于 `CAAssets/` → `None`；位于 `CAResources/` 或单根旧内容根 → `SidecarMeta`），并对非 `SidecarMeta` 目标旁的违规 `.meta` 给出显式诊断。
- **跨身份策略改后缀守卫**：在 `AssetDatabase.RenameEntry` 与 `DuplicateEntry` 中新增守卫，拒绝通过更改文件后缀改变 `AssetIdentityStorageMode` 或跨越 `AssetTargetRoot` 边界的操作（如将 `.png` 重命名为 `.cs`、或将 `.scene` 改为 `.png`），防止产生孤儿 `.meta` 或静默丢失 GUID。
- **离线静态校验对齐**：更新 `Tools/check_assets.py`（及单测 `Tools/test_check_assets.py`），使离线默认身份策略表与 `AssetTypeCapabilities` 内置规则保持 1:1 一致，拒绝任何 `None` / `EmbeddedHeader` 类型文件旁的违规 `.meta`，并支持读取 `EditorProject.json` 可选的 `assetIdentityPolicies` 声明以便离线校验工程自定义扩展名。
- **可选包显式对齐**：更新 `Packages/RuntimeUI/UiAssetCreators.cs` 等可选包创建器显式声明 `IdentityStorage`，验证可选包无需触碰引擎核心即可完整参与身份契约。

## Non-goals

- 不修改任何 C++ 原生接口（`IResource`、`IResourceFactory`、`IResourceRegistry`、`CA_BIND` 绑定指纹零变动）。
- 不在本 change 中实现文件监听、自动重导入或运行时热重载（归属紧随其后的 `ASSET-07`）。
- 不实现远程 DDC / 资产缓存服务器或无源直通拉取（归属 `ASSET-06`）。
- 不改变既有合法 `.scene`（v5 文件头 `assetGuid`）、`[GameAsset]` 与外部源 `<file>.meta`（`formatVersion: 1`）的磁盘文件格式，100% 向后兼容已有工程与示例。

## Capabilities

### New Capabilities
- `asset-identity-policy`: 定义按资源类型声明身份存储策略（`AssetIdentityStorageMode` / `AssetIdentityPolicy`）的公开契约、单一解析入口、非法组合与跨策略改后缀守卫，以及离线静态校验对齐规则。

### Modified Capabilities
- `asset-type-capabilities`: 扩展 `AssetCreatorDescriptor` 与 `AssetTypeCapabilities`，使其在创建器之外同步承载与解析资源类型身份存储策略（随脚本热重载自动隔离清理）。
- `stable-asset-references`: 将原先集中于 `AssetMeta` 的硬编码存储模式判定收敛为委派至 `AssetTypeCapabilities` 策略契约，收紧非 `SidecarMeta` 文件旁违规 `.meta` 的诊断，并在 `RenameEntry` / `DuplicateEntry` 补充跨身份策略改后缀拦截。

## Impact

- **受影响代码**：`Scripting/Managed/Assets/AssetTypeCapabilities.cs`、`Scripting/Managed/Assets/AssetMeta.cs`、`Scripting/Managed/Assets/AssetIdentityIndex.cs`、`Scripting/Managed/Assets/AssetAuthoring.cs`、`Packages/RuntimeUI/UiAssetCreators.cs`、`Tools/check_assets.py`、`Tools/test_check_assets.py`、`Test/GameInputTests/Program.cs`。
- **API 兼容性**：全部扩展采用新增类型/可选参数与旧构造重载保留，零破坏性变更，零 C++ 绑定指纹变动。
- **跨模块边界**：严格遵循 `AGENTS.md` 接口封装规范，可选包与工程仅通过公开 `Scripting.Managed.Assets` 契约注册类型策略，引擎核心不反向依赖任何可选包。
