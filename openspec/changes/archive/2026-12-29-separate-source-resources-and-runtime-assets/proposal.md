## Why

当前工程目录把**纯源文件**与**引擎运行时直接读取的文件**混放在 `CAResources/` 中（例如 `.scene`、`.cue`、`.rml`、`.rcss`、`.mat` 与 `.cs`、`.slang`、`.wav` 同处 `CAResources/`，同时 `CAAssets/` 又既有 `.shLib`/`.aud` 导入产物又重复放了一版 `Scenes/Sandbox.scene`），导致开发期两棵目录职责串味、独立游戏导出（`PKG-01`）不得不在两棵树之间来回倒腾拷贝，也阻碍后续资产服务器/无源运行（`ASSET-06`）。必须彻底厘清唯一边界：**`CAResources/` 只存引擎运行时绝不直接使用的纯源文件，`CAAssets/` 只存引擎运行时会直接使用的全部文件**。

## What Changes

- **确立铁律边界与 `.gitignore` 精准化**：
  - **`CAResources/`（纯源文件根）**：仅存放引擎运行时**绝不直接读取**的原始源文件与源码（`.cs`、`.slang`、`.hslang`、`.wav`/`.ogg`/`.mp3`/`.flac`、`.png`/`.jpg`/`.tga`、`.obj`/`.fbx`/`.gltf` 及可选源导入配置 `.meta`），仅供编译器与源资产导入器消费。
  - **`CAAssets/`（唯一引擎资产根）**：存放引擎运行时**直接读取**的全部文件，既包含编译/导入产物（`.shLib` + `.manifest`、`.aud`、`.tex`、`.mesh`），也包含引擎原生直接读写的资产文件（`.scene`、`.cue`、`.mix`、`.mat`、`.rml`、`.rcss`、运行时字体 `.ttf`/`.otf`/`.ttc` 等）。
  - 更新根 `.gitignore`：从整目录忽略 `CAAssets` 改为精准忽略可重建机器产物（如 `CAAssets/**/*.shLib`、`CAAssets/**/*.aud`、`CAAssets/**/*.tex`、`CAAssets/**/*.mesh`、`CAAssets.shader-manifests/`），让 `CAAssets/` 内的引擎原生资产（`.scene`/`.cue`/`.rml`/`.rcss`/`.mat`）受 Git 正常追踪，同时构建/导入产物不污染版本库。
- **引擎编辑器与资产管线双根职责清晰分流（`Editor/` + `Scripting/Managed/` + `Packages/Audio/`）**：
  - `EditorService`、`EditorSceneDocument`、`ImGuiEditorShell`、`AssetAuthoring` 明确区分 `SourceRoot`（`CAResources/`）与 `AssetRoot`（`CAAssets/`）：
    - 场景（`.scene`）的新建/打开/保存/枚举、资产 Inspector 编辑、试玩期 `Scene.ContentRoot`、以及 `IAssetCreator` 标明为引擎资产（`RuntimeAsset`：`.scene`/`.mat`/`.cue`/`.mix`/`.rml`/`.rcss`）的创建均直接落在 **`CAAssets/`**；
    - 源码类创建器（`SourceFile`：`.cs`/`.slang`）与 C# 编译器、Shader 编译器、源导入器扫描落在 **`CAResources/`**；
    - 资产浏览器以 **`CAAssets/`** 为运行时资产主视图（含 `.scene`/`.cue`/`.mat`/`.rml`/`.rcss`/`.aud`/`.tex`/`.mesh`/`.shLib`），同时通过显式源码分区或既有代码显示提供者保留 `.cs`/`.slang` 与源文件的浏览及创建入口，不再把引擎原生资产与纯源文件混在同一目录。
  - `Editor/main.cpp` 无头模式修正：不再用空临时目录顶替 `projectRoot/CAAssets/` 导致找不到 `CAAssets/Scenes/*.scene`，改为保留读取 `projectRoot/CAAssets/`（需隔离重编 shader 时将临时 `.shLib` 输出重定向或镜像至临时工作区，不破坏既有 `CAAssets/` 内容）。
  - `Packages/Audio`（`AudioEngineRuntime` / `AudioSourceImporter`）：支持 `.cue` 直接引用 `.aud` 产物（如 `"Audio/Jump.aud"`）；运行时 `AudioSceneWorld` 仅凭 `CAAssets/` 即可直接加载 `.aud` 播放，完全不要求 `CAResources/` 存在（开发期可选在缺 `.aud` 时由导入器从 `CAResources/` 生成 `.aud`，并保留旧 `.wav` 键名兼容）。
- **示例工程迁移与静态目录守卫（`Samples/` + `Tools/check_assets.py`）**：
  - 迁移 `Samples/PhysicsSandbox3D` 与 `Samples/Mesh3D`：`Scenes/Sandbox.scene`、`Audio/*.cue`（改为引用 `Audio/*.aud`）、`UI/SandboxHud.rml`、`UI/SandboxHud.rcss`、`Triangle.scene` 全部归位至各自工程的 `CAAssets/`，彻底从 `CAResources/` 删除重复与混放的运行时资产；`Samples/PhysicsSandbox3D/build.py` 在构建时自动将 `CAResources/Audio/*.wav` 导入为 `CAAssets/Audio/*.aud`。
  - 扩展 `Tools/check_assets.py`：同时校验 `CAResources/` 与 `CAAssets/` 的严格边界守卫（`CAResources/` 中出现 `.scene`/`.cue`/`.rml`/`.rcss`/`.mat`/`.aud`/`.shLib` 报阻断错误；`CAAssets/` 中出现 `.cs`/`.slang`/`.wav`/`.obj`/`.meta` 报阻断错误），并校验 `CAAssets/` 资产 GUID 唯一性与双写引用完整性。

## Capabilities

### New Capabilities
- `source-and-runtime-asset-separation`: 定义 `CAResources/`（纯源文件，引擎运行时绝不直读）与 `CAAssets/`（全部引擎运行时直用文件）的严格职责边界、编辑器双根创建/浏览分流、音频 `.aud` 直引无源运行与静态目录边界守卫。

### Modified Capabilities
<!-- 本变更确立新的双根分离规范；既有资产身份（GUID 双写）与代码源显示语义得以保留并挂接到更清晰的双根模型上。 -->

## Non-goals

- 不在本变更中实现远端 DDC 资产缓存服务器（保留给后续 `ASSET-06`）或自定义资产身份存储策略下放（保留给后续 `ASSET-05`）。
- 不在本变更中实现独立游戏播放器 `CascadedPlayer.exe` 与导出打包（由紧随其后的 `PKG-01` `add-standalone-player-and-export` 在干净的 `CAAssets/` 基础上承接）。
- 不强制重写历史上已归档的旧规范正文，只在受影响的现役测试、示例、编辑器与脚本中落实新分离模型。

## Impact

- **版本控制**：`.gitignore`（精准忽略 `CAAssets` 内可重建机器产物而非整目录）。
- **引擎与工具**：`Editor/main.cpp`、`Scripting/Managed/Editor/EditorService.cs`、`ImGuiEditorShell.cs`、`EditorSceneDocument.cs`、`AssetAuthoring.cs`、`AssetDisplay.cs`、`Scripting/Managed/Assets/AssetTypeCapabilities.cs`、`AssetRef.cs`、`Packages/Audio/AudioEngineRuntime.cs`、`AudioSourceImporter.cs`、`AudioSceneWorld.cs`、`Tools/check_assets.py`、`Tools/check_editor_launcher.py`。
- **示例与测试**：`Samples/PhysicsSandbox3D/`（目录迁移 + `build.py` 音频预导入 + `SandboxProject.cs` 只读 `CAAssets`）、`Samples/Mesh3D/`（`Triangle.scene` 归位）、`Samples/Ecs/`（`Movement.scene` 归位 + `Test/EcsGame/EcsGame.csproj`）、`Test/Audio/AudioPackageTests/`、`Test/GPUBackendTester/` 受影响场景路径同步。
