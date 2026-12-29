## 1. `.gitignore` 精准化与双根静态校验守卫

- [ ] 1.1 [US1] 更新根 `.gitignore`：移除整目录忽略 `CAAssets`，改为精准忽略可重建机器产物（`**/CAAssets/**/*.shLib`、`**/CAAssets/**/*.aud`、`**/CAAssets/**/*.tex`、`**/CAAssets/**/*.mesh`、`CAAssets.shader-manifests/`），允许 `CAAssets/` 内的 `.scene`/`.cue`/`.mix`/`.mat`/`.rml`/`.rcss` 受 Git 追踪。
- [ ] 1.2 [US1] 扩展 `Tools/check_assets.py`：同时校验 `<project>/CAAssets`（引擎资产 GUID 唯一性、双写引用有效性及禁止纯源文件 `.cs`/`.slang`/`.wav`/`.obj`/`.meta` 混入）与 `<project>/CAResources`（源 `.meta` 合法性及禁止运行时资产 `.scene`/`.cue`/`.mix`/`.mat`/`.rml`/`.rcss`/`.aud`/`.shLib` 混入）。

## 2. 音频 `.aud` 直引无源运行与示例资产迁移

- [ ] 2.1 [US3] 更新 `Packages/Audio/AudioSourceImporter.cs` 与 `AudioEngineRuntime.cs`：支持 `.cue` 直接引用 `CAAssets/` 中的 `.aud` 产物（无 `CAResources/` 时零报错直接加载；开发期若 `.aud` 缺失且提供 `sourceRoot` 中存在同名源音频文件则自动导入后加载），保留旧 `.wav` 键名向后兼容。
- [ ] 2.2 [US1][US3] 迁移 `Samples/PhysicsSandbox3D` 与 `Samples/Mesh3D`：将 `Scenes/Sandbox.scene`、`Audio/*.cue`（改引 `Audio/*.aud`）、`UI/SandboxHud.rml`、`UI/SandboxHud.rcss` 与 `Triangle.scene` 归位至各自工程的 `CAAssets/` 并从 `CAResources/` 移除；更新 `Samples/PhysicsSandbox3D/build.py` 自动将 `CAResources/Audio/*.wav` 预导入为 `CAAssets/Audio/*.aud`；更新 `SandboxProject.cs` 仅以 `scene.ContentRoot`（即 `CAAssets/`）作为唯一运行时根目录。
- [ ] 2.3 [P] [US3] 在 `Test/Audio/AudioPackageTests/Program.cs` 中补充无 `CAResources/` 条件下直接通过 `CAAssets/` 播放 `.cue` → `.aud` 的回归用例及 `PhysicsSandbox3D` 真实 `.cue` 电平校验。

## 3. 编辑器双根架构与资产创建/浏览分流

- [ ] 3.1 [US2] 在 `Scripting/Managed/Assets/IAssetCreator.cs` 的 `AssetCreatorDescriptor` 新增可选 `AssetTargetRoot TargetRoot = AssetTargetRoot.RuntimeAssets`（`RuntimeAssets` → `CAAssets/`，`SourceFiles` → `CAResources/`）；为 `CSharpScriptAssetCreator` 与 `ShaderAssetCreator` 标记 `SourceFiles`，其余引擎资产创建器默认 `RuntimeAssets`。
- [ ] 3.2 [US2] 更新 `Scripting/Managed/Editor/EditorService.cs`、`EditorSceneDocument.cs`、`AssetAuthoring.cs`、`AssetDisplay.cs` 与 `ImGuiEditorShell.cs`：清晰分离 `AssetRoot`（`CAAssets/`）与 `SourceRoot`（`CAResources/`），场景读写/枚举、资产 Inspector、试玩 `Scene.ContentRoot` 与运行时资产创建/重命名/移动/删除均操作 `CAAssets/`，源码编译/着色器编译与源码创建操作 `CAResources/`，资产浏览器清晰呈现运行时资产与源码投影。
- [ ] 3.3 [US2] 更新 `Editor/main.cpp`：修正 `--headless` 模式，镜像拷贝既有 `projectRoot/CAAssets` 到临时工作区运行无头校验，避免空目录遮蔽 `CAAssets/Scenes/*.scene` 且不污染真实工作区。

## 4. 既有测试对齐、全量编译与双门禁回归验证

- [ ] 4.1 [US1][US2] 同步更新 `Test/GPUBackendTester/PhysicsSandboxTest.inc`、`Test/GPUBackendTester/Main.cpp` 中引用迁移后场景/资产路径的用例及 `Tools/check_editor_launcher.py`，确保历史编辑器套件与新双根边界一致。
- [ ] 4.2 [US1][US2][US3] 全量编译验证与回归修复：运行项目构建脚本（`build.bat` / `python build.py`）完成 `RelWithDebInfo` 与 `Debug` 双配置构建并重编示例，复跑 `CoreTests`、`AudioPackageTests`、`RuntimeUiPackageTests`、`TestPhysicsSandbox3D`、`run_gpu_regression.py`、`check_assets.py`、`check_interface_encapsulation.py` 与 `check_editor_launcher.py`（静默 + `--interactive --backends vulkan d3d12`），验证删除临时 `CAResources` 后纯 `CAAssets` 试玩/音频/UI 仍完全可用，直至全部通过。
