# asset-identity-policy Specification

## Purpose

定义按资源类型声明身份存储策略（`AssetIdentityStorageMode` 与 `AssetIdentityPolicy`）的公开契约、单一解析入口、非法策略组合拦截、跨策略改后缀守卫，以及离线静态校验工具对齐规则。

## ADDED Requirements

### Requirement: 资源类型级身份存储策略契约与热重载生命周期

`Scripting.Managed.Assets` MUST 提供公开、维度无关的身份存储策略契约：`AssetIdentityStorageMode`（`None`、`EmbeddedHeader`、`SidecarMeta`）与 `AssetIdentityPolicy`（声明小写扩展名、存储模式与 `AssetTargetRoot`），并在 `AssetTypeCapabilities` 上提供 `RegisterIdentityPolicy`、`UnregisterIdentityPolicy`、`ResolveIdentityStorage` 与策略快照查询接口。策略注册 MUST 拒绝非法扩展名（空、非 `.` 开头、含非法字符或 `.meta`）、拒绝非法组合（`SidecarMeta` 搭配 `RuntimeAssets` 或 `EmbeddedHeader` 搭配 `SourceFiles`）、拒绝与已有内置或活动策略冲突的覆写；由游戏程序集或可选包注册的自定义策略 MUST 复用 `Stage` / `ActivateStage` / `ClearForOwner` 机制随脚本热重载自动隔离与清理。

#### Scenario: 可选包与工程代码声明自定义扩展名身份策略并随热重载清理
- **WHEN** 工程代码在脚本加载期通过 `AssetTypeCapabilities.RegisterIdentityPolicy` 声明 `.dlg` 为 `EmbeddedHeader + RuntimeAssets`、`.rawbin` 为 `SidecarMeta + SourceFiles`，并在随后触发脚本换代清理上一代 `OwnerInstance`
- **THEN** 激活期内 `ResolveIdentityStorage("Dialog/Intro.dlg")` MUST 返回 `EmbeddedHeader`、`ResolveIdentityStorage("Raw/Data.rawbin")` MUST 返回 `SidecarMeta`；换代清理后两项自定义策略从注册表移除且恢复默认兜底行为

#### Scenario: 拒绝非法策略组合与策略冲突覆写
- **WHEN** 调用方尝试注册 `(.foo, SidecarMeta, RuntimeAssets)`、`(.bar, EmbeddedHeader, SourceFiles)`、`.meta` 或尝试将已内置的 `.scene` 改写为 `SidecarMeta`
- **THEN** `RegisterIdentityPolicy` MUST 抛出 `ArgumentException` 且保持现有策略表不被污染

### Requirement: 确定性单一解析入口与未知扩展名安全兜底

`AssetTypeCapabilities.ResolveIdentityStorage(relativePath, fullPath, rootHint)` MUST 作为全托管侧判定资源身份存储模式的单一事实源：受限目录段（`obj`/`bin`/`.shLib`）、目录与 `.meta` 文件一律返回 `None`；已注册的内置扩展名、活动自定义策略与 `[GameAsset]` 扩展名按声明返回对应模式；未显式登记的未知扩展名 MUST 遵循确定性兜底规则（存在且具备 `{type, version, data}` JSON 信封 → `EmbeddedHeader`；位于 `RuntimeAssets` / `CAAssets/` 根 → `None`；位于 `SourceFiles` / `CAResources/` 或未分根单目录 → `SidecarMeta`）。

#### Scenario: 内置类型、动态 GameAsset 与未知扩展名按统一规则解析
- **WHEN** 分别在 `CAAssets/` 与 `CAResources/` 语境下查询 `.scene`、`[GameAsset]` `.mat`、`.rml`、`.aud`、`.png`、`.cs` 及未注册的 `.unknown`
- **THEN** `.scene` 与 `.mat` MUST 返回 `EmbeddedHeader`，`.png` 返回 `SidecarMeta`，`.cs`/`.rml`/`.aud` 返回 `None`；未注册 `.unknown` 在 `CAAssets/` 下 MUST 返回 `None`（绝不生成 `.meta`），在 `CAResources/` 下返回 `SidecarMeta`（若为 `{type, version, data}` JSON 则返回 `EmbeddedHeader`）

### Requirement: 跨身份存储策略与跨根目录改后缀守卫

`AssetDatabase.RenameEntry` 与 `AssetDatabase.DuplicateEntry` MUST 在修改磁盘文件前核对扩展名变更：若扩展名未变化（忽略大小写）MUST 直接放行；若实际更改了扩展名，当源资产为 `EmbeddedHeader`（`.scene` / `[GameAsset]` / 信封资产）时 MUST 一律拒绝更改扩展名，其余模式若导致 `AssetIdentityStorageMode` 变化（如 `SidecarMeta` 改为 `None`）或跨越显式 `AssetTargetRoot` 边界时 MUST 拒绝并抛出包含明确原因的 `ArgumentException`，原文件、目标路径与旁路 `.meta` 均保持不变；同策略同归属的改后缀（如 `.jpeg` 改为 `.jpg`）MUST 正常放行并保持 `.meta` 同步。

#### Scenario: 拦截跨身份策略及结构化资产改后缀且保护原文件与 .meta 完好
- **WHEN** 对 `Textures/Wood.png`（带 `Wood.png.meta`）调用 `RenameEntry` 改为 `Wood.cs`，或对 `Scenes/Room.scene` 调用 `RenameEntry` 改为 `Room.mat` / `Room.png`，或对 `Wood.png` 调用 `DuplicateEntry` 改为 `WoodCopy.cs`，或对无后缀 `README` 改名为 `README.cs`
- **THEN** 全部调用 MUST 抛出 `ArgumentException`，原文件与 `Wood.png.meta` 保持原位无损且不产生目标文件或孤儿 `.meta`

#### Scenario: 允许同身份策略同归属改后缀与未改后缀复制
- **WHEN** 对 `Textures/Sky.jpeg`（带 `Sky.jpeg.meta`）调用 `RenameEntry` 改为 `Sky.jpg`，或对未注册信封 `.mat` 调用同后缀 `DuplicateEntry`
- **THEN** 操作 MUST 成功，同策略改后缀生成 `Textures/Sky.jpg` 与 `Textures/Sky.jpg.meta` 且 GUID 保持不变，同后缀复制不误报策略冲突

### Requirement: 离线静态校验工具与默认身份策略对齐

`Tools/check_assets.py` MUST 维护与 `AssetTypeCapabilities` 内置表一致的默认身份策略映射，拒绝任何策略为 `None` 或 `EmbeddedHeader` 的文件旁出现 `.meta`（报 `E_DISALLOWED_META`），并支持读取 `EditorProject.json` 可选的 `assetIdentityPolicies` 数组以在无游戏程序集离线扫描时校验工程自定义扩展名；若 `EditorProject.json` 中的 `assetIdentityPolicies` 含非法组合或非法字段，校验脚本 MUST 报错并返回非零退出码。

#### Scenario: 离线校验支持自定义策略并拦截违规 .meta 与非法声明
- **WHEN** 在临时工程的 `EditorProject.json` 声明自定义 `.dlg` 为 `embeddedHeader + assets`，分别校验合规工程、在 `CAResources/` 为 `.cs` 或非 `SidecarMeta` 文件旁放置 `.meta` 的工程、以及声明 `sidecarMeta + assets` 非法策略的工程
- **THEN** 合规工程 MUST 返回退出码 `0`；违规 `.meta` 报 `E_DISALLOWED_META` 非零退出；非法自定义策略报 `E_INVALID_IDENTITY_POLICY` 非零退出
