# editor-asset-auto-reimport Specification

## Purpose

定义编辑器对非代码/非 Shader 资源的统一自动增量重导入（`CAResources/` → `CAAssets/`）、基于内容哈希的增量缓存与失败旧产物保活、`CAAssets/` 外部改动监听、资产浏览器自动推送刷新，以及安全帧边界热重载（含 Play 期间延后保护与可选包解耦扩展）契约。
## Requirements
### Requirement: 可扩展的源自动重导入与热重载订阅契约

`Scripting.Managed.Assets` MUST 提供公开、维度无关的 `ISourceAssetReimporter`（含默认成员 `ImporterVersion => 1`、`TargetPlatform => "any"`、`IsDeterministicForSharedCache => true`）、`AssetReimportContext`、`AssetReloadEvent` 与 `AssetHotReloadHub` 契约，并在 `AssetTypeCapabilities` 上提供重导入器注册/注销/查询接口，复用既有 `Stage` / `ActivateStage` / `ClearForOwner` 脚本热重载生命周期（脚本换代时 MUST 取消并等待退出旧代后台导入任务防止 ALC 泄漏）。引擎 MUST 内置 `.png → .tex` 与 `.obj → .mesh` 自动重导入器；可选包与工程渲染管线 MUST 仅通过公开契约接入，引擎核心 `Scripting.Managed` MUST NOT 反向依赖任何可选包。注册表 MUST 拒绝空/重复 `ImporterId`、非法扩展名、扩展名冲突及尝试抢占 `.cs`/`.slang`/`.hslang`/`.meta` 的注册。

#### Scenario: 导入器版本或平台变更立即失效旧缓存且脚本换代安全取消
- **WHEN** 导入器提升 `ImporterVersion` 或切换 `TargetPlatform`，或在后台导入期间触发脚本换代
- **THEN** 本地增量缓存 MUST 失效并重新计算 `importHash`；旧代后台任务 MUST 经取消令牌安全终止且不保留旧程序集引用

### Requirement: CAResources 后台防抖监听、内容哈希增量重导入与失败保活旧产物

编辑器打开工程期间 MUST 支持完整工程与无源稀疏检出两种模式：存在 `CAResources/` 时常驻后台监听并跳过 `obj/`、`bin/`、`.cascaded/`、`.tmp` 与 `.cs`/`.slang`/`.hslang`，`CAResources/` 缺失时 MUST NOT 擅自创建空目录且启动期显式触发 `HydrateMissingArtifacts`。增量对比 MUST 按 `(importerId, importerVersion, platform, sourceSha256, metaSha256)` 与本地缓存及 `<project>/AssetArtifacts.json` 对账：存在匹配清单预期哈希且配置了 `IArtifactCacheBackend` 时优先读穿验签跳过本地重导；本地导入成功时原子更新 `CAAssets/` 产物、本地缓存及（在可写非默认无头隔离模式下）`<project>/AssetArtifacts.json` 并按需推送可写 DDC。对于 `I2` 镜像清理：仅对实时 `FileSystemWatcher` 观测到的本地曾存在源文件删除执行（防抖合并目录重命名、非 Play 边界复核仍缺失、产物哈希匹配时同步删除 `CAAssets/` 产物与可写 `AssetArtifacts.json` 条目以防重启复活，手工改过则保留）；启动与 `fullRescan` 遇到清单已登记的稀疏缺源产物 MUST 视为只读保留绝不误删，且水合不静默覆写已被手工修改的本地产物。

#### Scenario: 实时删除同步清理清单防止重启复活，而稀疏缺源与手工修改均受保护
- **WHEN** ① 本地导入 `A.png → A.tex` 并推送 DDC 后实时删除 `A.png` 再重启编辑器；② 另一个在 `AssetArtifacts.json` 登记的 `B.png → B.tex` 处于稀疏缺源态并触发 `fullRescan`；③ 产物 `C.tex` 被手工改写后触发启动水合
- **THEN** ① 实时删除 `A.png` MUST 在安全边界同时删除 `A.tex` 并从 `AssetArtifacts.json` 移除该条目，重启后 `A.tex` MUST NOT 被复活；② 稀疏缺源的 `B.tex` MUST 完整保留；③ 手工修改的 `C.tex` MUST 不被自动水合静默覆盖并输出诊断

### Requirement: CAAssets 外部改动监听、资产浏览器自动刷新与安全帧边界热重载

编辑器 MUST 同时监听 `CAAssets/` 下非 `.shLib` 资产的外部修改与新增（如 `.rml`/`.rcss`/`.cue`/`.mat` 及重导入落盘的 `.tex`/`.mesh`/`.aud`），并在引擎主线程安全帧边界完成以下动作：
1. 自动通过既有 `assets-changed` 事件推送变更以实时刷新资产浏览器（无需用户手动点击刷新，不破坏 `PROTOCOL.md` v1 契约）；
2. 对 `AssetDatabase` 中已加载的 `.tex`/`.mesh` 与未处于未保存脏态的 `[GameAsset]` 安全重载（先解析后替换；若该资产正在 `AssetInspector` 中被编辑且处于脏态，MUST 保留用户的未保存修改并发出非破坏性提示）；
3. 通过 `AssetHotReloadHub` 广播 `AssetReloadEvent`，使已订阅的 `Packages/Audio`、`Packages/RuntimeUI`（`.rml`/`.rcss`）与工程渲染管线实时刷新运行态缓存；
4. 试玩期间（`Play.Busy`）MUST 延后所有运行态资产替换、热重载广播与产物删除，待停止试玩后的下一个安全帧边界统一生效；编辑器退出或切换工程时 MUST 干净停止监听、取消并排空后台导入任务。

#### Scenario: 试玩期间延后重载并在停止试玩后自动生效
- **WHEN** 编辑器处于试玩状态（`Play.Busy == true`）时在磁盘修改 `CAResources/Textures/Tile.png` 与 `CAAssets/UI/Hud.rml`，随后点击停止试玩
- **THEN** 试玩进行期间 `asset_hot_reload_gen` MUST 保持冻结、正在运行的试玩资源不被撕裂或删除；停止试玩后 MUST 在主线程安全帧边界自动发布待决重载事件、`asset_hot_reload_gen` 递增且最新资源生效

#### Scenario: 外部编辑正在 Inspector 中修改的脏资产不丢失未保存改动
- **WHEN** 用户在 `AssetInspector` 中修改 `Materials/Gold.mat` 的字段但尚未保存（Dirty），此时外部进程改写磁盘上的 `CAAssets/Materials/Gold.mat`
- **THEN** 编辑器 MUST 保留 `AssetInspector` 中当前未保存的内存字段不被外部改写覆盖，并在 Console 输出明确提示；对未打开或干净态的 `.mat`/`.rml`/`.rcss` 则自动完成热刷新

