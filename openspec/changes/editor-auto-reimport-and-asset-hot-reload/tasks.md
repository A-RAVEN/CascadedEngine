# Tasks — ASSET-07 (`editor-auto-reimport-and-asset-hot-reload`)

## 1. 红态基线验证
- [ ] 1.1 确认当前编辑器运行期间向 `CAResources/` 新增/修改 `.png`/`.obj`/`.wav` 不会自动生成或更新 `CAAssets/` 产物，外部编辑 `CAAssets/` 资产也不会自动推送 `assets-changed` 或通知已加载资源热重载。

## 2. 可扩展自动重导入与热重载订阅契约
- [ ] 2.1 在 `Scripting/Managed/Assets/AssetReimportCapabilities.cs` 新增公开 `AssetReimportContext`、`ISourceAssetReimporter`、`AssetReloadEvent` 与 `AssetHotReloadHub`（支持主线程发布、单订阅者异常隔离与按 `OwnerInstance` 随脚本热重载自动注销）。
- [ ] 2.2 在 `Scripting/Managed/Assets/AssetTypeCapabilities.cs` 集成重导入器注册表（`RegisterReimporter`、`UnregisterReimporter`、`FindReimporterForExtension`、`ReimporterSnapshot`），校验非法/冲突扩展名与禁止抢占 `.cs`/`.slang`/`.hslang`/`.meta`，并接入 `Stage`/`ActivateStage`/`ClearForOwner`。
- [ ] 2.3 在 `Scripting/Managed/Assets/Importers/BuiltInAutoReimporters.cs` 实现内置原子写盘 `PngAutoReimporter`（`.png → .tex`）与 `ObjAutoReimporter`（`.obj → .mesh`），默认注册为内置重导入器。

## 3. 可选包与示例管线解耦接入
- [ ] 3.1 加固 `Packages/Audio/AudioSourceImporter.cs` 的 `ImportFile` 改为先写临时文件并校验 `ReadHeader` 后再原子 `File.Move` 覆盖，防止失败时损坏既有 `.aud`。
- [ ] 3.2 新增 `Packages/Audio/AudioAutoReimporter.cs`（`.wav/.ogg/.mp3/.flac → .aud`），在音频包注册入口自动登记至 `AssetTypeCapabilities`，并在 `AudioSceneWorld` / `AudioEngineRuntime` 订阅 `AssetHotReloadHub` 以失效/重载变更的 `.aud` 与 `.cue`。
- [ ] 3.3 在 `Packages/RuntimeUI/RuntimeUiContext.cs` 接入 `AssetHotReloadHub` 订阅，收到匹配的 `.rml`/`.rcss` 变更时立即标记并重载受影响文档（同时保留无编辑器独立播放器模式下的原有轮询回退）。
- [ ] 3.4 在 `Samples/Mesh3D` 与 `Samples/PhysicsSandbox3D` 注册音频重导入器（如启用）并响应 `AssetHotReloadHub` 失效其 GPU 纹理/网格缓存，使编辑器 SceneView 实时呈现更新。

## 4. 双根监听、内容哈希增量后台管线与安全帧边界发布
- [ ] 4.1 新增 `Scripting/Managed/Editor/EditorAssetReimporter.cs`：实现 `CAResources/` 与 `CAAssets/` 双根 `FileSystemWatcher` 监听（防抖合并、`.meta` 映射源路径、共享锁重试、缓冲区溢出全量自愈扫描、屏蔽 `GameScriptCompiler` 后缀与自写回环）、SHA-256 增量缓存（落 `<project>/.cascaded/asset-import-cache.json`，无头模式落临时目录旁、只读 SDK 零写入）、失败保活旧产物与 `I2` 安全哈希核验镜像删除。
- [ ] 4.2 将 `EditorAssetReimporter` 接入 `EditorService` 与 `ImGuiEditorShell` 生命周期：在主线程安全帧边界（`!Play.Busy`）自动推送既有 `assets-changed` 刷新资产浏览器、重载 `AssetDatabase` 中未脏的 `.tex`/`.mesh`/`[GameAsset]`（保护 `AssetInspector` 脏文档不丢未保存编辑）、广播 `AssetHotReloadHub`，并在 `Shutdown()` 干净停止监听与排空后台任务。
- [ ] 4.3 在 `EditorService` 读数与 `ui-query` 暴露 `asset_watch_active`、`asset_reimport_count`、`asset_reimport_skipped`、`asset_reimport_errors`、`asset_hot_reload_gen`、`asset_last_error` 诊断字段。

## 5. 单元、端到端双配置与双门禁验证
- [ ] 5.1 在 `Test/GameInputTests/Program.cs`、`Packages/Audio/Tests/`、`Packages/RuntimeUI/Tests/` 补充单测：覆盖重导入器注册/冲突/热重载清理、内容哈希增量跳过、坏文件保活与恢复、`.meta` 修改重导入、安全镜像删除与手工文件保护、Play 延后发布、脏资产保护与 `RuntimeUI`/Audio 热重载。
- [ ] 5.2 在 `Tools/check_external_project.py`（及/或独立静默验收脚本 `Tools/check_asset_hot_reload.py`）补充仓库外只读 SDK 端到端测试：编辑器保持运行期间验证 `.png`/`.obj` 自动重导入、坏文件保活与恢复、`CAAssets/` 外部改写热重载、只读 SDK 零写入与零进程/临时文件泄漏。
- [ ] 5.3 前台执行 `python build.py --config RelWithDebInfo` 与 `python build.py --config Debug`，确认零编译错误且 `CA_BIND` 绑定指纹零变动。
- [ ] 5.4 运行全量双门禁验收：`GameInputTests`、`CoreTests`（双配置）、`AudioPackageTests`、`RuntimeUiPackageTests`、`check_interface_encapsulation.py`（双配置 0 违规）、`check_assets.py`（全仓示例）、`python -O -B Tools/check_external_project.py`（双配置）、`python -O -B Tools/check_editor_launcher.py`（双配置静默 + 双后端真桌面 `--interactive`）、`python -O -B Tools/check_project_manager.py`（双配置静默 + 双后端真桌面 `--interactive`）与 `python -O -B Tools/check_standalone_player.py`（静默）。
- [ ] 5.5 记录 `evidence/verification.md`，同步更新 `docs/ROADMAP.md` 与 `docs/testing.md`，归档合并规范并独立提交。
