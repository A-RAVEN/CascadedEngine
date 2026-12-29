## 1. `.gitignore` 精准化与双根静态校验守卫

- [ ] 1.1 [US1] 更新根 `.gitignore`：移除无锚整目录忽略 `CAAssets`，保留仓库根 `/CAAssets/`（测试探针 `.res`）并精准忽略各工程 `CAAssets/` 机器产物（`**/CAAssets/**/*.shLib`、`**/CAAssets/**/*.aud`、`**/CAAssets/**/*.tex`、`**/CAAssets/**/*.mesh`、`**/CAAssets/**/*.res`、`CAAssets.shader-manifests/`），允许工程 `CAAssets/` 内的 `.scene`/`.cue`/`.mix`/`.mat`/`.rml`/`.rcss` 受 Git 追踪。
- [ ] 1.2 [US1] 扩展 `Tools/check_assets.py`：同时校验 `<project>/CAAssets`（引擎资产 GUID 唯一性、双写引用有效性及禁止纯源文件 `.cs`/`.slang`/`.wav`/`.obj`/`.meta` 混入）与 `<project>/CAResources`（源 `.meta` 合法性及禁止运行时资产 `.scene`/`.cue`/`.mix`/`.mat`/`.rml`/`.rcss`/`.aud`/`.shLib` 混入）。

## 2. 音频 `.aud` 直引无源运行与示例资产迁移

- [ ] 2.1 [US3] 更新 `Packages/Audio/AudioSourceImporter.cs`、`AudioEngineRuntime.cs` 与 `AudioSceneWorld.cs`（严格保持既有 `(contentRoot, productRoot, ...)` 参数顺序并允许 `contentRoot == null`）：支持 `.cue` 从 `productRoot` 优先读取并直接引用 `.aud` 产物（无 `CAResources/` 时直接加载；开发期若 `.aud` 缺失且 `contentRoot` 存在同名源音频则自动导入），保留旧 `.wav` 键名向后兼容。
- [ ] 2.2 [US1][US3] 迁移 `Samples/PhysicsSandbox3D`、`Samples/Mesh3D` 与 `Samples/Ecs`：将 `Scenes/Sandbox.scene`、`Audio/*.cue`（改引 `Audio/*.aud`）、`UI/SandboxHud.rml`、`UI/SandboxHud.rcss`、`Triangle.scene` 与 `Movement.scene`（同步 `Test/EcsGame/EcsGame.csproj`）归位至各自工程 `CAAssets/` 并从 `CAResources/` 移除；更新 `Samples/PhysicsSandbox3D/build.py` 通过 `ctypes` 调用 `CascadedAudioNative.dll` 的 `ca_audio_import_to_caau` 自动将 `CAResources/Audio/*.wav` 导入为 `CAAssets/Audio/*.aud`；更新 `SandboxProject.cs` 以 `scene.ContentRoot`（即 `CAAssets/`）作为唯一运行时根目录。
- [ ] 2.3 [P] [US3] 在 `Test/Audio/AudioPackageTests/Program.cs` 中补充无 `CAResources/` 条件下直接通过 `CAAssets/` 播放 `.cue` → `.aud` 的回归用例，并同步 `TestSamplePhysicsSandboxCuesDecodeAndAudible` 读取 `Samples/PhysicsSandbox3D/CAAssets/Audio/*.cue`。

## 3. 编辑器双根架构与资产创建/浏览分流

- [ ] 3.1 [US2] 在 `Scripting/Managed/Assets/AssetTypeCapabilities.cs` 的 `AssetCreatorDescriptor` 新增可选 `AssetTargetRoot TargetRoot = AssetTargetRoot.RuntimeAssets`（保留 7 参数转发构造函数确保二进制兼容）；为 `CSharpScriptCreator` 与 `ShaderCreator` 标记 `SourceFiles`，其余引擎资产创建器默认 `RuntimeAssets`，`FolderCreator` 跟随父目录归属根。
- [ ] 3.2 [US2] 更新 `Scripting/Managed/Editor/EditorService.cs`、`EditorSceneDocument.cs`、`AssetAuthoring.cs`、`AssetDisplay.cs`、`ImGuiEditorShell.cs` 与 `Scripting/Managed/Assets/AssetRef.cs`：清晰分离 `AssetRoot`（`CAAssets/`）与 `SourceRoot`（`CAResources/`），保持既有无前缀双根合并视图与 `IsProductKind` 契约，通过 `ResolveOwningRoot` 支持 `asset-details`/`asset-authoring`/`.scene`（`assetRoot`）与 `.obj`/`.png`（`sourceRoot`），并在跨根目录创建时自动建父目录。
- [ ] 3.3 [US2] 更新 `Editor/main.cpp`：修正 `--headless` 模式，镜像拷贝既有 `projectRoot/CAAssets` 中非 `.shLib` 持久资产（或连同旁路 `CAAssets.shader-manifests/`）到临时工作区运行无头校验，避免空目录遮蔽 `CAAssets/Scenes/*.scene` 且不污染真实工作区。

## 4. 既有测试对齐、全量编译与双门禁回归验证

- [ ] 4.1 [US1][US2] 同步更新 `Test/GPUBackendTester/PhysicsSandboxTest.inc`、`Test/GPUBackendTester/Main.cpp`（含 `L8828` `Triangle.scene` 及受影响的编辑器 fixture 测试）与 `Tools/check_editor_launcher.py`（`L773` 忽略规则仅跳过 `*.shLib`/`*.aud`/`CAAssets.shader-manifests`、同步 `L1044-1045` `Sandbox.scene` 与 `ed06` 临时 `.scene` 至 `CAAssets/`）。
- [ ] 4.2 [US1][US2][US3] 全量编译验证与回归修复：运行项目构建脚本（`build.bat` / `python build.py`）完成 `RelWithDebInfo` 与 `Debug` 双配置构建并重编示例，复跑 `CoreTests`、`AudioPackageTests`、`RuntimeUiPackageTests`、`TestPhysicsSandbox3D`、`run_gpu_regression.py`、`check_assets.py`、`check_interface_encapsulation.py` 与 `check_editor_launcher.py`（静默 + `--interactive --backends vulkan d3d12`），验证删除临时 `CAResources` 后纯 `CAAssets` 试玩/音频/UI 仍完全可用，直至全部通过。
