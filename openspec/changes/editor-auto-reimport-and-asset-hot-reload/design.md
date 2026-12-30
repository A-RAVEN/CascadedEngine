## Context

在完成 `ASSET-05a`（`CAResources/` 纯源文件与 `CAAssets/` 引擎直用资产彻底分离）、`PROJ-01`/`PROJ-02`（独立外部工程与内置工程管理器）以及 `ASSET-05`（资源类型身份存储策略下放至 `AssetTypeCapabilities`）后，编辑器目前存在明显的体验断层：
- 修改 `.cs` 或 `.slang` 时，`GameScriptCompiler` 会自动防抖监听、后台增量编译并在安全帧边界热重载；
- 修改 `CAResources/` 下的 `.png`/`.obj`/`.wav`（或其 `.meta` 导入设置）或外部编辑 `CAAssets/` 下的 `.rml`/`.rcss`/`.cue`/`.mat` 时，必须手动运行构建命令并点击资产浏览器刷新，已加载的贴图、网格、音效与 UI 也不会自动联动刷新。

同时必须严守引擎两条红线：
1. **接口封装（`AGENTS.md`）**：`Scripting.Managed` 绝对不能引用可选包 `Packages/Audio` 或 `Packages/RuntimeUI`；2D/Empty 工程在未勾选 `Audio`/`RuntimeUI` 时必须零耦合运行；
2. **只读 Engine SDK 与 `I2` 产物安全**：缓存状态只能写入工程本地 `<project>/.cascaded/`，绝不写 Engine SDK；清理删除源文件对应的产物时必须核对导入缓存哈希，绝不误删手工文件或无源资产。

## Goals / Non-Goals

### Goals
1. 建立统一、可扩展的托管侧源资产自动导入契约（`ISourceAssetReimporter`）与主线程热重载事件总线（`AssetHotReloadHub`），复用 `AssetTypeCapabilities` 的脚本热重载隔离机制（`Stage`/`ActivateStage`/`ClearForOwner`）。
2. 在编辑器中实现常驻双根监听与基于 SHA-256 内容哈希的后台增量重导入器 `EditorAssetReimporter`：覆盖内置 `.png → .tex`、`.obj → .mesh` 及可选包注册的 `.wav/.ogg/.mp3/.flac (+ .meta) → .aud`。
3. 后台导入失败时严格保活旧产物并在 Console 输出带源路径与原因的诊断；修正保存后自动恢复。
4. 监听 `CAAssets/` 的外部改动（如 `.rml`/`.rcss`/`.cue`/`.mat`）与自动导入落盘，统一在主线程安全帧边界（避开 `Play.Busy`）执行：推送资产浏览器 `assets-changed`、重载 `AssetDatabase` 中未脏的已加载资产，并通过 `AssetHotReloadHub` 通知音频、RuntimeUI 与工程渲染管线实时刷新画面/声音/界面。
5. 编辑器退出或切换工程时无泄漏取消并等待后台任务结束。

### Non-Goals
- 不触碰 C++ 公共头与 `CA_BIND` 原生接口。
- 不干预 `GameScriptCompiler` 对 `.cs`/`.slang`/`.hslang`/`ShaderProject.json` 的监听与编译。
- 不修改 `PROTOCOL.md` v1 命令集或事件字段结构（复用既有 `assets-changed`）。
- 不实现远程 DDC / 团队产物缓存服务器（归属 `ASSET-06`）。

## Decisions

### D1. 公开可扩展契约（`Scripting/Managed/Assets/AssetReimportCapabilities.cs`）
在 `Scripting.Managed.Assets` 新增两个零业务耦合的公开契约：

1. **自动重导入器注册表（挂载在 `AssetTypeCapabilities` 同一套 `Stage`/`ActivateStage`/`ClearForOwner` 生命周期内）**：
```csharp
public sealed record AssetReimportContext(
    string SourceRoot,
    string AssetRoot,
    string RelativeSourcePath,
    string RelativeProductPath,
    string SourceFullPath,
    string ProductFullPath,
    string MetaFullPath);

public interface ISourceAssetReimporter
{
    string ImporterId { get; }
    IReadOnlyList<string> SourceExtensions { get; }  // 小写带点，如 [".png"]、[".wav",".ogg",".mp3",".flac"]
    string ProductExtension { get; }                 // 小写带点，如 ".tex"、".mesh"、".aud"
    string GetProductRelativePath(string relativeSourcePath);
    /// <summary>在后台工作线程执行：须写至临时文件验证后再原子替换 ProductFullPath。</summary>
    void Import(AssetReimportContext context, CancellationToken ct);
}
```
- `AssetTypeCapabilities.RegisterReimporter(ISourceAssetReimporter reimporter)` / `UnregisterReimporter(string importerId)` / `FindReimporterForExtension(string extension)`：
  - 校验 `ImporterId` 非空且不重复、`SourceExtensions` 非空且每项均合法（禁止注册 `.cs`/`.slang`/`.hslang`/`.meta` 防止抢占 `GameScriptCompiler`）、`ProductExtension` 合法；
  - 同一 `SourceExtension` 不允许两个不同 `ImporterId` 冲突抢占（同 `ImporterId` 在同一非 stage 测试进程内幂等或先注销再注册）；
  - 脚本热重载时自动随 `OwnerInstance` 隔离与卸载旧程序集注册的自定义导入器。
- **内置导入器**：`PngAutoReimporter`（`.png → .tex`，复接 `PngDecoder.Decode` + `Texture2D.Serialize` 原子写盘）与 `ObjAutoReimporter`（`.obj → .mesh`，复接 `ObjParser.Parse` + `Mesh.Serialize` 原子写盘）。
- **可选包导入器**：`Packages/Audio/AudioAutoReimporter.cs`（`.wav/.ogg/.mp3/.flac → .aud`，内部调用 `AudioSourceImporter.ImportFile`，并在 `AudioSourceImporter` 写盘路径确保先写临时文件再原子 `File.Move` 覆盖以保证崩溃/失败不损坏既有 `.aud`），在启用 `Packages/Audio` 的工程初始化期（如 `AudioSceneComponents.Register()` / `AudioAssets.Register()`）调用 `AssetTypeCapabilities.RegisterReimporter(...)`。

2. **主线程安全帧边界热重载总线（`AssetHotReloadHub`）**：
```csharp
public sealed record AssetReloadEvent(
    IReadOnlyList<string> ChangedAssetPaths,  // 相对 CAAssets/ 的规范化路径（使用 '/'）
    IReadOnlyList<string> DeletedAssetPaths,  // 相对 CAAssets/ 的规范化路径
    long Generation);

public static class AssetHotReloadHub
{
    public static long Generation { get; }
    public static IDisposable Subscribe(Action<AssetReloadEvent> handler);
    internal static void PublishOnMainThread(AssetReloadEvent ev);
    internal static void ClearForOwner(long ownerInstance);
}
```
- 订阅自动绑定当前 `GameAssembly.AssetAccessInstance`（若由游戏程序集注册），在脚本热重载切换时自动注销旧程序集回调，杜绝卸载后悬挂委托；
- `PublishOnMainThread` 逐个隔离 `try/catch` 调用订阅者，单个监听者异常不阻断其他子系统刷新并在 Console 打印诊断。

### D2. 双根监听、防抖与内容哈希缓存（`Scripting/Managed/Editor/EditorAssetReimporter.cs`）
线程模型与 `GameScriptCompiler` 完全一致——**后台工作线程绝不碰 GPU / ImGui / `AssetDatabase` / `IScriptHost`**，所有发布与回调仅在主线程 `Host.Tick` 安全间隙执行：

1. **双根 `FileSystemWatcher` 监听**：
   - `sourceWatcher` 监听 `CAResources/`（`IncludeSubdirectories = true`）：
     - 忽略 `obj/`、`bin/`、`.cascaded/`、`.tmp`、`GameScriptCompiler` 专属后缀（`.cs`/`.slang`/`.hslang`）；
     - 收到 `<file>.meta` 改动事件时，自动映射回目标源路径 `<file>`（用于捕获音频/贴图 `.meta` 中 `import` 参数修改触发重导入！）；
     - 任何目录/文件增删改名均标记 `browserDirty = true` 以触发资产浏览器刷新。
   - `assetWatcher` 监听 `CAAssets/`（`IncludeSubdirectories = true`）：
     - 忽略 `.shLib`、`CAAssets.shader-manifests/`、`.tmp`、`obj/`、`bin/`；
     - 屏蔽由本重导入器自己刚刚原子写盘/删除产生的自触发事件（通过短窗口 `(relPath, expectedProductHash)` 自写登记表精确过滤，防止回环！）；
     - 外部编辑 `.rml`/`.rcss`/`.cue`/`.mat`/`.scene` 或手工放置 `.tex`/`.mesh`/`.aud` 均防抖入队为 `ChangedAssetPaths` / `DeletedAssetPaths` 并标记 `browserDirty = true`。
   - `Error` 事件（缓冲区溢出）：标记 `fullRescanRequested = true`，下次防抖到期执行一次只读全量哈希比对自愈。
   - **防抖窗口**：默认 `200 ms`（支持环境变量 `CASCADED_ASSET_WATCH_DEBOUNCE_MS` 在 `[20, 2000]` 调整，方便确定性快速测试；生产默认 `200 ms` 合并编辑器/DCC 的临时保存重命名抖动）。

2. **内容哈希增量缓存（`<project>/.cascaded/asset-import-cache.json`）**：
   - 每条记录保存：`sourceRel -> { importerId, productRel, sourceSha256, metaSha256, productSha256 }`；
   - 文件读取带短重试（应对外部进程短时写锁 `ERROR_SHARING_VIOLATION`，重试 5 次指数退避，超时后推迟到下一防抖周期而不误报坏文件）；
   - 若 `(importerId, sourceSha256, metaSha256)` 均未变 **且** `productFullPath` 存在且哈希等于 `productSha256` → 记入 `reimport_skipped` 并**跳过重复导入**；
   - 否则调用 `reimporter.Import(ctx, ct)` 原子写出新产物，计算新 `productSha256`，更新缓存文件（原子写盘）并将 `productRel` 入队主线程发布队列。
   - **无头隔离模式兼容**：当 `CascadedEditor.exe --headless` 将 `CAAssets/` 镜像至临时目录 `ed-<pid>/CAAssets` 时，缓存文件写于临时目录旁（不污染工作区 `.cascaded/`），但仍完整支持无头自动重导入验证！

3. **源文件删除时的镜像产物安全清理（遵循 `I2` 边界）**：
   - 仅当 `sourceRel` 存在于本导入器的 `asset-import-cache.json` 记录中，且对应 `CAAssets/<productRel>` 存在且其当前 SHA-256 仍等于缓存中记录的 `productSha256`（证明未被人工覆盖或替换）时，才在非 Play 安全边界删除该过期镜像产物并推送 `DeletedAssetPaths`；
   - 若磁盘产物已被手工修改（哈希不符）或从未由自动导入器生成，绝不误删，仅清理缓存条目并记一条温和日志。

### D3. 主线程安全帧边界热重载与 Play 期保护
在 `EditorService` / `ImGuiEditorShell` 的主线程 Tick 中调用 `EditorAssetReimporter.FlushMainThread(playBusy, ...)`:
1. **资产浏览器自动刷新**：若 `browserDirty` 为真，自动重扫当前文件/目录快照并仅在有增删时通过既有 `BroadcastAssetsChangedIfNeeded`（`assets-changed` 事件）推送给前端 CEF 面板，零新增协议字段、零空转轮询开销；
2. **Play 期间延后保护**：若 `playBusy == true`，后台导入的已完成产物不立即覆盖运行中 `AssetDatabase` 注册项、也不执行产物删除和 `AssetHotReloadHub` 发布，而是保留在 `pendingChanged` / `pendingDeleted` 合并集合中；一旦 `playBusy` 恢复 `false`，下一帧安全间隙立即批量应用并清空队列；
3. **非 Play 安全帧边界重载**：
   - 对 `ChangedAssetPaths` 中的 `.tex` / `.mesh`：若 `AssetDatabase.Current.Registry.HasResource(rel)`，调用 `AssetDatabase.Current.Load(rel)`（内部已遵循先解析后释放原则；失败保活旧资产并记录 Console 错误）；
   - 对 `ChangedAssetPaths` 中的 `[GameAsset]`（如 `.mat`/`.cue`/`.mix`）：
     - 若该路径当前正在 `AssetInspector` 中打开且处于 **未保存脏态（Dirty）**，**绝不覆盖用户未保存编辑**，仅在 Console 输出非破坏性提醒；
     - 否则若已加载于 `AssetDatabase`，安全重载并同步刷新 `AssetInspector` 视图；
   - 递增 `AssetHotReloadHub.Generation` 并广播 `AssetReloadEvent(changed, deleted, gen)`：
     - `Packages/Audio`（`AudioSceneWorld` / `AudioEngineRuntime`）：对匹配的 `.aud`/`.cue` 失效/重新解析音频缓冲；
     - `Packages/RuntimeUI`（`RuntimeUiContext`）：订阅 `AssetHotReloadHub`，收到匹配已加载文档或依赖 `.rcss` 的变更时立即触发热重载（不再干等周期轮询，且保留独立播放器无编辑器时的原有轮询回退）；
     - `Samples/Mesh3D` 与 `Samples/PhysicsSandbox3D`：渲染管线在收到匹配 `.tex`/`.mesh` 变更（或 `Generation` 推进）时失效其内部 GPU 纹理/顶点缓冲缓存，下一帧按最新 `AssetDatabase` 字节重建并渲染到 SceneView！

### D4. 诊断读数与停机排空
- `EditorService` 读数与 `ui-query` 新增 6 个只读诊断键：
  - `asset_watch_active`（`0/1`）
  - `asset_reimport_count`（成功自动导入计数）
  - `asset_reimport_skipped`（内容哈希命中跳过计数）
  - `asset_reimport_errors`（导入/重载失败计数）
  - `asset_hot_reload_gen`（`AssetHotReloadHub.Generation`）
  - `asset_last_error`（最近错误摘要或 `-`）
- `EditorAssetReimporter.Dispose()` 在 `EditorService.Shutdown()` 最前阶段调用：先停双根 `FileSystemWatcher`、触发 `CancellationTokenSource.Cancel()`、等待在途后台任务排空（超时上限 3s），确保进程退出零孤儿线程、零文件锁。

## Risks / Trade-offs

- **风险 1（自写入回环导致无限重导入）**：后台导入器向 `CAAssets/` 写出 `.tex`/`.mesh`/`.aud` 会触发 `assetWatcher` 的 `Changed` 事件。
  - **缓解**：写入前将 `(productRel, newProductSha256)` 登记进自写屏蔽表；`assetWatcher` 收到变更若哈希匹配刚登记的自写记录则不重复触发二次导入，仅将 `productRel` 经单次主线程重载事件发布出去，实测确认导入次数严格等于 1（零回环）。
- **风险 2（外部编辑器多步原子保存引发瞬态共享锁或空文件）**：如记事本/VSCode/Photoshop 先截断或先写临时文件再 `MoveFileEx`。
  - **缓解**：200ms 防抖合并 + 读文件 5 次指数退避共享锁重试 + 忽略 `.tmp` 后缀，避免瞬态失败误报。
- **风险 3（`Packages/Audio` 原生 `ca_audio_import_to_caau` 直接写目标路径在失败时可能截断旧 `.aud`）**：
  - **缓解**：在 `AudioSourceImporter.ImportFile`（或 `AudioAutoReimporter`）改为先让原生导入写到 `<dstFull>.<guid>.tmp`，返回 `rc == 0` 且 `ReadHeader` 校验通过后再 `File.Move(tmp, dstFull, overwrite: true)`，失败则清理 `.tmp` 并 100% 保活旧 `.aud`！

## Verification Plan

1. **红态基线**：实施前确认编辑器打开外部工程后向 `CAResources/` 新增/修改 `.png`/`.obj`/`.wav` 不会自动生成/更新 `CAAssets/` 对应产物，也不会触发 `assets-changed` 推送或 `AssetHotReloadHub` 刷新。
2. **托管单测（`Test/GameInputTests` + `AudioPackageTests` + `RuntimeUiPackageTests`）**：
   - `ISourceAssetReimporter` 注册/冲突拦截/禁用源码后缀（`.cs`/`.slang`）/热重载 `Stage`/`ActivateStage`/`ClearForOwner` 清理；
   - `EditorAssetReimporter` 内容哈希增量跳过（同内容重复触碰 `skipped+1`、`reimport+0`）、修改内容触发重导入（`reimport+1`）、损坏 `.png`/`.obj`/`.wav` 失败保活旧产物且修复后自动恢复、`.meta` 修改触发音频重导入、受追踪源文件删除清理镜像产物（且手工篡改哈希的产物受保护不被误删）、Play 期间延后发布并在 Play 停止后生效、自写入零回环；
   - `AssetHotReloadHub` 订阅/异常隔离/热重载清理，及 `RuntimeUiContext` 收到 `.rml`/`.rcss` 事件立即重载。
3. **端到端编辑器双配置双门禁验证**：
   - 在 `Tools/check_external_project.py`（或新增 `Tools/check_asset_hot_reload.py` 并纳入批测）中，保持独立 Engine SDK 打开外部工程进程不重启：
     1. 写入新 `.png` 与 `.obj` 至 `CAResources/` → 自动生成 `CAAssets/` `.tex`/`.mesh`、`asset_reimport_count` 递增、`asset_hot_reload_gen` 递增、资产浏览器自动收到刷新；
     2. 写入损坏 `.png` → `asset_reimport_errors` 递增且旧 `.tex` 字节逐字保持不变；恢复合法新色 `.png` → 自动重导并更新 `.tex`；
     3. 外部编辑 `CAAssets/` 下 `.mat`/`.rml` → `asset_hot_reload_gen` 递增且未脏资产热刷新，脏资产保留未保存编辑；
     4. 验证只读 Engine SDK 零写入不变量与零残留进程/临时文件。
   - 双配置（`RelWithDebInfo` & `Debug`）构建 + `check_interface_encapsulation.py` 0 违规 + `check_editor_launcher.py`（双配置静默 + 双后端真实桌面 `--interactive`）+ `check_project_manager.py`（双配置静默 + 双后端真实桌面 `--interactive`）+ `check_standalone_player.py`（静默）全绿。
