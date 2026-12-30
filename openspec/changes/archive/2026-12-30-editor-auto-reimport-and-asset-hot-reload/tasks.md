# Tasks — ASSET-07 (`editor-auto-reimport-and-asset-hot-reload`)

## 1. 红态基线验证
- [x] 1.1 确认当前编辑器运行期间向 `CAResources/` 新增/修改 `.png`/`.obj`/`.wav` 不会自动生成或更新 `CAAssets/` 产物，外部编辑 `CAAssets/` 资产也不会自动推送 `assets-changed` 或通知已加载资源热重载。

## 2. 可扩展自动重导入与热重载订阅契约
- [x] 2.1 在 `Scripting/Managed/Assets/AssetReimportCapabilities.cs` 新增公开 `AssetReimportContext`、`ISourceAssetReimporter`、`AssetReloadEvent` 与 `AssetHotReloadHub`（`PublishOnMainThread`/`ClearForOwner`/`ClearAll` 严格保持 `internal`，订阅无条件绑定 `GameAssembly.AssetAccessInstance`；在 `GameAssembly.ReloadCore` 与 `ShutdownCore` 清理订阅防 ALC 泄漏；在 `Scripting/Managed/Scripting.Managed.csproj` 将 `AudioPackageTests`/`RuntimeUiPackageTests` 纳入 `<InternalsVisibleTo>`）。
- [x] 2.2 在 `Scripting/Managed/Assets/AssetTypeCapabilities.cs` 集成重导入器注册表（`RegisterReimporter`、`UnregisterReimporter`、`FindReimporterForExtension`、`ReimporterSnapshot`），校验非法/冲突扩展名与禁止抢占 `.cs`/`.slang`/`.hslang`/`.meta`，并接入 `Stage` / 原子 `ActivateStage` / `ClearForOwner`。
- [x] 2.3 在 `Scripting/Managed/Assets/Importers/BuiltInAutoReimporters.cs` 实现内置原子写盘 `PngAutoReimporter`（`.png → .tex`）与 `ObjAutoReimporter`（`.obj → .mesh`），默认注册为内置重导入器。

## 3. 可选包与示例管线解耦接入
- [x] 3.1 加固 `Packages/Audio/AudioSourceImporter.cs` 的 `ImportFile`：先 `Directory.CreateDirectory(Path.GetDirectoryName(dstFull))`，写出 `<dstFull>.<guid>.tmp` 并校验 `ReadHeader` 后再原子 `File.Move` 覆盖，防止失败时损坏既有 `.aud`。
- [x] 3.2 新增 `Packages/Audio/AudioAutoReimporter.cs`（`.wav/.ogg/.mp3/.flac → .aud`），在音频包注册入口登记至 `AssetTypeCapabilities`；在 `AudioEngineRuntime` 增加 `.aud` 剪辑缓存失效（`UnloadClip`）并由 `AudioSceneWorld` 订阅 `AssetHotReloadHub` 同步刷新 `identityIndex` 与音频缓冲。
- [x] 3.3 在 `Packages/RuntimeUI/RuntimeUiContext.cs` 接入 `AssetHotReloadHub` 订阅，收到匹配的 `.rml`/`.rcss` 变更时立即标记并重载受影响文档（保留独立播放器无编辑器时的原有轮询回退）。
- [x] 3.4 在 `Samples/Mesh3D` `SceneRenderer` 订阅 `AssetHotReloadHub`（并在 `Dispose()` 注销）失效变更 `.mesh` 的 `meshCache` 使 GPU 缓冲实时重建；在 `Samples/PhysicsSandbox3D` 注册 `AudioAutoReimporter` 联动音频与 RuntimeUI 热刷新。

## 4. 双根监听、内容哈希增量后台管线与安全帧边界发布
- [x] 4.1 在 `Scripting/Managed/Assets/AssetDatabase.cs` 新增 `internal TryReloadGameAssetInPlace(string path)` 原地更新 `GameResourceSlot.Payload` 与 `Revision`（保活 `AssetHandle<T>` 与 `MeshView`）；在 `Scripting/Managed/Editor/AssetInspector.cs` 新增扫描全量 `documents` 字典的 `TryReloadExternal`（脏文档跳过并提示，干净文档关闭重载并按需重选刷新 UI）。
- [x] 4.2 新增 `Scripting/Managed/Editor/EditorAssetReimporter.cs`：仅在 `ImGuiShellEnabled && !ProjectManagerShell.Enabled` 启动双根 `FileSystemWatcher`（`64KB` 缓冲、防抖合并、`.meta` 映射源路径、`RenamedEventArgs` 双路径与目录级前缀匹配、共享锁重试、溢出全量自愈扫描、实时动态查表、2s TTL 自写屏蔽表）、SHA-256 增量缓存（交互落 `<project>/.cascaded/`、无头落临时目录旁、只读 SDK 零写入）、失败保活旧产物与先释放注册再删除的 `I2` 安全镜像清理。
- [x] 4.3 将 `EditorAssetReimporter` 接入 `EditorService` 与 `ImGuiEditorShell` 生命周期：在主线程安全帧边界（`!Play.Busy`）仅增删改名且有客户端/快照时广播既有 `assets-changed` 刷新资产浏览器、执行原地 `[GameAsset]` 与 `.tex`/`.mesh` 重载、广播 `AssetHotReloadHub`，并在 `Shutdown()` 干净停止监听与排空后台任务；将 6 个诊断键接入 `ImGuiEditorShell.WriteBlock()`（含 `CurrentStateKey()`）与 `AgentShellSnapshot()`（覆盖 `ui-query`）。

## 5. 单元、端到端双配置与双门禁验证
- [x] 5.1 在 `Test/GameInputTests/Program.cs`、`Test/Audio/AudioPackageTests/`、`Test/RuntimeUI/RuntimeUiPackageTests/` 补充单测：覆盖重导入器注册/冲突/热重载清理、内容哈希增量跳过、坏文件保活与恢复、`.meta` 修改重导入、目录/文件重命名与安全镜像删除（含手工文件保护）、Play 延后发布、全量 `documents` 脏资产保护（含非激活页签脏文档）与 `RuntimeUI`/Audio 热重载。
- [x] 5.2 在 `Tools/check_external_project.py` 补充仓库外只读 SDK 端到端测试：编辑器保持运行期间验证 `.png`/`.obj` 自动重导入、同内容跳过、坏文件保活与恢复、`CAAssets/` 外部改写热重载、只读 SDK 零写入与零进程/临时文件泄漏。
- [x] 5.3 前台执行 `python build.py --config RelWithDebInfo` 与 `python build.py --config Debug`，确认零编译错误且 `CA_BIND` 绑定指纹零变动。
- [x] 5.4 运行全量双门禁验收：`GameInputTests`、`CoreTests`（双配置）、`AudioPackageTests`、`RuntimeUiPackageTests`、`check_interface_encapsulation.py`（双配置 0 违规）、`check_assets.py`（全仓示例）、`python -O -B Tools/check_external_project.py`（双配置）、`python -O -B Tools/check_editor_launcher.py`（双配置静默 + 双后端真桌面 `--interactive`）、`python -O -B Tools/check_project_manager.py`（双配置静默 + 双后端真桌面 `--interactive`）与 `python -O -B Tools/check_standalone_player.py`（静默）。
- [x] 5.5 记录 `evidence/verification.md`，同步更新 `docs/ROADMAP.md` 与 `docs/testing.md`，归档合并规范并独立提交。
