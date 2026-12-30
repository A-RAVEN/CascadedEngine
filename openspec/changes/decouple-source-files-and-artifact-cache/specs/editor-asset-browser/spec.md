# editor-asset-browser Delta Specification (ASSET-06)

## MODIFIED Requirements

### Requirement: 资产浏览器必须是底部通栏独立 dock 浏览资源根下的 ② 阶段文件

底部资产浏览器 MUST 保持 `AssetEntry` 极简 `{ path, kind }` 两字段契约与既有无清单工程 100% 一致的列表输出（产物按 kind 隐藏、`.meta` 隐藏、未知后缀落 `file`）。在合法稀疏无源工程（存在 `CAAssets/` + `EditorProject.json`/`AssetArtifacts.json`）中，`TryResolveContentRoot` MUST 允许 `CAResources/` 缺失（同时保持无效空根仍返回 `E_ASSET_ROOT`）；对 `AssetArtifacts.json` 已登记但本地缺失源文件的导入产物（统一覆盖 `.tex`/`.mesh`/`.aud` 及自定义导入产物），资产浏览器 MUST 在列表中以只读产物种类（`texture-artifact`/`mesh-artifact`/`audio-artifact`/`artifact-readonly`）投影可见条目（含本地尚未水合的占位条目）并补齐其父目录。

#### Scenario: 无清单既有工程零回归，稀疏无源产物统一可见
- **WHEN** ① 对无 `AssetArtifacts.json` 的普通工程发 `list-assets`；② 对含 `AssetArtifacts.json` 但移除 `CAResources/` 源文件的稀疏工程发 `list-assets`
- **THEN** ① 输出与既有 `TestEditorAssetBrowser` / `TestCodeSourceDisplay` / `TestUnifiedContentModel` 100% 一致；② 稀疏工程返回仅含 `{ path, kind }` 的只读产物条目（涵盖 `.tex`/`.mesh`/`.aud`），不因缺 `CAResources/` 报 `E_ASSET_ROOT`

### Requirement: 协议加法必须以 PROTOCOL.md 为唯一事实源且三处镜像一致

`Scripting/Managed/Editor/PROTOCOL.md`、`EditorProtocol.cs` 与 `EditorWeb/src/protocol.ts` MUST 保持三端逐字一致且协议版本维持 `1`。在既有十二条命令与错误码不变的基础上：
1. `asset-details` 纯加法扩展可选字段 `assetGuid`、`sourceState`（`with-source` | `product-only` | `product-missing`）、`cacheStatus`（`unknown` | `hit` | `miss` | `unavailable`）、`productPath`、`productExists`、`importHash`、`importerId`、`readOnlyHint`；对于 `AssetArtifacts.json` 验证登记但磁盘尚未水合的条目允许返回 `exists: false`（`sourceState: "product-missing"`），而未登记的不存在/非法路径仍 MUST 返回 `E_ASSET_DETAILS`；
2. `asset-authoring` 白名单扩展 `reimport-artifact`（无源拒写并返拉源提示，有源后台异步重导）与 `sync-artifact`（后台异步从 DDC 拉取验签并在主线程安全帧边界触发 `assets-changed` 刷新同路径详情与缩略图）；
3. `scene-asset-action` 的 `add-mesh` 除 `.obj`（走源根）外同时支持无源 `.mesh`（走有效资产根并双写 `MeshGuid`）；
4. 前端 `#asset-details` 第一项 `<dd>` MUST 严格维持 `details.path`。

#### Scenario: 详情状态、只读重导拦截、异步缓存拉取同路径刷新与无源 `.mesh` 添加场景
- **WHEN** 在资产浏览器依次对 `with-source`、`product-only`、`product-missing` 三类条目请求 `asset-details`，对 `product-only` 发 `reimport-artifact`，对 `product-missing` 发 `sync-artifact`，并对 `product-only` `.mesh` 发 `scene-asset-action: add-mesh`
- **THEN** ① `#asset-details` 首项 `<dd>` 保持 `details.path` 并准确显示源-产状态；② `reimport-artifact` 对只读产物返回 `E_ASSET_AUTHORING` 拉源提示且零改盘；③ `sync-artifact` 异步水合后推送 `assets-changed` 刷新为 `product-only`；④ `.mesh` `add-mesh` 在场景创建带 `MeshGuid` 的实体并支持撤销；⑤ 未登记不存在路径的 `asset-details` 仍返回 `E_ASSET_DETAILS`
