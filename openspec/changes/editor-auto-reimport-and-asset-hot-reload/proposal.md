## Why

目前编辑器仅在保存 `.cs` 与 `.slang` 时通过 `GameScriptCompiler` 自动后台编译并热重载，而对于非代码/非 Shader 的通用资源——包括 `CAResources/` 下的贴图（`.png`）、模型（`.obj`）、音频源（`.wav`/`.ogg`/`.mp3`/`.flac` 及其 `.meta` 导入配置）以及 `CAAssets/` 下的外部编辑资产（`.rml`/`.rcss`/`.cue`/`.mat` 等）——均缺乏统一的后台自动增量重导入、资产浏览器自动推送刷新与安全帧边界热重载闭环。随着独立外部工程（`PROJ-01`）与内置工程管理器（`PROJ-02`）已上线，补齐通用资源自动刷新是日常编辑器开发体验的最后一块核心拼图。

## What Changes

- **可扩展源自动导入与热重载订阅契约**：在 `Scripting/Managed/Assets/` 新增公开、维度无关的 `ISourceAssetReimporter`、`AssetReimportContext`、`AssetReloadEvent` 与 `AssetHotReloadHub`（复用 `AssetTypeCapabilities` 的 `Stage`/`ActivateStage`/`ClearForOwner` 脚本热重载生命周期），使内置导入器与可选包（`Packages/Audio`、`Packages/RuntimeUI`）及工程渲染管线无需引擎核心反向依赖即可统一参与自动导入与热刷新。
- **内置 PNG / OBJ 与可选包 Audio 自动重导入器**：
  - 在 `Scripting/Managed/Assets/Importers/` 提供基于 `PngDecoder`/`Texture2D` 与 `ObjParser`/`Mesh` 的内置原子写盘自动重导入器（`.png` → `.tex`、`.obj` → `.mesh`）；
  - 在 `Packages/Audio` 提供 `AudioAutoReimporter`（`.wav`/`.ogg`/`.mp3`/`.flac` 及其 `.meta` → `.aud`，复接 `AudioSourceImporter.ImportFile`），由启用音频包的工程通过公开契约注册（零侵入引擎核心与无音频工程）。
- **双根监听与基于内容哈希的增量后台管线（`EditorAssetReimporter`）**：
  - 常驻监听 `CAResources/` 与 `CAAssets/`（过滤 `.cs`/`.slang`/`.shLib`/`obj`/`bin`/`.tmp`/`.cascaded/`，与 `GameScriptCompiler` 零干扰），支持防抖合并与 `FileSystemWatcher` 缓冲区溢出自愈扫描；
  - 将 `(sourceHash, metaHash, importerId, productHash)` 缓存写入工程本地 `<project>/.cascaded/asset-import-cache.json`（只读 Engine SDK 零写入），相同内容零重复导入并屏蔽自写入回环；
  - 后台原子写盘（`<product>.<guid>.tmp` → 校验 → `File.Move` 覆盖），坏文件或 IO 错误绝不损坏旧产物并在 Console 输出精确诊断，修复保存后自动重试恢复；
  - 遵循 `I2`（`source-output-retirement`）安全边界：当受追踪源文件被删除时，仅在 `.cascaded/asset-import-cache.json` 命中且磁盘产物哈希与最近自动导入一致时才移除过期镜像产物，绝不误删手工资产或无源产物。
- **安全帧边界热重载与资产浏览器自动推送**：
  - 在主线程安全帧边界（`ImGuiEditorShell` / `EditorService` Tick）应用重载事件：更新 `AssetDatabase` 已加载的 `.tex`/`.mesh` 与未脏的 `[GameAsset]`（保护正在 `AssetInspector` 中编辑的脏文档不丢失未保存改动），广播既有 `assets-changed` 事件驱动资产浏览器实时刷新，并经 `AssetHotReloadHub` 通知订阅方（`Packages/Audio` 刷新缓存、`Packages/RuntimeUI` 立即重载变更的 `.rml`/`.rcss`、`Samples/Mesh3D` 与 `Samples/PhysicsSandbox3D` 失效并重建对应 GPU 纹理/网格缓存）；
  - 严格遵守试玩边界：试玩期间（`Play.Busy`）延后所有运行态资产替换与产物删除，停止试玩后自动按队列在安全帧边界统一生效；
  - 编辑器退出或切换工程时干净取消并排空后台导入任务，零孤儿线程、零文件句柄占用。
- **可观测诊断与全量双门禁测试**：在 `EditorService` 读数与 `ui-query` 暴露只读运行态计数（`asset_watch_active`、`asset_reimport_count`、`asset_reimport_skipped`、`asset_reimport_errors`、`asset_hot_reload_gen`、`asset_last_error`），并新增端到端自动重导入与热刷新回归验证（含外部工程与双后端场景）。

## Non-goals

- 不修改任何 C++ 原生接口或 `CA_BIND` 绑定指纹（全部新增契约与监听管线位于托管层 `Scripting.Managed` 与可选包）。
- 不替代或重构现有 `.cs` / `.slang` 的 `GameScriptCompiler` 热编译链路（两者按扩展名严格分域、互不抢占）。
- 不引入新的网络协议命令或修改 `PROTOCOL.md` v1 既有事件结构（直接复用既有 `assets-changed` 事件）。
- 不引入第三方图片/模型解码库（沿用内置纯 C# `PngDecoder` / `ObjParser` 与可选包 `Packages/Audio` 的 `miniaudio` 解码），不实现远程 DDC 拉取（归属 `ASSET-06`）。

## Capabilities

### New Capabilities
- `editor-asset-auto-reimport`: 定义编辑器对非代码/非 Shader 资源的统一自动增量重导入（`CAResources/` → `CAAssets/`）、内容哈希缓存、失败保活旧产物、`CAAssets/` 外部改动监听、资产浏览器自动刷新与安全帧边界热重载（含 Play 期延后）的完整契约与验收标准。

### Modified Capabilities
<!-- 复用既有 assets-changed 协议事件与 CAResources/CAAssets 目录契约，无需修改既有主规范要求 -->

## Impact

- **受影响代码**：
  - `Scripting/Managed/Assets/`：`AssetReimportCapabilities.cs`（`ISourceAssetReimporter`、`AssetReimportContext`、`AssetReloadEvent`、`AssetHotReloadHub`）、`Importers/BuiltInAutoReimporters.cs`；
  - `Scripting/Managed/Editor/`：`EditorAssetReimporter.cs`、`EditorService.cs`、`ImGuiEditorShell.cs`、`AssetInspector.cs`；
  - `Packages/Audio/`：`AudioAutoReimporter.cs`、`AudioSourceImporter.cs`、`AudioEngineRuntime.cs`、`AudioSceneWorld.cs`；
  - `Packages/RuntimeUI/`：`RuntimeUiContext.cs`（接入可选 `AssetHotReloadHub` 订阅）；
  - `Samples/Mesh3D/`（`SceneRenderer` 响应 `.mesh` 热重载失效 GPU 缓存）与 `Samples/PhysicsSandbox3D/`（注册 `AudioAutoReimporter` 并联动音频/UI 热刷新）；
  - `Scripting/Managed/Scripting.Managed.csproj`（将 `AudioPackageTests` 与 `RuntimeUiPackageTests` 纳入 `<InternalsVisibleTo>` 以保持 `PublishOnMainThread` 为 `internal`）；
  - `Test/GameInputTests/Program.cs`、`Test/Audio/AudioPackageTests/`、`Test/RuntimeUI/RuntimeUiPackageTests/`、`Tools/check_external_project.py`。
- **依赖方向与封装**：`Scripting.Managed` 零依赖 `Packages/Audio` 与 `Packages/RuntimeUI`；可选包单向通过公开 `Scripting.Managed.Assets` 契约注册导入器与订阅重载事件，严格遵守 `AGENTS.md` 接口封装红线。
