## Context

此前工程布局将引擎直接消费的 `.scene`、`.cue`、`.rml`、`.rcss`、`.mat` 与纯源文件 `.cs`、`.slang`、`.wav`、`.png`、`.obj` 混放于 `CAResources/`，同时因 `.gitignore` 整目录忽略 `CAAssets`，所有手工资产被迫挤在 `CAResources/` 中，而 `CAAssets/` 既放 `.shLib`/`.aud` 又在部分流程中镜像了一份 `.scene`。这导致：
1. 开发者与工具说不清“到底谁是引擎运行时资产目录”；
2. 独立发布导出（`PKG-01`）不得不在 `CAResources/` 和 `CAAssets/` 之间挑拣、合并、过滤，结构丑陋且易出错；
3. 未来资产服务器/无源协作（`ASSET-06`）缺少天然的“只拿 `CAAssets/` 即可运行”的边界。

## Goals / Non-Goals

**Goals:**
- 确立单一清晰的目录铁律：**`CAResources/` 只存引擎运行时绝不直接读取的纯源文件；`CAAssets/` 只存引擎运行时会直接使用的全部文件**（含编译/导入产物与引擎原生可读资产）。
- 让引擎运行时（`SceneRuntime`、`AudioSceneWorld`、`RuntimeUiContext`、`Samples/PhysicsSandbox3D` 等）100% 只读 `CAAssets/`，即使彻底删除或不存在 `CAResources/` 也能完整运行。
- 让编辑器（`EditorService`、`ImGuiEditorShell`、`EditorSceneDocument`、`AssetAuthoring`、`AssetBrowser`）明确区分 `SourceRoot`（`CAResources/`）与 `AssetRoot`（`CAAssets/`），按资产类别将新建/编辑操作路由到正确根目录。
- 让 `Tools/check_assets.py` 自动守卫目录边界，防止后续开发再次把运行时资产误放入 `CAResources/` 或把源文件误放入 `CAAssets/`。

**Non-Goals:**
- 不实现远程 DDC 资产缓存服务器（留给 `ASSET-06`）。
- 不实现独立播放器与打包命令（留给 `PKG-01`）。
- 不改变既有场景/材质/SoundCue 的 JSON 内部格式（`SceneCodec` v5、双写 `{ guid, path }` 引用均保持兼容）。

## Decisions

### D1. 目录边界分类表与 `.gitignore` 精准规则
- **纯源文件目录 `CAResources/`**（引擎运行时**绝不直读**，仅由编译器/导入器读取）：
  - 代码与着色器源码：`.cs`、`.slang`、`.hslang`
  - 原始外部媒体素材：`.wav`、`.ogg`、`.mp3`、`.flac`、`.png`、`.jpg`、`.jpeg`、`.tga`、`.bmp`、`.obj`、`.fbx`、`.gltf`、`.glb`
  - 源文件导入配置旁路：`<source>.meta`
- **引擎运行时资产目录 `CAAssets/`**（引擎运行时**唯一读取根**）：
  - 编译/导入二进制产物（可由 `CAResources/` 重建）：`.shLib`（及其旁路 `CAAssets.shader-manifests/`）、`.aud`、`.tex`、`.mesh`
  - 引擎原生直接读写资产（人/编辑器维护，受 Git 追踪）：`.scene`、`.cue`、`.mix`、`.mat`、`.rml`、`.rcss`、运行时字体 `.ttf`/`.otf`/`.ttc`
- **`.gitignore` 调整**：移除整目录 `CAAssets`，改为精确忽略机器产物：
  ```gitignore
  **/CAAssets/**/*.shLib
  **/CAAssets/**/*.aud
  **/CAAssets/**/*.tex
  **/CAAssets/**/*.mesh
  CAAssets.shader-manifests/
  ```
  这样 `Samples/PhysicsSandbox3D/CAAssets/Scenes/Sandbox.scene`、`Audio/*.cue`、`UI/*.rml`/`.rcss`、`Samples/Mesh3D/CAAssets/Triangle.scene` 均干净入库，而本地生成的 `.shLib` 与 `.aud` 不污染 Git。

### D2. 编辑器双根架构（`AssetRoot = CAAssets` vs `SourceRoot = CAResources`）
- **`EditorService` 明确维护双根**：
  - `assetRoot` = `registry.GetResourceRootPath()`（即 `<project>/CAAssets`，允许新建为空目录但必须可解析）；
  - `sourceRoot` = `<project>/CAResources`（用于 C# 源码编译、Slang 着色器编译、源导入器扫描与代码类源显示；无源码的纯资产工程可允许 `sourceRoot` 不存在或为空）。
- **场景与运行态根目录统一为 `assetRoot`**：
  - `EditorSceneDocument` 的打开、新建、保存、另存、枚举项目场景、以及 `Scene.ContentRoot` 全部以 `assetRoot`（`CAAssets/`）为唯一根；
  - `ImGuiEditorShell.ResolveContentRoot()` 返回 `assetRoot`（`CAAssets/`），不再回退拼接 `CAResources`。
- **资产创建器目标根路由（`AssetTargetRoot`）**：
  - 在 `AssetCreatorDescriptor`（`Scripting/Managed/Assets/IAssetCreator.cs`）新增带默认值的可选枚举属性 `AssetTargetRoot TargetRoot = AssetTargetRoot.RuntimeAssets`（`RuntimeAssets` → `CAAssets/`，`SourceFiles` → `CAResources/`），保持现有自定义创建器源码级向后兼容：
    - `CSharpScriptAssetCreator`（`.cs`）、`ShaderAssetCreator`（`.slang`）声明 `TargetRoot = SourceFiles`（落盘至 `CAResources/`）；
    - `SceneAssetCreator`（`.scene`）、`[GameAsset]`（`.mat`/`.cue`/`.mix`）、`UiAssetCreators`（`.rml`/`.rcss`）与文件夹默认 `RuntimeAssets`（落盘至 `CAAssets/`）。
- **资产浏览器视图**：
  - 主内容区浏览 `CAAssets/`（展示 `.scene`、`.cue`、`.mat`、`.rml`、`.rcss`、`.aud`、`.tex`、`.mesh`、`.shLib` 模块）；
  - 代码类源显示（`editor-code-source-display`）继续读取 `sourceRoot`（`CAResources/`）将 `.cs` 与 `.slang` 投影给开发者查看和右键创建（在路径或来源分区中清晰标识归属，不与 `CAAssets/` 资产文件混存同一物理目录）。

### D3. `Editor/main.cpp` 无头模式兼容 `CAAssets/` 持久资产
- **问题**：此前 `Editor/main.cpp` 在 `--headless` 模式下将 `assetRoot` 设为全新空目录 `%TMP%/editor-launcher-<pid>/CAAssets`，导致找不到项目持久存放在 `CAAssets/` 中的 `.scene`/`.cue`/`.rml`。
- **决策**：`--headless` 模式下将 `projectRoot/CAAssets` 中既有文件（或硬链接/浅复制）镜像到临时隔离目录后再运行无头扫描与校验，既保护真实工作区 `CAAssets/` 不被无头测试写脏，又保证无头模式能完整加载 `CAAssets/Scenes/Sandbox.scene` 与 `UI/SandboxHud.rml`、`Audio/*.cue`！

### D4. 音频 `.cue` 直接引用 `.aud` 与无源运行
- **决策**：
  - `Samples/PhysicsSandbox3D/CAAssets/Audio/{Footstep,Jump,BoxImpact}.cue` 的 `Clips` 直接引用 `"Audio/Footstep1.aud"`、`"Audio/Jump.aud"` 等运行时产物路径。
  - `AudioEngineRuntime.LoadOrImportClip(string assetRoot, string sourceRootOrNull, string clipKeyOrGuid, ...)`（保留原有重载签名向后兼容）：
    1. 若 `clipKey` 以 `.aud` 结尾：优先在 `assetRoot` 直接加载该 `.aud` 文件（`LoadClipFromCaau`），完全不依赖 `sourceRoot`；仅当 `.aud` 缺失且提供了有效的 `sourceRoot` 时，尝试按同相对路径查找 `.wav`/`.ogg`/`.mp3`/`.flac` 源文件并自动导入到 `assetRoot` 后再加载。
    2. 若 `clipKey` 为旧版源后缀（`.wav`/`.ogg`/`.mp3`/`.flac`）：计算镜像 `.aud` 路径；若源存在则走增量导入，若源缺失而 `.aud` 合法存在则无源直通加载。
  - `Samples/PhysicsSandbox3D/build.py` 新增音频源导入步骤（调用 `AudioSourceImporter` 或轻量 CLI 将 `CAResources/Audio/*.wav` 导入为 `CAAssets/Audio/*.aud`），使构建完成后 `CAAssets/` 即刻完整可用。
  - `SandboxProject.cs` 试玩初始化时：`AudioSceneWorld` 与 `RuntimeUiContext` 直接以 `scene.ContentRoot`（即 `CAAssets/`）作为唯一运行时根目录，不再硬编码拼接 `../CAAssets`。

### D5. 既有测试与工具对齐
- 更新 `Tools/check_assets.py`：默认校验 `<project>/CAAssets`（运行时资产 GUID、双写引用与禁止源文件守卫）及可选存在的 `<project>/CAResources`（源 `.meta` 合法性与禁止运行时资产守卫）。
- 同步更新 `Test/GPUBackendTester/PhysicsSandboxTest.inc`、`Test/GPUBackendTester/Main.cpp` 中引用 `Samples/PhysicsSandbox3D` / `Samples/Mesh3D` 场景与资产路径的测试、以及 `Tools/check_editor_launcher.py`，保证双后端全量回归零破坏。

## Risks / Trade-offs

- **[Risk] `Test/GPUBackendTester/Main.cpp` 中有约 70 处历史测试直接引用 `CAResources` 作为临时场景/资产 fixture 根。** → **Mitigation**：逐项审计受影响用例：对真实工程测试（`Mesh3D`、`PhysicsSandbox3D`、`check_editor_launcher.py`）全部迁移到 `CAAssets/`；对历史纯单元测试 fixture，明确其 `assetRoot`（`SetResourceRootPath`）与 `sourceRoot` 布局，避免一刀切破坏既有 16+ 项回归基线，同时在独立测试中严厉验证新双根隔离边界。
- **[Risk] `Samples/PhysicsSandbox3D/CAAssets/Audio/*.aud` 被 `.gitignore` 忽略，首次检出仓库若未运行 `Samples/PhysicsSandbox3D/build.py` 可能导致缺 `.aud`。** → **Mitigation**：① `Samples/PhysicsSandbox3D/build.py` 自动生成 `.aud`（与自动生成 `GameScripts.dll`、`.shLib` 同构）；② 开发态编辑器在 `sourceRoot` 存在对应 `.wav` 时仍支持按需自动导入生成 `.aud`，开发体验零中断。
- **[Risk] 资产浏览器切换到以 `CAAssets/` 为主根后，用户仍需要在资产浏览器看到并右键新建 `.cs` 脚本与 `.slang` 着色器。** → **Mitigation**：保留 `CAResources/` 源码树投影（清晰分组显示，或按既有代码源展示规则与创建菜单 `TargetRoot = SourceFiles` 路由），确保右键新建 C# 脚本与 `.slang` 着色器仍落在 `CAResources/` 且立即触发热重载。
