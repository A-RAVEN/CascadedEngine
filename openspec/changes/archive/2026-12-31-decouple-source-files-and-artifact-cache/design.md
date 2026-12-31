# Design — ASSET-06 (`decouple-source-files-and-artifact-cache`)

## Context & Constraints

1. **物理边界与接口封装（`ASSET-05a` + `AGENTS.md`）**：
   - `CAResources/` 仅存纯源文件与 `.meta`；`CAAssets/` 仅存运行时资产与二进制导入产物（零 `.meta`、零清单文件）；`<project>/AssetArtifacts.json` 与 `<project>/EditorProject.json` 并列于工程根；`CascadedPlayer` 导出包零清单、零 `.cascaded/`。
   - 公开契约归属 `Scripting.Managed.Assets`；`Packages/Audio` 等可选包零反向依赖；零新增 C++ 绑定接口，`binding-methods.lock`（603 槽）与 `interface-ids.lock` 逐字节不变。
   - 只读 Engine SDK 零写入：所有本地缓存与临时暂存只落 `<project>/.cascaded/` 或显式配置的外部缓存根，禁止落入 `CAResources/`、`CAAssets/` 或 Engine SDK 目录。
2. **既有测试零放宽**：
   - 完整保持 `TestEditorAssetBrowser`、`TestCodeSourceDisplay`、`TestUnifiedContentModel`、`TestCefWebPanel`、`TestEditorAgentControl`、`check_editor_launcher.py`、`check_external_project.py` 既有行为与断言；`AssetThumbnails.cs` 与 `assets.ts` 既有 `.tex` 缩略图管线直接复用。

---

## D1. 源-产强绑定清单（`<project>/AssetArtifacts.json`）与严格所有权

### 文件位置、Schema 与排序
- 位于 `<project>/AssetArtifacts.json`（推荐入 Git）。`schemaVersion = 1`，`entries` 严格按 `productPath` 的 **UTF-8 字节序 / Unicode 码点序（`CompareUtf8Ordinal`）** 升序排列（消除 C# UTF-16 `StringComparer.Ordinal` 与 Python Unicode 码点排序在非 BMP 字符上的细微差异）：
```json
{
  "schemaVersion": 1,
  "entries": [
    {
      "assetGuid": "11111111-2222-4333-8444-555555555555",
      "productPath": "Audio/Jump.aud",
      "sourcePath": "Audio/Jump.wav",
      "importerId": "audio.caau",
      "importerVersion": 1,
      "platform": "any",
      "sourceSha256": "<64-lower-hex>",
      "metaSha256": "<64-lower-hex-or-empty>",
      "importHash": "<64-lower-hex>",
      "productSha256": "<64-lower-hex>",
      "productSizeBytes": 12345
    }
  ]
}
```

### 确定性 `importHash`（C# 与 Python 逐字节对齐）
```
payload = "v1|" + importerId + "|" + importerVersion + "|" + platform + "|" + sourceSha256 + "|" + metaSha256
importHash = lowercase_hex(SHA256(UTF8(payload)))
```
- `ISourceAssetReimporter` 新增带默认实现的公开属性（零破坏二进制/源码兼容）：
  - `int ImporterVersion => 1;`
  - `string TargetPlatform => "any";`
  - `bool IsDeterministicForSharedCache => true;`（非确定性自定义导入器可显式设为 `false`，仅走本地导入、不推送或读取共享 DDC）。
- 本地增量缓存 `.cascaded/asset-import-cache.json` 升级记录 `importerVersion` 与 `platform`（版本或平台变化立即失效旧缓存，强制重算 `importHash`）。
- 同一 `productPath` 在单工程内仅允许一条权威条目（按 Windows 大小写不敏感去重）；同一 `assetGuid` 允许存在不同 `platform` 键的缓存对象，但在单工程清单中若同一 `productPath` 或不兼容 `sourcePath` 冲突则显式拒绝。

### 所有权与全路径安全守卫（C#、Python、HTTP 三端一致）
1. **类型所有权白名单（禁止原生资产被水合覆写）**：
   - `sourcePath` 后缀必须解析为 `AssetTargetRoot.SourceFiles`（且严禁 `.cs`/`.slang`/`.hslang`/`.meta`）；
   - `productPath` 后缀必须解析为 `AssetTargetRoot.RuntimeAssets` 且**必须**为机器产物策略（`AssetIdentityStorageMode.None` 且属于导入产物后缀集合：内置 `.tex`/`.mesh`/`.aud`/`.res` + 已注册导入器的 `ProductExtension` + `EditorProject.json` `assetIdentityPolicies` 中声明 `storage="none", targetRoot="assets"` 的自定义产物后缀）；**严禁** `.scene`/`.mat`/`.cue`/`.mix`/`.rml`/`.rcss`/`.shlib`/`.cs`/`.meta` 出现在 `AssetArtifacts.json` 中或成为 DDC 水合目标！
   - 当对应 `importerId` 的 `ISourceAssetReimporter` 已加载时，同时校验 `reimporter.GetProductRelativePath(sourcePath)` 与 `productPath` 匹配（大小写不敏感）。
2. **全路径与重解析点校验**：
   - 拒绝绝对路径、`.`、`..`、空段、非法字符、受限目录（`obj`/`bin`/`.cascaded`/`CAAssets.shader-manifests`/`.shlib`）、Windows 大小写重复 `productPath` 或 `sourcePath`；
   - 拒绝工程根、`CAResources/`、`CAAssets/`、各级祖先目录、目标文件、临时文件与缓存根上的 `ReparsePoint`/符号链接/Junction。
3. **音频导入单一确定性源**：
   - 为避免 Python 固定参数音频预导入与 C# `AudioAutoReimporter`（读取 `.meta.import`）在同一 `importHash` 下产出不同字节，**所有 `AssetArtifacts.json` 清单条目一律由真实 C# 导入器管线生产**（`EditorAssetReimporter` 或受控无头 `--import-artifacts` 模式）；Python `sync-artifacts` 仅消费既有清单执行拉取/推送/校验/GUID 修复，不另写独立音频编码器伪造清单。

---

## D2. 统一 GUID 权威规则与真实生产消费链

### 权威、冲突与衔接规则（`design.md`、`spec.md`、C#、Python 100% 一致）
| 场景 | 统一规则 |
|---|---|
| `CAResources/<src>.meta` 与清单同时存在且 GUID 相同 | **合法 1:1 逻辑绑定**：合并为同一逻辑资产（不报 `E_DUPLICATE_GUID`） |
| `CAResources/<src>.meta` 与清单同时存在且 GUID 不同 | **默认显式拒绝**（`E_ARTIFACT_GUID_MISMATCH`）：正常加载、校验与自动重导**绝不静默覆写**任一方；仅显式修复命令（`cascaded_project.py sync-artifacts --reconcile-guids`）以 `.meta` 为权威修复清单并重算 `importHash` |
| 有本地源、无 `.meta` 首次导入 | 若清单已有该 `productPath` 的合法 `assetGuid` 则沿用；否则生成新 UUID 写入清单（不擅自创建 `.meta`） |
| 后续调用 `EnsureIdentity()` / `AssetAuthoring` 为该源文件创建 `.meta` | **必须先查 `<project>/AssetArtifacts.json` 的 `sourcePath`**，命中则**复用该 `assetGuid`** 写入 `.meta`，杜绝生成第二份冲突 GUID `G2`！ |
| 稀疏检出缺源但 `CAAssets/<productPath>` 存在 | 清单提供 `(assetGuid ↔ productPath)` 权威解析（`ResolvedByGuid`） |
| 稀疏检出残留 `<src>.meta` 但 `<src>` 缺失 | 按 `E_ORPHAN_META` 正常诊断（稀疏检出应将源文件与 `.meta` 一并排除，GUID 由清单承载） |
| 两个无关资产共用同一 GUID | 继续严格报 `E_DUPLICATE_GUID` |

### 工程级身份索引与真实消费端接线
- `AssetIdentityIndex` 新增 `BuildForProject(string projectRoot)`（同时保持既有 `Build(string contentRoot, AssetTargetRoot? rootHint = null)` 兼容，当 `contentRoot` 为 `CAResources` 或 `CAAssets` 且父目录存在 `AssetArtifacts.json` 时自动加载清单桥接），维护明确的双根归属映射：
  - `GuidToSourcePath`（`CAResources/` 相对路径）与 `GuidToProductPath`（`CAAssets/` 相对路径）；
  - `ResolveRuntimeAsset(string guid, string path)`：优先按 `guid` 命中 `CAAssets/` 中实际存在的资产/产物路径（返回 `ResolvedByGuid`），未命中再按 `path` 回退验证（返回 `ResolvedByPathFallback`），确保绝不把源路径误拼到 `CAAssets/`。
- **真实生产消费链全部接线**：
  1. **`SceneAssetStorage.OpenScene` / `AssetDatabase.Load`（`.scene`）**：当工程根可用时，通过 `SceneCodec.ResolveAssetReferences` 结合 `AssetIdentityIndex.BuildForProject` 对实体 `MeshRenderer.MeshGuid`、`ShaderGuid`、`SceneInstance.SourceSceneGuid` 解析并同步内存运行时路径（旧路径失效但 GUID 指向已移动的新 `.mesh` 时，实际渲染与加载真实读取新路径，不静默改写磁盘场景文件）。
  2. **`AssetRef<T>`（`AssetRef.cs`）**：解析优先调用 `ResolveRuntimeAsset(guid, path)`，无源稀疏工程按 GUID 精确解析导入产物。
  3. **`Packages/Audio`（`AudioSceneWorld` / `AudioEngineRuntime`）**：`.cue` 中引用 `.aud` 的双写 `{ guid, path }` 经工程身份索引解析到当前有效 `CAAssets/` 路径。
  4. **`Tools/export_standalone.py`**：导出复制 `.scene`/`.cue`/结构化资产前，借助 `AssetArtifacts.json` 与身份索引解析已移动的 GUID 引用并固化导出副本中的运行时路径（同时保持导出 `CascadedPlayer` **零 `AssetArtifacts.json`** 与零膨胀）。

---

## D3. 可插拔 DDC 缓存契约（`IArtifactCacheBackend`）与强完整性信任边界

在 `Scripting/Managed/Assets/ArtifactCache.cs` 公开：
- `ArtifactCacheKey(string Platform, string AssetGuid, string ImportHash)`（`IsValid()` 白名单校验 `platform` `^[a-z0-9_-]{1,32}$`、规范 UUID、64 位小写 hex `importHash`）。
- `ArtifactCacheFetchStatus`：`Hit` / `Miss` / `IntegrityMismatch` / `Unavailable`。
- `IArtifactCacheBackend : IDisposable`：
  - `string BackendId { get; }`、`bool IsReadOnly { get; }`
  - `bool Exists(ArtifactCacheKey key, CancellationToken ct)`（HTTP 走 `HEAD`，`404 → false`）
  - `ArtifactCacheFetchResult TryFetchToFile(ArtifactCacheKey key, string destinationFullPath, string expectedProductSha256, long expectedSizeBytes, CancellationToken ct)`
  - `bool TryPutFromFile(ArtifactCacheKey key, string sourceProductFullPath, string productSha256, CancellationToken ct, out string diagnostic)`

### 信任边界与组合回退（零自相矛盾）
1. **强制可信预期哈希与大小**：`TryFetchToFile` **要求** `expectedProductSha256` 为合法 64 位小写 hex 且 `expectedSizeBytes >= 0`（来自 `AssetArtifacts.json` 中 `importHash` 匹配的条目）；无合法预期哈希直接拒绝拉取，禁止信任远端自报头！
   - 本地源文件改动为新内容、清单尚无该 `importHash` 记录时：不盲拉 DDC，直接执行本地确定性导入 → 更新清单 → 推送至可写 DDC；其他机器拿到更新后的 `AssetArtifacts.json` 后即具备可信 `(importHash, productSha256, productSizeBytes)`，直接读穿命中 DDC、跳过本地重导！
2. **先流式验签再原子落盘**：写入目标同目录 `.tmp` 时流式计算 SHA-256 并累计字节数（无需整文件驻留内存），核对 `actualSha256 == expectedProductSha256 && actualBytes == expectedSizeBytes`；任一不符立即删除 `.tmp` 返回 `IntegrityMismatch`，目标文件零修改。
3. **`CompositeArtifactCache`（L1 本地 + L2 远端）**：
   - L1 `Hit` → 直接返回；
   - L1 `IntegrityMismatch` → 隔离删除损坏的 L1 缓存文件并记录诊断，自动回退查询 L2；
   - L2 `Hit`（已验签落目标）→ 若 L1 可写则顺带回填 L1；
   - L2 `Unavailable` / `Miss` → 返回对应状态，编辑器仅记录结构化告警、永不崩溃或卡死主线程。
4. **参考 HTTP 缓存服务端（`Tools/artifact_cache_server.py`）**：
   - 纯 Python stdlib `ThreadingHTTPServer`，路由 `/v1/artifacts/<platform>/<guid>/<importHash>` 与 `/healthz`；
   - `GET` 返回字节流 + `X-Content-SHA256`；`HEAD` 返回 `200`/`404` + `Content-Length`/`X-Content-SHA256`；
   - `PUT` 支持幂等（同键同 SHA-256 返回 `200`，同键不同内容返回 `409 Conflict` 防缓存投毒！）、校验 `X-Content-SHA256` 与实际流式哈希一致（不符 `400` 丢弃临时文件）、`--read-only` 返回 `403`、`--max-bytes` 返回 `413`、`--token-env` 常时间 `hmac.compare_digest` 鉴权（未授权 `401`）；
   - `HttpArtifactCache` 仅允许 `http://`/`https://`，禁用跨源重定向泄露 `Authorization` 头（`AllowAutoRedirect = false`），诊断日志严格脱敏不打印 Token。

### 统一配置契约（`EditorProject.json` `artifactCache` + 环境变量优先级）
- 优先级：`CASCADED_ARTIFACT_CACHE_DISABLE=1`（完全关闭远程/共享缓存） > 环境变量覆盖（`CASCADED_ARTIFACT_CACHE_DIR`、`CASCADED_ARTIFACT_CACHE_URL`、`CASCADED_ARTIFACT_CACHE_READONLY=1`） > `EditorProject.json` `artifactCache` > 默认（仅本地 `.cascaded/ddc` 未启用远端）。
- 安全红线：C# `ArtifactCacheConfig.Load`、`Tools/check_assets.py`、`Tools/cascaded_project.py` 共享完全一致的 Schema 校验，拒绝明文密钥键（`token`/`authToken`/`apiKey`/`secret`/`password`/`authorization` → `E_INSECURE_CACHE_CONFIG`）、拒绝 `localDir`/`remoteDir` 落在 `CAResources/`、`CAAssets/` 或 Engine SDK 内、拒绝重复键与非法类型。

---

## D4. 无源稀疏检出全链路解耦与 I2/水合完整生命周期

### 工程根有效性统一口径（4 端一致）
`Editor/Main.cpp`、`EditorService.TryResolveContentRoot`、`ProjectManagerStore.cs` / `ProjectManagerShell.cs` 与 `Tools/cascaded_project.py info` 统一使用相同判定：
- **合法普通工程**：存在 `CAResources/`；
- **合法无源稀疏工程**：`CAResources/` 不存在，但存在 `CAAssets/` 且存在合法的 `EditorProject.json` 或 `AssetArtifacts.json`；
- **非法工程**（空目录 / 不存在 / 残缺无清单）：一律拒绝（exit `1` / `E_ASSET_ROOT`），完整保留 `TestCodeSourceDisplay` ③ 与 `negative_bad_project` 行为。

### 无源初始化解耦（解决 B1）
- 在 `EditorService.cs` 将 `ProjectShaderSession`、`GameScriptCompiler`、`EditorAssetReimporter` 拆分为独立异常隔离块：
  - `GameScriptCompiler` 与 `ProjectInputs` 在 `!Directory.Exists(sourceRoot)` 时进入无源只读态（不建 `FileSystemWatcher(CAResources)`、不枚举 `CAResources/`、使用预编 `GameScripts.dll`，记录明确状态）；
  - `EditorService.TryCollectCSharpSourceFiles` 在合法无源态返回空列表（`return true`），同时保留 `ShaderSourceDisplayProvider` 正常读取 `CAAssets/*.shLib` 虚拟模块并标注 `sourceExists: false`；
  - `Editor/Main.cpp` 在 `--headless` 无 `CAResources/Shaders` 时保留复制 `projectRoot/CAAssets/*.shLib` 与 `CAAssets.shader-manifests/`；
  - `EditorAssetReimporter` 在构造完成且激活后，**显式调度一次启动期 `HydrateMissingArtifacts`**（不依赖脚本换代）；若运行期间 `CAResources/` 目录被恢复，经工程根监听或手动同步自动补挂源目录 Watcher。
- 严格区分四个目录角色：**`projectRoot`**（放 `EditorProject.json` 与 `AssetArtifacts.json`）、**`sourceRoot`**（`CAResources/`，可缺省）、**`effectiveAssetRoot`**（交互模式为 `projectRoot/CAAssets`，无头模式为隔离临时 `CAAssets/`）、**`manifestWritable`**（交互模式或显式 `--write-manifest`/`CASCADED_ASSET_WRITE_MANIFEST=1` 为 `true`，普通 `--headless` 烟测恒为 `false` 保护工作树零污染）。

### I2 删除与水合状态机（解决 B4）
| 触发源 | 状态条件 | 确定性动作 |
|---|---|---|
| 实时 `Watcher.Deleted` | 文件在本地 `asset-import-cache.json` 中存在、且源目录根仍存在、且未在同一防抖批次内被 `Renamed`/新路径同哈希命中 | 延后至 `!Play.Busy` 安全帧边界再次核对源文件仍不存在：① 若 `CAAssets/<prod>` 磁盘哈希 == 缓存 `productSha256`：删除产物、移除本地缓存条目、**并从可写 `AssetArtifacts.json` 原子移除该条目**（重启绝不复活！）；② 若产物被手工改过：保留产物、移除缓存、记 `I2` 诊断 |
| 目录/文件重命名（同防抖批次） | 旧路径 `Deleted` + 新路径 `Created` | 先处理 `Created`（复用旧条目 `assetGuid` 若匹配）、再清理旧镜像产物与旧清单条目，无竞争 |
| 启动或 `fullRescan` 发现源文件不存在 | 条目存在于 `AssetArtifacts.json` | 判定为**稀疏缺源**，绝不触发 `I2` 删除！若本地产物存在且哈希匹配 → `product-only` 只读直通；若本地产物存在但哈希不匹配 → 保护本地文件并发出诊断（不静默覆写）；若本地产物缺失 → 经 DDC 自动水合并验签落盘 |
| 脚本换代（`GameAssembly` 卸载） | 后台重导任务仍在运行 | 通过 per-generation `CancellationTokenSource` 取消并等待退出，不保留旧 ALC 导入器引用 |

---

## D5. 后端只读守卫、资产浏览器统一视图与协议同步

### 后端只读守卫（`Scripting/Managed/Assets/AssetAuthoring.cs`）
- 在实际执行 `CreateEntry` / `RenameEntry` / `MoveEntry` / `DeleteEntry` 前，加载 `<project>/AssetArtifacts.json`：
  - 若目标条目对应某个本地无源（`!File.Exists(CAResources/<sourcePath>)`）的清单产物，或待操作目录（源目录/目标目录）子树内包含任何无源只读产物 → **后端直接拒绝并抛出 `InvalidOperationException`（转为 `E_ASSET_AUTHORING`）**，明确指出受保护的产物路径与缺失的 `sourcePath`；
  - 工程原生资产（`.scene`/`.mat`/`.cue`/`.rml`/`.rcss`）与不含无源只读产物的目录在稀疏工程中保持 100% 正常创作能力。

### `list-assets`、`asset-details`、异步 `asset-authoring` 与 `add-mesh`
1. **`list-assets`（严格保持 `{ path, kind }`）**：
   - 无 `AssetArtifacts.json` 的普通工程：扫描逻辑与输出 **100% 零变更**。
   - 存在 `AssetArtifacts.json` 时，统一扫描与清单投影决策（覆盖 `.tex`、`.mesh`、`.aud` 及自定义导入产物，消除 `.aud` 先出现覆盖问题）：
     * 若绑定源文件在 `CAResources/` 存在：按既有规则展示源文件（`.tex`/`.mesh` 隐藏防重复；`.aud` 在有源 `.wav` 时保持既有展示兼容）；
     * 若绑定源文件**不存在**（稀疏缺源）：在列表统一投影 `productPath` 条目，kind 为 `"texture-artifact"` / `"mesh-artifact"` / `"audio-artifact"` / `"artifact-readonly"`（即使产物本体尚未水合也投影占位条目以便用户可见并点击拉取），并补齐其父目录到 `directories`。
2. **`asset-details`（`PROTOCOL.md 2.7` + `EditorProtocol.cs` + `EditorWeb/src/protocol.ts` 三端逐字同步）**：
   - 明确记录合法例外：对于 `AssetArtifacts.json` 已验证登记但磁盘尚未水合的产物条目，允许返回 `exists: false`（`sourceState: "product-missing"`）；未登记的不存在/非法路径仍严格返回 `E_ASSET_DETAILS`！
   - 纯加法可选字段：`assetGuid`、`sourceState`（`"with-source"` | `"product-only"` | `"product-missing"`）、`cacheStatus`（`"unknown"` | `"hit"` | `"miss"` | `"unavailable"`）、`productPath`、`productExists`、`importHash`、`importerId`、`readOnlyHint`（复用既有 `sourcePath` / `sourceExists`）。
3. **异步 `asset-authoring` 动作（同步扩充 `EditorProtocol.cs` 白名单、`Editor/AssetAuthoring.cs` 与 `protocol.ts`）**：
   - `reimport-artifact`（参数 `path`）：Play 期间拒绝；若为无源只读产物，零写盘返回明确拉源指引（`E_ASSET_AUTHORING`）；若本地含源，入队后台重导器异步执行并立即返回受理结果（完成经主线程 `AssetHotReloadHub` + `assets-changed` 通知）。
   - `sync-artifact`（参数 `path`，可选 `force`）：Play 期间拒绝；按清单键在后台线程异步从 DDC 拉取验签并水合到 `CAAssets/`（绝不阻塞主线程），完成后在主线程安全帧边界发布 `AssetHotReloadHub` 并强制推送 `assets-changed` 触发前端刷新选中详情与缩略图（解决同路径状态切换不刷新问题！）。
4. **`scene-asset-action` `add-mesh` 路由修复**：
   - `EditorService.cs` 与 `EditorSceneDocument.cs`：`.obj` 继续走 `sourceRoot`（既有行为不变）；`.mesh` 路由到 `effectiveAssetRoot`（校验安全相对路径 + `AssetDatabase.Current.ReadMeshTriangles(path)` 可读性），创建实体并从 `AssetArtifacts.json` 填充 `MeshRenderer.MeshGuid`，复用既有代际/Play 守卫与 `EntityLifecycleOp` 单步撤销。
5. **前端（`EditorWeb/src/assets.ts`）**：
   - `#asset-details` 第一项 `<dd>` 严格保持 `details.path`（保护 `TestCefWebPanel`）；新增源-产状态、GUID、导入哈希展示，以及「重新导入」/「从缓存拉取」/无源 `.mesh`「添加到场景」按钮；收到 `assets-changed` 时若当前选中项处于详情打开态则自动重拉详情并刷新缩略图版本。

---

## D6. 无人值守导入生成、CLI 同步与 SDK 分发

1. **受控真实导入生成清单入口**：
   - `CascadedEditor.exe --project <dir> --import-artifacts [--push-cache]`（或 CLI 包装 `Tools/cascaded_project.py import-artifacts --project <dir> [--push]`）：在独立无头进程内加载真实 C# 托管内置导入器（PNG/OBJ）与工程可选包导入器（如 `Packages/Audio`），将 `CAResources/` 真实导入到 `projectRoot/CAAssets/`、原子写入 `<project>/AssetArtifacts.json`、并按需推送到配置的 DDC 后直接退出 `0`（不弹窗、不启 CEF、不修改只读 SDK）。
2. **`Tools/cascaded_project.py sync-artifacts`**：
   - 参数：`--project <dir> [--pull-only] [--push] [--verify] [--force] [--reconcile-guids] [--read-only] [--cache-dir <dir>] [--cache-url <url>]`。
   - 严格校验 `AssetArtifacts.json`、`productSha256`、`productSizeBytes` 与 `ReparsePoint`，支持冷 L1 直测远程 HTTP 缓存服。
3. **只读 Engine SDK 分发**：`Tools/stage_engine_sdk.py` 打包 `Tools/artifact_cache_server.py` 至 `sdk/tools/`，所有测试保持只读 SDK 零写入。
