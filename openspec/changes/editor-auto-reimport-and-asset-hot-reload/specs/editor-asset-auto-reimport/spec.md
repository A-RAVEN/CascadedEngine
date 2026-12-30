# editor-asset-auto-reimport Specification

## Purpose

定义编辑器对非代码/非 Shader 资源的统一自动增量重导入（`CAResources/` → `CAAssets/`）、基于内容哈希的增量缓存与失败旧产物保活、`CAAssets/` 外部改动监听、资产浏览器自动推送刷新，以及安全帧边界热重载（含 Play 期间延后保护与可选包解耦扩展）契约。

## ADDED Requirements

### Requirement: 可扩展的源自动重导入与热重载订阅契约

`Scripting.Managed.Assets` MUST 提供公开、维度无关的 `ISourceAssetReimporter`、`AssetReimportContext`、`AssetReloadEvent` 与 `AssetHotReloadHub` 契约，并在 `AssetTypeCapabilities` 上提供重导入器注册/注销/查询接口，复用既有 `Stage` / `ActivateStage` / `ClearForOwner` 脚本热重载生命周期。引擎 MUST 内置 `.png → .tex` 与 `.obj → .mesh` 自动重导入器；可选包（如 `Packages/Audio` 的 `.wav/.ogg/.mp3/.flac → .aud`、`Packages/RuntimeUI` 的 `.rml`/`.rcss` 重载）与工程渲染管线 MUST 仅通过上述公开契约接入，引擎核心 `Scripting.Managed` MUST NOT 反向依赖任何可选包。注册表 MUST 拒绝空/重复 `ImporterId`、非法扩展名、扩展名冲突及尝试抢占 `.cs`/`.slang`/`.hslang`/`.meta` 的注册。

#### Scenario: 内置 PNG/OBJ 与可选包 Audio 通过同一公开契约注册并在热重载时清理
- **WHEN** 启动宿主查验内置 `.png`/`.obj` 自动重导入器，并由可选包或工程代码在脚本加载期注册 `audio.caau`（`.wav/.ogg/.mp3/.flac → .aud`）与 `AssetHotReloadHub` 订阅，随后触发脚本换代清理上一代 `OwnerInstance`
- **THEN** 激活期内 `FindReimporterForExtension` MUST 分别命中对应导入器且 `AssetHotReloadHub` 投递热重载事件；脚本换代清理后旧程序集注册的自定义导入器与订阅回调 MUST 全部自动注销，内置 `.png`/`.obj` 导入器保持完好

#### Scenario: 拒绝抢占代码/着色器后缀与冲突注册
- **WHEN** 调用方尝试注册处理 `.cs`、`.slang` 或 `.meta` 的 `ISourceAssetReimporter`，或注册与已有导入器扩展名冲突的新导入器
- **THEN** `RegisterReimporter` MUST 抛出 `ArgumentException` 且保持现有注册表不被污染

### Requirement: CAResources 后台防抖监听、内容哈希增量重导入与失败保活旧产物

编辑器打开工程期间 MUST 常驻后台监听 `CAResources/`（自动跳过 `obj/`、`bin/`、`.cascaded/`、`.tmp` 及由 `GameScriptCompiler` 负责的 `.cs`/`.slang`/`.hslang`），对新增、修改（含旁路 `<file>.meta` 导入配置修改）与重命名执行防抖合并，并按 `(importerId, sourceSha256, metaSha256)` 对比工程本地 `<project>/.cascaded/asset-import-cache.json` 执行增量导入：内容与产物均未变化时 MUST 跳过重复导入；需要导入时 MUST 在后台线程原子写盘至 `CAAssets/` 镜像路径（先写 `.tmp` 校验后再原子替换），导入失败（损坏/截断文件或 IO 异常）时 MUST 100% 保留 `CAAssets/` 既有可用产物并在 Console 输出带源路径与原因的诊断，修正保存后 MUST 自动恢复重导入；整个过程 MUST NOT 向只读 Engine SDK 写入任何文件，且自写入产物 MUST NOT 引发重导入死循环。

#### Scenario: 新增、同内容跳过、修改更新与坏文件失败保活及自动恢复
- **WHEN** 保持编辑器进程运行，依次：① 向 `CAResources/Textures/` 写入合法 `Tile.png`；② 以完全相同字节再次覆盖 `Tile.png`；③ 用截断的非法字节覆盖 `Tile.png`；④ 用合法新像素字节再次覆盖 `Tile.png`
- **THEN** ① MUST 自动在 `CAAssets/Textures/Tile.tex` 生成合法 `CATX` 产物且 `asset_reimport_count` 增 1（零死循环）；② MUST 命中哈希缓存且 `asset_reimport_skipped` 增 1、`asset_reimport_count` 不变；③ MUST 递增 `asset_reimport_errors`、在 Console 输出含 `Textures/Tile.png` 的诊断，且磁盘 `CAAssets/Textures/Tile.tex` 保持步骤 ① 的完整旧字节不被截断；④ MUST 自动重导入覆盖为新像素且 `asset_hot_reload_gen` 递增

#### Scenario: 修改音频旁路 .meta 导入设置自动触发 .aud 增量重导入
- **WHEN** 启用 `Packages/Audio` 的工程在编辑器运行期间修改 `CAResources/Audio/Beep.wav.meta` 中的 `import.forceMono` 或 `import.loadMode`
- **THEN** 监听器 MUST 将 `.meta` 变更映射至 `Audio/Beep.wav`，自动重新导入 `CAAssets/Audio/Beep.aud`（原子写盘）并更新其 `CAAU` 文件头字段

#### Scenario: 受追踪源文件删除时的安全镜像清理（保护手工文件）
- **WHEN** 分别删除：① 由自动导入器生成的 `CAResources/Textures/AutoTile.png`（其 `CAAssets/Textures/AutoTile.tex` 哈希与缓存一致）；② 另一个源文件 `CAResources/Textures/HandEdited.png`（其 `CAAssets/Textures/HandEdited.tex` 已被外部手工覆盖为不同字节）
- **THEN** ① 在非试玩安全边界 MUST 清理过期的 `CAAssets/Textures/AutoTile.tex` 并广播删除事件；② MUST 保留被手工修改的 `CAAssets/Textures/HandEdited.tex` 而不误删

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
