# Proposal — ASSET-06: 源-产强绑定、无源只读直通与资产缓存服（DDC）

## Why

当前引擎在 `3D-08`、`ASSET-05a`、`ASSET-05` 与 `ASSET-07` 中已经建立了严格的 `CAResources/`（纯源文件 + `.meta`）与 `CAAssets/`（纯运行时资产与导入产物）双目录边界及本地自动增量重导入，但面向中大型团队与跨职能协作仍存在四处核心断点：

1. **缺乏可入库的源-产绑定清单**：当前 `asset-import-cache.json` 仅存本地 `.cascaded/`，未记录 `assetGuid`、导入器版本与跨机一致的 `importHash`；一旦跳过 `CAResources/`，产物与其源身份、源哈希及导入参数立即失联。
2. **无法稀疏检出（无源只读直通）**：程序、策划、QA 往往无需检出体积庞大的 `CAResources/` 源素材（高码率 `.wav`、高精度 `.obj`、原始 `.png`），但当前 `Editor/Main.cpp`、`ProjectManagerStore`、`Tools/cascaded_project.py info`、`EditorService`（含 `GameScriptCompiler`、`ProjectInputs`、`TryCollectCSharpSourceFiles`）均强依赖 `CAResources/` 目录存在；`EditorAssetReimporter` 还会主动建空目录或在全量扫描时把缺源当作删除而误删 `CAAssets/` 产物；真实生产消费路径（`SceneAsset`、`AssetRef`、`Packages/Audio`、`Tools/check_assets.py`、`Tools/export_standalone.py`）在缺少 `CAResources/*.meta` 时无法按 GUID 稳定解析移动后的导入产物；资产浏览器 `IsProductKind` 会把无源的 `.tex`/`.mesh` 完全隐藏。
3. **缺少共享资产缓存服（DDC）**：美术/音频人员本地导入后的二进制产物只能把大文件直接提交进 Git，或每个人重复编译导入，缺少按 `(platform, assetGuid, importHash)` 寻址并带强制 SHA-256 与字节长度验签的本地/共享目录/HTTP 产物缓存层。
4. **缺少无源只读后端守卫与统一逻辑视图**：用户在稀疏检出下看不到条目究竟是「本地含源」、「仅产物只读」还是「本地产物缺失」，既有 `AssetAuthoring` 改名/移动/删除（含父目录递归删改）会误伤无源只读产物，且无源状态下无法直接将 `.mesh` 添加到场景或在尝试重导时获得明确的拉源提示。

本变更**严格拒绝“源-产断连的孤立模式（路线 A）”**，而是建立**源-产强绑定 + 源文件可缺省（仅产物只读直通）+ 可插拔本地/远程 DDC 产物缓存服**统一管线，且保持零 C++ 绑定/方法锁变更、零破坏既有 `ASSET-05a` / `PKG-01` 导出边界与既有资产浏览器契约。

## What Changes

1. **可入库的源-产强绑定清单（`<project>/AssetArtifacts.json`）与统一 GUID 权威规则**：
   - 位于工程根目录（与 `EditorProject.json` 并列，不污染 `CAResources/`、`CAAssets/` 与 `CascadedPlayer` 导出产物），以 `productPath` 统一 UTF-8 码点序排序记录每项外部导入产物的 `assetGuid`、`productPath`、`sourcePath`、`importerId`、`importerVersion`、`platform`、`sourceSha256`、`metaSha256`、`importHash`、`productSha256`、`productSizeBytes`。
   - 严格限定清单所有权（仅限导入型二进制产物，严禁 `.scene`/`.mat`/`.cue`/`.mix`/`.rml`/`.rcss`/`.shLib` 等引擎原生资产成为 DDC 水合目标）；统一 `.meta` 与清单的 GUID 权威规则（共存冲突默认拒绝 `E_ARTIFACT_GUID_MISMATCH` 不静默覆写，后续 `EnsureIdentity` 自动复用清单 GUID，源与绑定产物共享同一 GUID 视为合法 1:1 逻辑合并而非重复冲突）。
   - `ISourceAssetReimporter` 新增带默认实现的公开属性 `ImporterVersion => 1`、`TargetPlatform => "any"`、`IsDeterministicForSharedCache => true`，零破坏现有实现。
2. **可插拔资产缓存服契约（`IArtifactCacheBackend`）与零依赖实现**：
   - 在 `Scripting.Managed.Assets` 新增公开契约 `ArtifactCacheKey`、`IArtifactCacheBackend` 与 `ArtifactCacheConfig`（解析 `EditorProject.json` 可选 `artifactCache` 段 + 环境变量覆盖，严禁明文密钥 `E_INSECURE_CACHE_CONFIG`）。
   - 提供开箱即用的 `FileSystemArtifactCache`、`HttpArtifactCache` 与 `CompositeArtifactCache`（L1 损坏自动隔离并回退 L2 回填），所有读穿拉取**必须持有清单可信的 `expectedProductSha256` 与 `productSizeBytes`** 并先写临时文件验签后再原子提交；新增轻量级 Python 标准库参考服务端 `Tools/artifact_cache_server.py` 与 CLI `Tools/cascaded_project.py sync-artifacts`（拉取/推送/校验/GUID 修复）并随只读 SDK 分发。
3. **无源稀疏检出全链路解耦、真实 GUID 消费与完整 I2/水合生命周期**：
   - `Editor/Main.cpp`、`ProjectManagerStore/Shell`、`Tools/cascaded_project.py info` 与 `EditorService` 统一放行合法稀疏无源工程（含 `CAAssets/` + `EditorProject.json`/`AssetArtifacts.json`，保留无效空目录返回 exit `1`/`E_ASSET_ROOT`），解耦脚本编译、着色器重编与资产重导/水合初始化，无源无头模式保留预编 `.shLib` 与 manifest。
   - `AssetIdentityIndex.BuildForProject(projectRoot)` 与 `Build(...)` 兼容升级，并实际接入 `SceneAssetStorage`/`SceneCodec.ResolveAssetReferences`、`AssetRef`、`Packages/Audio`、`Tools/check_assets.py` 与 `Tools/export_standalone.py`（导出时固化已解析运行时路径，保持 `CascadedPlayer` 零清单零膨胀）。
   - `EditorAssetReimporter` 支持无源启动（不强建空 `CAResources/`）、启动显式触发自动水合（不覆盖被手工修改的产物）、区分实时删除与稀疏缺源（实时本地删除触发 `I2` 同步清理产物与 `AssetArtifacts.json` 条目防重启复活；`fullRescan`/启动缺源不误删；防抖窗内目录重命名合并），并支持显式受控无人值守清单生成（用于真实外部工程验收，同时默认 `--headless` 保持工作树零污染）。
4. **资产浏览器统一逻辑视图、后端只读守卫与协议同步**：
   - `Scripting/Managed/Assets/AssetAuthoring.cs` 后端所有者统一拦截对无源只读产物及其含只读后代父目录的 `rename`/`move`/`delete`/`create`（保持 `.scene`/`.mat` 等原生资产可自由创作）。
   - 保持 `list-assets` 条目严格 `{ path, kind }` 不变，统一 `.tex`/`.mesh`/`.aud` 投影权（无 `AssetArtifacts.json` 既有工程输出 100% 不变）；在 `PROTOCOL.md` / `EditorProtocol.cs` / `EditorWeb/src/protocol.ts` 同步扩展 `asset-details`（允许清单验证的 `product-missing` 虚拟条目详情，返回 `assetGuid`/`sourceState`（`with-source` / `product-only` / `product-missing`）/`cacheStatus`/`productPath`/`productExists`/`importHash`/`importerId`/`readOnlyHint`）与异步 `asset-authoring` 动作 `reimport-artifact` / `sync-artifact`；`scene-asset-action` `add-mesh` 按后缀路由 `.obj`（源根）与无源 `.mesh`（资产根，并双写 `MeshGuid`）。

## Capabilities

### New Capabilities
- `source-product-artifact-cache`: 定义工程级源-产强绑定清单 `AssetArtifacts.json`、可插拔本地/HTTP DDC 产物缓存契约与强制哈希/长度验签、无源稀疏检出全链路（编辑器/工程管理器/身份消费链/静态校验/独立导出）以及后端只读守卫。

### Modified Capabilities
- `editor-asset-auto-reimport`: 扩展 `EditorAssetReimporter` 支持无源稀疏检出、启动自动水合、区分实时删除（联动清理清单防复活）与稀疏缺源、接入 `IArtifactCacheBackend` 可信读穿与推送、以及脚本换代取消隔离。
- `stable-asset-references`: 扩展 `AssetIdentityIndex` 与 `Tools/check_assets.py` 支持工程级源-产联合 GUID 解析、明确 `.meta` 与清单冲突/复用/1:1 逻辑合并规则，并将真实解析接入 Scene/AssetRef/Audio/独立导出。
- `editor-asset-browser`: 保持 `{ path, kind }` 列表契约，统一无源只读产物（含 `.tex`/`.mesh`/`.aud`）可见性，在 `PROTOCOL.md`/两端镜像扩展 `asset-details`（含清单验证的 `product-missing` 合法例外）与 `reimport-artifact`/`sync-artifact` 异步动作，并支持无源 `.mesh` `add-mesh`。

## Impact

- **零 C++ 绑定/方法锁改动**：`Tools/CodeGen/binding-methods.lock`（603 槽）与 `interface-ids.lock` 逐字节不变。
- **C++ 局部改动**：仅 `Editor/Main.cpp` 放行合法稀疏无源工程及无源无头模式保留预编 `.shLib`/manifest。
- **C# 托管与可选包**：`Scripting/Managed/Assets/`、`Scripting/Managed/Editor/`、`Packages/Audio/`（零破坏复用默认接口成员 + 接入工程级 GUID 解析）。
- **工具链与前端**：`Tools/check_assets.py`、`Tools/test_check_assets.py`、`Tools/cascaded_project.py`、`Tools/artifact_cache_server.py`、`Tools/export_standalone.py`、`Tools/stage_engine_sdk.py`、`EditorWeb/src/{protocol.ts,assets.ts}`、`Scripting/Managed/Editor/PROTOCOL.md`。
- **独立发布零膨胀**：`AssetArtifacts.json` 与 `.cascaded/ddc` 位于 `CAAssets/` 之外，导出包保持纯运行时 `CAAssets/`。
