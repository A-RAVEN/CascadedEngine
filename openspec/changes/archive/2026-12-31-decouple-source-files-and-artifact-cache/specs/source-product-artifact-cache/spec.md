# source-product-artifact-cache Specification

## Purpose

定义 CascadedEngine 源-产强绑定清单（`AssetArtifacts.json`）、可插拔本地/远程产物缓存服（DDC）契约与强制 SHA-256/长度验签、无源稀疏检出（仅产物只读直通）全链路支持，以及后端只读守卫与独立导出路径固化。

## ADDED Requirements

### Requirement: 工程级源-产强绑定清单（AssetArtifacts.json）与严格所有权

引擎 MUST 在工程根目录提供与 `EditorProject.json` 并列、独立于 `CAResources/` 与 `CAAssets/` 的版本控制清单 `AssetArtifacts.json`（`schemaVersion = 1`，条目按 `productPath` 统一 UTF-8 码点序排序），为每项导入产物记录 `assetGuid`、`productPath`、`sourcePath`、`importerId`、`importerVersion`、`platform`、`sourceSha256`、`metaSha256`、`importHash`、`productSha256` 与 `productSizeBytes`。`importHash` MUST 由 `SHA256("v1|" + importerId + "|" + importerVersion + "|" + platform + "|" + sourceSha256 + "|" + metaSha256)` 确定性计算且 C# 与 Python 逐字节一致。清单读写 MUST 原子落盘并严格校验类型所有权（`sourcePath` 必须为非代码/非着色器/非 `.meta` 源文件，`productPath` 必须为受允许的机器导入产物，严禁 `.scene`/`.mat`/`.cue`/`.mix`/`.rml`/`.rcss`/`.shLib` 成为水合目标）、拒绝路径穿越/符号链接/Windows 大小写重复/非法 UUID/非 64 位十六进制哈希及冲突条目。

#### Scenario: 真实导入生成确定性清单且 C#/Python 导入哈希逐字节一致
- **WHEN** 经真实 C# 导入器（含内置 `.png → .tex`、`.obj → .mesh` 及可选包 `.wav + .wav.meta → .aud`）导入工程并生成 `<project>/AssetArtifacts.json`，随后分别由 C# `AssetArtifactManifest` 与 Python `Tools/check_assets.py` / `Tools/cascaded_project.py` 解析并重算 `importHash`
- **THEN** `<project>/AssetArtifacts.json` MUST 原子落盘且零污染 `CAResources/` 与 `CAAssets/`，条目按统一 UTF-8 码点序排序，存在 `.meta` 时 `assetGuid` 严格等于 `.meta` 的 `guid`，C# 与 Python 重算的 `importHash` MUST 逐字节一致

#### Scenario: 非法类型所有权、越界/符号链接、篡改或 GUID 冲突清单被显式拒绝
- **WHEN** 加载包含 `.scene`/`.mat` 作为 `productPath`、`../` 越界路径、符号链接、非法 UUID、截短哈希、大小写重复 `productPath`、或与本地 `.meta` GUID 冲突的 `AssetArtifacts.json`
- **THEN** C# 解析器与 `Tools/check_assets.py` MUST 显式拒绝并报对应错误码（含 `E_ARTIFACT_GUID_MISMATCH`），绝不静默跳过、不覆写原有效清单、且不向非导入资产写入任何水合数据

### Requirement: 可插拔产物缓存服契约（IArtifactCacheBackend）、强完整性验签与密钥安全

`Scripting.Managed.Assets` MUST 提供公开 `IArtifactCacheBackend` 与 `ArtifactCacheKey(Platform, AssetGuid, ImportHash)` 契约，并提供零第三方依赖的 `FileSystemArtifactCache`、`HttpArtifactCache`（禁用跨源重定向泄露凭据）与 `CompositeArtifactCache`；工具链 MUST 提供参考 HTTP 服务端 `Tools/artifact_cache_server.py`（支持 `GET`/`HEAD`/`PUT`/`/healthz`、`409` 同键异内容防投毒、`--token-env` 常时间鉴权、`--read-only`、`--max-bytes`）与 CLI `Tools/cascaded_project.py sync-artifacts`。所有拉取操作 MUST 校验键白名单、MUST 持有来自 `AssetArtifacts.json` 的可信 `expectedProductSha256` 与 `expectedSizeBytes`（无预期哈希拒绝盲拉），并在流式写入临时文件并核验 `SHA-256 == expectedProductSha256 && length == expectedSizeBytes` 后再原子替换目标文件；L1 本地缓存损坏 MUST 隔离坏块并回退 L2 验证回填；HTTP 认证令牌 MUST 仅经 `authTokenEnvVar` 间接引用，检测明文凭据键 MUST 报 `E_INSECURE_CACHE_CONFIG`；缓存目录禁止落入 `CAResources/`、`CAAssets/` 或只读 Engine SDK。

#### Scenario: 文件系统与真实 HTTP 缓存服推送、冷 L1 读穿命中、篡改隔离与离线降级
- **WHEN** ① 工程 A 经真实导入生成 `AssetArtifacts.json` 并推送至共享目录缓存与本地启动的 `Tools/artifact_cache_server.py`（启用 `--token-env`）；② 工程 B 在冷 L1（空本地缓存）且删除 `CAAssets/` 受管导入产物后执行拉取/启动水合；③ 篡改 L1 缓存对象 1 字节并再次拉取（L2 完好），再篡改 L2 缓存对象 1 字节并拉取；④ 关闭 HTTP 缓存服模拟离线
- **THEN** ① 未带有效 Token 的 HTTP 请求返回 `401`，同键异内容 `PUT` 返回 `409`；② 工程 B 经真实 HTTP 读穿命中、本地重导次数为 `0` 且产物逐字节一致；③ L1 损坏时自动隔离并由 L2 验签恢复，L2 亦损坏时返回 `IntegrityMismatch` 且目标文件零污染；④ 离线时返回 `Unavailable` 并输出脱敏诊断，编辑器与 CLI 零崩溃

#### Scenario: EditorProject.json 明文密钥与非法缓存路径被统一拒绝
- **WHEN** 在 `EditorProject.json` 的 `artifactCache` 中写入明文 `token`/`password`/`secret` 或将 `localDir` 指向 `CAAssets/` / 工程外逃逸路径
- **THEN** C# `ArtifactCacheConfig`、`Tools/check_assets.py` 与 `Tools/cascaded_project.py` MUST 一致拒绝并产出明确错误码（含 `E_INSECURE_CACHE_CONFIG`）

### Requirement: 无源稀疏检出（仅产物只读直通）全链路、真实 GUID 消费与后端只读守卫

当工程缺少全部或部分 `CAResources/` 源素材（但具备 `CAAssets/` 与合法 `EditorProject.json` 或 `AssetArtifacts.json`）时：`CascadedEditor.exe`（含无头模式保留预编 `.shLib` 与 manifest）、`ProjectManagerStore/Shell`、`Tools/cascaded_project.py info`、`EditorService`（解耦脚本/着色器编译与资产水合，不因缺 `CAResources/` 阻断启动或 `list-assets`）、`EditorAssetReimporter`、`AssetIdentityIndex`、`Tools/check_assets.py`、`Tools/export_standalone.py` 与 `CascadedPlayer.exe` MUST 均能正常运行；无效空目录（既无 `CAResources/` 又无合法 `CAAssets/` 项目清单）仍 MUST 返回错误码 `1` / `E_ASSET_ROOT`。`AssetAuthoring` 后端所有者 MUST 拒绝修改、重命名、移动或删除无源只读产物及其含只读后代的父目录（同时保持 `.scene`/`.mat` 等原生资产正常创作）；真实消费链（场景打开、`AssetRef`、`Packages/Audio` 与独立导出）MUST 按 `AssetArtifacts.json` 桥接的 GUID 解析已移动导入产物，且导出 `CascadedPlayer` 零清单零膨胀。

#### Scenario: 稀疏无源工程启动自动水合、移动后 GUID 真实解析与独立发布闭环
- **WHEN** 外部工程经真实导入生成 `.tex`/`.mesh`/`.aud` 与 `AssetArtifacts.json` 并推至 HTTP DDC 后：① 将某被场景/Cue 按 GUID 引用的导入产物重命名移动使旧路径失效；② 移除 `CAResources/` 源素材并清除 `CAAssets/` 中受清单管理的 `.tex`/`.mesh`/`.aud`（保留原生 `.scene`/`.cue`/预编程序集与 `.shLib`）；③ 分别验证 `Tools/cascaded_project.py sync-artifacts --pull-only` 路径与**编辑器启动自动水合**路径；④ 运行 `check_assets.py --verify-artifact-hashes`、双后端 `CascadedEditor.exe` 预览及 `Tools/export_standalone.py` + `CascadedPlayer.exe`
- **THEN** ① CLI 与编辑器启动自动水合均 MUST 从 HTTP DDC 验签恢复产物；② 场景与音频运行时 MUST 按 `ResolvedByGuid` 实际加载移动后的新产物路径；③ `check_assets.py --verify-artifact-hashes` 返回 `0`；④ 导出包零 `AssetArtifacts.json` 与 `.cascaded/` 且 `CascadedPlayer.exe` 正常运行；⑤ 只读 Engine SDK 零写入

#### Scenario: 后端 AssetAuthoring 保护无源只读产物及其父目录但不阻断原生资产创作
- **WHEN** 在稀疏无源工程中对无源只读产物 `Models/Crate.mesh` 或包含它的父目录 `Models` 发起 `rename` / `move` / `delete`，同时在同工程新建并编辑 `Scenes/Level2.scene`
- **THEN** 对 `Models/Crate.mesh` 与父目录 `Models` 的写操作 MUST 均被后端 `AssetAuthoring` 原子拒绝并返回明确拉源提示（磁盘零变动），而 `Scenes/Level2.scene` 的创建、重命名与保存 MUST 正常成功
